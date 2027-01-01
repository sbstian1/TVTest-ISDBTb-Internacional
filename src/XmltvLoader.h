/*
  TVTest
  Copyright(c) 2008-2026 DBCTRADO / TVTest-ISDBTb-Internacional

  This program is free software; you can redistribute it and/or modify
  it under the terms of the GNU General Public License as published by
  the Free Software Foundation; either version 2 of the License, or
  (at your option) any later version.
*/

#ifndef TVTEST_XMLTV_LOADER_H
#define TVTEST_XMLTV_LOADER_H


#include "LibISDB/LibISDB/EPG/EPGDatabase.hpp"
#include "ChannelList.h"
#include <vector>


namespace TVTest
{

	class CXmltvLoader
	{
	public:
		struct LoadResult
		{
			size_t ChannelsMatched = 0;
			size_t EventsAdded = 0;
		};

		// Collects known channels on the UI thread for safe background XMLTV loading.
		static void CollectKnownChannels(std::vector<CChannelInfo> *pChannels);

		// Loads XMLTV from a local file path or HTTP/HTTPS URL and merges into pEPGDatabase
		// using MergeFlag::NoOverwrite (live OTA EIT always takes priority).
		static bool LoadAndMerge(
			LPCTSTR pszSource,
			LibISDB::EPGDatabase *pEPGDatabase,
			HANDLE hAbortEvent = nullptr,
			LoadResult *pResult = nullptr,
			const std::vector<CChannelInfo> *pChannelSnapshot = nullptr);

		static bool IsHttpUrl(LPCTSTR pszSource);
	};

} // namespace TVTest


#endif
