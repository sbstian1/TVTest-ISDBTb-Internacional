// sismosCL — TVTest Plugin (ISDB-Tb Internacional)
// Displays real-time Chilean earthquake telop alerts (NHK broadcast style) over TVTest video
// using https://api.gael.cloud/general/public/sismos + embedded chime audio.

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
#include <gdiplus.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cwchar>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#define TVTEST_PLUGIN_CLASS_IMPLEMENT
#include "../../sdk/TVTestPlugin.h"
#include "resource.h"

#pragma comment(lib, "winhttp.lib")
#pragma comment(lib, "gdiplus.lib")
#pragma comment(lib, "winmm.lib")


namespace
{

constexpr wchar_t kPluginName[]        = L"sismosCL";
constexpr wchar_t kPluginCopyright[]   = L"TVTest-ISDBTb-Internacional";
constexpr wchar_t kPluginDescription[] = L"Muestra alertas sísmicas de Chile estilo NHK sobre el video (CSN / Gael Cloud)";
constexpr wchar_t kOverlayWndClass[]   = L"TVTestSismosCL_OverlayWnd";
constexpr wchar_t kWorkerWndClass[]    = L"TVTestSismosCL_WorkerWnd";

constexpr UINT WM_APP_NEW_QUAKE  = WM_APP + 101;
constexpr UINT WM_APP_SYNC_POS   = WM_APP + 102;

constexpr UINT_PTR TIMER_ID_HIDE = 1;
constexpr UINT_PTR TIMER_ID_FADE = 2;
constexpr UINT_PTR TIMER_ID_POS  = 3;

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

struct QuakeInfo
{
	std::wstring Fecha;          // "2026-12-30 23:01:28"
	std::wstring Profundidad;    // "180"
	std::wstring MagnitudStr;    // "3.6"
	double       Magnitud = 0.0; // 3.6
	std::wstring RefGeografica;  // "79 km al NE de San Pedro de Atacama"

	bool IsValid() const noexcept
	{
		return !Fecha.empty() && !RefGeografica.empty() && !MagnitudStr.empty();
	}

	std::wstring MakeKey() const
	{
		return Fecha + L"|" + RefGeografica;
	}
};

struct PluginSettings
{
	double MinMagnitude     = 3.0;
	int    PollIntervalSec  = 30;
	int    DisplayDuration  = 15;
	int    Position         = POS_TOP_CENTER;
	bool   PlaySound        = true;
	bool   ShowOnStartup    = false;
	std::wstring CustomWavPath;
};

// ---------------------------------------------------------------------------
// UTF-8 & Minimal JSON helpers (no external JSON dependency)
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

bool ExtractJsonStringField(const std::string &Obj, const char *pKey, std::wstring &OutValue)
{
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

	// Handle quoted string or unquoted numeric value
	if (Obj[Pos] != '"') {
		size_t End = Pos;
		while (End < Obj.size() && Obj[End] != ',' && Obj[End] != '}' && Obj[End] != '\r' && Obj[End] != '\n')
			++End;
		std::string Raw = Obj.substr(Pos, End - Pos);
		while (!Raw.empty() && (Raw.back() == ' ' || Raw.back() == '\t'))
			Raw.pop_back();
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
				if (Pos + 4 <= Obj.size()) {
					unsigned int Code = 0;
					for (int k = 0; k < 4; ++k) {
						char h = Obj[Pos + k];
						Code <<= 4;
						if (h >= '0' && h <= '9') Code |= static_cast<unsigned int>(h - '0');
						else if (h >= 'a' && h <= 'f') Code |= static_cast<unsigned int>(h - 'a' + 10);
						else if (h >= 'A' && h <= 'F') Code |= static_cast<unsigned int>(h - 'A' + 10);
					}
					Pos += 4;
					if (Code < 0x80) {
						DecodedUtf8.push_back(static_cast<char>(Code));
					} else if (Code < 0x800) {
						DecodedUtf8.push_back(static_cast<char>(0xC0 | (Code >> 6)));
						DecodedUtf8.push_back(static_cast<char>(0x80 | (Code & 0x3F)));
					} else {
						DecodedUtf8.push_back(static_cast<char>(0xE0 | (Code >> 12)));
						DecodedUtf8.push_back(static_cast<char>(0x80 | ((Code >> 6) & 0x3F)));
						DecodedUtf8.push_back(static_cast<char>(0x80 | (Code & 0x3F)));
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

bool ParseFirstQuakeFromJson(const std::string &Json, QuakeInfo &Out)
{
	const size_t Start = Json.find('{');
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

	const std::string FirstObj = Json.substr(Start, End - Start + 1);
	QuakeInfo Q;
	ExtractJsonStringField(FirstObj, "Fecha", Q.Fecha);
	ExtractJsonStringField(FirstObj, "Profundidad", Q.Profundidad);
	ExtractJsonStringField(FirstObj, "Magnitud", Q.MagnitudStr);
	ExtractJsonStringField(FirstObj, "RefGeografica", Q.RefGeografica);

	// Normalize comma to dot if ever localized and parse magnitude
	std::wstring MagNorm = Q.MagnitudStr;
	std::replace(MagNorm.begin(), MagNorm.end(), L',', L'.');
	Q.Magnitud = std::wcstod(MagNorm.c_str(), nullptr);

	if (!Q.IsValid())
		return false;

	Out = std::move(Q);
	return true;
}

bool FetchLatestQuake(QuakeInfo &Out)
{
	HINTERNET hSession = ::WinHttpOpen(
		L"TVTest-sismosCL/1.0",
		WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
		WINHTTP_NO_PROXY_NAME,
		WINHTTP_NO_PROXY_BYPASS,
		0);
	if (hSession == nullptr)
		return false;

	::WinHttpSetTimeouts(hSession, 5000, 5000, 5000, 8000);

	HINTERNET hConnect = ::WinHttpConnect(hSession, L"api.gael.cloud", INTERNET_DEFAULT_HTTPS_PORT, 0);
	if (hConnect == nullptr) {
		::WinHttpCloseHandle(hSession);
		return false;
	}

	HINTERNET hRequest = ::WinHttpOpenRequest(
		hConnect, L"GET", L"/general/public/sismos",
		nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
		WINHTTP_FLAG_SECURE);
	if (hRequest == nullptr) {
		::WinHttpCloseHandle(hConnect);
		::WinHttpCloseHandle(hSession);
		return false;
	}

	bool OK = false;
	if (::WinHttpSendRequest(
			hRequest,
			L"Accept: application/json\r\nCache-Control: no-cache\r\n", -1L,
			WINHTTP_NO_REQUEST_DATA, 0, 0, 0)
		&& ::WinHttpReceiveResponse(hRequest, nullptr)) {

		DWORD StatusCode = 0;
		DWORD StatusSize = sizeof(StatusCode);
		if (::WinHttpQueryHeaders(
				hRequest,
				WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
				WINHTTP_HEADER_NAME_BY_INDEX,
				&StatusCode, &StatusSize, WINHTTP_NO_HEADER_INDEX)
			&& StatusCode == 200) {

			std::string Body;
			Body.reserve(8192);
			constexpr size_t kMaxBody = 256 * 1024;
			DWORD Avail = 0;
			while (::WinHttpQueryDataAvailable(hRequest, &Avail) && Avail > 0 && Body.size() < kMaxBody) {
				const DWORD ToRead = std::min<DWORD>(Avail, 8192);
				char Buf[8192];
				DWORD Read = 0;
				if (!::WinHttpReadData(hRequest, Buf, ToRead, &Read) || Read == 0)
					break;
				Body.append(Buf, Read);
			}

			OK = ParseFirstQuakeFromJson(Body, Out);
		}
	}

	::WinHttpCloseHandle(hRequest);
	::WinHttpCloseHandle(hConnect);
	::WinHttpCloseHandle(hSession);
	return OK;
}

// ---------------------------------------------------------------------------
// Locate TVTest Video Container window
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
	// Enumerate ALL top-level windows of this process because TVTest creates a separate
	// top-level fullscreen window (CFullscreen) and reparents "TVTest Video Container" into it.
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
		return Gdiplus::Color(245, 0, 155, 20);    // NHK Green (Shindo 3 — exact photo match)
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

// ---------------------------------------------------------------------------
// NHK Telop Layered Overlay Window (click-through, per-pixel alpha)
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
			::KillTimer(m_hwnd, TIMER_ID_HIDE);
			::KillTimer(m_hwnd, TIMER_ID_FADE);
			::KillTimer(m_hwnd, TIMER_ID_POS);
			::DestroyWindow(m_hwnd);
			m_hwnd = nullptr;
		}
		FreeBitmap();
	}

	void ShowAlert(HWND hwndApp, const QuakeInfo &Quake, const PluginSettings &Settings)
	{
		m_hwndApp   = hwndApp;
		m_Quake     = Quake;
		m_Position  = Settings.Position;
		m_DurationMs = static_cast<DWORD>(std::clamp(Settings.DisplayDuration, 3, 120)) * 1000U;

		HWND hwndContainer = FindTVTestVideoContainer(hwndApp);
		if (hwndContainer == nullptr)
			return;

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
		m_hwndContainer = hwndContainer;

		RECT rcContainer = {};
		::GetClientRect(hwndContainer, &rcContainer);
		const int VideoW = std::max<int>(320, rcContainer.right - rcContainer.left);
		const int VideoH = std::max<int>(180, rcContainer.bottom - rcContainer.top);

		if (!RenderTelopBitmap(VideoW, VideoH))
			return;

		m_Visible = true;
		m_FadingOut = false;
		m_Alpha = 255;

		UpdateWindowPositionAndAlpha(hwndContainer);
		::ShowWindow(m_hwnd, SW_SHOWNOACTIVATE);
		::BringWindowToTop(m_hwnd);

		::KillTimer(m_hwnd, TIMER_ID_FADE);
		::SetTimer(m_hwnd, TIMER_ID_HIDE, m_DurationMs, nullptr);
		::SetTimer(m_hwnd, TIMER_ID_POS, 120, nullptr);
	}

	void HideAlert()
	{
		m_Visible = false;
		m_FadingOut = false;
		if (m_hwnd != nullptr) {
			::KillTimer(m_hwnd, TIMER_ID_HIDE);
			::KillTimer(m_hwnd, TIMER_ID_FADE);
			::KillTimer(m_hwnd, TIMER_ID_POS);
			::ShowWindow(m_hwnd, SW_HIDE);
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
			m_hwndContainer = hwndContainer;
		}

		RECT rc = {};
		::GetClientRect(hwndContainer, &rc);
		const int VideoW = std::max<int>(320, rc.right - rc.left);
		const int VideoH = std::max<int>(180, rc.bottom - rc.top);
		if (std::abs(VideoW - m_LastVideoW) > 16 || std::abs(VideoH - m_LastVideoH) > 16) {
			RenderTelopBitmap(VideoW, VideoH);
		}

		UpdateWindowPositionAndAlpha(hwndContainer);
		if (!::IsWindowVisible(m_hwnd))
			::ShowWindow(m_hwnd, SW_SHOWNOACTIVATE);
		::BringWindowToTop(m_hwnd);
	}

private:
	void FreeBitmap()
	{
		if (m_hBitmap != nullptr) {
			::DeleteObject(m_hBitmap);
			m_hBitmap = nullptr;
		}
		m_BmpW = 0;
		m_BmpH = 0;
	}

	bool RenderTelopBitmap(int VideoW, int VideoH)
	{
		FreeBitmap();

		m_LastVideoW = VideoW;
		m_LastVideoH = VideoH;

		// Scale cleanly with video height (1080p = 1.0x reference, matching NHK broadcast telop proportions)
		const float Scale = std::clamp(static_cast<float>(VideoH) / 1080.0f, 0.52f, 2.2f);
		const float FontSize1 = std::max(17.0f, 35.0f * Scale);
		const float FontSize2 = std::max(15.0f, 31.0f * Scale);
		const float BadgeFontSize = std::max(17.0f, 35.0f * Scale);
		const float Outline1 = std::max(4.0f, FontSize1 * 0.23f);
		const float Outline2 = std::max(3.6f, FontSize2 * 0.23f);
		const float BadgeOutline = std::max(3.8f, BadgeFontSize * 0.22f);

		// Format badge & telop lines
		wchar_t szMag[32];
		std::swprintf(szMag, _countof(szMag), L"M %.1f", m_Quake.Magnitud);
		const std::wstring BadgeText = szMag;

		const std::wstring Line1 = L"SISMO  " + m_Quake.RefGeografica;

		std::wstring TimeHM = ExtractTimeHM(m_Quake.Fecha);
		std::wstring Line2 = L"Profundidad: " + m_Quake.Profundidad + L" km";
		if (!TimeHM.empty())
			Line2 += L"   " + TimeHM + L" hrs";

		// Pick crisp bold sans-serif font (Segoe UI Bold / Arial Bold)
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

		const float PadOuter   = std::max(8.0f, 12.0f * Scale);
		const float BadgePadX  = std::max(10.0f, 18.0f * Scale);
		const float BadgePadY  = std::max(4.0f, 7.0f * Scale);
		const float BadgeBorder = std::max(2.0f, 2.5f * Scale);
		const float GapAfterBadge = std::max(12.0f, 22.0f * Scale);
		const float LineGap    = std::max(4.0f, 8.0f * Scale);

		const float BadgeW = std::ceil(rcBadgeText.Width + BadgePadX * 2.0f);
		const float BadgeH = std::ceil(std::max(rcBadgeText.Height, rcLine1.Height) + BadgePadY * 2.0f);

		const float TextBlockW = std::ceil(std::max(rcLine1.Width, rcLine2.Width));
		const float MaxTotalW = std::max(300.0f, static_cast<float>(VideoW) * 0.92f);

		float TotalW = PadOuter * 2.0f + BadgeW + GapAfterBadge + TextBlockW + Outline1;
		float FitScale = 1.0f;
		if (TotalW > MaxTotalW) {
			FitScale = MaxTotalW / TotalW;
		}

		const float EffFont1 = FontSize1 * FitScale;
		const float EffFont2 = FontSize2 * FitScale;
		const float EffBadgeFont = BadgeFontSize * FitScale;
		const float EffOut1 = std::max(3.2f, Outline1 * FitScale);
		const float EffOut2 = std::max(3.0f, Outline2 * FitScale);
		const float EffBadgeOut = std::max(3.0f, BadgeOutline * FitScale);

		const Gdiplus::RectF rBT = MeasurePath(BadgeText, EffBadgeFont, EffBadgeOut);
		const Gdiplus::RectF rL1 = MeasurePath(Line1, EffFont1, EffOut1);
		const Gdiplus::RectF rL2 = MeasurePath(Line2, EffFont2, EffOut2);

		const float EffBadgeW = std::ceil(rBT.Width + (BadgePadX * FitScale) * 2.0f);
		const float EffBadgeH = std::ceil(std::max(rBT.Height, rL1.Height) + (BadgePadY * FitScale) * 2.0f);
		const float EffGap    = GapAfterBadge * FitScale;
		const float EffLineGap = LineGap * FitScale;

		const int BmpW = static_cast<int>(std::ceil(PadOuter * 2.0f + EffBadgeW + EffGap + std::max(rL1.Width, rL2.Width) + EffOut1));
		const int BmpH = static_cast<int>(std::ceil(PadOuter * 2.0f + EffBadgeH + EffLineGap + rL2.Height + EffOut2));
		if (BmpW <= 0 || BmpH <= 0)
			return false;

		BITMAPINFO bmi = {};
		bmi.bmiHeader.biSize        = sizeof(BITMAPINFOHEADER);
		bmi.bmiHeader.biWidth       = BmpW;
		bmi.bmiHeader.biHeight      = -BmpH; // top-down DIB
		bmi.bmiHeader.biPlanes      = 1;
		bmi.bmiHeader.biBitCount    = 32;
		bmi.bmiHeader.biCompression = BI_RGB;

		void *pBits = nullptr;
		HDC hScreenDC = ::GetDC(nullptr);
		m_hBitmap = ::CreateDIBSection(hScreenDC, &bmi, DIB_RGB_COLORS, &pBits, nullptr, 0);
		::ReleaseDC(nullptr, hScreenDC);
		if (m_hBitmap == nullptr || pBits == nullptr)
			return false;

		std::memset(pBits, 0, static_cast<size_t>(BmpW) * static_cast<size_t>(BmpH) * 4);
		m_BmpW = BmpW;
		m_BmpH = BmpH;

		HDC hMemDC = ::CreateCompatibleDC(nullptr);
		HGDIOBJ hOldBmp = ::SelectObject(hMemDC, m_hBitmap);

		{
			Gdiplus::Graphics G(hMemDC);
			G.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
			G.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHighQuality);
			G.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAliasGridFit);

			// 1. NHK Magnitude Badge (sharp solid colored rectangle with crisp black frame)
			const float BadgeX = PadOuter;
			const float BadgeY = PadOuter;
			const Gdiplus::RectF BadgeRect(BadgeX, BadgeY, EffBadgeW, EffBadgeH);

			// Subtle drop shadow under badge
			{
				Gdiplus::SolidBrush ShadowBrush(Gdiplus::Color(110, 0, 0, 0));
				G.FillRectangle(&ShadowBrush, BadgeX + 2.0f, BadgeY + 2.0f, EffBadgeW, EffBadgeH);
			}

			// Solid NHK severity color fill
			Gdiplus::SolidBrush BadgeBrush(GetMagnitudeBadgeColor(m_Quake.Magnitud));
			G.FillRectangle(&BadgeBrush, BadgeRect);

			// Subtle top bevel highlight (matches NHK broadcast telop polish)
			{
				Gdiplus::LinearGradientBrush Sheen(
					Gdiplus::PointF(BadgeX, BadgeY),
					Gdiplus::PointF(BadgeX, BadgeY + EffBadgeH * 0.45f),
					Gdiplus::Color(48, 255, 255, 255),
					Gdiplus::Color(0, 255, 255, 255));
				G.FillRectangle(&Sheen, BadgeX, BadgeY, EffBadgeW, EffBadgeH * 0.45f);
			}

			// Crisp black frame around badge (exact NHK 震度3 box look)
			Gdiplus::Pen BorderPen(Gdiplus::Color(255, 0, 0, 0), BadgeBorder);
			BorderPen.SetAlignment(Gdiplus::PenAlignmentInset);
			G.DrawRectangle(&BorderPen, BadgeRect);

			// Magnitude text centered inside badge
			const float BadgeTextX = BadgeX + (EffBadgeW - rBT.Width) * 0.5f - rBT.X;
			const float BadgeTextY = BadgeY + (EffBadgeH - rBT.Height) * 0.5f - rBT.Y;
			DrawOutlinedBroadcastText(
				G, BadgeText, FontFam, Gdiplus::FontStyleBold,
				EffBadgeFont, BadgeTextX, BadgeTextY, EffBadgeOut, Fmt);

			// 2. Line 1: "SISMO  <RefGeografica>" — aligned vertically with the badge
			const float TextX = BadgeX + EffBadgeW + EffGap;
			const float Line1Y = BadgeY + (EffBadgeH - rL1.Height) * 0.5f - rL1.Y;
			DrawOutlinedBroadcastText(
				G, Line1, FontFam, Gdiplus::FontStyleBold,
				EffFont1, TextX - rL1.X, Line1Y, EffOut1, Fmt);

			// 3. Line 2: "Profundidad: XX km   HH:MM hrs" — directly below Line 1 (aligned left with Line 1)
			const float Line2Y = BadgeY + EffBadgeH + EffLineGap - rL2.Y;
			DrawOutlinedBroadcastText(
				G, Line2, FontFam, Gdiplus::FontStyleBold,
				EffFont2, TextX - rL2.X, Line2Y, EffOut2, Fmt);
		}

		::SelectObject(hMemDC, hOldBmp);
		::DeleteDC(hMemDC);
		return true;
	}

	void UpdateWindowPositionAndAlpha(HWND hwndContainer)
	{
		if (m_hwnd == nullptr || m_hBitmap == nullptr || m_BmpW <= 0 || m_BmpH <= 0)
			return;

		RECT rc = {};
		::GetClientRect(hwndContainer, &rc);

		const int VideoW = rc.right - rc.left;
		const int VideoH = rc.bottom - rc.top;
		const int MarginX = std::max(16, static_cast<int>(VideoW * 0.035f));
		const int MarginY = std::max(14, static_cast<int>(VideoH * 0.030f));

		int X = MarginX;
		int Y = MarginY;

		switch (m_Position) {
		case POS_TOP_CENTER:
			X = (VideoW - m_BmpW) / 2;
			Y = MarginY;
			break;
		case POS_TOP_LEFT:
			X = MarginX;
			Y = MarginY;
			break;
		case POS_BOTTOM_CENTER:
			X = (VideoW - m_BmpW) / 2;
			Y = VideoH - m_BmpH - MarginY;
			break;
		case POS_BOTTOM_LEFT:
			X = MarginX;
			Y = VideoH - m_BmpH - MarginY;
			break;
		}

		::SetWindowPos(m_hwnd, HWND_TOP, X, Y, m_BmpW, m_BmpH, SWP_NOACTIVATE);

		HDC hWndDC = ::GetDC(m_hwnd);
		HDC hMemDC = ::CreateCompatibleDC(hWndDC);
		HGDIOBJ hOldBmp = ::SelectObject(hMemDC, m_hBitmap);

		POINT ptSrc = { 0, 0 };
		SIZE szDst = { m_BmpW, m_BmpH };
		BLENDFUNCTION bf = {};
		bf.BlendOp             = AC_SRC_OVER;
		bf.BlendFlags          = 0;
		bf.SourceConstantAlpha = m_Alpha;
		bf.AlphaFormat         = AC_SRC_ALPHA;

		::UpdateLayeredWindow(m_hwnd, hWndDC, nullptr, &szDst, hMemDC, &ptSrc, 0, &bf, ULW_ALPHA);

		::SelectObject(hMemDC, hOldBmp);
		::DeleteDC(hMemDC);
		::ReleaseDC(m_hwnd, hWndDC);
	}

	static LRESULT CALLBACK WndProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
	{
		if (uMsg == WM_NCCREATE) {
			auto *pCS = reinterpret_cast<CREATESTRUCTW *>(lParam);
			::SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(pCS->lpCreateParams));
			return TRUE;
		}

		auto *pThis = reinterpret_cast<CQuakeOverlayWindow *>(::GetWindowLongPtrW(hwnd, GWLP_USERDATA));
		if (pThis != nullptr)
			return pThis->HandleMessage(hwnd, uMsg, wParam, lParam);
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
						UpdateWindowPositionAndAlpha(hwndContainer);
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

	HINSTANCE m_hInst         = nullptr;
	HWND      m_hwnd          = nullptr;
	HWND      m_hwndApp       = nullptr;
	HWND      m_hwndContainer = nullptr;
	HBITMAP   m_hBitmap    = nullptr;
	int       m_BmpW       = 0;
	int       m_BmpH       = 0;
	int       m_LastVideoW = 0;
	int       m_LastVideoH = 0;
	int       m_Position   = POS_TOP_CENTER;
	DWORD     m_DurationMs = 15000;
	BYTE      m_Alpha      = 255;
	bool      m_Visible    = false;
	bool      m_FadingOut  = false;
	QuakeInfo m_Quake;
};

// ---------------------------------------------------------------------------
// Main TVTest Plugin Class
// ---------------------------------------------------------------------------

class CAlertaSismosPlugin
	: public TVTest::CTVTestPlugin
{
public:
	CAlertaSismosPlugin() = default;
	~CAlertaSismosPlugin() override { Finalize(); }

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
		if (Gdiplus::GdiplusStartup(&m_GdiToken, &gdiInput, nullptr) == Gdiplus::Ok)
			m_GdiInitialized = true;

		InitIniPath();
		LoadSettings();

		m_Overlay.Initialize(g_hinstDLL);
		CreateWorkerWindow();

		// Register commands assignable to keyboard shortcuts / TVTest menu
		m_pApp->RegisterCommand(CMD_SHOW_LATEST, L"ShowLatestQuake", L"sismosCL: Mostrar último sismo");
		m_pApp->RegisterCommand(CMD_HIDE_ALERT,  L"HideQuakeAlert",  L"sismosCL: Ocultar aviso");
		m_pApp->RegisterCommand(CMD_REFRESH_NOW, L"RefreshQuakeNow", L"sismosCL: Consultar API ahora");

		m_pApp->SetEventCallback(EventCallback, this);
		return true;
	}

	bool Finalize() override
	{
		StopPollingThread();
		m_Overlay.Destroy();
		DestroyWorkerWindow();

		if (m_GdiInitialized) {
			Gdiplus::GdiplusShutdown(m_GdiToken);
			m_GdiInitialized = false;
		}
		return true;
	}

	void TriggerTestAlert()
	{
		QuakeInfo Q;
		{
			std::lock_guard<std::mutex> Lock(m_Mutex);
			if (m_HasLatest)
				Q = m_LatestQuake;
		}
		if (!Q.IsValid()) {
			// Fallback sample if offline or initial fetch hasn't completed yet
			Q.Fecha         = L"2026-12-30 21:15:36";
			Q.Profundidad   = L"44";
			Q.MagnitudStr   = L"4.3";
			Q.Magnitud      = 4.3;
			Q.RefGeografica = L"24 km al O de La Ligua";
		}
		DisplayAlertOnUI(Q);
	}

	std::wstring GetStatusSummary() const
	{
		std::lock_guard<std::mutex> Lock(m_Mutex);
		if (!m_HasLatest)
			return L"Último sismo: aún sin datos (esperando respuesta de la API)...";
		wchar_t szBuf[256];
		std::swprintf(
			szBuf, _countof(szBuf),
			L"Último sismo: M %.1f — %s (Prof. %s km, %s)",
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
		std::wstring MagStr(szBuf);
		std::replace(MagStr.begin(), MagStr.end(), L',', L'.');
		m_Settings.MinMagnitude = std::clamp(std::wcstod(MagStr.c_str(), nullptr), 0.0, 9.9);

		m_Settings.PollIntervalSec = std::clamp<int>(
			::GetPrivateProfileIntW(L"Settings", L"PollIntervalSec", 30, m_IniPath.c_str()), 10, 600);
		m_Settings.DisplayDuration = std::clamp<int>(
			::GetPrivateProfileIntW(L"Settings", L"DisplayDuration", 15, m_IniPath.c_str()), 3, 120);
		m_Settings.Position = std::clamp<int>(
			::GetPrivateProfileIntW(L"Settings", L"Position", POS_TOP_CENTER, m_IniPath.c_str()), 0, 3);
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

		PluginSettings S = GetSettingsCopy();
		wchar_t szBuf[64];

		std::swprintf(szBuf, _countof(szBuf), L"%.1f", S.MinMagnitude);
		::WritePrivateProfileStringW(L"Settings", L"MinMagnitude", szBuf, m_IniPath.c_str());

		std::swprintf(szBuf, _countof(szBuf), L"%d", S.PollIntervalSec);
		::WritePrivateProfileStringW(L"Settings", L"PollIntervalSec", szBuf, m_IniPath.c_str());

		std::swprintf(szBuf, _countof(szBuf), L"%d", S.DisplayDuration);
		::WritePrivateProfileStringW(L"Settings", L"DisplayDuration", szBuf, m_IniPath.c_str());

		std::swprintf(szBuf, _countof(szBuf), L"%d", S.Position);
		::WritePrivateProfileStringW(L"Settings", L"Position", szBuf, m_IniPath.c_str());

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

		m_hStopEvent = ::CreateEventW(nullptr, TRUE, FALSE, nullptr);
		m_hWakeEvent = ::CreateEventW(nullptr, FALSE, FALSE, nullptr);
		m_PollThread = std::thread([this]() { PollLoop(); });
	}

	void StopPollingThread()
	{
		if (m_hStopEvent != nullptr)
			::SetEvent(m_hStopEvent);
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

		for (;;) {
			QuakeInfo Q;
			if (FetchLatestQuake(Q)) {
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
				}
				FirstFetch = false;

				if (ShouldAlert && m_hwndWorker != nullptr) {
					auto *pCopy = new QuakeInfo(Q);
					if (!::PostMessageW(m_hwndWorker, WM_APP_NEW_QUAKE, 0, reinterpret_cast<LPARAM>(pCopy)))
						delete pCopy;
				}
			}

			const int IntervalSec = GetSettingsCopy().PollIntervalSec;
			HANDLE Handles[2] = { m_hStopEvent, m_hWakeEvent };
			const DWORD Wait = ::WaitForMultipleObjects(2, Handles, FALSE, static_cast<DWORD>(IntervalSec) * 1000U);
			if (Wait == WAIT_OBJECT_0)
				break; // stop requested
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

	void DisplayAlertOnUI(const QuakeInfo &Quake)
	{
		const PluginSettings Settings = GetSettingsCopy();
		PlayAlertChime(Settings);
		m_Overlay.ShowAlert(m_pApp->GetAppWindow(), Quake, Settings);
	}

	void OnPluginEnable(bool Enable)
	{
		m_Enabled = Enable;
		if (Enable) {
			StartPollingThread();
		} else {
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
		auto *pThis = static_cast<CAlertaSismosPlugin *>(pClientData);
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

		auto *pThis = reinterpret_cast<CAlertaSismosPlugin *>(::GetWindowLongPtrW(hwnd, GWLP_USERDATA));
		if (pThis != nullptr) {
			if (uMsg == WM_APP_NEW_QUAKE) {
				std::unique_ptr<QuakeInfo> pQuake(reinterpret_cast<QuakeInfo *>(lParam));
				if (pThis->m_Enabled && pQuake && pQuake->IsValid())
					pThis->DisplayAlertOnUI(*pQuake);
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
				auto *pThis = reinterpret_cast<CAlertaSismosPlugin *>(lParam);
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

				::CheckDlgButton(hDlg, IDC_PLAY_SOUND, S.PlaySound ? BST_CHECKED : BST_UNCHECKED);
				::CheckDlgButton(hDlg, IDC_SHOW_ON_STARTUP, S.ShowOnStartup ? BST_CHECKED : BST_UNCHECKED);

				::SetDlgItemTextW(hDlg, IDC_STATUS_TEXT, pThis->GetStatusSummary().c_str());
				return TRUE;
			}

		case WM_COMMAND:
			{
				auto *pThis = reinterpret_cast<CAlertaSismosPlugin *>(::GetWindowLongPtrW(hDlg, DWLP_USER));
				if (pThis == nullptr)
					break;

				auto ReadFromDialog = [&]() -> PluginSettings {
					PluginSettings S = pThis->GetSettingsCopy();
					wchar_t szMag[32] = {};
					::GetDlgItemTextW(hDlg, IDC_MIN_MAGNITUDE, szMag, _countof(szMag));
					std::wstring MagStr(szMag);
					std::replace(MagStr.begin(), MagStr.end(), L',', L'.');
					S.MinMagnitude = std::clamp(std::wcstod(MagStr.c_str(), nullptr), 0.0, 9.9);
					S.PollIntervalSec = std::clamp<int>(static_cast<int>(::GetDlgItemInt(hDlg, IDC_POLL_INTERVAL, nullptr, FALSE)), 10, 600);
					S.DisplayDuration = std::clamp<int>(static_cast<int>(::GetDlgItemInt(hDlg, IDC_DISPLAY_DURATION, nullptr, FALSE)), 3, 120);
					const int Sel = static_cast<int>(::SendDlgItemMessageW(hDlg, IDC_POSITION, CB_GETCURSEL, 0, 0));
					if (Sel >= 0 && Sel <= 3)
						S.Position = Sel;
					S.PlaySound = (::IsDlgButtonChecked(hDlg, IDC_PLAY_SOUND) == BST_CHECKED);
					S.ShowOnStartup = (::IsDlgButtonChecked(hDlg, IDC_SHOW_ON_STARTUP) == BST_CHECKED);
					return S;
				};

				switch (LOWORD(wParam)) {
				case IDC_TEST_ALERT:
					pThis->ApplyNewSettings(ReadFromDialog());
					pThis->TriggerTestAlert();
					::SetDlgItemTextW(hDlg, IDC_STATUS_TEXT, pThis->GetStatusSummary().c_str());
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

	mutable std::mutex    m_Mutex;
	PluginSettings        m_Settings;
	QuakeInfo             m_LatestQuake;
	bool                  m_HasLatest      = false;
	std::wstring          m_LastNotifiedKey;

	HANDLE                m_hStopEvent     = nullptr;
	HANDLE                m_hWakeEvent     = nullptr;
	std::thread           m_PollThread;

	CQuakeOverlayWindow   m_Overlay;
};

} // namespace


TVTest::CTVTestPlugin *CreatePluginClass()
{
	return new CAlertaSismosPlugin;
}
