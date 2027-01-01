// sismosCL — TVTest Plugin (ISDB-Tb Internacional)
// Displays real-time Chilean earthquake telop alerts + CSN epicenter minimap (NHK broadcast style)
// Primary API: https://api.boostr.cl/earthquakes/recent.json
// Fallback API: https://api.gael.cloud/general/public/sismos

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>
#include <mmsystem.h>
#include <winhttp.h>
#include <objidl.h>
#include <ole2.h>
#include <gdiplus.h>

#include <algorithm>
#include <atomic>
#include <clocale>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#define TVTEST_PLUGIN_CLASS_IMPLEMENT
#include "../../sdk/TVTestPlugin.h"
#include "resource.h"

#pragma comment(lib, "winhttp.lib")
#pragma comment(lib, "gdiplus.lib")
#pragma comment(lib, "winmm.lib")
#pragma comment(lib, "ole32.lib")


namespace
{

constexpr wchar_t kPluginName[]        = L"sismosCL";
constexpr wchar_t kPluginCopyright[]   = L"TVTest-ISDBTb-Internacional";
constexpr wchar_t kPluginDescription[] = L"Muestra alertas sísmicas de Chile estilo NHK con minimapa sobre el video (CSN)";
constexpr wchar_t kOverlayWndClass[]   = L"TVTestSismosCL_OverlayWnd";
constexpr wchar_t kWorkerWndClass[]    = L"TVTestSismosCL_WorkerWnd";

constexpr UINT WM_APP_NEW_QUAKE  = WM_APP + 101;
constexpr UINT WM_APP_SYNC_POS   = WM_APP + 102;

constexpr UINT_PTR TIMER_ID_HIDE  = 1;
constexpr UINT_PTR TIMER_ID_FADE  = 2;
constexpr UINT_PTR TIMER_ID_POS   = 3;
constexpr UINT_PTR TIMER_ID_INTRO = 4;

constexpr DWORD kIntroDurationMs  = 2600;

enum CommandID : int
{
	CMD_SHOW_LATEST = 1,
	CMD_HIDE_ALERT  = 2,
	CMD_REFRESH_NOW = 3,
};

enum OverlayPosition : int
{
	POS_TOP_CENTER    = 0,
	POS_TOP_LEFT      = 1,
	POS_BOTTOM_CENTER = 2,
	POS_BOTTOM_LEFT   = 3,
};

enum MinimapPosition : int
{
	MAP_POS_TOP_LEFT     = 0,
	MAP_POS_TOP_RIGHT    = 1,
	MAP_POS_BOTTOM_RIGHT = 2,
	MAP_POS_BOTTOM_LEFT  = 3,
	MAP_POS_UNDER_TEXT   = 4,
};

struct QuakeInfo
{
	std::wstring Fecha;          // "2026-12-31 01:44:13"
	std::wstring Profundidad;    // "15" (km stripped)
	std::wstring MagnitudStr;    // "3.2"
	double       Magnitud = 0.0; // 3.2
	std::wstring RefGeografica;  // "40 km al oeste de Paposo"
	std::wstring Latitude;       // "-25.14"
	std::wstring Longitude;      // "-70.84"
	std::wstring ImageUrl;       // "https://sismologia.cl/sismicidad/informes/2026/12/400332.jpeg"
	std::wstring Source;         // "Boostr" or "Gael Cloud"
	std::vector<uint8_t> MapImageBytes;

	bool IsValid() const noexcept
	{
		return !Fecha.empty() && !RefGeografica.empty() && !MagnitudStr.empty();
	}

	// Origin timestamp is identical between Boostr and Gael Cloud, avoiding duplicate alerts on failover
	std::wstring MakeKey() const
	{
		return Fecha;
	}
};

struct PluginSettings
{
	double MinMagnitude     = 3.0;
	int    PollIntervalSec  = 30;
	int    DisplayDuration  = 15;
	int    Position         = POS_TOP_CENTER;
	bool   ShowMinimap      = false;
	int    MinimapPosition  = MAP_POS_TOP_LEFT;
	bool   PlaySound        = true;
	bool   ShowOnStartup    = false;
	std::wstring CustomWavPath;
};

// ---------------------------------------------------------------------------
// UTF-8, HTTP & Minimal JSON helpers (no external JSON dependency)
// ---------------------------------------------------------------------------

std::wstring Utf8ToWide(const std::string &Utf8)
{
	if (Utf8.empty())
		return {};
	const int Len = ::MultiByteToWideChar(CP_UTF8, 0, Utf8.data(), static_cast<int>(Utf8.size()), nullptr, 0);
	if (Len <= 0)
		return {};
	std::wstring Out(static_cast<size_t>(Len), L'\0');
	::MultiByteToWideChar(CP_UTF8, 0, Utf8.data(), static_cast<int>(Utf8.size()), Out.data(), Len);
	return Out;
}

std::wstring NormalizeDepth(const std::wstring &Raw)
{
	std::wstring Out = Raw;
	// Trim whitespace
	while (!Out.empty() && (Out.front() == L' ' || Out.front() == L'\t'))
		Out.erase(Out.begin());
	while (!Out.empty() && (Out.back() == L' ' || Out.back() == L'\t'))
		Out.pop_back();
	// Strip trailing "km" / "KM" so we never print "15 km km"
	if (Out.size() >= 2) {
		const wchar_t a = Out[Out.size() - 2];
		const wchar_t b = Out[Out.size() - 1];
		if ((a == L'k' || a == L'K') && (b == L'm' || b == L'M')) {
			Out.resize(Out.size() - 2);
			while (!Out.empty() && (Out.back() == L' ' || Out.back() == L'\t'))
				Out.pop_back();
		}
	}
	return Out;
}

bool ParseDoubleInvariant(const std::wstring &Text, double &OutVal)
{
	std::wstring Norm = Text;
	while (!Norm.empty() && (Norm.front() == L' ' || Norm.front() == L'\t'))
		Norm.erase(Norm.begin());
	while (!Norm.empty() && (Norm.back() == L' ' || Norm.back() == L'\t'))
		Norm.pop_back();
	if (Norm.empty())
		return false;
	std::replace(Norm.begin(), Norm.end(), L',', L'.');

	static const _locale_t s_CLocale = ::_create_locale(LC_NUMERIC, "C");
	wchar_t *pEnd = nullptr;
	const double Val = (s_CLocale != nullptr)
		? ::_wcstod_l(Norm.c_str(), &pEnd, s_CLocale)
		: std::wcstod(Norm.c_str(), &pEnd);
	if (pEnd == Norm.c_str() || !std::isfinite(Val))
		return false;
	OutVal = Val;
	return true;
}

bool ParseHex4(const std::string &Str, size_t Offset, unsigned int &OutCode)
{
	if (Offset + 4 > Str.size())
		return false;
	unsigned int Code = 0;
	for (int k = 0; k < 4; ++k) {
		const char h = Str[Offset + k];
		Code <<= 4;
		if (h >= '0' && h <= '9') Code |= static_cast<unsigned int>(h - '0');
		else if (h >= 'a' && h <= 'f') Code |= static_cast<unsigned int>(h - 'a' + 10);
		else if (h >= 'A' && h <= 'F') Code |= static_cast<unsigned int>(h - 'A' + 10);
		else return false;
	}
	OutCode = Code;
	return true;
}

void AppendUtf8CodePoint(std::string &Out, unsigned int Code)
{
	if (Code < 0x80) {
		Out.push_back(static_cast<char>(Code));
	} else if (Code < 0x800) {
		Out.push_back(static_cast<char>(0xC0 | (Code >> 6)));
		Out.push_back(static_cast<char>(0x80 | (Code & 0x3F)));
	} else if (Code < 0x10000) {
		Out.push_back(static_cast<char>(0xE0 | (Code >> 12)));
		Out.push_back(static_cast<char>(0x80 | ((Code >> 6) & 0x3F)));
		Out.push_back(static_cast<char>(0x80 | (Code & 0x3F)));
	} else if (Code <= 0x10FFFF) {
		Out.push_back(static_cast<char>(0xF0 | (Code >> 18)));
		Out.push_back(static_cast<char>(0x80 | ((Code >> 12) & 0x3F)));
		Out.push_back(static_cast<char>(0x80 | ((Code >> 6) & 0x3F)));
		Out.push_back(static_cast<char>(0x80 | (Code & 0x3F)));
	}
}

bool ExtractJsonStringField(const std::string &Obj, const char *pKey, std::wstring &OutValue)
{
	OutValue.clear();
	std::string Pattern = "\"";
	Pattern += pKey;
	Pattern += "\"";

	size_t Pos = Obj.find(Pattern);
	if (Pos == std::string::npos)
		return false;
	Pos = Obj.find(':', Pos + Pattern.size());
	if (Pos == std::string::npos)
		return false;
	++Pos;
	while (Pos < Obj.size() && (Obj[Pos] == ' ' || Obj[Pos] == '\t' || Obj[Pos] == '\r' || Obj[Pos] == '\n'))
		++Pos;
	if (Pos >= Obj.size())
		return false;

	// Handle quoted string or unquoted numeric value (reject JSON literals null/true/false)
	if (Obj[Pos] != '"') {
		size_t End = Pos;
		while (End < Obj.size() && Obj[End] != ',' && Obj[End] != '}' && Obj[End] != ']' && Obj[End] != '\r' && Obj[End] != '\n')
			++End;
		std::string Raw = Obj.substr(Pos, End - Pos);
		while (!Raw.empty() && (Raw.back() == ' ' || Raw.back() == '\t'))
			Raw.pop_back();
		if (Raw.empty() || Raw == "null" || Raw == "true" || Raw == "false")
			return false;
		OutValue = Utf8ToWide(Raw);
		return !OutValue.empty();
	}

	++Pos; // skip opening quote
	std::string DecodedUtf8;
	while (Pos < Obj.size()) {
		const char c = Obj[Pos++];
		if (c == '"')
			break;
		if (c == '\\' && Pos < Obj.size()) {
			const char Esc = Obj[Pos++];
			switch (Esc) {
			case '"':  DecodedUtf8.push_back('"'); break;
			case '\\': DecodedUtf8.push_back('\\'); break;
			case '/':  DecodedUtf8.push_back('/'); break;
			case 'b':  DecodedUtf8.push_back('\b'); break;
			case 'f':  DecodedUtf8.push_back('\f'); break;
			case 'n':  DecodedUtf8.push_back('\n'); break;
			case 'r':  DecodedUtf8.push_back('\r'); break;
			case 't':  DecodedUtf8.push_back('\t'); break;
			case 'u':
				{
					unsigned int Code = 0;
					if (ParseHex4(Obj, Pos, Code)) {
						Pos += 4;
						// Handle UTF-16 surrogate pairs (\uD800..\uDBFF followed by \uDC00..\uDFFF)
						if (Code >= 0xD800 && Code <= 0xDBFF
								&& Pos + 6 <= Obj.size()
								&& Obj[Pos] == '\\' && Obj[Pos + 1] == 'u') {
							unsigned int Low = 0;
							if (ParseHex4(Obj, Pos + 2, Low) && Low >= 0xDC00 && Low <= 0xDFFF) {
								Pos += 6;
								Code = 0x10000U + (((Code - 0xD800U) << 10) | (Low - 0xDC00U));
							}
						}
						AppendUtf8CodePoint(DecodedUtf8, Code);
					}
				}
				break;
			default:
				DecodedUtf8.push_back(Esc);
				break;
			}
		} else {
			DecodedUtf8.push_back(c);
		}
	}

	OutValue = Utf8ToWide(DecodedUtf8);
	return true;
}

bool ExtractFirstJsonObjectFromOffset(const std::string &Json, size_t SearchFrom, std::string &OutObj, bool StopAtArrayEnd = false)
{
	size_t Start = std::string::npos;
	bool InStrScan = false;
	bool EscScan = false;
	for (size_t i = SearchFrom; i < Json.size(); ++i) {
		const char c = Json[i];
		if (InStrScan) {
			if (EscScan) EscScan = false;
			else if (c == '\\') EscScan = true;
			else if (c == '"') InStrScan = false;
		} else {
			if (c == '"') {
				InStrScan = true;
			} else if (StopAtArrayEnd && c == ']') {
				return false;
			} else if (c == '{') {
				Start = i;
				break;
			}
		}
	}
	if (Start == std::string::npos)
		return false;

	bool InStr = false;
	bool Escape = false;
	int Depth = 0;
	size_t End = std::string::npos;
	for (size_t i = Start; i < Json.size(); ++i) {
		const char c = Json[i];
		if (InStr) {
			if (Escape) {
				Escape = false;
			} else if (c == '\\') {
				Escape = true;
			} else if (c == '"') {
				InStr = false;
			}
		} else {
			if (c == '"') {
				InStr = true;
			} else if (c == '{') {
				++Depth;
			} else if (c == '}') {
				--Depth;
				if (Depth == 0) {
					End = i;
					break;
				}
			}
		}
	}
	if (End == std::string::npos || End <= Start)
		return false;

	OutObj = Json.substr(Start, End - Start + 1);
	return true;
}

struct HttpCancelContext
{
	std::mutex Mutex;
	HINTERNET  ActiveSession = nullptr;
	bool       Cancelled     = false;

	void Reset()
	{
		std::lock_guard<std::mutex> Lock(Mutex);
		Cancelled = false;
		ActiveSession = nullptr;
	}

	void Cancel()
	{
		HINTERNET hToClose = nullptr;
		{
			std::lock_guard<std::mutex> Lock(Mutex);
			Cancelled = true;
			hToClose = ActiveSession;
			ActiveSession = nullptr;
		}
		if (hToClose != nullptr)
			::WinHttpCloseHandle(hToClose);
	}

	bool AttachSession(HINTERNET hSession)
	{
		std::lock_guard<std::mutex> Lock(Mutex);
		if (Cancelled)
			return false;
		ActiveSession = hSession;
		return true;
	}

	bool DetachSession(HINTERNET hSession)
	{
		std::lock_guard<std::mutex> Lock(Mutex);
		if (ActiveSession == hSession) {
			ActiveSession = nullptr;
			return true; // caller still owns closing hSession
		}
		return false; // Cancel() already took ownership and closed hSession
	}
};

bool HttpGetBytes(
	const std::wstring &Url,
	std::vector<uint8_t> &OutBytes,
	size_t MaxBytes = 512 * 1024,
	DWORD *pOutStatusCode = nullptr,
	HttpCancelContext *pCancelCtx = nullptr)
{
	OutBytes.clear();
	if (pOutStatusCode != nullptr)
		*pOutStatusCode = 0;

	URL_COMPONENTSW uc = {};
	uc.dwStructSize = sizeof(uc);
	wchar_t szHost[256] = {};
	wchar_t szPath[1024] = {};
	uc.lpszHostName     = szHost;
	uc.dwHostNameLength = _countof(szHost);
	uc.lpszUrlPath      = szPath;
	uc.dwUrlPathLength  = _countof(szPath);

	if (!::WinHttpCrackUrl(Url.c_str(), static_cast<DWORD>(Url.size()), 0, &uc))
		return false;

	HINTERNET hSession = ::WinHttpOpen(
		L"TVTest-sismosCL/1.2",
		WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
		WINHTTP_NO_PROXY_NAME,
		WINHTTP_NO_PROXY_BYPASS,
		0);
	if (hSession == nullptr) {
		hSession = ::WinHttpOpen(
			L"TVTest-sismosCL/1.2",
			WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
			WINHTTP_NO_PROXY_NAME,
			WINHTTP_NO_PROXY_BYPASS,
			0);
	}
	if (hSession == nullptr)
		return false;

	DWORD TlsProtocols = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2;
	::WinHttpSetOption(hSession, WINHTTP_OPTION_SECURE_PROTOCOLS, &TlsProtocols, sizeof(TlsProtocols));
	::WinHttpSetTimeouts(hSession, 5000, 5000, 5000, 8000);

	if (pCancelCtx != nullptr && !pCancelCtx->AttachSession(hSession)) {
		::WinHttpCloseHandle(hSession);
		return false;
	}

	HINTERNET hConnect = ::WinHttpConnect(hSession, szHost, uc.nPort, 0);
	HINTERNET hRequest = nullptr;
	bool OK = false;

	if (hConnect != nullptr) {
		const DWORD ReqFlags = (uc.nScheme == INTERNET_SCHEME_HTTPS) ? WINHTTP_FLAG_SECURE : 0;
		hRequest = ::WinHttpOpenRequest(
			hConnect, L"GET", szPath,
			nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, ReqFlags);
	}

	if (hRequest != nullptr
			&& ::WinHttpSendRequest(
				hRequest,
				L"Cache-Control: no-cache\r\n", -1L,
				WINHTTP_NO_REQUEST_DATA, 0, 0, 0)
			&& ::WinHttpReceiveResponse(hRequest, nullptr)) {

		DWORD StatusCode = 0;
		DWORD StatusSize = sizeof(StatusCode);
		if (::WinHttpQueryHeaders(
				hRequest,
				WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
				WINHTTP_HEADER_NAME_BY_INDEX,
				&StatusCode, &StatusSize, WINHTTP_NO_HEADER_INDEX)) {
			if (pOutStatusCode != nullptr)
				*pOutStatusCode = StatusCode;

			if (StatusCode == 200) {
				OutBytes.reserve(16384);
				bool ReadFailed = false;
				bool Truncated = false;
				for (;;) {
					DWORD Avail = 0;
					if (!::WinHttpQueryDataAvailable(hRequest, &Avail)) {
						ReadFailed = true;
						break;
					}
					if (Avail == 0)
						break;
					if (OutBytes.size() >= MaxBytes) {
						Truncated = true;
						break;
					}
					const DWORD Remaining = static_cast<DWORD>(MaxBytes - OutBytes.size());
					const DWORD ToRead = std::min<DWORD>(Avail, std::min<DWORD>(8192, Remaining));
					uint8_t Buf[8192];
					DWORD Read = 0;
					if (!::WinHttpReadData(hRequest, Buf, ToRead, &Read)) {
						ReadFailed = true;
						break;
					}
					if (Read == 0)
						break;
					OutBytes.insert(OutBytes.end(), Buf, Buf + Read);
				}
				OK = !ReadFailed && !Truncated && !OutBytes.empty();
				if (!OK)
					OutBytes.clear();
			}
		}
	}

	if (hRequest != nullptr)
		::WinHttpCloseHandle(hRequest);
	if (hConnect != nullptr)
		::WinHttpCloseHandle(hConnect);
	if (pCancelCtx == nullptr || pCancelCtx->DetachSession(hSession))
		::WinHttpCloseHandle(hSession);

	return OK;
}

bool ParseBoostrJson(const std::string &Json, QuakeInfo &Out)
{
	// Boostr returns {"status":"success","data":[{...}, ...]}
	const size_t DataKey = Json.find("\"data\"");
	if (DataKey == std::string::npos)
		return false;
	const size_t ArrayStart = Json.find('[', DataKey);
	if (ArrayStart == std::string::npos)
		return false;

	std::string FirstObj;
	if (!ExtractFirstJsonObjectFromOffset(Json, ArrayStart + 1, FirstObj, true))
		return false;

	QuakeInfo Q;
	std::wstring DateStr, HourStr, DepthRaw;
	ExtractJsonStringField(FirstObj, "date", DateStr);
	ExtractJsonStringField(FirstObj, "hour", HourStr);
	if (!DateStr.empty() && !HourStr.empty())
		Q.Fecha = DateStr + L" " + HourStr;
	ExtractJsonStringField(FirstObj, "depth", DepthRaw);
	Q.Profundidad = NormalizeDepth(DepthRaw);
	ExtractJsonStringField(FirstObj, "magnitude", Q.MagnitudStr);
	ExtractJsonStringField(FirstObj, "place", Q.RefGeografica);
	ExtractJsonStringField(FirstObj, "latitude", Q.Latitude);
	ExtractJsonStringField(FirstObj, "longitude", Q.Longitude);
	ExtractJsonStringField(FirstObj, "image", Q.ImageUrl);
	Q.Source = L"Boostr";

	double Mag = 0.0;
	if (!ParseDoubleInvariant(Q.MagnitudStr, Mag))
		return false;
	Q.Magnitud = Mag;

	if (!Q.IsValid())
		return false;

	Out = std::move(Q);
	return true;
}

bool ParseGaelJson(const std::string &Json, QuakeInfo &Out)
{
	const size_t ArrayStart = Json.find('[');
	std::string FirstObj;
	if (ArrayStart != std::string::npos) {
		if (!ExtractFirstJsonObjectFromOffset(Json, ArrayStart + 1, FirstObj, true))
			return false;
	} else {
		if (!ExtractFirstJsonObjectFromOffset(Json, 0, FirstObj, false))
			return false;
	}

	QuakeInfo Q;
	std::wstring DepthRaw;
	ExtractJsonStringField(FirstObj, "Fecha", Q.Fecha);
	ExtractJsonStringField(FirstObj, "Profundidad", DepthRaw);
	Q.Profundidad = NormalizeDepth(DepthRaw);
	ExtractJsonStringField(FirstObj, "Magnitud", Q.MagnitudStr);
	ExtractJsonStringField(FirstObj, "RefGeografica", Q.RefGeografica);
	Q.Source = L"Gael Cloud";

	double Mag = 0.0;
	if (!ParseDoubleInvariant(Q.MagnitudStr, Mag))
		return false;
	Q.Magnitud = Mag;

	if (!Q.IsValid())
		return false;

	Out = std::move(Q);
	return true;
}

bool FetchLatestQuake(QuakeInfo &Out, ULONGLONG &BoostrCooldownUntil, HttpCancelContext *pCancelCtx)
{
	const ULONGLONG Now = ::GetTickCount64();
	std::vector<uint8_t> Raw;

	// 1. Primary source: Boostr (faster CSN sync + epicenter map JPEG + coordinates)
	if (Now >= BoostrCooldownUntil) {
		DWORD Status = 0;
		if (HttpGetBytes(L"https://api.boostr.cl/earthquakes/recent.json", Raw, 256 * 1024, &Status, pCancelCtx)) {
			std::string Json(reinterpret_cast<const char *>(Raw.data()), Raw.size());
			if (ParseBoostrJson(Json, Out))
				return true;
		} else if (Status == 429) {
			// Rate-limited by Boostr: cool down for 5 minutes and fall back immediately to Gael Cloud
			BoostrCooldownUntil = Now + 5ULL * 60ULL * 1000ULL;
		}
	}

	// 2. Fallback source: Gael Cloud (automatic failover if Boostr is unavailable or rate-limited)
	if (HttpGetBytes(L"https://api.gael.cloud/general/public/sismos", Raw, 256 * 1024, nullptr, pCancelCtx)) {
		std::string Json(reinterpret_cast<const char *>(Raw.data()), Raw.size());
		if (ParseGaelJson(Json, Out))
			return true;
	}

	return false;
}

// ---------------------------------------------------------------------------
// Locate TVTest Video Container window (windowed & fullscreen CFullscreen)
// ---------------------------------------------------------------------------

struct EnumVideoContainerCtx
{
	DWORD Pid;
	HWND  hwndFound;
};

BOOL CALLBACK EnumVideoContainerProc(HWND hwnd, LPARAM lParam)
{
	auto *pCtx = reinterpret_cast<EnumVideoContainerCtx *>(lParam);
	DWORD WndPid = 0;
	::GetWindowThreadProcessId(hwnd, &WndPid);
	if (WndPid == pCtx->Pid) {
		wchar_t szClass[64] = {};
		if (::GetClassNameW(hwnd, szClass, _countof(szClass)) > 0
				&& std::wcscmp(szClass, L"TVTest Video Container") == 0) {
			pCtx->hwndFound = hwnd;
			return FALSE;
		}
		::EnumChildWindows(hwnd, EnumVideoContainerProc, lParam);
		if (pCtx->hwndFound != nullptr)
			return FALSE;
	}
	return TRUE;
}

HWND FindTVTestVideoContainer(HWND hwndApp)
{
	EnumVideoContainerCtx Ctx = { ::GetCurrentProcessId(), nullptr };
	::EnumWindows(EnumVideoContainerProc, reinterpret_cast<LPARAM>(&Ctx));
	if (Ctx.hwndFound != nullptr)
		return Ctx.hwndFound;

	if (hwndApp != nullptr && ::IsWindow(hwndApp))
		return hwndApp;
	return nullptr;
}

// Extract "HH:MM" from "YYYY-MM-DD HH:MM:SS"
std::wstring ExtractTimeHM(const std::wstring &Fecha)
{
	const size_t Space = Fecha.find(L' ');
	if (Space != std::wstring::npos && Space + 6 <= Fecha.size())
		return Fecha.substr(Space + 1, 5);
	return Fecha;
}

// NHK seismic intensity/magnitude badge color palette
Gdiplus::Color GetMagnitudeBadgeColor(double Mag)
{
	if (Mag >= 7.0)
		return Gdiplus::Color(245, 123, 31, 162);  // Deep Purple (Shindo 7)
	if (Mag >= 6.0)
		return Gdiplus::Color(245, 212, 20, 20);   // Intense Red (Shindo 6)
	if (Mag >= 5.0)
		return Gdiplus::Color(245, 240, 100, 0);   // Vivid Orange (Shindo 5)
	if (Mag >= 4.0)
		return Gdiplus::Color(245, 224, 174, 0);   // NHK Amber/Yellow (Shindo 4)
	if (Mag >= 3.0)
		return Gdiplus::Color(245, 0, 155, 20);    // NHK Green (Shindo 3)
	return Gdiplus::Color(245, 28, 112, 212);      // NHK Info Blue (< 3.0)
}

void DrawOutlinedBroadcastText(
	Gdiplus::Graphics &G,
	const std::wstring &Text,
	const Gdiplus::FontFamily &Family,
	INT Style,
	float EmSize,
	float X,
	float Y,
	float OutlineWidth,
	const Gdiplus::StringFormat &Fmt,
	const Gdiplus::Color &FillColor = Gdiplus::Color(255, 255, 255, 255))
{
	if (Text.empty())
		return;

	Gdiplus::GraphicsPath Path;
	Path.AddString(
		Text.c_str(), -1, &Family, Style, EmSize,
		Gdiplus::PointF(X, Y), &Fmt);

	// Subtle broadcast drop shadow
	{
		Gdiplus::GraphicsPath ShadowPath;
		ShadowPath.AddString(
			Text.c_str(), -1, &Family, Style, EmSize,
			Gdiplus::PointF(X + OutlineWidth * 0.25f, Y + OutlineWidth * 0.28f), &Fmt);
		Gdiplus::Pen ShadowPen(Gdiplus::Color(150, 0, 0, 0), OutlineWidth * 1.15f);
		ShadowPen.SetLineJoin(Gdiplus::LineJoinRound);
		G.DrawPath(&ShadowPen, &ShadowPath);
	}

	// Crisp thick black NHK broadcast outline
	Gdiplus::Pen OutlinePen(Gdiplus::Color(255, 0, 0, 0), OutlineWidth);
	OutlinePen.SetLineJoin(Gdiplus::LineJoinRound);
	G.DrawPath(&OutlinePen, &Path);

	// Pure crisp white fill
	Gdiplus::SolidBrush FillBrush(FillColor);
	G.FillPath(&FillBrush, &Path);
}

// Decode JPEG/PNG bytes from memory into a GDI+ Bitmap
std::unique_ptr<Gdiplus::Bitmap> LoadBitmapFromMemory(const std::vector<uint8_t> &Bytes)
{
	if (Bytes.empty())
		return nullptr;

	HGLOBAL hMem = ::GlobalAlloc(GMEM_MOVEABLE, Bytes.size());
	if (hMem == nullptr)
		return nullptr;

	void *pDst = ::GlobalLock(hMem);
	if (pDst == nullptr) {
		::GlobalFree(hMem);
		return nullptr;
	}
	std::memcpy(pDst, Bytes.data(), Bytes.size());
	::GlobalUnlock(hMem);

	IStream *pStream = nullptr;
	if (FAILED(::CreateStreamOnHGlobal(hMem, TRUE, &pStream)) || pStream == nullptr) {
		::GlobalFree(hMem);
		return nullptr;
	}

	std::unique_ptr<Gdiplus::Bitmap> pBmp(Gdiplus::Bitmap::FromStream(pStream));
	pStream->Release();

	if (!pBmp || pBmp->GetLastStatus() != Gdiplus::Ok || pBmp->GetWidth() < 40 || pBmp->GetHeight() < 40)
		return nullptr;

	return pBmp;
}

std::unique_ptr<Gdiplus::Bitmap> LoadBitmapFromResource(HINSTANCE hInst, UINT ResId, LPCWSTR pResType)
{
	HRSRC hRes = ::FindResourceW(hInst, MAKEINTRESOURCEW(ResId), pResType);
	if (hRes == nullptr)
		return nullptr;
	const DWORD Size = ::SizeofResource(hInst, hRes);
	if (Size == 0)
		return nullptr;
	HGLOBAL hData = ::LoadResource(hInst, hRes);
	if (hData == nullptr)
		return nullptr;
	const void *pData = ::LockResource(hData);
	if (pData == nullptr)
		return nullptr;

	std::vector<uint8_t> Bytes(Size);
	std::memcpy(Bytes.data(), pData, Size);
	return LoadBitmapFromMemory(Bytes);
}

// Render a transparent PNG logo with a thick smooth NHK-style black broadcast outline
// so white letters and colored graphics remain 100% legible on any bright or dark TV scene.
std::unique_ptr<Gdiplus::Bitmap> CreateOutlinedLogoBitmap(
	Gdiplus::Bitmap &SrcLogo, int TargetW, int TargetH, float StrokeRadius)
{
	const int R = std::max(2, static_cast<int>(std::ceil(StrokeRadius)));
	const int ShadowOff = std::max(1, R / 3);
	const int Pad = R + ShadowOff + 2;
	const int W = TargetW + Pad * 2;
	const int H = TargetH + Pad * 2;

	// 1. High-quality scaled copy into padded canvas
	Gdiplus::Bitmap Scaled(W, H, PixelFormat32bppARGB);
	{
		Gdiplus::Graphics G(&Scaled);
		G.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
		G.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
		G.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHighQuality);
		G.Clear(Gdiplus::Color(0, 0, 0, 0));
		G.DrawImage(&SrcLogo, Pad, Pad, TargetW, TargetH);
	}

	auto pOut = std::make_unique<Gdiplus::Bitmap>(W, H, PixelFormat32bppARGB);
	Gdiplus::Rect FullRect(0, 0, W, H);
	Gdiplus::BitmapData SrcData = {};
	Gdiplus::BitmapData DstData = {};
	if (Scaled.LockBits(&FullRect, Gdiplus::ImageLockModeRead, PixelFormat32bppARGB, &SrcData) != Gdiplus::Ok)
		return nullptr;
	if (pOut->LockBits(&FullRect, Gdiplus::ImageLockModeWrite, PixelFormat32bppARGB, &DstData) != Gdiplus::Ok) {
		Scaled.UnlockBits(&SrcData);
		return nullptr;
	}

	const uint8_t *pSrcBase = static_cast<const uint8_t *>(SrcData.Scan0);
	uint8_t *pDstBase = static_cast<uint8_t *>(DstData.Scan0);

	// Precompute radial kernel weights for crisp anti-aliased stroke dilatation
	struct KernelTap { int dx; int dy; float weight; };
	std::vector<KernelTap> Taps;
	Taps.reserve(static_cast<size_t>((2 * R + 1) * (2 * R + 1)));
	for (int dy = -R; dy <= R; ++dy) {
		for (int dx = -R; dx <= R; ++dx) {
			const float Dist = std::sqrt(static_cast<float>(dx * dx + dy * dy));
			if (Dist <= StrokeRadius + 0.75f) {
				const float Wgt = std::clamp(StrokeRadius + 0.75f - Dist, 0.0f, 1.0f);
				Taps.push_back({ dx, dy, Wgt });
			}
		}
	}

	for (int y = 0; y < H; ++y) {
		uint8_t *pDstRow = pDstBase + y * DstData.Stride;
		const uint8_t *pSrcRow = pSrcBase + y * SrcData.Stride;

		for (int x = 0; x < W; ++x) {
			const uint8_t sb = pSrcRow[x * 4 + 0];
			const uint8_t sg = pSrcRow[x * 4 + 1];
			const uint8_t sr = pSrcRow[x * 4 + 2];
			const uint8_t saByte = pSrcRow[x * 4 + 3];

			// Fast path: opaque source pixels completely cover the black outline (saves ~85% work at 4K)
			if (saByte >= 254) {
				pDstRow[x * 4 + 0] = sb;
				pDstRow[x * 4 + 1] = sg;
				pDstRow[x * 4 + 2] = sr;
				pDstRow[x * 4 + 3] = 255;
				continue;
			}

			// Max dilated alpha for black outline
			float OutA = 0.0f;
			for (const auto &Tap : Taps) {
				const int sx = x + Tap.dx;
				const int sy = y + Tap.dy;
				if (sx >= 0 && sx < W && sy >= 0 && sy < H) {
					const float saTap = static_cast<float>(pSrcBase[sy * SrcData.Stride + sx * 4 + 3]) / 255.0f;
					const float cand = saTap * Tap.weight;
					if (cand > OutA) {
						OutA = cand;
						if (OutA >= 0.999f)
							break;
					}
				}
			}

			// Subtle drop shadow slightly offset bottom-right
			if (OutA < 0.6f) {
				const int shx = x - ShadowOff;
				const int shy = y - ShadowOff;
				if (shx >= 0 && shx < W && shy >= 0 && shy < H) {
					const float saTap = static_cast<float>(pSrcBase[shy * SrcData.Stride + shx * 4 + 3]) / 255.0f;
					const float shA = saTap * 0.55f;
					if (shA > OutA)
						OutA = shA;
				}
			}

			// Composite original logo pixel OVER the black outline (standard Porter-Duff Over)
			const float sa = static_cast<float>(saByte) / 255.0f;

			const float FinalA = sa + OutA * (1.0f - sa);
			if (FinalA <= 0.001f) {
				pDstRow[x * 4 + 0] = 0;
				pDstRow[x * 4 + 1] = 0;
				pDstRow[x * 4 + 2] = 0;
				pDstRow[x * 4 + 3] = 0;
			} else {
				// Outline color is pure black (0,0,0), so RGB comes purely from source weighted by sa/FinalA
				const float ScaleRGB = sa / FinalA;
				pDstRow[x * 4 + 0] = static_cast<uint8_t>(std::clamp(static_cast<int>(std::lround(sb * ScaleRGB)), 0, 255));
				pDstRow[x * 4 + 1] = static_cast<uint8_t>(std::clamp(static_cast<int>(std::lround(sg * ScaleRGB)), 0, 255));
				pDstRow[x * 4 + 2] = static_cast<uint8_t>(std::clamp(static_cast<int>(std::lround(sr * ScaleRGB)), 0, 255));
				pDstRow[x * 4 + 3] = static_cast<uint8_t>(std::clamp(static_cast<int>(std::lround(FinalA * 255.0f)), 0, 255));
			}
		}
	}

	pOut->UnlockBits(&DstData);
	Scaled.UnlockBits(&SrcData);
	return pOut;
}

// Auto-crop CSN GMT map white margins and black/white zebra degree border to the clean inner map
Gdiplus::RectF ComputeCleanCSNMapCrop(Gdiplus::Bitmap &Bmp)
{
	const int W = static_cast<int>(Bmp.GetWidth());
	const int H = static_cast<int>(Bmp.GetHeight());
	const int MidX = W / 2;
	const int MidY = H / 2;

	auto IsWhite = [](const Gdiplus::Color &C) -> bool {
		return C.GetR() >= 238 && C.GetG() >= 238 && C.GetB() >= 238;
	};

	int Left = 0;
	for (int x = 0; x < MidX; ++x) {
		Gdiplus::Color C;
		if (Bmp.GetPixel(x, MidY, &C) == Gdiplus::Ok && !IsWhite(C)) {
			Left = x;
			break;
		}
	}

	int Right = W - 1;
	for (int x = W - 1; x > MidX; --x) {
		Gdiplus::Color C;
		if (Bmp.GetPixel(x, MidY, &C) == Gdiplus::Ok && !IsWhite(C)) {
			Right = x;
			break;
		}
	}

	int Top = 0;
	for (int y = 0; y < MidY; ++y) {
		Gdiplus::Color C;
		if (Bmp.GetPixel(MidX, y, &C) == Gdiplus::Ok && !IsWhite(C)) {
			Top = y;
			break;
		}
	}

	int Bottom = H - 1;
	for (int y = H - 1; y > MidY; --y) {
		Gdiplus::Color C;
		if (Bmp.GetPixel(MidX, y, &C) == Gdiplus::Ok && !IsWhite(C)) {
			Bottom = y;
			break;
		}
	}

	// Step past the ~6px GMT black/white zebra tick border
	const int TickPad = std::max(5, std::min(W, H) / 45);
	Left   = std::min(Left + TickPad, MidX - 10);
	Right  = std::max(Right - TickPad, MidX + 10);
	Top    = std::min(Top + TickPad, MidY - 10);
	Bottom = std::max(Bottom - TickPad, MidY + 10);

	int InnerW = std::max(20, Right - Left + 1);
	int InnerH = std::max(20, Bottom - Top + 1);

	// The CSN epicenter star is centered vertically; trim ~13% top/bottom so the minimap
	// stays compact and readable on screen without consuming excessive vertical height.
	if (InnerH > InnerW * 1.45f) {
		const int TrimY = static_cast<int>(InnerH * 0.13f);
		Top    += TrimY;
		InnerH -= TrimY * 2;
	}

	return Gdiplus::RectF(
		static_cast<float>(Left),
		static_cast<float>(Top),
		static_cast<float>(InnerW),
		static_cast<float>(InnerH));
}

// ---------------------------------------------------------------------------
// NHK Telop + Minimap Layered Child Overlay Window (works in windowed & fullscreen)
// ---------------------------------------------------------------------------

class CQuakeOverlayWindow
{
public:
	CQuakeOverlayWindow() = default;
	~CQuakeOverlayWindow() { Destroy(); }

	bool Initialize(HINSTANCE hInst)
	{
		m_hInst = hInst;
		WNDCLASSEXW wc = {};
		wc.cbSize        = sizeof(wc);
		wc.lpfnWndProc   = WndProc;
		wc.hInstance     = hInst;
		wc.lpszClassName = kOverlayWndClass;
		::RegisterClassExW(&wc);
		return true;
	}

	void Destroy()
	{
		if (m_hwnd != nullptr) {
			HWND h = m_hwnd;
			m_hwnd = nullptr;
			if (::IsWindow(h)) {
				::KillTimer(h, TIMER_ID_INTRO);
				::KillTimer(h, TIMER_ID_HIDE);
				::KillTimer(h, TIMER_ID_FADE);
				::KillTimer(h, TIMER_ID_POS);
				::DestroyWindow(h);
			}
		}
		if (m_hwndMap != nullptr) {
			HWND hMap = m_hwndMap;
			m_hwndMap = nullptr;
			if (::IsWindow(hMap))
				::DestroyWindow(hMap);
		}
		FreeBitmaps();
		m_pOutlinedCSNLogo.reset();
		m_CachedLogoW = 0;
		m_CachedLogoH = 0;
		m_CachedLogoStroke = 0.0f;
		m_pCSNLogo.reset();
	}

	void UnregisterClass()
	{
		if (m_hInst != nullptr) {
			::UnregisterClassW(kOverlayWndClass, m_hInst);
			m_hInst = nullptr;
		}
	}

	void ShowAlert(HWND hwndApp, const QuakeInfo &Quake, const PluginSettings &Settings)
	{
		m_hwndApp         = hwndApp;
		m_Quake           = Quake;
		m_Position        = Settings.Position;
		m_ShowMinimap     = Settings.ShowMinimap;
		m_MinimapPosition = Settings.MinimapPosition;
		m_DurationMs      = static_cast<DWORD>(std::clamp(Settings.DisplayDuration, 3, 120)) * 1000U;

		HWND hwndContainer = FindTVTestVideoContainer(hwndApp);
		if (hwndContainer == nullptr)
			return;

		if (m_hwnd != nullptr && !::IsWindow(m_hwnd))
			m_hwnd = nullptr;
		if (m_hwndMap != nullptr && !::IsWindow(m_hwndMap))
			m_hwndMap = nullptr;

		if (m_hwnd != nullptr && ::GetParent(m_hwnd) != hwndContainer) {
			Destroy();
		}

		if (m_hwnd == nullptr) {
			m_hwnd = ::CreateWindowExW(
				WS_EX_LAYERED | WS_EX_TRANSPARENT,
				kOverlayWndClass,
				nullptr,
				WS_CHILD,
				0, 0, 1, 1,
				hwndContainer,
				nullptr,
				m_hInst,
				this);
			if (m_hwnd == nullptr)
				return;
		}
		if (m_hwndMap == nullptr) {
			m_hwndMap = ::CreateWindowExW(
				WS_EX_LAYERED | WS_EX_TRANSPARENT,
				kOverlayWndClass,
				nullptr,
				WS_CHILD,
				0, 0, 1, 1,
				hwndContainer,
				nullptr,
				m_hInst,
				this);
		}
		m_hwndContainer = hwndContainer;

		RECT rcContainer = {};
		::GetClientRect(hwndContainer, &rcContainer);
		const int VideoW = std::max<int>(320, rcContainer.right - rcContainer.left);
		const int VideoH = std::max<int>(180, rcContainer.bottom - rcContainer.top);

		// Phase 1: NHK-style CSN logo intro ("CSN  ALERTA DE SISMO") synced with the chime
		m_InIntro = true;
		if (!RenderIntroBitmap(VideoW, VideoH)) {
			// Fallback directly to details if intro bitmap failed
			m_InIntro = false;
			if (!RenderBitmaps(VideoW, VideoH))
				return;
		}

		m_Visible = true;
		m_FadingOut = false;
		m_Alpha = 255;

		UpdateWindowsPositionAndAlpha(hwndContainer);
		::ShowWindow(m_hwnd, SW_SHOWNOACTIVATE);
		::BringWindowToTop(m_hwnd);
		if (m_hwndMap != nullptr) {
			if (!m_InIntro && m_hMapBitmap != nullptr) {
				::ShowWindow(m_hwndMap, SW_SHOWNOACTIVATE);
				::BringWindowToTop(m_hwndMap);
			} else {
				::ShowWindow(m_hwndMap, SW_HIDE);
			}
		}

		::KillTimer(m_hwnd, TIMER_ID_FADE);
		::KillTimer(m_hwnd, TIMER_ID_HIDE);
		::KillTimer(m_hwnd, TIMER_ID_INTRO);
		if (m_InIntro) {
			::SetTimer(m_hwnd, TIMER_ID_INTRO, kIntroDurationMs, nullptr);
		} else {
			::SetTimer(m_hwnd, TIMER_ID_HIDE, m_DurationMs, nullptr);
		}
		::SetTimer(m_hwnd, TIMER_ID_POS, 120, nullptr);
	}

	void HideAlert()
	{
		m_Visible = false;
		m_FadingOut = false;
		m_InIntro = false;
		if (m_hwnd != nullptr) {
			::KillTimer(m_hwnd, TIMER_ID_INTRO);
			::KillTimer(m_hwnd, TIMER_ID_HIDE);
			::KillTimer(m_hwnd, TIMER_ID_FADE);
			::KillTimer(m_hwnd, TIMER_ID_POS);
			::ShowWindow(m_hwnd, SW_HIDE);
		}
		if (m_hwndMap != nullptr) {
			::ShowWindow(m_hwndMap, SW_HIDE);
		}
	}

	void SyncPosition()
	{
		if (!m_Visible || m_hwnd == nullptr || m_hwndApp == nullptr)
			return;

		HWND hwndContainer = FindTVTestVideoContainer(m_hwndApp);
		if (hwndContainer == nullptr)
			return;

		if (::GetParent(m_hwnd) != hwndContainer) {
			::SetParent(m_hwnd, hwndContainer);
			if (m_hwndMap != nullptr)
				::SetParent(m_hwndMap, hwndContainer);
			m_hwndContainer = hwndContainer;
		}

		RECT rc = {};
		::GetClientRect(hwndContainer, &rc);
		const int VideoW = std::max<int>(320, rc.right - rc.left);
		const int VideoH = std::max<int>(180, rc.bottom - rc.top);
		if (std::abs(VideoW - m_LastVideoW) > 16 || std::abs(VideoH - m_LastVideoH) > 16) {
			if (m_InIntro)
				RenderIntroBitmap(VideoW, VideoH);
			else
				RenderBitmaps(VideoW, VideoH);
		}

		UpdateWindowsPositionAndAlpha(hwndContainer);
		if (!::IsWindowVisible(m_hwnd))
			::ShowWindow(m_hwnd, SW_SHOWNOACTIVATE);
		::BringWindowToTop(m_hwnd);
		if (m_hwndMap != nullptr) {
			if (!m_InIntro && m_hMapBitmap != nullptr) {
				if (!::IsWindowVisible(m_hwndMap))
					::ShowWindow(m_hwndMap, SW_SHOWNOACTIVATE);
				::BringWindowToTop(m_hwndMap);
			} else if (::IsWindowVisible(m_hwndMap)) {
				::ShowWindow(m_hwndMap, SW_HIDE);
			}
		}
	}

private:
	void TransitionToDetails()
	{
		if (!m_Visible || m_hwnd == nullptr || m_hwndApp == nullptr)
			return;

		m_InIntro = false;
		HWND hwndContainer = FindTVTestVideoContainer(m_hwndApp);
		if (hwndContainer == nullptr)
			return;

		RECT rc = {};
		::GetClientRect(hwndContainer, &rc);
		const int VideoW = std::max<int>(320, rc.right - rc.left);
		const int VideoH = std::max<int>(180, rc.bottom - rc.top);

		if (!RenderBitmaps(VideoW, VideoH)) {
			HideAlert();
			return;
		}

		m_Alpha = 255;
		UpdateWindowsPositionAndAlpha(hwndContainer);
		::ShowWindow(m_hwnd, SW_SHOWNOACTIVATE);
		::BringWindowToTop(m_hwnd);
		if (m_hwndMap != nullptr) {
			if (m_hMapBitmap != nullptr) {
				::ShowWindow(m_hwndMap, SW_SHOWNOACTIVATE);
				::BringWindowToTop(m_hwndMap);
			} else {
				::ShowWindow(m_hwndMap, SW_HIDE);
			}
		}

		::SetTimer(m_hwnd, TIMER_ID_HIDE, m_DurationMs, nullptr);
	}

	static HBITMAP CreateDIBFromPARGBBitmap(Gdiplus::Bitmap &SrcBmp)
	{
		const int W = static_cast<int>(SrcBmp.GetWidth());
		const int H = static_cast<int>(SrcBmp.GetHeight());
		if (W <= 0 || H <= 0)
			return nullptr;

		BITMAPINFO bmi = {};
		bmi.bmiHeader.biSize        = sizeof(BITMAPINFOHEADER);
		bmi.bmiHeader.biWidth       = W;
		bmi.bmiHeader.biHeight      = -H; // top-down
		bmi.bmiHeader.biPlanes      = 1;
		bmi.bmiHeader.biBitCount    = 32;
		bmi.bmiHeader.biCompression = BI_RGB;

		void *pBits = nullptr;
		HDC hScreenDC = ::GetDC(nullptr);
		HBITMAP hBmp = ::CreateDIBSection(hScreenDC, &bmi, DIB_RGB_COLORS, &pBits, nullptr, 0);
		::ReleaseDC(nullptr, hScreenDC);
		if (hBmp == nullptr || pBits == nullptr) {
			if (hBmp != nullptr)
				::DeleteObject(hBmp);
			return nullptr;
		}

		Gdiplus::Rect FullRect(0, 0, W, H);
		Gdiplus::BitmapData Data = {};
		if (SrcBmp.LockBits(&FullRect, Gdiplus::ImageLockModeRead, PixelFormat32bppPARGB, &Data) != Gdiplus::Ok) {
			::DeleteObject(hBmp);
			return nullptr;
		}

		const size_t RowBytes = static_cast<size_t>(W) * 4;
		const uint8_t *pSrc = static_cast<const uint8_t *>(Data.Scan0);
		uint8_t *pDst = static_cast<uint8_t *>(pBits);
		for (int y = 0; y < H; ++y) {
			std::memcpy(pDst + static_cast<size_t>(y) * RowBytes, pSrc + static_cast<ptrdiff_t>(y) * Data.Stride, RowBytes);
		}
		SrcBmp.UnlockBits(&Data);
		return hBmp;
	}

	Gdiplus::Bitmap *GetOrCreateOutlinedCSNLogo(int LogoW, int LogoH, float LogoStroke)
	{
		if (!m_pCSNLogo)
			m_pCSNLogo = LoadBitmapFromResource(m_hInst, IDR_CSN_LOGO_PNG, RT_RCDATA);
		if (!m_pCSNLogo)
			return nullptr;

		if (m_pOutlinedCSNLogo
				&& m_CachedLogoW == LogoW
				&& m_CachedLogoH == LogoH
				&& std::abs(m_CachedLogoStroke - LogoStroke) < 0.05f) {
			return m_pOutlinedCSNLogo.get();
		}

		m_pOutlinedCSNLogo = CreateOutlinedLogoBitmap(*m_pCSNLogo, LogoW, LogoH, LogoStroke);
		if (m_pOutlinedCSNLogo) {
			m_CachedLogoW = LogoW;
			m_CachedLogoH = LogoH;
			m_CachedLogoStroke = LogoStroke;
		}
		return m_pOutlinedCSNLogo.get();
	}

	// Phase 1: NHK-style italic outlined intro ("[CSN logo]  INFORME SÍSMICO")
	bool RenderIntroBitmap(int VideoW, int VideoH)
	{
		FreeBitmaps();

		m_LastVideoW = VideoW;
		m_LastVideoH = VideoH;

		const float Scale = std::clamp(static_cast<float>(VideoH) / 1080.0f, 0.52f, 2.2f);
		float FontSize = std::max(20.0f, 44.0f * Scale);
		float Outline = std::max(5.0f, FontSize * 0.25f);
		const float PadOuter = std::max(8.0f, 12.0f * Scale);
		float GapAfterLogo = std::max(10.0f, 18.0f * Scale);

		const std::wstring IntroText = L"INFORME SÍSMICO";

		Gdiplus::FontFamily Family(L"Segoe UI");
		const bool HasSegoe = (Family.GetLastStatus() == Gdiplus::Ok);
		Gdiplus::FontFamily FallbackFamily(L"Arial");
		const Gdiplus::FontFamily &FontFam = HasSegoe ? Family : FallbackFamily;

		Gdiplus::StringFormat Fmt(Gdiplus::StringFormat::GenericTypographic());
		Fmt.SetFormatFlags(Fmt.GetFormatFlags() | Gdiplus::StringFormatFlagsNoWrap | Gdiplus::StringFormatFlagsMeasureTrailingSpaces);

		auto MeasureIntro = [&](float fSize, float fOut) -> Gdiplus::RectF {
			Gdiplus::GraphicsPath MeasureP;
			MeasureP.AddString(IntroText.c_str(), -1, &FontFam, Gdiplus::FontStyleBoldItalic, fSize, Gdiplus::PointF(0, 0), &Fmt);
			Gdiplus::Pen MeasurePen(Gdiplus::Color(255, 0, 0, 0), fOut);
			MeasurePen.SetLineJoin(Gdiplus::LineJoinRound);
			Gdiplus::RectF r;
			MeasureP.GetBounds(&r, nullptr, &MeasurePen);
			return r;
		};

		Gdiplus::RectF rText = MeasureIntro(FontSize, Outline);

		if (!m_pCSNLogo)
			m_pCSNLogo = LoadBitmapFromResource(m_hInst, IDR_CSN_LOGO_PNG, RT_RCDATA);
		const float Aspect = m_pCSNLogo
			? (static_cast<float>(m_pCSNLogo->GetWidth()) / static_cast<float>(std::max<UINT>(1, m_pCSNLogo->GetHeight())))
			: 1.0f;

		int LogoH = std::max(38, static_cast<int>(std::lround(84.0f * Scale)));
		int LogoW = std::max(44, static_cast<int>(std::lround(LogoH * Aspect)));
		float LogoStroke = std::max(3.0f, 5.2f * Scale);

		// Apply FitScale so intro fits comfortably inside narrow windows
		const float EstLogoW = m_pCSNLogo ? (static_cast<float>(LogoW) + LogoStroke * 2.5f + GapAfterLogo) : 0.0f;
		const float RawIntroW = PadOuter * 2.0f + EstLogoW + rText.Width + Outline;
		const float MaxIntroW = std::max(260.0f, static_cast<float>(VideoW) * 0.92f);
		if (RawIntroW > MaxIntroW) {
			const float FitScale = MaxIntroW / RawIntroW;
			FontSize = std::max(14.0f, FontSize * FitScale);
			Outline = std::max(3.2f, Outline * FitScale);
			GapAfterLogo = std::max(6.0f, GapAfterLogo * FitScale);
			LogoH = std::max(24, static_cast<int>(std::lround(LogoH * FitScale)));
			LogoW = std::max(28, static_cast<int>(std::lround(LogoH * Aspect)));
			LogoStroke = std::max(2.2f, LogoStroke * FitScale);
			rText = MeasureIntro(FontSize, Outline);
		}

		Gdiplus::Bitmap *pOutlinedLogo = GetOrCreateOutlinedCSNLogo(LogoW, LogoH, LogoStroke);
		const float LogoDrawW = pOutlinedLogo ? static_cast<float>(pOutlinedLogo->GetWidth()) : 0.0f;
		const float LogoDrawH = pOutlinedLogo ? static_cast<float>(pOutlinedLogo->GetHeight()) : 0.0f;

		const float ContentW = (pOutlinedLogo ? (LogoDrawW + GapAfterLogo) : 0.0f) + rText.Width + Outline;
		const float ContentH = std::max(LogoDrawH, rText.Height + Outline);

		const int BmpW = static_cast<int>(std::ceil(PadOuter * 2.0f + ContentW));
		const int BmpH = static_cast<int>(std::ceil(PadOuter * 2.0f + ContentH));
		if (BmpW <= 0 || BmpH <= 0)
			return false;

		Gdiplus::Bitmap Surface(BmpW, BmpH, PixelFormat32bppPARGB);
		if (Surface.GetLastStatus() != Gdiplus::Ok)
			return false;

		{
			Gdiplus::Graphics G(&Surface);
			G.Clear(Gdiplus::Color(0, 0, 0, 0));
			G.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
			G.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHighQuality);
			G.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
			G.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAliasGridFit);

			float CurX = PadOuter;
			if (pOutlinedLogo) {
				const float LogoY = PadOuter + (ContentH - LogoDrawH) * 0.5f;
				G.DrawImage(pOutlinedLogo, CurX, LogoY, LogoDrawW, LogoDrawH);
				CurX += LogoDrawW + GapAfterLogo;
			}

			// Optically align bold italic text with the CSN letters (slightly above vertical center)
			const float TextY = PadOuter + (ContentH - rText.Height) * 0.45f - rText.Y;
			DrawOutlinedBroadcastText(
				G, IntroText, FontFam, Gdiplus::FontStyleBoldItalic,
				FontSize, CurX - rText.X, TextY, Outline, Fmt);
		}

		m_hBitmap = CreateDIBFromPARGBBitmap(Surface);
		if (m_hBitmap == nullptr)
			return false;
		m_BmpW = BmpW;
		m_BmpH = BmpH;
		return true;
	}

	void FreeBitmaps()
	{
		if (m_hBitmap != nullptr) {
			::DeleteObject(m_hBitmap);
			m_hBitmap = nullptr;
		}
		m_BmpW = 0;
		m_BmpH = 0;
		if (m_hMapBitmap != nullptr) {
			::DeleteObject(m_hMapBitmap);
			m_hMapBitmap = nullptr;
		}
		m_MapBmpW = 0;
		m_MapBmpH = 0;
	}

	bool RenderBitmaps(int VideoW, int VideoH)
	{
		FreeBitmaps();

		m_LastVideoW = VideoW;
		m_LastVideoH = VideoH;

		const float Scale = std::clamp(static_cast<float>(VideoH) / 1080.0f, 0.52f, 2.2f);
		const float FontSize1 = std::max(17.0f, 35.0f * Scale);
		const float FontSize2 = std::max(15.0f, 31.0f * Scale);
		const float BadgeFontSize = std::max(17.0f, 35.0f * Scale);
		const float Outline1 = std::max(4.0f, FontSize1 * 0.23f);
		const float Outline2 = std::max(3.6f, FontSize2 * 0.23f);
		const float BadgeOutline = std::max(3.8f, BadgeFontSize * 0.22f);

		wchar_t szMag[32];
		std::swprintf(szMag, _countof(szMag), L"M %.1f", m_Quake.Magnitud);
		const std::wstring BadgeText = szMag;

		const std::wstring Line1 = L"SISMO  " + m_Quake.RefGeografica;

		const std::wstring TimeHM = ExtractTimeHM(m_Quake.Fecha);
		std::wstring Line2 = L"Profundidad: " + m_Quake.Profundidad + L" km";
		if (!TimeHM.empty())
			Line2 += L"   " + TimeHM + L" hrs";

		Gdiplus::FontFamily Family(L"Segoe UI");
		const bool HasSegoe = (Family.GetLastStatus() == Gdiplus::Ok);
		Gdiplus::FontFamily FallbackFamily(L"Arial");
		const Gdiplus::FontFamily &FontFam = HasSegoe ? Family : FallbackFamily;

		Gdiplus::StringFormat Fmt(Gdiplus::StringFormat::GenericTypographic());
		Fmt.SetFormatFlags(Fmt.GetFormatFlags() | Gdiplus::StringFormatFlagsNoWrap | Gdiplus::StringFormatFlagsMeasureTrailingSpaces);

		auto MeasurePath = [&](const std::wstring &Text, float Size, float Outline) -> Gdiplus::RectF {
			Gdiplus::GraphicsPath Path;
			Path.AddString(Text.c_str(), -1, &FontFam, Gdiplus::FontStyleBold, Size, Gdiplus::PointF(0, 0), &Fmt);
			Gdiplus::Pen Pen(Gdiplus::Color(255, 0, 0, 0), Outline);
			Pen.SetLineJoin(Gdiplus::LineJoinRound);
			Gdiplus::RectF Bounds;
			Path.GetBounds(&Bounds, nullptr, &Pen);
			return Bounds;
		};

		const Gdiplus::RectF rcBadgeText = MeasurePath(BadgeText, BadgeFontSize, BadgeOutline);
		const Gdiplus::RectF rcLine1     = MeasurePath(Line1, FontSize1, Outline1);
		const Gdiplus::RectF rcLine2     = MeasurePath(Line2, FontSize2, Outline2);

		const float PadOuter      = std::max(8.0f, 12.0f * Scale);
		const float BadgePadX     = std::max(10.0f, 18.0f * Scale);
		const float BadgePadY     = std::max(4.0f, 7.0f * Scale);
		const float BadgeBorder   = std::max(2.0f, 2.5f * Scale);
		const float GapAfterBadge = std::max(12.0f, 22.0f * Scale);
		const float LineGap       = std::max(4.0f, 8.0f * Scale);

		const float BadgeW = std::ceil(rcBadgeText.Width + BadgePadX * 2.0f);
		const float TextBlockW = std::ceil(std::max(rcLine1.Width, rcLine2.Width));
		const float MaxTotalW = std::max(300.0f, static_cast<float>(VideoW) * 0.92f);

		const float RawTelopW = PadOuter * 2.0f + BadgeW + GapAfterBadge + TextBlockW + Outline1;
		float FitScale = 1.0f;
		if (RawTelopW > MaxTotalW)
			FitScale = MaxTotalW / RawTelopW;

		const float EffFont1     = FontSize1 * FitScale;
		const float EffFont2     = FontSize2 * FitScale;
		const float EffBadgeFont = BadgeFontSize * FitScale;
		const float EffOut1      = std::max(3.2f, Outline1 * FitScale);
		const float EffOut2      = std::max(3.0f, Outline2 * FitScale);
		const float EffBadgeOut  = std::max(3.0f, BadgeOutline * FitScale);

		const Gdiplus::RectF rBT = MeasurePath(BadgeText, EffBadgeFont, EffBadgeOut);
		const Gdiplus::RectF rL1 = MeasurePath(Line1, EffFont1, EffOut1);
		const Gdiplus::RectF rL2 = MeasurePath(Line2, EffFont2, EffOut2);

		const float EffBadgeW  = std::ceil(rBT.Width + (BadgePadX * FitScale) * 2.0f);
		const float EffBadgeH  = std::ceil(std::max(rBT.Height, rL1.Height) + (BadgePadY * FitScale) * 2.0f);
		const float EffGap     = GapAfterBadge * FitScale;
		const float EffLineGap = LineGap * FitScale;

		const int BmpW = static_cast<int>(std::ceil(PadOuter * 2.0f + EffBadgeW + EffGap + std::max(rL1.Width, rL2.Width) + EffOut1));
		const int BmpH = static_cast<int>(std::ceil(PadOuter * 2.0f + EffBadgeH + EffLineGap + rL2.Height + EffOut2));
		if (BmpW <= 0 || BmpH <= 0)
			return false;

		const Gdiplus::Color SeverityColor = GetMagnitudeBadgeColor(m_Quake.Magnitud);

		// Render main NHK telop onto a PixelFormat32bppPARGB surface for exact premultiplied alpha
		{
			Gdiplus::Bitmap Surface(BmpW, BmpH, PixelFormat32bppPARGB);
			if (Surface.GetLastStatus() != Gdiplus::Ok)
				return false;

			{
				Gdiplus::Graphics G(&Surface);
				G.Clear(Gdiplus::Color(0, 0, 0, 0));
				G.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
				G.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHighQuality);
				G.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAliasGridFit);

				const float BadgeX = PadOuter;
				const float BadgeY = PadOuter;
				const Gdiplus::RectF BadgeRect(BadgeX, BadgeY, EffBadgeW, EffBadgeH);

				{
					Gdiplus::SolidBrush ShadowBrush(Gdiplus::Color(115, 0, 0, 0));
					G.FillRectangle(&ShadowBrush, BadgeX + 2.0f, BadgeY + 2.0f, EffBadgeW, EffBadgeH);
				}
				{
					Gdiplus::SolidBrush BadgeBrush(SeverityColor);
					G.FillRectangle(&BadgeBrush, BadgeRect);
				}
				{
					Gdiplus::LinearGradientBrush Sheen(
						Gdiplus::PointF(BadgeX, BadgeY),
						Gdiplus::PointF(BadgeX, BadgeY + EffBadgeH * 0.45f),
						Gdiplus::Color(48, 255, 255, 255),
						Gdiplus::Color(0, 255, 255, 255));
					G.FillRectangle(&Sheen, BadgeX, BadgeY, EffBadgeW, EffBadgeH * 0.45f);
				}
				{
					Gdiplus::Pen BorderPen(Gdiplus::Color(255, 0, 0, 0), BadgeBorder);
					BorderPen.SetAlignment(Gdiplus::PenAlignmentInset);
					G.DrawRectangle(&BorderPen, BadgeRect);
				}

				const float BadgeTextX = BadgeX + (EffBadgeW - rBT.Width) * 0.5f - rBT.X;
				const float BadgeTextY = BadgeY + (EffBadgeH - rBT.Height) * 0.5f - rBT.Y;
				DrawOutlinedBroadcastText(
					G, BadgeText, FontFam, Gdiplus::FontStyleBold,
					EffBadgeFont, BadgeTextX, BadgeTextY, EffBadgeOut, Fmt);

				const float TextX = BadgeX + EffBadgeW + EffGap;
				const float Line1Y = BadgeY + (EffBadgeH - rL1.Height) * 0.5f - rL1.Y;
				DrawOutlinedBroadcastText(
					G, Line1, FontFam, Gdiplus::FontStyleBold,
					EffFont1, TextX - rL1.X, Line1Y, EffOut1, Fmt);

				const float Line2Y = BadgeY + EffBadgeH + EffLineGap - rL2.Y;
				DrawOutlinedBroadcastText(
					G, Line2, FontFam, Gdiplus::FontStyleBold,
					EffFont2, TextX - rL2.X, Line2Y, EffOut2, Fmt);
			}

			m_hBitmap = CreateDIBFromPARGBBitmap(Surface);
			if (m_hBitmap == nullptr)
				return false;
			m_BmpW = BmpW;
			m_BmpH = BmpH;
		}

		// Render optional independent CSN epicenter minimap bitmap
		if (m_ShowMinimap && !m_Quake.MapImageBytes.empty()) {
			auto pMapBmp = LoadBitmapFromMemory(m_Quake.MapImageBytes);
			if (pMapBmp) {
				const Gdiplus::RectF MapCrop = ComputeCleanCSNMapCrop(*pMapBmp);
				const float Aspect = (MapCrop.Height > 0.0f) ? (MapCrop.Width / MapCrop.Height) : 0.7f;
				const float TargetMapH = std::clamp(235.0f * Scale, 115.0f, static_cast<float>(VideoH) * 0.34f);
				const float MapHeaderH = std::max(18.0f, 24.0f * Scale);
				const float ImgH = std::max(80.0f, TargetMapH - MapHeaderH);
				const float MapBoxW = std::ceil(ImgH * Aspect);
				const float MapBoxH = std::ceil(ImgH + MapHeaderH);
				const float ShadowPad = 6.0f;
				const int MW = static_cast<int>(std::ceil(MapBoxW + ShadowPad));
				const int MH = static_cast<int>(std::ceil(MapBoxH + ShadowPad));

				Gdiplus::Bitmap MapSurface(MW, MH, PixelFormat32bppPARGB);
				if (MapSurface.GetLastStatus() == Gdiplus::Ok) {
					{
						Gdiplus::Graphics G(&MapSurface);
						G.Clear(Gdiplus::Color(0, 0, 0, 0));
						G.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
						G.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHighQuality);
						G.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
						G.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAliasGridFit);

						const float MapX = 1.0f;
						const float MapY = 1.0f;
						const float FrameW = std::max(2.0f, 2.5f * Scale);

						{
							Gdiplus::SolidBrush MapShadow(Gdiplus::Color(135, 0, 0, 0));
							G.FillRectangle(&MapShadow, MapX + 3.0f, MapY + 3.0f, MapBoxW, MapBoxH);
						}
						{
							Gdiplus::SolidBrush HeaderBg(Gdiplus::Color(235, 14, 28, 56));
							G.FillRectangle(&HeaderBg, MapX, MapY, MapBoxW, MapHeaderH);

							const float AccentH = std::max(2.5f, 3.5f * Scale);
							Gdiplus::SolidBrush AccentBrush(SeverityColor);
							G.FillRectangle(&AccentBrush, MapX, MapY, MapBoxW, AccentH);

							Gdiplus::Font HeaderFont(&FontFam, std::max(9.0f, 12.5f * Scale), Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
							Gdiplus::StringFormat CenterFmt;
							CenterFmt.SetAlignment(Gdiplus::StringAlignmentCenter);
							CenterFmt.SetLineAlignment(Gdiplus::StringAlignmentCenter);
							Gdiplus::SolidBrush HeaderTextBrush(Gdiplus::Color(255, 245, 248, 255));
							Gdiplus::RectF HeaderRect(MapX, MapY + AccentH * 0.5f, MapBoxW, MapHeaderH - AccentH * 0.5f);
							G.DrawString(L"EPICENTRO", -1, &HeaderFont, HeaderRect, &CenterFmt, &HeaderTextBrush);
						}

						const Gdiplus::RectF MapImgDst(MapX, MapY + MapHeaderH, MapBoxW, MapBoxH - MapHeaderH);
						G.DrawImage(
							pMapBmp.get(),
							MapImgDst,
							MapCrop.X, MapCrop.Y, MapCrop.Width, MapCrop.Height,
							Gdiplus::UnitPixel);

						if (!m_Quake.Latitude.empty() && !m_Quake.Longitude.empty()) {
							const float FootH = std::max(15.0f, 19.0f * Scale);
							const Gdiplus::RectF FootRect(MapX, MapY + MapBoxH - FootH, MapBoxW, FootH);
							Gdiplus::SolidBrush FootBg(Gdiplus::Color(185, 8, 14, 26));
							G.FillRectangle(&FootBg, FootRect);

							const std::wstring Coords = m_Quake.Latitude + L"°, " + m_Quake.Longitude + L"°";
							Gdiplus::Font FootFont(&FontFam, std::max(8.5f, 11.0f * Scale), Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
							Gdiplus::StringFormat CenterFmt;
							CenterFmt.SetAlignment(Gdiplus::StringAlignmentCenter);
							CenterFmt.SetLineAlignment(Gdiplus::StringAlignmentCenter);
							Gdiplus::SolidBrush FootTextBrush(Gdiplus::Color(245, 235, 242, 255));
							G.DrawString(Coords.c_str(), -1, &FootFont, FootRect, &CenterFmt, &FootTextBrush);
						}

						{
							Gdiplus::Pen InnerPen(Gdiplus::Color(185, 225, 238, 255), 1.0f);
							InnerPen.SetAlignment(Gdiplus::PenAlignmentInset);
							G.DrawRectangle(&InnerPen, MapX + FrameW, MapY + FrameW, MapBoxW - FrameW * 2.0f, MapBoxH - FrameW * 2.0f);

							Gdiplus::Pen OuterPen(Gdiplus::Color(255, 0, 0, 0), FrameW);
							OuterPen.SetAlignment(Gdiplus::PenAlignmentInset);
							G.DrawRectangle(&OuterPen, MapX, MapY, MapBoxW, MapBoxH);
						}
					}

					m_hMapBitmap = CreateDIBFromPARGBBitmap(MapSurface);
					if (m_hMapBitmap != nullptr) {
						m_MapBmpW = MW;
						m_MapBmpH = MH;
					}
				}
			}
		}

		return true;
	}

	void ApplyLayeredBitmap(HWND hwnd, HBITMAP hBmp, int X, int Y, int W, int H) const
	{
		if (hwnd == nullptr || hBmp == nullptr || W <= 0 || H <= 0)
			return;

		::SetWindowPos(hwnd, HWND_TOP, X, Y, W, H, SWP_NOACTIVATE);

		HDC hWndDC = ::GetDC(hwnd);
		HDC hMemDC = ::CreateCompatibleDC(hWndDC);
		HGDIOBJ hOldBmp = ::SelectObject(hMemDC, hBmp);

		POINT ptSrc = { 0, 0 };
		SIZE szDst = { W, H };
		BLENDFUNCTION bf = {};
		bf.BlendOp             = AC_SRC_OVER;
		bf.BlendFlags          = 0;
		bf.SourceConstantAlpha = m_Alpha;
		bf.AlphaFormat         = AC_SRC_ALPHA;

		::UpdateLayeredWindow(hwnd, hWndDC, nullptr, &szDst, hMemDC, &ptSrc, 0, &bf, ULW_ALPHA);

		::SelectObject(hMemDC, hOldBmp);
		::DeleteDC(hMemDC);
		::ReleaseDC(hwnd, hWndDC);
	}

	void UpdateWindowsPositionAndAlpha(HWND hwndContainer)
	{
		if (m_hwnd == nullptr || m_hBitmap == nullptr || m_BmpW <= 0 || m_BmpH <= 0)
			return;

		RECT rc = {};
		::GetClientRect(hwndContainer, &rc);

		const int VideoW = rc.right - rc.left;
		const int VideoH = rc.bottom - rc.top;
		const int MarginX = std::max(16, static_cast<int>(VideoW * 0.032f));
		const int MarginY = std::max(14, static_cast<int>(VideoH * 0.030f));

		int TelopX = MarginX;
		int TelopY = MarginY;

		switch (m_Position) {
		case POS_TOP_CENTER:
			TelopX = (VideoW - m_BmpW) / 2;
			TelopY = MarginY;
			break;
		case POS_TOP_LEFT:
			TelopX = MarginX;
			TelopY = MarginY;
			break;
		case POS_BOTTOM_CENTER:
			TelopX = (VideoW - m_BmpW) / 2;
			TelopY = VideoH - m_BmpH - MarginY;
			break;
		case POS_BOTTOM_LEFT:
			TelopX = MarginX;
			TelopY = VideoH - m_BmpH - MarginY;
			break;
		}

		ApplyLayeredBitmap(m_hwnd, m_hBitmap, TelopX, TelopY, m_BmpW, m_BmpH);

		if (m_hwndMap != nullptr && m_hMapBitmap != nullptr && m_MapBmpW > 0 && m_MapBmpH > 0) {
			const int MapGap = std::max(8, static_cast<int>(VideoH * 0.012f));
			int MapX = MarginX;
			int MapY = MarginY;

			switch (m_MinimapPosition) {
			case MAP_POS_TOP_LEFT:
				MapX = MarginX;
				MapY = (m_Position == POS_TOP_LEFT) ? (TelopY + m_BmpH + MapGap) : MarginY;
				break;
			case MAP_POS_TOP_RIGHT:
				MapX = VideoW - m_MapBmpW - MarginX;
				MapY = MarginY;
				break;
			case MAP_POS_BOTTOM_RIGHT:
				MapX = VideoW - m_MapBmpW - MarginX;
				MapY = VideoH - m_MapBmpH - MarginY;
				break;
			case MAP_POS_BOTTOM_LEFT:
				MapX = MarginX;
				MapY = (m_Position == POS_BOTTOM_LEFT) ? (TelopY - m_MapBmpH - MapGap) : (VideoH - m_MapBmpH - MarginY);
				break;
			case MAP_POS_UNDER_TEXT:
				MapX = TelopX + 8;
				if (m_Position == POS_BOTTOM_CENTER || m_Position == POS_BOTTOM_LEFT)
					MapY = TelopY - m_MapBmpH - MapGap;
				else
					MapY = TelopY + m_BmpH + MapGap;
				break;
			}

			MapX = std::clamp(MapX, 4, std::max(4, VideoW - m_MapBmpW - 4));
			MapY = std::clamp(MapY, 4, std::max(4, VideoH - m_MapBmpH - 4));

			ApplyLayeredBitmap(m_hwndMap, m_hMapBitmap, MapX, MapY, m_MapBmpW, m_MapBmpH);
		}
	}

	static LRESULT CALLBACK WndProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
	{
		if (uMsg == WM_NCCREATE) {
			auto *pCS = reinterpret_cast<CREATESTRUCTW *>(lParam);
			::SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(pCS->lpCreateParams));
			return TRUE;
		}

		auto *pThis = reinterpret_cast<CQuakeOverlayWindow *>(::GetWindowLongPtrW(hwnd, GWLP_USERDATA));
		if (uMsg == WM_NCDESTROY) {
			if (pThis != nullptr) {
				if (pThis->m_hwnd == hwnd) {
					pThis->m_hwnd = nullptr;
					pThis->m_Visible = false;
					pThis->m_InIntro = false;
				}
				if (pThis->m_hwndMap == hwnd) {
					pThis->m_hwndMap = nullptr;
				}
			}
			::SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
			return ::DefWindowProcW(hwnd, uMsg, wParam, lParam);
		}
		if (pThis != nullptr)
			return pThis->HandleMessage(hwnd, uMsg, wParam, lParam);
		if (uMsg == WM_NCHITTEST)
			return HTTRANSPARENT;
		if (uMsg == WM_MOUSEACTIVATE)
			return MA_NOACTIVATE;
		return ::DefWindowProcW(hwnd, uMsg, wParam, lParam);
	}

	LRESULT HandleMessage(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
	{
		switch (uMsg) {
		case WM_NCHITTEST:
			return HTTRANSPARENT;

		case WM_MOUSEACTIVATE:
			return MA_NOACTIVATE;

		case WM_TIMER:
			if (wParam == TIMER_ID_INTRO) {
				::KillTimer(hwnd, TIMER_ID_INTRO);
				TransitionToDetails();
				return 0;
			}
			if (wParam == TIMER_ID_HIDE) {
				::KillTimer(hwnd, TIMER_ID_HIDE);
				m_FadingOut = true;
				::SetTimer(hwnd, TIMER_ID_FADE, 25, nullptr);
				return 0;
			}
			if (wParam == TIMER_ID_FADE) {
				if (m_Alpha > 20) {
					m_Alpha = static_cast<BYTE>(m_Alpha - 20);
					HWND hwndContainer = FindTVTestVideoContainer(m_hwndApp);
					if (hwndContainer != nullptr)
						UpdateWindowsPositionAndAlpha(hwndContainer);
				} else {
					HideAlert();
				}
				return 0;
			}
			if (wParam == TIMER_ID_POS) {
				SyncPosition();
				return 0;
			}
			break;
		}

		return ::DefWindowProcW(hwnd, uMsg, wParam, lParam);
	}

	HINSTANCE m_hInst           = nullptr;
	HWND      m_hwnd            = nullptr;
	HWND      m_hwndMap         = nullptr;
	HWND      m_hwndApp         = nullptr;
	HWND      m_hwndContainer   = nullptr;
	HBITMAP   m_hBitmap         = nullptr;
	int       m_BmpW            = 0;
	int       m_BmpH            = 0;
	HBITMAP   m_hMapBitmap      = nullptr;
	int       m_MapBmpW         = 0;
	int       m_MapBmpH         = 0;
	int       m_LastVideoW      = 0;
	int       m_LastVideoH      = 0;
	int       m_Position        = POS_TOP_CENTER;
	bool      m_ShowMinimap     = false;
	int       m_MinimapPosition = MAP_POS_TOP_LEFT;
	DWORD     m_DurationMs      = 15000;
	BYTE      m_Alpha           = 255;
	bool      m_Visible         = false;
	bool      m_FadingOut       = false;
	bool      m_InIntro         = false;
	QuakeInfo m_Quake;
	std::unique_ptr<Gdiplus::Bitmap> m_pCSNLogo;
	std::unique_ptr<Gdiplus::Bitmap> m_pOutlinedCSNLogo;
	int   m_CachedLogoW      = 0;
	int   m_CachedLogoH      = 0;
	float m_CachedLogoStroke = 0.0f;
};

// ---------------------------------------------------------------------------
// Main TVTest Plugin Class
// ---------------------------------------------------------------------------

class CSismosCLPlugin
	: public TVTest::CTVTestPlugin
{
public:
	CSismosCLPlugin() = default;
	~CSismosCLPlugin() override { Finalize(); }

	bool GetPluginInfo(TVTest::PluginInfo *pInfo) override
	{
		pInfo->Type           = TVTest::PLUGIN_TYPE_NORMAL;
		pInfo->Flags          = TVTest::PLUGIN_FLAG_HASSETTINGS;
		pInfo->pszPluginName  = kPluginName;
		pInfo->pszCopyright   = kPluginCopyright;
		pInfo->pszDescription = kPluginDescription;
		return true;
	}

	bool Initialize() override
	{
		Gdiplus::GdiplusStartupInput gdiInput;
		if (Gdiplus::GdiplusStartup(&m_GdiToken, &gdiInput, nullptr) != Gdiplus::Ok)
			return false;
		m_GdiInitialized = true;

		InitIniPath();
		LoadSettings();

		m_Overlay.Initialize(g_hinstDLL);
		CreateWorkerWindow();

		m_pApp->RegisterCommand(CMD_SHOW_LATEST, L"ShowLatestQuake", L"sismosCL: Mostrar último sismo");
		m_pApp->RegisterCommand(CMD_HIDE_ALERT,  L"HideQuakeAlert",  L"sismosCL: Ocultar aviso");
		m_pApp->RegisterCommand(CMD_REFRESH_NOW, L"RefreshQuakeNow", L"sismosCL: Consultar API ahora");

		m_pApp->SetEventCallback(EventCallback, this);
		return true;
	}

	bool Finalize() override
	{
		::PlaySoundW(nullptr, nullptr, 0);
		StopPollingThread();
		m_Overlay.Destroy();
		m_Overlay.UnregisterClass();
		DestroyWorkerWindow();
		::UnregisterClassW(kWorkerWndClass, g_hinstDLL);

		if (m_GdiInitialized) {
			Gdiplus::GdiplusShutdown(m_GdiToken);
			m_GdiInitialized = false;
		}
		return true;
	}

	void TriggerTestAlert(const PluginSettings *pOverrideSettings = nullptr)
	{
		QuakeInfo Q;
		{
			std::lock_guard<std::mutex> Lock(m_Mutex);
			if (m_HasLatest)
				Q = m_LatestQuake;
		}
		if (!Q.IsValid()) {
			Q.Fecha         = L"2026-12-31 01:44:13";
			Q.Profundidad   = L"15";
			Q.MagnitudStr   = L"3.2";
			Q.Magnitud      = 3.2;
			Q.RefGeografica = L"40 km al oeste de Paposo";
			Q.Latitude      = L"-25.14";
			Q.Longitude     = L"-70.84";
			Q.Source        = L"Muestra";
		}
		DisplayAlertOnUI(Q, pOverrideSettings);
	}

	std::wstring GetStatusSummary() const
	{
		std::lock_guard<std::mutex> Lock(m_Mutex);
		if (!m_HasLatest)
			return L"Último sismo: aún sin datos (esperando respuesta de la API)...";
		wchar_t szBuf[320];
		std::swprintf(
			szBuf, _countof(szBuf),
			L"Último (%s): M %.1f — %s (Prof. %s km, %s)",
			m_LatestQuake.Source.empty() ? L"CSN" : m_LatestQuake.Source.c_str(),
			m_LatestQuake.Magnitud,
			m_LatestQuake.RefGeografica.c_str(),
			m_LatestQuake.Profundidad.c_str(),
			ExtractTimeHM(m_LatestQuake.Fecha).c_str());
		return szBuf;
	}

	PluginSettings GetSettingsCopy() const
	{
		std::lock_guard<std::mutex> Lock(m_Mutex);
		return m_Settings;
	}

	void ApplyNewSettings(const PluginSettings &NewSettings)
	{
		{
			std::lock_guard<std::mutex> Lock(m_Mutex);
			m_Settings = NewSettings;
		}
		SaveSettings();
		if (m_hWakeEvent != nullptr)
			::SetEvent(m_hWakeEvent);
	}

private:
	void InitIniPath()
	{
		wchar_t szPath[MAX_PATH] = {};
		if (::GetModuleFileNameW(g_hinstDLL, szPath, MAX_PATH) > 0) {
			std::wstring Path(szPath);
			const size_t Dot = Path.find_last_of(L'.');
			if (Dot != std::wstring::npos)
				Path.resize(Dot);
			m_IniPath = Path + L".ini";
		}
	}

	void LoadSettings()
	{
		if (m_IniPath.empty())
			return;

		std::lock_guard<std::mutex> Lock(m_Mutex);
		wchar_t szBuf[128] = {};
		::GetPrivateProfileStringW(L"Settings", L"MinMagnitude", L"3.0", szBuf, _countof(szBuf), m_IniPath.c_str());
		double MagVal = 3.0;
		if (ParseDoubleInvariant(szBuf, MagVal))
			m_Settings.MinMagnitude = std::clamp(MagVal, 0.0, 9.9);
		else
			m_Settings.MinMagnitude = 3.0;

		m_Settings.PollIntervalSec = std::clamp<int>(
			::GetPrivateProfileIntW(L"Settings", L"PollIntervalSec", 30, m_IniPath.c_str()), 10, 600);
		m_Settings.DisplayDuration = std::clamp<int>(
			::GetPrivateProfileIntW(L"Settings", L"DisplayDuration", 15, m_IniPath.c_str()), 3, 120);
		m_Settings.Position = std::clamp<int>(
			::GetPrivateProfileIntW(L"Settings", L"Position", POS_TOP_CENTER, m_IniPath.c_str()), 0, 3);
		m_Settings.ShowMinimap =
			(::GetPrivateProfileIntW(L"Settings", L"ShowMinimap", 0, m_IniPath.c_str()) != 0);
		m_Settings.MinimapPosition = std::clamp<int>(
			::GetPrivateProfileIntW(L"Settings", L"MinimapPosition", MAP_POS_TOP_LEFT, m_IniPath.c_str()), 0, 4);
		m_Settings.PlaySound =
			(::GetPrivateProfileIntW(L"Settings", L"PlaySound", 1, m_IniPath.c_str()) != 0);
		m_Settings.ShowOnStartup =
			(::GetPrivateProfileIntW(L"Settings", L"ShowOnStartup", 0, m_IniPath.c_str()) != 0);

		wchar_t szWav[MAX_PATH] = {};
		::GetPrivateProfileStringW(L"Settings", L"CustomWavPath", L"", szWav, _countof(szWav), m_IniPath.c_str());
		m_Settings.CustomWavPath = szWav;
	}

	void SaveSettings() const
	{
		if (m_IniPath.empty())
			return;

		const PluginSettings S = GetSettingsCopy();
		wchar_t szBuf[64];

		std::swprintf(szBuf, _countof(szBuf), L"%.1f", S.MinMagnitude);
		::WritePrivateProfileStringW(L"Settings", L"MinMagnitude", szBuf, m_IniPath.c_str());

		std::swprintf(szBuf, _countof(szBuf), L"%d", S.PollIntervalSec);
		::WritePrivateProfileStringW(L"Settings", L"PollIntervalSec", szBuf, m_IniPath.c_str());

		std::swprintf(szBuf, _countof(szBuf), L"%d", S.DisplayDuration);
		::WritePrivateProfileStringW(L"Settings", L"DisplayDuration", szBuf, m_IniPath.c_str());

		std::swprintf(szBuf, _countof(szBuf), L"%d", S.Position);
		::WritePrivateProfileStringW(L"Settings", L"Position", szBuf, m_IniPath.c_str());

		::WritePrivateProfileStringW(L"Settings", L"ShowMinimap", S.ShowMinimap ? L"1" : L"0", m_IniPath.c_str());
		std::swprintf(szBuf, _countof(szBuf), L"%d", S.MinimapPosition);
		::WritePrivateProfileStringW(L"Settings", L"MinimapPosition", szBuf, m_IniPath.c_str());
		::WritePrivateProfileStringW(L"Settings", L"PlaySound", S.PlaySound ? L"1" : L"0", m_IniPath.c_str());
		::WritePrivateProfileStringW(L"Settings", L"ShowOnStartup", S.ShowOnStartup ? L"1" : L"0", m_IniPath.c_str());
		::WritePrivateProfileStringW(L"Settings", L"CustomWavPath", S.CustomWavPath.c_str(), m_IniPath.c_str());
	}

	void CreateWorkerWindow()
	{
		WNDCLASSEXW wc = {};
		wc.cbSize        = sizeof(wc);
		wc.lpfnWndProc   = WorkerWndProc;
		wc.hInstance     = g_hinstDLL;
		wc.lpszClassName = kWorkerWndClass;
		::RegisterClassExW(&wc);

		m_hwndWorker = ::CreateWindowExW(
			0, kWorkerWndClass, L"", 0,
			0, 0, 0, 0, HWND_MESSAGE, nullptr, g_hinstDLL, this);
	}

	void DestroyWorkerWindow()
	{
		if (m_hwndWorker != nullptr) {
			::DestroyWindow(m_hwndWorker);
			m_hwndWorker = nullptr;
		}
	}

	void StartPollingThread()
	{
		if (m_PollThread.joinable())
			return;

		m_HttpCancel.Reset();
		m_hStopEvent = ::CreateEventW(nullptr, TRUE, FALSE, nullptr);
		m_hWakeEvent = ::CreateEventW(nullptr, FALSE, FALSE, nullptr);
		m_PollThread = std::thread([this]() { PollLoop(); });
	}

	void StopPollingThread()
	{
		if (m_hStopEvent != nullptr)
			::SetEvent(m_hStopEvent);
		m_HttpCancel.Cancel();
		if (m_PollThread.joinable())
			m_PollThread.join();
		if (m_hStopEvent != nullptr) {
			::CloseHandle(m_hStopEvent);
			m_hStopEvent = nullptr;
		}
		if (m_hWakeEvent != nullptr) {
			::CloseHandle(m_hWakeEvent);
			m_hWakeEvent = nullptr;
		}
	}

	void PollLoop()
	{
		bool FirstFetch = true;
		std::wstring CachedMapUrl;
		std::vector<uint8_t> CachedMapBytes;
		ULONGLONG BoostrCooldownUntil = 0;

		for (;;) {
			QuakeInfo Q;
			if (FetchLatestQuake(Q, BoostrCooldownUntil, &m_HttpCancel)) {
				bool WantMinimap = false;
				bool PrevHasLatest = false;
				std::wstring PrevKey;
				{
					std::lock_guard<std::mutex> Lock(m_Mutex);
					WantMinimap = m_Settings.ShowMinimap;
					PrevHasLatest = m_HasLatest;
					PrevKey = m_LastNotifiedKey;
				}

				// Download CSN epicenter map JPEG only when minimap is enabled (cached per image URL)
				if (WantMinimap) {
					if (!Q.ImageUrl.empty()) {
						if (Q.ImageUrl == CachedMapUrl && !CachedMapBytes.empty()) {
							Q.MapImageBytes = CachedMapBytes;
						} else {
							std::vector<uint8_t> ImgBytes;
							if (HttpGetBytes(Q.ImageUrl, ImgBytes, 512 * 1024, nullptr, &m_HttpCancel)) {
								CachedMapUrl = Q.ImageUrl;
								CachedMapBytes = ImgBytes;
								Q.MapImageBytes = std::move(ImgBytes);
							}
						}
					} else if (PrevHasLatest && Q.MakeKey() == PrevKey && !CachedMapBytes.empty()) {
						// Preserve already-cached map image if this cycle failed over to Gael Cloud
						Q.MapImageBytes = CachedMapBytes;
					}
				}

				bool ShouldAlert = false;
				{
					std::lock_guard<std::mutex> Lock(m_Mutex);
					const std::wstring Key = Q.MakeKey();
					const bool IsNew = !m_HasLatest || (Key != m_LastNotifiedKey);
					m_LatestQuake = Q;
					m_HasLatest = true;

					if (FirstFetch) {
						m_LastNotifiedKey = Key;
						if (m_Settings.ShowOnStartup && Q.Magnitud >= m_Settings.MinMagnitude)
							ShouldAlert = true;
					} else if (IsNew) {
						m_LastNotifiedKey = Key;
						if (Q.Magnitud >= m_Settings.MinMagnitude)
							ShouldAlert = true;
					}

					if (ShouldAlert)
						m_PendingAlert = Q;
				}
				FirstFetch = false;

				if (ShouldAlert && m_hwndWorker != nullptr) {
					::PostMessageW(m_hwndWorker, WM_APP_NEW_QUAKE, 0, 0);
				}
			}

			const int IntervalSec = GetSettingsCopy().PollIntervalSec;
			HANDLE Handles[2] = { m_hStopEvent, m_hWakeEvent };
			const DWORD Wait = ::WaitForMultipleObjects(2, Handles, FALSE, static_cast<DWORD>(IntervalSec) * 1000U);
			if (Wait == WAIT_OBJECT_0)
				break;
		}
	}

	void PlayAlertChime(const PluginSettings &Settings)
	{
		if (!Settings.PlaySound)
			return;

		if (!Settings.CustomWavPath.empty() && ::GetFileAttributesW(Settings.CustomWavPath.c_str()) != INVALID_FILE_ATTRIBUTES) {
			::PlaySoundW(Settings.CustomWavPath.c_str(), nullptr, SND_FILENAME | SND_ASYNC | SND_NODEFAULT);
		} else {
			::PlaySoundW(MAKEINTRESOURCEW(IDR_CHIME_WAV), g_hinstDLL, SND_RESOURCE | SND_ASYNC | SND_NODEFAULT);
		}
	}

	void DisplayAlertOnUI(const QuakeInfo &Quake, const PluginSettings *pOverrideSettings = nullptr)
	{
		const PluginSettings Settings = (pOverrideSettings != nullptr) ? *pOverrideSettings : GetSettingsCopy();
		PlayAlertChime(Settings);
		m_Overlay.ShowAlert(m_pApp->GetAppWindow(), Quake, Settings);
	}

	void OnPluginEnable(bool Enable)
	{
		m_Enabled = Enable;
		if (Enable) {
			StartPollingThread();
		} else {
			::PlaySoundW(nullptr, nullptr, 0);
			StopPollingThread();
			m_Overlay.HideAlert();
		}
	}

	bool ShowSettingsDialog(HWND hwndOwner)
	{
		return ::DialogBoxParamW(
			g_hinstDLL,
			MAKEINTRESOURCEW(IDD_SETTINGS),
			hwndOwner,
			SettingsDlgProc,
			reinterpret_cast<LPARAM>(this)) == IDOK;
	}

	static LRESULT CALLBACK EventCallback(UINT Event, LPARAM lParam1, LPARAM lParam2, void *pClientData)
	{
		auto *pThis = static_cast<CSismosCLPlugin *>(pClientData);
		switch (Event) {
		case TVTest::EVENT_PLUGINENABLE:
			pThis->OnPluginEnable(lParam1 != 0);
			return TRUE;

		case TVTest::EVENT_PLUGINSETTINGS:
			return pThis->ShowSettingsDialog(reinterpret_cast<HWND>(lParam1)) ? TRUE : FALSE;

		case TVTest::EVENT_FULLSCREENCHANGE:
		case TVTest::EVENT_PREVIEWCHANGE:
			if (pThis->m_hwndWorker != nullptr)
				::PostMessageW(pThis->m_hwndWorker, WM_APP_SYNC_POS, 0, 0);
			return TRUE;

		case TVTest::EVENT_COMMAND:
			switch (static_cast<int>(lParam1)) {
			case CMD_SHOW_LATEST:
				pThis->TriggerTestAlert();
				return TRUE;
			case CMD_HIDE_ALERT:
				pThis->m_Overlay.HideAlert();
				return TRUE;
			case CMD_REFRESH_NOW:
				if (pThis->m_hWakeEvent != nullptr)
					::SetEvent(pThis->m_hWakeEvent);
				return TRUE;
			}
			break;
		}
		return FALSE;
	}

	static LRESULT CALLBACK WorkerWndProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
	{
		if (uMsg == WM_NCCREATE) {
			auto *pCS = reinterpret_cast<CREATESTRUCTW *>(lParam);
			::SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(pCS->lpCreateParams));
			return TRUE;
		}

		auto *pThis = reinterpret_cast<CSismosCLPlugin *>(::GetWindowLongPtrW(hwnd, GWLP_USERDATA));
		if (pThis != nullptr) {
			if (uMsg == WM_APP_NEW_QUAKE) {
				std::optional<QuakeInfo> Pending;
				{
					std::lock_guard<std::mutex> Lock(pThis->m_Mutex);
					Pending = std::move(pThis->m_PendingAlert);
					pThis->m_PendingAlert.reset();
				}
				if (pThis->m_Enabled && Pending && Pending->IsValid())
					pThis->DisplayAlertOnUI(*Pending);
				return 0;
			}
			if (uMsg == WM_APP_SYNC_POS) {
				pThis->m_Overlay.SyncPosition();
				return 0;
			}
		}

		return ::DefWindowProcW(hwnd, uMsg, wParam, lParam);
	}

	static INT_PTR CALLBACK SettingsDlgProc(HWND hDlg, UINT uMsg, WPARAM wParam, LPARAM lParam)
	{
		switch (uMsg) {
		case WM_INITDIALOG:
			{
				::SetWindowLongPtrW(hDlg, DWLP_USER, lParam);
				auto *pThis = reinterpret_cast<CSismosCLPlugin *>(lParam);
				const PluginSettings S = pThis->GetSettingsCopy();

				wchar_t szMag[32];
				std::swprintf(szMag, _countof(szMag), L"%.1f", S.MinMagnitude);
				::SetDlgItemTextW(hDlg, IDC_MIN_MAGNITUDE, szMag);
				::SetDlgItemInt(hDlg, IDC_POLL_INTERVAL, static_cast<UINT>(S.PollIntervalSec), FALSE);
				::SetDlgItemInt(hDlg, IDC_DISPLAY_DURATION, static_cast<UINT>(S.DisplayDuration), FALSE);

				HWND hCombo = ::GetDlgItem(hDlg, IDC_POSITION);
				::SendMessageW(hCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Arriba centro (NHK)"));
				::SendMessageW(hCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Arriba izquierda"));
				::SendMessageW(hCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Abajo centro"));
				::SendMessageW(hCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Abajo izquierda"));
				::SendMessageW(hCombo, CB_SETCURSEL, static_cast<WPARAM>(S.Position), 0);

				::CheckDlgButton(hDlg, IDC_SHOW_MINIMAP, S.ShowMinimap ? BST_CHECKED : BST_UNCHECKED);

				HWND hMapCombo = ::GetDlgItem(hDlg, IDC_MINIMAP_POSITION);
				::SendMessageW(hMapCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Arriba izquierda"));
				::SendMessageW(hMapCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Arriba derecha"));
				::SendMessageW(hMapCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Abajo derecha"));
				::SendMessageW(hMapCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Abajo izquierda"));
				::SendMessageW(hMapCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Debajo del texto"));
				::SendMessageW(hMapCombo, CB_SETCURSEL, static_cast<WPARAM>(S.MinimapPosition), 0);
				::EnableWindow(hMapCombo, S.ShowMinimap ? TRUE : FALSE);

				::CheckDlgButton(hDlg, IDC_PLAY_SOUND, S.PlaySound ? BST_CHECKED : BST_UNCHECKED);
				::CheckDlgButton(hDlg, IDC_SHOW_ON_STARTUP, S.ShowOnStartup ? BST_CHECKED : BST_UNCHECKED);

				::SetDlgItemTextW(hDlg, IDC_STATUS_TEXT, pThis->GetStatusSummary().c_str());
				return TRUE;
			}

		case WM_COMMAND:
			{
				auto *pThis = reinterpret_cast<CSismosCLPlugin *>(::GetWindowLongPtrW(hDlg, DWLP_USER));
				if (pThis == nullptr)
					break;

				auto ReadFromDialog = [&]() -> PluginSettings {
					PluginSettings S = pThis->GetSettingsCopy();
					wchar_t szMag[32] = {};
					::GetDlgItemTextW(hDlg, IDC_MIN_MAGNITUDE, szMag, _countof(szMag));
					double MagVal = S.MinMagnitude;
					if (ParseDoubleInvariant(szMag, MagVal))
						S.MinMagnitude = std::clamp(MagVal, 0.0, 9.9);
					S.PollIntervalSec = std::clamp<int>(static_cast<int>(::GetDlgItemInt(hDlg, IDC_POLL_INTERVAL, nullptr, FALSE)), 10, 600);
					S.DisplayDuration = std::clamp<int>(static_cast<int>(::GetDlgItemInt(hDlg, IDC_DISPLAY_DURATION, nullptr, FALSE)), 3, 120);
					const int Sel = static_cast<int>(::SendDlgItemMessageW(hDlg, IDC_POSITION, CB_GETCURSEL, 0, 0));
					if (Sel >= 0 && Sel <= 3)
						S.Position = Sel;
					S.ShowMinimap = (::IsDlgButtonChecked(hDlg, IDC_SHOW_MINIMAP) == BST_CHECKED);
					const int MapSel = static_cast<int>(::SendDlgItemMessageW(hDlg, IDC_MINIMAP_POSITION, CB_GETCURSEL, 0, 0));
					if (MapSel >= 0 && MapSel <= 4)
						S.MinimapPosition = MapSel;
					S.PlaySound = (::IsDlgButtonChecked(hDlg, IDC_PLAY_SOUND) == BST_CHECKED);
					S.ShowOnStartup = (::IsDlgButtonChecked(hDlg, IDC_SHOW_ON_STARTUP) == BST_CHECKED);
					return S;
				};

				switch (LOWORD(wParam)) {
				case IDC_SHOW_MINIMAP:
					{
						const BOOL Checked = (::IsDlgButtonChecked(hDlg, IDC_SHOW_MINIMAP) == BST_CHECKED);
						::EnableWindow(::GetDlgItem(hDlg, IDC_MINIMAP_POSITION), Checked);
					}
					return TRUE;

				case IDC_TEST_ALERT:
					{
						const PluginSettings PreviewSettings = ReadFromDialog();
						pThis->TriggerTestAlert(&PreviewSettings);
						::SetDlgItemTextW(hDlg, IDC_STATUS_TEXT, pThis->GetStatusSummary().c_str());
					}
					return TRUE;

				case IDOK:
					pThis->ApplyNewSettings(ReadFromDialog());
					::EndDialog(hDlg, IDOK);
					return TRUE;

				case IDCANCEL:
					::EndDialog(hDlg, IDCANCEL);
					return TRUE;
				}
			}
			break;
		}
		return FALSE;
	}

	ULONG_PTR             m_GdiToken       = 0;
	bool                  m_GdiInitialized = false;
	bool                  m_Enabled        = false;
	HWND                  m_hwndWorker     = nullptr;
	std::wstring          m_IniPath;

	mutable std::mutex       m_Mutex;
	PluginSettings           m_Settings;
	QuakeInfo                m_LatestQuake;
	std::optional<QuakeInfo> m_PendingAlert;
	bool                     m_HasLatest      = false;
	std::wstring             m_LastNotifiedKey;

	HttpCancelContext        m_HttpCancel;
	HANDLE                   m_hStopEvent     = nullptr;
	HANDLE                m_hWakeEvent     = nullptr;
	std::thread           m_PollThread;

	CQuakeOverlayWindow   m_Overlay;
};

} // namespace


TVTest::CTVTestPlugin *CreatePluginClass()
{
	return new CSismosCLPlugin;
}
