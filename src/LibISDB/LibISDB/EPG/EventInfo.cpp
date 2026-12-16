/*
  LibISDB
  Copyright(c) 2017-2020 DBCTRADO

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

/**
 @file   EventInfo.cpp
 @brief  番組情報
 @author DBCTRADO
*/


#include "../LibISDBPrivate.hpp"
#include "EventInfo.hpp"
#include "../Utilities/Sort.hpp"
#include <atomic>
#include "../Base/DebugDef.hpp"


namespace LibISDB
{


bool EventInfo::operator == (const EventInfo &rhs) const noexcept
{
	return IsEqual(rhs)
		&& (Type == rhs.Type)
		&& (UpdatedTime == rhs.UpdatedTime)
		&& (SourceID == rhs.SourceID);
}


bool EventInfo::IsEqual(const EventInfo &Op) const noexcept
{
	return (NetworkID == Op.NetworkID)
		&& (TransportStreamID == Op.TransportStreamID)
		&& (ServiceID == Op.ServiceID)
		&& (EventID == Op.EventID)
		&& (StartTime.IsValid() == Op.StartTime.IsValid())
		&& ((!StartTime.IsValid() || (StartTime == Op.StartTime)))
		&& (Duration == Op.Duration)
		&& (RunningStatus == Op.RunningStatus)
		&& (FreeCAMode == Op.FreeCAMode)
		&& (EventName == Op.EventName)
		&& (EventText == Op.EventText)
		&& (ExtendedText == Op.ExtendedText)
		&& (VideoList == Op.VideoList)
		&& (AudioList == Op.AudioList)
		&& (ContentNibble == Op.ContentNibble)
		&& (ParentalRating == Op.ParentalRating)
		&& (ParentalRatingCountryCode == Op.ParentalRatingCountryCode)
		&& (EventGroupList == Op.EventGroupList)
		&& (IsCommonEvent == Op.IsCommonEvent)
		&& ((!IsCommonEvent || (CommonEvent == Op.CommonEvent)));
}


bool EventInfo::HasBasic() const noexcept
{
	return !!(Type & TypeFlag::Basic);
}


bool EventInfo::HasExtended() const noexcept
{
	return !!(Type & TypeFlag::Extended);
}


bool EventInfo::IsPresent() const noexcept
{
	return !!(Type & TypeFlag::Present);
}


bool EventInfo::IsFollowing() const noexcept
{
	return !!(Type & TypeFlag::Following);
}


bool EventInfo::IsPresentFollowing() const noexcept
{
	return !!(Type & (TypeFlag::Present | TypeFlag::Following));
}


bool EventInfo::IsDatabase() const noexcept
{
	return !!(Type & TypeFlag::Database);
}


bool EventInfo::GetStartTime(ReturnArg<DateTime> Time) const
{
	if (!Time)
		return false;

	Time = StartTime;

	return Time->IsValid();
}


bool EventInfo::GetEndTime(ReturnArg<DateTime> Time) const
{
	if (!Time)
		return false;

	if (StartTime.IsValid()) {
		Time = StartTime;
		if (Time->OffsetSeconds(Duration))
			return true;
	}

	Time->Reset();

	return false;
}


bool EventInfo::GetStartTimeUTC(ReturnArg<DateTime> Time) const
{
	if (!Time)
		return false;

	if (StartTime.IsValid()) {
		if (EPGTimeToUTCTime(StartTime, Time))
			return true;
	}

	Time->Reset();

	return false;
}


bool EventInfo::GetEndTimeUTC(ReturnArg<DateTime> Time) const
{
	if (!Time)
		return false;

	DateTime EndTime;

	if (GetEndTime(&EndTime) && EPGTimeToUTCTime(EndTime, Time))
		return true;

	Time->Reset();

	return false;
}


bool EventInfo::GetStartTimeLocal(ReturnArg<DateTime> Time) const
{
	if (!Time)
		return false;

	if (StartTime.IsValid()) {
		if (EPGTimeToLocalTime(StartTime, Time))
			return true;
	}

	Time->Reset();

	return false;
}


bool EventInfo::GetEndTimeLocal(ReturnArg<DateTime> Time) const
{
	if (!Time)
		return false;

	DateTime EndTime;

	if (GetEndTime(&EndTime) && EPGTimeToLocalTime(EndTime, Time))
		return true;

	Time->Reset();

	return false;
}


bool EventInfo::GetConcatenatedExtendedText(ReturnArg<String> Text) const
{
	if (!Text)
		return false;

	Text->clear();

	for (auto it = ExtendedText.begin(); it != ExtendedText.end(); ++it) {
		if (!it->Description.empty()) {
			*Text += it->Description;
			*Text += LIBISDB_STR(LIBISDB_NEWLINE);
		}

		if (!it->Text.empty()) {
			*Text += it->Text;
			if (it + 1 != ExtendedText.end())
				*Text += LIBISDB_STR(LIBISDB_NEWLINE);
		}
	}

	return true;
}


size_t EventInfo::GetConcatenatedExtendedTextLength() const
{
	static const size_t NewLineLength = std::size(LIBISDB_STR(LIBISDB_NEWLINE)) - 1;
	size_t Length = 0;

	for (auto it = ExtendedText.begin(); it != ExtendedText.end(); ++it) {
		if (!it->Description.empty()) {
			Length += it->Description.length();
			Length += NewLineLength;
		}

		if (!it->Text.empty()) {
			Length += it->Text.length();
			if (it + 1 != ExtendedText.end())
				Length += NewLineLength;
		}
	}

	return Length;
}


int EventInfo::GetMainAudioIndex() const
{
	for (size_t i = 0; i < AudioList.size(); i++) {
		if (AudioList[i].MainComponentFlag)
			return static_cast<int>(i);
	}
	// ABNT NBR 15602-2 / ARIB: primary audio component_tag is 0x10
	for (size_t i = 0; i < AudioList.size(); i++) {
		if (AudioList[i].ComponentTag == 0x10)
			return static_cast<int>(i);
	}
	return -1;
}


const EventInfo::AudioInfo * EventInfo::GetMainAudioInfo() const
{
	if (AudioList.empty())
		return nullptr;

	const int MainAudioIndex = GetMainAudioIndex();
	if (MainAudioIndex >= 0)
		return &AudioList[MainAudioIndex];

	return &AudioList[0];
}




namespace
{

std::atomic<int> g_EPGTimeOffsetMinutes{EPG_TIME_OFFSET_AUTO};

} // namespace


void SetEPGTimeOffsetMinutes(int OffsetMinutes) noexcept
{
	if ((OffsetMinutes == EPG_TIME_OFFSET_AUTO)
			|| ((OffsetMinutes >= -14 * 60) && (OffsetMinutes <= 14 * 60))) {
		g_EPGTimeOffsetMinutes.store(OffsetMinutes, std::memory_order_release);
	}
}


int GetEPGTimeOffsetMinutes() noexcept
{
	return g_EPGTimeOffsetMinutes.load(std::memory_order_acquire);
}


// EPGの日時(放送基準時刻)からUTCに変換する
bool EPGTimeToUTCTime(const DateTime &EPGTime, ReturnArg<DateTime> UTCTime)
{
	if (!UTCTime)
		return false;

	if (!EPGTime.IsValid()) {
		UTCTime->Reset();
		return false;
	}

	UTCTime = EPGTime;

	const int OffsetMinutes = g_EPGTimeOffsetMinutes.load(std::memory_order_acquire);
	if (OffsetMinutes != EPG_TIME_OFFSET_AUTO) {
		if (UTCTime->OffsetSeconds(-static_cast<long>(OffsetMinutes) * 60L))
			return true;
	} else {
		if (UTCTime->ToUTC())
			return true;
	}

	UTCTime->Reset();

	return false;
}


// UTCからEPGの日時(放送基準時刻)に変換する
bool UTCTimeToEPGTime(const DateTime &UTCTime, ReturnArg<DateTime> EPGTime)
{
	if (!EPGTime)
		return false;

	if (!UTCTime.IsValid()) {
		EPGTime->Reset();
		return false;
	}

	EPGTime = UTCTime;

	const int OffsetMinutes = g_EPGTimeOffsetMinutes.load(std::memory_order_acquire);
	if (OffsetMinutes != EPG_TIME_OFFSET_AUTO) {
		if (EPGTime->OffsetSeconds(static_cast<long>(OffsetMinutes) * 60L))
			return true;
	} else {
		if (EPGTime->ToLocal())
			return true;
	}

	EPGTime->Reset();

	return false;
}


// EPGの日時(放送基準時刻)からPCローカル日時に変換する
bool EPGTimeToLocalTime(const DateTime &EPGTime, ReturnArg<DateTime> LocalTime)
{
	if (!LocalTime)
		return false;

	if (EPGTime.IsValid()) {
		const int OffsetMinutes = g_EPGTimeOffsetMinutes.load(std::memory_order_acquire);
		if (OffsetMinutes != EPG_TIME_OFFSET_AUTO) {
			DateTime UTCTime;
			if (EPGTimeToUTCTime(EPGTime, &UTCTime) && UTCTime.ToLocal()) {
				LocalTime = UTCTime;
				return true;
			}
		}
		LocalTime = EPGTime;
		return true;
	}

	LocalTime->Reset();

	return false;
}


// 現在の日時をEPGの日時(放送基準時刻)で取得する
bool GetCurrentEPGTime(ReturnArg<DateTime> Time)
{
	if (!Time)
		return false;

	const int OffsetMinutes = g_EPGTimeOffsetMinutes.load(std::memory_order_acquire);
	if (OffsetMinutes != EPG_TIME_OFFSET_AUTO) {
		DateTime NowUTC;
		if (NowUTC.NowUTC() && UTCTimeToEPGTime(NowUTC, Time))
			return true;
	}

	if (Time->NowLocal())
		return true;

	Time->Reset();

	return false;
}


// 拡張テキストを取得する
bool GetEventExtendedTextList(const DescriptorBlock *pDescBlock, ReturnArg<EventExtendedTextList> List)
{
	if (!List)
		return false;

	List->clear();

	if (pDescBlock == nullptr)
		return false;

	std::vector<const ExtendedEventDescriptor *> DescList;
	pDescBlock->EnumDescriptors<ExtendedEventDescriptor>(
		[&](const ExtendedEventDescriptor *pDesc) {
			DescList.push_back(pDesc);
		});
	if (DescList.empty())
		return false;

	// descriptor_number 順にソートする
	InsertionSort(DescList,
		[](const ExtendedEventDescriptor *pDesc1, const ExtendedEventDescriptor *pDesc2) {
			return pDesc1->GetDescriptorNumber() < pDesc2->GetDescriptorNumber();
		});

	struct ItemInfo {
		uint8_t DescriptorNumber;
		const ARIBString *pDescription;
		const ARIBString *pData1;
		const ARIBString *pData2;
	};
	std::vector<ItemInfo> ItemList;
	for (auto e : DescList) {
		for (int j = 0; j < e->GetItemCount(); j++) {
			const ExtendedEventDescriptor::ItemInfo *pItem = e->GetItem(j);
			if (pItem == nullptr)
				continue;
			if (!pItem->Description.empty()) {
				// 新規項目
				ItemInfo Item;
				Item.DescriptorNumber = e->GetDescriptorNumber();
				Item.pDescription = &pItem->Description;
				Item.pData1 = &pItem->ItemChar;
				Item.pData2 = nullptr;
				ItemList.push_back(Item);
			} else if (!ItemList.empty()) {
				// 前の項目の続き
				ItemInfo &Item = ItemList[ItemList.size() - 1];
				if ((Item.DescriptorNumber == e->GetDescriptorNumber() - 1)
						&& (Item.pData2 == nullptr)) {
					Item.pData2 = &pItem->ItemChar;
				}
			}
		}
	}

	List->resize(ItemList.size());
	for (size_t i = 0; i < ItemList.size(); i++) {
		EventExtendedTextItem &Item = (*List)[i];
		Item.Description = *ItemList[i].pDescription;
		Item.Text = *ItemList[i].pData1;
		if (ItemList[i].pData2 != nullptr)
			Item.Text += *ItemList[i].pData2;
	}

	// ISDB-Tb / DVB extended_event_descriptor trailing text_char
	ARIBString TrailingText;
	for (auto e : DescList) {
		if (!e->GetText().empty())
			TrailingText += e->GetText();
	}
	if (!TrailingText.empty()) {
		EventExtendedTextItem &Item = List->emplace_back();
		Item.Text = std::move(TrailingText);
	}

	return !List->empty();
}


static void CanonicalizeExtendedText(const String &Src, ReturnArg<String> Dst)
{
	for (auto it = Src.begin(); it != Src.end();) {
		if (*it == LIBISDB_CHAR('\r')) {
			*Dst += LIBISDB_STR(LIBISDB_NEWLINE);
			++it;
			if (it == Src.end())
				break;
			if (*it == LIBISDB_CHAR('\n'))
				++it;
		} else {
			Dst->push_back(*it);
			++it;
		}
	}
}


bool GetEventExtendedTextList(
	const DescriptorBlock *pDescBlock,
	ARIBStringDecoder &StringDecoder, ARIBStringDecoder::DecodeFlag DecodeFlags,
	ReturnArg<EventInfo::ExtendedTextInfoList> List)
{
	EventExtendedTextList TextList;

	if (!GetEventExtendedTextList(pDescBlock, &TextList))
		return false;

	List->clear();
	List->reserve(TextList.size());

	String Buffer;

	for (auto const &e : TextList) {
		EventInfo::ExtendedTextInfo &Text = List->emplace_back();
		StringDecoder.Decode(e.Description, &Text.Description, DecodeFlags);
		if (StringDecoder.Decode(e.Text, &Buffer, DecodeFlags))
			CanonicalizeExtendedText(Buffer, &Text.Text);
	}

	return true;
}


bool GetConcatenatedEventExtendedText(
	const EventExtendedTextList &List, ARIBStringDecoder &StringDecoder,
	ARIBStringDecoder::DecodeFlag DecodeFlags, ReturnArg<String> Text)
{
	if (!Text)
		return false;

	Text->clear();

	String Buffer;

	for (auto &e : List) {
		if (StringDecoder.Decode(e.Description, &Buffer, DecodeFlags)) {
			*Text += Buffer;
			*Text += LIBISDB_STR(LIBISDB_NEWLINE);
		}

		if (StringDecoder.Decode(e.Text, &Buffer, DecodeFlags)) {
			CanonicalizeExtendedText(Buffer, Text);
			*Text += LIBISDB_STR(LIBISDB_NEWLINE);
		}
	}

	return true;
}


bool GetEventExtendedText(
	const DescriptorBlock *pDescBlock, ARIBStringDecoder &StringDecoder,
	ARIBStringDecoder::DecodeFlag DecodeFlags, ReturnArg<String> Text)
{
	EventExtendedTextList List;

	if (!GetEventExtendedTextList(pDescBlock, &List))
		return false;
	return GetConcatenatedEventExtendedText(List, StringDecoder, DecodeFlags, Text);
}


} // namespace LibISDB
