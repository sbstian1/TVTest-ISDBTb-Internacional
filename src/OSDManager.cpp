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
#include "OSDManager.h"
#include "AppMain.h"
#include "LogoManager.h"
#include "EpgUtil.h"
#include <algorithm>
#include "Common/DebugDef.h"


namespace TVTest
{


COSDManager::COSDManager(const COSDOptions *pOptions)
	: m_pOptions(pOptions)
{
}


bool COSDManager::Initialize()
{
	InitializeUI();

	return true;
}


void COSDManager::SetEventHandler(CEventHandler *pEventHandler)
{
	m_pEventHandler = pEventHandler;
}


void COSDManager::Reset()
{
	m_OSD.Destroy();
	m_OSDBitmap.Destroy();
	m_VolumeOSD.Destroy();
	m_VolumeOSDBitmap.Destroy();
	m_EventInfoOSD.Hide();
}


void COSDManager::ClearOSD()
{
	ClearCompositedOSD();
	m_OSD.Hide();
	m_VolumeOSD.Hide();
}


void COSDManager::ClearCompositedOSD()
{
	LibISDB::ViewerFilter *pViewer = GetAppClass().CoreEngine.GetFilter<LibISDB::ViewerFilter>();
	if (pViewer != nullptr)
		pViewer->ClearOSD();
}


void COSDManager::OnParentMove()
{
	m_OSD.OnParentMove();
	m_VolumeOSD.OnParentMove();
	m_EventInfoOSD.OnParentMove();
}


void COSDManager::AdjustPosition()
{
	if (m_EventInfoOSD.IsCreated()) {
		OSDClientInfo ClientInfo;
		ClientInfo.fForcePseudoOSD = true;
		if (m_pEventHandler->GetOSDClientInfo(&ClientInfo)) {
			RECT Rect = ClientInfo.ClientRect;
			if (m_EventInfoOSD.AdjustPosition(&Rect)) {
				m_EventInfoOSD.SetPosition(Rect);
			}
		}
	}
}


bool COSDManager::ShowOSD(LPCTSTR pszText, ShowFlag Flags)
{
	if (IsStringEmpty(pszText))
		return false;

	pszText = GetAppClass().LanguageManager.Translate(pszText);

	const CAppMain &App = GetAppClass();
	const CCoreEngine &CoreEngine = App.CoreEngine;
	const LibISDB::ViewerFilter *pViewer = CoreEngine.GetFilter<LibISDB::ViewerFilter>();

	if (pViewer == nullptr)
		return false;

	OSDClientInfo ClientInfo;
	ClientInfo.fForcePseudoOSD = false;
	if (!m_pEventHandler->GetOSDClientInfo(&ClientInfo))
		return false;
	if (!!(Flags & ShowFlag::Pseudo))
		ClientInfo.fForcePseudoOSD = true;

	DWORD FadeTime;
	if (!!(Flags & ShowFlag::NoFade))
		FadeTime = 0;
	else
		FadeTime = m_pOptions->GetFadeTime();

	if (!m_pOptions->GetPseudoOSD() && !ClientInfo.fForcePseudoOSD
			&& pViewer->IsDrawTextSupported()) {
		CompositeText(pszText, ClientInfo.ClientRect, 0, FadeTime);
	} else if (m_pOptions->IsModernOSD() && m_pOptions->GetLayeredWindow()) {
		ShowModernTextOSD(pszText, ClientInfo, FadeTime);
	} else {
		m_OSD.SetText(pszText);
		CreateTextOSD(pszText, ClientInfo);
		m_OSD.SetTextColor(m_pOptions->GetTextColor());
		m_OSD.Show(FadeTime, false);
	}

	return true;
}


void COSDManager::HideOSD()
{
	m_OSD.Hide();
}


bool COSDManager::ShowChannelOSD(const CChannelInfo *pInfo, LPCTSTR pszText, bool fChanging)
{
	if (m_pEventHandler == nullptr || pInfo == nullptr)
		return false;

	CAppMain &App = GetAppClass();
	const CCoreEngine &CoreEngine = App.CoreEngine;
	const LibISDB::ViewerFilter *pViewer = CoreEngine.GetFilter<LibISDB::ViewerFilter>();

	if (pViewer == nullptr)
		return false;

	OSDClientInfo ClientInfo;
	ClientInfo.fForcePseudoOSD = false;
	ClientInfo.fAnimation = m_Style.fChannelAnimation && !fChanging;
	if (!m_pEventHandler->GetOSDClientInfo(&ClientInfo))
		return false;
	if (!m_Style.fChannelAnimation || m_OSD.IsVisible())
		ClientInfo.fAnimation = false;

	if ((m_pOptions->GetPseudoOSD() || ClientInfo.fForcePseudoOSD || !pViewer->IsDrawTextSupported())
			&& m_pOptions->IsModernOSD() && m_pOptions->GetLayeredWindow()) {
		return ShowModernChannelOSD(pInfo, pszText, fChanging, ClientInfo);
	}

	const COSDOptions::ChannelChangeType ChangeType = m_pOptions->GetChannelChangeType();

	HBITMAP hbmLogo = nullptr;
	CPseudoOSD::ImageEffect ImageEffect = CPseudoOSD::ImageEffect::None;
	if (ChangeType != COSDOptions::ChannelChangeType::TextOnly) {
		hbmLogo = App.LogoManager.GetChannelLogoBitmap(
			*pInfo, CLogoManager::LOGOTYPE_BIG);
		if (hbmLogo != nullptr) {
			if (fChanging)
				ImageEffect = CPseudoOSD::ImageEffect::Dark;
			else if (StringUtility::IsEqualNoCase(m_Style.LogoEffect, TEXT("gloss")))
				ImageEffect = CPseudoOSD::ImageEffect::Gloss;
		}

		if (ChangeType == COSDOptions::ChannelChangeType::LogoOnly && hbmLogo != nullptr) {
			m_OSD.Create(ClientInfo.hwndParent, m_pOptions->GetLayeredWindow());
			m_OSD.SetImage(hbmLogo, ImageEffect);
			m_OSD.SetPosition(
				ClientInfo.ClientRect.left + m_Style.Margin.Left,
				ClientInfo.ClientRect.top + m_Style.Margin.Top,
				m_Style.LogoSize.Width, m_Style.LogoSize.Height);
			m_OSD.Show(m_pOptions->GetFadeTime(), ClientInfo.fAnimation);
			return true;
		}
	}

	if (!m_pOptions->GetPseudoOSD() && !ClientInfo.fForcePseudoOSD
			&& pViewer->IsDrawTextSupported()) {
		if (hbmLogo != nullptr) {
			m_OSD.Create(ClientInfo.hwndParent, m_pOptions->GetLayeredWindow());
			m_OSD.SetImage(hbmLogo, ImageEffect);
			m_OSD.SetPosition(
				ClientInfo.ClientRect.left + m_Style.Margin.Left,
				ClientInfo.ClientRect.top + m_Style.Margin.Top,
				m_Style.LogoSize.Width, m_Style.LogoSize.Height);
			m_OSD.Show(m_pOptions->GetFadeTime(), ClientInfo.fAnimation);
		}

		if (ChangeType != COSDOptions::ChannelChangeType::LogoOnly && !IsStringEmpty(pszText)) {
			CompositeText(
				pszText,
				ClientInfo.ClientRect,
				hbmLogo != nullptr ? static_cast<int>(m_Style.LogoSize.Width) : 0,
				m_pOptions->GetFadeTime());
		}
	} else {
		m_OSD.SetText(pszText, hbmLogo, m_Style.LogoSize.Width, m_Style.LogoSize.Height, ImageEffect);
		CreateTextOSD(pszText, ClientInfo, m_Style.LogoSize.Width, m_Style.LogoSize.Height);
		COLORREF cr;
		if (fChanging)
			cr = MixColor(m_pOptions->GetTextColor(), RGB(0, 0, 0), 160);
		else
			cr = m_pOptions->GetTextColor();
		m_OSD.SetTextColor(cr);
		m_OSD.Show(m_pOptions->GetFadeTime(), ClientInfo.fAnimation);
	}

	return true;
}


void COSDManager::HideChannelOSD()
{
	m_OSD.Hide();
}


bool COSDManager::ShowVolumeOSD(int Volume, bool fMute)
{
	if (m_pEventHandler == nullptr)
		return false;

	const CAppMain &App = GetAppClass();
	const CCoreEngine &CoreEngine = App.CoreEngine;
	LibISDB::ViewerFilter *pViewer = CoreEngine.GetFilter<LibISDB::ViewerFilter>();

	if (pViewer == nullptr)
		return false;

	OSDClientInfo ClientInfo;
	ClientInfo.fForcePseudoOSD = false;
	if (!m_pEventHandler->GetOSDClientInfo(&ClientInfo))
		return false;

	if ((m_pOptions->GetPseudoOSD() || ClientInfo.fForcePseudoOSD || !pViewer->IsDrawTextSupported())
			&& m_pOptions->IsModernOSD() && m_pOptions->GetLayeredWindow()) {
		return ShowModernVolumeOSD(Volume, fMute, ClientInfo);
	}

	const int VolumeSteps = std::clamp(m_Style.VolumeSteps.Value, 2, 100);
	TCHAR szText[256];
	CStaticStringFormatter Formatter(szText, lengthof(szText));
	int i;

	const int FillCount = std::clamp(Volume, 0, 100) * VolumeSteps / 100;
	for (i = 0; i < FillCount; i++)
		Formatter.Append(m_Style.VolumeTextFill.c_str());
	for (; i < VolumeSteps; i++)
		Formatter.Append(m_Style.VolumeTextRemain.c_str());
	Formatter.AppendFormat(TEXT(" {}"), Volume);

	LOGFONT lf = *m_pOptions->GetOSDFont();
	lf.lfWidth = 0;

	if (m_VolumeOSDMaxWidth == 0) {
		lf.lfHeight = -m_Style.VolumeTextSizeMax;
		const HFONT hfont = ::CreateFontIndirect(&lf);
		const HDC hdc = ::GetDC(ClientInfo.hwndParent);
		const HGDIOBJ hOldFont = ::SelectObject(hdc, hfont);

		RECT rcFill = {};
		::DrawText(
			hdc,
			m_Style.VolumeTextFill.data(), static_cast<int>(m_Style.VolumeTextFill.length()),
			&rcFill,
			DT_NOPREFIX | DT_SINGLELINE | DT_CALCRECT);

		RECT rcRemain = {};
		::DrawText(
			hdc,
			m_Style.VolumeTextRemain.data(), static_cast<int>(m_Style.VolumeTextRemain.length()),
			&rcRemain,
			DT_NOPREFIX | DT_SINGLELINE | DT_CALCRECT);

		RECT rcPercentage = {};
		::DrawText(hdc, TEXT(" 100"), 4, &rcPercentage, DT_NOPREFIX | DT_SINGLELINE | DT_CALCRECT);

		::SelectObject(hdc, hOldFont);
		::ReleaseDC(ClientInfo.hwndParent, hdc);
		::DeleteObject(hfont);

		m_VolumeOSDMaxWidth = std::max(rcFill.right, rcRemain.right) * VolumeSteps + rcPercentage.right;
	}

	if (!m_pOptions->GetPseudoOSD() && !ClientInfo.fForcePseudoOSD
			&& pViewer->IsDrawTextSupported()) {
		RECT rcSrc;

		if (pViewer->GetSourceRect(&rcSrc)) {
			const int FontSize = std::clamp<int>(
				::MulDiv(
					(rcSrc.right - rcSrc.left) - m_Style.VolumeMargin.Horz(),
					m_Style.VolumeTextSizeMax * m_Style.VolumeHorizontalScale,
					m_VolumeOSDMaxWidth * 100),
				m_Style.VolumeTextSizeMin, m_Style.VolumeTextSizeMax);
			lf.lfHeight = -FontSize;
			lf.lfQuality = NONANTIALIASED_QUALITY;
			const int ClientWidth = ClientInfo.ClientRect.right - ClientInfo.ClientRect.left;
			const int ClientHeight = ClientInfo.ClientRect.bottom - ClientInfo.ClientRect.top;
			if (ClientWidth <= 0 || ClientHeight <= 0)
				return false;
			const HFONT hfont = ::CreateFontIndirect(&lf);
			rcSrc.left +=
				m_Style.VolumeMargin.Left * (rcSrc.right - rcSrc.left) / ClientWidth;
			rcSrc.top =
				rcSrc.bottom - FontSize -
				m_Style.VolumeMargin.Bottom * (rcSrc.bottom - rcSrc.top) / ClientHeight;
			if (pViewer->DrawText(
						szText,
						rcSrc.left, rcSrc.top, hfont,
						m_pOptions->GetTextColor(), m_pOptions->GetOpacity())) {
				if (m_pOptions->GetFadeTime() > 0)
					m_pEventHandler->SetOSDHideTimer(m_pOptions->GetFadeTime());
			}
			::DeleteObject(hfont);
		}
	} else {
		const int FontSize = std::clamp<int>(
			::MulDiv(
				(ClientInfo.ClientRect.right - ClientInfo.ClientRect.left) - m_Style.VolumeMargin.Horz(),
				m_Style.VolumeTextSizeMax * m_Style.VolumeHorizontalScale,
				m_VolumeOSDMaxWidth * 100),
			m_Style.VolumeTextSizeMin, m_Style.VolumeTextSizeMax);
		lf.lfHeight = -FontSize;
		m_VolumeOSD.Create(ClientInfo.hwndParent, m_pOptions->GetLayeredWindow());
		m_VolumeOSD.SetTextStyle(
			CPseudoOSD::TextStyle::Left | CPseudoOSD::TextStyle::VertCenter |
			CPseudoOSD::TextStyle::FillBackground);
		//m_VolumeOSD.SetTextHeight(FontSize);
		m_VolumeOSD.SetFont(lf);
		m_VolumeOSD.SetText(szText);
		SIZE sz = {
			ClientInfo.ClientRect.right - ClientInfo.ClientRect.left - m_Style.VolumeMargin.Left,
			ClientInfo.ClientRect.bottom - ClientInfo.ClientRect.top - m_Style.VolumeMargin.Bottom
		};
		m_VolumeOSD.CalcTextSize(&sz);
		m_VolumeOSD.SetPosition(
			ClientInfo.ClientRect.left + m_Style.VolumeMargin.Left,
			ClientInfo.ClientRect.bottom - sz.cy - m_Style.VolumeMargin.Bottom,
			sz.cx + FontSize / 4, sz.cy);
		m_VolumeOSD.SetTextColor(m_pOptions->GetTextColor());
		m_VolumeOSD.Show(m_pOptions->GetFadeTime());
	}

	return true;
}


void COSDManager::HideVolumeOSD()
{
	m_VolumeOSD.Hide();
}


bool COSDManager::ShowEventInfoOSD(const LibISDB::EventInfo &EventInfo, EventInfoOSDFlag Flags)
{
	if (m_pEventHandler == nullptr)
		return false;

	const bool fModern = m_pOptions->IsModernOSD();
	// In modern mode, never auto-show an empty dark box before EIT event info arrives
	if (fModern && !(Flags & EventInfoOSDFlag::Manual)
			&& EventInfo.EventName.empty() && EventInfo.EventText.empty())
		return false;

	OSDClientInfo ClientInfo;
	ClientInfo.fForcePseudoOSD = true;
	if (!m_pEventHandler->GetOSDClientInfo(&ClientInfo))
		return false;

	m_EventInfoOSD.SetModernStyle(fModern, m_pOptions->IsModernLightOSD());

	RECT Rect = ClientInfo.ClientRect;
	if (!m_EventInfoOSD.AdjustPosition(&Rect))
		return false;

	const LOGFONT &lf = m_pOptions->GetEventInfoOSDFont();
	m_EventInfoOSD.SetFont(lf);
	m_EventInfoOSD.SetTitleFont(lf);

	CEventInfoOSD::ColorScheme ColorScheme;
	ColorScheme.Back.Alpha = static_cast<BYTE>(m_pOptions->GetEventInfoOSDOpacity() * 255 / 100);
	m_EventInfoOSD.SetColorScheme(ColorScheme);

	m_EventInfoOSD.SetEventInfo(&EventInfo);

	m_EventInfoOSD.SetPosition(Rect);

	if (!!(Flags & EventInfoOSDFlag::Manual)) {
		m_EventInfoOSDFlags |= EventInfoOSDFlag::Manual;
		m_EventInfoOSDFlags &= ~EventInfoOSDFlag::Auto;
	} else if (!!(Flags & EventInfoOSDFlag::Auto)) {
		m_EventInfoOSDFlags |= EventInfoOSDFlag::Auto;
		m_EventInfoOSDFlags &= ~EventInfoOSDFlag::Manual;
	}

	return m_EventInfoOSD.Show(
		ClientInfo.hwndParent,
		!!(m_EventInfoOSDFlags & EventInfoOSDFlag::Manual)
				&& m_pOptions->GetEventInfoOSDManualShowNoAutoHide() ?
			0U :
			std::min(m_pOptions->GetEventInfoOSDDuration(), std::numeric_limits<unsigned int>::max() / 1000U) * 1000U);
}


void COSDManager::HideEventInfoOSD()
{
	m_EventInfoOSD.Hide();
}


bool COSDManager::IsEventInfoOSDVisible() const
{
	return m_EventInfoOSD.IsVisible();
}


bool COSDManager::IsEventInfoOSDCreated() const
{
	return m_EventInfoOSD.IsCreated();
}


void COSDManager::OnOSDFontChanged()
{
	m_VolumeOSDMaxWidth = 0;
}


void COSDManager::OnEventInfoOSDFontChanged()
{
	if (m_EventInfoOSD.IsCreated()) {
		const LOGFONT &lf = m_pOptions->GetEventInfoOSDFont();
		m_EventInfoOSD.SetFont(lf);
		m_EventInfoOSD.SetTitleFont(lf);

		m_EventInfoOSD.Update();
	}
}


bool COSDManager::CompositeText(
	LPCTSTR pszText, const RECT &rcClient, int LeftOffset, DWORD FadeTime)
{
	const CAppMain &App = GetAppClass();
	LibISDB::ViewerFilter *pViewer = App.CoreEngine.GetFilter<LibISDB::ViewerFilter>();

	if (pViewer == nullptr)
		return false;

	RECT rcSrc;
	if (!pViewer->GetSourceRect(&rcSrc))
		return false;

	LOGFONT lf = *m_pOptions->GetOSDFont();
	const int FontSize = std::clamp<int>(
		(rcSrc.right - rcSrc.left) / m_Style.CompositeTextSizeRatio,
		m_Style.CompositeTextSizeMin, m_Style.CompositeTextSizeMax);
	lf.lfHeight = -FontSize;
	lf.lfWidth = 0;
	lf.lfQuality = NONANTIALIASED_QUALITY;
	const HFONT hfont = ::CreateFontIndirect(&lf);

	int Rate = 0, Factor = 0;
	if (!App.UICore.GetZoomRate(&Rate, &Factor)) {
		const int ClientWidth = rcClient.right - rcClient.left;
		const int ClientHeight = rcClient.bottom - rcClient.top;
		const int SrcWidth = rcSrc.right - rcSrc.left;
		const int SrcHeight = rcSrc.bottom - rcSrc.top;
		if (SrcWidth > 0 && SrcHeight > 0) {
			if (static_cast<LONGLONG>(ClientWidth) * SrcHeight <
					static_cast<LONGLONG>(ClientHeight) * SrcWidth) {
				Rate = ClientWidth;
				Factor = SrcWidth;
			} else {
				Rate = ClientHeight;
				Factor = SrcHeight;
			}
		}
	}
	if (Rate != 0) {
		rcSrc.left += (m_Style.Margin.Left + LeftOffset) * Factor / Rate;
		rcSrc.top += (rcClient.top + m_Style.Margin.Top) * Factor / Rate;
	} else {
		rcSrc.left += 16;
		rcSrc.top += 48;
	}
	bool fOK = false;
	if (pViewer->DrawText(
				pszText,
				rcSrc.left, rcSrc.top, hfont,
				m_pOptions->GetTextColor(), m_pOptions->GetOpacity())) {
		fOK = true;
		if (FadeTime > 0)
			m_pEventHandler->SetOSDHideTimer(FadeTime);
	}
	::DeleteObject(hfont);

	return fOK;
}


bool COSDManager::CreateTextOSD(LPCTSTR pszText, const OSDClientInfo &ClientInfo, int ImageWidth, int ImageHeight)
{
	if (!m_OSD.Create(ClientInfo.hwndParent, m_pOptions->GetLayeredWindow()))
		return false;

	const int FontSize = std::clamp<int>(
		(ClientInfo.ClientRect.right - ClientInfo.ClientRect.left) / m_Style.TextSizeRatio,
		m_Style.TextSizeMin, m_Style.TextSizeMax);
	const int TextMargin = FontSize / 2;
	LOGFONT lf = *m_pOptions->GetOSDFont();
	lf.lfHeight = -FontSize;

	m_OSD.SetTextStyle(
		CPseudoOSD::TextStyle::Left |
		CPseudoOSD::TextStyle::VertCenter |
		CPseudoOSD::TextStyle::Outline |
		CPseudoOSD::TextStyle::FillBackground |
		CPseudoOSD::TextStyle::MultiLine);
	//m_OSD.SetTextHeight(FontSize);
	m_OSD.SetFont(lf);
	SIZE sz = {
		(ClientInfo.ClientRect.right - ClientInfo.ClientRect.left) -
			(m_Style.Margin.Left + m_Style.Margin.Right) -
			ImageWidth - TextMargin,
		(ClientInfo.ClientRect.bottom - ClientInfo.ClientRect.top) -
			(m_Style.Margin.Top + m_Style.Margin.Bottom)
	};
	m_OSD.CalcTextSize(&sz);

	const bool fSingleLine = (sz.cy < FontSize * 3 / 2);
	if (fSingleLine) {
		// 単一行(のはず)
		m_OSD.SetTextStyle(
			CPseudoOSD::TextStyle::HorzCenter |
			CPseudoOSD::TextStyle::VertCenter |
			CPseudoOSD::TextStyle::Outline |
			CPseudoOSD::TextStyle::FillBackground);
	}

	m_OSD.SetPosition(
		ClientInfo.ClientRect.left + m_Style.Margin.Left,
		ClientInfo.ClientRect.top + m_Style.Margin.Top,
		sz.cx + TextMargin + ImageWidth,
		std::max(static_cast<int>(sz.cy), ImageHeight));

	return true;
}


namespace
{

void DrawModernCardBackground(
	Graphics::CCanvas &Canvas, const RECT &CardRect, float Radius, float Scale = 1.0f, bool fLight = false, BYTE Alpha = 218)
{
	Canvas.DrawLiquidGlassCard(CardRect, Radius, Scale, fLight, Alpha);
}

void DrawModernSpeakerIcon(
	Gdiplus::Graphics *pGfx, float x, float y, float Size, int Volume, bool fMute, bool fLight = false)
{
	if (pGfx == nullptr)
		return;

	const Gdiplus::SmoothingMode OldMode = pGfx->GetSmoothingMode();
	pGfx->SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);

	const Gdiplus::Color IconColor = fMute
		? (fLight ? Gdiplus::Color(255, 220, 38, 38) : Gdiplus::Color(255, 248, 113, 113))
		: (fLight ? Gdiplus::Color(255, 15, 23, 42) : Gdiplus::Color(255, 244, 247, 252));
	const Gdiplus::Pen StrokePen(IconColor, std::max(1.6f, Size * 0.085f));

	// Speaker body + cone polygon
	Gdiplus::PointF Pts[6] = {
		{ x + Size * 0.10f, y + Size * 0.36f },
		{ x + Size * 0.30f, y + Size * 0.36f },
		{ x + Size * 0.54f, y + Size * 0.16f },
		{ x + Size * 0.54f, y + Size * 0.84f },
		{ x + Size * 0.30f, y + Size * 0.64f },
		{ x + Size * 0.10f, y + Size * 0.64f },
	};
	pGfx->DrawPolygon(&StrokePen, Pts, 6);

	if (fMute) {
		// Draw crisp 'X' next to speaker
		const float x1 = x + Size * 0.68f;
		const float x2 = x + Size * 0.94f;
		const float y1 = y + Size * 0.36f;
		const float y2 = y + Size * 0.64f;
		pGfx->DrawLine(&StrokePen, x1, y1, x2, y2);
		pGfx->DrawLine(&StrokePen, x2, y1, x1, y2);
	} else {
		if (Volume > 0) {
			// Inner wave arc
			const float r1 = Size * 0.22f;
			pGfx->DrawArc(
				&StrokePen,
				x + Size * 0.56f - r1 * 0.45f, y + Size * 0.50f - r1,
				r1 * 2.0f, r1 * 2.0f, -45.0f, 90.0f);
		}
		if (Volume > 45) {
			// Outer wave arc
			const float r2 = Size * 0.38f;
			pGfx->DrawArc(
				&StrokePen,
				x + Size * 0.56f - r2 * 0.45f, y + Size * 0.50f - r2,
				r2 * 2.0f, r2 * 2.0f, -48.0f, 96.0f);
		}
	}

	pGfx->SetSmoothingMode(OldMode);
}

void DrawLogoInRoundedBox(
	Graphics::CCanvas &Canvas, const Graphics::CImage *pLogo,
	const RECT &rcBox, float Radius, bool fDimmed, bool fLight = false)
{
	if (pLogo == nullptr || !pLogo->IsCreated())
		return;

	const Graphics::CBrush BoxBrush(
		fDimmed
			? (fLight ? Graphics::CColor(236, 240, 246, 230) : Graphics::CColor(200, 206, 214, 215))
			: (fLight ? Graphics::CColor(255, 255, 255, 255) : Graphics::CColor(246, 248, 252, 245)));
	Canvas.FillRoundRect(&BoxBrush, rcBox, Radius);
	if (fLight)
		Canvas.DrawRoundRect(Graphics::CColor(15, 23, 42, 26), 1.0f, rcBox, Radius);

	const int BoxW = rcBox.right - rcBox.left;
	const int BoxH = rcBox.bottom - rcBox.top;
	const int Pad = std::max(BoxH / 10, 3);
	const int AvailW = std::max(BoxW - Pad * 2, 1);
	const int AvailH = std::max(BoxH - Pad * 2, 1);
	const int SrcW = pLogo->GetWidth();
	const int SrcH = pLogo->GetHeight();
	if (SrcW > 0 && SrcH > 0) {
		int DrawW = AvailW;
		int DrawH = ::MulDiv(DrawW, SrcH, SrcW);
		if (DrawH > AvailH) {
			DrawH = AvailH;
			DrawW = ::MulDiv(DrawH, SrcW, SrcH);
		}
		const int DrawX = rcBox.left + (BoxW - DrawW) / 2;
		const int DrawY = rcBox.top + (BoxH - DrawH) / 2;
		const float InnerRadius = std::max(Radius - static_cast<float>(Pad) * 0.65f, Radius * 0.55f);
		Canvas.DrawImageRoundRect(
			DrawX, DrawY, DrawW, DrawH, pLogo, 0, 0, SrcW, SrcH,
			InnerRadius, fDimmed ? 0.65f : 1.0f);
	}
}

} // namespace


bool COSDManager::ShowModernTextOSD(LPCTSTR pszText, const OSDClientInfo &ClientInfo, DWORD FadeTime)
{
	if (IsStringEmpty(pszText))
		return false;

	const int ClientW = ClientInfo.ClientRect.right - ClientInfo.ClientRect.left;
	const int ClientH = ClientInfo.ClientRect.bottom - ClientInfo.ClientRect.top;
	if (ClientW <= 0 || ClientH <= 0)
		return false;

	const int RefW = std::min(ClientW, ::MulDiv(ClientH, 16, 9));
	const float Scale = std::clamp(static_cast<float>(RefW) / 1280.0f, 0.65f, 3.20f);
	const int FontSize = std::max(14, static_cast<int>(21.0f * Scale));
	const int PadX = std::max(12, static_cast<int>(18.0f * Scale));
	const int PadY = std::max(8, static_cast<int>(12.0f * Scale));
	const int Margin = std::max(12, static_cast<int>(24.0f * Scale));

	LOGFONT lf = *m_pOptions->GetOSDFont();
	lf.lfHeight = -FontSize;
	lf.lfWidth = 0;
	lf.lfWeight = FW_BOLD;
	Graphics::CFont Font(lf);

	Graphics::CImage MeasureImg;
	if (!MeasureImg.Create(16, 16, 32))
		return false;
	const int MaxTextW = std::max(ClientW * 60 / 100 - PadX * 2, 160);
	SIZE TextSize = {MaxTextW, ClientH / 2};
	{
		Graphics::CCanvas MeasureCanvas(&MeasureImg);
		MeasureCanvas.GetTextSize(
			pszText, Font,
			Graphics::TextFlag::Draw_Antialias | Graphics::TextFlag::Draw_Hinting,
			&TextSize);
	}

	const int MinW = std::max(110, static_cast<int>(130.0f * Scale));
	const int Width = std::clamp<int>(TextSize.cx + PadX * 2 + static_cast<int>(10.0f * Scale), MinW, std::max(ClientW - Margin * 2, MinW));
	const int Height = std::clamp<int>(TextSize.cy + PadY * 2, FontSize + PadY * 2, ClientH / 2);

	const int ShadowPad = std::max(8, static_cast<int>(12.0f * Scale));
	const int ShadowOffY = std::max(2, static_cast<int>(4.0f * Scale));
	const int BmpW = Width + ShadowPad * 2;
	const int BmpH = Height + ShadowPad * 2 + ShadowOffY;
	const RECT rcCard = {ShadowPad, ShadowPad, ShadowPad + Width, ShadowPad + Height};

	Graphics::CImage Image;
	if (!Image.Create(BmpW, BmpH, 32))
		return false;

	const bool fLight = m_pOptions->IsModernLightOSD();
	{
		Graphics::CCanvas Canvas(&Image);
		Canvas.Clear(0, 0, 0, 0);
		DrawModernCardBackground(Canvas, rcCard, 14.0f * Scale, Scale, fLight);

		const RECT rcText = {rcCard.left + PadX, rcCard.top + PadY, rcCard.right - PadX, rcCard.bottom - PadY};
		Graphics::CBrush TextBrush(
			fLight ? Graphics::CColor(15, 23, 42, 255) : Graphics::CColor(248, 250, 252, 255));
		Canvas.DrawText(
			pszText, Font, rcText, &TextBrush,
			Graphics::TextFlag::Draw_Antialias | Graphics::TextFlag::Draw_Hinting |
			Graphics::TextFlag::Format_VertCenter | Graphics::TextFlag::Format_EndEllipsis);
	}

	HBITMAP hbm = Image.CreateBitmap();
	if (hbm == nullptr)
		return false;

	m_OSD.Create(ClientInfo.hwndParent, true);
	m_OSD.SetImage(nullptr);
	m_OSDBitmap.Attach(hbm);
	m_OSD.SetImage(
		m_OSDBitmap.GetHandle(),
		CPseudoOSD::ImageEffect::None,
		CPseudoOSD::ImageFlag::DirectSource);
	m_OSD.SetPosition(
		ClientInfo.ClientRect.left + Margin - ShadowPad,
		ClientInfo.ClientRect.top + Margin - ShadowPad,
		BmpW, BmpH);
	return m_OSD.Show(FadeTime, false);
}


bool COSDManager::ShowModernChannelOSD(
	const CChannelInfo *pInfo, LPCTSTR pszText, bool fChanging, const OSDClientInfo &ClientInfo)
{
	if (pInfo == nullptr)
		return false;

	const int ClientW = ClientInfo.ClientRect.right - ClientInfo.ClientRect.left;
	const int ClientH = ClientInfo.ClientRect.bottom - ClientInfo.ClientRect.top;
	if (ClientW <= 0 || ClientH <= 0)
		return false;

	CAppMain &App = GetAppClass();
	const COSDOptions::ChannelChangeType ChangeType = m_pOptions->GetChannelChangeType();

	const Graphics::CImage *pLogo = nullptr;
	if (ChangeType != COSDOptions::ChannelChangeType::TextOnly) {
		pLogo = App.LogoManager.GetChannelLogoImage(*pInfo, CLogoManager::LOGOTYPE_BIG);
	}

	const int RefW = std::min(ClientW, ::MulDiv(ClientH, 16, 9));
	const float Scale = std::clamp(static_cast<float>(RefW) / 1280.0f, 0.65f, 3.20f);
	const int Margin = std::max(12, static_cast<int>(24.0f * Scale));
	const int PadX = std::max(10, static_cast<int>(16.0f * Scale));
	const int PadY = std::max(8, static_cast<int>(12.0f * Scale));
	const int LogoBoxW = std::max(44, static_cast<int>(64.0f * Scale));
	const int LogoBoxH = std::max(34, static_cast<int>(48.0f * Scale));
	const int Gap = std::max(8, static_cast<int>(14.0f * Scale));

	const bool fLight = m_pOptions->IsModernLightOSD();
	const int ShadowPad = std::max(8, static_cast<int>(12.0f * Scale));
	const int ShadowOffY = std::max(2, static_cast<int>(4.0f * Scale));

	// LogoOnly mode: compact sleek rounded card containing just the logo
	if (ChangeType == COSDOptions::ChannelChangeType::LogoOnly && pLogo != nullptr) {
		const int Width = LogoBoxW + PadX * 2;
		const int Height = LogoBoxH + PadY * 2;
		const int BmpW = Width + ShadowPad * 2;
		const int BmpH = Height + ShadowPad * 2 + ShadowOffY;
		const RECT rcCard = {ShadowPad, ShadowPad, ShadowPad + Width, ShadowPad + Height};
		Graphics::CImage Image;
		if (!Image.Create(BmpW, BmpH, 32))
			return false;
		{
			Graphics::CCanvas Canvas(&Image);
			Canvas.Clear(0, 0, 0, 0);
			DrawModernCardBackground(Canvas, rcCard, 14.0f * Scale, Scale, fLight);
			const RECT rcBox = {rcCard.left + PadX, rcCard.top + PadY, rcCard.left + PadX + LogoBoxW, rcCard.top + PadY + LogoBoxH};
			DrawLogoInRoundedBox(Canvas, pLogo, rcBox, 8.5f * Scale, fChanging, fLight);
		}
		HBITMAP hbm = Image.CreateBitmap();
		if (hbm == nullptr)
			return false;
		m_OSD.Create(ClientInfo.hwndParent, true);
		m_OSD.SetImage(nullptr);
		m_OSDBitmap.Attach(hbm);
		m_OSD.SetImage(m_OSDBitmap.GetHandle(), CPseudoOSD::ImageEffect::None, CPseudoOSD::ImageFlag::DirectSource);
		m_OSD.SetPosition(
			ClientInfo.ClientRect.left + Margin - ShadowPad,
			ClientInfo.ClientRect.top + Margin - ShadowPad,
			BmpW, BmpH);
		return m_OSD.Show(m_pOptions->GetFadeTime(), false);
	}

	// Build channel number badge text + channel title + optional current EPG subtitle
	TCHAR szChNo[32] = {};
	if (pInfo->GetChannelNo() > 0)
		pInfo->FormatChannelNo(szChNo, lengthof(szChNo));

	String ChannelTitle;
	if (!IsStringEmpty(pInfo->GetName())) {
		ChannelTitle = pInfo->GetName();
	} else if (!IsStringEmpty(pszText)) {
		ChannelTitle = pszText;
	}

	String Subtitle;
	{
		LibISDB::EventInfo CurEvent;
		bool fHasEvent = false;
		if (!fChanging && App.CoreEngine.GetCurrentEventInfo(&CurEvent, false)
				&& CurEvent.ServiceID == pInfo->GetServiceID()) {
			fHasEvent = true;
		} else {
			LibISDB::DateTime CurTime;
			if (LibISDB::GetCurrentEPGTime(&CurTime)
					&& App.EPGDatabase.GetEventInfo(
						pInfo->GetNetworkID(),
						pInfo->GetTransportStreamID(),
						pInfo->GetServiceID(),
						CurTime, &CurEvent)) {
				fHasEvent = true;
			}
		}

		const auto *pAnalyzer = App.CoreEngine.GetFilter<LibISDB::AnalyzerFilter>();
		const auto *pViewer = App.CoreEngine.GetFilter<LibISDB::ViewerFilter>();
		const int ServiceIndex = !fChanging ? App.CoreEngine.GetServiceIndex() : -1;
		const bool fAnalyzerMatches =
			pAnalyzer != nullptr && ServiceIndex >= 0
			&& pAnalyzer->GetServiceID(ServiceIndex) == pInfo->GetServiceID();

		// 1. Video format (1080i, 1080p, 720p, 480i, 480p, 240p, etc.)
		String VideoPart;
		if (fHasEvent && !CurEvent.VideoList.empty()) {
			const uint8_t CompType = CurEvent.VideoList[0].ComponentType;
			switch (CompType & 0xF0) {
			case 0x00: if (CompType >= 0x01 && CompType <= 0x04) VideoPart = TEXT("480i"); break;
			case 0x80: if (CompType == 0x83) VideoPart = TEXT("4320p"); break;
			case 0x90: if (CompType >= 0x91 && CompType <= 0x94) VideoPart = TEXT("2160p"); break;
			case 0xA0: if (CompType >= 0xA1 && CompType <= 0xA4) VideoPart = TEXT("480p"); break;
			case 0xB0: if (CompType >= 0xB1 && CompType <= 0xB4) VideoPart = TEXT("1080i"); break;
			case 0xC0: if (CompType >= 0xC1 && CompType <= 0xC4) VideoPart = TEXT("720p"); break;
			case 0xD0: if (CompType >= 0xD1 && CompType <= 0xD4) VideoPart = TEXT("240p"); break;
			case 0xE0: if (CompType >= 0xE1 && CompType <= 0xE4) VideoPart = TEXT("1080p"); break;
			case 0xF0: if (CompType >= 0xF1 && CompType <= 0xF4) VideoPart = TEXT("180p"); break;
			}
		}
		if (VideoPart.empty() && fAnalyzerMatches) {
			if (pViewer != nullptr) {
				int VidW = 0, VidH = 0;
				if (pViewer->GetOriginalVideoSize(&VidW, &VidH) && VidW > 0 && VidH > 0) {
					TCHAR szRes[32];
					StringFormat(szRes, TEXT("{}x{}"), VidW, VidH);
					VideoPart = szRes;
				}
			}
			LibISDB::AnalyzerFilter::ESInfo VideoES;
			if (pAnalyzer->GetVideoESInfo(ServiceIndex, 0, &VideoES)) {
				LPCTSTR pszCodec = nullptr;
				switch (VideoES.StreamType) {
				case LibISDB::STREAM_TYPE_H264:        pszCodec = TEXT("H.264"); break;
				case LibISDB::STREAM_TYPE_H265:        pszCodec = TEXT("HEVC"); break;
				case LibISDB::STREAM_TYPE_MPEG2_VIDEO: pszCodec = TEXT("MPEG-2"); break;
				}
				if (pszCodec != nullptr) {
					if (!VideoPart.empty())
						VideoPart += TEXT(" ");
					VideoPart += pszCodec;
				}
			}
		}

		// 2. Audio codec + channel mode (e.g. "HE-AAC Estéreo", "AAC-LC 5.1ch")
		String AudioCodec;
		String AudioMode;
		const auto &LangMgr = App.LanguageManager;

		if (fAnalyzerMatches) {
			LibISDB::AnalyzerFilter::ESInfo AudioES;
			const int AudioIndex = App.CoreEngine.GetAudioStream();
			const bool fHasAudioES =
				(AudioIndex >= 0 && pAnalyzer->GetAudioESInfo(ServiceIndex, AudioIndex, &AudioES))
				|| pAnalyzer->GetAudioESInfo(ServiceIndex, 0, &AudioES);
			if (fHasAudioES) {
				if (AudioES.AACProfileAndLevel != 0xFF) {
					if ((AudioES.AACProfileAndLevel >= 0x30 && AudioES.AACProfileAndLevel <= 0x33)
							|| (AudioES.AACProfileAndLevel >= 0x60 && AudioES.AACProfileAndLevel <= 0x63))
						AudioCodec = TEXT("HE-AAC v2");
					else if ((AudioES.AACProfileAndLevel >= 0x2C && AudioES.AACProfileAndLevel <= 0x2F)
							|| (AudioES.AACProfileAndLevel >= 0x58 && AudioES.AACProfileAndLevel <= 0x5B))
						AudioCodec = TEXT("HE-AAC");
					else
						AudioCodec = TEXT("AAC-LC");
				} else {
					switch (AudioES.StreamType) {
					case LibISDB::STREAM_TYPE_MPEG4_AUDIO: AudioCodec = TEXT("AAC-LATM"); break;
					case LibISDB::STREAM_TYPE_AAC:         AudioCodec = TEXT("AAC"); break;
					case LibISDB::STREAM_TYPE_AC3:         AudioCodec = TEXT("AC-3"); break;
					}
				}
			}
			if (pViewer != nullptr) {
				switch (pViewer->GetAudioChannelCount()) {
				case 1: AudioMode = LangMgr.Translate(TEXT("Mono")); break;
				case 2: AudioMode = LangMgr.Translate(TEXT("Estéreo")); break;
				case 6: AudioMode = TEXT("5.1ch"); break;
				case LibISDB::ViewerFilter::AudioChannelCount_DualMono: AudioMode = TEXT("Dual"); break;
				}
			}
		}

		if (fHasEvent && !CurEvent.AudioList.empty()) {
			const LibISDB::EventInfo::AudioInfo *pMainAudio = CurEvent.GetMainAudioInfo();
			if (pMainAudio != nullptr) {
				const uint8_t AType = pMainAudio->ComponentType;
				if (AudioCodec.empty() && pMainAudio->StreamContent == 0x06) {
					if (AType == 0x43 || AType == 0x44)
						AudioCodec = TEXT("HE-AAC v2");
					else if ((AType >= 0x01 && AType <= 0x09) || (AType >= 0x40 && AType <= 0x47))
						AudioCodec = TEXT("HE-AAC");
					else if ((AType >= 0x51 && AType <= 0x59) || (AType >= 0x9F && AType <= 0xA1))
						AudioCodec = TEXT("AAC-LC");
				}
				if (AudioMode.empty()) {
					if (LibISDB::IsAudioComponentType5_1ch(AType))
						AudioMode = TEXT("5.1ch");
					else if (LibISDB::IsAudioComponentTypeStereo(AType))
						AudioMode = LangMgr.Translate(TEXT("Estéreo"));
					else if (LibISDB::IsAudioComponentTypeDualMono(AType))
						AudioMode = TEXT("Dual");
					else if (LibISDB::IsAudioComponentTypeMono(AType))
						AudioMode = LangMgr.Translate(TEXT("Mono"));
				}
			}
		}

		String AudioPart;
		if (!AudioCodec.empty())
			AudioPart = AudioCodec;
		if (!AudioMode.empty()) {
			if (!AudioPart.empty())
				AudioPart += TEXT(" ");
			AudioPart += AudioMode;
		}

		if (!VideoPart.empty() && !AudioPart.empty()) {
			Subtitle = VideoPart;
			Subtitle += TEXT("  ·  ");
			Subtitle += AudioPart;
		} else if (!VideoPart.empty()) {
			Subtitle = VideoPart;
		} else if (!AudioPart.empty()) {
			Subtitle = AudioPart;
		}
	}

	const int TitleFontSize = std::max(15, static_cast<int>(22.0f * Scale));
	const int BadgeFontSize = std::max(11, static_cast<int>(15.0f * Scale));
	const int SubFontSize = std::max(10, static_cast<int>(14.0f * Scale));

	LOGFONT lfTitle = *m_pOptions->GetOSDFont();
	lfTitle.lfHeight = -TitleFontSize;
	lfTitle.lfWidth = 0;
	lfTitle.lfWeight = FW_BOLD;
	Graphics::CFont TitleFont(lfTitle);

	LOGFONT lfBadge = lfTitle;
	lfBadge.lfHeight = -BadgeFontSize;
	lfBadge.lfWeight = FW_BOLD;
	Graphics::CFont BadgeFont(lfBadge);

	LOGFONT lfSub = *m_pOptions->GetOSDFont();
	lfSub.lfHeight = -SubFontSize;
	lfSub.lfWidth = 0;
	lfSub.lfWeight = FW_NORMAL;
	Graphics::CFont SubFont(lfSub);

	// Measure text widths
	Graphics::CImage MeasureImg;
	if (!MeasureImg.Create(16, 16, 32))
		return false;
	const int MaxTextW = std::max(ClientW * 44 / 100, static_cast<int>(240.0f * Scale));
	int BadgeW = 0;
	int BadgeH = std::max(18, static_cast<int>(25.0f * Scale));
	int TitleW = 0;
	int TitleH = TitleFontSize + std::max(3, static_cast<int>(4.0f * Scale));
	int SubW = 0;
	int SubH = 0;
	{
		Graphics::CCanvas MC(&MeasureImg);
		const Graphics::TextFlag Flags =
			Graphics::TextFlag::Draw_Antialias | Graphics::TextFlag::Draw_Hinting | Graphics::TextFlag::Format_NoWrap;
		if (szChNo[0] != _T('\0')) {
			SIZE sz = {static_cast<int>(220.0f * Scale), BadgeH * 2};
			MC.GetTextSize(szChNo, BadgeFont, Flags, &sz);
			BadgeW = std::max<int>(sz.cx + static_cast<int>(16.0f * Scale), static_cast<int>(42.0f * Scale));
		}
		if (!ChannelTitle.empty()) {
			SIZE sz = {MaxTextW, TitleFontSize * 2};
			MC.GetTextSize(ChannelTitle.c_str(), TitleFont, Flags, &sz);
			TitleW = sz.cx + static_cast<int>(6.0f * Scale);
			TitleH = std::max<int>(sz.cy, TitleFontSize + static_cast<int>(3.0f * Scale));
		}
		if (!Subtitle.empty()) {
			SIZE sz = {MaxTextW, SubFontSize * 2};
			MC.GetTextSize(Subtitle.c_str(), SubFont, Flags, &sz);
			SubW = std::min<int>(sz.cx + static_cast<int>(6.0f * Scale), MaxTextW);
			SubH = std::max<int>(sz.cy, SubFontSize + static_cast<int>(3.0f * Scale));
		}
	}

	const int BadgeGap = (BadgeW > 0 && !ChannelTitle.empty()) ? std::max(6, static_cast<int>(10.0f * Scale)) : 0;
	const int TopRowW = BadgeW + BadgeGap + TitleW;
	const int MinTextW = std::max(120, static_cast<int>(160.0f * Scale));
	const int TextAreaW = std::clamp(std::max(TopRowW, SubW), MinTextW, MaxTextW);
	const int TopRowH = std::max(BadgeH, TitleH);
	const int SubGap = !Subtitle.empty() ? std::max(3, static_cast<int>(4.5f * Scale)) : 0;
	const int TextBlockH = TopRowH + SubGap + SubH;

	const int LogoAreaW = (pLogo != nullptr) ? (LogoBoxW + Gap) : 0;
	const int ContentH = std::max(TextBlockH, (pLogo != nullptr) ? LogoBoxH : 0);
	const int Width = std::min(PadX * 2 + LogoAreaW + TextAreaW, std::max(ClientW - Margin * 2, 160));
	const int Height = PadY * 2 + ContentH;

	const int BmpW = Width + ShadowPad * 2;
	const int BmpH = Height + ShadowPad * 2 + ShadowOffY;
	const RECT rcCard = {ShadowPad, ShadowPad, ShadowPad + Width, ShadowPad + Height};

	Graphics::CImage Image;
	if (!Image.Create(BmpW, BmpH, 32))
		return false;

	{
		Graphics::CCanvas Canvas(&Image);
		Canvas.Clear(0, 0, 0, 0);
		DrawModernCardBackground(Canvas, rcCard, 15.0f * Scale, Scale, fLight);

		int CurX = rcCard.left + PadX;
		if (pLogo != nullptr) {
			const int LogoY = rcCard.top + (Height - LogoBoxH) / 2;
			const RECT rcBox = {CurX, LogoY, CurX + LogoBoxW, LogoY + LogoBoxH};
			DrawLogoInRoundedBox(Canvas, pLogo, rcBox, 8.5f * Scale, fChanging, fLight);
			CurX += LogoBoxW + Gap;
		}

		const int BlockY = rcCard.top + (Height - TextBlockH) / 2;
		int RowX = CurX;

		if (BadgeW > 0) {
			const int BadgeY = BlockY + (TopRowH - BadgeH) / 2;
			const RECT rcBadge = {RowX, BadgeY, RowX + BadgeW, BadgeY + BadgeH};
			const float BadgeR = static_cast<float>(BadgeH) * 0.45f;
			if (fLight) {
				if (fChanging) {
					Canvas.FillRoundRectGradient(
						Graphics::CColor(56, 152, 212, 220),
						Graphics::CColor(76, 132, 224, 220),
						rcBadge, BadgeR, Graphics::GradientDirection::Horz);
				} else {
					Canvas.DrawCapsuleGlow(rcBadge, BadgeR, Graphics::CColor(37, 99, 235, 34), 3.0f * Scale);
					Canvas.FillRoundRectGradient(
						Graphics::CColor(2, 132, 199, 255),
						Graphics::CColor(37, 99, 235, 255),
						rcBadge, BadgeR, Graphics::GradientDirection::Horz);
				}
			} else {
				if (fChanging) {
					Canvas.FillRoundRectGradient(
						Graphics::CColor(56, 140, 185, 220),
						Graphics::CColor(72, 125, 195, 220),
						rcBadge, BadgeR, Graphics::GradientDirection::Horz);
				} else {
					Canvas.DrawCapsuleGlow(rcBadge, BadgeR, Graphics::CColor(56, 189, 248, 44), 3.5f * Scale);
					Canvas.FillRoundRectGradient(
						Graphics::CColor(56, 189, 248, 255),
						Graphics::CColor(96, 165, 250, 255),
						rcBadge, BadgeR, Graphics::GradientDirection::Horz);
				}
			}
			Graphics::CBrush BadgeTextBrush(
				fLight ? Graphics::CColor(255, 255, 255, 255) : Graphics::CColor(12, 18, 28, 255));
			Canvas.DrawText(
				szChNo, BadgeFont, rcBadge, &BadgeTextBrush,
				Graphics::TextFlag::Draw_Antialias | Graphics::TextFlag::Draw_Hinting |
				Graphics::TextFlag::Format_HorzCenter | Graphics::TextFlag::Format_VertCenter |
				Graphics::TextFlag::Format_NoWrap | Graphics::TextFlag::Format_NoClip);
			RowX += BadgeW + BadgeGap;
		}

		if (!ChannelTitle.empty() && RowX < rcCard.right - PadX) {
			const RECT rcTitle = {RowX, BlockY, rcCard.right - PadX, BlockY + TopRowH};
			Graphics::CBrush TitleBrush(
				fLight
					? (fChanging ? Graphics::CColor(71, 85, 105, 225) : Graphics::CColor(15, 23, 42, 255))
					: (fChanging ? Graphics::CColor(200, 210, 224, 235) : Graphics::CColor(248, 250, 252, 255)));
			Canvas.DrawText(
				ChannelTitle.c_str(), TitleFont, rcTitle, &TitleBrush,
				Graphics::TextFlag::Draw_Antialias | Graphics::TextFlag::Draw_Hinting |
				Graphics::TextFlag::Format_VertCenter | Graphics::TextFlag::Format_NoWrap |
				Graphics::TextFlag::Format_EndEllipsis);
		}

		if (!Subtitle.empty() && CurX < rcCard.right - PadX) {
			const RECT rcSub = {CurX, BlockY + TopRowH + SubGap, rcCard.right - PadX, BlockY + TextBlockH};
			Graphics::CBrush SubBrush(
				fLight ? Graphics::CColor(58, 66, 78, 250) : Graphics::CColor(218, 222, 228, 248));
			Canvas.DrawText(
				Subtitle.c_str(), SubFont, rcSub, &SubBrush,
				Graphics::TextFlag::Draw_Antialias | Graphics::TextFlag::Draw_Hinting |
				Graphics::TextFlag::Format_VertCenter | Graphics::TextFlag::Format_NoWrap |
				Graphics::TextFlag::Format_EndEllipsis);
		}
	}

	HBITMAP hbm = Image.CreateBitmap();
	if (hbm == nullptr)
		return false;

	m_OSD.Create(ClientInfo.hwndParent, true);
	m_OSD.SetImage(nullptr);
	m_OSDBitmap.Attach(hbm);
	m_OSD.SetImage(
		m_OSDBitmap.GetHandle(),
		CPseudoOSD::ImageEffect::None,
		CPseudoOSD::ImageFlag::DirectSource);
	m_OSD.SetPosition(
		ClientInfo.ClientRect.left + Margin - ShadowPad,
		ClientInfo.ClientRect.top + Margin - ShadowPad,
		BmpW, BmpH);
	return m_OSD.Show(m_pOptions->GetFadeTime(), false);
}


bool COSDManager::ShowModernVolumeOSD(int Volume, bool fMute, const OSDClientInfo &ClientInfo)
{
	const int ClientW = ClientInfo.ClientRect.right - ClientInfo.ClientRect.left;
	const int ClientH = ClientInfo.ClientRect.bottom - ClientInfo.ClientRect.top;
	if (ClientW <= 0 || ClientH <= 0)
		return false;

	const int ClampedVol = std::clamp(Volume, 0, 100);
	const int RefW = std::min(ClientW, ::MulDiv(ClientH, 16, 9));
	const float Scale = std::clamp(static_cast<float>(RefW) / 1280.0f, 0.65f, 3.20f);
	const int Margin = std::max(12, static_cast<int>(26.0f * Scale));
	const int Width = std::clamp(static_cast<int>(380.0f * Scale), 240, std::max(ClientW - Margin * 2, 240));
	const int Height = std::max(42, static_cast<int>(56.0f * Scale));
	const int PadX = std::max(12, static_cast<int>(19.0f * Scale));
	const int IconSize = std::max(18, static_cast<int>(25.0f * Scale));
	const int BarH = std::max(6, static_cast<int>(9.0f * Scale));
	const int FontSize = std::max(13, static_cast<int>(19.0f * Scale));

	TCHAR szValue[32];
	if (fMute) {
		StringCopy(szValue, GetAppClass().LanguageManager.Translate(TEXT("Silencio")));
	} else {
		StringFormat(szValue, TEXT("{}%"), ClampedVol);
	}

	LOGFONT lf = *m_pOptions->GetOSDFont();
	lf.lfHeight = -FontSize;
	lf.lfWidth = 0;
	lf.lfWeight = FW_BOLD;
	Graphics::CFont Font(lf);

	const int ShadowPad = std::max(8, static_cast<int>(12.0f * Scale));
	const int ShadowOffY = std::max(2, static_cast<int>(4.0f * Scale));
	const int BmpW = Width + ShadowPad * 2;
	const int BmpH = Height + ShadowPad * 2 + ShadowOffY;
	const RECT rcCard = {ShadowPad, ShadowPad, ShadowPad + Width, ShadowPad + Height};

	Graphics::CImage Image;
	if (!Image.Create(BmpW, BmpH, 32))
		return false;

	const bool fLight = m_pOptions->IsModernLightOSD();
	{
		Graphics::CCanvas Canvas(&Image);
		Canvas.Clear(0, 0, 0, 0);
		DrawModernCardBackground(Canvas, rcCard, static_cast<float>(Height) * 0.48f, Scale, fLight);

		// Measure label width so bar fills all remaining horizontal space neatly
		SIZE LabelSize = {Width / 2, Height};
		Canvas.GetTextSize(
			szValue, Font,
			Graphics::TextFlag::Draw_Antialias | Graphics::TextFlag::Draw_Hinting | Graphics::TextFlag::Format_NoWrap,
			&LabelSize);
		const int LabelW = std::max<int>(LabelSize.cx + static_cast<int>(6.0f * Scale), static_cast<int>(56.0f * Scale));

		// 1. Vector speaker icon (left)
		const float IconX = static_cast<float>(rcCard.left + PadX);
		const float IconY = static_cast<float>(rcCard.top) + static_cast<float>(Height - IconSize) * 0.5f;
		DrawModernSpeakerIcon(Canvas.GetNativeGraphics(), IconX, IconY, static_cast<float>(IconSize), ClampedVol, fMute, fLight);

		// 2. Continuous rounded progress bar (middle)
		const int Gap = std::max(8, static_cast<int>(14.0f * Scale));
		const int BarLeft = rcCard.left + PadX + IconSize + Gap;
		const int BarRight = rcCard.right - PadX - LabelW - Gap;
		const int BarTop = rcCard.top + (Height - BarH) / 2;
		if (BarRight > BarLeft + 16) {
			const RECT rcTrack = {BarLeft, BarTop, BarRight, BarTop + BarH};
			const float BarRadius = static_cast<float>(BarH) * 0.5f;
			Graphics::CBrush TrackBrush(
				fLight ? Graphics::CColor(15, 23, 42, 34) : Graphics::CColor(255, 255, 255, 48));
			Canvas.FillRoundRect(&TrackBrush, rcTrack, BarRadius);

			if (!fMute && ClampedVol > 0) {
				const int FillW = std::max(BarH, (BarRight - BarLeft) * ClampedVol / 100);
				const RECT rcFill = {BarLeft, BarTop, std::min(BarLeft + FillW, BarRight), BarTop + BarH};
				if (fLight) {
					Canvas.DrawCapsuleGlow(rcFill, BarRadius, Graphics::CColor(37, 99, 235, 34), 3.0f * Scale);
					Canvas.FillRoundRectGradient(
						Graphics::CColor(2, 132, 199, 255),
						Graphics::CColor(37, 99, 235, 255),
						rcFill, BarRadius, Graphics::GradientDirection::Horz);
				} else {
					Canvas.DrawCapsuleGlow(rcFill, BarRadius, Graphics::CColor(56, 189, 248, 46), 3.5f * Scale);
					Canvas.FillRoundRectGradient(
						Graphics::CColor(56, 189, 248, 255),
						Graphics::CColor(96, 165, 250, 255),
						rcFill, BarRadius, Graphics::GradientDirection::Horz);
				}
			}
		}

		// 3. Value / "Silencio" readout (right)
		const RECT rcLabel = {rcCard.right - PadX - LabelW, rcCard.top, rcCard.right - PadX, rcCard.bottom};
		Graphics::CBrush LabelBrush(
			fMute
				? (fLight ? Graphics::CColor(220, 38, 38, 255) : Graphics::CColor(248, 113, 113, 255))
				: (fLight ? Graphics::CColor(15, 23, 42, 255) : Graphics::CColor(244, 247, 252, 255)));
		Canvas.DrawText(
			szValue, Font, rcLabel, &LabelBrush,
			Graphics::TextFlag::Draw_Antialias | Graphics::TextFlag::Draw_Hinting |
			Graphics::TextFlag::Format_Right | Graphics::TextFlag::Format_VertCenter |
			Graphics::TextFlag::Format_NoWrap | Graphics::TextFlag::Format_NoClip);
	}

	HBITMAP hbm = Image.CreateBitmap();
	if (hbm == nullptr)
		return false;

	m_VolumeOSD.Create(ClientInfo.hwndParent, true);
	m_VolumeOSD.SetImage(nullptr);
	m_VolumeOSDBitmap.Attach(hbm);
	m_VolumeOSD.SetImage(
		m_VolumeOSDBitmap.GetHandle(),
		CPseudoOSD::ImageEffect::None,
		CPseudoOSD::ImageFlag::DirectSource);
	m_VolumeOSD.SetPosition(
		ClientInfo.ClientRect.left + Margin - ShadowPad,
		ClientInfo.ClientRect.bottom - Height - Margin - ShadowPad,
		BmpW, BmpH);
	return m_VolumeOSD.Show(m_pOptions->GetFadeTime(), false);
}


void COSDManager::SetStyle(const Style::CStyleManager *pStyleManager)
{
	m_Style.SetStyle(pStyleManager);
	m_VolumeOSDMaxWidth = 0;
	m_EventInfoOSD.SetStyle(pStyleManager);
}


void COSDManager::NormalizeStyle(
	const Style::CStyleManager *pStyleManager,
	const Style::CStyleScaling *pStyleScaling)
{
	m_Style.NormalizeStyle(pStyleManager, pStyleScaling);
	m_VolumeOSDMaxWidth = 0;
	m_EventInfoOSD.NormalizeStyle(pStyleManager, pStyleScaling);
}




void COSDManager::OSDStyle::SetStyle(const Style::CStyleManager *pStyleManager)
{
	Style::IntValue Value;

	*this = OSDStyle();
	pStyleManager->Get(TEXT("osd.margin"), &Margin);
	if (pStyleManager->Get(TEXT("osd.text-size-ratio"), &Value) && Value.Value > 0)
		TextSizeRatio = Value;
	pStyleManager->Get(TEXT("osd.text-size-min"), &TextSizeMin);
	pStyleManager->Get(TEXT("osd.text-size-max"), &TextSizeMax);
	if (pStyleManager->Get(TEXT("osd.composite-text-size-ratio"), &Value) && Value.Value > 0)
		CompositeTextSizeRatio = Value;
	pStyleManager->Get(TEXT("osd.composite-text-size-min"), &CompositeTextSizeMin);
	pStyleManager->Get(TEXT("osd.composite-text-size-max"), &CompositeTextSizeMax);
	pStyleManager->Get(TEXT("channel-osd.logo"), &LogoSize);
	pStyleManager->Get(TEXT("channel-osd.logo.effect"), &LogoEffect);
	pStyleManager->Get(TEXT("channel-osd.animation"), &fChannelAnimation);
	pStyleManager->Get(TEXT("volume-osd.margin"), &VolumeMargin);
	pStyleManager->Get(TEXT("volume-osd.text-size-min"), &VolumeTextSizeMin);
	pStyleManager->Get(TEXT("volume-osd.text-size-max"), &VolumeTextSizeMax);
	pStyleManager->Get(TEXT("volume-osd.horizontal-scale"), &VolumeHorizontalScale);
	pStyleManager->Get(TEXT("volume-osd.steps"), &VolumeSteps);
	pStyleManager->Get(TEXT("volume-osd.text.fill"), &VolumeTextFill);
	pStyleManager->Get(TEXT("volume-osd.text.remain"), &VolumeTextRemain);
}


void COSDManager::OSDStyle::NormalizeStyle(
	const Style::CStyleManager *pStyleManager,
	const Style::CStyleScaling *pStyleScaling)
{
	pStyleScaling->ToPixels(&TextSizeMin);
	pStyleScaling->ToPixels(&TextSizeMax);
	pStyleScaling->ToPixels(&CompositeTextSizeMin);
	pStyleScaling->ToPixels(&CompositeTextSizeMax);
	pStyleScaling->ToPixels(&Margin);
	pStyleScaling->ToPixels(&LogoSize);
	pStyleScaling->ToPixels(&VolumeMargin);
	pStyleScaling->ToPixels(&VolumeTextSizeMin);
	pStyleScaling->ToPixels(&VolumeTextSizeMax);
}


} // namespace TVTest
