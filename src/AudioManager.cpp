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
#include "AppMain.h"
#include "AudioManager.h"
#include <algorithm>
#include <utility>
#include "Common/DebugDef.h"


namespace TVTest
{


int CAudioManager::GetAudioCount() const
{
	LibISDB::BlockLock Lock(m_Lock);

	return static_cast<int>(m_AudioList.size());
}


bool CAudioManager::GetAudioInfo(int Index, AudioInfo *pInfo) const
{
	LibISDB::BlockLock Lock(m_Lock);

	if (Index < 0 || static_cast<size_t>(Index) >= m_AudioList.size() || pInfo == nullptr)
		return false;

	*pInfo = m_AudioList[Index];

	return true;
}


bool CAudioManager::GetAudioList(AudioList *pList) const
{
	if (pList == nullptr)
		return false;

	LibISDB::BlockLock Lock(m_Lock);

	*pList = m_AudioList;

	return true;
}


int CAudioManager::FindAudioInfoByID(IDType ID) const
{
	LibISDB::BlockLock Lock(m_Lock);

	for (auto it = m_AudioList.begin(); it != m_AudioList.end(); ++it) {
		if (it->ID == ID)
			return static_cast<int>(std::distance(m_AudioList.begin(), it));
	}

	return -1;
}


int CAudioManager::GetDefaultAudio(AudioSelectInfo *pSelectInfo) const
{
	LibISDB::BlockLock Lock(m_Lock);

	if (m_AudioList.empty())
		return -1;

	const CAudioOptions &AudioOptions = GetAppClass().AudioOptions;

	auto NormalizeISO639LanguageCode = [](DWORD Code) -> DWORD {
		switch (Code) {
		case 0x65736C: // esl -> spa
			return 0x737061;
		case 0x667265: // fre -> fra
			return 0x667261;
		case 0x676572: // ger -> deu
			return 0x646575;
		case 0x636869: // chi -> zho
			return 0x7A686F;
		default:
			return Code;
		}
	};

	auto IsAuxiliaryAudio = [](const AudioInfo &Info) -> bool {
		switch (Info.ComponentType) {
		case 0x40: // HE-AAC pure AD
		case 0x41: // HE-AAC HoH
		case 0x42: // HE-AAC mixed AD
		case 0x45: // HE-AAC v2 pure AD
		case 0x46: // HE-AAC v2 HoH
		case 0x47: // HE-AAC v2 mixed AD
		case 0x9F: // AAC-LC pure AD
		case 0xA0: // AAC-LC HoH
		case 0xA1: // AAC-LC mixed AD
			return true;
		default:
			return false;
		}
	};

	if (AudioOptions.GetEnableLanguagePriority()) {
		const CAudioOptions::AudioLanguageList &PriorityList = AudioOptions.GetLanguagePriority();

		if (!PriorityList.empty()) {
			for (auto const &Priority : PriorityList) {
				const DWORD PriorityLang = NormalizeISO639LanguageCode(Priority.Language);
				// Pass 0: prefer normal (non-AD / non-HoH) audio track; Pass 1: allow auxiliary tracks
				for (int Pass = 0; Pass < 2; ++Pass) {
					for (auto itAudio = m_AudioList.begin(); itAudio != m_AudioList.end(); ++itAudio) {
						if ((Pass == 0) == IsAuxiliaryAudio(*itAudio))
							continue;
						if ((itAudio->Language == Priority.Language
									|| NormalizeISO639LanguageCode(itAudio->Language) == PriorityLang)
								&& itAudio->DualMono != DualMonoMode::Both) {
							if (!Priority.fSub
									|| itAudio != m_AudioList.begin()
									|| itAudio->DualMono == CAudioManager::DualMonoMode::Sub) {
								if (pSelectInfo != nullptr) {
									pSelectInfo->ID = itAudio->ID;
									pSelectInfo->DualMono = itAudio->DualMono;
								}
								return static_cast<int>(std::distance(m_AudioList.begin(), itAudio));
							}
						}
					}
				}
			}
		}
	}

	// ABNT NBR 15602-2: primary audio stream uses component_tag 0x10;
	// if absent, prefer the first normal (non-AD / non-HoH) stream over auxiliary audio.
	int DefaultIndex = -1;
	for (size_t i = 0; i < m_AudioList.size(); ++i) {
		if (m_AudioList[i].ComponentTag == 0x10 && m_AudioList[i].DualMono != DualMonoMode::Sub && m_AudioList[i].DualMono != DualMonoMode::Both) {
			DefaultIndex = static_cast<int>(i);
			break;
		}
	}
	if (DefaultIndex < 0) {
		for (size_t i = 0; i < m_AudioList.size(); ++i) {
			if (!IsAuxiliaryAudio(m_AudioList[i]) && m_AudioList[i].DualMono != DualMonoMode::Sub && m_AudioList[i].DualMono != DualMonoMode::Both) {
				DefaultIndex = static_cast<int>(i);
				break;
			}
		}
	}
	if (DefaultIndex < 0)
		DefaultIndex = 0;

	if (pSelectInfo != nullptr) {
		const AudioInfo &Info = m_AudioList[DefaultIndex];

		pSelectInfo->ID = Info.ID;
		if (Info.IsDualMono()) {
			if (m_SelectedAudio.DualMono != DualMonoMode::Invalid)
				pSelectInfo->DualMono = m_SelectedAudio.DualMono;
			else
				pSelectInfo->DualMono = DualMonoMode::Main;
		} else {
			pSelectInfo->DualMono = DualMonoMode::Invalid;
		}
	}

	return DefaultIndex;
}


bool CAudioManager::GetAudioSelectInfoByID(
	IDType ID, AudioSelectInfo *pSelectInfo) const
{
	if (pSelectInfo == nullptr)
		return false;

	LibISDB::BlockLock Lock(m_Lock);

	const int Index = FindAudioInfoByID(ID);
	if (Index < 0)
		return false;

	const AudioInfo &Info = m_AudioList[Index];

	pSelectInfo->ID = ID;
	if (Info.IsDualMono()) {
		if (m_SelectedAudio.DualMono != DualMonoMode::Invalid)
			pSelectInfo->DualMono = m_SelectedAudio.DualMono;
		else
			pSelectInfo->DualMono = DualMonoMode::Main;
	} else {
		pSelectInfo->DualMono = DualMonoMode::Invalid;
	}

	return true;
}


void CAudioManager::SetSelectedAudio(const AudioSelectInfo *pSelectInfo)
{
	LibISDB::BlockLock Lock(m_Lock);

	if (pSelectInfo != nullptr) {
		m_SelectedAudio = *pSelectInfo;
	} else {
		m_SelectedAudio.Reset();
	}
}


bool CAudioManager::GetSelectedAudio(AudioSelectInfo *pSelectInfo) const
{
	BlockLock Lock(m_Lock);

	if (pSelectInfo != nullptr)
		*pSelectInfo = m_SelectedAudio;
	return m_SelectedAudio.ID != ID_INVALID;
}


int CAudioManager::FindSelectedAudio() const
{
	LibISDB::BlockLock Lock(m_Lock);

	if (m_SelectedAudio.ID == ID_INVALID)
		return -1;

	for (auto it = m_AudioList.begin(); it != m_AudioList.end(); ++it) {
		if (it->ID == m_SelectedAudio.ID
				&& it->DualMono == m_SelectedAudio.DualMono)
			return static_cast<int>(std::distance(m_AudioList.begin(), it));
	}

	return -1;
}


void CAudioManager::SetSelectedID(IDType ID)
{
	LibISDB::BlockLock Lock(m_Lock);

	m_SelectedAudio.ID = ID;
}


CAudioManager::IDType CAudioManager::GetSelectedID() const
{
	LibISDB::BlockLock Lock(m_Lock);

	return m_SelectedAudio.ID;
}


bool CAudioManager::SetSelectedDualMonoMode(DualMonoMode Mode)
{
	if (!CheckEnumRange(Mode))
		return false;

	LibISDB::BlockLock Lock(m_Lock);

	m_SelectedAudio.DualMono = Mode;

	return true;
}


CAudioManager::DualMonoMode CAudioManager::GetSelectedDualMonoMode() const
{
	LibISDB::BlockLock Lock(m_Lock);

	return m_SelectedAudio.DualMono;
}


bool CAudioManager::FindPureAudioDescription(uint16_t *pPID, uint8_t *pStreamType) const
{
	const CAppMain &App = GetAppClass();
	const LibISDB::AnalyzerFilter *pAnalyzer =
		App.CoreEngine.GetFilter<LibISDB::AnalyzerFilter>();
	if (pAnalyzer == nullptr)
		return false;

	const int ServiceIndex = App.CoreEngine.GetServiceIndex();
	if (ServiceIndex < 0)
		return false;

	LibISDB::AnalyzerFilter::ESInfoList AudioESList;
	if (!pAnalyzer->GetAudioESList(ServiceIndex, &AudioESList) || AudioESList.size() < 2)
		return false;

	const LibISDB::ViewerFilter *pViewer =
		App.CoreEngine.GetFilter<LibISDB::ViewerFilter>();
	const uint16_t MainPID = pViewer != nullptr ? pViewer->GetAudioPID() : LibISDB::PID_INVALID;

	// ABNT NBR 15602-2 / 15603-2: receiver-mixed (pure) Audio Description uses:
	// - component_type 0x40 (HE-AAC pure AD), 0x45 (HE-AAC v2 pure AD), 0x9F (AAC-LC pure AD)
	// - or PMT ISO 639 audio_type == 0x03 (visual impaired commentary)
	// Exclude pre-mixed AD (0x42, 0x47, 0xA1) and Hard-of-Hearing (0x41, 0x46, 0xA0).
	auto IsPureADComponentType = [](uint8_t Type) -> bool {
		return Type == 0x40 || Type == 0x45 || Type == 0x9F;
	};
	auto IsPreMixedOrHoH = [](uint8_t Type) -> bool {
		return Type == 0x41 || Type == 0x42 || Type == 0x46 || Type == 0x47
			|| Type == 0xA0 || Type == 0xA1;
	};

	LibISDB::BlockLock Lock(m_Lock);
	for (const auto &ES : AudioESList) {
		if (ES.PID == LibISDB::PID_INVALID || ES.PID == MainPID)
			continue;

		uint8_t CompType = ES.AACType;
		if (CompType == LibISDB::COMPONENT_TYPE_INVALID && ES.ComponentTag != LibISDB::COMPONENT_TAG_INVALID) {
			for (const auto &Info : m_AudioList) {
				if (Info.ComponentTag == ES.ComponentTag && Info.ComponentType != 0) {
					CompType = Info.ComponentType;
					break;
				}
			}
		}

		if (IsPreMixedOrHoH(CompType))
			continue;

		if (IsPureADComponentType(CompType) || ES.AudioType == 0x03) {
			if (pPID != nullptr)
				*pPID = ES.PID;
			if (pStreamType != nullptr)
				*pStreamType = ES.StreamType;
			return true;
		}
	}

	return false;
}


void CAudioManager::Reset()
{
	LibISDB::BlockLock Lock(m_Lock);

	if (m_CurTransportStreamID != 0 && m_CurTransportStreamID != LibISDB::TRANSPORT_STREAM_ID_INVALID
			&& m_CurServiceID != 0 && m_CurServiceID != LibISDB::SERVICE_ID_INVALID
			&& m_SelectedAudio.ID != ID_INVALID) {
		ServiceAudioSelectInfo Info;
		Info.SelectedAudio = m_SelectedAudio;
		Info.EventID = m_CurEventID;
		const ServiceMapKey Key{m_CurSpace, m_CurChannelIndex, m_CurNetworkID, m_CurTransportStreamID, m_CurServiceID};
		auto Result = m_ServiceAudioSelectMap.emplace(Key, Info);
		if (!Result.second)
			Result.first->second = Info;
	}

	m_AudioComponentList.clear();
	m_AudioStreamLanguageList.clear();
	m_AudioStreamTypeList.clear();
	m_EventAudioList.clear();
	m_AudioList.clear();
	m_SelectedAudio.Reset();
	m_CurSpace = -1;
	m_CurChannelIndex = -1;
	m_CurNetworkID = 0;
	m_CurTransportStreamID = LibISDB::TRANSPORT_STREAM_ID_INVALID;
	m_CurServiceID = LibISDB::SERVICE_ID_INVALID;
	m_CurEventID = LibISDB::EVENT_ID_INVALID;
}


bool CAudioManager::OnServiceUpdated()
{
	// PMT の情報から音声のリストを作成
	LibISDB::BlockLock Lock(m_Lock);
	const CCoreEngine &Engine = GetAppClass().CoreEngine;
	const LibISDB::AnalyzerFilter *pAnalyzer = Engine.GetFilter<LibISDB::AnalyzerFilter>();

	if (pAnalyzer == nullptr)
		return false;

	const int StreamCount = Engine.GetAudioStreamCount();
	const int ServiceIndex = Engine.GetServiceIndex();

	AudioComponentList ComponentList;
	std::vector<DWORD> LanguageList;
	std::vector<BYTE> TypeList;
	LibISDB::AnalyzerFilter::ESInfoList AudioESList;
	const bool fHasAudioESList = pAnalyzer->GetAudioESList(ServiceIndex, &AudioESList);

	ComponentList.resize(StreamCount);
	LanguageList.resize(StreamCount, 0);
	TypeList.resize(StreamCount, LibISDB::COMPONENT_TYPE_INVALID);
	for (int i = 0; i < StreamCount; i++) {
		ComponentList[i] = MakeID(i, pAnalyzer->GetAudioComponentTag(ServiceIndex, i));
		if (fHasAudioESList && i < static_cast<int>(AudioESList.size())) {
			LanguageList[i] = AudioESList[i].LanguageCode;
			TypeList[i] = AudioESList[i].AACType;
		}
	}

	int Space = -1;
	int ChannelIndex = -1;
	const LibISDB::BonDriverSourceFilter *pSourceFilter =
		Engine.GetFilter<LibISDB::BonDriverSourceFilter>();
	if (pSourceFilter != nullptr && pSourceFilter->IsIBonDriver2()) {
		const uint32_t CurSpace = pSourceFilter->GetCurSpace();
		const uint32_t CurChannel = pSourceFilter->GetCurChannel();
		if (CurSpace != LibISDB::BonDriverSourceFilter::SPACE_INVALID
				&& CurChannel != LibISDB::BonDriverSourceFilter::CHANNEL_INVALID) {
			Space = static_cast<int>(CurSpace);
			ChannelIndex = static_cast<int>(CurChannel);
		}
	}
	const WORD NetworkID =
		(pAnalyzer->GetNetworkID() != LibISDB::NETWORK_ID_INVALID) ? pAnalyzer->GetNetworkID() : 0;
	const WORD TransportStreamID = Engine.GetTransportStreamID();
	const WORD ServiceID = Engine.GetServiceID();
	const bool fServiceChanged =
		Space != m_CurSpace
		|| ChannelIndex != m_CurChannelIndex
		|| NetworkID != m_CurNetworkID
		|| TransportStreamID != m_CurTransportStreamID
		|| ServiceID != m_CurServiceID;

	if (m_AudioComponentList == ComponentList
			&& m_AudioStreamLanguageList == LanguageList
			&& m_AudioStreamTypeList == TypeList) {
		if (!fServiceChanged)
			return false;
		m_EventAudioList.clear();
		MakeAudioList();
	} else {
		m_AudioComponentList = std::move(ComponentList);
		m_AudioStreamLanguageList = std::move(LanguageList);
		m_AudioStreamTypeList = std::move(TypeList);
		if (fServiceChanged)
			m_EventAudioList.clear();
		MakeAudioList();
	}

	if (fServiceChanged) {
		if (m_CurTransportStreamID != 0 && m_CurTransportStreamID != LibISDB::TRANSPORT_STREAM_ID_INVALID
				&& m_CurServiceID != 0 && m_CurServiceID != LibISDB::SERVICE_ID_INVALID
				&& m_SelectedAudio.ID != ID_INVALID) {
			ServiceAudioSelectInfo Info;
			Info.SelectedAudio = m_SelectedAudio;
			Info.EventID = m_CurEventID;
			const ServiceMapKey OldKey{m_CurSpace, m_CurChannelIndex, m_CurNetworkID, m_CurTransportStreamID, m_CurServiceID};
			auto Result = m_ServiceAudioSelectMap.emplace(OldKey, Info);
			if (!Result.second)
				Result.first->second = Info;
		}

		m_CurSpace = Space;
		m_CurChannelIndex = ChannelIndex;
		m_CurNetworkID = NetworkID;
		m_CurTransportStreamID = TransportStreamID;
		m_CurServiceID = ServiceID;
		m_CurEventID = LibISDB::EVENT_ID_INVALID;

		SetSelectedAudio(nullptr);

		if (TransportStreamID != 0 && TransportStreamID != LibISDB::TRANSPORT_STREAM_ID_INVALID
				&& ServiceID != 0 && ServiceID != LibISDB::SERVICE_ID_INVALID) {
			const ServiceMapKey NewKey{Space, ChannelIndex, NetworkID, TransportStreamID, ServiceID};
			auto it = m_ServiceAudioSelectMap.find(NewKey);
			if (it != m_ServiceAudioSelectMap.end()) {
				m_SelectedAudio = it->second.SelectedAudio;
				m_CurEventID = it->second.EventID;
			}
		}
	} else {
		// 選択されていたIDのストリームが無くなったらリセット
		if (m_SelectedAudio.ID != ID_INVALID) {
			if (std::ranges::find(
						m_AudioComponentList,
						m_SelectedAudio.ID) == m_AudioComponentList.end())
				SetSelectedAudio(nullptr);
		}
	}

	return true;
}


bool CAudioManager::OnEventUpdated()
{
	// EIT の情報から音声のリストを作成
	LibISDB::BlockLock Lock(m_Lock);
	const CCoreEngine &Engine = GetAppClass().CoreEngine;
	const LibISDB::AnalyzerFilter *pAnalyzer = Engine.GetFilter<LibISDB::AnalyzerFilter>();
	AudioList EventAudioList;

	if (pAnalyzer != nullptr) {
		LibISDB::AnalyzerFilter::EventAudioList EITAudioList;

		pAnalyzer->GetEventAudioList(Engine.GetServiceIndex(), &EITAudioList);

		for (auto const &EventAudio : EITAudioList) {
			AudioInfo Audio1;

			Audio1.ComponentType = EventAudio.ComponentType;
			Audio1.ComponentTag = EventAudio.ComponentTag;
			if (Audio1.IsDualMono()) {
				Audio1.DualMono = DualMonoMode::Main;
				Audio1.fMultiLingual =
					EventAudio.ESMultiLingualFlag &&
					EventAudio.LanguageCode != EventAudio.LanguageCode2;
			} else {
				Audio1.DualMono = DualMonoMode::Invalid;
				Audio1.fMultiLingual = false;
			}
			Audio1.Language = EventAudio.LanguageCode;
			Audio1.Language2 = 0;
			String::size_type DelimiterPos = EventAudio.Text.find(TEXT('\r'));
			if (DelimiterPos == String::npos)
				Audio1.Text = EventAudio.Text;
			else
				Audio1.Text = EventAudio.Text.substr(0, DelimiterPos);

			EventAudioList.push_back(Audio1);

			if (Audio1.IsDualMono()) {
				AudioInfo Audio2;

				Audio2.ComponentType = EventAudio.ComponentType;
				Audio2.ComponentTag = EventAudio.ComponentTag;
				Audio2.DualMono = DualMonoMode::Sub;
				Audio2.fMultiLingual = Audio1.fMultiLingual;
				Audio2.Language =
					EventAudio.ESMultiLingualFlag ?
					EventAudio.LanguageCode2 : EventAudio.LanguageCode;
				Audio2.Language2 = 0;
				if (DelimiterPos != String::npos) {
					DelimiterPos++;
					if (DelimiterPos < EventAudio.Text.length()
							&& EventAudio.Text[DelimiterPos] == TEXT('\n'))
						DelimiterPos++;
					Audio2.Text = EventAudio.Text.substr(DelimiterPos);
				}

				EventAudioList.push_back(Audio2);

				Audio1.DualMono = DualMonoMode::Both;
				Audio1.Language2 = Audio2.Language;
				if (DelimiterPos != String::npos) {
					Audio1.Text += TEXT('+');
					Audio1.Text += Audio2.Text;
				} else {
					Audio1.Text.clear();
				}

				EventAudioList.push_back(Audio1);
			}
		}
	}

	bool fChanged = false;

	const WORD EventID = Engine.GetEventID();
	if (EventID != LibISDB::EVENT_ID_INVALID && m_CurEventID != EventID) {
		if (m_CurEventID != LibISDB::EVENT_ID_INVALID) {
			SetSelectedAudio(nullptr);
			fChanged = true;
		}
		m_CurEventID = EventID;
	}

	if (m_EventAudioList != EventAudioList) {
		m_EventAudioList = std::move(EventAudioList);
		MakeAudioList();
		fChanged = true;
	}

	return fChanged;
}


void CAudioManager::MakeAudioList()
{
	// PMT と EIT の情報を統合して音声のリストを作成
	m_AudioList.clear();

	for (size_t i = 0; i < m_AudioComponentList.size(); i++) {
		const IDType ID = m_AudioComponentList[i];
		const BYTE ComponentTag = IDToComponentTag(ID);
		bool fFound = false;

		if (ComponentTag != LibISDB::COMPONENT_TAG_INVALID) {
			for (size_t j = 0; j < m_EventAudioList.size(); j++) {
				const AudioInfo &Info = m_EventAudioList[j];

				if (Info.ComponentTag == ComponentTag) {
					const DWORD PMTLang =
						(i < m_AudioStreamLanguageList.size()) ? m_AudioStreamLanguageList[i] : 0;
					AudioInfo &Added = m_AudioList.emplace_back(Info);
					Added.ID = ID;
					if ((Added.Language == 0 || Added.Language == 0x756E64) && PMTLang != 0)
						Added.Language = PMTLang;
					if (Info.IsDualMono()) {
						AudioInfo &Sub = m_AudioList.emplace_back(m_EventAudioList[j + 1]);
						Sub.ID = ID;
						if ((Sub.Language == 0 || Sub.Language == 0x756E64) && PMTLang != 0)
							Sub.Language = PMTLang;
						AudioInfo &Both = m_AudioList.emplace_back(m_EventAudioList[j + 2]);
						Both.ID = ID;
						if ((Both.Language == 0 || Both.Language == 0x756E64) && PMTLang != 0)
							Both.Language = PMTLang;
					}
					fFound = true;
					break;
				}
			}
		}

		if (!fFound) {
			AudioInfo Info;

			Info.ID = ID;
			Info.ComponentTag = ComponentTag;
			Info.ComponentType =
				(i < m_AudioStreamTypeList.size()) ? m_AudioStreamTypeList[i] : LibISDB::COMPONENT_TYPE_INVALID;
			Info.fMultiLingual = false;
			Info.Language = (i < m_AudioStreamLanguageList.size()) ? m_AudioStreamLanguageList[i] : 0;
			Info.Language2 = 0;

			if (Info.IsDualMono()) {
				Info.DualMono = DualMonoMode::Main;
				m_AudioList.push_back(Info);

				AudioInfo InfoSub = Info;
				InfoSub.DualMono = DualMonoMode::Sub;
				m_AudioList.push_back(InfoSub);

				AudioInfo InfoBoth = Info;
				InfoBoth.DualMono = DualMonoMode::Both;
				InfoBoth.Language2 = Info.Language;
				m_AudioList.push_back(InfoBoth);
			} else {
				Info.DualMono = DualMonoMode::Invalid;
				m_AudioList.push_back(Info);
			}
		}
	}
}


} // namespace TVTest
