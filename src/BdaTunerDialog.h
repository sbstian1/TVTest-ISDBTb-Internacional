/*
  TVTest
  Copyright(c) 2008-2026 DBCTRADO / TVTest-ISDBTb-Internacional

  This program is free software; you can redistribute it and/or modify
  it under the terms of the GNU General Public License as published by
  the Free Software Foundation; either version 2 of the License, or
  (at your option) any later version.
*/

#ifndef TVTEST_BDA_TUNER_DIALOG_H
#define TVTEST_BDA_TUNER_DIALOG_H


#include "Dialog.h"
#include <vector>


namespace TVTest
{

	class CBdaTunerDialog
		: public CBasicDialog
	{
	public:
		struct BdaTunerInfo
		{
			String FriendlyName;
			String DevicePath;
			int DuplicateIndex = 0; // 0 = unique, 1..N = duplicate friendly name index (dual/multi tuner)
			bool IsDuplicate = false;
		};

		CBdaTunerDialog() = default;
		~CBdaTunerDialog() override;

		bool Show(HWND hwndOwner) override;

		// Returns the filename (e.g. "BonDriver_BDA.dll") of the generated BonDriver if OK
		LPCTSTR GetGeneratedDriverFileName() const { return m_GeneratedDriverFileName.c_str(); }

		static bool EnumerateBdaTuners(std::vector<BdaTunerInfo> *pList);

	private:
		std::vector<BdaTunerInfo> m_TunerList;
		String m_GeneratedDriverFileName;

		INT_PTR DlgProc(HWND hDlg, UINT uMsg, WPARAM wParam, LPARAM lParam) override;

		void RefreshTunerList(HWND hDlg);
		void UpdateSuggestedFileName(HWND hDlg);
		bool GenerateIniFile(HWND hDlg);
	};

} // namespace TVTest


#endif
