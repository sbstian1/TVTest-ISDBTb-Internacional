/*
  TVTest
  Copyright(c) 2008-2020 DBCTRADO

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


#include "stdafx.h"
#include "TVTest.h"
#include "AppMain.h"
#include "LogoManager.h"
#include "DialogUtil.h"
#include "IniFile.h"
#include "LibISDB/LibISDB/Base/FileStream.hpp"
#include "LibISDB/LibISDB/Utilities/CRC.hpp"
#include "Common/DebugDef.h"


namespace TVTest
{

namespace
{


constexpr std::size_t MAX_LOGO_BYTES = 1296;

const char PNG_SIGNATURE[] = "\x89PNG\r\n\x1A\n";
constexpr std::size_t PNG_SIGNATURE_BYTES = 8;


#include <pshpack1.h>

/*
	ロゴファイルのフォーマット
	┌──────────┐
	│LogoFileHeader      │
	├──────────┤
	│┌────────┐│
	││LogoImageHeader ││
	│├────────┤│
	││PNGデータ       ││
	│├────────┤│
	││CRC32           ││
	│└────────┘│
	│...                 │
	└──────────┘
*/

struct LogoFileHeader
{
	char Type[8];
	DWORD Version;
	DWORD NumImages;
};

const char LOGOFILEHEADER_TYPE[] = "LogoData";
constexpr DWORD LOGOFILEHEADER_VERSION = 1;

struct LogoImageHeader
{
	WORD NetworkID;
	WORD LogoID;
	WORD LogoVersion;
	BYTE LogoType;
	BYTE Reserved;
	WORD DataSize;
};

struct LogoImageHeader2
{
	WORD NetworkID;
	WORD LogoID;
	WORD LogoVersion;
	BYTE LogoType;
	BYTE Reserved1;
	WORD DataSize;
	BYTE Reserved2[6];
	ULONGLONG Time;
};

#include <poppack.h>


static int CompareLogoVersion(WORD Version1, WORD Version2)
{
	if (Version1 == Version2)
		return 0;
	if ((Version1 <= 2047 && Version2 <= 2047) || (Version1 >= 2048 && Version2 >= 2048))
		return Version1 < Version2 ? -1 : 1;
	if (Version1 <= 2047)
		return 1;
	return -1;
}


}




void CLogoManager::Clear()
{
	BlockLock Lock(m_Lock);

	m_LogoMap.clear();
	m_RetiredLogoList.clear();
	m_CustomLogoMap.clear();
	m_ChannelLogoMap.clear();
	m_RetiredCustomLogoList.clear();
}


bool CLogoManager::SetLogoDirectory(LPCTSTR pszDirectory)
{
	BlockLock Lock(m_Lock);

	const CFilePath NewDirectory(pszDirectory != nullptr ? pszDirectory : TEXT(""));
	if (::lstrcmpi(m_LogoDirectory.c_str(), NewDirectory.c_str()) == 0)
		return true;

	m_LogoDirectory = NewDirectory;
	for (auto &Entry : m_CustomLogoMap) {
		if (Entry.second)
			m_RetiredCustomLogoList.push_back(std::move(Entry.second));
	}
	m_CustomLogoMap.clear();
	for (auto &Entry : m_ChannelLogoMap) {
		if (Entry.second)
			m_RetiredCustomLogoList.push_back(std::move(Entry.second));
	}
	m_ChannelLogoMap.clear();
	return true;
}


bool CLogoManager::SetSaveLogo(bool fSave)
{
	BlockLock Lock(m_Lock);

	m_fSaveLogo = fSave;
	return true;
}


bool CLogoManager::SetSaveLogoBmp(bool fSave)
{
	BlockLock Lock(m_Lock);

	m_fSaveBmp = fSave;
	return true;
}


void CLogoManager::SetForceUpdate(bool fForce)
{
	BlockLock Lock(m_Lock);

	m_fForceUpdate = fForce;
}


bool CLogoManager::AssociateLogoID(WORD NetworkID, WORD ServiceID, WORD LogoID)
{
	BlockLock Lock(m_Lock);

	SetLogoIDMap(NetworkID, ServiceID, LogoID);
	return true;
}


bool CLogoManager::SaveLogoFile(LPCTSTR pszFileName)
{
	BlockLock Lock(m_Lock);

	if (m_LogoMap.empty())
		return true;

	// ファイルが読み込んだ時から更新されている場合読み込み直す
	// (複数起動して他のプロセスが更新した可能性があるため)
	if (m_LogoFileLastWriteTime.dwLowDateTime != 0
			|| m_LogoFileLastWriteTime.dwHighDateTime != 0) {
		WIN32_FILE_ATTRIBUTE_DATA AttributeData;
		if (::GetFileAttributesEx(pszFileName, GetFileExInfoStandard, &AttributeData)) {
			if (::CompareFileTime(&AttributeData.ftLastWriteTime, &m_LogoFileLastWriteTime) > 0) {
				TRACE(TEXT("CLogoManager::SaveLogoFile() : Reload file\n"));
				LoadLogoFile(pszFileName);
			}
		}
	}

	LibISDB::FileStream File;

	if (!File.Open(
				pszFileName,
				LibISDB::FileStream::OpenFlag::Write |
				LibISDB::FileStream::OpenFlag::Create |
				LibISDB::FileStream::OpenFlag::Truncate))
		return false;

	LogoFileHeader FileHeader;
	std::memcpy(FileHeader.Type, LOGOFILEHEADER_TYPE, 8);
	FileHeader.Version = LOGOFILEHEADER_VERSION;
	FileHeader.NumImages = static_cast<DWORD>(m_LogoMap.size());
	if (File.Write(&FileHeader, sizeof(FileHeader)) != sizeof(FileHeader))
		goto OnError;

	for (const auto &e : m_LogoMap) {
		LogoImageHeader2 ImageHeader = {};

		ImageHeader.NetworkID = e.second->GetNetworkID();
		ImageHeader.LogoID = e.second->GetLogoID();
		ImageHeader.LogoVersion = e.second->GetLogoVersion();
		ImageHeader.LogoType = e.second->GetLogoType();
		ImageHeader.DataSize = e.second->GetDataSize();
		ImageHeader.Time = e.second->GetTime().GetLinearSeconds();
		DWORD CRC = LibISDB::CRC32MPEG2::Calc(reinterpret_cast<const uint8_t*>(&ImageHeader), sizeof(ImageHeader));
		CRC = LibISDB::CRC32MPEG2::Calc(e.second->GetData(), ImageHeader.DataSize, CRC);
		if (File.Write(&ImageHeader, sizeof(ImageHeader)) != sizeof(ImageHeader)
				|| File.Write(e.second->GetData(), ImageHeader.DataSize) != ImageHeader.DataSize
				|| File.Write(&CRC, sizeof(CRC)) != sizeof(CRC))
			goto OnError;
	}

	return true;

OnError:
	File.Close();
	::DeleteFile(pszFileName);
	return false;
}


bool CLogoManager::LoadLogoFile(LPCTSTR pszFileName)
{
	BlockLock Lock(m_Lock);

	LibISDB::FileStream File;

	if (!File.Open(
				pszFileName,
				LibISDB::FileStream::OpenFlag::Read |
				LibISDB::FileStream::OpenFlag::ShareRead |
				LibISDB::FileStream::OpenFlag::SequentialRead)) {
		TRACE(TEXT("CLogoManager::LoadLogoFile() : File open error \"{}\"\n"), pszFileName);
		return false;
	}

	LogoFileHeader FileHeader;
	if (File.Read(&FileHeader, sizeof(FileHeader)) != sizeof(FileHeader)
			|| std::memcmp(FileHeader.Type, LOGOFILEHEADER_TYPE, 8) != 0
			|| FileHeader.Version > LOGOFILEHEADER_VERSION
			|| FileHeader.NumImages == 0) {
		TRACE(TEXT("CLogoManager::LoadLogoFile() : File header error\n"));
		return false;
	}

	const DWORD ImageHeaderSize =
		FileHeader.Version == 0 ? sizeof(LogoImageHeader) : sizeof(LogoImageHeader2);
	BYTE Buffer[MAX_LOGO_BYTES];

	for (DWORD i = 0; i < FileHeader.NumImages; i++) {
		LogoImageHeader2 ImageHeader;

		if (File.Read(&ImageHeader, ImageHeaderSize) != ImageHeaderSize
				|| ImageHeader.LogoType > 0x05
				|| ImageHeader.DataSize <= PNG_SIGNATURE_BYTES
				|| ImageHeader.DataSize > MAX_LOGO_BYTES) {
			TRACE(TEXT("CLogoManager::LoadLogoFile() : Image header error\n"));
			return false;
		}

		DWORD CRC;
		if (File.Read(Buffer, ImageHeader.DataSize) != ImageHeader.DataSize
				|| std::memcmp(Buffer, PNG_SIGNATURE, PNG_SIGNATURE_BYTES) != 0
				|| File.Read(&CRC, sizeof(CRC)) != sizeof(CRC)
				|| CRC != LibISDB::CRC32MPEG2::Calc(
						Buffer, ImageHeader.DataSize,
						LibISDB::CRC32MPEG2::Calc(reinterpret_cast<const uint8_t*>(&ImageHeader), ImageHeaderSize))) {
			return false;
		}

		LibISDB::LogoDownloaderFilter::LogoData Data;
		Data.NetworkID = ImageHeader.NetworkID;
		Data.LogoID = ImageHeader.LogoID;
		Data.LogoVersion = ImageHeader.LogoVersion;
		Data.LogoType = ImageHeader.LogoType;
		Data.DataSize = ImageHeader.DataSize;
		Data.pData = Buffer;
		if (FileHeader.Version != 0 && ImageHeader.Time != 0) {
			// 以前のバージョンには時刻情報が壊れる不具合があったため、
			// 値が正常な範囲かチェックする
			// (2000年1月1日から2099年12月31日までを有効とみなしている)
			if (ImageHeader.Time >= 12591158400ULL && ImageHeader.Time < 15746918400ULL)
				Data.Time.FromLinearSeconds(ImageHeader.Time);
		}

		ULONGLONG Key = GetMapKey(Data.NetworkID, Data.LogoID, Data.LogoType);
		LogoMap::iterator itr = m_LogoMap.find(Key);
		if (itr != m_LogoMap.end()) {
			if (CompareLogoVersion(itr->second->GetLogoVersion(), Data.LogoVersion) < 0) {
				m_RetiredLogoList.push_back(std::move(itr->second));
				itr->second = std::make_unique<CLogoData>(&Data);
			}
		} else {
			m_LogoMap.emplace(Key, std::make_unique<CLogoData>(&Data));
		}
	}

	File.GetTime(nullptr, nullptr, &m_LogoFileLastWriteTime);

	return true;
}


bool CLogoManager::SaveLogoIDMap(LPCTSTR pszFileName)
{
	BlockLock Lock(m_Lock);

	if (m_LogoIDMap.empty())
		return true;

	// ファイルが読み込んだ時から更新されている場合読み込み直す
	// (複数起動して他のプロセスが更新した可能性があるため)
	if (m_LogoIDMapFileLastWriteTime.dwLowDateTime != 0
			|| m_LogoIDMapFileLastWriteTime.dwHighDateTime != 0) {
		WIN32_FILE_ATTRIBUTE_DATA AttributeData;
		if (::GetFileAttributesEx(pszFileName, GetFileExInfoStandard, &AttributeData)) {
			if (::CompareFileTime(&AttributeData.ftLastWriteTime, &m_LogoIDMapFileLastWriteTime) > 0) {
				TRACE(TEXT("CLogoManager::SaveLogoIDMap() : Reload file\n"));
				LoadLogoIDMap(pszFileName);
			}
		}
	}

	CIniFile File;
	if (!File.Open(pszFileName, CIniFile::OpenFlag::Write))
		return false;

	File.SelectSection(TEXT("LogoIDMap"));

	for (const auto &e : m_LogoIDMap) {
		TCHAR szKey[16], szText[16];

		StringFormat(szKey, TEXT("{:08X}"), e.first);
		StringFormat(szText, TEXT("{}"), e.second);
		File.SetValue(szKey, szText);
	}

	return true;
}


bool CLogoManager::LoadLogoIDMap(LPCTSTR pszFileName)
{
	BlockLock Lock(m_Lock);

	m_fLogoIDMapUpdated = false;

	WIN32_FILE_ATTRIBUTE_DATA AttributeData;
	if (::GetFileAttributesEx(pszFileName, GetFileExInfoStandard, &AttributeData)) {
		m_LogoIDMapFileLastWriteTime = AttributeData.ftLastWriteTime;
	}

	CIniFile File;
	if (File.Open(pszFileName, CIniFile::OpenFlag::Read)) {
		CIniFile::EntryArray Entries;
		if (File.GetSectionEntries(TEXT("LogoIDMap"), &Entries)) {
			for (const CIniFile::CEntry &Entry : Entries) {
				if (!Entry.Value.empty()) {
					if (std::all_of(
							Entry.Name.begin(), Entry.Name.end(),
							[](TCHAR c) -> bool { return std::_istxdigit(c) != 0; })) {
						m_LogoIDMap.emplace(
							std::_tcstoul(Entry.Name.c_str(), nullptr, 16),
							static_cast<WORD>(std::_tcstoul(Entry.Value.c_str(), nullptr, 10)));
					}
				}
			}
		}
	}

	return true;
}


HBITMAP CLogoManager::GetLogoBitmap(WORD NetworkID, WORD LogoID, BYTE LogoType)
{
	BlockLock Lock(m_Lock);
	CLogoData *pLogoData = FindLogoData(NetworkID, LogoID, LogoType);
	if (pLogoData == nullptr)
		return nullptr;
	return pLogoData->GetBitmap(&m_ImageCodec);
}


HBITMAP CLogoManager::GetAssociatedLogoBitmapUnlocked(WORD NetworkID, WORD ServiceID, BYTE LogoType)
{
	LogoIDMap::iterator itr = m_LogoIDMap.find(GetIDMapKey(NetworkID, ServiceID));
	if (itr != m_LogoIDMap.end()) {
		CLogoData *pLogoData = FindLogoData(NetworkID, itr->second, LogoType);
		if (pLogoData != nullptr) {
			HBITMAP hbm = pLogoData->GetBitmap(&m_ImageCodec);
			if (hbm != nullptr)
				return hbm;
		}
	}
	CustomLogoEntry *pCustom = FindOrLoadCustomLogo(NetworkID, ServiceID);
	if (pCustom != nullptr) {
		if (!pCustom->Bitmap.IsCreated() && pCustom->Image.IsCreated()) {
			HBITMAP hbm = pCustom->Image.CreateBitmap();
			if (hbm != nullptr)
				pCustom->Bitmap.Attach(hbm);
		}
		return pCustom->Bitmap.GetHandle();
	}
	return nullptr;
}


HBITMAP CLogoManager::GetAssociatedLogoBitmap(WORD NetworkID, WORD ServiceID, BYTE LogoType)
{
	BlockLock Lock(m_Lock);
	return GetAssociatedLogoBitmapUnlocked(NetworkID, ServiceID, LogoType);
}


HBITMAP CLogoManager::GetChannelLogoBitmap(const CChannelInfo &Channel, BYTE LogoType)
{
	BlockLock Lock(m_Lock);
	// Check user-assigned / custom logo first so UI logo assignments take immediate precedence
	CustomLogoEntry *pCustom = FindOrLoadCustomLogoByChannel(Channel);
	if (pCustom != nullptr) {
		if (!pCustom->Bitmap.IsCreated() && pCustom->Image.IsCreated()) {
			HBITMAP hbm = pCustom->Image.CreateBitmap();
			if (hbm != nullptr)
				pCustom->Bitmap.Attach(hbm);
		}
		if (pCustom->Bitmap.IsCreated())
			return pCustom->Bitmap.GetHandle();
	}
	const WORD NetworkID = Channel.GetNetworkID();
	const WORD ServiceID = Channel.GetServiceID();
	LogoIDMap::iterator itr = m_LogoIDMap.find(GetIDMapKey(NetworkID, ServiceID));
	if (itr != m_LogoIDMap.end()) {
		HBITMAP hbm = GetLogoBitmap(NetworkID, itr->second, LogoType);
		if (hbm != nullptr)
			return hbm;
	}
	return nullptr;
}


const Graphics::CImage *CLogoManager::GetLogoImage(WORD NetworkID, WORD LogoID, BYTE LogoType)
{
	BlockLock Lock(m_Lock);
	CLogoData *pLogoData = FindLogoData(NetworkID, LogoID, LogoType);
	if (pLogoData == nullptr)
		return nullptr;
	return pLogoData->GetImage(&m_ImageCodec);
}


const Graphics::CImage *CLogoManager::GetAssociatedLogoImage(WORD NetworkID, WORD ServiceID, BYTE LogoType)
{
	BlockLock Lock(m_Lock);
	LogoIDMap::iterator itr = m_LogoIDMap.find(GetIDMapKey(NetworkID, ServiceID));
	if (itr != m_LogoIDMap.end()) {
		const Graphics::CImage *pImage = GetLogoImage(NetworkID, itr->second, LogoType);
		if (pImage != nullptr)
			return pImage;
	}
	CustomLogoEntry *pCustom = FindOrLoadCustomLogo(NetworkID, ServiceID);
	if (pCustom != nullptr && pCustom->Image.IsCreated())
		return &pCustom->Image;
	return nullptr;
}


const Graphics::CImage *CLogoManager::GetChannelLogoImage(const CChannelInfo &Channel, BYTE LogoType)
{
	BlockLock Lock(m_Lock);
	CustomLogoEntry *pCustom = FindOrLoadCustomLogoByChannel(Channel);
	if (pCustom != nullptr && pCustom->Image.IsCreated())
		return &pCustom->Image;
	const WORD NetworkID = Channel.GetNetworkID();
	const WORD ServiceID = Channel.GetServiceID();
	LogoIDMap::iterator itr = m_LogoIDMap.find(GetIDMapKey(NetworkID, ServiceID));
	if (itr != m_LogoIDMap.end()) {
		const Graphics::CImage *pImage = GetLogoImage(NetworkID, itr->second, LogoType);
		if (pImage != nullptr)
			return pImage;
	}
	return nullptr;
}


HICON CLogoManager::CreateLogoIcon(WORD NetworkID, WORD ServiceID, int Width, int Height)
{
	if (Width < 1 || Height < 1)
		return nullptr;

	BlockLock Lock(m_Lock);

	const HBITMAP hbm = GetAssociatedLogoBitmapUnlocked(
		NetworkID, ServiceID,
		(Width <= 36 && Height <= 24) ? LOGOTYPE_SMALL : LOGOTYPE_BIG);
	if (hbm == nullptr)
		return nullptr;

	// 本来の比率より縦長にしている(見栄えのため)
	const int ImageWidth = Height * 16 / 10;
	const int ImageHeight = Width * 10 / 16;
	return CreateIconFromBitmap(
		hbm, Width, Height,
		std::min(Width, ImageWidth),
		std::min(Height, ImageHeight));
}


HICON CLogoManager::CreateChannelLogoIcon(const CChannelInfo &Channel, int Width, int Height)
{
	if (Width < 1 || Height < 1)
		return nullptr;

	BlockLock Lock(m_Lock);

	const HBITMAP hbm = GetChannelLogoBitmap(
		Channel,
		(Width <= 36 && Height <= 24) ? LOGOTYPE_SMALL : LOGOTYPE_BIG);
	if (hbm == nullptr)
		return nullptr;

	// 本来の比率より縦長にしている(見栄えのため)
	const int ImageWidth = Height * 16 / 10;
	const int ImageHeight = Width * 10 / 16;
	return CreateIconFromBitmap(
		hbm, Width, Height,
		std::min(Width, ImageWidth),
		std::min(Height, ImageHeight));
}


bool CLogoManager::SaveLogoIcon(
	WORD NetworkID, WORD ServiceID, BYTE LogoType,
	int Width, int Height, LPCTSTR pszFileName)
{
	if (Width < 1 || Height < 1 || IsStringEmpty(pszFileName))
		return false;

	BlockLock Lock(m_Lock);

	const HBITMAP hbm = GetAssociatedLogoBitmapUnlocked(NetworkID, ServiceID, LogoType);
	if (hbm == nullptr)
		return false;

	const int ImageWidth = Height * 16 / 10;
	const int ImageHeight = Width * 10 / 16;
	return SaveIconFromBitmap(
		pszFileName, hbm, Width, Height,
		std::min(Width, ImageWidth),
		std::min(Height, ImageHeight));
}


bool CLogoManager::IsLogoAvailable(WORD NetworkID, WORD ServiceID, BYTE LogoType) const
{
	BlockLock Lock(m_Lock);
	LogoIDMap::const_iterator itrID = m_LogoIDMap.find(GetIDMapKey(NetworkID, ServiceID));
	if (itrID != m_LogoIDMap.end()) {
		LogoMap::const_iterator itr = m_LogoMap.find(GetMapKey(NetworkID, itrID->second, LogoType));
		if (itr != m_LogoMap.end())
			return true;
	}
	CustomLogoEntry *pCustom = FindOrLoadCustomLogo(NetworkID, ServiceID);
	return pCustom != nullptr && pCustom->Image.IsCreated();
}


DWORD CLogoManager::GetAvailableLogoType(WORD NetworkID, WORD ServiceID) const
{
	BlockLock Lock(m_Lock);

	DWORD Flags = 0;
	LogoIDMap::const_iterator itrID = m_LogoIDMap.find(GetIDMapKey(NetworkID, ServiceID));
	if (itrID != m_LogoIDMap.end()) {
		const WORD LogoID = itrID->second;
		for (BYTE i = 0; i <= 5; i++) {
			LogoMap::const_iterator itrLogo = m_LogoMap.find(GetMapKey(NetworkID, LogoID, i));
			if (itrLogo != m_LogoMap.end())
				Flags |= 1 << i;
		}
	}
	if (Flags == 0) {
		CustomLogoEntry *pCustom = FindOrLoadCustomLogo(NetworkID, ServiceID);
		if (pCustom != nullptr && pCustom->Image.IsCreated())
			Flags = 0x3F;
	}
	return Flags;
}


bool CLogoManager::GetLogoInfo(WORD NetworkID, WORD ServiceID, BYTE LogoType, LogoInfo *pInfo) const
{
	if (pInfo == nullptr)
		return false;

	BlockLock Lock(m_Lock);

	auto itrID = m_LogoIDMap.find(GetIDMapKey(NetworkID, ServiceID));
	if (itrID == m_LogoIDMap.end())
		return false;
	auto itrLogo = m_LogoMap.find(GetMapKey(NetworkID, itrID->second, LogoType));
	if (itrLogo == m_LogoMap.end())
		return false;

	const CLogoData *pLogoData = itrLogo->second.get();

	pInfo->NetworkID = NetworkID;
	pInfo->LogoID = pLogoData->GetLogoID();
	pInfo->LogoVersion = pLogoData->GetLogoVersion();
	pInfo->LogoType = pLogoData->GetLogoType();
	LibISDB::DateTime Time;
	LibISDB::EPGTimeToUTCTime(pLogoData->GetTime(), &Time);
	const SYSTEMTIME st = Time.ToSYSTEMTIME();
	::SystemTimeToFileTime(&st, &pInfo->UpdatedTime);

	return true;
}


void CLogoManager::OnLogoDownloaded(const LibISDB::LogoDownloaderFilter::LogoData &Data)
{
	// 透明なロゴは除外
	if (Data.DataSize <= 93)
		return;

	BlockLock Lock(m_Lock);

	const ULONGLONG Key = GetMapKey(Data.NetworkID, Data.LogoID, Data.LogoType);
	LogoMap::iterator itr = m_LogoMap.find(Key);
	bool fUpdated = false, fDataUpdated = false;
	CLogoData *pLogoData;
	if (itr != m_LogoMap.end()) {
		const int VerCmp =
			m_fForceUpdate ?
				-1 :
				// バージョンが新しい場合のみ更新
				CompareLogoVersion(itr->second->GetLogoVersion(), Data.LogoVersion);
		if (VerCmp < 0
				|| (VerCmp == 0 && itr->second->GetTime() < Data.Time)) {
			// BS/CSはバージョンが共通のため、データを比較して更新を確認する
			if (Data.DataSize != itr->second->GetDataSize()
					|| std::memcmp(Data.pData, itr->second->GetData(), Data.DataSize) != 0) {
				TRACE(
					TEXT("Update logo data : NID {:04x} / Logo ID {:03x} / Type {:02x} / Version {:03x} -> {:03x}\n"),
					Data.NetworkID, Data.LogoID, Data.LogoType, itr->second->GetLogoVersion(), Data.LogoVersion);
				pLogoData = new CLogoData(&Data);
				m_RetiredLogoList.push_back(std::move(itr->second));
				itr->second.reset(pLogoData);
				fUpdated = true;
				fDataUpdated = true;
			} else if (VerCmp < 0 && itr->second->GetLogoVersion() != Data.LogoVersion) {
				itr->second->SetLogoVersion(Data.LogoVersion);
				fUpdated = true;
			}
		}
	} else {
		pLogoData = new CLogoData(&Data);
		m_LogoMap.emplace(Key, pLogoData);
		fUpdated = true;
		fDataUpdated = true;
	}

	if (fUpdated)
		m_fLogoUpdated = true;

	if (Data.ServiceList.size() > 0) {
		for (const auto &Service : Data.ServiceList) {
			SetLogoIDMap(Service.NetworkID, Service.ServiceID, Data.LogoID, fUpdated);
		}
	}

	if (fDataUpdated && (m_fSaveLogo || m_fSaveBmp)) {
		TCHAR szDirectory[MAX_PATH], szFileName[MAX_PATH];
		CFilePath FilePath;

		if (!GetAbsolutePath(m_LogoDirectory.c_str(), szDirectory, lengthof(szDirectory)))
			return;
		if (!::PathIsDirectory(szDirectory)) {
			// 一階層のみ自動的に作成
			if (!::CreateDirectory(szDirectory, nullptr)
					&& ::GetLastError() != ERROR_ALREADY_EXISTS)
				return;
		}
		if (m_fSaveLogo) {
			StringFormat(
				szFileName, TEXT("{:04X}_{:03X}_{:03X}_{:02X}"),
				Data.NetworkID, Data.LogoID, Data.LogoVersion, Data.LogoType);
			FilePath = szDirectory;
			FilePath.Append(szFileName);
			if (!FilePath.IsFileExists())
				pLogoData->SaveToFile(FilePath.c_str());
		}
		if (m_fSaveBmp) {
			StringFormat(
				szFileName, TEXT("{:04X}_{:03X}_{:03X}_{:02X}.bmp"),
				Data.NetworkID, Data.LogoID, Data.LogoVersion, Data.LogoType);
			FilePath = szDirectory;
			FilePath.Append(szFileName);
			if (!FilePath.IsFileExists())
				pLogoData->SaveBmpToFile(&m_ImageCodec, FilePath.c_str());
		}
	}
}


bool CLogoManager::SetLogoIDMap(WORD NetworkID, WORD ServiceID, WORD LogoID, bool fUpdate)
{
	const DWORD Key = GetIDMapKey(NetworkID, ServiceID);
	LogoIDMap::iterator i = m_LogoIDMap.find(Key);

	if (i == m_LogoIDMap.end()) {
		TRACE(
			TEXT("Logo ID mapped : NID {:04x} / SID {:04x} / Logo ID {:04x}\n"),
			NetworkID, ServiceID, LogoID);
		m_LogoIDMap.emplace(Key, LogoID);
		m_fLogoIDMapUpdated = true;
	} else if (fUpdate && i->second != LogoID) {
		TRACE(
			TEXT("Logo ID changed : NID {:04x} / SID {:04x} / Logo ID {:04x} -> {:04x}\n"),
			NetworkID, ServiceID, i->second, LogoID);
		i->second = LogoID;
		m_fLogoIDMapUpdated = true;
	} else {
		return false;
	}
	return true;
}


CLogoManager::CLogoData *CLogoManager::FindLogoData(WORD NetworkID, WORD LogoID, BYTE LogoType)
{
	ULONGLONG Key;
	LogoMap::iterator itr;

	if (LogoType == LOGOTYPE_SMALL || LogoType == LOGOTYPE_BIG) {
		static const BYTE SmallLogoPriority[] = {2, 0, 1, 5, 3, 4};
		static const BYTE BigLogoPriority[] = {5, 3, 4, 2, 0, 1};
		const BYTE *pPriority = LogoType == LOGOTYPE_SMALL ? SmallLogoPriority : BigLogoPriority;
		for (BYTE i = 0; i <= 5; i++) {
			Key = GetMapKey(NetworkID, LogoID, pPriority[i]);
			itr = m_LogoMap.find(Key);
			if (itr != m_LogoMap.end())
				break;
		}
		if (itr == m_LogoMap.end()) {
			// ファイルから読み込むロゴの種別に合わせたキーで登録する
			LogoType = pPriority[0];
			Key = GetMapKey(NetworkID, LogoID, LogoType);
		}
	} else {
		Key = GetMapKey(NetworkID, LogoID, LogoType);
		itr = m_LogoMap.find(Key);
	}

	if (itr == m_LogoMap.end()) {
		CLogoData *pLogoData = LoadLogoData(NetworkID, LogoID, LogoType);
		if (pLogoData != nullptr) {
			m_LogoMap.emplace(Key, pLogoData);
			m_fLogoUpdated = true;
			return pLogoData;
		}
		return nullptr;
	}

	return itr->second.get();
}


CLogoManager::CLogoData *CLogoManager::LoadLogoData(WORD NetworkID, WORD LogoID, BYTE LogoType)
{
	TCHAR szDirectory[MAX_PATH], szFileName[MAX_PATH], szMask[32];

	if (!GetAbsolutePath(m_LogoDirectory.c_str(), szDirectory, lengthof(szDirectory)))
		return nullptr;
	// 最もバージョンが新しいロゴを探す
	StringFormat(szMask, TEXT("{:04X}_{:03X}_\?\?\?_{:02X}"), NetworkID, LogoID, LogoType);
	if (::lstrlen(szDirectory) + 1 + ::lstrlen(szMask) >= lengthof(szFileName))
		return nullptr;
	::PathCombine(szFileName, szDirectory, szMask);
	WIN32_FIND_DATA fd;
	const HANDLE hFind = ::FindFirstFileEx(szFileName, FindExInfoBasic, &fd, FindExSearchNameMatch, nullptr, 0);
	if (hFind == INVALID_HANDLE_VALUE)
		return nullptr;
	int NewerVersion = -1;
	do {
		if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0) {
			// バージョンは16進数3桁で保存されている
			// (StrToIntEx の STIF_SUPPORT_HEX は "0x" が無いと10進数として解釈される)
			LPCTSTR pszVersion = &fd.cFileName[9];
			LPTSTR pEnd;
			const int Version = static_cast<int>(std::_tcstol(pszVersion, &pEnd, 16));
			if (pEnd == pszVersion + 3 && *pEnd == _T('_')) {
				if (Version > NewerVersion) {
					NewerVersion = Version;
					StringCopy(szFileName, fd.cFileName);
				}
			}
		}
	} while (::FindNextFile(hFind, &fd));
	::FindClose(hFind);
	if (NewerVersion < 0)
		return nullptr;

	// ロゴをファイルから読み込む
	::PathAppend(szDirectory, szFileName);
	const HANDLE hFile = ::CreateFile(
		szDirectory, GENERIC_READ, FILE_SHARE_READ, nullptr,
		OPEN_EXISTING, 0, nullptr);
	if (hFile == INVALID_HANDLE_VALUE)
		return nullptr;
	LARGE_INTEGER FileSize;
	if (!::GetFileSizeEx(hFile, &FileSize)
			|| FileSize.QuadPart < 64 || FileSize.QuadPart > 1024) {
		::CloseHandle(hFile);
		return nullptr;
	}
	std::unique_ptr<BYTE[]> Data(new BYTE[FileSize.LowPart]);
	DWORD Read;
	if (!::ReadFile(hFile, Data.get(), FileSize.LowPart, &Read, nullptr)
			|| Read != FileSize.LowPart
			|| std::memcmp(Data.get(), PNG_SIGNATURE, PNG_SIGNATURE_BYTES) != 0) {
		::CloseHandle(hFile);
		return nullptr;
	}
	::CloseHandle(hFile);
	LibISDB::LogoDownloaderFilter::LogoData LogoData;
	LogoData.NetworkID = NetworkID;
	LogoData.LogoID = LogoID;
	LogoData.LogoVersion = static_cast<uint16_t>(NewerVersion);
	LogoData.LogoType = LogoType;
	LogoData.DataSize = static_cast<uint16_t>(Read);
	LogoData.pData = Data.get();
	return new CLogoData(&LogoData);
}


namespace
{

String SanitizeLogoFileName(const String &Name)
{
	String Result;
	Result.reserve(Name.size());
	for (const TCHAR c : Name) {
		if (c == _T('\\') || c == _T('/') || c == _T(':') || c == _T('*')
				|| c == _T('?') || c == _T('"') || c == _T('<') || c == _T('>') || c == _T('|')) {
			Result += _T('_');
		} else {
			Result += c;
		}
	}
	StringUtility::Trim(Result, TEXT(" \t."));
	return Result;
}

String StripChannelSuffix(const String &Name)
{
	static const LPCTSTR SuffixList[] = {
		TEXT(" HD"),
		TEXT(" SD"),
		TEXT(" 1-SEG"),
		TEXT(" 1SEG"),
		TEXT(" ONE-SEG"),
		TEXT(" ONESEG"),
		TEXT(" MOVIL"),
		TEXT(" MÓVIL"),
		TEXT(" MOBILE"),
		TEXT(".HD"),
		TEXT("-HD"),
	};

	String Result = Name;
	StringUtility::Trim(Result, TEXT(" \t"));
	for (LPCTSTR pszSuffix : SuffixList) {
		const size_t SuffixLen = ::lstrlen(pszSuffix);
		if (Result.length() > SuffixLen) {
			if (::lstrcmpi(Result.c_str() + Result.length() - SuffixLen, pszSuffix) == 0) {
				Result.resize(Result.length() - SuffixLen);
				StringUtility::Trim(Result, TEXT(" \t"));
				break;
			}
		}
	}
	return Result;
}

} // anonymous namespace


CLogoManager::CustomLogoEntry *CLogoManager::FindOrLoadCustomLogo(WORD NetworkID, WORD ServiceID) const
{
	if (ServiceID == 0)
		return nullptr;

	const DWORD Key = GetIDMapKey(NetworkID, ServiceID);
	auto itr = m_CustomLogoMap.find(Key);
	if (itr != m_CustomLogoMap.end())
		return itr->second.get();

	// Collect candidate search directories (configured m_LogoDirectory, plus ".\Logos" fallback)
	std::vector<String> SearchDirs;
	TCHAR szDir[MAX_PATH];
	if (!m_LogoDirectory.empty() && GetAbsolutePath(m_LogoDirectory.c_str(), szDir, lengthof(szDir))) {
		if (::PathIsDirectory(szDir))
			SearchDirs.emplace_back(szDir);
	}
	if (GetAbsolutePath(TEXT(".\\Logos"), szDir, lengthof(szDir))) {
		if (::PathIsDirectory(szDir)) {
			bool fDup = false;
			for (const auto &d : SearchDirs) {
				if (::lstrcmpi(d.c_str(), szDir) == 0) {
					fDup = true;
					break;
				}
			}
			if (!fDup)
				SearchDirs.emplace_back(szDir);
		}
	}

	if (SearchDirs.empty())
		return nullptr;

	// Build candidate base filenames (without extension)
	std::vector<String> BaseNames;
	TCHAR szBuf[64];
	if (NetworkID != 0) {
		StringFormat(szBuf, TEXT("{:04X}_{:04X}"), NetworkID, ServiceID);
		BaseNames.emplace_back(szBuf);
	}
	StringFormat(szBuf, TEXT("{:04X}"), ServiceID);
	BaseNames.emplace_back(szBuf);
	StringFormat(szBuf, TEXT("{}"), ServiceID);
	BaseNames.emplace_back(szBuf);

	// Look up channel info for virtual channel number and channel name
	const CChannelInfo *pChInfo = nullptr;
	bool fHasChannelList = false;
	const auto &ChMgr = GetAppClass().ChannelManager;
	const CChannelList *pList = ChMgr.GetAllChannelList();
	if (pList == nullptr || pList->NumChannels() == 0)
		pList = ChMgr.GetCurrentChannelList();
	if (pList != nullptr && pList->NumChannels() > 0) {
		fHasChannelList = true;
		const int Index = pList->FindByIDs(NetworkID, 0, ServiceID, false);
		if (Index >= 0)
			pChInfo = pList->GetChannelInfo(Index);
	}

	if (pChInfo != nullptr) {
		if (pChInfo->GetChannelNo() > 0) {
			if (pChInfo->GetSubChannelNo() > 0) {
				StringFormat(szBuf, TEXT("{}.{}"), pChInfo->GetChannelNo(), pChInfo->GetSubChannelNo());
				BaseNames.emplace_back(szBuf);
				StringFormat(szBuf, TEXT("{}-{}"), pChInfo->GetChannelNo(), pChInfo->GetSubChannelNo());
				BaseNames.emplace_back(szBuf);
			} else {
				StringFormat(szBuf, TEXT("{}"), pChInfo->GetChannelNo());
				BaseNames.emplace_back(szBuf);
			}
		}

		if (!IsStringEmpty(pChInfo->GetName())) {
			const String CleanName = SanitizeLogoFileName(pChInfo->GetName());
			if (!CleanName.empty()) {
				BaseNames.push_back(CleanName);
				const String BaseName = SanitizeLogoFileName(StripChannelSuffix(pChInfo->GetName()));
				if (!BaseName.empty() && ::lstrcmpi(BaseName.c_str(), CleanName.c_str()) != 0)
					BaseNames.push_back(BaseName);
			}
		}
	}

	static const LPCTSTR Extensions[] = {
		TEXT(".png"),
		TEXT(".bmp"),
		TEXT(".jpg"),
		TEXT(".jpeg"),
	};

	for (const auto &Dir : SearchDirs) {
		for (const auto &Name : BaseNames) {
			for (LPCTSTR pszExt : Extensions) {
				TCHAR szPath[MAX_PATH];
				String FileName = Name + pszExt;
				if (::PathCombine(szPath, Dir.c_str(), FileName.c_str()) != nullptr
						&& ::PathFileExists(szPath)) {
					auto Entry = std::make_unique<CustomLogoEntry>();
					if (Entry->Image.LoadFromFile(szPath)) {
						CustomLogoEntry *pRet = Entry.get();
						m_CustomLogoMap.emplace(Key, std::move(Entry));
						return pRet;
					}
				}
			}
		}
	}

	// Only negatively cache once the channel list is loaded so channel-name lookup isn't skipped at startup
	if (fHasChannelList)
		m_CustomLogoMap.emplace(Key, nullptr);

	return nullptr;
}


CLogoManager::CustomLogoEntry *CLogoManager::FindOrLoadCustomLogoByChannel(const CChannelInfo &Channel) const
{
	TCHAR szKeyBuf[256];
	StringFormat(
		szKeyBuf, TEXT("{}.{}|{}|{:04X}_{:04X}"),
		Channel.GetChannelNo(), Channel.GetSubChannelNo(),
		IsStringEmpty(Channel.GetName()) ? TEXT("") : Channel.GetName(),
		Channel.GetNetworkID(), Channel.GetServiceID());
	const String Key(szKeyBuf);

	auto itr = m_ChannelLogoMap.find(Key);
	if (itr != m_ChannelLogoMap.end())
		return itr->second.get();

	std::vector<String> SearchDirs;
	TCHAR szDir[MAX_PATH];
	if (!m_LogoDirectory.empty() && GetAbsolutePath(m_LogoDirectory.c_str(), szDir, lengthof(szDir))) {
		if (::PathIsDirectory(szDir))
			SearchDirs.emplace_back(szDir);
	}
	if (GetAbsolutePath(TEXT(".\\Logos"), szDir, lengthof(szDir))) {
		if (::PathIsDirectory(szDir)) {
			bool fDup = false;
			for (const auto &d : SearchDirs) {
				if (::lstrcmpi(d.c_str(), szDir) == 0) {
					fDup = true;
					break;
				}
			}
			if (!fDup)
				SearchDirs.emplace_back(szDir);
		}
	}

	if (SearchDirs.empty())
		return nullptr;

	std::vector<String> BaseNames;
	TCHAR szBuf[64];

	// Prioritize virtual channel number and channel name so duplicate NID/SID encoders never collide
	if (Channel.GetChannelNo() > 0) {
		if (Channel.GetSubChannelNo() > 0) {
			StringFormat(szBuf, TEXT("{}.{}"), Channel.GetChannelNo(), Channel.GetSubChannelNo());
			BaseNames.emplace_back(szBuf);
			StringFormat(szBuf, TEXT("{}-{}"), Channel.GetChannelNo(), Channel.GetSubChannelNo());
			BaseNames.emplace_back(szBuf);
		} else {
			StringFormat(szBuf, TEXT("{}"), Channel.GetChannelNo());
			BaseNames.emplace_back(szBuf);
		}
	}

	if (!IsStringEmpty(Channel.GetName())) {
		const String CleanName = SanitizeLogoFileName(Channel.GetName());
		if (!CleanName.empty()) {
			BaseNames.push_back(CleanName);
			const String BaseName = SanitizeLogoFileName(StripChannelSuffix(Channel.GetName()));
			if (!BaseName.empty() && ::lstrcmpi(BaseName.c_str(), CleanName.c_str()) != 0)
				BaseNames.push_back(BaseName);
		}
	}

	const WORD NetworkID = Channel.GetNetworkID();
	const WORD ServiceID = Channel.GetServiceID();
	if (ServiceID != 0) {
		if (NetworkID != 0) {
			StringFormat(szBuf, TEXT("{:04X}_{:04X}"), NetworkID, ServiceID);
			BaseNames.emplace_back(szBuf);
		}
		StringFormat(szBuf, TEXT("{:04X}"), ServiceID);
		BaseNames.emplace_back(szBuf);
		StringFormat(szBuf, TEXT("{}"), ServiceID);
		BaseNames.emplace_back(szBuf);
	}

	static const LPCTSTR Extensions[] = {
		TEXT(".png"),
		TEXT(".bmp"),
		TEXT(".jpg"),
		TEXT(".jpeg"),
	};

	for (const auto &Dir : SearchDirs) {
		for (const auto &Name : BaseNames) {
			for (LPCTSTR pszExt : Extensions) {
				TCHAR szPath[MAX_PATH];
				String FileName = Name + pszExt;
				if (::PathCombine(szPath, Dir.c_str(), FileName.c_str()) != nullptr
						&& ::PathFileExists(szPath)) {
					auto Entry = std::make_unique<CustomLogoEntry>();
					if (Entry->Image.LoadFromFile(szPath)) {
						CustomLogoEntry *pRet = Entry.get();
						m_ChannelLogoMap.emplace(Key, std::move(Entry));
						return pRet;
					}
				}
			}
		}
	}

	m_ChannelLogoMap.emplace(Key, nullptr);
	return nullptr;
}


void CLogoManager::InvalidateCustomLogoCacheUnlocked()
{
	for (auto &Pair : m_CustomLogoMap) {
		if (Pair.second)
			m_RetiredCustomLogoList.push_back(std::move(Pair.second));
	}
	m_CustomLogoMap.clear();
	for (auto &Pair : m_ChannelLogoMap) {
		if (Pair.second)
			m_RetiredCustomLogoList.push_back(std::move(Pair.second));
	}
	m_ChannelLogoMap.clear();
}


void CLogoManager::InvalidateCustomLogoCache()
{
	BlockLock Lock(m_Lock);
	InvalidateCustomLogoCacheUnlocked();
}


bool CLogoManager::AssignChannelLogo(const CChannelInfo &Channel, LPCTSTR pszSourceImagePath)
{
	if (IsStringEmpty(pszSourceImagePath) || !::PathFileExists(pszSourceImagePath))
		return false;

	Graphics::CImage TestImage;
	if (!TestImage.LoadFromFile(pszSourceImagePath))
		return false;
	TestImage.Free();

	TCHAR szDir[MAX_PATH];
	LPCTSTR pszLogoDir = !m_LogoDirectory.empty() ? m_LogoDirectory.c_str() : TEXT(".\\Logo");
	if (!GetAbsolutePath(pszLogoDir, szDir, lengthof(szDir)))
		return false;
	if (!::PathIsDirectory(szDir)) {
		if (::SHCreateDirectoryEx(nullptr, szDir, nullptr) != ERROR_SUCCESS
				&& ::GetLastError() != ERROR_ALREADY_EXISTS)
			return false;
	}

	String BaseName;
	TCHAR szBuf[64];
	if (Channel.GetChannelNo() > 0 && Channel.GetSubChannelNo() > 0) {
		StringFormat(szBuf, TEXT("{}.{}"), Channel.GetChannelNo(), Channel.GetSubChannelNo());
		BaseName = szBuf;
	} else if (!IsStringEmpty(Channel.GetName())) {
		BaseName = SanitizeLogoFileName(Channel.GetName());
	}
	if (BaseName.empty() && Channel.GetChannelNo() > 0) {
		StringFormat(szBuf, TEXT("{}"), Channel.GetChannelNo());
		BaseName = szBuf;
	}
	if (BaseName.empty() && Channel.GetServiceID() != 0) {
		StringFormat(szBuf, TEXT("{:04X}_{:04X}"), Channel.GetNetworkID(), Channel.GetServiceID());
		BaseName = szBuf;
	}
	if (BaseName.empty())
		return false;

	LPCTSTR pszSrcExt = ::PathFindExtension(pszSourceImagePath);
	String DestExt = TEXT(".png");
	if (pszSrcExt != nullptr
			&& (::lstrcmpi(pszSrcExt, TEXT(".png")) == 0
				|| ::lstrcmpi(pszSrcExt, TEXT(".bmp")) == 0
				|| ::lstrcmpi(pszSrcExt, TEXT(".jpg")) == 0
				|| ::lstrcmpi(pszSrcExt, TEXT(".jpeg")) == 0)) {
		DestExt = pszSrcExt;
	}

	static const LPCTSTR Extensions[] = { TEXT(".png"), TEXT(".bmp"), TEXT(".jpg"), TEXT(".jpeg") };
	for (LPCTSTR pszExt : Extensions) {
		TCHAR szOld[MAX_PATH];
		String OldFile = BaseName + pszExt;
		if (::PathCombine(szOld, szDir, OldFile.c_str()) != nullptr
				&& ::PathFileExists(szOld)
				&& ::lstrcmpi(szOld, pszSourceImagePath) != 0) {
			::DeleteFile(szOld);
		}
	}

	TCHAR szDestPath[MAX_PATH];
	String DestFile = BaseName + DestExt;
	if (::PathCombine(szDestPath, szDir, DestFile.c_str()) == nullptr)
		return false;

	if (::lstrcmpi(szDestPath, pszSourceImagePath) != 0) {
		if (!::CopyFile(pszSourceImagePath, szDestPath, FALSE))
			return false;
	}

	{
		BlockLock Lock(m_Lock);
		InvalidateCustomLogoCacheUnlocked();
	}
	return true;
}


bool CLogoManager::RemoveChannelLogo(const CChannelInfo &Channel)
{
	std::vector<String> Dirs;
	TCHAR szDir[MAX_PATH];
	LPCTSTR pszLogoDir = !m_LogoDirectory.empty() ? m_LogoDirectory.c_str() : TEXT(".\\Logo");
	if (GetAbsolutePath(pszLogoDir, szDir, lengthof(szDir)) && ::PathIsDirectory(szDir))
		Dirs.emplace_back(szDir);
	if (GetAbsolutePath(TEXT(".\\Logos"), szDir, lengthof(szDir)) && ::PathIsDirectory(szDir))
		Dirs.emplace_back(szDir);

	std::vector<String> BaseNames;
	TCHAR szBuf[64];
	if (Channel.GetChannelNo() > 0) {
		if (Channel.GetSubChannelNo() > 0) {
			StringFormat(szBuf, TEXT("{}.{}"), Channel.GetChannelNo(), Channel.GetSubChannelNo());
			BaseNames.emplace_back(szBuf);
			StringFormat(szBuf, TEXT("{}-{}"), Channel.GetChannelNo(), Channel.GetSubChannelNo());
			BaseNames.emplace_back(szBuf);
		} else {
			StringFormat(szBuf, TEXT("{}"), Channel.GetChannelNo());
			BaseNames.emplace_back(szBuf);
		}
	}
	if (!IsStringEmpty(Channel.GetName())) {
		const String Clean = SanitizeLogoFileName(Channel.GetName());
		if (!Clean.empty())
			BaseNames.push_back(Clean);
	}
	if (Channel.GetServiceID() != 0 && Channel.GetNetworkID() != 0) {
		StringFormat(szBuf, TEXT("{:04X}_{:04X}"), Channel.GetNetworkID(), Channel.GetServiceID());
		BaseNames.emplace_back(szBuf);
	}

	static const LPCTSTR Extensions[] = { TEXT(".png"), TEXT(".bmp"), TEXT(".jpg"), TEXT(".jpeg") };
	bool fDeleted = false;
	for (const auto &Dir : Dirs) {
		for (const auto &Name : BaseNames) {
			for (LPCTSTR pszExt : Extensions) {
				TCHAR szPath[MAX_PATH];
				String File = Name + pszExt;
				if (::PathCombine(szPath, Dir.c_str(), File.c_str()) != nullptr
						&& ::PathFileExists(szPath)) {
					if (::DeleteFile(szPath))
						fDeleted = true;
				}
			}
		}
	}

	if (fDeleted) {
		BlockLock Lock(m_Lock);
		InvalidateCustomLogoCacheUnlocked();
	}
	return fDeleted;
}


bool CLogoManager::BrowseAndAssignChannelLogo(HWND hwndOwner, const CChannelInfo &Channel)
{
	OPENFILENAME ofn;
	TCHAR szFileName[MAX_PATH] = {};

	InitOpenFileName(&ofn);
	ofn.hwndOwner = hwndOwner;
	ofn.lpstrFilter =
		TEXT("Imágenes (*.png;*.bmp;*.jpg;*.jpeg)\0*.png;*.bmp;*.jpg;*.jpeg\0")
		TEXT("Todos los archivos\0*.*\0");
	ofn.lpstrFile = szFileName;
	ofn.nMaxFile = lengthof(szFileName);
	ofn.lpstrTitle = GetAppClass().LanguageManager.Translate(TEXT("Asignar logo del canal"));
	ofn.Flags = OFN_EXPLORER | OFN_HIDEREADONLY | OFN_FILEMUSTEXIST;

	if (!FileOpenDialog(&ofn))
		return false;

	if (!AssignChannelLogo(Channel, szFileName)) {
		::MessageBox(
			hwndOwner,
			GetAppClass().LanguageManager.Translate(TEXT("No se pudo cargar o guardar la imagen de logo seleccionada.")),
			TEXT("TVTest"),
			MB_OK | MB_ICONEXCLAMATION);
		return false;
	}

	GetAppClass().UICore.UpdateChannelLogos();
	return true;
}




CLogoManager::CLogoData::CLogoData(const LibISDB::LogoDownloaderFilter::LogoData *pData)
	: m_NetworkID(pData->NetworkID)
	, m_LogoID(pData->LogoID)
	, m_LogoVersion(pData->LogoVersion)
	, m_LogoType(pData->LogoType)
	, m_DataSize(pData->DataSize)
	, m_Time(pData->Time)
{
	m_Data = std::make_unique<BYTE[]>(pData->DataSize);
	std::memcpy(m_Data.get(), pData->pData, pData->DataSize);
}


CLogoManager::CLogoData::CLogoData(const CLogoData &Src)
{
	*this = Src;
}


CLogoManager::CLogoData &CLogoManager::CLogoData::operator=(const CLogoData &Src)
{
	if (&Src != this) {
		m_Image.Free();
		m_Bitmap.Destroy();
		m_NetworkID = Src.m_NetworkID;
		m_LogoID = Src.m_LogoID;
		m_LogoVersion = Src.m_LogoVersion;
		m_LogoType = Src.m_LogoType;
		m_DataSize = Src.m_DataSize;
		m_Data = std::make_unique<BYTE[]>(Src.m_DataSize);
		std::memcpy(m_Data.get(), Src.m_Data.get(), Src.m_DataSize);
		m_Time = Src.m_Time;
	}
	return *this;
}


HBITMAP CLogoManager::CLogoData::GetBitmap(CImageCodec *pCodec)
{
	if (!m_Bitmap.IsCreated()) {
		const HGLOBAL hDIB = pCodec->LoadAribPngFromMemory(m_Data.get(), m_DataSize);
		if (hDIB == nullptr)
			return nullptr;
		const BITMAPINFO *pbmi = static_cast<const BITMAPINFO*>(::GlobalLock(hDIB));
		if (pbmi != nullptr) {
			m_Bitmap.Create(pbmi, ::GlobalSize(hDIB));
			::GlobalUnlock(hDIB);
		}
		::GlobalFree(hDIB);
	}
	return m_Bitmap.GetHandle();
}


const Graphics::CImage *CLogoManager::CLogoData::GetImage(CImageCodec *pCodec)
{
	if (!m_Image.IsCreated()) {
		HBITMAP hbm = GetBitmap(pCodec);
		if (hbm == nullptr)
			return nullptr;
		if (!m_Image.CreateFromBitmap(hbm))
			return nullptr;
	}
	return &m_Image;
}


bool CLogoManager::CLogoData::SaveToFile(LPCTSTR pszFileName) const
{
	const HANDLE hFile = ::CreateFile(
		pszFileName, GENERIC_WRITE, FILE_SHARE_READ, nullptr,
		CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
	if (hFile == INVALID_HANDLE_VALUE)
		return false;
	DWORD Write;
	if (!WriteFile(hFile, m_Data.get(), m_DataSize, &Write, nullptr) || Write != m_DataSize) {
		::CloseHandle(hFile);
		return false;
	}
	::CloseHandle(hFile);
	return true;
}


bool CLogoManager::CLogoData::SaveBmpToFile(CImageCodec *pCodec, LPCTSTR pszFileName) const
{
	const HGLOBAL hDIB = pCodec->LoadAribPngFromMemory(m_Data.get(), m_DataSize);
	if (hDIB == nullptr)
		return false;
	const HANDLE hFile = ::CreateFile(pszFileName, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
	if (hFile == INVALID_HANDLE_VALUE) {
		::GlobalFree(hDIB);
		return false;
	}
	const BITMAPINFOHEADER *pbmih = static_cast<BITMAPINFOHEADER*>(::GlobalLock(hDIB));
	const DWORD InfoSize = static_cast<DWORD>(CalcDIBInfoSize(pbmih)), BitsSize = static_cast<DWORD>(CalcDIBBitsSize(pbmih));
	DWORD Write;
	BITMAPFILEHEADER bmfh;
	bmfh.bfType = 0x4D42;
	bmfh.bfSize = sizeof(BITMAPFILEHEADER) + InfoSize + BitsSize;
	bmfh.bfReserved1 = 0;
	bmfh.bfReserved2 = 0;
	bmfh.bfOffBits = sizeof(BITMAPFILEHEADER) + InfoSize;
	const bool fResult =
		::WriteFile(hFile, &bmfh, sizeof(bmfh), &Write, nullptr) && Write == sizeof(bmfh)
		&& ::WriteFile(hFile, pbmih, InfoSize + BitsSize, &Write, nullptr) && Write == InfoSize + BitsSize;
	::CloseHandle(hFile);
	::GlobalUnlock(hDIB);
	::GlobalFree(hDIB);
	return fResult;
}


} // namespace TVTest
