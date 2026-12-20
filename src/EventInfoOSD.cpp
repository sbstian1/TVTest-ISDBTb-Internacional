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
				Badges.push_back({TEXT("Dual"), Graphics::CColor(65, 85, 110, 220)});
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


} // namespace TVTest
