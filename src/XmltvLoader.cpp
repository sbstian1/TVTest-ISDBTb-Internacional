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
#include "XmltvLoader.h"
#include "LibISDB/LibISDB/Base/ARIBTime.hpp"
#include <winhttp.h>
#include <algorithm>
#include <cwctype>
#include <map>
#include <string>
#include <vector>
#include "Common/DebugDef.h"

#pragma comment(lib, "Winhttp.lib")


namespace TVTest
{

namespace
{

constexpr size_t MAX_XMLTV_BYTES = 64u * 1024u * 1024u; // 64 MiB safety cap
constexpr LibISDB::EventInfo::SourceIDType XMLTV_SOURCE_ID = 3;

bool IsAborted(HANDLE hAbortEvent)
{
	return hAbortEvent != nullptr && ::WaitForSingleObject(hAbortEvent, 0) == WAIT_OBJECT_0;
}

bool ReadLocalFile(LPCTSTR pszPath, std::string *pOutBytes, HANDLE hAbortEvent)
{
	const HANDLE hFile = ::CreateFile(
		pszPath, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
		nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
	if (hFile == INVALID_HANDLE_VALUE)
		return false;

	LARGE_INTEGER FileSize{};
	if (!::GetFileSizeEx(hFile, &FileSize) || FileSize.QuadPart <= 0
			|| static_cast<uint64_t>(FileSize.QuadPart) > MAX_XMLTV_BYTES) {
		::CloseHandle(hFile);
		return false;
	}

	pOutBytes->resize(static_cast<size_t>(FileSize.QuadPart));
	size_t TotalRead = 0;
	while (TotalRead < pOutBytes->size()) {
		if (IsAborted(hAbortEvent)) {
			::CloseHandle(hFile);
			return false;
		}
		const DWORD ToRead = static_cast<DWORD>(
			std::min<size_t>(pOutBytes->size() - TotalRead, 1024u * 1024u));
		DWORD Read = 0;
		if (!::ReadFile(hFile, pOutBytes->data() + TotalRead, ToRead, &Read, nullptr) || Read == 0)
			break;
		TotalRead += Read;
	}
	::CloseHandle(hFile);
	pOutBytes->resize(TotalRead);
	return !pOutBytes->empty();
}

bool DownloadHttpUrl(LPCTSTR pszUrl, std::string *pOutBytes, HANDLE hAbortEvent)
{
	URL_COMPONENTS uc{};
	uc.dwStructSize = sizeof(uc);
	WCHAR szHost[256] = {};
	WCHAR szPath[2048] = {};
	uc.lpszHostName = szHost;
	uc.dwHostNameLength = static_cast<DWORD>(std::size(szHost));
	uc.lpszUrlPath = szPath;
	uc.dwUrlPathLength = static_cast<DWORD>(std::size(szPath));
	if (!::WinHttpCrackUrl(pszUrl, 0, 0, &uc))
		return false;

	const HINTERNET hSession = ::WinHttpOpen(
		L"TVTest-ISDBTb/1.0",
		WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
		WINHTTP_NO_PROXY_NAME,
		WINHTTP_NO_PROXY_BYPASS,
		0);
	if (hSession == nullptr)
		return false;

	::WinHttpSetTimeouts(hSession, 15000, 15000, 15000, 15000);

	bool fSuccess = false;
	const HINTERNET hConnect = ::WinHttpConnect(hSession, szHost, uc.nPort, 0);
	if (hConnect != nullptr) {
		const DWORD Flags = (uc.nScheme == INTERNET_SCHEME_HTTPS) ? WINHTTP_FLAG_SECURE : 0;
		const HINTERNET hRequest = ::WinHttpOpenRequest(
			hConnect, L"GET", szPath[0] != L'\0' ? szPath : L"/",
			nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, Flags);
		if (hRequest != nullptr) {
			if (::WinHttpSendRequest(hRequest, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
					WINHTTP_NO_REQUEST_DATA, 0, 0, 0)
					&& ::WinHttpReceiveResponse(hRequest, nullptr)) {
				DWORD StatusCode = 0;
				DWORD StatusSize = sizeof(StatusCode);
				if (::WinHttpQueryHeaders(
						hRequest, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
						WINHTTP_HEADER_NAME_BY_INDEX, &StatusCode, &StatusSize, WINHTTP_NO_HEADER_INDEX)
						&& StatusCode >= 200 && StatusCode < 300) {
					pOutBytes->clear();
					char Buf[32768];
					while (!IsAborted(hAbortEvent)) {
						DWORD Avail = 0;
						if (!::WinHttpQueryDataAvailable(hRequest, &Avail))
							break;
						if (Avail == 0) {
							fSuccess = !pOutBytes->empty();
							break;
						}
						if (pOutBytes->size() + Avail > MAX_XMLTV_BYTES) {
							fSuccess = false;
							break;
						}
						const DWORD ToRead = std::min<DWORD>(Avail, static_cast<DWORD>(sizeof(Buf)));
						DWORD Read = 0;
						if (!::WinHttpReadData(hRequest, Buf, ToRead, &Read) || Read == 0)
							break;
						pOutBytes->append(Buf, Read);
					}
				}
			}
			::WinHttpCloseHandle(hRequest);
		}
		::WinHttpCloseHandle(hConnect);
	}
	::WinHttpCloseHandle(hSession);
	return fSuccess;
}

std::wstring DecodeRawXmlToWide(const std::string &Raw)
{
	if (Raw.empty())
		return {};

	// UTF-16 LE BOM
	if (Raw.size() >= 2 && static_cast<uint8_t>(Raw[0]) == 0xFF && static_cast<uint8_t>(Raw[1]) == 0xFE) {
		const size_t Count = (Raw.size() - 2) / 2;
		std::wstring Out(Count, L'\0');
		std::memcpy(Out.data(), Raw.data() + 2, Count * 2);
		return Out;
	}

	UINT CodePage = CP_UTF8;
	size_t Offset = 0;
	if (Raw.size() >= 3
			&& static_cast<uint8_t>(Raw[0]) == 0xEF
			&& static_cast<uint8_t>(Raw[1]) == 0xBB
			&& static_cast<uint8_t>(Raw[2]) == 0xBF) {
		Offset = 3;
	} else {
		// Inspect <?xml ... encoding="..."?> header
		const size_t HeadLen = std::min<size_t>(Raw.size(), 256);
		std::string Head = Raw.substr(0, HeadLen);
		std::transform(Head.begin(), Head.end(), Head.begin(), [](unsigned char c) {
			return static_cast<char>(std::tolower(c));
		});
		const size_t EncPos = Head.find("encoding=");
		if (EncPos != std::string::npos) {
			if (Head.find("8859-15", EncPos) != std::string::npos)
				CodePage = 28605;
			else if (Head.find("8859-1", EncPos) != std::string::npos)
				CodePage = 28591;
			else if (Head.find("1252", EncPos) != std::string::npos)
				CodePage = 1252;
		}
	}

	const char *pSrc = Raw.data() + Offset;
	const int SrcLen = static_cast<int>(Raw.size() - Offset);
	int WideLen = ::MultiByteToWideChar(CodePage, CodePage == CP_UTF8 ? MB_ERR_INVALID_CHARS : 0, pSrc, SrcLen, nullptr, 0);
	if (WideLen <= 0 && CodePage == CP_UTF8) {
		CodePage = 28605; // Fallback ISO-8859-15
		WideLen = ::MultiByteToWideChar(CodePage, 0, pSrc, SrcLen, nullptr, 0);
	}
	if (WideLen <= 0)
		return {};

	std::wstring Out(static_cast<size_t>(WideLen), L'\0');
	::MultiByteToWideChar(CodePage, 0, pSrc, SrcLen, Out.data(), WideLen);
	return Out;
}

std::wstring UnescapeXml(std::wstring_view Src)
{
	std::wstring Out;
	Out.reserve(Src.size());
	for (size_t i = 0; i < Src.size(); ) {
		if (Src[i] == L'&') {
			const size_t Semi = Src.find(L';', i + 1);
			if (Semi != std::wstring_view::npos && Semi - i <= 12) {
				const std::wstring_view Ent = Src.substr(i + 1, Semi - i - 1);
				if (Ent == L"amp")       { Out += L'&';  i = Semi + 1; continue; }
				if (Ent == L"lt")        { Out += L'<';  i = Semi + 1; continue; }
				if (Ent == L"gt")        { Out += L'>';  i = Semi + 1; continue; }
				if (Ent == L"quot")      { Out += L'"';  i = Semi + 1; continue; }
				if (Ent == L"apos")      { Out += L'\''; i = Semi + 1; continue; }
				if (!Ent.empty() && Ent[0] == L'#') {
					unsigned long Code = 0;
					bool fOk = false;
					if (Ent.size() > 2 && (Ent[1] == L'x' || Ent[1] == L'X')) {
						fOk = true;
						for (size_t k = 2; k < Ent.size(); k++) {
							const wchar_t c = Ent[k];
							Code <<= 4;
							if (c >= L'0' && c <= L'9') Code |= (c - L'0');
							else if (c >= L'a' && c <= L'f') Code |= (c - L'a' + 10);
							else if (c >= L'A' && c <= L'F') Code |= (c - L'A' + 10);
							else { fOk = false; break; }
						}
					} else if (Ent.size() > 1) {
						fOk = true;
						for (size_t k = 1; k < Ent.size(); k++) {
							const wchar_t c = Ent[k];
							if (c >= L'0' && c <= L'9') Code = Code * 10 + (c - L'0');
							else { fOk = false; break; }
						}
					}
					if (fOk && Code > 0 && Code <= 0xFFFF) {
						Out += static_cast<wchar_t>(Code);
						i = Semi + 1;
						continue;
					}
				}
			}
		}
		Out += Src[i++];
	}
	return Out;
}

std::wstring TrimWide(std::wstring_view s)
{
	size_t a = 0;
	while (a < s.size() && std::iswspace(s[a])) a++;
	size_t b = s.size();
	while (b > a && std::iswspace(s[b - 1])) b--;
	return std::wstring(s.substr(a, b - a));
}

bool ExtractAttr(std::wstring_view TagHeader, std::wstring_view AttrName, std::wstring *pOut)
{
	size_t Pos = 0;
	while ((Pos = TagHeader.find(AttrName, Pos)) != std::wstring_view::npos) {
		const bool LeftOk = (Pos == 0 || std::iswspace(TagHeader[Pos - 1]));
		size_t After = Pos + AttrName.size();
		while (After < TagHeader.size() && std::iswspace(TagHeader[After])) After++;
		if (LeftOk && After < TagHeader.size() && TagHeader[After] == L'=') {
			After++;
			while (After < TagHeader.size() && std::iswspace(TagHeader[After])) After++;
			if (After < TagHeader.size() && (TagHeader[After] == L'"' || TagHeader[After] == L'\'')) {
				const wchar_t Quote = TagHeader[After++];
				const size_t End = TagHeader.find(Quote, After);
				if (End != std::wstring_view::npos) {
					*pOut = UnescapeXml(TagHeader.substr(After, End - After));
					return true;
				}
			}
		}
		Pos += AttrName.size();
	}
	return false;
}

bool ExtractChildText(std::wstring_view Body, std::wstring_view TagName, std::wstring *pOut)
{
	std::wstring OpenPrefix = L"<";
	OpenPrefix += TagName;
	std::wstring CloseTag = L"</";
	CloseTag += TagName;
	CloseTag += L">";

	size_t Pos = 0;
	while ((Pos = Body.find(OpenPrefix, Pos)) != std::wstring_view::npos) {
		const size_t AfterName = Pos + OpenPrefix.size();
		if (AfterName < Body.size()
				&& (Body[AfterName] == L'>' || std::iswspace(Body[AfterName]) || Body[AfterName] == L'/')) {
			const size_t TagEnd = Body.find(L'>', AfterName);
			if (TagEnd == std::wstring_view::npos)
				return false;
			if (Body[TagEnd - 1] == L'/') {
				Pos = TagEnd + 1;
				continue;
			}
			const size_t ClosePos = Body.find(CloseTag, TagEnd + 1);
			if (ClosePos == std::wstring_view::npos)
				return false;
			*pOut = TrimWide(UnescapeXml(Body.substr(TagEnd + 1, ClosePos - (TagEnd + 1))));
			return !pOut->empty();
		}
		Pos = AfterName;
	}
	return false;
}

// Parse XMLTV timestamp "YYYYMMDDHHMMSS [+/-HHMM]" -> LibISDB EPG DateTime
bool ParseXmltvTimestamp(std::wstring_view Str, LibISDB::DateTime *pEpgTime)
{
	auto Digits = [&](size_t Off, size_t Len, int *pVal) -> bool {
		if (Off + Len > Str.size())
			return false;
		int v = 0;
		for (size_t i = 0; i < Len; i++) {
			const wchar_t c = Str[Off + i];
			if (c < L'0' || c > L'9')
				return false;
			v = v * 10 + (c - L'0');
		}
		*pVal = v;
		return true;
	};

	// Skip leading spaces
	while (!Str.empty() && std::iswspace(Str.front())) Str.remove_prefix(1);
	if (Str.size() < 12)
		return false;

	int Year = 0, Month = 0, Day = 0, Hour = 0, Min = 0, Sec = 0;
	if (!Digits(0, 4, &Year) || !Digits(4, 2, &Month) || !Digits(6, 2, &Day)
			|| !Digits(8, 2, &Hour) || !Digits(10, 2, &Min))
		return false;
	if (Str.size() >= 14 && Str[12] >= L'0' && Str[12] <= L'9')
		Digits(12, 2, &Sec);

	LibISDB::DateTime Dt;
	Dt.Year = Year;
	Dt.Month = Month;
	Dt.Day = Day;
	Dt.Hour = Hour;
	Dt.Minute = Min;
	Dt.Second = Sec;
	Dt.Millisecond = 0;
	Dt.SetDayOfWeek();
	if (!Dt.IsValid())
		return false;

	// Parse optional timezone offset (+/-HHMM or Z)
	size_t TzPos = 12;
	if (Str.size() >= 14 && Str[12] >= L'0' && Str[12] <= L'9')
		TzPos = 14;
	while (TzPos < Str.size() && std::iswspace(Str[TzPos])) TzPos++;

	if (TzPos < Str.size() && (Str[TzPos] == L'+' || Str[TzPos] == L'-')) {
		const int Sign = (Str[TzPos] == L'+') ? 1 : -1;
		int OffH = 0, OffM = 0;
		if (Digits(TzPos + 1, 2, &OffH) && Digits(TzPos + 3, 2, &OffM)) {
			// Local time = UTC + Offset -> UTC = Local - Offset
			const long OffsetSec = static_cast<long>(Sign) * (OffH * 3600L + OffM * 60L);
			Dt.OffsetSeconds(-OffsetSec);
			return LibISDB::UTCTimeToEPGTime(Dt, pEpgTime);
		}
	} else if (TzPos < Str.size() && (Str[TzPos] == L'Z' || Str[TzPos] == L'z')) {
		return LibISDB::UTCTimeToEPGTime(Dt, pEpgTime);
	}

	// No explicit timezone: assume local machine time (matches ISDB-Tb broadcast local time)
	*pEpgTime = Dt;
	return true;
}

std::wstring NormalizeChannelKey(std::wstring_view Input)
{
	std::wstring Out;
	Out.reserve(Input.size());
	for (wchar_t c : Input) {
		switch (c) {
		case L'á': case L'à': case L'â': case L'ã': case L'ä':
		case L'Á': case L'À': case L'Â': case L'Ã': case L'Ä': c = L'a'; break;
		case L'é': case L'è': case L'ê': case L'ë':
		case L'É': case L'È': case L'Ê': case L'Ë': c = L'e'; break;
		case L'í': case L'ì': case L'î': case L'ï':
		case L'Í': case L'Ì': case L'Î': case L'Ï': c = L'i'; break;
		case L'ó': case L'ò': case L'ô': case L'õ': case L'ö':
		case L'Ó': case L'Ò': case L'Ô': case L'Õ': case L'Ö': c = L'o'; break;
		case L'ú': case L'ù': case L'û': case L'ü':
		case L'Ú': case L'Ù': case L'Û': case L'Ü': c = L'u'; break;
		case L'ñ': case L'Ñ': c = L'n'; break;
		case L'ç': case L'Ç': c = L'c'; break;
		default: c = static_cast<wchar_t>(std::towlower(c)); break;
		}
		if ((c >= L'a' && c <= L'z') || (c >= L'0' && c <= L'9'))
			Out += c;
	}
	return Out;
}

std::wstring StripSuffixNormalized(std::wstring Key)
{
	static const wchar_t * const Suffixes[] = { L"hd", L"sd", L"tv", L"1seg", L"movil", L"mobile", L"digital" };
	for (const wchar_t *pSuf : Suffixes) {
		const size_t SufLen = ::wcslen(pSuf);
		if (Key.size() > SufLen + 1 && Key.compare(Key.size() - SufLen, SufLen, pSuf) == 0) {
			Key.resize(Key.size() - SufLen);
			break;
		}
	}
	return Key;
}

struct ServiceKeyTriple
{
	uint16_t NID = 0;
	uint16_t TSID = 0;
	uint16_t SID = 0;
	uint16_t ScopeID = 0;
};

void RegisterKnownChannel(
	const CChannelInfo &Ch,
	std::map<std::wstring, std::vector<ServiceKeyTriple>> *pLookup)
{
	if (Ch.GetServiceID() == 0)
		return;
	const LibISDB::EPGDatabase::ServiceInfo SvcInfo = GetAppClass().GetEPGServiceInfo(Ch);
	const ServiceKeyTriple Triple{ SvcInfo.NetworkID, SvcInfo.TransportStreamID, SvcInfo.ServiceID, SvcInfo.ScopeID };
	auto AddKey = [&](const std::wstring &Key) {
		if (Key.empty())
			return;
		auto &Vec = (*pLookup)[Key];
		for (const auto &e : Vec) {
			if (e.NID == Triple.NID && e.TSID == Triple.TSID && e.SID == Triple.SID && e.ScopeID == Triple.ScopeID)
				return;
		}
		Vec.push_back(Triple);
	};

	if (!IsStringEmpty(Ch.GetName())) {
		const std::wstring Norm = NormalizeChannelKey(Ch.GetName());
		AddKey(Norm);
		const std::wstring Stripped = StripSuffixNormalized(Norm);
		if (Stripped != Norm)
			AddKey(Stripped);
	}
	if (Ch.GetChannelNo() > 0) {
		TCHAR szBuf[32];
		if (Ch.GetSubChannelNo() > 0) {
			StringFormat(szBuf, TEXT("{}.{}"), Ch.GetChannelNo(), Ch.GetSubChannelNo());
			AddKey(szBuf);
			StringFormat(szBuf, TEXT("{}-{}"), Ch.GetChannelNo(), Ch.GetSubChannelNo());
			AddKey(szBuf);
		}
	}
	// Explicit hex/decimal triple key NID_TSID_SID
	TCHAR szTriple[32];
	StringFormat(szTriple, TEXT("{:04x}_{:04x}_{:04x}"), Triple.NID, Triple.TSID, Triple.SID);
	AddKey(szTriple);
}

uint16_t MakeXmltvEventID(const LibISDB::DateTime &StartTime)
{
	const uint64_t Sec = StartTime.GetLinearSeconds();
	uint32_t Hash = static_cast<uint32_t>((Sec / 60ULL) ^ ((Sec / 60ULL) >> 16));
	uint16_t ID = static_cast<uint16_t>((Hash & 0x7FFFU) | 0x8000U); // Use upper range to avoid colliding with low OTA IDs
	if (ID == 0 || ID == LibISDB::EVENT_ID_INVALID)
		ID = 0x8001U;
	return ID;
}

} // namespace


bool CXmltvLoader::IsHttpUrl(LPCTSTR pszSource)
{
	if (IsStringEmpty(pszSource))
		return false;
	return ::StrCmpNI(pszSource, TEXT("http://"), 7) == 0
		|| ::StrCmpNI(pszSource, TEXT("https://"), 8) == 0;
}


void CXmltvLoader::CollectKnownChannels(std::vector<CChannelInfo> *pChannels)
{
	if (pChannels == nullptr)
		return;
	pChannels->clear();

	CAppMain &App = GetAppClass();
	if (const CChannelList *pCurList = App.ChannelManager.GetAllChannelList()) {
		for (int i = 0; i < pCurList->NumChannels(); i++) {
			if (const CChannelInfo *pCh = pCurList->GetChannelInfo(i))
				pChannels->push_back(*pCh);
		}
	}
	CChannelList AllServices;
	if (App.DriverManager.GetAllServiceList(&AllServices)) {
		for (int i = 0; i < AllServices.NumChannels(); i++) {
			if (const CChannelInfo *pCh = AllServices.GetChannelInfo(i))
				pChannels->push_back(*pCh);
		}
	}
}


bool CXmltvLoader::LoadAndMerge(
	LPCTSTR pszSource,
	LibISDB::EPGDatabase *pEPGDatabase,
	HANDLE hAbortEvent,
	LoadResult *pResult,
	const std::vector<CChannelInfo> *pChannelSnapshot)
{
	if (pResult != nullptr)
		*pResult = LoadResult{};

	if (IsStringEmpty(pszSource) || pEPGDatabase == nullptr)
		return false;

	std::string RawBytes;
	const bool fLoaded = IsHttpUrl(pszSource)
		? DownloadHttpUrl(pszSource, &RawBytes, hAbortEvent)
		: ReadLocalFile(pszSource, &RawBytes, hAbortEvent);
	if (!fLoaded || RawBytes.empty() || IsAborted(hAbortEvent))
		return false;

	const std::wstring Xml = DecodeRawXmlToWide(RawBytes);
	RawBytes.clear();
	RawBytes.shrink_to_fit();
	if (Xml.empty() || IsAborted(hAbortEvent))
		return false;

	// Build lookup map of TVTest's known channels/services
	std::map<std::wstring, std::vector<ServiceKeyTriple>> ChannelLookup;
	if (pChannelSnapshot != nullptr) {
		for (const CChannelInfo &Ch : *pChannelSnapshot)
			RegisterKnownChannel(Ch, &ChannelLookup);
	} else {
		std::vector<CChannelInfo> LocalChannels;
		CollectKnownChannels(&LocalChannels);
		for (const CChannelInfo &Ch : LocalChannels)
			RegisterKnownChannel(Ch, &ChannelLookup);
	}
	if (ChannelLookup.empty())
		return false;

	// Pass 1: Parse <channel id="..."> elements and match to ServiceKeyTriple(s)
	std::map<std::wstring, std::vector<ServiceKeyTriple>> XmlChannelMap;
	{
		const std::wstring_view View(Xml);
		size_t Pos = 0;
		while (!IsAborted(hAbortEvent) && (Pos = View.find(L"<channel", Pos)) != std::wstring_view::npos) {
			const size_t AfterTag = Pos + 8;
			if (AfterTag >= View.size() || (!std::iswspace(View[AfterTag]) && View[AfterTag] != L'>')) {
				Pos = AfterTag;
				continue;
			}
			const size_t HeaderEnd = View.find(L'>', AfterTag);
			if (HeaderEnd == std::wstring_view::npos)
				break;
			const std::wstring_view Header = View.substr(AfterTag, HeaderEnd - AfterTag);
			const size_t ClosePos = View.find(L"</channel>", HeaderEnd + 1);
			if (ClosePos == std::wstring_view::npos)
				break;
			const std::wstring_view Body = View.substr(HeaderEnd + 1, ClosePos - (HeaderEnd + 1));

			std::wstring XmlId;
			if (ExtractAttr(Header, L"id", &XmlId) && !XmlId.empty()) {
				std::vector<std::wstring> Candidates;
				Candidates.push_back(XmlId);
				Candidates.push_back(NormalizeChannelKey(XmlId));
				Candidates.push_back(StripSuffixNormalized(NormalizeChannelKey(XmlId)));

				// Collect all <display-name> children
				size_t DPos = 0;
				while ((DPos = Body.find(L"<display-name", DPos)) != std::wstring_view::npos) {
					const size_t DEnd = Body.find(L'>', DPos + 13);
					if (DEnd == std::wstring_view::npos) break;
					const size_t DClose = Body.find(L"</display-name>", DEnd + 1);
					if (DClose == std::wstring_view::npos) break;
					const std::wstring Disp = TrimWide(UnescapeXml(Body.substr(DEnd + 1, DClose - (DEnd + 1))));
					if (!Disp.empty()) {
						Candidates.push_back(Disp);
						const std::wstring Norm = NormalizeChannelKey(Disp);
						Candidates.push_back(Norm);
						Candidates.push_back(StripSuffixNormalized(Norm));
					}
					DPos = DClose + 15;
				}

				for (const auto &Cand : Candidates) {
					auto it = ChannelLookup.find(Cand);
					if (it != ChannelLookup.end()) {
						XmlChannelMap[XmlId] = it->second;
						break;
					}
				}
			}

			Pos = ClosePos + 10;
		}
	}

	if (XmlChannelMap.empty() || IsAborted(hAbortEvent))
		return false;

	// Pass 2: Parse <programme ...> grouped by service into a staging EPGDatabase
	std::map<LibISDB::EPGDatabase::ServiceInfo, LibISDB::EPGDatabase::EventList> ServiceEvents;
	size_t EventsParsed = 0;
	{
		const std::wstring_view View(Xml);
		size_t Pos = 0;
		while (!IsAborted(hAbortEvent) && (Pos = View.find(L"<programme", Pos)) != std::wstring_view::npos) {
			const size_t AfterTag = Pos + 10;
			if (AfterTag >= View.size() || (!std::iswspace(View[AfterTag]) && View[AfterTag] != L'>')) {
				Pos = AfterTag;
				continue;
			}
			const size_t HeaderEnd = View.find(L'>', AfterTag);
			if (HeaderEnd == std::wstring_view::npos)
				break;
			const std::wstring_view Header = View.substr(AfterTag, HeaderEnd - AfterTag);
			const size_t ClosePos = View.find(L"</programme>", HeaderEnd + 1);
			if (ClosePos == std::wstring_view::npos)
				break;
			const std::wstring_view Body = View.substr(HeaderEnd + 1, ClosePos - (HeaderEnd + 1));

			std::wstring ChannelId, StartStr, StopStr;
			if (ExtractAttr(Header, L"channel", &ChannelId)
					&& ExtractAttr(Header, L"start", &StartStr)
					&& ExtractAttr(Header, L"stop", &StopStr)) {
				auto itMap = XmlChannelMap.find(ChannelId);
				if (itMap != XmlChannelMap.end()) {
					LibISDB::DateTime StartTime, StopTime;
					if (ParseXmltvTimestamp(StartStr, &StartTime)
							&& ParseXmltvTimestamp(StopStr, &StopTime)) {
						const long long DiffSec = StopTime.DiffSeconds(StartTime);
						if (DiffSec > 0 && DiffSec <= 24 * 3600) {
							std::wstring Title, SubTitle, Desc;
							ExtractChildText(Body, L"title", &Title);
							ExtractChildText(Body, L"sub-title", &SubTitle);
							ExtractChildText(Body, L"desc", &Desc);
							if (!Title.empty()) {
								std::wstring EventText;
								if (!SubTitle.empty()) {
									EventText = SubTitle;
									if (!Desc.empty()) {
										EventText += L"\r\n";
										EventText += Desc;
									}
								} else {
									EventText = Desc;
								}

								const uint16_t EventID = MakeXmltvEventID(StartTime);
								for (const auto &Svc : itMap->second) {
									LibISDB::EventInfo Event;
									Event.NetworkID = Svc.NID;
									Event.TransportStreamID = Svc.TSID;
									Event.ServiceID = Svc.SID;
									Event.EventID = EventID;
									Event.StartTime = StartTime;
									Event.Duration = static_cast<uint32_t>(DiffSec);
									Event.RunningStatus = 0;
									Event.FreeCAMode = false;
									Event.EventName = Title;
									Event.EventText = EventText;
									Event.Type = LibISDB::EventInfo::TypeFlag::Basic;
									Event.SourceID = XMLTV_SOURCE_ID;
									Event.UpdatedTime = 0; // Live OTA EIT (UpdatedTime > 0) always supersedes XMLTV

									ServiceEvents[LibISDB::EPGDatabase::ServiceInfo(Svc.NID, Svc.TSID, Svc.SID, Svc.ScopeID)]
										.push_back(std::move(Event));
									EventsParsed++;
								}
							}
						}
					}
				}
			}

			Pos = ClosePos + 12;
		}
	}

	if (EventsParsed == 0 || IsAborted(hAbortEvent))
		return false;

	LibISDB::EPGDatabase StagingDB;
	for (auto &Entry : ServiceEvents)
		StagingDB.SetServiceEventList(Entry.first, std::move(Entry.second));

	// Merge staging DB into live EPGDatabase with MergeFlag::NoOverwrite so live OTA EIT is never overwritten
	pEPGDatabase->Merge(
		&StagingDB,
		LibISDB::EPGDatabase::MergeFlag::Database |
		LibISDB::EPGDatabase::MergeFlag::DiscardEndedEvents |
		LibISDB::EPGDatabase::MergeFlag::NoOverwrite);

	if (pResult != nullptr) {
		pResult->ChannelsMatched = XmlChannelMap.size();
		pResult->EventsAdded = EventsParsed;
	}
	return true;
}


} // namespace TVTest
