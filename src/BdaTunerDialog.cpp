/*
  TVTest
  Copyright(c) 2008-2026 DBCTRADO / TVTest-ISDBTb-Internacional

  This program is free software; you can redistribute it and/or modify
  it under the terms of the GNU General Public License as published by
  the Free Software Foundation; either version 2 of the License, or
  (at your option) any later version.
*/

#include "stdafx.h"
#include "TVTest.h"
#include "AppMain.h"
#include "BdaTunerDialog.h"
#include "DialogUtil.h"
#include "resource.h"
#include <dshow.h>
#include <ks.h>
#include <ksmedia.h>
#include <bdamedia.h>
#include <map>
#include <sstream>
#include "Common/DebugDef.h"


namespace TVTest
{

namespace
{

struct CountryRfPreset
{
	LPCTSTR pszName;
	LPCTSTR pszComment;
	bool IncludeUhf;
	int UhfStart;
	int UhfEnd;
	bool SkipCh37;
	bool IncludeVhf;
	int VhfStart;
	int VhfEnd;
	bool IsJapanArib;
};

// Official ISDB-Tb (ABNT NBR 15601) and ISDB-T (ARIB) RF channel allocations
// ISDB-Tb center frequencies:
//   High VHF 7..13: 177.143 + (ch - 7) * 6.000 MHz
//   UHF 14..69:     473.143 + (ch - 14) * 6.000 MHz (Ch 37 = 608-614 MHz radio astronomy, skipped)
// ISDB-T Japan:
//   UHF 13..52:     473.143 + (ch - 13) * 6.000 MHz
const CountryRfPreset g_CountryPresets[] = {
	{ TEXT("Chile (ISDB-Tb: UHF 14-51 + VHF 7-13)"),               TEXT("ISDB-Tb Chile (SUBTEL)"),              true, 14, 51, true,  true,  7, 13, false },
	{ TEXT("Brasil (ISDB-Tb: UHF 14-51 + VHF 7-13)"),              TEXT("ISDB-Tb Brasil (ANATEL/ABNT)"),        true, 14, 51, true,  true,  7, 13, false },
	{ TEXT("Argentina (ISDB-Tb: UHF 14-51 + VHF 7-13)"),           TEXT("ISDB-Tb Argentina (ENACOM)"),           true, 14, 51, true,  true,  7, 13, false },
	{ TEXT("Uruguay (ISDB-Tb: UHF 14-51 + VHF 7-13)"),             TEXT("ISDB-Tb Uruguay (URSEC)"),              true, 14, 51, true,  true,  7, 13, false },
	{ TEXT("Perú (ISDB-Tb: UHF 14-51 + VHF 7-13)"),                TEXT("ISDB-Tb Peru (MTC)"),                   true, 14, 51, true,  true,  7, 13, false },
	{ TEXT("Ecuador (ISDB-Tb: UHF 14-51 + VHF 7-13)"),             TEXT("ISDB-Tb Ecuador (ARCOTEL)"),            true, 14, 51, true,  true,  7, 13, false },
	{ TEXT("Bolivia (ISDB-Tb: UHF 14-51 + VHF 7-13)"),             TEXT("ISDB-Tb Bolivia (ATT)"),                true, 14, 51, true,  true,  7, 13, false },
	{ TEXT("Paraguay (ISDB-Tb: UHF 14-51 + VHF 7-13)"),            TEXT("ISDB-Tb Paraguay (CONATEL)"),           true, 14, 51, true,  true,  7, 13, false },
	{ TEXT("Venezuela (ISDB-Tb: UHF 14-51 + VHF 7-13)"),           TEXT("ISDB-Tb Venezuela (CONATEL)"),          true, 14, 51, true,  true,  7, 13, false },
	{ TEXT("Centroamérica / Filipinas (ISDB-Tb: UHF 14-51)"),      TEXT("ISDB-Tb Central America / Philippines"),true, 14, 51, true,  false, 0,  0, false },
	{ TEXT("ISDB-Tb Completo (UHF 14-69 + VHF 7-13)"),             TEXT("ISDB-Tb Full Band (UHF 14-69 + VHF)"),  true, 14, 69, true,  true,  7, 13, false },
	{ TEXT("Japón (ISDB-T ARIB: UHF 13-52)"),                      TEXT("ISDB-T Japan (ARIB UHF 13-52)"),        true, 13, 52, false, false, 0,  0, true  },
};

std::string WideToUtf8(const String &Str)
{
	if (Str.empty())
		return {};
	const int Len = ::WideCharToMultiByte(
		CP_ACP, 0, Str.c_str(), static_cast<int>(Str.size()), nullptr, 0, nullptr, nullptr);
	if (Len <= 0)
		return {};
	std::string Out(static_cast<size_t>(Len), '\0');
	::WideCharToMultiByte(
		CP_ACP, 0, Str.c_str(), static_cast<int>(Str.size()), Out.data(), Len, nullptr, nullptr);
	return Out;
}

String SanitizeIniBaseName(const String &Name)
{
	String Out;
	for (TCHAR c : Name) {
		if ((c >= _T('A') && c <= _T('Z'))
				|| (c >= _T('a') && c <= _T('z'))
				|| (c >= _T('0') && c <= _T('9'))
				|| c == _T('_') || c == _T('-')) {
			Out += c;
		}
	}
	return Out;
}

} // namespace


CBdaTunerDialog::~CBdaTunerDialog()
{
	Destroy();
}


bool CBdaTunerDialog::Show(HWND hwndOwner)
{
	return ShowDialog(
		hwndOwner,
		GetAppClass().GetResourceInstance(),
		MAKEINTRESOURCE(IDD_BDATUNERSETUP)) == IDOK;
}


bool CBdaTunerDialog::EnumerateBdaTuners(std::vector<BdaTunerInfo> *pList)
{
	if (pList == nullptr)
		return false;
	pList->clear();

	ICreateDevEnum *pDevEnum = nullptr;
	HRESULT hr = ::CoCreateInstance(
		CLSID_SystemDeviceEnum, nullptr, CLSCTX_INPROC_SERVER,
		IID_PPV_ARGS(&pDevEnum));
	if (FAILED(hr) || pDevEnum == nullptr)
		return false;

	IEnumMoniker *pEnum = nullptr;
	hr = pDevEnum->CreateClassEnumerator(KSCATEGORY_BDA_NETWORK_TUNER, &pEnum, 0);
	if (hr == S_OK && pEnum != nullptr) {
		IMoniker *pMoniker = nullptr;
		while (pEnum->Next(1, &pMoniker, nullptr) == S_OK) {
			IPropertyBag *pPropBag = nullptr;
			if (SUCCEEDED(pMoniker->BindToStorage(nullptr, nullptr, IID_PPV_ARGS(&pPropBag))) && pPropBag != nullptr) {
				BdaTunerInfo Info;
				VARIANT var;
				::VariantInit(&var);
				if (SUCCEEDED(pPropBag->Read(L"FriendlyName", &var, nullptr)) && var.vt == VT_BSTR && var.bstrVal != nullptr) {
					Info.FriendlyName = var.bstrVal;
				}
				::VariantClear(&var);
				if (SUCCEEDED(pPropBag->Read(L"DevicePath", &var, nullptr)) && var.vt == VT_BSTR && var.bstrVal != nullptr) {
					Info.DevicePath = var.bstrVal;
				}
				::VariantClear(&var);
				pPropBag->Release();

				if (!Info.FriendlyName.empty() || !Info.DevicePath.empty())
					pList->push_back(std::move(Info));
			}
			pMoniker->Release();
		}
		pEnum->Release();
	}
	pDevEnum->Release();

	// Mark duplicate FriendlyNames (e.g. dual tuners like MyGica S2870 or TBS dual cards)
	std::map<String, int> NameCounts;
	for (const auto &Tuner : *pList)
		NameCounts[Tuner.FriendlyName]++;

	std::map<String, int> SeenCounts;
	for (auto &Tuner : *pList) {
		if (NameCounts[Tuner.FriendlyName] > 1) {
			Tuner.IsDuplicate = true;
			Tuner.DuplicateIndex = ++SeenCounts[Tuner.FriendlyName];
		}
	}

	return true;
}


void CBdaTunerDialog::RefreshTunerList(HWND hDlg)
{
	DlgComboBox_Clear(hDlg, IDC_BDATUNER_TUNERLIST);
	EnumerateBdaTuners(&m_TunerList);

	const auto &LangMgr = GetAppClass().LanguageManager;
	if (m_TunerList.empty()) {
		DlgComboBox_AddString(
			hDlg, IDC_BDATUNER_TUNERLIST,
			LangMgr.Translate(TEXT("<No se detectaron sintonizadores BDA en Windows>")));
		DlgComboBox_SetCurSel(hDlg, IDC_BDATUNER_TUNERLIST, 0);
		::SetDlgItemText(hDlg, IDC_BDATUNER_DEVICEPATH, TEXT(""));
		EnableDlgItem(hDlg, IDOK, false);
		return;
	}

	for (const auto &Tuner : m_TunerList) {
		String Label = Tuner.FriendlyName;
		if (Tuner.IsDuplicate) {
			TCHAR szIdx[32];
			StringFormat(szIdx, TEXT(" [Tuner #{}]"), Tuner.DuplicateIndex);
			Label += szIdx;
		}
		DlgComboBox_AddString(hDlg, IDC_BDATUNER_TUNERLIST, Label.c_str());
	}
	DlgComboBox_SetCurSel(hDlg, IDC_BDATUNER_TUNERLIST, 0);
	EnableDlgItem(hDlg, IDOK, true);
	UpdateSuggestedFileName(hDlg);
}


void CBdaTunerDialog::UpdateSuggestedFileName(HWND hDlg)
{
	const int Sel = static_cast<int>(DlgComboBox_GetCurSel(hDlg, IDC_BDATUNER_TUNERLIST));
	if (Sel < 0 || static_cast<size_t>(Sel) >= m_TunerList.size()) {
		::SetDlgItemText(hDlg, IDC_BDATUNER_DEVICEPATH, TEXT(""));
		::SetDlgItemText(hDlg, IDC_BDATUNER_FILENAME, TEXT("BonDriver_BDA"));
		return;
	}

	const BdaTunerInfo &Tuner = m_TunerList[Sel];
	::SetDlgItemText(hDlg, IDC_BDATUNER_DEVICEPATH, Tuner.DevicePath.c_str());

	if (Tuner.IsDuplicate && Tuner.DuplicateIndex > 1) {
		TCHAR szName[64];
		StringFormat(szName, TEXT("BonDriver_BDA_Tuner{}"), Tuner.DuplicateIndex);
		::SetDlgItemText(hDlg, IDC_BDATUNER_FILENAME, szName);
	} else {
		::SetDlgItemText(hDlg, IDC_BDATUNER_FILENAME, TEXT("BonDriver_BDA"));
	}
}


bool CBdaTunerDialog::GenerateIniFile(HWND hDlg)
{
	const int TunerSel = static_cast<int>(DlgComboBox_GetCurSel(hDlg, IDC_BDATUNER_TUNERLIST));
	if (TunerSel < 0 || static_cast<size_t>(TunerSel) >= m_TunerList.size())
		return false;

	const int PresetSel = static_cast<int>(DlgComboBox_GetCurSel(hDlg, IDC_BDATUNER_COUNTRY));
	if (PresetSel < 0 || PresetSel >= static_cast<int>(lengthof(g_CountryPresets)))
		return false;

	String BaseName;
	GetDlgItemString(hDlg, IDC_BDATUNER_FILENAME, &BaseName);
	// Strip optional .ini / .dll extension if user typed one
	if (BaseName.size() > 4
			&& (::lstrcmpi(BaseName.c_str() + BaseName.size() - 4, TEXT(".ini")) == 0
				|| ::lstrcmpi(BaseName.c_str() + BaseName.size() - 4, TEXT(".dll")) == 0)) {
		BaseName.resize(BaseName.size() - 4);
	}
	BaseName = SanitizeIniBaseName(BaseName);
	if (BaseName.empty())
		BaseName = TEXT("BonDriver_BDA");

	CAppMain &App = GetAppClass();
	String DriverDir;
	if (!App.CoreEngine.GetDriverDirectoryPath(&DriverDir) || DriverDir.empty())
		App.GetAppDirectory(&DriverDir);

	TCHAR szIniPath[MAX_PATH];
	String IniFileName = BaseName + TEXT(".ini");
	if (::PathCombine(szIniPath, DriverDir.c_str(), IniFileName.c_str()) == nullptr)
		return false;

	const auto &LangMgr = App.LanguageManager;
	if (::PathFileExists(szIniPath)) {
		String ConfirmMsg;
		StringVFormat(
			&ConfirmMsg,
			LangMgr.Translate(TEXT("El archivo \"{}\" ya existe.\n¿Desea sobrescribirlo?")),
			IniFileName);
		if (::MessageBox(hDlg, ConfirmMsg.c_str(), TEXT("BonDriver_BDA"), MB_YESNO | MB_ICONQUESTION) != IDYES)
			return false;
	}

	const BdaTunerInfo &Tuner = m_TunerList[TunerSel];
	const CountryRfPreset &Preset = g_CountryPresets[PresetSel];
	const bool fUseInstancePath = Tuner.IsDuplicate && !Tuner.DevicePath.empty();
	const bool fFastSwitch = DlgCheckBox_IsChecked(hDlg, IDC_BDATUNER_FASTSWITCH);

	std::ostringstream ss;
	ss << "[Tuner]\r\n";
	if (fUseInstancePath) {
		ss << "Guid0=" << WideToUtf8(Tuner.DevicePath) << "\r\n";
		ss << "FriendlyName0=" << WideToUtf8(Tuner.FriendlyName) << "\r\n";
		ss << "CheckDeviceInstancePath=YES\r\n";
	} else {
		ss << "Guid0=\r\n";
		ss << "FriendlyName0=" << WideToUtf8(Tuner.FriendlyName) << "\r\n";
		ss << "CheckDeviceInstancePath=NO\r\n";
	}
	ss << "Name=\"ISDB-T\"\r\n";
	ss << "DVBSystemType=\"DVB-T\"\r\n";
	ss << "DefaultNetwork=\"UHF/CATV\"\r\n";
	if (fFastSwitch) {
		ss << "SignalLockedJudgeType=\"ALWAYS\"\r\n";
		ss << "ChannelLockWait=0\r\n";
		ss << "ChannelLockWaitDelay=0\r\n";
		ss << "ChannelLockWaitRetry=0\r\n";
		ss << "WatchDogSignalLocked=0\r\n";
		ss << "WatchDogBitRate=0\r\n";
		ss << "ReOpenWhenGiveUpReLock=0\r\n";
	} else {
		ss << "SignalLockedJudgeType=\"SIGNAL\"\r\n";
		ss << "ChannelLockWait=500\r\n";
		ss << "ChannelLockWaitDelay=100\r\n";
		ss << "ChannelLockWaitRetry=2\r\n";
		ss << "WatchDogSignalLocked=0\r\n";
		ss << "WatchDogBitRate=0\r\n";
		ss << "ReOpenWhenGiveUpReLock=0\r\n";
	}
	ss << "\r\n[BonDriver]\r\n";
	ss << "DebugLog=0\r\n";
	ss << "AlwaysAnswerLocked=" << (fFastSwitch ? "YES" : "NO") << "\r\n";
	ss << "ThreadPriorityStream=\"THREAD_PRIORITY_HIGHEST\"\r\n";
	ss << "SizeOfDataPerWait=37600\r\n";
	ss << "MaxCountOfDataPerWait=64\r\n";
	ss << "WaitTime=" << (fFastSwitch ? "1" : "10") << "\r\n";
	ss << "\r\n[Channel]\r\n";
	ss << "ReserveUnusedCh=NO\r\n\r\n";

	int SpaceIdx = 0;
	if (Preset.IncludeUhf) {
		ss << "; " << WideToUtf8(Preset.pszComment) << "\r\n";
		char szSpace[32];
		std::snprintf(szSpace, sizeof(szSpace), "[TuningSpace%02d]\r\n", SpaceIdx++);
		ss << szSpace;
		ss << "TuningSpaceName=\"UHF\"\r\n";
		int ChIdx = 0;
		for (int ch = Preset.UhfStart; ch <= Preset.UhfEnd; ch++) {
			if (Preset.SkipCh37 && ch == 37) {
				ss << "; Canal UHF 37 (608-614 MHz) reservado para radioastronomia\r\n";
				continue;
			}
			const double Freq = Preset.IsJapanArib
				? (473.143 + (ch - 13) * 6.0)
				: (473.143 + (ch - 14) * 6.0);
			char szLine[96];
			std::snprintf(szLine, sizeof(szLine), "CH%03d=0,%.3f, ,0,UHF %d\r\n", ChIdx++, Freq, ch);
			ss << szLine;
		}
		ss << "\r\n";
	}

	if (Preset.IncludeVhf) {
		char szSpace[32];
		std::snprintf(szSpace, sizeof(szSpace), "[TuningSpace%02d]\r\n", SpaceIdx++);
		ss << szSpace;
		ss << "TuningSpaceName=\"VHF\"\r\n";
		int ChIdx = 0;
		for (int ch = Preset.VhfStart; ch <= Preset.VhfEnd; ch++) {
			const double Freq = 177.143 + (ch - 7) * 6.0;
			char szLine[96];
			std::snprintf(szLine, sizeof(szLine), "CH%03d=0,%.3f, ,0,VHF %d\r\n", ChIdx++, Freq, ch);
			ss << szLine;
		}
		ss << "\r\n";
	}

	const std::string Content = ss.str();
	const HANDLE hFile = ::CreateFile(
		szIniPath, GENERIC_WRITE, 0, nullptr,
		CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
	if (hFile == INVALID_HANDLE_VALUE) {
		::MessageBox(
			hDlg,
			LangMgr.Translate(TEXT("No se pudo escribir el archivo .ini en la carpeta de BonDriver.")),
			TEXT("BonDriver_BDA"),
			MB_OK | MB_ICONERROR);
		return false;
	}
	DWORD Written = 0;
	const BOOL fWrote = ::WriteFile(
		hFile, Content.data(), static_cast<DWORD>(Content.size()), &Written, nullptr);
	::CloseHandle(hFile);
	if (!fWrote || Written != Content.size())
		return false;

	// If creating a custom-named dual-tuner INI (e.g. BonDriver_BDA_Tuner2.ini),
	// copy BonDriver_BDA.dll -> BonDriver_BDA_Tuner2.dll automatically when present.
	String DllFileName = BaseName + TEXT(".dll");
	TCHAR szDestDll[MAX_PATH], szSrcDll[MAX_PATH];
	if (::PathCombine(szDestDll, DriverDir.c_str(), DllFileName.c_str()) != nullptr
			&& !::PathFileExists(szDestDll)
			&& ::PathCombine(szSrcDll, DriverDir.c_str(), TEXT("BonDriver_BDA.dll")) != nullptr
			&& ::PathFileExists(szSrcDll)) {
		::CopyFile(szSrcDll, szDestDll, TRUE);
	}

	m_GeneratedDriverFileName = DllFileName;

	// Refresh DriverManager so newly created DLLs appear immediately
	App.DriverManager.Find(DriverDir.c_str());

	String DoneMsg;
	if (::PathFileExists(szDestDll)) {
		StringVFormat(
			&DoneMsg,
			LangMgr.Translate(TEXT("Se generó \"{}\" correctamente.\nAhora puede seleccionar \"{}\" y escanear canales.")),
			IniFileName, DllFileName);
	} else {
		StringVFormat(
			&DoneMsg,
			LangMgr.Translate(TEXT("Se generó \"{}\" correctamente.\nColoque \"{}\" en la misma carpeta para utilizar este sintonizador.")),
			IniFileName, DllFileName);
	}
	::MessageBox(hDlg, DoneMsg.c_str(), TEXT("BonDriver_BDA"), MB_OK | MB_ICONINFORMATION);
	return true;
}


INT_PTR CBdaTunerDialog::DlgProc(HWND hDlg, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
	switch (uMsg) {
	case WM_INITDIALOG:
		{
			for (const auto &Preset : g_CountryPresets) {
				DlgComboBox_AddString(
					hDlg, IDC_BDATUNER_COUNTRY,
					GetAppClass().LanguageManager.Translate(Preset.pszName));
			}
			DlgComboBox_SetCurSel(hDlg, IDC_BDATUNER_COUNTRY, 0);
			DlgCheckBox_Check(hDlg, IDC_BDATUNER_FASTSWITCH, true);
			::SendDlgItemMessage(hDlg, IDC_BDATUNER_FILENAME, EM_LIMITTEXT, 64, 0);
			RefreshTunerList(hDlg);
			AdjustDialogPos(::GetParent(hDlg), hDlg);
		}
		return TRUE;

	case WM_COMMAND:
		switch (LOWORD(wParam)) {
		case IDC_BDATUNER_TUNERLIST:
			if (HIWORD(wParam) == CBN_SELCHANGE)
				UpdateSuggestedFileName(hDlg);
			return TRUE;

		case IDC_BDATUNER_REFRESH:
			RefreshTunerList(hDlg);
			return TRUE;

		case IDOK:
			if (GenerateIniFile(hDlg))
				::EndDialog(hDlg, IDOK);
			return TRUE;

		case IDCANCEL:
			::EndDialog(hDlg, IDCANCEL);
			return TRUE;
		}
		return TRUE;
	}

	return FALSE;
}


} // namespace TVTest
