/*
  LibISDB
  Copyright(c) 2017-2020 DBCTRADO

  This program is free software; you can redistribute it and/or modify
  it under the terms of the GNU General Public License as published by
  the Free Software Foundation; either version 2 of the License, or
  (at your option) any later version.

  This program is distributed in the hope that it will be useful,
  but WITHOUT ANY WARRANTY; without even the implied warranty of
  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
  GNU General Public License for more details.

  You should have received a copy of the GNU General Public License
  along with this program; if not, write to the Free Software
  Foundation, Inc., 59 Temple Place, Suite 330, Boston, MA  02111-1307  USA
*/

/**
 @file   EDCBPluginWriter.cpp
 @brief  EDCB プラグイン書き出し
 @author DBCTRADO
*/


#include "../../LibISDBPrivate.hpp"
#include "../../LibISDBWindows.hpp"
#include "EDCBPluginWriter.hpp"
#include <cwchar>
#include <vector>
#include "../../Base/DebugDef.hpp"


namespace LibISDB
{


EDCBPluginWriter::ErrorCategory EDCBPluginWriter::m_ErrorCategory;


EDCBPluginWriter::EDCBPluginWriter() noexcept
	: m_hLib(nullptr)
	, m_ID(0)
	, m_IsOpen(false)
	, m_hFile(INVALID_HANDLE_VALUE)
	, m_PreallocationUnit(0)
{
}


EDCBPluginWriter::~EDCBPluginWriter()
{
	Free();
}


bool EDCBPluginWriter::Load(const String &FileName)
{
	if (m_hLib != nullptr)
		return false;

	HMODULE hLib = ::LoadLibrary(FileName.c_str());
	if (hLib == nullptr) {
		SetWin32Error(::GetLastError(), LIBISDB_STR("No se pudo cargar la DLL."));
		return false;
	}

	CreateCtrl pCreateCtrl =
		reinterpret_cast<CreateCtrl>(::GetProcAddress(hLib, "CreateCtrl"));
	m_pDeleteCtrl =
		reinterpret_cast<DeleteCtrl>(::GetProcAddress(hLib, "DeleteCtrl"));
	m_pStartSave =
		reinterpret_cast<StartSave>(::GetProcAddress(hLib, "StartSave"));
	m_pStopSave =
		reinterpret_cast<StopSave>(::GetProcAddress(hLib, "StopSave"));
	m_pGetSaveFilePath =
		reinterpret_cast<GetSaveFilePath>(::GetProcAddress(hLib, "GetSaveFilePath"));
	m_pAddTSBuff =
		reinterpret_cast<AddTSBuff>(::GetProcAddress(hLib, "AddTSBuff"));

	if (!pCreateCtrl || !m_pDeleteCtrl || !m_pStartSave || !m_pStopSave
			|| !m_pGetSaveFilePath || !m_pAddTSBuff) {
		::FreeLibrary(hLib);
		SetError(ErrorCode::GetPluginFunction, LIBISDB_STR("No se pudieron obtener las funciones requeridas del plugin."));
		return false;
	}

	DWORD ID;
	if (!pCreateCtrl(&ID)) {
		::FreeLibrary(hLib);
		SetError(ErrorCode::CreateCtrl, LIBISDB_STR("No se pudo crear la instancia de escritura."));
		return false;
	}

	m_hLib = hLib;
	m_ID = ID;

	return true;
}


void EDCBPluginWriter::Free()
{
	if (m_hLib) {
		Close();

		m_pDeleteCtrl(m_ID);
		m_ID = 0;

		::FreeLibrary(m_hLib);
		m_hLib = nullptr;
	}
}


bool EDCBPluginWriter::Open(const String &FileName, OpenFlag Flags)
{
	if (!m_hLib || m_IsOpen) {
		return false;
	}

	if (!m_pStartSave(m_ID, FileName.c_str(), !!(Flags & OpenFlag::Overwrite), m_PreallocationUnit)) {
		SetError(ErrorCode::StartSave, LIBISDB_STR("No se pudo iniciar la escritura en el plugin."));
		return false;
	}

	m_IsOpen = true;

	std::wstring ActualPath;
	if (QuerySaveFilePath(&ActualPath)) {
		m_hFile = ::CreateFileW(
			ActualPath.c_str(),
			FILE_READ_ATTRIBUTES,
			FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
			nullptr, OPEN_EXISTING, 0, nullptr);
	}

	ResetError();

	return true;
}


bool EDCBPluginWriter::Reopen(const String &FileName, OpenFlag Flags)
{
	Close();

	return Open(FileName, Flags);
}


void EDCBPluginWriter::Close()
{
	if (m_IsOpen) {
		m_pStopSave(m_ID);
		m_IsOpen = false;
	}

	if (m_hFile != INVALID_HANDLE_VALUE) {
		::CloseHandle(m_hFile);
		m_hFile = INVALID_HANDLE_VALUE;
	}
}


bool EDCBPluginWriter::IsOpen() const
{
	return m_IsOpen;
}


size_t EDCBPluginWriter::Write(const void *pBuffer, size_t Size)
{
	if (!m_IsOpen) {
		return 0;
	}

#ifdef _WIN64
	if (Size > std::numeric_limits<DWORD>::max())
		Size = std::numeric_limits<DWORD>::max();
#endif

	DWORD Write = 0;
	const BOOL Result = m_pAddTSBuff(
		m_ID, static_cast<BYTE *>(const_cast<void *>(pBuffer)), static_cast<DWORD>(Size), &Write);

	// プラグインの返す書き込みサイズは信用し過ぎない
	if (Write > Size)
		Write = static_cast<DWORD>(Size);

	// 失敗してもプラグインが書き込めたと返した分は書き込み済みとして返す
	// (0 にすると呼び出し元が同じデータを再度書き込む)
	if (!Result)
		SetError(ErrorCode::AddTSBuff, LIBISDB_STR("プラグインでの書き込みに失敗しました。"));

	return Write;
}


bool EDCBPluginWriter::GetFileName(String *pFileName) const
{
	if (pFileName == nullptr)
		return false;

	pFileName->clear();

	if (!m_IsOpen)
		return false;

	std::wstring Path;
	if (!QuerySaveFilePath(&Path))
		return false;

	*pFileName = std::move(Path);

	return true;
}


bool EDCBPluginWriter::QuerySaveFilePath(std::wstring *pPath) const
{
	pPath->clear();

	// GetSaveFilePath は filePathSize に NUL を含むサイズを受け取り/返す。
	// バッファが足りなければ失敗して必要なサイズを返すので、その場合は確保し直す。
	// プラグインが NUL 終端しない場合に備え、常に 1 文字余分に確保して終端する
	std::vector<WCHAR> Buffer(MAX_PATH + 1, L'\0');

	for (int Retry = 0; Retry < 2; Retry++) {
		DWORD Size = static_cast<DWORD>(Buffer.size() - 1);
		if (m_pGetSaveFilePath(m_ID, Buffer.data(), &Size)) {
			Buffer.back() = L'\0';
			const size_t Length = ::wcsnlen(Buffer.data(), Buffer.size() - 1);
			if (Length == 0)
				return false;
			pPath->assign(Buffer.data(), Length);
			return true;
		}
		if ((Size <= Buffer.size() - 1) || (Size > 0x8000))
			break;
		Buffer.assign(static_cast<size_t>(Size) + 1, L'\0');
	}

	return false;
}


StreamWriter::SizeType EDCBPluginWriter::GetWriteSize() const
{
	LARGE_INTEGER FileSize;

	if ((m_hFile == INVALID_HANDLE_VALUE)
			|| !::GetFileSizeEx(m_hFile, &FileSize))
		return 0;

	return FileSize.QuadPart;
}


bool EDCBPluginWriter::IsWriteSizeAvailable() const
{
	return m_hFile != INVALID_HANDLE_VALUE;
}


bool EDCBPluginWriter::SetPreallocationUnit(SizeType PreallocationUnit)
{
	m_PreallocationUnit = PreallocationUnit;

	return true;
}


std::string EDCBPluginWriter::ErrorCategory::message(int ev) const
{
	switch (static_cast<ErrorCode>(ev)) {
	case ErrorCode::GetPluginFunction:
		return std::string("Cannot retrieve plugin function");
	case ErrorCode::CreateCtrl:
		return std::string("CreateCtrl failed");
	case ErrorCode::StartSave:
		return std::string("StartSave failed");
	case ErrorCode::AddTSBuff:
		return std::string("AddTSBuff failed");
	}

	return std::string();
}


} // namespace LibISDB
