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
	if (m_pEventHandler == nullptr)
		return;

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
	if (m_pEventHandler == nullptr || IsStringEmpty(pszText))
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
	} else if (m_pOptions->IsSmart2OSD() && m_pOptions->GetLayeredWindow()) {
		ShowSmart2TextOSD(pszText, ClientInfo, FadeTime);
	} else if (m_pOptions->IsSmartOSD() && m_pOptions->GetLayeredWindow()) {
		ShowSmartTextOSD(pszText, ClientInfo, FadeTime);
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
		if (m_pOptions->IsSmart2OSD())
			return ShowSmart2ChannelOSD(pInfo, pszText, fChanging, ClientInfo);
		if (m_pOptions->IsSmartOSD())
			return ShowSmartChannelOSD(pInfo, pszText, fChanging, ClientInfo);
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
		if (m_pOptions->IsSmart2OSD())
			return ShowSmart2VolumeOSD(Volume, fMute, ClientInfo);
		if (m_pOptions->IsSmartOSD())
			return ShowSmartVolumeOSD(Volume, fMute, ClientInfo);
		return ShowModernVolumeOSD(Volume, fMute, ClientInfo);
	}

	const int VolumeSteps = std::clamp(m_Style.VolumeSteps.Value, 2, 100);
	TCHAR szText[256];
	CStaticStringFormatter Formatter(szText, lengthof(szText));
	int i;

	if (fMute) {
		Formatter.Append(App.LanguageManager.Translate(TEXT("Silencio")));
	} else {
		const int FillCount = std::clamp(Volume, 0, 100) * VolumeSteps / 100;
		for (i = 0; i < FillCount; i++)
			Formatter.Append(m_Style.VolumeTextFill.c_str());
		for (; i < VolumeSteps; i++)
			Formatter.Append(m_Style.VolumeTextRemain.c_str());
		Formatter.AppendFormat(TEXT(" {}"), Volume);
	}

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

	m_EventInfoOSD.SetModernStyle(
		fModern, m_pOptions->IsModernLightOSD(),
		m_pOptions->IsSmartOSD(), m_pOptions->IsSmart2OSD());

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
	if (hfont == nullptr)
		return false;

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
	const RECT &rcBox, float Radius, bool fDimmed, bool /*fLight*/ = false)
{
	if (pLogo == nullptr || !pLogo->IsCreated())
		return;

	const int BoxW = rcBox.right - rcBox.left;
	const int BoxH = rcBox.bottom - rcBox.top;
	const int SrcW = pLogo->GetWidth();
	const int SrcH = pLogo->GetHeight();
	if (SrcW > 0 && SrcH > 0 && BoxW > 0 && BoxH > 0) {
		int DrawW = BoxW;
		int DrawH = ::MulDiv(DrawW, SrcH, SrcW);
		if (DrawH > BoxH) {
			DrawH = BoxH;
			DrawW = ::MulDiv(DrawH, SrcW, SrcH);
		}
		const int DrawX = rcBox.left + (BoxW - DrawW) / 2;
		const int DrawY = rcBox.top + (BoxH - DrawH) / 2;
		Canvas.DrawImageRoundRect(
			DrawX, DrawY, DrawW, DrawH, pLogo, 0, 0, SrcW, SrcH,
			Radius, fDimmed ? 0.65f : 1.0f);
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
						App.GetEPGServiceInfo(*pInfo),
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
					case LibISDB::STREAM_TYPE_MPEG4_AUDIO:        AudioCodec = TEXT("AAC-LATM"); break;
					case LibISDB::STREAM_TYPE_AAC:                AudioCodec = TEXT("AAC"); break;
					case LibISDB::STREAM_TYPE_AC3:                AudioCodec = TEXT("AC-3"); break;
					case LibISDB::STREAM_TYPE_DOLBY_DIGITAL_PLUS: AudioCodec = TEXT("E-AC-3"); break;
					}
				}
			}
			if (pViewer != nullptr) {
				switch (pViewer->GetAudioChannelCount()) {
				case 1: AudioMode = LangMgr.Translate(TEXT("Mono")); break;
				case 2: AudioMode = LangMgr.Translate(TEXT("Estéreo")); break;
				case 6: AudioMode = TEXT("5.1ch"); break;
				case LibISDB::ViewerFilter::AudioChannelCount_DualMono: AudioMode = LangMgr.Translate(TEXT("Dual")); break;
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


namespace
{

void DrawSmartRibbonBackground(
	Gdiplus::Graphics *pGfx, const RECT &rcRibbon, float Scale,
	float FlareCenterXRatio = 0.24f, bool FadeLeft = false)
{
	if (pGfx == nullptr)
		return;

	const float x = static_cast<float>(rcRibbon.left);
	const float y = static_cast<float>(rcRibbon.top);
	const float w = static_cast<float>(rcRibbon.right - rcRibbon.left);
	const float h = static_cast<float>(rcRibbon.bottom - rcRibbon.top);
	if (w <= 4.0f || h <= 4.0f)
		return;

	const Gdiplus::SmoothingMode OldMode = pGfx->GetSmoothingMode();
	pGfx->SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);

	// 1. Smooth uniform horizontal gradient (no vertical/glass sheen split line, faithful to Smart TV ribbon)
	{
		Gdiplus::LinearGradientBrush bgBrush(
			Gdiplus::PointF(x, y),
			Gdiplus::PointF(x + w, y),
			FadeLeft ? Gdiplus::Color(0, 10, 18, 36) : Gdiplus::Color(224, 24, 58, 104),
			FadeLeft ? Gdiplus::Color(224, 24, 58, 104) : Gdiplus::Color(0, 10, 18, 36));
		if (FadeLeft) {
			Gdiplus::Color cols[5] = {
				Gdiplus::Color(0,   10, 18, 34),    // Fully transparent left fade-out
				Gdiplus::Color(115, 14, 24, 44),    // Smooth mid-tail fade
				Gdiplus::Color(214, 15, 29, 54),    // Center: deep midnight-navy under title/program
				Gdiplus::Color(222, 18, 42, 80),    // Rich deep cobalt
				Gdiplus::Color(224, 24, 58, 104)    // Right solid end: steel-cobalt under channel number
			};
			Gdiplus::REAL pos[5] = {0.0f, 0.22f, 0.46f, 0.72f, 1.0f};
			bgBrush.SetInterpolationColors(cols, pos, 5);
		} else {
			Gdiplus::Color cols[5] = {
				Gdiplus::Color(224, 24, 58, 104),
				Gdiplus::Color(222, 18, 42, 80),
				Gdiplus::Color(214, 15, 29, 54),
				Gdiplus::Color(110, 14, 24, 44),
				Gdiplus::Color(0,   10, 18, 34)
			};
			Gdiplus::REAL pos[5] = {0.0f, 0.28f, 0.54f, 0.78f, 1.0f};
			bgBrush.SetInterpolationColors(cols, pos, 5);
		}
		bgBrush.SetWrapMode(Gdiplus::WrapModeTileFlipXY);
		pGfx->FillRectangle(&bgBrush, x, y, w, h);
	}

	// 2. Crisp pure-white top & bottom horizontal lines ONLY (open left & right ends like original Smart TV!)
	const float lineW = std::max(1.25f, 1.45f * Scale);
	{
		Gdiplus::LinearGradientBrush borderBrush(
			Gdiplus::PointF(x, y),
			Gdiplus::PointF(x + w, y),
			FadeLeft ? Gdiplus::Color(0, 160, 215, 255) : Gdiplus::Color(245, 248, 252, 255),
			FadeLeft ? Gdiplus::Color(245, 248, 252, 255) : Gdiplus::Color(0, 160, 215, 255));
		if (FadeLeft) {
			Gdiplus::Color bcols[5] = {
				Gdiplus::Color(0,   120, 180, 255),
				Gdiplus::Color(0,   120, 180, 255),
				Gdiplus::Color(115, 180, 224, 255),
				Gdiplus::Color(232, 240, 248, 255),
				Gdiplus::Color(245, 248, 252, 255)
			};
			Gdiplus::REAL bpos[5] = {0.0f, 0.04f, 0.26f, 0.58f, 1.0f};
			borderBrush.SetInterpolationColors(bcols, bpos, 5);
		} else {
			Gdiplus::Color bcols[5] = {
				Gdiplus::Color(245, 248, 252, 255),
				Gdiplus::Color(232, 240, 248, 255),
				Gdiplus::Color(115, 180, 224, 255),
				Gdiplus::Color(0,   120, 180, 255),
				Gdiplus::Color(0,   120, 180, 255)
			};
			Gdiplus::REAL bpos[5] = {0.0f, 0.42f, 0.74f, 0.96f, 1.0f};
			borderBrush.SetInterpolationColors(bcols, bpos, 5);
		}
		borderBrush.SetWrapMode(Gdiplus::WrapModeTileFlipXY);

		Gdiplus::Pen linePen(&borderBrush, lineW);
		pGfx->DrawLine(&linePen, x, y + lineW * 0.5f, x + w, y + lineW * 0.5f);
		pGfx->DrawLine(&linePen, x, y + h - lineW * 0.5f, x + w, y + h - lineW * 0.5f);
	}

	// 4. Signature 3-layer optical cyan-white lens flare right on the top white border!
	{
		const float cx = x + w * std::clamp(FlareCenterXRatio, 0.08f, 0.92f);
		const float cy = y + lineW * 0.5f;

		auto DrawFlareEllipse = [pGfx](float fcx, float fcy, float fw, float fh, Gdiplus::Color centerCol, Gdiplus::Color edgeCol) {
			Gdiplus::GraphicsPath fp;
			fp.AddEllipse(fcx - fw * 0.5f, fcy - fh * 0.5f, fw, fh);
			Gdiplus::PathGradientBrush fb(&fp);
			fb.SetCenterPoint(Gdiplus::PointF(fcx, fcy));
			fb.SetCenterColor(centerCol);
			int cnt = 1;
			fb.SetSurroundColors(&edgeCol, &cnt);
			pGfx->FillPath(&fb, &fp);
		};

		// Outer soft cyan-blue atmospheric halo
		DrawFlareEllipse(cx, cy, 118.0f * Scale, 24.0f * Scale,
			Gdiplus::Color(135, 72, 182, 255), Gdiplus::Color(0, 40, 130, 255));
		// Mid luminous ice-cyan horizontal streak
		DrawFlareEllipse(cx, cy, 78.0f * Scale, 10.0f * Scale,
			Gdiplus::Color(215, 176, 234, 255), Gdiplus::Color(0, 80, 195, 255));
		// Inner blazing white hot core right on the top line
		DrawFlareEllipse(cx, cy, 38.0f * Scale, 4.5f * Scale,
			Gdiplus::Color(255, 255, 255, 255), Gdiplus::Color(0, 210, 244, 255));
	}

	pGfx->SetSmoothingMode(OldMode);
}

void BuildPillPath(Gdiplus::GraphicsPath *pPath, float x, float y, float w, float h, float r)
{
	const float maxR = std::min(w, h) * 0.5f;
	const float rad = std::clamp(r, 0.0f, maxR);
	const float d = rad * 2.0f;
	pPath->Reset();
	if (d <= 0.01f) {
		pPath->AddRectangle(Gdiplus::RectF(x, y, w, h));
	} else {
		pPath->AddArc(x, y, d, d, 180.0f, 90.0f);
		pPath->AddArc(x + w - d, y, d, d, 270.0f, 90.0f);
		pPath->AddArc(x + w - d, y + h - d, d, d, 0.0f, 90.0f);
		pPath->AddArc(x, y + h - d, d, d, 90.0f, 90.0f);
		pPath->CloseFigure();
	}
}

void DrawSmartSpeakerIcon(
	Gdiplus::Graphics *pGfx, float x, float y, float Size, int Volume, bool fMute, bool fDarkOnWhite)
{
	if (pGfx == nullptr)
		return;

	const Gdiplus::SmoothingMode OldMode = pGfx->GetSmoothingMode();
	pGfx->SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);

	const Gdiplus::Color IconColor = fMute
		? Gdiplus::Color(255, 248, 113, 113)
		: (fDarkOnWhite ? Gdiplus::Color(255, 24, 32, 46) : Gdiplus::Color(255, 248, 252, 255));
	const Gdiplus::SolidBrush FillBrush(IconColor);
	const Gdiplus::Pen StrokePen(IconColor, std::max(1.5f, Size * 0.085f));

	Gdiplus::PointF Pts[6] = {
		{ x + Size * 0.10f, y + Size * 0.36f },
		{ x + Size * 0.32f, y + Size * 0.36f },
		{ x + Size * 0.56f, y + Size * 0.15f },
		{ x + Size * 0.56f, y + Size * 0.85f },
		{ x + Size * 0.32f, y + Size * 0.64f },
		{ x + Size * 0.10f, y + Size * 0.64f },
	};
	pGfx->FillPolygon(&FillBrush, Pts, 6);

	if (fMute) {
		const float x1 = x + Size * 0.68f;
		const float x2 = x + Size * 0.94f;
		const float y1 = y + Size * 0.34f;
		const float y2 = y + Size * 0.66f;
		pGfx->DrawLine(&StrokePen, x1, y1, x2, y2);
		pGfx->DrawLine(&StrokePen, x2, y1, x1, y2);
	} else {
		if (Volume > 0) {
			const float r1 = Size * 0.22f;
			pGfx->DrawArc(
				&StrokePen,
				x + Size * 0.58f - r1 * 0.45f, y + Size * 0.50f - r1,
				r1 * 2.0f, r1 * 2.0f, -45.0f, 90.0f);
		}
		if (Volume > 45) {
			const float r2 = Size * 0.37f;
			pGfx->DrawArc(
				&StrokePen,
				x + Size * 0.58f - r2 * 0.45f, y + Size * 0.50f - r2,
				r2 * 2.0f, r2 * 2.0f, -48.0f, 96.0f);
		}
	}

	pGfx->SetSmoothingMode(OldMode);
}

} // namespace


bool COSDManager::ShowSmartTextOSD(LPCTSTR pszText, const OSDClientInfo &ClientInfo, DWORD FadeTime)
{
	if (IsStringEmpty(pszText))
		return false;

	const int ClientW = ClientInfo.ClientRect.right - ClientInfo.ClientRect.left;
	const int ClientH = ClientInfo.ClientRect.bottom - ClientInfo.ClientRect.top;
	if (ClientW <= 0 || ClientH <= 0)
		return false;

	const int RefW = std::min(ClientW, ::MulDiv(ClientH, 16, 9));
	const float Scale = std::clamp(static_cast<float>(RefW) / 1280.0f, 0.65f, 3.20f);
	const int FontSize = std::max(14, static_cast<int>(20.0f * Scale));
	const int PadLeft = std::max(36, static_cast<int>(64.0f * Scale));
	const int PadRight = std::max(16, static_cast<int>(24.0f * Scale));
	const int PadY = std::max(10, static_cast<int>(13.0f * Scale));
	const int Margin = std::max(12, static_cast<int>(24.0f * Scale));
	const int FlarePadY = std::max(12, static_cast<int>(15.0f * Scale));

	LOGFONT lf = *m_pOptions->GetOSDFont();
	lf.lfHeight = -FontSize;
	lf.lfWidth = 0;
	lf.lfWeight = FW_BOLD;
	Graphics::CFont Font(lf);

	Graphics::CImage MeasureImg;
	if (!MeasureImg.Create(16, 16, 32))
		return false;
	const int MaxTextW = std::max(40, std::min(ClientW * 55 / 100 - PadLeft - PadRight, ClientW - Margin - PadLeft - PadRight));
	SIZE TextSize = {MaxTextW, ClientH / 2};
	{
		Graphics::CCanvas MC(&MeasureImg);
		MC.GetTextSize(
			pszText, Font,
			Graphics::TextFlag::Draw_Antialias | Graphics::TextFlag::Draw_Hinting,
			&TextSize);
	}

	const int MinW = std::min(std::max(160, static_cast<int>(200.0f * Scale)), std::max(ClientW - Margin, 80));
	const int Width = std::clamp<int>(TextSize.cx + PadLeft + PadRight, MinW, std::max(ClientW - Margin, MinW));
	const int Height = std::clamp<int>(TextSize.cy + PadY * 2, FontSize + PadY * 2, ClientH / 2);
	const int BmpH = Height + FlarePadY * 2;
	const RECT rcRibbon = {0, FlarePadY, Width, FlarePadY + Height};

	Graphics::CImage Image;
	if (!Image.Create(Width, BmpH, 32))
		return false;

	{
		Graphics::CCanvas Canvas(&Image);
		Canvas.Clear(0, 0, 0, 0);
		DrawSmartRibbonBackground(Canvas.GetNativeGraphics(), rcRibbon, Scale, 0.78f, true);

		const RECT rcText = {PadLeft / 2, rcRibbon.top + PadY, Width - PadRight, rcRibbon.bottom - PadY};
		Graphics::CBrush TextBrush(Graphics::CColor(250, 253, 255, 255));
		Canvas.DrawText(
			pszText, Font, rcText, &TextBrush,
			Graphics::TextFlag::Draw_Antialias | Graphics::TextFlag::Draw_Hinting |
			Graphics::TextFlag::Format_Right | Graphics::TextFlag::Format_VertCenter |
			Graphics::TextFlag::Format_EndEllipsis | Graphics::TextFlag::Format_ClipLastLine);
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
		ClientInfo.ClientRect.right - Width,
		ClientInfo.ClientRect.top + Margin - FlarePadY,
		Width, BmpH);
	return m_OSD.Show(FadeTime, false);
}


bool COSDManager::ShowSmartChannelOSD(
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
	if (ChangeType != COSDOptions::ChannelChangeType::TextOnly)
		pLogo = App.LogoManager.GetChannelLogoImage(*pInfo, CLogoManager::LOGOTYPE_BIG);

	const int RefW = std::min(ClientW, ::MulDiv(ClientH, 16, 9));
	const float Scale = std::clamp(static_cast<float>(RefW) / 1280.0f, 0.65f, 3.20f);
	const int Margin = std::max(12, static_cast<int>(24.0f * Scale));
	const int FlarePadY = std::max(12, static_cast<int>(15.0f * Scale));
	const int PadLeft = std::max(64, static_cast<int>(104.0f * Scale));
	const int PadRight = std::max(18, static_cast<int>(26.0f * Scale));
	const int PadY = std::max(10, static_cast<int>(14.0f * Scale));
	const int LogoBoxW = std::max(44, static_cast<int>(58.0f * Scale));
	const int LogoBoxH = std::max(34, static_cast<int>(44.0f * Scale));
	const int Gap = std::max(12, static_cast<int>(16.0f * Scale));
	const int ChNoGap = std::max(18, static_cast<int>(26.0f * Scale));

	const bool fLogoOnly = (ChangeType == COSDOptions::ChannelChangeType::LogoOnly && pLogo != nullptr);

	// Zero-padded channel number ("09.1") like Samsung Smart TV
	String ChNo;
	if (!fLogoOnly && pInfo->GetChannelNo() > 0) {
		TCHAR szNo[32] = {};
		pInfo->FormatChannelNo(szNo, lengthof(szNo));
		ChNo = szNo;
		const size_t dotPos = ChNo.find(_T('.'));
		const size_t majorLen = (dotPos != String::npos) ? dotPos : ChNo.size();
		if (majorLen == 1 && ChNo[0] >= _T('0') && ChNo[0] <= _T('9'))
			ChNo.insert(0, 1, _T('0'));
	}

	String ChannelTitle;
	if (!fLogoOnly) {
		if (!IsStringEmpty(pInfo->GetName()))
			ChannelTitle = pInfo->GetName();
		else if (!IsStringEmpty(pszText))
			ChannelTitle = pszText;
	}

	// Current EPG program title (faithful to Smart TV banner); if no EPG, show only channel name
	String Subtitle;
	if (!fLogoOnly) {
		LibISDB::EventInfo CurEvent;
		if (!fChanging && App.CoreEngine.GetCurrentEventInfo(&CurEvent, false)
				&& CurEvent.ServiceID == pInfo->GetServiceID()
				&& !CurEvent.EventName.empty()) {
			Subtitle = CurEvent.EventName;
		} else {
			LibISDB::DateTime CurTime;
			if (LibISDB::GetCurrentEPGTime(&CurTime)
					&& App.EPGDatabase.GetEventInfo(
						App.GetEPGServiceInfo(*pInfo),
						CurTime, &CurEvent)
					&& !CurEvent.EventName.empty()) {
				Subtitle = CurEvent.EventName;
			}
		}
	}

	const int ChNoFontSize  = std::max(22, static_cast<int>(38.0f * Scale));
	const int TitleFontSize = std::max(15, static_cast<int>(21.5f * Scale));
	const int SubFontSize   = std::max(13, static_cast<int>(17.5f * Scale));

	LOGFONT lf = *m_pOptions->GetOSDFont();
	lf.lfWidth = 0;

	lf.lfHeight = -ChNoFontSize; lf.lfWeight = FW_BOLD;
	Graphics::CFont ChNoFont(lf);

	lf.lfHeight = -TitleFontSize; lf.lfWeight = FW_BOLD;
	Graphics::CFont TitleFont(lf);

	lf.lfHeight = -SubFontSize; lf.lfWeight = FW_BOLD;
	Graphics::CFont SubFont(lf);

	Graphics::CImage MeasureImg;
	if (!MeasureImg.Create(16, 16, 32))
		return false;

	const int MaxTextW = std::max(ClientW * 38 / 100, static_cast<int>(240.0f * Scale));
	int ChNoW = 0, TitleW = 0, TitleH = TitleFontSize + 4, SubW = 0, SubH = 0;
	{
		Graphics::CCanvas MC(&MeasureImg);
		const Graphics::TextFlag Flags =
			Graphics::TextFlag::Draw_Antialias | Graphics::TextFlag::Draw_Hinting | Graphics::TextFlag::Format_NoWrap;
		if (!ChNo.empty()) {
			SIZE sz = {static_cast<int>(220.0f * Scale), ChNoFontSize * 2};
			MC.GetTextSize(ChNo.c_str(), ChNoFont, Flags, &sz);
			ChNoW = sz.cx + static_cast<int>(8.0f * Scale);
		}
		if (!ChannelTitle.empty()) {
			SIZE sz = {MaxTextW, TitleFontSize * 2};
			MC.GetTextSize(ChannelTitle.c_str(), TitleFont, Flags, &sz);
			TitleW = std::min<int>(sz.cx + static_cast<int>(6.0f * Scale), MaxTextW);
			TitleH = std::max<int>(sz.cy, TitleFontSize + 2);
		}
		if (!Subtitle.empty()) {
			SIZE sz = {MaxTextW, SubFontSize * 2};
			MC.GetTextSize(Subtitle.c_str(), SubFont, Flags, &sz);
			SubW = std::min<int>(sz.cx + static_cast<int>(6.0f * Scale), MaxTextW);
			SubH = std::max<int>(sz.cy, SubFontSize + 2);
		}
	}

	const int SubGap = !Subtitle.empty() ? std::max(3, static_cast<int>(4.0f * Scale)) : 0;
	const int TextBlockH = fLogoOnly ? 0 : (TitleH + SubGap + SubH);
	const int LogoAreaW = (pLogo != nullptr) ? (LogoBoxW + (fLogoOnly ? 0 : Gap)) : 0;
	const int ChNoAreaW = (ChNoW > 0) ? (ChNoGap + ChNoW) : 0;
	const int TextAreaW = fLogoOnly ? 0 : std::clamp(std::max(TitleW, SubW), static_cast<int>(130.0f * Scale), MaxTextW);

	const int ContentH = std::max({TextBlockH, (pLogo != nullptr) ? LogoBoxH : 0, fLogoOnly ? 0 : (ChNoFontSize + 6)});
	const int Height = PadY * 2 + ContentH;
	const int Width = std::min(PadLeft + LogoAreaW + TextAreaW + ChNoAreaW + PadRight, std::max(ClientW - Margin, 120));
	const int BmpH = Height + FlarePadY * 2;
	const RECT rcRibbon = {0, FlarePadY, Width, FlarePadY + Height};

	Graphics::CImage Image;
	if (!Image.Create(Width, BmpH, 32))
		return false;

	{
		Graphics::CCanvas Canvas(&Image);
		Canvas.Clear(0, 0, 0, 0);

		// Right-to-left order matching Smart TV reference photo:
		// [fade left...] [Logo] [Channel Name / Program (right-aligned)] [Big 09.1] [right edge]
		const int ChNoRight = Width - PadRight;
		const int ChNoLeft = (ChNoW > 0) ? (ChNoRight - ChNoW) : ChNoRight;
		const int TextRight = (ChNoW > 0) ? (ChNoLeft - ChNoGap) : ChNoRight;
		const int TextMinLeft = PadLeft / 2 + LogoAreaW;
		const int ActualTextW = std::min(std::max(TitleW, SubW), std::max(0, TextRight - TextMinLeft));

		const float FlareXRatio = (ChNoW > 0)
			? static_cast<float>(ChNoLeft + ChNoW / 2) / static_cast<float>(std::max(Width, 1))
			: 0.80f;
		DrawSmartRibbonBackground(Canvas.GetNativeGraphics(), rcRibbon, Scale, FlareXRatio, true);

		if (pLogo != nullptr) {
			const int LogoX = fLogoOnly
				? std::max(PadLeft / 2, Width - PadRight - LogoBoxW)
				: std::max(PadLeft / 2, TextRight - ActualTextW - Gap - LogoBoxW);
			const int LogoY = rcRibbon.top + (Height - LogoBoxH) / 2;
			const RECT rcBox = {LogoX, LogoY, LogoX + LogoBoxW, LogoY + LogoBoxH};
			DrawLogoInRoundedBox(Canvas, pLogo, rcBox, 8.0f * Scale, fChanging, false);
		}

		const int BlockY = rcRibbon.top + (Height - TextBlockH) / 2;
		if (!ChannelTitle.empty() && TextMinLeft < TextRight) {
			const RECT rcTitle = {TextMinLeft, BlockY, TextRight, BlockY + TitleH};
			Graphics::CBrush TitleBrush(
				fChanging ? Graphics::CColor(208, 226, 246, 230) : Graphics::CColor(252, 254, 255, 255));
			Canvas.DrawText(
				ChannelTitle.c_str(), TitleFont, rcTitle, &TitleBrush,
				Graphics::TextFlag::Draw_Antialias | Graphics::TextFlag::Draw_Hinting |
				Graphics::TextFlag::Format_Right | Graphics::TextFlag::Format_VertCenter |
				Graphics::TextFlag::Format_NoWrap | Graphics::TextFlag::Format_EndEllipsis);
		}
		if (!Subtitle.empty() && TextMinLeft < TextRight) {
			const RECT rcSub = {TextMinLeft, BlockY + TitleH + SubGap, TextRight, BlockY + TextBlockH};
			Graphics::CBrush SubBrush(Graphics::CColor(242, 248, 255, 250));
			Canvas.DrawText(
				Subtitle.c_str(), SubFont, rcSub, &SubBrush,
				Graphics::TextFlag::Draw_Antialias | Graphics::TextFlag::Draw_Hinting |
				Graphics::TextFlag::Format_Right | Graphics::TextFlag::Format_VertCenter |
				Graphics::TextFlag::Format_NoWrap | Graphics::TextFlag::Format_EndEllipsis);
		}

		if (ChNoW > 0) {
			const RECT rcChNo = {ChNoLeft, rcRibbon.top, ChNoRight, rcRibbon.bottom};
			Graphics::CBrush ChNoBrush(
				fChanging ? Graphics::CColor(200, 224, 248, 225) : Graphics::CColor(255, 255, 255, 255));
			Canvas.DrawText(
				ChNo.c_str(), ChNoFont, rcChNo, &ChNoBrush,
				Graphics::TextFlag::Draw_Antialias | Graphics::TextFlag::Draw_Hinting |
				Graphics::TextFlag::Format_Right | Graphics::TextFlag::Format_VertCenter |
				Graphics::TextFlag::Format_NoWrap | Graphics::TextFlag::Format_NoClip);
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
		ClientInfo.ClientRect.right - Width,
		ClientInfo.ClientRect.top + Margin - FlarePadY,
		Width, BmpH);
	return m_OSD.Show(m_pOptions->GetFadeTime(), false);
}


bool COSDManager::ShowSmartVolumeOSD(int Volume, bool fMute, const OSDClientInfo &ClientInfo)
{
	const int ClientW = ClientInfo.ClientRect.right - ClientInfo.ClientRect.left;
	const int ClientH = ClientInfo.ClientRect.bottom - ClientInfo.ClientRect.top;
	if (ClientW <= 0 || ClientH <= 0)
		return false;

	const int ClampedVol = std::clamp(Volume, 0, 100);
	const int RefW = std::min(ClientW, ::MulDiv(ClientH, 16, 9));
	const float Scale = std::clamp(static_cast<float>(RefW) / 1280.0f, 0.65f, 3.20f);
	const int MarginX = std::max(16, static_cast<int>(30.0f * Scale));

	// ==================== MUTED STATE: Circular translucent cobalt glass disc with white border & slashed speaker ====================
	if (fMute) {
		const int CircleD = std::max(54, static_cast<int>(72.0f * Scale));
		const int ShadowPad = std::max(10, static_cast<int>(16.0f * Scale));
		const int BmpSize = CircleD + ShadowPad * 2;

		Graphics::CImage Image;
		if (!Image.Create(BmpSize, BmpSize, 32))
			return false;

		{
			Graphics::CCanvas Canvas(&Image);
			Canvas.Clear(0, 0, 0, 0);

			if (Gdiplus::Graphics *pGfx = Canvas.GetNativeGraphics()) {
				const Gdiplus::SmoothingMode OldMode = pGfx->GetSmoothingMode();
				pGfx->SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);

				const float cx = static_cast<float>(ShadowPad);
				const float cy = static_cast<float>(ShadowPad);
				const float cd = static_cast<float>(CircleD);

				// 1. Soft multi-pass circular outer shadow
				const float maxS = std::max(5.0f, 9.0f * Scale);
				for (int i = 5; i >= 1; --i) {
					const float t = static_cast<float>(i) / 5.0f;
					const float s = maxS * t;
					const BYTE sa = static_cast<BYTE>(std::clamp<int>(static_cast<int>(20.0f * (1.0f - t * 0.78f)), 2, 22));
					Gdiplus::SolidBrush sb(Gdiplus::Color(sa, 0, 8, 22));
					pGfx->FillEllipse(&sb, cx - s, cy - s * 0.7f + 3.0f * Scale, cd + s * 2.0f, cd + s * 1.6f);
				}

				// 2. Harmonized translucent steel-cobalt -> midnight-navy circular glass fill
				Gdiplus::GraphicsPath circlePath;
				circlePath.AddEllipse(cx, cy, cd, cd);
				{
					Gdiplus::LinearGradientBrush bgBrush(
						Gdiplus::PointF(cx, cy),
						Gdiplus::PointF(cx + cd, cy + cd),
						Gdiplus::Color(198, 28, 66, 114),
						Gdiplus::Color(214, 14, 26, 48));
					bgBrush.SetWrapMode(Gdiplus::WrapModeTileFlipXY);
					pGfx->FillPath(&bgBrush, &circlePath);
				}

				// 3. Crisp bright white circular rim (2px)
				const float bw = std::max(1.8f, 2.2f * Scale);
				const float ins = bw * 0.5f;
				Gdiplus::Pen rimPen(Gdiplus::Color(242, 248, 252, 255), bw);
				pGfx->DrawEllipse(&rimPen, cx + ins, cy + ins, cd - bw, cd - bw);

				// 4. Solid pure white speaker with crisp diagonal mute slash (matching Smart TV photo)
				const float sz = cd * 0.52f;
				const float ix = cx + (cd - sz) * 0.5f;
				const float iy = cy + (cd - sz) * 0.5f;
				Gdiplus::PointF Pts[6] = {
					{ ix + sz * 0.14f, iy + sz * 0.35f },
					{ ix + sz * 0.36f, iy + sz * 0.35f },
					{ ix + sz * 0.68f, iy + sz * 0.11f },
					{ ix + sz * 0.68f, iy + sz * 0.89f },
					{ ix + sz * 0.36f, iy + sz * 0.65f },
					{ ix + sz * 0.14f, iy + sz * 0.65f },
				};
				Gdiplus::SolidBrush whiteFill(Gdiplus::Color(255, 252, 254, 255));
				pGfx->FillPolygon(&whiteFill, Pts, 6);

				// Subtle dark knockout gap next to diagonal slash + crisp rounded white slash bar
				const float x1 = ix + sz * 0.15f, y1 = iy + sz * 0.14f;
				const float x2 = ix + sz * 0.85f, y2 = iy + sz * 0.86f;
				const float slashW = std::max(3.0f, sz * 0.135f);
				Gdiplus::Pen gapPen(Gdiplus::Color(195, 20, 44, 78), slashW + std::max(2.2f, 2.6f * Scale));
				gapPen.SetStartCap(Gdiplus::LineCapRound);
				gapPen.SetEndCap(Gdiplus::LineCapRound);
				pGfx->DrawLine(&gapPen, x1 + 1.5f * Scale, y1 - 1.5f * Scale, x2 + 1.5f * Scale, y2 - 1.5f * Scale);

				Gdiplus::Pen slashPen(Gdiplus::Color(255, 252, 254, 255), slashW);
				slashPen.SetStartCap(Gdiplus::LineCapRound);
				slashPen.SetEndCap(Gdiplus::LineCapRound);
				pGfx->DrawLine(&slashPen, x1, y1, x2, y2);

				pGfx->SetSmoothingMode(OldMode);
			}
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
			ClientInfo.ClientRect.left + MarginX - ShadowPad,
			ClientInfo.ClientRect.top + (ClientH - CircleD) / 2 - ShadowPad,
			BmpSize, BmpSize);
		return m_VolumeOSD.Show(m_pOptions->GetFadeTime(), false);
	}

	// Slender ~5.1:1 vertical pill matching Samsung Tizen volume bar
	const int PillW = std::max(40, static_cast<int>(48.0f * Scale));
	const int PillH = std::min(std::max(196, static_cast<int>(246.0f * Scale)), std::max(150, ClientH - 60));
	const int ShadowPad = std::max(12, static_cast<int>(18.0f * Scale));
	const int BmpW = PillW + ShadowPad * 2;
	const int BmpH = PillH + ShadowPad * 2;
	const float Radius = static_cast<float>(PillW) * 0.5f;

	const RECT rcPill = {ShadowPad, ShadowPad, ShadowPad + PillW, ShadowPad + PillH};

	Graphics::CImage Image;
	if (!Image.Create(BmpW, BmpH, 32))
		return false;

	{
		Graphics::CCanvas Canvas(&Image);
		Canvas.Clear(0, 0, 0, 0);

		const float px = static_cast<float>(rcPill.left);
		const float py = static_cast<float>(rcPill.top);
		const float pw = static_cast<float>(PillW);
		const float ph = static_cast<float>(PillH);

		if (Gdiplus::Graphics *pGfx = Canvas.GetNativeGraphics()) {
			const Gdiplus::SmoothingMode OldMode = pGfx->GetSmoothingMode();
			pGfx->SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);

			// 1. Soft multi-pass outer shadow around the vertical pill
			const float maxS = std::max(6.0f, 10.0f * Scale);
			for (int i = 5; i >= 1; --i) {
				const float t = static_cast<float>(i) / 5.0f;
				const float s = maxS * t;
				const BYTE sa = static_cast<BYTE>(std::clamp<int>(static_cast<int>(20.0f * (1.0f - t * 0.78f)), 2, 22));
				Gdiplus::GraphicsPath sp;
				BuildPillPath(&sp, px - s, py - s * 0.7f + 3.0f * Scale, pw + s * 2.0f, ph + s * 1.6f, Radius + s * 0.6f);
				Gdiplus::SolidBrush sb(Gdiplus::Color(sa, 0, 8, 22));
				pGfx->FillPath(&sb, &sp);
			}

			Gdiplus::GraphicsPath PillPath;
			BuildPillPath(&PillPath, px, py, pw, ph, Radius);

			// 2. Harmonized translucent steel-cobalt -> midnight-navy glass track matching Smart Channel & EPG OSD
			{
				Gdiplus::LinearGradientBrush trackBrush(
					Gdiplus::PointF(px, py),
					Gdiplus::PointF(px + pw, py + ph),
					Gdiplus::Color(198, 28, 66, 114),
					Gdiplus::Color(212, 14, 26, 48));
				trackBrush.SetWrapMode(Gdiplus::WrapModeTileFlipXY);
				pGfx->FillPath(&trackBrush, &PillPath);
			}

			// 3. Subtle frosted grain inside the capsule
			{
				static const std::vector<uint32_t> s_VolGrain = []() {
					std::vector<uint32_t> buf(64 * 64);
					uint32_t state = 0x7A4D91E3U;
					for (size_t i = 0; i < buf.size(); ++i) {
						state = state * 1664525U + 1013904223U;
						const uint8_t v = (state >> 24) > 128 ? 255 : 120;
						const uint8_t a = static_cast<uint8_t>(6 + ((state >> 16) % 9));
						buf[i] = (static_cast<uint32_t>(a) << 24) | (static_cast<uint32_t>(v) << 16) | (static_cast<uint32_t>(v) << 8) | v;
					}
					return buf;
				}();
				Gdiplus::Bitmap gBmp(64, 64, 64 * 4, PixelFormat32bppARGB,
					reinterpret_cast<BYTE*>(const_cast<uint32_t*>(s_VolGrain.data())));
				if (gBmp.GetLastStatus() == Gdiplus::Ok) {
					Gdiplus::TextureBrush gBrush(&gBmp, Gdiplus::WrapModeTile);
					pGfx->FillPath(&gBrush, &PillPath);
				}
			}

			// 4. Crisp pure white fill rising from the bottom proportionally to volume
			if (ClampedVol > 0) {
				const Gdiplus::GraphicsState st = pGfx->Save();
				pGfx->SetClip(&PillPath, Gdiplus::CombineModeIntersect);

				const float fillH = ph * (static_cast<float>(ClampedVol) / 100.0f);
				const float fillTop = py + ph - fillH;
				Gdiplus::SolidBrush fillBrush(Gdiplus::Color(250, 255, 255, 255));
				pGfx->FillRectangle(&fillBrush, px - 1.0f, fillTop, pw + 2.0f, fillH + 2.0f);

				// Subtle thin top divider edge on the white fill
				Gdiplus::Pen topEdgePen(Gdiplus::Color(92, 96, 138, 182), std::max(1.0f, 1.0f * Scale));
				pGfx->DrawLine(&topEdgePen, px, fillTop, px + pw, fillTop);

				pGfx->Restore(st);
			}

			// 5. Crisp bright white outer outline + faint inner depth line (exact match to close-up)
			const float bw = std::max(1.6f, 2.0f * Scale);
			const float ins = bw * 0.5f;
			Gdiplus::GraphicsPath BorderPath;
			BuildPillPath(&BorderPath, px + ins, py + ins, pw - bw, ph - bw, std::max(0.0f, Radius - ins));
			Gdiplus::Pen borderPen(
				fMute ? Gdiplus::Color(225, 252, 185, 185) : Gdiplus::Color(246, 252, 254, 255), bw);
			pGfx->DrawPath(&borderPen, &BorderPath);

			// 6. Signature holographic iridescent right-edge flare (violet outer -> cyan mid -> blazing white core)
			if (!fMute) {
				const float fcx = px + pw - bw * 0.45f;
				const float fcy = py + ph * 0.52f;
				auto DrawVertFlare = [pGfx](float cx, float cy, float fw, float fh, Gdiplus::Color cCol, Gdiplus::Color eCol) {
					Gdiplus::GraphicsPath fp;
					fp.AddEllipse(cx - fw * 0.5f, cy - fh * 0.5f, fw, fh);
					Gdiplus::PathGradientBrush fb(&fp);
					fb.SetCenterPoint(Gdiplus::PointF(cx, cy));
					fb.SetCenterColor(cCol);
					int cnt = 1;
					fb.SetSurroundColors(&eCol, &cnt);
					pGfx->FillPath(&fb, &fp);
				};
				// Outer vertical magenta-violet prism halo
				DrawVertFlare(fcx, fcy, 18.0f * Scale, 122.0f * Scale,
					Gdiplus::Color(145, 194, 118, 255), Gdiplus::Color(0, 160, 80, 255));
				// Mid vertical electric ice-cyan glow
				DrawVertFlare(fcx, fcy, 12.0f * Scale, 84.0f * Scale,
					Gdiplus::Color(215, 120, 224, 255), Gdiplus::Color(0, 70, 195, 255));
				// Inner pure blazing white specular core right along the right border
				DrawVertFlare(fcx, fcy, 6.0f * Scale, 48.0f * Scale,
					Gdiplus::Color(255, 255, 255, 255), Gdiplus::Color(0, 200, 240, 255));
			}

			// 7. Bottom vector speaker icon (dark charcoal on white fill, white on blue when low/0, red+X when muted)
			const float iconSize = std::max(18.0f, 22.0f * Scale);
			const float iconX = px + (pw - iconSize) * 0.5f;
			const float iconY = py + ph - iconSize - std::max(10.0f, 13.0f * Scale);
			const bool fSpeakerOnWhite = !fMute && (ClampedVol >= 15);
			DrawSmartSpeakerIcon(pGfx, iconX, iconY, iconSize, ClampedVol, fMute, fSpeakerOnWhite);

			pGfx->SetSmoothingMode(OldMode);
		}

		// 8. Top bold volume number ("25", "70", "100") with crisp subtle drop shadow for razor legibility
		TCHAR szNum[16];
		if (fMute)
			StringCopy(szNum, TEXT("0"));
		else
			StringFormat(szNum, TEXT("{}"), ClampedVol);

		const int NumFontSize = std::max(15, static_cast<int>(21.0f * Scale));
		LOGFONT lf = *m_pOptions->GetOSDFont();
		lf.lfHeight = -NumFontSize;
		lf.lfWidth = 0;
		lf.lfWeight = FW_BOLD;
		Graphics::CFont NumFont(lf);

		const int NumTop = rcPill.top + std::max(10, static_cast<int>(13.0f * Scale));
		const RECT rcNum = {rcPill.left, NumTop, rcPill.right, NumTop + NumFontSize + static_cast<int>(8.0f * Scale)};
		const bool fNumOnWhite = !fMute && (ClampedVol >= 82);
		const Graphics::TextFlag NumFlags =
			Graphics::TextFlag::Draw_Antialias | Graphics::TextFlag::Draw_Hinting |
			Graphics::TextFlag::Format_HorzCenter | Graphics::TextFlag::Format_VertCenter |
			Graphics::TextFlag::Format_NoWrap | Graphics::TextFlag::Format_NoClip;

		if (!fNumOnWhite) {
			const int sh = std::max(1, static_cast<int>(1.2f * Scale));
			const RECT rcNumShadow = {rcNum.left, rcNum.top + sh, rcNum.right, rcNum.bottom + sh};
			Graphics::CBrush ShadowBrush(Graphics::CColor(18, 36, 62, 115));
			Canvas.DrawText(szNum, NumFont, rcNumShadow, &ShadowBrush, NumFlags);
		}
		Graphics::CBrush NumBrush(
			fMute
				? Graphics::CColor(252, 165, 165, 255)
				: (fNumOnWhite ? Graphics::CColor(24, 30, 42, 255) : Graphics::CColor(255, 255, 255, 255)));
		Canvas.DrawText(szNum, NumFont, rcNum, &NumBrush, NumFlags);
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
		ClientInfo.ClientRect.left + MarginX - ShadowPad,
		ClientInfo.ClientRect.top + (ClientH - PillH) / 2 - ShadowPad,
		BmpW, BmpH);
	return m_VolumeOSD.Show(m_pOptions->GetFadeTime(), false);
}


namespace
{

void BuildRightRoundedTabPath(Gdiplus::GraphicsPath *pPath, float x, float y, float w, float h, float r)
{
	const float rad = std::clamp(r, 0.0f, std::min(w, h) * 0.5f);
	const float d = rad * 2.0f;
	pPath->Reset();
	pPath->AddLine(x, y, x + w - rad, y);
	pPath->AddArc(x + w - d, y, d, d, 270.0f, 90.0f);
	pPath->AddArc(x + w - d, y + h - d, d, d, 0.0f, 90.0f);
	pPath->AddLine(x + w - rad, y + h, x, y + h);
	pPath->CloseFigure();
}

void DrawSmart2TabBackground(Gdiplus::Graphics *pGfx, const RECT &rcTab, float Radius, float Scale)
{
	if (pGfx == nullptr)
		return;
	const float x = static_cast<float>(rcTab.left);
	const float y = static_cast<float>(rcTab.top);
	const float w = static_cast<float>(rcTab.right - rcTab.left);
	const float h = static_cast<float>(rcTab.bottom - rcTab.top);
	if (w <= 4.0f || h <= 4.0f)
		return;

	const Gdiplus::SmoothingMode OldMode = pGfx->GetSmoothingMode();
	pGfx->SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);

	// Soft drop shadow (extends top/right/bottom; left is flush to screen edge)
	const float maxS = std::max(5.0f, 8.5f * Scale);
	for (int i = 4; i >= 1; --i) {
		const float t = static_cast<float>(i) / 4.0f;
		const float s = maxS * t;
		const BYTE sa = static_cast<BYTE>(std::clamp<int>(static_cast<int>(18.0f * (1.0f - t * 0.78f)), 2, 20));
		Gdiplus::GraphicsPath sp;
		BuildRightRoundedTabPath(&sp, x, y - s * 0.5f + 3.0f * Scale, w + s, h + s * 1.4f, Radius + s * 0.4f);
		Gdiplus::SolidBrush sb(Gdiplus::Color(sa, 0, 4, 10));
		pGfx->FillPath(&sb, &sp);
	}

	Gdiplus::GraphicsPath tabPath;
	BuildRightRoundedTabPath(&tabPath, x, y, w, h, Radius);
	Gdiplus::LinearGradientBrush bgBrush(
		Gdiplus::PointF(x, y),
		Gdiplus::PointF(x, y + h),
		Gdiplus::Color(216, 86, 98, 110),
		Gdiplus::Color(224, 64, 74, 86));
	bgBrush.SetWrapMode(Gdiplus::WrapModeTileFlipXY);
	pGfx->FillPath(&bgBrush, &tabPath);

	const float bw = std::max(1.0f, 1.0f * Scale);
	Gdiplus::Pen rimPen(Gdiplus::Color(34, 255, 255, 255), bw);
	pGfx->DrawPath(&rimPen, &tabPath);

	pGfx->SetSmoothingMode(OldMode);
}

void DrawSmart2OutlinedSpeaker(
	Gdiplus::Graphics *pGfx, float x, float y, float Size, int Volume, bool fMute, float Scale)
{
	if (pGfx == nullptr)
		return;

	const Gdiplus::SmoothingMode OldMode = pGfx->GetSmoothingMode();
	pGfx->SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);

	const float baseW = std::max(1.8f, Size * 0.085f);
	const float outlineW = baseW + std::max(2.0f, 2.2f * Scale);

	Gdiplus::PointF Pts[6] = {
		{ x + Size * 0.12f, y + Size * 0.35f },
		{ x + Size * 0.32f, y + Size * 0.35f },
		{ x + Size * 0.58f, y + Size * 0.14f },
		{ x + Size * 0.58f, y + Size * 0.86f },
		{ x + Size * 0.32f, y + Size * 0.65f },
		{ x + Size * 0.12f, y + Size * 0.65f },
	};

	auto DrawIconPass = [&](const Gdiplus::Pen &pen) {
		pGfx->DrawPolygon(&pen, Pts, 6);
		if (fMute) {
			pGfx->DrawLine(&pen, x + Size * 0.10f, y + Size * 0.12f, x + Size * 0.90f, y + Size * 0.88f);
		} else {
			if (Volume > 0) {
				const float r1 = Size * 0.21f;
				pGfx->DrawArc(&pen, x + Size * 0.58f - r1 * 0.45f, y + Size * 0.50f - r1, r1 * 2.0f, r1 * 2.0f, -45.0f, 90.0f);
			}
			if (Volume > 45) {
				const float r2 = Size * 0.36f;
				pGfx->DrawArc(&pen, x + Size * 0.58f - r2 * 0.45f, y + Size * 0.50f - r2, r2 * 2.0f, r2 * 2.0f, -48.0f, 96.0f);
			}
		}
	};

	if (!fMute) {
		Gdiplus::Pen darkPen(Gdiplus::Color(185, 22, 28, 36), outlineW);
		darkPen.SetLineJoin(Gdiplus::LineJoinRound);
		darkPen.SetStartCap(Gdiplus::LineCapRound);
		darkPen.SetEndCap(Gdiplus::LineCapRound);
		DrawIconPass(darkPen);
	}
	Gdiplus::Pen whitePen(Gdiplus::Color(255, 250, 252, 255), baseW);
	whitePen.SetLineJoin(Gdiplus::LineJoinRound);
	whitePen.SetStartCap(Gdiplus::LineCapRound);
	whitePen.SetEndCap(Gdiplus::LineCapRound);
	DrawIconPass(whitePen);

	pGfx->SetSmoothingMode(OldMode);
}

} // namespace


bool COSDManager::ShowSmart2TextOSD(LPCTSTR pszText, const OSDClientInfo &ClientInfo, DWORD FadeTime)
{
	if (IsStringEmpty(pszText))
		return false;

	const int ClientW = ClientInfo.ClientRect.right - ClientInfo.ClientRect.left;
	const int ClientH = ClientInfo.ClientRect.bottom - ClientInfo.ClientRect.top;
	if (ClientW <= 0 || ClientH <= 0)
		return false;

	const int RefW = std::min(ClientW, ::MulDiv(ClientH, 16, 9));
	const float Scale = std::clamp(static_cast<float>(RefW) / 1280.0f, 0.65f, 3.20f);
	const int FontSize = std::max(14, static_cast<int>(19.0f * Scale));
	const int PadX = std::max(16, static_cast<int>(22.0f * Scale));
	const int PadY = std::max(10, static_cast<int>(14.0f * Scale));
	const int TopMargin = std::max(14, static_cast<int>(26.0f * Scale));
	const int ShadowPad = std::max(8, static_cast<int>(12.0f * Scale));

	LOGFONT lf = *m_pOptions->GetOSDFont();
	lf.lfHeight = -FontSize;
	lf.lfWidth = 0;
	lf.lfWeight = FW_SEMIBOLD;
	Graphics::CFont Font(lf);

	Graphics::CImage MeasureImg;
	if (!MeasureImg.Create(16, 16, 32))
		return false;
	const int MaxTextW = std::max(40, std::min(ClientW * 55 / 100 - PadX * 2, ClientW - 32 - PadX * 2));
	SIZE TextSize = {MaxTextW, ClientH / 2};
	{
		Graphics::CCanvas MC(&MeasureImg);
		MC.GetTextSize(
			pszText, Font,
			Graphics::TextFlag::Draw_Antialias | Graphics::TextFlag::Draw_Hinting,
			&TextSize);
	}

	const int MinW = std::min(static_cast<int>(150.0f * Scale), std::max(ClientW - 32, 80));
	const int Width = std::clamp<int>(TextSize.cx + PadX * 2 + 8, MinW, std::max(ClientW - 32, MinW));
	const int Height = std::clamp<int>(TextSize.cy + PadY * 2, FontSize + PadY * 2, ClientH / 2);
	const int BmpW = Width + ShadowPad;
	const int BmpH = Height + ShadowPad * 2;
	const RECT rcTab = {0, ShadowPad, Width, ShadowPad + Height};

	Graphics::CImage Image;
	if (!Image.Create(BmpW, BmpH, 32))
		return false;

	{
		Graphics::CCanvas Canvas(&Image);
		Canvas.Clear(0, 0, 0, 0);
		DrawSmart2TabBackground(Canvas.GetNativeGraphics(), rcTab, 10.0f * Scale, Scale);

		const RECT rcText = {PadX, rcTab.top + PadY, Width - PadX, rcTab.bottom - PadY};
		Graphics::CBrush TextBrush(Graphics::CColor(250, 252, 255, 255));
		Canvas.DrawText(
			pszText, Font, rcText, &TextBrush,
			Graphics::TextFlag::Draw_Antialias | Graphics::TextFlag::Draw_Hinting |
			Graphics::TextFlag::Format_VertCenter | Graphics::TextFlag::Format_EndEllipsis |
			Graphics::TextFlag::Format_ClipLastLine);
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
		ClientInfo.ClientRect.left,
		ClientInfo.ClientRect.top + TopMargin - ShadowPad,
		BmpW, BmpH);
	return m_OSD.Show(FadeTime, false);
}


bool COSDManager::ShowSmart2ChannelOSD(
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
	if (ChangeType != COSDOptions::ChannelChangeType::TextOnly)
		pLogo = App.LogoManager.GetChannelLogoImage(*pInfo, CLogoManager::LOGOTYPE_BIG);

	const int RefW = std::min(ClientW, ::MulDiv(ClientH, 16, 9));
	const float Scale = std::clamp(static_cast<float>(RefW) / 1280.0f, 0.65f, 3.20f);
	const int TopMargin = std::max(14, static_cast<int>(26.0f * Scale));
	const int ShadowPad = std::max(8, static_cast<int>(12.0f * Scale));
	const int PadLeft = std::max(16, static_cast<int>(24.0f * Scale));
	const int PadRight = std::max(16, static_cast<int>(22.0f * Scale));
	const int PadY = std::max(10, static_cast<int>(14.0f * Scale));
	const int Gap = std::max(12, static_cast<int>(16.0f * Scale));
	const int LogoBoxW = std::max(42, static_cast<int>(54.0f * Scale));
	const int LogoBoxH = std::max(32, static_cast<int>(42.0f * Scale));

	const bool fLogoOnly = (ChangeType == COSDOptions::ChannelChangeType::LogoOnly && pLogo != nullptr);

	// Split channel number into webOS superscript format ("11" + "-1")
	String MajorNo, MinorNo;
	if (!fLogoOnly && pInfo->GetChannelNo() > 0) {
		TCHAR szNo[32] = {};
		pInfo->FormatChannelNo(szNo, lengthof(szNo));
		const String fullNo = szNo;
		const size_t dotPos = fullNo.find(_T('.'));
		if (dotPos != String::npos) {
			MajorNo = fullNo.substr(0, dotPos);
			MinorNo = TEXT("-") + fullNo.substr(dotPos + 1);
		} else {
			MajorNo = fullNo;
		}
	}

	String ChannelTitle;
	if (!fLogoOnly) {
		if (!IsStringEmpty(pInfo->GetName()))
			ChannelTitle = pInfo->GetName();
		else if (!IsStringEmpty(pszText))
			ChannelTitle = pszText;
	}

	// Program title on line 2 (exact webOS Photo 1 style); if no EPG, show only channel name
	String Subtitle;
	if (!fLogoOnly) {
		LibISDB::EventInfo CurEvent;
		if (!fChanging && App.CoreEngine.GetCurrentEventInfo(&CurEvent, false)
				&& CurEvent.ServiceID == pInfo->GetServiceID()
				&& !CurEvent.EventName.empty()) {
			Subtitle = CurEvent.EventName;
		} else {
			LibISDB::DateTime CurTime;
			if (LibISDB::GetCurrentEPGTime(&CurTime)
					&& App.EPGDatabase.GetEventInfo(
						App.GetEPGServiceInfo(*pInfo),
						CurTime, &CurEvent)
					&& !CurEvent.EventName.empty()) {
				Subtitle = CurEvent.EventName;
			}
		}
	}

	const int MajFontSize   = std::max(26, static_cast<int>(44.0f * Scale));
	const int MinFontSize   = std::max(15, static_cast<int>(25.0f * Scale));
	const int TitleFontSize = std::max(14, static_cast<int>(18.5f * Scale));
	const int SubFontSize   = std::max(13, static_cast<int>(16.5f * Scale));

	LOGFONT lf = *m_pOptions->GetOSDFont();
	lf.lfWidth = 0;

	lf.lfHeight = -TitleFontSize; lf.lfWeight = FW_BOLD;
	Graphics::CFont TitleFont(lf);

	lf.lfHeight = -SubFontSize; lf.lfWeight = FW_BOLD;
	Graphics::CFont SubFont(lf);

	Graphics::CImage MeasureImg;
	if (!MeasureImg.Create(16, 16, 32))
		return false;

	auto MakeSafeFontFamily = [&]() -> std::unique_ptr<Gdiplus::FontFamily> {
		if (lf.lfFaceName[0] != _T('\0')) {
			auto f = std::make_unique<Gdiplus::FontFamily>(lf.lfFaceName);
			if (f->GetLastStatus() == Gdiplus::Ok)
				return f;
		}
		auto f = std::make_unique<Gdiplus::FontFamily>(L"Segoe UI");
		if (f->GetLastStatus() == Gdiplus::Ok)
			return f;
		return std::make_unique<Gdiplus::FontFamily>(L"Arial");
	};
	std::unique_ptr<Gdiplus::FontFamily> pNumFam = MakeSafeFontFamily();
	const Gdiplus::FontFamily *pSafeNumFam =
		(pNumFam && pNumFam->GetLastStatus() == Gdiplus::Ok)
			? pNumFam.get()
			: Gdiplus::FontFamily::GenericSansSerif();

	const int MaxTextW = std::max(ClientW * 34 / 100, static_cast<int>(210.0f * Scale));
	const int DtvExtraW = static_cast<int>(52.0f * Scale);
	int MajW = 0, MinW = 0, TitleW = 0, TitleH = TitleFontSize + 4, SubW = 0, SubH = 0;
	{
		Graphics::CCanvas MC(&MeasureImg);
		const Graphics::TextFlag Flags =
			Graphics::TextFlag::Draw_Antialias | Graphics::TextFlag::Draw_Hinting | Graphics::TextFlag::Format_NoWrap;
		// Use GenericTypographic for razor-tight superscript measurement (no phantom GDI+ side padding!)
		if (Gdiplus::Graphics *pMGfx = MC.GetNativeGraphics()) {
			const Gdiplus::StringFormat *pTypo = Gdiplus::StringFormat::GenericTypographic();
			Gdiplus::Font majF(pSafeNumFam, static_cast<Gdiplus::REAL>(MajFontSize), Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
			Gdiplus::Font minF(pSafeNumFam, static_cast<Gdiplus::REAL>(MinFontSize), Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
			if (!MajorNo.empty()) {
				Gdiplus::RectF r;
				pMGfx->MeasureString(MajorNo.c_str(), -1, &majF, Gdiplus::PointF(0, 0), pTypo, &r);
				MajW = static_cast<int>(std::ceil(r.Width));
			}
			if (!MinorNo.empty()) {
				Gdiplus::RectF r;
				pMGfx->MeasureString(MinorNo.c_str(), -1, &minF, Gdiplus::PointF(0, 0), pTypo, &r);
				MinW = static_cast<int>(std::ceil(r.Width));
			}
		}
		if (!ChannelTitle.empty()) {
			SIZE sz = {MaxTextW, TitleFontSize * 2};
			MC.GetTextSize(ChannelTitle.c_str(), TitleFont, Flags, &sz);
			TitleW = std::min<int>(sz.cx + 2, MaxTextW);
			TitleH = std::max<int>(sz.cy, TitleFontSize + 2);
		}
		if (!Subtitle.empty()) {
			SIZE sz = {MaxTextW, SubFontSize * 2};
			MC.GetTextSize(Subtitle.c_str(), SubFont, Flags, &sz);
			SubW = std::min<int>(sz.cx + 4, MaxTextW);
			SubH = std::max<int>(sz.cy, SubFontSize + 2);
		}
	}

	const int MinGap = (MajW > 0 && MinW > 0) ? std::max(1, static_cast<int>(2.0f * Scale)) : 0;
	const int NumAreaW = (MajW > 0) ? (MajW + MinGap + MinW + std::max(14, static_cast<int>(20.0f * Scale))) : 0;
	const int TextAreaW = fLogoOnly ? 0 : std::clamp(std::max(TitleW + DtvExtraW, SubW), static_cast<int>(150.0f * Scale), MaxTextW + DtvExtraW);
	const int LogoAreaW = (pLogo != nullptr) ? ((fLogoOnly ? 0 : Gap) + LogoBoxW) : 0;
	const int SubGap = !Subtitle.empty() ? std::max(2, static_cast<int>(3.5f * Scale)) : 0;
	const int TextBlockH = fLogoOnly ? 0 : (TitleH + SubGap + SubH);
	const int ContentH = std::max({TextBlockH, fLogoOnly ? 0 : (MajFontSize + 4), (pLogo != nullptr) ? LogoBoxH : 0});

	const int Height = PadY * 2 + ContentH;
	const int Width = std::min(PadLeft + NumAreaW + TextAreaW + LogoAreaW + PadRight, std::max(ClientW - 32, 120));
	const int BmpW = Width + ShadowPad;
	const int BmpH = Height + ShadowPad * 2;
	const RECT rcTab = {0, ShadowPad, Width, ShadowPad + Height};

	Graphics::CImage Image;
	if (!Image.Create(BmpW, BmpH, 32))
		return false;

	{
		Graphics::CCanvas Canvas(&Image);
		Canvas.Clear(0, 0, 0, 0);
		DrawSmart2TabBackground(Canvas.GetNativeGraphics(), rcTab, 10.0f * Scale, Scale);

		int CurX = PadLeft;
		const Graphics::TextFlag SingleFlags =
			Graphics::TextFlag::Draw_Antialias | Graphics::TextFlag::Draw_Hinting |
			Graphics::TextFlag::Format_VertCenter | Graphics::TextFlag::Format_NoWrap |
			Graphics::TextFlag::Format_NoClip;

		// 1. Tight bold superscript channel number ("11-1") via GenericTypographic (zero phantom gap!)
		if (MajW > 0) {
			if (Gdiplus::Graphics *pGfx = Canvas.GetNativeGraphics()) {
				const Gdiplus::TextRenderingHint OldHint = pGfx->GetTextRenderingHint();
				pGfx->SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAliasGridFit);
				const Gdiplus::StringFormat *pTypo = Gdiplus::StringFormat::GenericTypographic();
				Gdiplus::Font majF(pSafeNumFam, static_cast<Gdiplus::REAL>(MajFontSize), Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
				Gdiplus::Font minF(pSafeNumFam, static_cast<Gdiplus::REAL>(MinFontSize), Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
				Gdiplus::SolidBrush numBr(
					fChanging ? Gdiplus::Color(220, 200, 212, 224) : Gdiplus::Color(255, 250, 252, 255));

				const float baseX = static_cast<float>(CurX);
				const float baseY = static_cast<float>(rcTab.top) + (static_cast<float>(Height) - static_cast<float>(MajFontSize)) * 0.5f - 4.0f * Scale;
				pGfx->DrawString(MajorNo.c_str(), -1, &majF, Gdiplus::PointF(baseX, baseY), pTypo, &numBr);
				if (MinW > 0) {
					const float minX = baseX + static_cast<float>(MajW + MinGap);
					const float minY = baseY + 3.0f * Scale;
					pGfx->DrawString(MinorNo.c_str(), -1, &minF, Gdiplus::PointF(minX, minY), pTypo, &numBr);
				}
				pGfx->SetTextRenderingHint(OldHint);
			}
			CurX += NumAreaW;
		}

		// 2. Channel name + tiny "DTV" & authentic A-frame ((A)) antenna icon + Subtitle
		const int BlockY = rcTab.top + (Height - TextBlockH) / 2;
		const int TextRight = Width - PadRight - LogoAreaW;
		if (!ChannelTitle.empty() && CurX < TextRight) {
			const int DrawTitleW = std::min(TitleW, TextRight - CurX);
			const RECT rcTitle = {CurX, BlockY, CurX + DrawTitleW, BlockY + TitleH};
			Graphics::CBrush TitleBrush(
				fChanging ? Graphics::CColor(206, 216, 228, 225) : Graphics::CColor(252, 254, 255, 255));
			Canvas.DrawText(
				ChannelTitle.c_str(), TitleFont, rcTitle, &TitleBrush,
				Graphics::TextFlag::Draw_Antialias | Graphics::TextFlag::Draw_Hinting |
				Graphics::TextFlag::Format_VertCenter | Graphics::TextFlag::Format_NoWrap |
				Graphics::TextFlag::Format_EndEllipsis);

			const int TagX = CurX + DrawTitleW + std::max(7, static_cast<int>(9.0f * Scale));
			if (TagX + static_cast<int>(44.0f * Scale) <= TextRight) {
				LOGFONT lfDtv = *m_pOptions->GetOSDFont();
				lfDtv.lfHeight = -std::max(8, static_cast<int>(9.5f * Scale));
				lfDtv.lfWidth = 0;
				lfDtv.lfWeight = FW_BOLD;
				Graphics::CFont DtvFont(lfDtv);
				SIZE dtvSz = {static_cast<int>(48.0f * Scale), TitleH};
				Canvas.GetTextSize(TEXT("DTV"), DtvFont, SingleFlags, &dtvSz);
				const int DtvW = std::max<int>(dtvSz.cx + static_cast<int>(2.0f * Scale), static_cast<int>(22.0f * Scale));
				const RECT rcDtv = {TagX, BlockY, TagX + DtvW, BlockY + TitleH};
				Graphics::CBrush DtvBrush(Graphics::CColor(220, 228, 238, 230));
				Canvas.DrawText(TEXT("DTV"), DtvFont, rcDtv, &DtvBrush, SingleFlags);

				if (Gdiplus::Graphics *pGfx = Canvas.GetNativeGraphics()) {
					const Gdiplus::SmoothingMode OldM = pGfx->GetSmoothingMode();
					pGfx->SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
					const float ax = static_cast<float>(TagX + DtvW) + 8.0f * Scale;
					const float ay = static_cast<float>(BlockY) + static_cast<float>(TitleH) * 0.52f;
					const Gdiplus::Pen ap(Gdiplus::Color(230, 232, 238, 246), std::max(1.0f, 1.15f * Scale));
					const Gdiplus::Pen wp(Gdiplus::Color(200, 224, 232, 242), std::max(0.9f, 1.0f * Scale));
					pGfx->DrawLine(&ap, ax, ay - 3.5f * Scale, ax - 2.6f * Scale, ay + 4.5f * Scale);
					pGfx->DrawLine(&ap, ax, ay - 3.5f * Scale, ax + 2.6f * Scale, ay + 4.5f * Scale);
					pGfx->DrawLine(&ap, ax - 1.6f * Scale, ay + 1.5f * Scale, ax + 1.6f * Scale, ay + 1.5f * Scale);
					const float ty = ay - 3.5f * Scale;
					pGfx->DrawArc(&wp, ax - 3.6f * Scale, ty - 3.2f * Scale, 7.2f * Scale, 6.4f * Scale, 135.0f, 90.0f);
					pGfx->DrawArc(&wp, ax - 3.6f * Scale, ty - 3.2f * Scale, 7.2f * Scale, 6.4f * Scale, 315.0f, 90.0f);
					pGfx->DrawArc(&wp, ax - 6.0f * Scale, ty - 5.2f * Scale, 12.0f * Scale, 10.4f * Scale, 140.0f, 80.0f);
					pGfx->DrawArc(&wp, ax - 6.0f * Scale, ty - 5.2f * Scale, 12.0f * Scale, 10.4f * Scale, 320.0f, 80.0f);
					pGfx->SetSmoothingMode(OldM);
				}
			}
		}

		if (!Subtitle.empty() && CurX < TextRight) {
			const RECT rcSub = {CurX, BlockY + TitleH + SubGap, TextRight, BlockY + TextBlockH};
			Graphics::CBrush SubBrush(Graphics::CColor(240, 246, 252, 248));
			Canvas.DrawText(
				Subtitle.c_str(), SubFont, rcSub, &SubBrush,
				Graphics::TextFlag::Draw_Antialias | Graphics::TextFlag::Draw_Hinting |
				Graphics::TextFlag::Format_VertCenter | Graphics::TextFlag::Format_NoWrap |
				Graphics::TextFlag::Format_EndEllipsis);
		}

		// 3. Optional frameless rounded logo on right side of tab
		if (pLogo != nullptr) {
			const int LogoX = Width - PadRight - LogoBoxW;
			const int LogoY = rcTab.top + (Height - LogoBoxH) / 2;
			const RECT rcBox = {LogoX, LogoY, LogoX + LogoBoxW, LogoY + LogoBoxH};
			DrawLogoInRoundedBox(Canvas, pLogo, rcBox, 7.0f * Scale, fChanging, false);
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
		ClientInfo.ClientRect.left,
		ClientInfo.ClientRect.top + TopMargin - ShadowPad,
		BmpW, BmpH);
	return m_OSD.Show(m_pOptions->GetFadeTime(), false);
}


bool COSDManager::ShowSmart2VolumeOSD(int Volume, bool fMute, const OSDClientInfo &ClientInfo)
{
	const int ClientW = ClientInfo.ClientRect.right - ClientInfo.ClientRect.left;
	const int ClientH = ClientInfo.ClientRect.bottom - ClientInfo.ClientRect.top;
	if (ClientW <= 0 || ClientH <= 0)
		return false;

	const int ClampedVol = std::clamp(Volume, 0, 100);
	const int RefW = std::min(ClientW, ::MulDiv(ClientH, 16, 9));
	const float Scale = std::clamp(static_cast<float>(RefW) / 1280.0f, 0.65f, 3.20f);
	const int MarginX = std::max(18, static_cast<int>(30.0f * Scale));

	// ==================== MUTED STATE: Iconic LG webOS translucent dark circle with white slashed speaker ====================
	if (fMute) {
		const int CircleD = std::max(54, static_cast<int>(76.0f * Scale));
		const int Pad = std::max(8, static_cast<int>(12.0f * Scale));
		const int BmpSize = CircleD + Pad * 2;

		Graphics::CImage Image;
		if (!Image.Create(BmpSize, BmpSize, 32))
			return false;

		{
			Graphics::CCanvas Canvas(&Image);
			Canvas.Clear(0, 0, 0, 0);
			if (Gdiplus::Graphics *pGfx = Canvas.GetNativeGraphics()) {
				const Gdiplus::SmoothingMode OldM = pGfx->GetSmoothingMode();
				pGfx->SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);

				Gdiplus::SolidBrush circleBrush(Gdiplus::Color(178, 28, 36, 46));
				pGfx->FillEllipse(&circleBrush, Pad, Pad, CircleD, CircleD);

				const float iconSz = static_cast<float>(CircleD) * 0.48f;
				const float ix = static_cast<float>(Pad) + (static_cast<float>(CircleD) - iconSz) * 0.5f;
				const float iy = static_cast<float>(Pad) + (static_cast<float>(CircleD) - iconSz) * 0.5f;
				DrawSmart2OutlinedSpeaker(pGfx, ix, iy, iconSz, 0, true, Scale);

				pGfx->SetSmoothingMode(OldM);
			}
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
			ClientInfo.ClientRect.right - MarginX - CircleD - Pad,
			ClientInfo.ClientRect.top + (ClientH - CircleD) / 2 - Pad,
			BmpSize, BmpSize);
		return m_VolumeOSD.Show(m_pOptions->GetFadeTime(), false);
	}

	// ==================== ACTIVE VOLUME: Floating minimalist webOS right-side slim bar + outlined icon & number ====================
	const int BarW = std::max(7, static_cast<int>(9.0f * Scale));
	const int BarH = std::min(std::max(170, static_cast<int>(218.0f * Scale)), std::max(130, ClientH - 90));
	const int SignSpace = std::max(18, static_cast<int>(24.0f * Scale));
	const int Pad = std::max(10, static_cast<int>(14.0f * Scale));
	const int IconSz = std::max(20, static_cast<int>(26.0f * Scale));
	const int NumFontSize = std::max(22, static_cast<int>(36.0f * Scale));
	const int NumAreaW = std::max(54, static_cast<int>(76.0f * Scale));
	const int GapIconNum = std::max(6, static_cast<int>(8.0f * Scale));
	const int GapNumBar = std::max(12, static_cast<int>(18.0f * Scale));

	const int BmpW = Pad + IconSz + GapIconNum + NumAreaW + GapNumBar + BarW + Pad;
	const int BmpH = Pad + SignSpace + BarH + SignSpace + Pad;
	const int BarX = BmpW - Pad - BarW;
	const int BarY = Pad + SignSpace;

	Graphics::CImage Image;
	if (!Image.Create(BmpW, BmpH, 32))
		return false;

	{
		Graphics::CCanvas Canvas(&Image);
		Canvas.Clear(0, 0, 0, 0);

		if (Gdiplus::Graphics *pGfx = Canvas.GetNativeGraphics()) {
			const Gdiplus::SmoothingMode OldM = pGfx->GetSmoothingMode();
			pGfx->SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);

			const float bx = static_cast<float>(BarX);
			const float by = static_cast<float>(BarY);
			const float bw = static_cast<float>(BarW);
			const float bh = static_cast<float>(BarH);
			const float br = bw * 0.5f;

			// 1. Floating '+' above and '-' below the vertical bar (white with crisp dark outline)
			const float signCx = bx + bw * 0.5f;
			const float plusCy = by - static_cast<float>(SignSpace) * 0.52f;
			const float minusCy = by + bh + static_cast<float>(SignSpace) * 0.52f;
			const float arm = std::max(4.5f, 5.5f * Scale);
			auto DrawSign = [&](bool fPlus, float cy) {
				Gdiplus::Pen dPen(Gdiplus::Color(185, 22, 28, 36), std::max(3.2f, 3.6f * Scale));
				Gdiplus::Pen wPen(Gdiplus::Color(250, 248, 252, 255), std::max(1.4f, 1.6f * Scale));
				dPen.SetStartCap(Gdiplus::LineCapRound); dPen.SetEndCap(Gdiplus::LineCapRound);
				wPen.SetStartCap(Gdiplus::LineCapRound); wPen.SetEndCap(Gdiplus::LineCapRound);
				pGfx->DrawLine(&dPen, signCx - arm, cy, signCx + arm, cy);
				if (fPlus) pGfx->DrawLine(&dPen, signCx, cy - arm, signCx, cy + arm);
				pGfx->DrawLine(&wPen, signCx - arm, cy, signCx + arm, cy);
				if (fPlus) pGfx->DrawLine(&wPen, signCx, cy - arm, signCx, cy + arm);
			};
			DrawSign(true, plusCy);
			DrawSign(false, minusCy);

			// 2. Slim vertical dark track with crisp rim + soft shadow
			Gdiplus::GraphicsPath trackPath;
			BuildPillPath(&trackPath, bx, by, bw, bh, br);
			{
				Gdiplus::GraphicsPath shPath;
				BuildPillPath(&shPath, bx - 1.5f * Scale, by - 1.0f * Scale, bw + 3.0f * Scale, bh + 3.0f * Scale, br + 1.5f * Scale);
				Gdiplus::SolidBrush shBrush(Gdiplus::Color(65, 0, 0, 0));
				pGfx->FillPath(&shBrush, &shPath);
			}
			Gdiplus::SolidBrush blackTrack(Gdiplus::Color(232, 14, 16, 20));
			pGfx->FillPath(&blackTrack, &trackPath);

			// 3. Pure crisp white fill rising smoothly from the bottom
			if (ClampedVol > 0) {
				const Gdiplus::GraphicsState st = pGfx->Save();
				pGfx->SetClip(&trackPath, Gdiplus::CombineModeIntersect);
				const float fillH = bh * (static_cast<float>(ClampedVol) / 100.0f);
				Gdiplus::SolidBrush whiteFill(Gdiplus::Color(250, 246, 249, 252));
				pGfx->FillRectangle(&whiteFill, bx - 1.0f, by + bh - fillH, bw + 2.0f, fillH + 2.0f);
				pGfx->Restore(st);
			}

			// Crisp light outer rim around the slim vertical track
			Gdiplus::Pen trackRim(Gdiplus::Color(175, 215, 222, 232), std::max(1.0f, 1.15f * Scale));
			pGfx->DrawPath(&trackRim, &trackPath);

			// 4. Outlined speaker icon centered vertically to the left of the number
			const float iconX = static_cast<float>(Pad);
			const float iconY = static_cast<float>(BmpH - IconSz) * 0.5f;
			DrawSmart2OutlinedSpeaker(pGfx, iconX, iconY, static_cast<float>(IconSz), ClampedVol, false, Scale);

			pGfx->SetSmoothingMode(OldM);
		}

		// 5. Large crisp white floating volume number with refined dark outline (exact webOS Photo 3 look!)
		TCHAR szNum[16];
		StringFormat(szNum, TEXT("{}"), ClampedVol);
		LOGFONT lf = *m_pOptions->GetOSDFont();
		lf.lfHeight = -NumFontSize;
		lf.lfWidth = 0;
		lf.lfWeight = FW_BOLD;
		Graphics::CFont NumFont(lf);

		const RECT rcNum = {
			Pad + IconSz + GapIconNum,
			0,
			Pad + IconSz + GapIconNum + NumAreaW,
			BmpH
		};
		Graphics::CBrush WhiteBrush(Graphics::CColor(252, 254, 255, 255));
		Canvas.DrawOutlineText(
			szNum, NumFont, rcNum, &WhiteBrush,
			Graphics::CColor(24, 30, 38, 200), std::max(1.6f, 1.9f * Scale),
			Graphics::TextFlag::Draw_Antialias | Graphics::TextFlag::Draw_Hinting |
			Graphics::TextFlag::Format_HorzCenter | Graphics::TextFlag::Format_VertCenter |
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
		ClientInfo.ClientRect.right - MarginX - BmpW + Pad,
		ClientInfo.ClientRect.top + (ClientH - BmpH) / 2,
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
