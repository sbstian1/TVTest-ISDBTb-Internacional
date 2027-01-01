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
#include "EventInfoOSD.h"
#include "AppMain.h"
#include "EpgUtil.h"
#include "Graphics.h"
#include "Common/DebugDef.h"


namespace TVTest
{

namespace
{


Graphics::CColor GraphicsColorFromThemeColor(const Theme::ThemeColor &Color)
{
	return Graphics::CColor(Color.Red, Color.Green, Color.Blue, Color.Alpha);
}


}




bool CEventInfoOSD::Show(HWND hwndParent, DWORD Time)
{
	if (!m_OSD.Create(hwndParent, true))
		return false;

	int Width, Height;
	GetPosition(nullptr, nullptr, &Width, &Height);

	if (!CreateBitmap(Width, Height)) {
		m_OSD.Destroy();
		return false;
	}

	m_OSD.SetImage(
		m_Bitmap.GetHandle(),
		CPseudoOSD::ImageEffect::None,
		CPseudoOSD::ImageFlag::DirectSource);

	return m_OSD.Show(Time);
}


bool CEventInfoOSD::Hide()
{
	m_OSD.Destroy();
	m_OSD.SetImage(nullptr);
	m_Bitmap.Destroy();
	return true;
}


bool CEventInfoOSD::IsVisible() const
{
	return m_OSD.IsVisible();
}


bool CEventInfoOSD::IsCreated() const
{
	return m_OSD.IsCreated();
}


bool CEventInfoOSD::Update()
{
	if (m_OSD.IsCreated()) {
		int Width, Height;
		m_OSD.GetPosition(nullptr, nullptr, &Width, &Height);
		if (!CreateBitmap(Width, Height)) {
			m_OSD.SetImage(nullptr);
			return false;
		}
		m_OSD.SetImage(
			m_Bitmap.GetHandle(),
			CPseudoOSD::ImageEffect::None,
			CPseudoOSD::ImageFlag::DirectSource);
		m_OSD.Update();
	}

	return true;
}


bool CEventInfoOSD::SetEventInfo(const LibISDB::EventInfo *pEventInfo)
{
	if (pEventInfo == nullptr)
		return false;

	m_EventInfo = *pEventInfo;

	return true;
}


bool CEventInfoOSD::SetPosition(int Left, int Top, int Width, int Height)
{
	if (m_OSD.IsCreated()) {
		int OldWidth, OldHeight;
		m_OSD.GetPosition(nullptr, nullptr, &OldWidth, &OldHeight);
		if (Width != OldWidth || Height != OldHeight) {
			if (CreateBitmap(Width, Height)) {
				m_OSD.SetImage(
					m_Bitmap.GetHandle(),
					CPseudoOSD::ImageEffect::None,
					CPseudoOSD::ImageFlag::DirectSource);
			} else {
				m_OSD.SetImage(nullptr);
			}
		}
	}

	return m_OSD.SetPosition(Left, Top, Width, Height);
}


void CEventInfoOSD::GetPosition(int *pLeft, int *pTop, int *pWidth, int *pHeight) const
{
	m_OSD.GetPosition(pLeft, pTop, pWidth, pHeight);
}


bool CEventInfoOSD::AdjustPosition(RECT *pRect) const
{
	const int Width = pRect->right - pRect->left;
	const int Height = pRect->bottom - pRect->top;

	if (m_fModernStyle) {
		if (Width <= 0 || Height <= 0)
			return false;
		const int RefW = std::min(Width, ::MulDiv(Height, 16, 9));
		const float Scale = std::clamp(static_cast<float>(RefW) / 1280.0f, 0.65f, 3.20f);
		const int Margin = std::max(12, static_cast<int>(24.0f * Scale));
		const int ShadowPad = std::max(8, static_cast<int>(12.0f * Scale));
		const int ShadowOffY = std::max(2, static_cast<int>(4.0f * Scale));
		const int BaseW = m_fSmart2Style ? 860 : (m_fSmartStyle ? 680 : 540);
		const int BaseH = m_fSmart2Style ? 186 : (m_fSmartStyle ? 158 : 142);
		const int CardW = std::clamp(static_cast<int>(BaseW * Scale), 300, std::max(Width - Margin * 2, 300));
		const int CardH = std::clamp(static_cast<int>(BaseH * Scale), 104, std::max(Height * 38 / 100, 104));
		const int CardLeft = pRect->left + (Width - CardW) / 2;
		const int CardBottom = pRect->bottom - Margin;
		const int CardTop = CardBottom - CardH;
		pRect->left = CardLeft - ShadowPad;
		pRect->right = CardLeft + CardW + ShadowPad;
		pRect->top = CardTop - ShadowPad;
		pRect->bottom = CardBottom + ShadowPad + ShadowOffY;
		return pRect->left < pRect->right && pRect->top < pRect->bottom;
	}

	pRect->left += ::MulDiv(Width, m_Style.Margin.Left, 100);
	pRect->top += ::MulDiv(Height, m_Style.Margin.Top, 100);
	pRect->right -= ::MulDiv(Width, m_Style.Margin.Right, 100);
	pRect->bottom -= ::MulDiv(Height, m_Style.Margin.Bottom, 100);

	return pRect->left < pRect->right && pRect->top < pRect->bottom;
}


void CEventInfoOSD::SetColorScheme(const ColorScheme &Colors)
{
	m_ColorScheme = Colors;
}


void CEventInfoOSD::SetFont(const LOGFONT &Font)
{
	m_Font = Font;
}


void CEventInfoOSD::SetTitleFont(const LOGFONT &Font)
{
	m_TitleFont = Font;
}


void CEventInfoOSD::OnParentMove()
{
	m_OSD.OnParentMove();
}


void CEventInfoOSD::SetStyle(const Style::CStyleManager *pStyleManager)
{
	m_Style = {};

	pStyleManager->Get(TEXT("event-osd.margin"), &m_Style.Margin);
	pStyleManager->Get(TEXT("event-osd.padding"), &m_Style.Padding);
	Style::IntValue Value;
	if (pStyleManager->Get(TEXT("event-osd.text-size-ratio"), &Value) && Value.Value > 0)
		m_Style.TextSizeRatio = Value;
	pStyleManager->Get(TEXT("event-osd.text-size-min"), &m_Style.TextSizeMin);
	pStyleManager->Get(TEXT("event-osd.text-size-max"), &m_Style.TextSizeMax);
	pStyleManager->Get(TEXT("event-osd.text-outline"), &m_Style.TextOutline);
	pStyleManager->Get(TEXT("event-osd.use-hinting"), &m_Style.fUseHinting);
	pStyleManager->Get(TEXT("event-osd.use-path"), &m_Style.fUsePath);
	pStyleManager->Get(TEXT("event-osd.logo.show"), &m_Style.fShowLogo);
}


void CEventInfoOSD::NormalizeStyle(
	const Style::CStyleManager *pStyleManager,
	const Style::CStyleScaling *pStyleScaling)
{
	pStyleScaling->ToPixels(&m_Style.Padding);
	pStyleScaling->ToPixels(&m_Style.TextSizeMin);
	pStyleScaling->ToPixels(&m_Style.TextSizeMax);
}


bool CEventInfoOSD::CreateBitmap(int Width, int Height)
{
	Graphics::CImage Image;
	if (!Image.Create(Width, Height, 32))
		return false;

	{
		Graphics::CCanvas Canvas(&Image);

		Draw(Canvas, {0, 0, Width, Height});
	}

	HBITMAP hbm = Image.CreateBitmap();
	if (hbm == nullptr)
		return false;

	m_Bitmap.Attach(hbm);

	return true;
}


void CEventInfoOSD::Draw(Graphics::CCanvas &Canvas, const RECT &Rect) const
{
	if (m_fModernStyle) {
		if (m_fSmart2Style)
			DrawSmart2(Canvas, Rect);
		else if (m_fSmartStyle)
			DrawSmart(Canvas, Rect);
		else
			DrawModern(Canvas, Rect);
		return;
	}

	Canvas.Clear(m_ColorScheme.Back.Red, m_ColorScheme.Back.Green, m_ColorScheme.Back.Blue, m_ColorScheme.Back.Alpha);

	RECT ContentRect = Rect;
	Style::Subtract(&ContentRect, m_Style.Padding);
	if (ContentRect.left >= ContentRect.right || ContentRect.top >= ContentRect.bottom)
		return;

	String Text;

	{
		TCHAR EventTimeText[EpgUtil::MAX_EVENT_TIME_LENGTH];
		if (EpgUtil::FormatEventTime(
					m_EventInfo, EventTimeText, lengthof(EventTimeText),
					EpgUtil::FormatEventTimeFlag::UndecidedText) > 0) {
			Text += EventTimeText;
			Text += _T(' ');
		}
	}
	Text += m_EventInfo.EventName;

	const int FontSize = std::clamp<int>(
		(ContentRect.right - ContentRect.left) / m_Style.TextSizeRatio,
		m_Style.TextSizeMin, m_Style.TextSizeMax);
	LOGFONT lf = m_TitleFont;
	lf.lfHeight = -FontSize;
	lf.lfWidth = 0;
	const LOGFONT lfTitle = lf;
	Graphics::CFont Font(lf);

	const float OutlineWidth = static_cast<float>(m_Style.TextOutline.Value * FontSize) / 100.0f;

	Graphics::TextFlag TextFlags = Graphics::TextFlag::Draw_Antialias;
	if (m_Style.fUseHinting)
		TextFlags |= Graphics::TextFlag::Draw_Hinting;
	if (m_Style.fUsePath)
		TextFlags |= Graphics::TextFlag::Draw_Path;
	const Graphics::TextFlag DrawTextFlags = TextFlags | Graphics::TextFlag::Format_EndEllipsis | Graphics::TextFlag::Format_ClipLastLine;

	RECT TitleRect = ContentRect;

	if (m_Style.fShowLogo) {
		const int LogoHeight = FontSize;
		const int LogoWidth = ::MulDiv(LogoHeight, 16, 9);
		const Graphics::CImage *pImage = nullptr;
		const CChannelInfo *pCurCh = GetAppClass().ChannelManager.GetCurrentChannelInfo();
		if (pCurCh != nullptr
				&& pCurCh->GetNetworkID() == m_EventInfo.NetworkID
				&& pCurCh->GetServiceID() == m_EventInfo.ServiceID) {
			pImage = GetAppClass().LogoManager.GetChannelLogoImage(*pCurCh, CLogoManager::LOGOTYPE_BIG);
		}
		if (pImage == nullptr) {
			pImage = GetAppClass().LogoManager.GetAssociatedLogoImage(
				m_EventInfo.NetworkID, m_EventInfo.ServiceID, CLogoManager::LOGOTYPE_BIG);
		}
		if (pImage != nullptr) {
			Canvas.DrawImage(
				TitleRect.left,
				TitleRect.top + std::max((static_cast<int>(Canvas.GetLineSpacing(Font)) - LogoHeight) / 2, 0),
				LogoWidth, LogoHeight,
				pImage, 0, 0, pImage->GetWidth(), pImage->GetHeight());
			TitleRect.left += LogoWidth + FontSize / 4;
		}
	}

	// ISDB-Tb Parental Rating badge (ABNT NBR 15603-2) / ARIB JPN fallback
	if (m_EventInfo.ParentalRating != 0) {
		const bool fIsJapan = (m_EventInfo.ParentalRatingCountryCode == 0x4A504E);
		TCHAR szRatingBuf[8] = {};
		LPCTSTR pszRatingText = nullptr;
		Graphics::CColor BackColor(0, 0, 0, 0);
		Graphics::CColor TextColor(255, 255, 255, 255);
		bool fDarkBorder = false;
		if (fIsJapan) {
			if (m_EventInfo.ParentalRating >= 0x01 && m_EventInfo.ParentalRating <= 0x0F) {
				const int Age = static_cast<int>(m_EventInfo.ParentalRating) + 3;
				StringFormat(szRatingBuf, TEXT("{}+"), Age);
				pszRatingText = szRatingBuf;
				BackColor = (Age >= 18) ? Graphics::CColor(20, 20, 20, 240)
					: (Age >= 15) ? Graphics::CColor(237, 28, 36, 240)
					: (Age >= 12) ? Graphics::CColor(247, 148, 29, 240)
					: Graphics::CColor(0, 174, 239, 240);
				fDarkBorder = (Age >= 18);
			}
		} else {
			const uint8_t AgeCode = m_EventInfo.ParentalRating & 0x0F;
			switch (AgeCode) {
			case 0x01: pszRatingText = TEXT("L");  BackColor = Graphics::CColor(0, 166, 81, 240);   break;
			case 0x02: pszRatingText = TEXT("10"); BackColor = Graphics::CColor(0, 174, 239, 240);  break;
			case 0x03: pszRatingText = TEXT("12"); BackColor = Graphics::CColor(255, 210, 0, 240);  TextColor = Graphics::CColor(20, 20, 20, 255); break;
			case 0x04: pszRatingText = TEXT("14"); BackColor = Graphics::CColor(247, 148, 29, 240); break;
			case 0x05: pszRatingText = TEXT("16"); BackColor = Graphics::CColor(237, 28, 36, 240);  break;
			case 0x06: pszRatingText = TEXT("18"); BackColor = Graphics::CColor(20, 20, 20, 240);   fDarkBorder = true; break;
			}
		}
		if (pszRatingText != nullptr) {
			const int BadgeH = std::max(FontSize, 18);
			LOGFONT lfBadge = m_TitleFont;
			lfBadge.lfHeight = -std::max(BadgeH * 65 / 100, 10);
			lfBadge.lfWidth = 0;
			lfBadge.lfWeight = FW_BOLD;
			Graphics::CFont BadgeFont(lfBadge);

			SIZE RatingSize = {BadgeH * 3, BadgeH};
			Canvas.GetTextSize(
				pszRatingText, BadgeFont,
				Graphics::TextFlag::Draw_Antialias | Graphics::TextFlag::Format_NoWrap,
				&RatingSize);
			const int BadgeW = std::max(BadgeH, static_cast<int>(RatingSize.cx) + std::max(BadgeH / 3, 8));
			const int BadgeY = TitleRect.top + std::max((static_cast<int>(Canvas.GetLineSpacing(Font)) - BadgeH) / 2, 0);
			const RECT BadgeRect = {TitleRect.left, BadgeY, TitleRect.left + BadgeW, BadgeY + BadgeH};

			if (fDarkBorder) {
				const RECT BorderRect = {BadgeRect.left - 1, BadgeRect.top - 1, BadgeRect.right + 1, BadgeRect.bottom + 1};
				Graphics::CBrush BorderBrush(Graphics::CColor(255, 255, 255, 110));
				Canvas.FillRect(&BorderBrush, BorderRect);
			}
			Graphics::CBrush BadgeBrush(BackColor);
			Canvas.FillRect(&BadgeBrush, BadgeRect);

			Graphics::CBrush BadgeTextBrush(TextColor);
			Canvas.DrawText(
				pszRatingText, BadgeFont, BadgeRect, &BadgeTextBrush,
				Graphics::TextFlag::Draw_Antialias | Graphics::TextFlag::Format_HorzCenter | Graphics::TextFlag::Format_VertCenter | Graphics::TextFlag::Format_NoWrap | Graphics::TextFlag::Format_NoClip);

			TitleRect.left += BadgeW + std::max(FontSize / 3, 6);
		}
	}

	Graphics::CBrush Brush(GraphicsColorFromThemeColor(m_ColorScheme.Title));
	if (TitleRect.left < TitleRect.right) {
		SIZE TitleSize = {TitleRect.right - TitleRect.left, TitleRect.bottom - TitleRect.top};
		if (OutlineWidth > 0.0f)
			Canvas.GetOutlineTextSize(Text.c_str(), Font, OutlineWidth, TextFlags, &TitleSize);
		else
			Canvas.GetTextSize(Text.c_str(), Font, TextFlags, &TitleSize);

		// ぴったりのサイズで指定すると最後の行が表示されないことがある
		//TitleRect.bottom = TitleRect.top + TitleSize.cy;
		if (OutlineWidth > 0.0f) {
			Canvas.DrawOutlineText(
				Text.c_str(), Font, TitleRect, &Brush,
				GraphicsColorFromThemeColor(m_ColorScheme.TitleOutline), OutlineWidth,
				DrawTextFlags);
		} else {
			Canvas.DrawText(Text.c_str(), Font, TitleRect, &Brush, DrawTextFlags);
		}
		TitleRect.bottom = TitleRect.top + TitleSize.cy;
	} else {
		TitleRect.bottom = TitleRect.top + FontSize;
	}

	// Signal / Metadata badges row (HD/SD, Audio, ISDB-Tb Genre)
	if (ContentRect.bottom > TitleRect.bottom + FontSize) {
		struct BadgeItem {
			String Label;
			Graphics::CColor Color;
		};
		std::vector<BadgeItem> Badges;

		if (!m_EventInfo.VideoList.empty()) {
			const EpgUtil::VideoType Video = EpgUtil::GetVideoType(m_EventInfo.VideoList[0].ComponentType);
			if (Video == EpgUtil::VideoType::HD)
				Badges.push_back({TEXT("HD"), Graphics::CColor(0, 120, 215, 220)});
			else if (Video == EpgUtil::VideoType::SD)
				Badges.push_back({TEXT("SD"), Graphics::CColor(95, 95, 95, 220)});
		}

		const auto &LangMgr = GetAppClass().LanguageManager;
		if (!m_EventInfo.AudioList.empty()) {
			const LibISDB::EventInfo::AudioInfo *pMainAudio = m_EventInfo.GetMainAudioInfo();
			const uint8_t AudioType = pMainAudio->ComponentType;
			if (LibISDB::IsAudioComponentType5_1ch(AudioType))
				Badges.push_back({TEXT("5.1ch"), Graphics::CColor(136, 70, 200, 220)});
			else if (LibISDB::IsAudioComponentTypeStereo(AudioType))
				Badges.push_back({LangMgr.Translate(TEXT("Estéreo")), Graphics::CColor(65, 85, 110, 220)});
			else if (LibISDB::IsAudioComponentTypeMono(AudioType))
				Badges.push_back({LangMgr.Translate(TEXT("Mono")), Graphics::CColor(65, 85, 110, 220)});
			else if (LibISDB::IsAudioComponentTypeDualMono(AudioType))
				Badges.push_back({LangMgr.Translate(TEXT("Dual")), Graphics::CColor(65, 85, 110, 220)});
		}

		int Genre1 = -1;
		if (EpgUtil::GetEventGenre(m_EventInfo, &Genre1)) {
			CEpgGenre EpgGenre;
			LPCTSTR pszGenre = EpgGenre.GetText(Genre1, -1);
			if (pszGenre != nullptr)
				Badges.push_back({pszGenre, Graphics::CColor(55, 70, 90, 210)});
		}

		// ISDB-Tb Parental Rating content descriptors (ABNT NBR 15603-2 Table 33 upper nibble; not used in JPN)
		// bit 4 (0x01) = Drugs, bit 5 (0x02) = Violence, bit 6 (0x04) = Sex
		if (m_EventInfo.ParentalRating != 0 && m_EventInfo.ParentalRatingCountryCode != 0x4A504E) {
			const uint8_t ContentFlags = m_EventInfo.ParentalRating >> 4;
			if (ContentFlags & 0x02)
				Badges.push_back({LangMgr.Translate(TEXT("Violencia")), Graphics::CColor(175, 45, 45, 220)});
			if (ContentFlags & 0x04)
				Badges.push_back({LangMgr.Translate(TEXT("Sexo")), Graphics::CColor(160, 45, 110, 220)});
			if (ContentFlags & 0x01)
				Badges.push_back({LangMgr.Translate(TEXT("Drogas")), Graphics::CColor(170, 95, 25, 220)});
		}

		if (!Badges.empty()) {
			const int MetaFontSize = std::max(FontSize * 65 / 100, 10);
			LOGFONT lfMeta = m_Font;
			lfMeta.lfHeight = -MetaFontSize;
			lfMeta.lfWidth = 0;
			lfMeta.lfWeight = FW_SEMIBOLD;
			Graphics::CFont MetaFont(lfMeta);
			Graphics::CBrush MetaTextBrush(Graphics::CColor(255, 255, 255, 255));

			const int BadgeH = MetaFontSize + 6;
			const int PadX = std::max(MetaFontSize / 2, 6);
			const int GapX = std::max(MetaFontSize / 3, 4);
			int CurX = ContentRect.left;
			const int CurY = TitleRect.bottom + std::max(FontSize / 6, 3);

			for (const auto &Badge : Badges) {
				SIZE sz = {ContentRect.right - CurX, BadgeH};
				if (sz.cx <= PadX * 2)
					break;
				Canvas.GetTextSize(Badge.Label.c_str(), MetaFont, Graphics::TextFlag::Draw_Antialias | Graphics::TextFlag::Format_NoWrap, &sz);
				const int BadgeW = std::min<int>(sz.cx + PadX * 2, ContentRect.right - CurX);
				if (BadgeW <= PadX)
					break;
				const RECT brc = {CurX, CurY, CurX + BadgeW, CurY + BadgeH};
				Graphics::CBrush bBrush(Badge.Color);
				Canvas.FillRect(&bBrush, brc);
				Canvas.DrawText(
					Badge.Label.c_str(), MetaFont, brc, &MetaTextBrush,
					Graphics::TextFlag::Draw_Antialias | Graphics::TextFlag::Format_HorzCenter | Graphics::TextFlag::Format_VertCenter | Graphics::TextFlag::Format_NoWrap | Graphics::TextFlag::Format_EndEllipsis);
				CurX += BadgeW + GapX;
			}

			TitleRect.bottom = CurY + BadgeH + std::max(FontSize / 6, 3);
		}
	}

	// Program progress bar
	if (m_EventInfo.StartTime.IsValid() && m_EventInfo.Duration > 0
			&& ContentRect.bottom > TitleRect.bottom + 8) {
		LibISDB::DateTime CurTime;
		if (LibISDB::GetCurrentEPGTime(&CurTime)) {
			const long long Elapsed = CurTime.DiffSeconds(m_EventInfo.StartTime);
			if (Elapsed >= 0 && Elapsed <= static_cast<long long>(m_EventInfo.Duration)) {
				const int BarH = std::clamp(FontSize / 5, 4, 8);
				const int BarY = TitleRect.bottom + 2;
				const RECT TrackRect = {ContentRect.left, BarY, ContentRect.right, BarY + BarH};
				Graphics::CBrush TrackBrush(Graphics::CColor(255, 255, 255, 64));
				Canvas.FillRect(&TrackBrush, TrackRect);

				const int FillW = static_cast<int>(
					(static_cast<long long>(TrackRect.right - TrackRect.left) * Elapsed) / m_EventInfo.Duration);
				if (FillW > 0) {
					const RECT FillRect = {TrackRect.left, BarY, TrackRect.left + FillW, BarY + BarH};
					Graphics::CBrush FillBrush(Graphics::CColor(0, 180, 255, 235));
					Canvas.FillRect(&FillBrush, FillRect);
				}

				TitleRect.bottom = BarY + BarH + std::max(FontSize / 4, 4);
			}
		}
	}

	if (ContentRect.bottom > TitleRect.bottom) {
		Text = m_EventInfo.EventText;
		StringUtility::Trim(Text, TEXT(" \t\r\n"));

		if (!m_EventInfo.ExtendedText.empty()) {
			LibISDB::EventInfo::ExtendedTextInfoList TextList = m_EventInfo.ExtendedText;
			String ExtendedText;

			// 「番組内容」 / Sinopsis / Descripción / Sinopse を優先して表示する
			for (auto it = TextList.begin(); it != TextList.end();) {
				LPCTSTR pszDesc = it->Description.c_str();
				if (it->Description.find(TEXT("内容")) != String::npos
						|| it->Description.find(TEXT("概要")) != String::npos
						|| ::StrStrI(pszDesc, TEXT("Sinopsis")) != nullptr
						|| ::StrStrI(pszDesc, TEXT("Sinopse")) != nullptr
						|| ::StrStrI(pszDesc, TEXT("Descripción")) != nullptr
						|| ::StrStrI(pszDesc, TEXT("Descripcion")) != nullptr
						|| ::StrStrI(pszDesc, TEXT("Descrição")) != nullptr
						|| ::StrStrI(pszDesc, TEXT("Descricao")) != nullptr
						|| ::StrStrI(pszDesc, TEXT("Resumen")) != nullptr
						|| ::StrStrI(pszDesc, TEXT("Resumo")) != nullptr) {
					StringUtility::Trim(it->Text, TEXT(" \t\r\n"));
					if (!it->Text.empty()) {
						ExtendedText += it->Text;
						ExtendedText += TEXT("\r\n");
					}
					it = TextList.erase(it);
				} else {
					++it;
				}
			}

			for (auto it = TextList.begin(); it != TextList.end(); ++it) {
				StringUtility::TrimEnd(it->Text, TEXT(" \t\r\n"));
				if (!it->Text.empty()) {
					if (!it->Description.empty()) {
						ExtendedText += it->Description;
						ExtendedText += TEXT("\r\n");
					}
					ExtendedText += it->Text;
					ExtendedText += TEXT("\r\n");
				}
			}

			StringUtility::TrimEnd(ExtendedText, TEXT("\r\n"));

			if (!ExtendedText.empty()) {
				if (!Text.empty())
					Text += TEXT("\r\n\r\n");
				Text += ExtendedText;
			}
		}

		if (!Text.empty()) {
			lf = m_Font;
			lf.lfHeight = -FontSize;
			lf.lfWidth = 0;
			if (!CompareLogFont(&lf, &lfTitle))
				Font.Create(lf);

			Brush.CreateSolidBrush(GraphicsColorFromThemeColor(m_ColorScheme.Text));
			const RECT TextRect = {ContentRect.left, TitleRect.bottom, ContentRect.right, ContentRect.bottom};
			if (OutlineWidth > 0.0f) {
				Canvas.DrawOutlineText(
					Text.c_str(), Font, TextRect, &Brush,
					GraphicsColorFromThemeColor(m_ColorScheme.TextOutline), OutlineWidth,
					DrawTextFlags);
			} else {
				Canvas.DrawText(Text.c_str(), Font, TextRect, &Brush, DrawTextFlags);
			}
		}
	}
}


void CEventInfoOSD::DrawModern(Graphics::CCanvas &Canvas, const RECT &Rect) const
{
	Canvas.Clear(0, 0, 0, 0);

	const int TotalW = Rect.right - Rect.left;
	const int TotalH = Rect.bottom - Rect.top;
	if (TotalW <= 24 || TotalH <= 24)
		return;

	const float Scale = std::clamp(static_cast<float>(TotalW) / 564.0f, 0.65f, 3.20f);
	const int ShadowPad = std::max(8, static_cast<int>(12.0f * Scale));
	const int ShadowOffY = std::max(2, static_cast<int>(4.0f * Scale));
	const RECT CardRect = {
		Rect.left + ShadowPad,
		Rect.top + ShadowPad,
		Rect.right - ShadowPad,
		Rect.bottom - ShadowPad - ShadowOffY
	};
	if (CardRect.right - CardRect.left <= 16 || CardRect.bottom - CardRect.top <= 16)
		return;

	const float Radius = 15.0f * Scale;
	const BYTE Alpha = 218;
	Canvas.DrawLiquidGlassCard(CardRect, Radius, Scale, m_fModernLight, Alpha);

	const int PadX = std::max(12, static_cast<int>(20.0f * Scale));
	const int PadY = std::max(10, static_cast<int>(15.0f * Scale));
	RECT Content = {CardRect.left + PadX, CardRect.top + PadY, CardRect.right - PadX, CardRect.bottom - PadY};
	if (Content.left >= Content.right || Content.top >= Content.bottom)
		return;

	const int TimeFontSize  = std::max(11, static_cast<int>(15.0f * Scale));
	const int TitleFontSize = std::max(14, static_cast<int>(21.0f * Scale));
	const int DescFontSize  = std::max(11, static_cast<int>(14.5f * Scale));

	LOGFONT lfTime = m_Font;
	lfTime.lfHeight = -TimeFontSize;
	lfTime.lfWidth = 0;
	lfTime.lfWeight = FW_SEMIBOLD;
	Graphics::CFont TimeFont(lfTime);

	LOGFONT lfTitle = m_TitleFont;
	lfTitle.lfHeight = -TitleFontSize;
	lfTitle.lfWidth = 0;
	lfTitle.lfWeight = FW_BOLD;
	Graphics::CFont TitleFont(lfTitle);

	LOGFONT lfDesc = m_Font;
	lfDesc.lfHeight = -DescFontSize;
	lfDesc.lfWidth = 0;
	lfDesc.lfWeight = FW_NORMAL;
	Graphics::CFont DescFont(lfDesc);

	const Graphics::TextFlag SingleFlags =
		Graphics::TextFlag::Draw_Antialias | Graphics::TextFlag::Draw_Hinting |
		Graphics::TextFlag::Format_VertCenter | Graphics::TextFlag::Format_NoWrap |
		Graphics::TextFlag::Format_EndEllipsis;

	int CurY = Content.top;

	// 1. Program title row: [Parental Badge] Program Title        [01:00 - 01:30]
	if (CurY < Content.bottom) {
		int TitleLeft = Content.left;
		int TitleRight = Content.right;
		const int TitleH = TitleFontSize + std::max(6, static_cast<int>(7.0f * Scale));

		// Right-aligned event time
		TCHAR szTimeText[EpgUtil::MAX_EVENT_TIME_LENGTH] = {};
		if (EpgUtil::FormatEventTime(
					m_EventInfo, szTimeText, lengthof(szTimeText),
					EpgUtil::FormatEventTimeFlag::UndecidedText) > 0) {
			SIZE TimeSz = {(Content.right - Content.left) / 2, TitleH * 2};
			Canvas.GetTextSize(szTimeText, TimeFont, SingleFlags, &TimeSz);
			const int TimeW = std::min<int>(TimeSz.cx + static_cast<int>(6.0f * Scale), (Content.right - Content.left) * 40 / 100);
			const RECT rcTime = {TitleRight - TimeW, CurY, TitleRight, CurY + TitleH};
			Graphics::CBrush TimeBrush(
				m_fModernLight ? Graphics::CColor(58, 66, 78, 250) : Graphics::CColor(214, 218, 224, 248));
			Canvas.DrawText(
				szTimeText, TimeFont, rcTime, &TimeBrush,
				Graphics::TextFlag::Draw_Antialias | Graphics::TextFlag::Draw_Hinting |
				Graphics::TextFlag::Format_Right | Graphics::TextFlag::Format_VertCenter |
				Graphics::TextFlag::Format_NoWrap);
			TitleRight -= TimeW + std::max(10, static_cast<int>(12.0f * Scale));
		}

		// ISDB-Tb Parental Rating rounded badge
		if (m_EventInfo.ParentalRating != 0) {
			const bool fIsJapan = (m_EventInfo.ParentalRatingCountryCode == 0x4A504E);
			TCHAR szRatingBuf[8] = {};
			LPCTSTR pszRating = nullptr;
			Graphics::CColor BackColor(0, 0, 0, 0);
			Graphics::CColor TextColor(255, 255, 255, 255);
			if (fIsJapan && m_EventInfo.ParentalRating >= 0x01 && m_EventInfo.ParentalRating <= 0x0F) {
				const int Age = static_cast<int>(m_EventInfo.ParentalRating) + 3;
				StringFormat(szRatingBuf, TEXT("{}+"), Age);
				pszRating = szRatingBuf;
				BackColor = (Age >= 18) ? Graphics::CColor(30, 30, 34, 240)
					: (Age >= 15) ? Graphics::CColor(237, 28, 36, 240)
					: (Age >= 12) ? Graphics::CColor(247, 148, 29, 240)
					: Graphics::CColor(0, 174, 239, 240);
			} else if (!fIsJapan) {
				switch (m_EventInfo.ParentalRating & 0x0F) {
				case 0x01: pszRating = TEXT("L");  BackColor = Graphics::CColor(0, 166, 81, 240);   break;
				case 0x02: pszRating = TEXT("10"); BackColor = Graphics::CColor(0, 174, 239, 240);  break;
				case 0x03: pszRating = TEXT("12"); BackColor = Graphics::CColor(255, 210, 0, 240);  TextColor = Graphics::CColor(20, 20, 20, 255); break;
				case 0x04: pszRating = TEXT("14"); BackColor = Graphics::CColor(247, 148, 29, 240); break;
				case 0x05: pszRating = TEXT("16"); BackColor = Graphics::CColor(237, 28, 36, 240);  break;
				case 0x06: pszRating = TEXT("18"); BackColor = Graphics::CColor(30, 30, 34, 240);   break;
				}
			}
			if (pszRating != nullptr) {
				const int BadgeH = std::max(TitleFontSize + static_cast<int>(2.0f * Scale), 18);
				const int BadgeW = BadgeH + std::max(4, static_cast<int>(6.0f * Scale));
				const RECT rcBadge = {TitleLeft, CurY + (TitleH - BadgeH) / 2, TitleLeft + BadgeW, CurY + (TitleH + BadgeH) / 2};
				Graphics::CBrush BBrush(BackColor);
				Canvas.FillRoundRect(&BBrush, rcBadge, 5.5f * Scale);
				LOGFONT lfB = m_TitleFont;
				lfB.lfHeight = -std::max(BadgeH * 62 / 100, 10);
				lfB.lfWidth = 0;
				lfB.lfWeight = FW_BOLD;
				Graphics::CFont BFont(lfB);
				Graphics::CBrush BTBrush(TextColor);
				Canvas.DrawText(
					pszRating, BFont, rcBadge, &BTBrush,
					Graphics::TextFlag::Draw_Antialias | Graphics::TextFlag::Format_HorzCenter |
					Graphics::TextFlag::Format_VertCenter | Graphics::TextFlag::Format_NoWrap | Graphics::TextFlag::Format_NoClip);
				TitleLeft += BadgeW + std::max(8, static_cast<int>(10.0f * Scale));
			}
		}

		if (!m_EventInfo.EventName.empty() && TitleLeft < TitleRight) {
			const RECT rcTitle = {TitleLeft, CurY, TitleRight, CurY + TitleH};
			Graphics::CBrush TitleBrush(
				m_fModernLight ? Graphics::CColor(15, 23, 42, 255) : Graphics::CColor(250, 252, 255, 255));
			Canvas.DrawText(m_EventInfo.EventName.c_str(), TitleFont, rcTitle, &TitleBrush, SingleFlags);
		}
		CurY += TitleH + std::max(7, static_cast<int>(10.0f * Scale));
	}

	// 2. Sleek rounded capsule progress bar
	if (m_EventInfo.StartTime.IsValid() && m_EventInfo.Duration > 0 && CurY + static_cast<int>(10.0f * Scale) < Content.bottom) {
		LibISDB::DateTime CurTime;
		if (LibISDB::GetCurrentEPGTime(&CurTime)) {
			const long long Elapsed = CurTime.DiffSeconds(m_EventInfo.StartTime);
			if (Elapsed >= 0 && Elapsed <= static_cast<long long>(m_EventInfo.Duration)) {
				const int BarH = std::max(5, static_cast<int>(6.5f * Scale));
				const float BarR = static_cast<float>(BarH) * 0.5f;
				const RECT rcTrack = {Content.left, CurY, Content.right, CurY + BarH};
				Graphics::CBrush TrackBrush(
					m_fModernLight ? Graphics::CColor(15, 23, 42, 34) : Graphics::CColor(255, 255, 255, 44));
				Canvas.FillRoundRect(&TrackBrush, rcTrack, BarR);

				const int TrackW = rcTrack.right - rcTrack.left;
				const int FillW = static_cast<int>(
					(static_cast<long long>(TrackW) * Elapsed) / m_EventInfo.Duration);
				if (FillW > 0) {
					const RECT rcFill = {rcTrack.left, CurY, std::min(rcTrack.left + std::max(FillW, BarH), rcTrack.right), CurY + BarH};
					if (m_fModernLight) {
						Canvas.DrawCapsuleGlow(rcFill, BarR, Graphics::CColor(37, 99, 235, 34), 3.0f * Scale);
						Canvas.FillRoundRectGradient(
							Graphics::CColor(2, 132, 199, 255),
							Graphics::CColor(37, 99, 235, 255),
							rcFill, BarR, Graphics::GradientDirection::Horz);
					} else {
						Canvas.DrawCapsuleGlow(rcFill, BarR, Graphics::CColor(56, 189, 248, 46), 3.5f * Scale);
						Canvas.FillRoundRectGradient(
							Graphics::CColor(56, 189, 248, 255),
							Graphics::CColor(96, 165, 250, 255),
							rcFill, BarR, Graphics::GradientDirection::Horz);
					}
				}
				CurY += BarH + std::max(8, static_cast<int>(11.0f * Scale));
			}
		}
	}

	// 3. Program description / synopsis (clean soft light gray, no harsh outline)
	if (CurY < Content.bottom) {
		String DescText = m_EventInfo.EventText;
		StringUtility::Trim(DescText, TEXT(" \t\r\n"));
		if (DescText.empty() && !m_EventInfo.ExtendedText.empty()) {
			for (const auto &Ext : m_EventInfo.ExtendedText) {
				String t = Ext.Text;
				StringUtility::Trim(t, TEXT(" \t\r\n"));
				if (!t.empty()) {
					DescText = std::move(t);
					break;
				}
			}
		}
		if (!DescText.empty()) {
			const RECT rcDesc = {Content.left, CurY, Content.right, Content.bottom};
			Graphics::CBrush DescBrush(
				m_fModernLight ? Graphics::CColor(38, 44, 54, 252) : Graphics::CColor(226, 230, 236, 250));
			Canvas.DrawText(
				DescText.c_str(), DescFont, rcDesc, &DescBrush,
				Graphics::TextFlag::Draw_Antialias | Graphics::TextFlag::Draw_Hinting |
				Graphics::TextFlag::Format_EndEllipsis | Graphics::TextFlag::Format_ClipLastLine);
		}
	}
}

void CEventInfoOSD::DrawSmart(Graphics::CCanvas &Canvas, const RECT &Rect) const
{
	Canvas.Clear(0, 0, 0, 0);

	const int TotalW = Rect.right - Rect.left;
	const int TotalH = Rect.bottom - Rect.top;
	if (TotalW <= 24 || TotalH <= 24)
		return;

	const float Scale = std::clamp(static_cast<float>(TotalW) / 704.0f, 0.65f, 3.20f);
	const int ShadowPad = std::max(8, static_cast<int>(12.0f * Scale));
	const int ShadowOffY = std::max(2, static_cast<int>(4.0f * Scale));
	const RECT CardRect = {
		Rect.left + ShadowPad,
		Rect.top + ShadowPad,
		Rect.right - ShadowPad,
		Rect.bottom - ShadowPad - ShadowOffY
	};
	const int CardW = CardRect.right - CardRect.left;
	const int CardH = CardRect.bottom - CardRect.top;
	if (CardW <= 32 || CardH <= 32)
		return;

	const float Radius = 20.0f * Scale;

	// 1. Soft drop shadow + iconic Smart TV translucent deep navy/blue capsule + crisp 1px white border
	if (Gdiplus::Graphics *pGfx = Canvas.GetNativeGraphics()) {
		const Gdiplus::SmoothingMode OldMode = pGfx->GetSmoothingMode();
		pGfx->SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);

		const float x = static_cast<float>(CardRect.left);
		const float y = static_cast<float>(CardRect.top);
		const float w = static_cast<float>(CardW);
		const float h = static_cast<float>(CardH);

		auto MakeRoundPath = [](Gdiplus::GraphicsPath *pPath, float rx, float ry, float rw, float rh, float rad) {
			const float maxR = std::min(rw, rh) * 0.5f;
			const float r = std::clamp(rad, 0.0f, maxR);
			const float d = r * 2.0f;
			pPath->Reset();
			if (d <= 0.01f) {
				pPath->AddRectangle(Gdiplus::RectF(rx, ry, rw, rh));
			} else {
				pPath->AddArc(rx, ry, d, d, 180.0f, 90.0f);
				pPath->AddArc(rx + rw - d, ry, d, d, 270.0f, 90.0f);
				pPath->AddArc(rx + rw - d, ry + rh - d, d, d, 0.0f, 90.0f);
				pPath->AddArc(rx, ry + rh - d, d, d, 90.0f, 90.0f);
				pPath->CloseFigure();
			}
		};

		// Soft multi-pass outer shadow
		const float MaxSpread = std::max(6.0f, 10.0f * Scale);
		const float OffY = std::max(2.0f, 4.0f * Scale);
		for (int i = 5; i >= 1; --i) {
			const float t = static_cast<float>(i) / 5.0f;
			const float s = MaxSpread * t;
			const BYTE sa = static_cast<BYTE>(std::clamp<int>(static_cast<int>(20.0f * (1.0f - t * 0.78f)), 2, 22));
			Gdiplus::GraphicsPath sp;
			MakeRoundPath(&sp, x - s, y - s * 0.6f + OffY, w + s * 2.0f, h + s * 1.6f, Radius + s * 0.6f);
			Gdiplus::SolidBrush sb(Gdiplus::Color(sa, 0, 6, 18));
			pGfx->FillPath(&sb, &sp);
		}

		// Translucent deep cobalt-slate capsule body (subtle cool blue glow toward right side like Smart TV)
		Gdiplus::GraphicsPath CardPath;
		MakeRoundPath(&CardPath, x, y, w, h, Radius);
		{
			Gdiplus::LinearGradientBrush bgBrush(
				Gdiplus::PointF(x, y),
				Gdiplus::PointF(x + w, y),
				Gdiplus::Color(208, 14, 22, 38),
				Gdiplus::Color(204, 16, 46, 86));
			Gdiplus::Color cols[3] = {
				Gdiplus::Color(214, 14, 22, 38),
				Gdiplus::Color(208, 16, 32, 62),
				Gdiplus::Color(204, 16, 54, 96)
			};
			Gdiplus::REAL pos[3] = {0.0f, 0.62f, 1.0f};
			bgBrush.SetInterpolationColors(cols, pos, 3);
			bgBrush.SetWrapMode(Gdiplus::WrapModeTileFlipXY);
			pGfx->FillPath(&bgBrush, &CardPath);
		}

		// Crisp 1px luminous white outline (signature Samsung Tizen banner frame — clean flat translucent body)
		const float bw = std::max(1.1f, 1.25f * Scale);
		const float ins = bw * 0.5f;
		Gdiplus::GraphicsPath BorderPath;
		MakeRoundPath(&BorderPath, x + ins, y + ins, w - bw, h - bw, std::max(0.0f, Radius - ins));
		Gdiplus::Pen BorderPen(Gdiplus::Color(185, 240, 248, 255), bw);
		pGfx->DrawPath(&BorderPen, &BorderPath);

		pGfx->SetSmoothingMode(OldMode);
	}

	// Prepare description text early so we know whether to show the bottom synopsis section
	String DescText = m_EventInfo.EventText;
	StringUtility::Trim(DescText, TEXT(" \t\r\n"));
	if (DescText.empty() && !m_EventInfo.ExtendedText.empty()) {
		for (const auto &Ext : m_EventInfo.ExtendedText) {
			String t = Ext.Text;
			StringUtility::Trim(t, TEXT(" \t\r\n"));
			if (!t.empty()) {
				DescText = std::move(t);
				break;
			}
		}
	}

	const int PadX = std::max(14, static_cast<int>(22.0f * Scale));
	const int PadY = std::max(10, static_cast<int>(13.0f * Scale));
	const RECT Content = {CardRect.left + PadX, CardRect.top + PadY, CardRect.right - PadX, CardRect.bottom - PadY};
	const int ContentW = Content.right - Content.left;
	const int ContentH = Content.bottom - Content.top;
	if (ContentW <= 20 || ContentH <= 20)
		return;

	const int TopSecH = DescText.empty() ? ContentH : (ContentH * 62 / 100);
	const int DividerX = Content.left + ContentW * 63 / 100;

	// Fonts
	const int CircleFontSize = std::max(11, static_cast<int>(14.5f * Scale));
	const int TitleFontSize  = std::max(14, static_cast<int>(21.5f * Scale));
	const int SubFontSize    = std::max(10, static_cast<int>(13.5f * Scale));
	const int TimeFontSize   = std::max(10, static_cast<int>(12.5f * Scale));
	const int RightFontSize  = std::max(10, static_cast<int>(12.5f * Scale));
	const int DescFontSize   = std::max(10, static_cast<int>(12.8f * Scale));

	LOGFONT lf = m_TitleFont;
	lf.lfWidth = 0;

	lf.lfHeight = -CircleFontSize; lf.lfWeight = FW_BOLD;
	Graphics::CFont CircleFont(lf);

	lf.lfHeight = -TitleFontSize; lf.lfWeight = FW_BOLD;
	Graphics::CFont TitleFont(lf);

	lf = m_Font; lf.lfWidth = 0;
	lf.lfHeight = -SubFontSize; lf.lfWeight = FW_SEMIBOLD;
	Graphics::CFont SubFont(lf);

	lf.lfHeight = -TimeFontSize; lf.lfWeight = FW_NORMAL;
	Graphics::CFont TimeFont(lf);

	lf.lfHeight = -RightFontSize; lf.lfWeight = FW_SEMIBOLD;
	Graphics::CFont RightFont(lf);

	lf.lfHeight = -DescFontSize; lf.lfWeight = FW_NORMAL;
	Graphics::CFont DescFont(lf);

	const Graphics::TextFlag SingleFlags =
		Graphics::TextFlag::Draw_Antialias | Graphics::TextFlag::Draw_Hinting |
		Graphics::TextFlag::Format_VertCenter | Graphics::TextFlag::Format_NoWrap |
		Graphics::TextFlag::Format_EndEllipsis;

	const CChannelInfo *pCurCh = GetAppClass().ChannelManager.GetCurrentChannelInfo();
	const bool fMatchesCurCh = (pCurCh != nullptr
		&& pCurCh->GetNetworkID() == m_EventInfo.NetworkID
		&& pCurCh->GetServiceID() == m_EventInfo.ServiceID);

	// Format channel number ("09.1") and major number ("09")
	String FullChNo, MajorChNo;
	if (fMatchesCurCh && pCurCh->GetChannelNo() > 0) {
		TCHAR szNo[32] = {};
		pCurCh->FormatChannelNo(szNo, lengthof(szNo));
		FullChNo = szNo;
		const size_t dotPos = FullChNo.find(_T('.'));
		MajorChNo = (dotPos != String::npos) ? FullChNo.substr(0, dotPos) : FullChNo;
		if (MajorChNo.size() == 1 && MajorChNo[0] >= _T('0') && MajorChNo[0] <= _T('9')) {
			MajorChNo.insert(0, 1, _T('0'));
			FullChNo.insert(0, 1, _T('0'));
		}
	}

	// ==================== LEFT COLUMN ====================
	int LeftTextX = Content.left;
	const int LeftRight = DividerX - std::max(10, static_cast<int>(14.0f * Scale));

	// Circular icy-blue channel number badge (like "09" circle in Smart TV banner)
	if (!MajorChNo.empty()) {
		const int CircleD = std::clamp(static_cast<int>(38.0f * Scale), 26, std::max(26, TopSecH - 8));
		const int CircleY = Content.top + (TopSecH - CircleD) / 2;
		if (Gdiplus::Graphics *pGfx = Canvas.GetNativeGraphics()) {
			const Gdiplus::SmoothingMode OldMode = pGfx->GetSmoothingMode();
			pGfx->SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
			Gdiplus::LinearGradientBrush cBrush(
				Gdiplus::PointF(static_cast<float>(LeftTextX), static_cast<float>(CircleY)),
				Gdiplus::PointF(static_cast<float>(LeftTextX), static_cast<float>(CircleY + CircleD)),
				Gdiplus::Color(235, 198, 228, 246),
				Gdiplus::Color(225, 148, 196, 232));
			pGfx->FillEllipse(&cBrush, LeftTextX, CircleY, CircleD, CircleD);
			pGfx->SetSmoothingMode(OldMode);
		}
		const RECT rcCircle = {LeftTextX, CircleY, LeftTextX + CircleD, CircleY + CircleD};
		Graphics::CBrush CircleTextBrush(Graphics::CColor(255, 255, 255, 255));
		Canvas.DrawText(
			MajorChNo.c_str(), CircleFont, rcCircle, &CircleTextBrush,
			Graphics::TextFlag::Draw_Antialias | Graphics::TextFlag::Draw_Hinting |
			Graphics::TextFlag::Format_HorzCenter | Graphics::TextFlag::Format_VertCenter |
			Graphics::TextFlag::Format_NoWrap | Graphics::TextFlag::Format_NoClip);
		LeftTextX += CircleD + std::max(10, static_cast<int>(14.0f * Scale));
	}

	// Row 1: Large bold white program title
	int CurY = Content.top;
	const int TitleH = TitleFontSize + std::max(4, static_cast<int>(5.0f * Scale));
	if (!m_EventInfo.EventName.empty() && LeftTextX < LeftRight) {
		const RECT rcTitle = {LeftTextX, CurY, LeftRight, CurY + TitleH};
		Graphics::CBrush WhiteBrush(Graphics::CColor(252, 254, 255, 255));
		Canvas.DrawText(m_EventInfo.EventName.c_str(), TitleFont, rcTitle, &WhiteBrush, SingleFlags);
	}
	CurY += TitleH + std::max(2, static_cast<int>(3.0f * Scale));

	// Row 2: Channel number + name ("09.1 MEGA HD")
	const int SubH = SubFontSize + std::max(3, static_cast<int>(4.0f * Scale));
	if (fMatchesCurCh && LeftTextX < LeftRight) {
		String ChLine;
		if (!FullChNo.empty()) {
			ChLine = FullChNo;
			ChLine += TEXT(" ");
		}
		ChLine += pCurCh->GetName();
		const RECT rcCh = {LeftTextX, CurY, LeftRight, CurY + SubH};
		Graphics::CBrush SubBrush(Graphics::CColor(225, 236, 248, 242));
		Canvas.DrawText(ChLine.c_str(), SubFont, rcCh, &SubBrush, SingleFlags);
	}
	CurY += SubH + std::max(4, static_cast<int>(5.0f * Scale));

	// Row 3: Event time + thin sleek cyan progress line right beside it
	const int TimeH = TimeFontSize + std::max(3, static_cast<int>(4.0f * Scale));
	int BarLeft = LeftTextX;
	TCHAR szTimeText[EpgUtil::MAX_EVENT_TIME_LENGTH] = {};
	if (EpgUtil::FormatEventTime(
				m_EventInfo, szTimeText, lengthof(szTimeText),
				EpgUtil::FormatEventTimeFlag::UndecidedText) > 0) {
		SIZE TimeSz = {LeftRight - LeftTextX, TimeH * 2};
		Canvas.GetTextSize(szTimeText, TimeFont, SingleFlags, &TimeSz);
		const int TimeW = std::min<int>(TimeSz.cx + static_cast<int>(6.0f * Scale), (LeftRight - LeftTextX) * 55 / 100);
		const RECT rcTime = {LeftTextX, CurY, LeftTextX + TimeW, CurY + TimeH};
		Graphics::CBrush TimeBrush(Graphics::CColor(204, 220, 238, 238));
		Canvas.DrawText(szTimeText, TimeFont, rcTime, &TimeBrush, SingleFlags);
		BarLeft = LeftTextX + TimeW + std::max(8, static_cast<int>(12.0f * Scale));
	}

	if (m_EventInfo.StartTime.IsValid() && m_EventInfo.Duration > 0 && BarLeft + 24 < LeftRight) {
		LibISDB::DateTime CurTime;
		if (LibISDB::GetCurrentEPGTime(&CurTime)) {
			const long long Elapsed = CurTime.DiffSeconds(m_EventInfo.StartTime);
			if (Elapsed >= 0 && Elapsed <= static_cast<long long>(m_EventInfo.Duration)) {
				const int BarH = std::max(3, static_cast<int>(3.5f * Scale));
				const int BarY = CurY + (TimeH - BarH) / 2;
				const float BarR = static_cast<float>(BarH) * 0.5f;
				const RECT rcTrack = {BarLeft, BarY, LeftRight, BarY + BarH};
				Graphics::CBrush TrackBrush(Graphics::CColor(255, 255, 255, 85));
				Canvas.FillRoundRect(&TrackBrush, rcTrack, BarR);

				const int TrackW = rcTrack.right - rcTrack.left;
				const int FillW = static_cast<int>(
					(static_cast<long long>(TrackW) * Elapsed) / m_EventInfo.Duration);
				if (FillW > 0) {
					const RECT rcFill = {rcTrack.left, BarY, std::min(rcTrack.left + std::max(FillW, BarH), rcTrack.right), BarY + BarH};
					Canvas.DrawCapsuleGlow(rcFill, BarR, Graphics::CColor(73, 198, 255, 56), 2.5f * Scale);
					Canvas.FillRoundRectGradient(
						Graphics::CColor(73, 198, 255, 255),
						Graphics::CColor(125, 224, 255, 255),
						rcFill, BarR, Graphics::GradientDirection::Horz);
				}
			}
		}
	}

	// Vertical subtle hairline divider between Left and Right columns
	if (Gdiplus::Graphics *pGfx = Canvas.GetNativeGraphics()) {
		Gdiplus::Pen DivPen(Gdiplus::Color(60, 220, 236, 255), std::max(1.0f, 1.0f * Scale));
		pGfx->DrawLine(&DivPen, DividerX, Content.top + 4, DividerX, Content.top + TopSecH - 4);
	}

	// ==================== RIGHT COLUMN ====================
	const int RightX = DividerX + std::max(10, static_cast<int>(14.0f * Scale));
	const int RightW = Content.right - RightX;
	if (RightW > 40) {
		int RY = Content.top + std::max(2, static_cast<int>(2.0f * Scale));

		// Line 1: Broadcast & Audio codec ("Aire DTV | HE-AAC", localized)
		String TechLine = GetAppClass().LanguageManager.Translate(TEXT("Aire DTV"));
		String AudioCodec;
		const auto *pAnalyzer = GetAppClass().CoreEngine.GetFilter<LibISDB::AnalyzerFilter>();
		const int ServiceIndex = GetAppClass().CoreEngine.GetServiceIndex();
		if (fMatchesCurCh && pAnalyzer != nullptr && ServiceIndex >= 0
				&& pAnalyzer->GetServiceID(ServiceIndex) == m_EventInfo.ServiceID) {
			LibISDB::AnalyzerFilter::ESInfo AudioES;
			const int AudioIdx = GetAppClass().CoreEngine.GetAudioStream();
			if ((AudioIdx >= 0 && pAnalyzer->GetAudioESInfo(ServiceIndex, AudioIdx, &AudioES))
					|| pAnalyzer->GetAudioESInfo(ServiceIndex, 0, &AudioES)) {
				if (AudioES.AACProfileAndLevel != 0xFF) {
					if ((AudioES.AACProfileAndLevel >= 0x30 && AudioES.AACProfileAndLevel <= 0x33)
							|| (AudioES.AACProfileAndLevel >= 0x60 && AudioES.AACProfileAndLevel <= 0x63))
						AudioCodec = TEXT("HE-AAC v2");
					else if ((AudioES.AACProfileAndLevel >= 0x2C && AudioES.AACProfileAndLevel <= 0x2F)
							|| (AudioES.AACProfileAndLevel >= 0x58 && AudioES.AACProfileAndLevel <= 0x5B))
						AudioCodec = TEXT("HE-AAC");
					else
						AudioCodec = TEXT("AAC-LC");
				} else if (AudioES.StreamType == LibISDB::STREAM_TYPE_MPEG4_AUDIO) {
					AudioCodec = TEXT("AAC-LATM");
				} else if (AudioES.StreamType == LibISDB::STREAM_TYPE_AAC) {
					AudioCodec = TEXT("AAC");
				} else if (AudioES.StreamType == LibISDB::STREAM_TYPE_AC3) {
					AudioCodec = TEXT("AC-3");
				} else if (AudioES.StreamType == LibISDB::STREAM_TYPE_DOLBY_DIGITAL_PLUS) {
					AudioCodec = TEXT("E-AC-3");
				}
			}
		}
		if (AudioCodec.empty() && !m_EventInfo.AudioList.empty()) {
			const auto *pMainAudio = m_EventInfo.GetMainAudioInfo();
			if (pMainAudio != nullptr && pMainAudio->StreamContent == 0x06) {
				const uint8_t AType = pMainAudio->ComponentType;
				if (AType == 0x43 || AType == 0x44)
					AudioCodec = TEXT("HE-AAC v2");
				else if ((AType >= 0x01 && AType <= 0x09) || (AType >= 0x40 && AType <= 0x47))
					AudioCodec = TEXT("HE-AAC");
				else if ((AType >= 0x51 && AType <= 0x59) || (AType >= 0x9F && AType <= 0xA1))
					AudioCodec = TEXT("AAC-LC");
			}
		}
		if (!AudioCodec.empty()) {
			TechLine += TEXT(" | ");
			TechLine += AudioCodec;
		}
		const int RightLineH = RightFontSize + std::max(4, static_cast<int>(4.0f * Scale));
		const RECT rcTech = {RightX, RY, Content.right, RY + RightLineH};
		Graphics::CBrush RightTextBrush(Graphics::CColor(242, 248, 255, 250));
		Canvas.DrawText(TechLine.c_str(), RightFont, rcTech, &RightTextBrush, SingleFlags);
		RY += RightLineH + std::max(4, static_cast<int>(5.0f * Scale));

		// Line 2: Mini rounded square badges (HD/SD, 1080i/720p, Parental Rating)
		struct MiniBadge {
			String Text;
			Graphics::CColor Bg;
			Graphics::CColor Fg;
		};
		std::vector<MiniBadge> Badges;

		if (!m_EventInfo.VideoList.empty()) {
			const uint8_t ct = m_EventInfo.VideoList[0].ComponentType;
			const EpgUtil::VideoType vt = EpgUtil::GetVideoType(ct);
			if (vt == EpgUtil::VideoType::HD)
				Badges.push_back({TEXT("HD"), Graphics::CColor(244, 248, 255, 245), Graphics::CColor(12, 24, 44, 255)});
			else if (vt == EpgUtil::VideoType::SD)
				Badges.push_back({TEXT("SD"), Graphics::CColor(215, 224, 236, 235), Graphics::CColor(12, 24, 44, 255)});

			LPCTSTR pszRes = nullptr;
			switch (ct & 0xF0) {
			case 0x00: if (ct >= 0x01 && ct <= 0x04) pszRes = TEXT("480i"); break;
			case 0x90: if (ct >= 0x91 && ct <= 0x94) pszRes = TEXT("4K"); break;
			case 0xA0: if (ct >= 0xA1 && ct <= 0xA4) pszRes = TEXT("480p"); break;
			case 0xB0: if (ct >= 0xB1 && ct <= 0xB4) pszRes = TEXT("1080i"); break;
			case 0xC0: if (ct >= 0xC1 && ct <= 0xC4) pszRes = TEXT("720p"); break;
			case 0xE0: if (ct >= 0xE1 && ct <= 0xE4) pszRes = TEXT("1080p"); break;
			}
			if (pszRes != nullptr)
				Badges.push_back({pszRes, Graphics::CColor(255, 255, 255, 42), Graphics::CColor(244, 248, 255, 255)});
		}

		if (m_EventInfo.ParentalRating != 0) {
			const bool fIsJapan = (m_EventInfo.ParentalRatingCountryCode == 0x4A504E);
			TCHAR szRatingBuf[8] = {};
			LPCTSTR pszRating = nullptr;
			Graphics::CColor BackColor(0, 0, 0, 0);
			Graphics::CColor TextColor(255, 255, 255, 255);
			if (fIsJapan && m_EventInfo.ParentalRating >= 0x01 && m_EventInfo.ParentalRating <= 0x0F) {
				const int Age = static_cast<int>(m_EventInfo.ParentalRating) + 3;
				StringFormat(szRatingBuf, TEXT("{}+"), Age);
				pszRating = szRatingBuf;
				BackColor = (Age >= 18) ? Graphics::CColor(30, 30, 34, 245)
					: (Age >= 15) ? Graphics::CColor(237, 28, 36, 245)
					: (Age >= 12) ? Graphics::CColor(247, 148, 29, 245)
					: Graphics::CColor(0, 174, 239, 245);
			} else if (!fIsJapan) {
				switch (m_EventInfo.ParentalRating & 0x0F) {
				case 0x01: pszRating = TEXT("L");  BackColor = Graphics::CColor(0, 166, 81, 245);   break;
				case 0x02: pszRating = TEXT("10"); BackColor = Graphics::CColor(0, 174, 239, 245);  break;
				case 0x03: pszRating = TEXT("12"); BackColor = Graphics::CColor(255, 210, 0, 245);  TextColor = Graphics::CColor(20, 20, 20, 255); break;
				case 0x04: pszRating = TEXT("14"); BackColor = Graphics::CColor(247, 148, 29, 245); break;
				case 0x05: pszRating = TEXT("16"); BackColor = Graphics::CColor(237, 28, 36, 245);  break;
				case 0x06: pszRating = TEXT("18"); BackColor = Graphics::CColor(30, 30, 34, 245);   break;
				}
			}
			if (pszRating != nullptr)
				Badges.push_back({pszRating, BackColor, TextColor});
		}

		const int BadgeH = std::max(14, static_cast<int>(18.0f * Scale));
		if (!Badges.empty()) {
			LOGFONT lfB = m_TitleFont;
			lfB.lfHeight = -std::max(9, static_cast<int>(11.0f * Scale));
			lfB.lfWidth = 0;
			lfB.lfWeight = FW_BOLD;
			Graphics::CFont BFont(lfB);

			int BX = RightX;
			const int PadBX = std::max(5, static_cast<int>(6.0f * Scale));
			const int GapBX = std::max(4, static_cast<int>(6.0f * Scale));
			for (const auto &b : Badges) {
				SIZE sz = {Content.right - BX, BadgeH};
				if (sz.cx <= PadBX * 2)
					break;
				Canvas.GetTextSize(b.Text.c_str(), BFont, SingleFlags, &sz);
				const int BW = std::min<int>(std::max<int>(BadgeH, sz.cx + PadBX * 2), Content.right - BX);
				const RECT rcB = {BX, RY, BX + BW, RY + BadgeH};
				Graphics::CBrush bBg(b.Bg);
				Canvas.FillRoundRect(&bBg, rcB, 3.5f * Scale);
				Graphics::CBrush bFg(b.Fg);
				Canvas.DrawText(
					b.Text.c_str(), BFont, rcB, &bFg,
					Graphics::TextFlag::Draw_Antialias | Graphics::TextFlag::Format_HorzCenter |
					Graphics::TextFlag::Format_VertCenter | Graphics::TextFlag::Format_NoWrap | Graphics::TextFlag::Format_NoClip);
				BX += BW + GapBX;
			}
			RY += BadgeH + std::max(4, static_cast<int>(6.0f * Scale));
		}

		// Line 3: Current local date & time (localized to TVTest UI language)
		SYSTEMTIME stLocal{};
		::GetLocalTime(&stLocal);
		LPCWSTR pszLang = GetAppClass().LanguageManager.GetCurrentLanguage();
		LPCWSTR pszLocale = LOCALE_NAME_USER_DEFAULT;
		LPCWSTR pszDateFmt = TEXT("ddd, d MMM");
		if (pszLang != nullptr && pszLang[0] != L'\0') {
			if (::StrCmpNI(pszLang, TEXT("ja"), 2) == 0) {
				pszLocale = L"ja-JP";
				pszDateFmt = TEXT("M/d (ddd)");
			} else if (::StrCmpNI(pszLang, TEXT("en"), 2) == 0) {
				pszLocale = L"en-US";
				pszDateFmt = TEXT("ddd, MMM d");
			} else if (::StrCmpNI(pszLang, TEXT("pt"), 2) == 0) {
				pszLocale = L"pt-BR";
				pszDateFmt = TEXT("ddd, d MMM");
			} else if (::StrCmpNI(pszLang, TEXT("es"), 2) == 0) {
				pszLocale = L"es-ES";
				pszDateFmt = TEXT("ddd, d MMM");
			}
		}
		TCHAR szDate[64] = {}, szClock[32] = {};
		::GetDateFormatEx(pszLocale, 0, &stLocal, pszDateFmt, szDate, lengthof(szDate), nullptr);
		::GetTimeFormatEx(pszLocale, TIME_NOSECONDS, &stLocal, nullptr, szClock, lengthof(szClock));
		if (szDate[0] != _T('\0')) {
			if (szDate[0] >= _T('a') && szDate[0] <= _T('z'))
				szDate[0] = static_cast<TCHAR>(szDate[0] - _T('a') + _T('A'));
			String DateTimeLine = szDate;
			if (szClock[0] != _T('\0')) {
				DateTimeLine += TEXT(", ");
				DateTimeLine += szClock;
			}
			const RECT rcClock = {RightX, RY, Content.right, std::min<int>(RY + RightLineH, Content.top + TopSecH)};
			Graphics::CBrush ClockBrush(Graphics::CColor(208, 224, 242, 240));
			Canvas.DrawText(DateTimeLine.c_str(), TimeFont, rcClock, &ClockBrush, SingleFlags);
		}
	}

	// ==================== BOTTOM SYNOPSIS SECTION ====================
	if (!DescText.empty()) {
		const int SepY = Content.top + TopSecH + std::max(2, static_cast<int>(3.0f * Scale));
		if (Gdiplus::Graphics *pGfx = Canvas.GetNativeGraphics()) {
			Gdiplus::Pen HDivPen(Gdiplus::Color(44, 220, 236, 255), std::max(1.0f, 1.0f * Scale));
			pGfx->DrawLine(&HDivPen, Content.left, SepY, Content.right, SepY);
		}
		const int DescTop = SepY + std::max(4, static_cast<int>(6.0f * Scale));
		if (DescTop < Content.bottom) {
			const RECT rcDesc = {Content.left, DescTop, Content.right, Content.bottom};
			Graphics::CBrush DescBrush(Graphics::CColor(224, 234, 246, 244));
			Canvas.DrawText(
				DescText.c_str(), DescFont, rcDesc, &DescBrush,
				Graphics::TextFlag::Draw_Antialias | Graphics::TextFlag::Draw_Hinting |
				Graphics::TextFlag::Format_EndEllipsis | Graphics::TextFlag::Format_ClipLastLine);
		}
	}
}


void CEventInfoOSD::DrawSmart2(Graphics::CCanvas &Canvas, const RECT &Rect) const
{
	Canvas.Clear(0, 0, 0, 0);

	const int TotalW = Rect.right - Rect.left;
	const int TotalH = Rect.bottom - Rect.top;
	if (TotalW <= 24 || TotalH <= 24)
		return;

	const float Scale = std::clamp(static_cast<float>(TotalW) / 884.0f, 0.65f, 3.20f);
	const int ShadowPad = std::max(8, static_cast<int>(12.0f * Scale));
	const int ShadowOffY = std::max(2, static_cast<int>(4.0f * Scale));
	const RECT CardRect = {
		Rect.left + ShadowPad,
		Rect.top + ShadowPad,
		Rect.right - ShadowPad,
		Rect.bottom - ShadowPad - ShadowOffY
	};
	const int CardW = CardRect.right - CardRect.left;
	const int CardH = CardRect.bottom - CardRect.top;
	if (CardW <= 40 || CardH <= 40)
		return;

	const float Radius = 10.0f * Scale;

	// 1. Sleek LG webOS cool slate-gray translucent panel (clean flat translucent, whisper-thin rim)
	if (Gdiplus::Graphics *pGfx = Canvas.GetNativeGraphics()) {
		const Gdiplus::SmoothingMode OldMode = pGfx->GetSmoothingMode();
		pGfx->SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);

		const float x = static_cast<float>(CardRect.left);
		const float y = static_cast<float>(CardRect.top);
		const float w = static_cast<float>(CardW);
		const float h = static_cast<float>(CardH);

		auto MakeRPath = [](Gdiplus::GraphicsPath *pPath, float rx, float ry, float rw, float rh, float rad) {
			const float r = std::clamp(rad, 0.0f, std::min(rw, rh) * 0.5f);
			const float d = r * 2.0f;
			pPath->Reset();
			pPath->AddArc(rx, ry, d, d, 180.0f, 90.0f);
			pPath->AddArc(rx + rw - d, ry, d, d, 270.0f, 90.0f);
			pPath->AddArc(rx + rw - d, ry + rh - d, d, d, 0.0f, 90.0f);
			pPath->AddArc(rx, ry + rh - d, d, d, 90.0f, 90.0f);
			pPath->CloseFigure();
		};

		// Soft outer drop shadow
		const float MaxSpread = std::max(6.0f, 9.5f * Scale);
		const float OffY = std::max(2.0f, 4.0f * Scale);
		for (int i = 5; i >= 1; --i) {
			const float t = static_cast<float>(i) / 5.0f;
			const float s = MaxSpread * t;
			const BYTE sa = static_cast<BYTE>(std::clamp<int>(static_cast<int>(18.0f * (1.0f - t * 0.78f)), 2, 20));
			Gdiplus::GraphicsPath sp;
			MakeRPath(&sp, x - s, y - s * 0.55f + OffY, w + s * 2.0f, h + s * 1.55f, Radius + s * 0.5f);
			Gdiplus::SolidBrush sb(Gdiplus::Color(sa, 0, 4, 10));
			pGfx->FillPath(&sb, &sp);
		}

		// Cool webOS matte slate-gray translucent fill (faithful to LG webOS tone)
		Gdiplus::GraphicsPath CardPath;
		MakeRPath(&CardPath, x, y, w, h, Radius);
		Gdiplus::LinearGradientBrush bgBrush(
			Gdiplus::PointF(x, y),
			Gdiplus::PointF(x, y + h),
			Gdiplus::Color(216, 86, 98, 110),
			Gdiplus::Color(224, 62, 72, 84));
		bgBrush.SetWrapMode(Gdiplus::WrapModeTileFlipXY);
		pGfx->FillPath(&bgBrush, &CardPath);

		// Subtle 1px outer hairline
		const float bw = std::max(1.0f, 1.0f * Scale);
		Gdiplus::GraphicsPath bPath;
		MakeRPath(&bPath, x + bw * 0.5f, y + bw * 0.5f, w - bw, h - bw, std::max(0.0f, Radius - bw * 0.5f));
		Gdiplus::Pen bPen(Gdiplus::Color(36, 255, 255, 255), bw);
		pGfx->DrawPath(&bPen, &bPath);

		pGfx->SetSmoothingMode(OldMode);
	}

	const int PadX = std::max(16, static_cast<int>(24.0f * Scale));
	const int PadY = std::max(12, static_cast<int>(16.0f * Scale));
	const RECT Content = {CardRect.left + PadX, CardRect.top + PadY, CardRect.right - PadX, CardRect.bottom - PadY};
	const int ContentW = Content.right - Content.left;
	const int ContentH = Content.bottom - Content.top;
	if (ContentW <= 40 || ContentH <= 40)
		return;

	const CChannelInfo *pCurCh = GetAppClass().ChannelManager.GetCurrentChannelInfo();
	const bool fMatchesCurCh = (pCurCh != nullptr
		&& pCurCh->GetNetworkID() == m_EventInfo.NetworkID
		&& pCurCh->GetServiceID() == m_EventInfo.ServiceID);

	// Split channel number into Major + Minor for webOS superscript style ("11" + "-1")
	String MajorNo, MinorNo;
	if (fMatchesCurCh && pCurCh->GetChannelNo() > 0) {
		TCHAR szNo[32] = {};
		pCurCh->FormatChannelNo(szNo, lengthof(szNo));
		const String fullNo = szNo;
		const size_t dotPos = fullNo.find(_T('.'));
		if (dotPos != String::npos) {
			MajorNo = fullNo.substr(0, dotPos);
			MinorNo = TEXT("-") + fullNo.substr(dotPos + 1);
		} else {
			MajorNo = fullNo;
		}
	}

	const Graphics::TextFlag SingleFlags =
		Graphics::TextFlag::Draw_Antialias | Graphics::TextFlag::Draw_Hinting |
		Graphics::TextFlag::Format_VertCenter | Graphics::TextFlag::Format_NoWrap |
		Graphics::TextFlag::Format_EndEllipsis;

	const int BadgeRowH = std::max(16, static_cast<int>(20.0f * Scale));
	const int MainBottom = Content.bottom - BadgeRowH - std::max(8, static_cast<int>(10.0f * Scale));

	// ==================== LEFT COLUMN: Tight Superscript "11-1" + Channel Logo ====================
	int ActualNumW = 0;
	int LeftY = Content.top;

	if (!MajorNo.empty()) {
		if (Gdiplus::Graphics *pGfx = Canvas.GetNativeGraphics()) {
			const Gdiplus::TextRenderingHint OldHint = pGfx->GetTextRenderingHint();
			pGfx->SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAliasGridFit);

			const Gdiplus::StringFormat *pTypo = Gdiplus::StringFormat::GenericTypographic();
			const float majPx = std::max(26.0f, 44.0f * Scale);
			const float minPx = std::max(15.0f, 25.0f * Scale);
			std::unique_ptr<Gdiplus::FontFamily> pNumFam;
			if (m_TitleFont.lfFaceName[0] != _T('\0')) {
				auto f = std::make_unique<Gdiplus::FontFamily>(m_TitleFont.lfFaceName);
				if (f->GetLastStatus() == Gdiplus::Ok)
					pNumFam = std::move(f);
			}
			if (!pNumFam) {
				auto f = std::make_unique<Gdiplus::FontFamily>(L"Segoe UI");
				if (f->GetLastStatus() == Gdiplus::Ok)
					pNumFam = std::move(f);
			}
			const Gdiplus::FontFamily *pSafeNumFam =
				pNumFam ? pNumFam.get() : Gdiplus::FontFamily::GenericSansSerif();
			Gdiplus::Font majFont(pSafeNumFam, majPx, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
			Gdiplus::Font minFont(pSafeNumFam, minPx, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
			Gdiplus::SolidBrush whiteBr(Gdiplus::Color(255, 250, 252, 255));

			Gdiplus::RectF majBounds, minBounds;
			pGfx->MeasureString(MajorNo.c_str(), -1, &majFont, Gdiplus::PointF(0, 0), pTypo, &majBounds);
			const float baseX = static_cast<float>(Content.left);
			const float baseY = static_cast<float>(LeftY) - 4.0f * Scale;
			pGfx->DrawString(MajorNo.c_str(), -1, &majFont, Gdiplus::PointF(baseX, baseY), pTypo, &whiteBr);

			float totalW = majBounds.Width;
			if (!MinorNo.empty()) {
				pGfx->MeasureString(MinorNo.c_str(), -1, &minFont, Gdiplus::PointF(0, 0), pTypo, &minBounds);
				const float minX = baseX + majBounds.Width + 2.0f * Scale;
				const float minY = baseY + 3.0f * Scale;
				pGfx->DrawString(MinorNo.c_str(), -1, &minFont, Gdiplus::PointF(minX, minY), pTypo, &whiteBr);
				totalW = (minX - baseX) + minBounds.Width;
			}
			ActualNumW = static_cast<int>(std::ceil(totalW));
			LeftY += static_cast<int>(majPx) + std::max(4, static_cast<int>(6.0f * Scale));

			pGfx->SetTextRenderingHint(OldHint);
		}
	}

	const int MinLeftColW = static_cast<int>(64.0f * Scale);
	const int MaxLeftColW = std::max(MinLeftColW, ContentW / 3);
	const int LeftColW = std::clamp(std::max(ActualNumW, MinLeftColW), MinLeftColW, MaxLeftColW);

	// Frameless rounded channel logo below "11-1" (matching webOS thumbnail slot)
	if (m_Style.fShowLogo && LeftY + 22 < MainBottom) {
		const Graphics::CImage *pLogo = fMatchesCurCh
			? GetAppClass().LogoManager.GetChannelLogoImage(*pCurCh, CLogoManager::LOGOTYPE_BIG)
			: GetAppClass().LogoManager.GetAssociatedLogoImage(
				m_EventInfo.NetworkID, m_EventInfo.ServiceID, CLogoManager::LOGOTYPE_BIG);
		if (pLogo != nullptr && pLogo->IsCreated() && pLogo->GetWidth() > 0 && pLogo->GetHeight() > 0) {
			const int AvW = std::min(LeftColW, static_cast<int>(76.0f * Scale));
			const int AvH = std::min(MainBottom - LeftY - 2, static_cast<int>(54.0f * Scale));
			if (AvW > 12 && AvH > 12) {
				int DrawW = AvW;
				int DrawH = ::MulDiv(DrawW, pLogo->GetHeight(), pLogo->GetWidth());
				if (DrawH > AvH) {
					DrawH = AvH;
					DrawW = ::MulDiv(DrawH, pLogo->GetWidth(), pLogo->GetHeight());
				}
				Canvas.DrawImageRoundRect(
					Content.left, LeftY, DrawW, DrawH,
					pLogo, 0, 0, pLogo->GetWidth(), pLogo->GetHeight(),
					6.0f * Scale, 1.0f);
			}
		}
	}

	// ==================== RIGHT CONTENT AREA ====================
	const int BodyX = Content.left + LeftColW + std::max(14, static_cast<int>(20.0f * Scale));
	int CurY = Content.top;

	const int ChFontSize    = std::max(13, static_cast<int>(16.5f * Scale));
	const int TitleFontSize = std::max(14, static_cast<int>(18.5f * Scale));
	const int TimeFontSize  = std::max(11, static_cast<int>(13.5f * Scale));
	const int DescFontSize  = std::max(11, static_cast<int>(14.5f * Scale));

	LOGFONT lf = m_Font; lf.lfWidth = 0;
	lf.lfHeight = -ChFontSize; lf.lfWeight = FW_BOLD;
	Graphics::CFont ChFont(lf);

	lf = m_TitleFont; lf.lfWidth = 0;
	lf.lfHeight = -TitleFontSize; lf.lfWeight = FW_BOLD;
	Graphics::CFont TitleFont(lf);

	lf = m_Font; lf.lfWidth = 0;
	lf.lfHeight = -TimeFontSize; lf.lfWeight = FW_NORMAL;
	Graphics::CFont TimeFont(lf);

	lf.lfHeight = -DescFontSize; lf.lfWeight = FW_NORMAL;
	Graphics::CFont DescFont(lf);

	// Row 1: "CHV HD   DTV [antenna]"
	const int ChRowH = ChFontSize + std::max(3, static_cast<int>(4.0f * Scale));
	if (fMatchesCurCh && BodyX < Content.right) {
		SIZE chSz = {Content.right - BodyX, ChRowH * 2};
		Canvas.GetTextSize(pCurCh->GetName(), ChFont, SingleFlags, &chSz);
		const int ChW = std::min<int>(chSz.cx + static_cast<int>(2.0f * Scale), Content.right - BodyX);
		const RECT rcCh = {BodyX, CurY, BodyX + ChW, CurY + ChRowH};
		Graphics::CBrush ChBrush(Graphics::CColor(248, 250, 255, 255));
		Canvas.DrawText(pCurCh->GetName(), ChFont, rcCh, &ChBrush, SingleFlags);

		// Tiny "DTV" tag + authentic LG webOS A-frame antenna with side radio waves ((A))
		const int TagX = BodyX + ChW + std::max(8, static_cast<int>(10.0f * Scale));
		if (TagX + static_cast<int>(46.0f * Scale) < Content.right) {
			LOGFONT lfDtv = m_Font;
			lfDtv.lfHeight = -std::max(8, static_cast<int>(9.5f * Scale));
			lfDtv.lfWidth = 0;
			lfDtv.lfWeight = FW_BOLD;
			Graphics::CFont DtvFont(lfDtv);
			SIZE dtvSz = {static_cast<int>(48.0f * Scale), ChRowH};
			Canvas.GetTextSize(TEXT("DTV"), DtvFont, SingleFlags, &dtvSz);
			const int DtvW = std::max<int>(dtvSz.cx + static_cast<int>(2.0f * Scale), static_cast<int>(22.0f * Scale));
			const RECT rcDtv = {TagX, CurY, TagX + DtvW, CurY + ChRowH};
			Graphics::CBrush DtvBrush(Graphics::CColor(220, 228, 238, 230));
			Canvas.DrawText(TEXT("DTV"), DtvFont, rcDtv, &DtvBrush, SingleFlags);

			if (Gdiplus::Graphics *pGfx = Canvas.GetNativeGraphics()) {
				const Gdiplus::SmoothingMode OldM = pGfx->GetSmoothingMode();
				pGfx->SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
				const float ax = static_cast<float>(TagX + DtvW) + 8.0f * Scale;
				const float ay = static_cast<float>(CurY) + static_cast<float>(ChRowH) * 0.52f;
				const Gdiplus::Pen ap(Gdiplus::Color(230, 232, 238, 246), std::max(1.0f, 1.15f * Scale));
				const Gdiplus::Pen wp(Gdiplus::Color(200, 224, 232, 242), std::max(0.9f, 1.0f * Scale));
				// A-frame broadcast tower + crossbar
				pGfx->DrawLine(&ap, ax, ay - 3.5f * Scale, ax - 2.6f * Scale, ay + 4.5f * Scale);
				pGfx->DrawLine(&ap, ax, ay - 3.5f * Scale, ax + 2.6f * Scale, ay + 4.5f * Scale);
				pGfx->DrawLine(&ap, ax - 1.6f * Scale, ay + 1.5f * Scale, ax + 1.6f * Scale, ay + 1.5f * Scale);
				// Side radio waves (( )) around tower tip
				const float ty = ay - 3.5f * Scale;
				pGfx->DrawArc(&wp, ax - 3.6f * Scale, ty - 3.2f * Scale, 7.2f * Scale, 6.4f * Scale, 135.0f, 90.0f);
				pGfx->DrawArc(&wp, ax - 3.6f * Scale, ty - 3.2f * Scale, 7.2f * Scale, 6.4f * Scale, 315.0f, 90.0f);
				pGfx->DrawArc(&wp, ax - 6.0f * Scale, ty - 5.2f * Scale, 12.0f * Scale, 10.4f * Scale, 140.0f, 80.0f);
				pGfx->DrawArc(&wp, ax - 6.0f * Scale, ty - 5.2f * Scale, 12.0f * Scale, 10.4f * Scale, 320.0f, 80.0f);
				pGfx->SetSmoothingMode(OldM);
			}
		}
	}
	CurY += ChRowH + std::max(2, static_cast<int>(3.0f * Scale));

	// Row 2: Program title ("Contigo en directo")
	const int TitleRowH = TitleFontSize + std::max(4, static_cast<int>(5.0f * Scale));
	if (!m_EventInfo.EventName.empty() && BodyX < Content.right) {
		const RECT rcTitle = {BodyX, CurY, Content.right, CurY + TitleRowH};
		Graphics::CBrush WhiteBrush(Graphics::CColor(252, 254, 255, 255));
		Canvas.DrawText(m_EventInfo.EventName.c_str(), TitleFont, rcTitle, &WhiteBrush, SingleFlags);
	}
	CurY += TitleRowH + std::max(4, static_cast<int>(6.0f * Scale));

	// Row 3: Time range ("15:30 - 17:30") + subtle progress bar
	const int TimeRowH = TimeFontSize + std::max(3, static_cast<int>(4.0f * Scale));
	int BarLeft = BodyX;
	TCHAR szTimeText[EpgUtil::MAX_EVENT_TIME_LENGTH] = {};
	if (EpgUtil::FormatEventTime(
				m_EventInfo, szTimeText, lengthof(szTimeText),
				EpgUtil::FormatEventTimeFlag::UndecidedText) > 0) {
		SIZE tSz = {Content.right - BodyX, TimeRowH * 2};
		Canvas.GetTextSize(szTimeText, TimeFont, SingleFlags, &tSz);
		const int tW = std::min<int>(tSz.cx + static_cast<int>(6.0f * Scale), (Content.right - BodyX) / 2);
		const RECT rcTime = {BodyX, CurY, BodyX + tW, CurY + TimeRowH};
		Graphics::CBrush TimeBrush(Graphics::CColor(214, 224, 236, 235));
		Canvas.DrawText(szTimeText, TimeFont, rcTime, &TimeBrush, SingleFlags);
		BarLeft = BodyX + tW + std::max(10, static_cast<int>(14.0f * Scale));
	}
	if (m_EventInfo.StartTime.IsValid() && m_EventInfo.Duration > 0 && BarLeft + 40 < Content.right) {
		LibISDB::DateTime CurTime;
		if (LibISDB::GetCurrentEPGTime(&CurTime)) {
			const long long Elapsed = CurTime.DiffSeconds(m_EventInfo.StartTime);
			if (Elapsed >= 0 && Elapsed <= static_cast<long long>(m_EventInfo.Duration)) {
				const int BarW = std::min<int>(Content.right - BarLeft, static_cast<int>(170.0f * Scale));
				const int BarH = std::max(3, static_cast<int>(4.0f * Scale));
				const int BarY = CurY + (TimeRowH - BarH) / 2;
				const float BarR = static_cast<float>(BarH) * 0.5f;
				const RECT rcTrk = {BarLeft, BarY, BarLeft + BarW, BarY + BarH};
				Graphics::CBrush TrkBrush(Graphics::CColor(255, 255, 255, 65));
				Canvas.FillRoundRect(&TrkBrush, rcTrk, BarR);
				const int FillW = static_cast<int>((static_cast<long long>(BarW) * Elapsed) / m_EventInfo.Duration);
				if (FillW > 0) {
					const RECT rcFill = {BarLeft, BarY, std::min(BarLeft + std::max(FillW, BarH), BarLeft + BarW), BarY + BarH};
					Graphics::CBrush FillBrush(Graphics::CColor(246, 250, 255, 245));
					Canvas.FillRoundRect(&FillBrush, rcFill, BarR);
				}
			}
		}
	}
	CurY += TimeRowH + std::max(6, static_cast<int>(8.0f * Scale));

	// Row 4: Clean synopsis text
	if (CurY < MainBottom && BodyX < Content.right) {
		String DescText = m_EventInfo.EventText;
		StringUtility::Trim(DescText, TEXT(" \t\r\n"));
		if (DescText.empty() && !m_EventInfo.ExtendedText.empty()) {
			for (const auto &Ext : m_EventInfo.ExtendedText) {
				String t = Ext.Text;
				StringUtility::Trim(t, TEXT(" \t\r\n"));
				if (!t.empty()) {
					DescText = std::move(t);
					break;
				}
			}
		}
		if (!DescText.empty()) {
			const RECT rcDesc = {BodyX, CurY, Content.right, MainBottom};
			Graphics::CBrush DescBrush(Graphics::CColor(238, 244, 250, 245));
			Canvas.DrawText(
				DescText.c_str(), DescFont, rcDesc, &DescBrush,
				Graphics::TextFlag::Draw_Antialias | Graphics::TextFlag::Draw_Hinting |
				Graphics::TextFlag::Format_EndEllipsis | Graphics::TextFlag::Format_ClipLastLine);
		}
	}

	// ==================== BOTTOM METADATA BADGES ROW (webOS white pill tags!) ====================
	// [HD] [16:9] [1080i] [HE-AAC] [CC] [16]
	{
		struct TagItem {
			String Label;
			Graphics::CColor Bg;
			Graphics::CColor Fg;
		};
		std::vector<TagItem> Tags;
		const Graphics::CColor WhiteBg(246, 249, 252, 246);
		const Graphics::CColor DarkFg(30, 38, 48, 255);

		if (!m_EventInfo.VideoList.empty()) {
			const uint8_t ct = m_EventInfo.VideoList[0].ComponentType;
			const EpgUtil::VideoType vt = EpgUtil::GetVideoType(ct);
			if (vt == EpgUtil::VideoType::HD)
				Tags.push_back({TEXT("HD"), WhiteBg, DarkFg});
			else if (vt == EpgUtil::VideoType::SD)
				Tags.push_back({TEXT("SD"), WhiteBg, DarkFg});

			// Aspect ratio tag (16:9 / 4:3)
			const uint8_t lowNibble = ct & 0x0F;
			if (lowNibble == 0x01)
				Tags.push_back({TEXT("4:3"), WhiteBg, DarkFg});
			else if (lowNibble >= 0x02 && lowNibble <= 0x04)
				Tags.push_back({TEXT("16:9"), WhiteBg, DarkFg});

			// Resolution tag (1080i, 1080p, 720p, 480i, 480p, 4K)
			LPCTSTR pszRes = nullptr;
			switch (ct & 0xF0) {
			case 0x00: if (ct >= 0x01 && ct <= 0x04) pszRes = TEXT("480i"); break;
			case 0x90: if (ct >= 0x91 && ct <= 0x94) pszRes = TEXT("2160p"); break;
			case 0xA0: if (ct >= 0xA1 && ct <= 0xA4) pszRes = TEXT("480p"); break;
			case 0xB0: if (ct >= 0xB1 && ct <= 0xB4) pszRes = TEXT("1080i"); break;
			case 0xC0: if (ct >= 0xC1 && ct <= 0xC4) pszRes = TEXT("720p"); break;
			case 0xE0: if (ct >= 0xE1 && ct <= 0xE4) pszRes = TEXT("1080p"); break;
			}
			if (pszRes != nullptr)
				Tags.push_back({pszRes, WhiteBg, DarkFg});
		}

		// Live audio codec tag (HE-AAC, HE-AAC v2, AAC-LC, AAC-LATM, AC-3)
		String AudioTag;
		bool fHasCC = false;
		const auto *pAnalyzer = GetAppClass().CoreEngine.GetFilter<LibISDB::AnalyzerFilter>();
		const int ServiceIndex = GetAppClass().CoreEngine.GetServiceIndex();
		if (fMatchesCurCh && pAnalyzer != nullptr && ServiceIndex >= 0
				&& pAnalyzer->GetServiceID(ServiceIndex) == m_EventInfo.ServiceID) {
			LibISDB::AnalyzerFilter::ESInfo AudioES;
			const int AudioIdx = GetAppClass().CoreEngine.GetAudioStream();
			if ((AudioIdx >= 0 && pAnalyzer->GetAudioESInfo(ServiceIndex, AudioIdx, &AudioES))
					|| pAnalyzer->GetAudioESInfo(ServiceIndex, 0, &AudioES)) {
				if (AudioES.AACProfileAndLevel != 0xFF) {
					if ((AudioES.AACProfileAndLevel >= 0x30 && AudioES.AACProfileAndLevel <= 0x33)
							|| (AudioES.AACProfileAndLevel >= 0x60 && AudioES.AACProfileAndLevel <= 0x63))
						AudioTag = TEXT("HE-AAC v2");
					else if ((AudioES.AACProfileAndLevel >= 0x2C && AudioES.AACProfileAndLevel <= 0x2F)
							|| (AudioES.AACProfileAndLevel >= 0x58 && AudioES.AACProfileAndLevel <= 0x5B))
						AudioTag = TEXT("HE-AAC");
					else
						AudioTag = TEXT("AAC-LC");
				} else if (AudioES.StreamType == LibISDB::STREAM_TYPE_MPEG4_AUDIO) {
					AudioTag = TEXT("AAC-LATM");
				} else if (AudioES.StreamType == LibISDB::STREAM_TYPE_AAC) {
					AudioTag = TEXT("AAC");
				} else if (AudioES.StreamType == LibISDB::STREAM_TYPE_AC3) {
					AudioTag = TEXT("AC-3");
				} else if (AudioES.StreamType == LibISDB::STREAM_TYPE_DOLBY_DIGITAL_PLUS) {
					AudioTag = TEXT("E-AC-3");
				}
			}
			if (pAnalyzer->GetCaptionESCount(ServiceIndex) > 0)
				fHasCC = true;
		}
		if (AudioTag.empty() && !m_EventInfo.AudioList.empty()) {
			const auto *pMainAudio = m_EventInfo.GetMainAudioInfo();
			if (pMainAudio != nullptr && pMainAudio->StreamContent == 0x06) {
				const uint8_t AType = pMainAudio->ComponentType;
				if (AType == 0x43 || AType == 0x44)
					AudioTag = TEXT("HE-AAC v2");
				else if ((AType >= 0x01 && AType <= 0x09) || (AType >= 0x40 && AType <= 0x47))
					AudioTag = TEXT("HE-AAC");
				else if ((AType >= 0x51 && AType <= 0x59) || (AType >= 0x9F && AType <= 0xA1))
					AudioTag = TEXT("AAC-LC");
			}
		}
		if (!AudioTag.empty())
			Tags.push_back({AudioTag, WhiteBg, DarkFg});
		if (fHasCC)
			Tags.push_back({TEXT("CC"), WhiteBg, DarkFg});

		// Parental Rating badge
		if (m_EventInfo.ParentalRating != 0) {
			const bool fIsJapan = (m_EventInfo.ParentalRatingCountryCode == 0x4A504E);
			TCHAR szRatingBuf[8] = {};
			LPCTSTR pszRating = nullptr;
			Graphics::CColor BackColor(0, 0, 0, 0);
			Graphics::CColor TextColor(255, 255, 255, 255);
			if (fIsJapan && m_EventInfo.ParentalRating >= 0x01 && m_EventInfo.ParentalRating <= 0x0F) {
				const int Age = static_cast<int>(m_EventInfo.ParentalRating) + 3;
				StringFormat(szRatingBuf, TEXT("{}+"), Age);
				pszRating = szRatingBuf;
				BackColor = (Age >= 18) ? Graphics::CColor(30, 30, 34, 245)
					: (Age >= 15) ? Graphics::CColor(237, 28, 36, 245)
					: (Age >= 12) ? Graphics::CColor(247, 148, 29, 245)
					: Graphics::CColor(0, 174, 239, 245);
			} else if (!fIsJapan) {
				switch (m_EventInfo.ParentalRating & 0x0F) {
				case 0x01: pszRating = TEXT("L");  BackColor = Graphics::CColor(0, 166, 81, 245);   break;
				case 0x02: pszRating = TEXT("10"); BackColor = Graphics::CColor(0, 174, 239, 245);  break;
				case 0x03: pszRating = TEXT("12"); BackColor = Graphics::CColor(255, 210, 0, 245);  TextColor = Graphics::CColor(20, 20, 20, 255); break;
				case 0x04: pszRating = TEXT("14"); BackColor = Graphics::CColor(247, 148, 29, 245); break;
				case 0x05: pszRating = TEXT("16"); BackColor = Graphics::CColor(237, 28, 36, 245);  break;
				case 0x06: pszRating = TEXT("18"); BackColor = Graphics::CColor(30, 30, 34, 245);   break;
				}
			}
			if (pszRating != nullptr)
				Tags.push_back({pszRating, BackColor, TextColor});
		}

		if (!Tags.empty()) {
			LOGFONT lfTag = m_TitleFont;
			lfTag.lfHeight = -std::max(9, static_cast<int>(11.5f * Scale));
			lfTag.lfWidth = 0;
			lfTag.lfWeight = FW_BOLD;
			Graphics::CFont TagFont(lfTag);

			const int TagY = Content.bottom - BadgeRowH;
			int TX = Content.left;
			const int PadTX = std::max(5, static_cast<int>(7.0f * Scale));
			const int GapTX = std::max(5, static_cast<int>(7.0f * Scale));

			for (const auto &tag : Tags) {
				SIZE sz = {Content.right - TX, BadgeRowH};
				if (sz.cx <= PadTX * 2)
					break;
				Canvas.GetTextSize(tag.Label.c_str(), TagFont, SingleFlags, &sz);
				const int TW = std::min<int>(std::max<int>(BadgeRowH + 4, sz.cx + PadTX * 2), Content.right - TX);
				const RECT rcT = {TX, TagY, TX + TW, TagY + BadgeRowH};
				Graphics::CBrush bg(tag.Bg);
				Canvas.FillRoundRect(&bg, rcT, 3.0f * Scale);
				Graphics::CBrush fg(tag.Fg);
				Canvas.DrawText(
					tag.Label.c_str(), TagFont, rcT, &fg,
					Graphics::TextFlag::Draw_Antialias | Graphics::TextFlag::Format_HorzCenter |
					Graphics::TextFlag::Format_VertCenter | Graphics::TextFlag::Format_NoWrap | Graphics::TextFlag::Format_NoClip);
				TX += TW + GapTX;

				// Right after "CC" badge, show crisp "Subtítulos" label (matching webOS Photo 4)
				if (tag.Label == TEXT("CC") && TX + static_cast<int>(70.0f * Scale) < Content.right) {
					LPCTSTR pszSubLbl = GetAppClass().LanguageManager.Translate(TEXT("Subtítulos"));
					LOGFONT lfSubL = m_Font;
					lfSubL.lfHeight = -std::max(10, static_cast<int>(12.0f * Scale));
					lfSubL.lfWidth = 0;
					lfSubL.lfWeight = FW_NORMAL;
					Graphics::CFont SubLFont(lfSubL);
					SIZE subSz = {Content.right - TX, BadgeRowH};
					Canvas.GetTextSize(pszSubLbl, SubLFont, SingleFlags, &subSz);
					const RECT rcSubL = {TX, TagY, std::min<int>(TX + subSz.cx + 6, Content.right), TagY + BadgeRowH};
					Graphics::CBrush SubLBrush(Graphics::CColor(235, 242, 250, 242));
					Canvas.DrawText(pszSubLbl, SubLFont, rcSubL, &SubLBrush, SingleFlags);
					TX = rcSubL.right + GapTX;
				}
			}
		}
	}
}


} // namespace TVTest
