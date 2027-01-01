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
 @file   AnalyzerFilter.cpp
 @brief  解析フィルタ
 @author DBCTRADO
*/


#include "../LibISDBPrivate.hpp"
#include "AnalyzerFilter.hpp"
#include "../Utilities/Sort.hpp"
#include "../Base/DebugDef.hpp"


namespace LibISDB
{


AnalyzerFilter::AnalyzerFilter()
{
	Reset();
}


void AnalyzerFilter::Reset()
{
	BlockLock Lock(m_FilterLock);

	// 全テーブルアンマップ
	m_PIDMapManager.UnmapAllTargets();

	m_TransportStreamID = TRANSPORT_STREAM_ID_INVALID;
	m_NetworkID = NETWORK_ID_INVALID;

	m_PATUpdated = false;
	m_SDTUpdated = false;
	m_NITUpdated = false;
#ifdef LIBISDB_ANALYZER_FILTER_EIT_SUPPORT
	m_EITUpdated = false;
#endif
	m_PendingEventList.clear();

	m_TOTInterpolation.PCRPID = PID_INVALID;

	m_ServiceList.clear();
	m_SDTServiceList.clear();
	m_SDTStreamMap.clear();
	m_NetworkStreamList.clear();
	m_NITInfo.Reset();
	m_EMMPIDList.clear();

	// PATテーブルPIDマップ追加
	m_PIDMapManager.MapTarget(PID_PAT, PSITableBase::CreateWithHandler<PATTable>(&AnalyzerFilter::OnPATSection, this));
	// NITテーブルPIDマップ追加
	m_PIDMapManager.MapTarget(PID_NIT, PSITableBase::CreateWithHandler<NITMultiTable>(&AnalyzerFilter::OnNITSection, this));
	// SDTテーブルPIDマップ追加
	m_PIDMapManager.MapTarget(PID_SDT, PSITableBase::CreateWithHandler<SDTTableSet>(&AnalyzerFilter::OnSDTSection, this));
	// BITテーブルPIDマップ追加
	m_PIDMapManager.MapTarget(PID_BIT, PSITableBase::CreateWithHandler<BITMultiTable>(&AnalyzerFilter::OnBITSection, this));
#ifdef LIBISDB_ANALYZER_FILTER_EIT_SUPPORT
	// H-EITテーブルPIDマップ追加
	m_PIDMapManager.MapTarget(PID_HEIT, PSITableBase::CreateWithHandler<EITPfActualTable>(&AnalyzerFilter::OnEITSection, this));
#ifdef LIBISDB_ANALYZER_FILTER_L_EIT_SUPPORT
	// M-EIT / L-EITテーブルPIDマップ追加
	m_PIDMapManager.MapTarget(PID_MEIT, PSITableBase::CreateWithHandler<EITPfActualTable>(&AnalyzerFilter::OnEITSection, this));
	m_PIDMapManager.MapTarget(PID_LEIT, PSITableBase::CreateWithHandler<EITPfActualTable>(&AnalyzerFilter::OnEITSection, this));
#endif
#endif
	// CATテーブルPIDマップ追加
	m_PIDMapManager.MapTarget(PID_CAT, PSITableBase::CreateWithHandler<CATTable>(&AnalyzerFilter::OnCATSection, this));
	// TOTテーブルPIDマップ追加
	m_PIDMapManager.MapTarget(PID_TOT, PSITableBase::CreateWithHandler<TOTTable>(&AnalyzerFilter::OnTOTSection, this));
}


bool AnalyzerFilter::ReceiveData(DataStream *pData)
{
	PendingEventList EventList;

	{
		BlockLock Lock(m_FilterLock);

		if (pData->Is<TSPacket>())
			m_PIDMapManager.StorePacketStream(pData);

		OutputData(pData);

		if (!m_PendingEventList.empty())
			EventList.swap(m_PendingEventList);
	}

	// 保留されていたイベントを発生順に通知する
	// (上流のフィルタのロックも解放された後に通知されるように、
	//  ストリーミングスレッドの OutputData() が全て戻るまで遅延させる)
	if (!EventList.empty()) {
		CallAfterOutput(
			[this, List = std::move(EventList)]() {
				SendPendingEvents(List);
			});
	}

	return true;
}


void AnalyzerFilter::QueuePendingEvent(PendingEventType Type, uint16_t ServiceID)
{
	m_PendingEventList.push_back(PendingEvent{Type, ServiceID});
}


void AnalyzerFilter::SendPendingEvents(const PendingEventList &List)
{
	for (const PendingEvent &Event : List) {
		switch (Event.Type) {
		case PendingEventType::PATUpdated:
			m_EventListenerList.CallEventListener(&EventListener::OnPATUpdated, this);
			break;
		case PendingEventType::PMTUpdated:
			m_EventListenerList.CallEventListener(&EventListener::OnPMTUpdated, this, Event.ServiceID);
			break;
		case PendingEventType::SDTUpdated:
			m_EventListenerList.CallEventListener(&EventListener::OnSDTUpdated, this);
			break;
		case PendingEventType::NITUpdated:
			m_EventListenerList.CallEventListener(&EventListener::OnNITUpdated, this);
			break;
		case PendingEventType::BITUpdated:
			m_EventListenerList.CallEventListener(&EventListener::OnBITUpdated, this);
			break;
		case PendingEventType::EITUpdated:
			m_EventListenerList.CallEventListener(&EventListener::OnEITUpdated, this);
			break;
		case PendingEventType::CATUpdated:
			m_EventListenerList.CallEventListener(&EventListener::OnCATUpdated, this);
			break;
		case PendingEventType::TOTUpdated:
			m_EventListenerList.CallEventListener(&EventListener::OnTOTUpdated, this);
			break;
		}
	}
}


int AnalyzerFilter::GetServiceCount() const
{
	BlockLock Lock(m_FilterLock);

	return static_cast<int>(m_ServiceList.size());
}


uint16_t AnalyzerFilter::GetServiceID(int Index) const
{
	BlockLock Lock(m_FilterLock);

	uint16_t ServiceID = SERVICE_ID_INVALID;

	if (Index < 0) {
		if (Is1SegStream()) {
			uint16_t MinPID = 0xFFFF;
			size_t MinIndex = 0;
			for (size_t i = 0; i < m_ServiceList.size(); i++) {
				if (Is1SegService(static_cast<int>(i))
						&& (m_ServiceList[i].PMTPID < MinPID)) {
					MinPID = m_ServiceList[i].PMTPID;
					MinIndex = i;
				}
			}
			if ((MinPID == 0xFFFF) || !m_ServiceList[MinIndex].IsPMTAcquired)
				return SERVICE_ID_INVALID;
			ServiceID = m_ServiceList[MinIndex].ServiceID;
		} else {
			if (m_ServiceList.empty() || !m_ServiceList[0].IsPMTAcquired)
				return SERVICE_ID_INVALID;
			ServiceID = m_ServiceList[0].ServiceID;
		}
	} else if (static_cast<size_t>(Index) < m_ServiceList.size()) {
		ServiceID = m_ServiceList[Index].ServiceID;
	}

	return ServiceID;
}


int AnalyzerFilter::GetServiceIndexByID(uint16_t ServiceID) const
{
	BlockLock Lock(m_FilterLock);

	for (size_t Index = 0; Index < m_ServiceList.size(); Index++) {
		if (m_ServiceList[Index].ServiceID == ServiceID)
			return static_cast<int>(Index);
	}

	return -1;
}


bool AnalyzerFilter::GetServiceInfo(int Index, ReturnArg<ServiceInfo> Info) const
{
	BlockLock Lock(m_FilterLock);

	if (!Info || (static_cast<unsigned int>(Index) >= m_ServiceList.size()))
		return false;

	*Info = m_ServiceList[Index];

	return true;
}


bool AnalyzerFilter::GetServiceInfoByID(uint16_t ServiceID, ReturnArg<ServiceInfo> Info) const
{
	BlockLock Lock(m_FilterLock);

	return GetServiceInfo(GetServiceIndexByID(ServiceID), Info);
}


bool AnalyzerFilter::IsServicePMTAcquired(int Index) const
{
	BlockLock Lock(m_FilterLock);

	if (static_cast<unsigned int>(Index) >= m_ServiceList.size())
		return false;

	return m_ServiceList[Index].IsPMTAcquired;
}


bool AnalyzerFilter::Is1SegService(int Index) const
{
	BlockLock Lock(m_FilterLock);

	if (static_cast<unsigned int>(Index) >= m_ServiceList.size())
		return false;

	if (Is1SegPMTPID(m_ServiceList[Index].PMTPID))
		return true;

	const uint16_t ServiceID = m_ServiceList[Index].ServiceID;
	return std::find(
		m_NITInfo.PartialReceptionServiceList.begin(),
		m_NITInfo.PartialReceptionServiceList.end(),
		ServiceID) != m_NITInfo.PartialReceptionServiceList.end();
}


uint16_t AnalyzerFilter::GetPMTPID(int Index) const
{
	BlockLock Lock(m_FilterLock);

	if (static_cast<unsigned int>(Index) >= m_ServiceList.size())
		return PID_INVALID;

	return m_ServiceList[Index].PMTPID;
}


int AnalyzerFilter::GetESCount(int Index) const
{
	BlockLock Lock(m_FilterLock);

	if (static_cast<unsigned int>(Index) >= m_ServiceList.size())
		return 0;

	return static_cast<int>(m_ServiceList[Index].ESList.size());
}


bool AnalyzerFilter::GetESList(int Index, ReturnArg<ESInfoList> List) const
{
	if (!List)
		return false;

	BlockLock Lock(m_FilterLock);

	if (static_cast<unsigned int>(Index) >= m_ServiceList.size())
		return false;

	*List = m_ServiceList[Index].ESList;

	return true;
}


bool AnalyzerFilter::GetESInfo(int Index, int ESIndex, ReturnArg<ESInfo> Info) const
{
	if (!Info)
		return false;

	BlockLock Lock(m_FilterLock);

	if ((static_cast<unsigned int>(Index) >= m_ServiceList.size())
			|| (static_cast<unsigned int>(ESIndex) >= m_ServiceList[Index].ESList.size()))
		return false;

	*Info = m_ServiceList[Index].ESList[ESIndex];

	return true;
}


int AnalyzerFilter::GetVideoESCount(int Index) const
{
	BlockLock Lock(m_FilterLock);

	if (static_cast<unsigned int>(Index) >= m_ServiceList.size())
		return 0;

	return static_cast<int>(m_ServiceList[Index].VideoESList.size());
}


bool AnalyzerFilter::GetVideoESList(int Index, ReturnArg<ESInfoList> ESList) const
{
	if (!ESList)
		return false;

	BlockLock Lock(m_FilterLock);

	if (static_cast<unsigned int>(Index) >= m_ServiceList.size())
		return false;

	*ESList = m_ServiceList[Index].VideoESList;

	return true;
}


bool AnalyzerFilter::GetVideoESInfo(int Index, int VideoIndex, ReturnArg<ESInfo> Info) const
{
	if (!Info)
		return false;

	BlockLock Lock(m_FilterLock);

	if ((static_cast<unsigned int>(Index) >= m_ServiceList.size())
			|| (static_cast<unsigned int>(VideoIndex) >= m_ServiceList[Index].VideoESList.size()))
		return false;

	*Info = m_ServiceList[Index].VideoESList[VideoIndex];

	return true;
}


uint16_t AnalyzerFilter::GetVideoESPID(int Index, int VideoIndex) const
{
	BlockLock Lock(m_FilterLock);

	if ((static_cast<unsigned int>(Index) >= m_ServiceList.size())
			|| (static_cast<unsigned int>(VideoIndex) >= m_ServiceList[Index].VideoESList.size()))
		return PID_INVALID;

	return m_ServiceList[Index].VideoESList[VideoIndex].PID;
}


uint8_t AnalyzerFilter::GetVideoStreamType(int Index, int VideoIndex) const
{
	BlockLock Lock(m_FilterLock);

	if ((static_cast<unsigned int>(Index) >= m_ServiceList.size())
			|| (static_cast<unsigned int>(VideoIndex) >= m_ServiceList[Index].VideoESList.size()))
		return STREAM_TYPE_INVALID;

	return m_ServiceList[Index].VideoESList[VideoIndex].StreamType;
}


uint8_t AnalyzerFilter::GetVideoComponentTag(int Index, int VideoIndex) const
{
	BlockLock Lock(m_FilterLock);

	if ((static_cast<unsigned int>(Index) >= m_ServiceList.size())
			|| (static_cast<unsigned int>(VideoIndex) >= m_ServiceList[Index].VideoESList.size()))
		return COMPONENT_TAG_INVALID;

	return m_ServiceList[Index].VideoESList[VideoIndex].ComponentTag;
}


int AnalyzerFilter::GetVideoIndexByComponentTag(int Index, uint8_t ComponentTag) const
{
	BlockLock Lock(m_FilterLock);

	if (static_cast<unsigned int>(Index) >= m_ServiceList.size())
		return -1;

	for (size_t i = 0; i < m_ServiceList[Index].VideoESList.size(); i++) {
		if (m_ServiceList[Index].VideoESList[i].ComponentTag == ComponentTag)
			return (int)i;
	}

	return -1;
}


int AnalyzerFilter::GetAudioESCount(int Index) const
{
	BlockLock Lock(m_FilterLock);

	if (static_cast<unsigned int>(Index) >= m_ServiceList.size())
		return 0;

	return static_cast<int>(m_ServiceList[Index].AudioESList.size());
}


bool AnalyzerFilter::GetAudioESList(int Index, ReturnArg<ESInfoList> ESList) const
{
	if (!ESList)
		return false;

	BlockLock Lock(m_FilterLock);

	if (static_cast<unsigned int>(Index) >= m_ServiceList.size())
		return false;

	*ESList = m_ServiceList[Index].AudioESList;

	return true;
}


bool AnalyzerFilter::GetAudioESInfo(int Index, int AudioIndex, ReturnArg<ESInfo> Info) const
{
	if (!Info)
		return false;

	BlockLock Lock(m_FilterLock);

	if ((static_cast<unsigned int>(Index) >= m_ServiceList.size())
			|| (static_cast<unsigned int>(AudioIndex) >= m_ServiceList[Index].AudioESList.size()))
		return false;

	*Info = m_ServiceList[Index].AudioESList[AudioIndex];

	return true;
}


uint16_t AnalyzerFilter::GetAudioESPID(int Index, int AudioIndex) const
{
	BlockLock Lock(m_FilterLock);

	if ((static_cast<unsigned int>(Index) >= m_ServiceList.size())
			|| (static_cast<unsigned int>(AudioIndex) >= m_ServiceList[Index].AudioESList.size()))
		return PID_INVALID;

	return m_ServiceList[Index].AudioESList[AudioIndex].PID;
}


uint8_t AnalyzerFilter::GetAudioStreamType(int Index, int AudioIndex) const
{
	BlockLock Lock(m_FilterLock);

	if ((static_cast<unsigned int>(Index) >= m_ServiceList.size())
			|| (static_cast<unsigned int>(AudioIndex) >= m_ServiceList[Index].AudioESList.size()))
		return STREAM_TYPE_INVALID;

	return m_ServiceList[Index].AudioESList[AudioIndex].StreamType;
}


uint8_t AnalyzerFilter::GetAudioComponentTag(int Index, int AudioIndex) const
{
	BlockLock Lock(m_FilterLock);

	if ((static_cast<unsigned int>(Index) >= m_ServiceList.size())
			|| (static_cast<unsigned int>(AudioIndex) >= m_ServiceList[Index].AudioESList.size()))
		return COMPONENT_TAG_INVALID;

	return m_ServiceList[Index].AudioESList[AudioIndex].ComponentTag;
}


int AnalyzerFilter::GetAudioIndexByComponentTag(int Index, uint8_t ComponentTag) const
{
	BlockLock Lock(m_FilterLock);

	if (static_cast<unsigned int>(Index) < m_ServiceList.size()) {
		for (size_t i = 0; i < m_ServiceList[Index].AudioESList.size(); i++) {
			if (m_ServiceList[Index].AudioESList[i].ComponentTag == ComponentTag)
				return static_cast<int>(i);
		}
	}

	return -1;
}


#ifdef LIBISDB_ANALYZER_FILTER_EIT_SUPPORT


uint8_t AnalyzerFilter::GetVideoComponentType(int Index) const
{
	BlockLock Lock(m_FilterLock);

	if (static_cast<unsigned int>(Index) < m_ServiceList.size()) {
		const DescriptorBlock *pDescBlock = GetHEITItemDesc(Index);
		if (pDescBlock != nullptr) {
			const ComponentDescriptor *pComponentDesc = pDescBlock->GetDescriptor<ComponentDescriptor>();
			if (pComponentDesc != nullptr)
				return pComponentDesc->GetComponentType();
		}
#ifdef LIBISDB_ANALYZER_FILTER_L_EIT_SUPPORT
		pDescBlock = GetLEITItemDesc(Index);
		if (pDescBlock != nullptr) {
			const ComponentDescriptor *pComponentDesc = pDescBlock->GetDescriptor<ComponentDescriptor>();
			if (pComponentDesc != nullptr)
				return pComponentDesc->GetComponentType();
		}
#endif
	}

	return COMPONENT_TYPE_INVALID;
}


uint8_t AnalyzerFilter::GetAudioComponentType(int Index, int AudioIndex) const
{
	BlockLock Lock(m_FilterLock);

	if ((static_cast<unsigned int>(Index) < m_ServiceList.size())
			&& (static_cast<unsigned int>(AudioIndex) < m_ServiceList[Index].AudioESList.size())) {
		const uint8_t ComponentTag = m_ServiceList[Index].AudioESList[AudioIndex].ComponentTag;
		const DescriptorBlock *pDescBlock = GetHEITItemDesc(Index);
		if (pDescBlock != nullptr) {
			const AudioComponentDescriptor *pAudioDesc =
				GetAudioComponentDescByComponentTag(pDescBlock, ComponentTag);
			if (pAudioDesc != nullptr)
				return pAudioDesc->GetComponentType();
		}
#ifdef LIBISDB_ANALYZER_FILTER_L_EIT_SUPPORT
		pDescBlock = GetLEITItemDesc(Index);
		if (pDescBlock != nullptr) {
			const AudioComponentDescriptor *pAudioDesc =
				GetAudioComponentDescByComponentTag(pDescBlock, ComponentTag);
			if (pAudioDesc != nullptr)
				return pAudioDesc->GetComponentType();
		}
#endif
		// Fallback to PMT AAC_descriptor (0x7C) AAC_type (ABNT NBR 15603-2 8.3.51)
		const uint8_t AACType = m_ServiceList[Index].AudioESList[AudioIndex].AACType;
		if (AACType != COMPONENT_TYPE_INVALID)
			return AACType;
	}

	return COMPONENT_TYPE_INVALID;
}


bool AnalyzerFilter::GetAudioComponentText(int Index, int AudioIndex, ReturnArg<String> Text) const
{
	if (!Text)
		return false;

	BlockLock Lock(m_FilterLock);

	if ((static_cast<unsigned int>(Index) < m_ServiceList.size())
			&& (static_cast<unsigned int>(AudioIndex) < m_ServiceList[Index].AudioESList.size())) {
		const uint8_t ComponentTag = m_ServiceList[Index].AudioESList[AudioIndex].ComponentTag;
		const DescriptorBlock *pDescBlock = GetHEITItemDesc(Index);
		if (pDescBlock != nullptr) {
			const AudioComponentDescriptor *pAudioDesc =
				GetAudioComponentDescByComponentTag(pDescBlock, ComponentTag);
			if (pAudioDesc != nullptr) {
				ARIBString String;
				if (pAudioDesc->GetText(&String))
					return m_StringDecoder.Decode(String, Text);
			}
		}
#ifdef LIBISDB_ANALYZER_FILTER_L_EIT_SUPPORT
		pDescBlock = GetLEITItemDesc(Index);
		if (pDescBlock != nullptr) {
			const AudioComponentDescriptor *pAudioDesc =
				GetAudioComponentDescByComponentTag(pDescBlock, ComponentTag);
			if (pAudioDesc != nullptr) {
				ARIBString String;
				if (pAudioDesc->GetText(&String))
					return m_StringDecoder.Decode(String, Text);
			}
		}
#endif
	}

	Text->clear();

	return false;
}


#endif // LIBISDB_ANALYZER_FILTER_EIT_SUPPORT


int AnalyzerFilter::GetCaptionESCount(int Index) const
{
	BlockLock Lock(m_FilterLock);

	if (static_cast<unsigned int>(Index) >= m_ServiceList.size())
		return 0;
	return (int)m_ServiceList[Index].CaptionESList.size();
}


uint16_t AnalyzerFilter::GetCaptionESPID(int Index, int CaptionIndex) const
{
	BlockLock Lock(m_FilterLock);

	if ((static_cast<unsigned int>(Index) >= m_ServiceList.size())
			|| (static_cast<unsigned int>(CaptionIndex) >= m_ServiceList[Index].CaptionESList.size()))
		return PID_INVALID;

	return m_ServiceList[Index].CaptionESList[CaptionIndex].PID;
}


int AnalyzerFilter::GetDataCarrouselESCount(int Index) const
{
	BlockLock Lock(m_FilterLock);

	if (static_cast<unsigned int>(Index) >= m_ServiceList.size())
		return 0;

	return static_cast<int>(m_ServiceList[Index].DataCarrouselESList.size());
}


uint16_t AnalyzerFilter::GetDataCarrouselESPID(int Index, int DataCarrouselIndex) const
{
	BlockLock Lock(m_FilterLock);

	if ((static_cast<unsigned int>(Index) >= m_ServiceList.size())
			|| (static_cast<unsigned int>(DataCarrouselIndex) >= m_ServiceList[Index].DataCarrouselESList.size()))
		return PID_INVALID;

	return m_ServiceList[Index].DataCarrouselESList[DataCarrouselIndex].PID;
}


uint16_t AnalyzerFilter::GetPCRPID(int Index) const
{
	BlockLock Lock(m_FilterLock);

	if (static_cast<unsigned int>(Index) >= m_ServiceList.size())
		return PID_INVALID;

	return m_ServiceList[Index].PCRPID;
}


uint64_t AnalyzerFilter::GetPCRTimeStamp(int Index) const
{
	BlockLock Lock(m_FilterLock);

	const uint16_t PCRPID = GetPCRPID(Index);

	if (PCRPID != PID_INVALID) {
		const PCRTable *pPCRTable =
			dynamic_cast<const PCRTable *>(m_PIDMapManager.GetMapTarget(PCRPID));
		if (pPCRTable != nullptr) {
			return pPCRTable->GetPCRTimeStamp();
		}
	}

	return PCR_INVALID;
}


bool AnalyzerFilter::GetServiceName(int Index, ReturnArg<String> Name) const
{
	if (!Name)
		return false;

	BlockLock Lock(m_FilterLock);

	if (static_cast<unsigned int>(Index) >= m_ServiceList.size())
		return false;

	*Name = m_ServiceList[Index].ServiceName;

	return true;
}


uint8_t AnalyzerFilter::GetServiceType(int Index) const
{
	BlockLock Lock(m_FilterLock);

	if (static_cast<unsigned int>(Index) >= m_ServiceList.size())
		return SERVICE_TYPE_INVALID;

	return m_ServiceList[Index].ServiceType;
}


uint16_t AnalyzerFilter::GetLogoID(int Index) const
{
	BlockLock Lock(m_FilterLock);

	if (static_cast<unsigned int>(Index) >= m_ServiceList.size())
		return LOGO_ID_INVALID;

	return m_ServiceList[Index].LogoID;
}


bool AnalyzerFilter::GetServiceEmergencyInfo(int Index, ReturnArg<ServiceInfo::EmergencyInfo> Info) const
{
	if (!Info)
		return false;

	BlockLock Lock(m_FilterLock);

	if (static_cast<unsigned int>(Index) >= m_ServiceList.size())
		return false;

	Info = m_ServiceList[Index].Emergency;
	return true;
}


bool AnalyzerFilter::GetServiceCopyControlInfo(
	int Index, ReturnArg<ServiceInfo::CopyControlInfo> Info, uint8_t *pSource) const
{
	if (!Info)
		return false;

	BlockLock Lock(m_FilterLock);

	if (static_cast<unsigned int>(Index) >= m_ServiceList.size())
		return false;

	const ServiceInfo &Svc = m_ServiceList[Index];

	// ABNT NBR 15603-2 / ARIB STD-B10 priority: PMT > EIT > SDT (informational metadata)
	if (Svc.PMTCopyControl.HasAny()) {
		*Info = Svc.PMTCopyControl;
		if (pSource != nullptr)
			*pSource = 1;
		return true;
	}

#ifdef LIBISDB_ANALYZER_FILTER_EIT_SUPPORT
	ServiceInfo::CopyControlInfo EITCopy;
	const DescriptorBlock *pEITDesc = GetHEITItemDesc(Index, false);
#ifdef LIBISDB_ANALYZER_FILTER_L_EIT_SUPPORT
	if (pEITDesc == nullptr)
		pEITDesc = GetLEITItemDesc(Index, false);
#endif
	if (pEITDesc != nullptr) {
		ExtractCopyControlFromDescriptorBlock(pEITDesc, &EITCopy);
		if (EITCopy.HasAny()) {
			*Info = EITCopy;
			if (pSource != nullptr)
				*pSource = 2;
			return true;
		}
	}
#endif

	if (Svc.SDTCopyControl.HasAny()) {
		*Info = Svc.SDTCopyControl;
		if (pSource != nullptr)
			*pSource = 3;
		return true;
	}

	*Info = ServiceInfo::CopyControlInfo();
	if (pSource != nullptr)
		*pSource = 0;
	return false;
}


void AnalyzerFilter::ExtractCopyControlFromDescriptorBlock(
	const DescriptorBlock *pDescBlock, ServiceInfo::CopyControlInfo *pInfo)
{
	if (pInfo == nullptr)
		return;
	*pInfo = ServiceInfo::CopyControlInfo();
	if (pDescBlock == nullptr)
		return;

	if (const DigitalCopyControlDescriptor *pCopyDesc =
			pDescBlock->GetDescriptor<DigitalCopyControlDescriptor>();
			pCopyDesc != nullptr) {
		pInfo->HasDigitalCopyControl = true;
		pInfo->DigitalRecordingControlData = pCopyDesc->GetDigitalRecordingControlData();
		pInfo->CopyControlType = pCopyDesc->GetCopyControlType();
		pInfo->APSControlData = pCopyDesc->GetAPSControlData();
	}

	if (const ContentAvailabilityDescriptor *pAvailDesc =
			pDescBlock->GetDescriptor<ContentAvailabilityDescriptor>();
			pAvailDesc != nullptr) {
		pInfo->HasContentAvailability = true;
		pInfo->CopyRestrictionMode = pAvailDesc->GetCopyRestrictionMode();
		pInfo->ImageConstraintToken = pAvailDesc->GetImageConstraintToken();
		pInfo->RetentionMode = pAvailDesc->GetRetentionMode();
		pInfo->RetentionState = pAvailDesc->GetRetentionState();
		pInfo->EncryptionMode = pAvailDesc->GetEncryptionMode();
	}
}


void AnalyzerFilter::ExtractEmergencyFromDescriptorBlock(
	const DescriptorBlock *pDescBlock, std::vector<ServiceInfo::EmergencyInfo> *pList)
{
	if (pDescBlock == nullptr || pList == nullptr)
		return;

	pDescBlock->EnumDescriptors<EmergencyInformationDescriptor>(
		[pList](const EmergencyInformationDescriptor *pEmergDesc) {
			for (int i = 0; i < pEmergDesc->GetServiceCount(); i++) {
				EmergencyInformationDescriptor::ServiceInfo Svc;
				if (pEmergDesc->GetServiceInfo(i, &Svc) && Svc.StartEndFlag) {
					ServiceInfo::EmergencyInfo Entry;
					Entry.IsActive = true;
					Entry.SignalLevel = Svc.SignalLevel;
					Entry.FromPMT = false;
					Entry.ServiceID = Svc.ServiceID;
					Entry.AreaCodeList = Svc.AreaCodeList;
					pList->push_back(std::move(Entry));
				}
			}
		});
}


void AnalyzerFilter::ApplyNITEmergencyFallback()
{
	for (ServiceInfo &Service : m_ServiceList) {
		if (Service.Emergency.FromPMT)
			continue;

		Service.Emergency = ServiceInfo::EmergencyInfo();
		for (const auto &Entry : m_NITInfo.EmergencyList) {
			if (Entry.IsActive && Entry.ServiceID == Service.ServiceID) {
				Service.Emergency = Entry;
				break;
			}
		}
	}
}


uint16_t AnalyzerFilter::GetTransportStreamID() const
{
	BlockLock Lock(m_FilterLock);

	return m_TransportStreamID;
}


uint16_t AnalyzerFilter::GetNetworkID() const
{
	BlockLock Lock(m_FilterLock);

	return m_NetworkID;
}


uint8_t AnalyzerFilter::GetBroadcastingID() const
{
	BlockLock Lock(m_FilterLock);

	return m_NITInfo.BroadcastingID;
}


bool AnalyzerFilter::GetNetworkName(ReturnArg<String> Name) const
{
	if (!Name)
		return false;

	BlockLock Lock(m_FilterLock);

	*Name = m_NITInfo.NetworkName;

	return true;
}


uint8_t AnalyzerFilter::GetRemoteControlKeyID() const
{
	BlockLock Lock(m_FilterLock);

	return m_NITInfo.RemoteControlKeyID;
}


bool AnalyzerFilter::GetTSName(ReturnArg<String> Name) const
{
	if (!Name)
		return false;

	BlockLock Lock(m_FilterLock);

	*Name = m_NITInfo.TSName;

	return true;
}


bool AnalyzerFilter::GetServiceList(ReturnArg<ServiceList> List) const
{
	if (!List)
		return false;

	BlockLock Lock(m_FilterLock);

	*List = m_ServiceList;

	return true;
}


bool AnalyzerFilter::GetSDTServiceList(ReturnArg<SDTServiceList> List) const
{
	if (!List)
		return false;

	BlockLock Lock(m_FilterLock);

	*List = m_SDTServiceList;

	return true;
}


bool AnalyzerFilter::GetSDTStreamList(ReturnArg<SDTStreamList> List) const
{
	if (!List)
		return false;

	BlockLock Lock(m_FilterLock);

	List->clear();
	List->reserve(m_SDTStreamMap.size());

	for (auto const &e : m_SDTStreamMap)
		List->push_back(e.second);

	return true;
}


bool AnalyzerFilter::GetNetworkStreamList(ReturnArg<NetworkStreamList> List) const
{
	if (!List)
		return false;

	BlockLock Lock(m_FilterLock);

	*List = m_NetworkStreamList;

	return true;
}


bool AnalyzerFilter::IsPATUpdated() const
{
	BlockLock Lock(m_FilterLock);

	return m_PATUpdated;
}


bool AnalyzerFilter::IsSDTUpdated() const
{
	BlockLock Lock(m_FilterLock);

	return m_SDTUpdated;
}


bool AnalyzerFilter::IsNITUpdated() const
{
	BlockLock Lock(m_FilterLock);

	return m_NITUpdated;
}


#ifdef LIBISDB_ANALYZER_FILTER_EIT_SUPPORT
bool AnalyzerFilter::IsEITUpdated() const
{
	BlockLock Lock(m_FilterLock);

	return m_EITUpdated;
}
#endif


bool AnalyzerFilter::IsSDTComplete() const
{
	BlockLock Lock(m_FilterLock);

	if (!m_SDTUpdated || !m_NITUpdated)
		return false;

	for (auto const &e : m_NetworkStreamList) {
		if (m_SDTStreamMap.find(SDTStreamMapKey(e.OriginalNetworkID, e.TransportStreamID)) == m_SDTStreamMap.end())
			return false;
	}

	return true;
}


bool AnalyzerFilter::Is1SegStream() const
{
	BlockLock Lock(m_FilterLock);

	if (m_ServiceList.empty())
		return false;

	for (size_t i = 0; i < m_ServiceList.size(); i++) {
		if (!Is1SegService(static_cast<int>(i)))
			return false;
	}

	return true;
}


bool AnalyzerFilter::Has1SegService() const
{
	BlockLock Lock(m_FilterLock);

	for (size_t i = 0; i < m_ServiceList.size(); i++) {
		if (Is1SegService(static_cast<int>(i)))
			return true;
	}

	return false;
}


uint16_t AnalyzerFilter::GetFirst1SegServiceID() const
{
	BlockLock Lock(m_FilterLock);

	uint16_t MinPID = 0xFFFF;
	size_t MinIndex = 0;

	for (size_t i = 0; i < m_ServiceList.size(); i++) {
		if (Is1SegService(static_cast<int>(i))
				&& (m_ServiceList[i].PMTPID < MinPID)) {
			MinPID = m_ServiceList[i].PMTPID;
			MinIndex = i;
		}
	}

	if (MinPID == 0xFFFF_u16)
		return SERVICE_ID_INVALID;

	return m_ServiceList[MinIndex].ServiceID;
}


uint16_t AnalyzerFilter::Get1SegServiceIDByIndex(int Index) const
{
	if ((Index < 0) || (Index >= ONESEG_PMT_PID_COUNT))
		return SERVICE_ID_INVALID;

	BlockLock Lock(m_FilterLock);

	uint16_t ServiceList[ONESEG_PMT_PID_COUNT] = {};
	std::vector<uint16_t> ExtraServices;

	for (size_t i = 0; i < m_ServiceList.size(); i++) {
		const auto &e = m_ServiceList[i];
		if (Is1SegPMTPID(e.PMTPID)) {
			ServiceList[e.PMTPID - ONESEG_PMT_PID_FIRST] = e.ServiceID;
		} else if (Is1SegService(static_cast<int>(i))) {
			ExtraServices.push_back(e.ServiceID);
		}
	}

	int ServiceCount = 0;
	for (int i = 0; i < ONESEG_PMT_PID_COUNT; i++) {
		if (ServiceList[i] != 0) {
			if (ServiceCount == Index)
				return ServiceList[i];
			ServiceCount++;
		}
	}

	for (uint16_t ServiceID : ExtraServices) {
		if (ServiceCount == Index)
			return ServiceID;
		ServiceCount++;
	}

	return SERVICE_ID_INVALID;
}


#ifdef LIBISDB_ANALYZER_FILTER_EIT_SUPPORT


uint16_t AnalyzerFilter::GetEventID(int ServiceIndex, bool Next) const
{
	BlockLock Lock(m_FilterLock);

	if (static_cast<unsigned int>(ServiceIndex) < m_ServiceList.size()) {
		const EITTable *pEITTable = GetEITPfTableByServiceID(m_ServiceList[ServiceIndex].ServiceID, Next);
		if (pEITTable != nullptr)
			return pEITTable->GetEventID();
	}

	return EVENT_ID_INVALID;
}


bool AnalyzerFilter::GetEventStartTime(int ServiceIndex, ReturnArg<DateTime> StartTime, bool Next) const
{
	if (!StartTime)
		return false;

	BlockLock Lock(m_FilterLock);

	if (static_cast<unsigned int>(ServiceIndex) < m_ServiceList.size()) {
		const EITTable *pEITTable = GetEITPfTableByServiceID(m_ServiceList[ServiceIndex].ServiceID, Next);
		if (pEITTable != nullptr) {
			const DateTime *pStartTime = pEITTable->GetStartTime();
			if (pStartTime != nullptr) {
				*StartTime = *pStartTime;
				return true;
			}
		}
	}

	return false;
}


uint32_t AnalyzerFilter::GetEventDuration(int ServiceIndex, bool Next) const
{
	BlockLock Lock(m_FilterLock);

	if (static_cast<unsigned int>(ServiceIndex) < m_ServiceList.size()) {
		const EITTable *pEITTable = GetEITPfTableByServiceID(m_ServiceList[ServiceIndex].ServiceID, Next);
		if (pEITTable != nullptr) {
			return pEITTable->GetDuration();
		}
	}

	return 0;
}


bool AnalyzerFilter::GetEventTime(int ServiceIndex, OptionalReturnArg<DateTime> Time, OptionalReturnArg<uint32_t> Duration, bool Next) const
{
	BlockLock Lock(m_FilterLock);

	if (static_cast<unsigned int>(ServiceIndex) < m_ServiceList.size()) {
		const EITTable *pEITTable = GetEITPfTableByServiceID(m_ServiceList[ServiceIndex].ServiceID, Next);
		if (pEITTable != nullptr) {
			const DateTime *pStartTime = pEITTable->GetStartTime();
			if (pStartTime == nullptr)
				return false;
			if (Time)
				*Time = *pStartTime;
			if (Duration)
				*Duration = pEITTable->GetDuration();
			return true;
		}
	}

	return false;
}


bool AnalyzerFilter::GetEventName(int ServiceIndex, ReturnArg<String> Name, bool Next) const
{
	BlockLock Lock(m_FilterLock);

	const DescriptorBlock *pDescBlock = GetHEITItemDesc(ServiceIndex, Next);
	if (pDescBlock != nullptr) {
		const ShortEventDescriptor *pShortEvent = pDescBlock->GetDescriptor<ShortEventDescriptor>();

		if (pShortEvent != nullptr) {
			ARIBString Str;
			if (pShortEvent->GetEventName(&Str))
				return m_StringDecoder.Decode(Str, Name);
		}
	}

#ifdef LIBISDB_ANALYZER_FILTER_L_EIT_SUPPORT
	pDescBlock = GetLEITItemDesc(ServiceIndex, Next);
	if (pDescBlock != nullptr) {
		const ShortEventDescriptor *pShortEvent = pDescBlock->GetDescriptor<ShortEventDescriptor>();

		if (pShortEvent != nullptr) {
			ARIBString Str;
			if (pShortEvent->GetEventName(&Str))
				return m_StringDecoder.Decode(Str, Name);
		}
	}
#endif

	return false;
}


bool AnalyzerFilter::GetEventText(int ServiceIndex, ReturnArg<String> Text, bool Next) const
{
	BlockLock Lock(m_FilterLock);

	const DescriptorBlock *pDescBlock = GetHEITItemDesc(ServiceIndex, Next);
	if (pDescBlock != nullptr) {
		const ShortEventDescriptor *pShortEvent = pDescBlock->GetDescriptor<ShortEventDescriptor>();

		if (pShortEvent != nullptr) {
			ARIBString Str;
			if (pShortEvent->GetEventDescription(&Str))
				return m_StringDecoder.Decode(Str, Text);
		}
	}

#ifdef LIBISDB_ANALYZER_FILTER_L_EIT_SUPPORT
	pDescBlock = GetLEITItemDesc(ServiceIndex, Next);
	if (pDescBlock != nullptr) {
		const ShortEventDescriptor *pShortEvent = pDescBlock->GetDescriptor<ShortEventDescriptor>();

		if (pShortEvent != nullptr) {
			ARIBString Str;
			if (pShortEvent->GetEventDescription(&Str))
				return m_StringDecoder.Decode(Str, Text);
		}
	}
#endif

	return false;
}


const DescriptorBlock * AnalyzerFilter::GetExtendedEventDescriptor(int ServiceIndex, bool UseEventGroup, bool Next) const
{
	const DescriptorBlock *pDescBlock = GetHEITItemDesc(ServiceIndex, Next);
#ifdef LIBISDB_ANALYZER_FILTER_L_EIT_SUPPORT
	if (pDescBlock == nullptr)
		pDescBlock = GetLEITItemDesc(ServiceIndex, Next);
#endif
	if (pDescBlock == nullptr)
		return nullptr;

	if (pDescBlock->GetDescriptorByTag(ExtendedEventDescriptor::TAG) == nullptr) {
		if (!UseEventGroup)
			return nullptr;

		// イベント共有の参照先から情報を取得する
		const EventGroupDescriptor *pEventGroup = pDescBlock->GetDescriptor<EventGroupDescriptor>();
		if ((pEventGroup == nullptr)
				|| (pEventGroup->GetGroupType() != EventGroupDescriptor::GROUP_TYPE_COMMON)
				|| (pEventGroup->GetEventCount() < 1))
			return nullptr;

		// 自己の記述がない場合は参照元
		const uint16_t EventID = GetEventID(ServiceIndex, Next);
		for (int i = 0; i < pEventGroup->GetEventCount(); i++) {
			EventGroupDescriptor::EventInfo EventInfo;
			if (pEventGroup->GetEventInfo(i, &EventInfo)
					&& (EventInfo.ServiceID == m_ServiceList[ServiceIndex].ServiceID)
					&& (EventInfo.EventID == EventID))
				return nullptr;
		}

		const EITPfActualTable *pEITPfTable =
			m_PIDMapManager.GetMapTarget<EITPfActualTable>(PID_HEIT);
		if (pEITPfTable == nullptr)
			return nullptr;
		int i;

		for (i = 0; i < pEventGroup->GetEventCount(); i++) {
			EventGroupDescriptor::EventInfo EventInfo;
			if (pEventGroup->GetEventInfo(i, &EventInfo)) {
				const int Index = GetServiceIndexByID(EventInfo.ServiceID);
				if (Index >= 0) {
					const EITTable *pEITTable = pEITPfTable->GetPfActualTable(EventInfo.ServiceID, Next);
					if ((pEITTable == nullptr)
							|| (pEITTable->GetEventID() != EventInfo.EventID)
							|| ((pDescBlock = GetHEITItemDesc(Index, Next)) == nullptr)
							|| (pDescBlock->GetDescriptorByTag(ExtendedEventDescriptor::TAG) == nullptr))
						return nullptr;
					break;
				}
			}
		}

		if (i == pEventGroup->GetEventCount())
			return nullptr;
	}

	return pDescBlock;
}


bool AnalyzerFilter::GetEventExtendedText(int ServiceIndex, ReturnArg<String> Text, bool UseEventGroup, bool Next) const
{
	if (!Text)
		return false;

	Text->clear();

	BlockLock Lock(m_FilterLock);

	const DescriptorBlock *pDescBlock = GetExtendedEventDescriptor(ServiceIndex, UseEventGroup, Next);
	if (pDescBlock == nullptr)
		return false;

	return LibISDB::GetEventExtendedText(pDescBlock, m_StringDecoder, ARIBStringDecoder::DecodeFlag::UseCharSize, Text);
}


bool AnalyzerFilter::GetEventExtendedText(int ServiceIndex, ReturnArg<EventInfo::ExtendedTextInfoList> List, bool UseEventGroup, bool Next) const
{
	if (!List)
		return false;

	List->clear();

	BlockLock Lock(m_FilterLock);

	const DescriptorBlock *pDescBlock = GetExtendedEventDescriptor(ServiceIndex, UseEventGroup, Next);
	if (pDescBlock == nullptr)
		return false;

	return GetEventExtendedTextList(pDescBlock, m_StringDecoder, ARIBStringDecoder::DecodeFlag::UseCharSize, List);
}


bool AnalyzerFilter::GetEventVideoInfo(int ServiceIndex, int VideoIndex, ReturnArg<EventVideoInfo> Info, bool Next) const
{
	if (!Info)
		return false;

	BlockLock Lock(m_FilterLock);

	if ((static_cast<unsigned int>(ServiceIndex) < m_ServiceList.size())
			&& (static_cast<unsigned int>(VideoIndex) < m_ServiceList[ServiceIndex].VideoESList.size())) {
		const uint8_t ComponentTag = m_ServiceList[ServiceIndex].VideoESList[VideoIndex].ComponentTag;
		const DescriptorBlock *pDescBlock = GetHEITItemDesc(ServiceIndex, Next);
		if (pDescBlock != nullptr) {
			const ComponentDescriptor *pComponentDesc =
				GetComponentDescByComponentTag(pDescBlock, ComponentTag);
			if (pComponentDesc != nullptr) {
				ComponentDescToVideoInfo(pComponentDesc, Info);
				return true;
			}
		}
#ifdef LIBISDB_ANALYZER_FILTER_L_EIT_SUPPORT
		pDescBlock = GetLEITItemDesc(ServiceIndex, Next);
		if (pDescBlock != nullptr) {
			const ComponentDescriptor *pComponentDesc =
				GetComponentDescByComponentTag(pDescBlock, ComponentTag);
			if (pComponentDesc != nullptr) {
				ComponentDescToVideoInfo(pComponentDesc, Info);
				return true;
			}
		}
#endif
	}

	return false;
}


bool AnalyzerFilter::GetEventVideoList(int ServiceIndex, ReturnArg<EventVideoList> List, bool Next) const
{
	if (!List)
		return false;

	List->clear();

	BlockLock Lock(m_FilterLock);

	const DescriptorBlock *pDescBlock = GetHEITItemDesc(ServiceIndex, Next);
#ifdef LIBISDB_ANALYZER_FILTER_L_EIT_SUPPORT
	if (pDescBlock == nullptr)
		pDescBlock = GetLEITItemDesc(ServiceIndex, Next);
#endif

	if (pDescBlock != nullptr) {
		pDescBlock->EnumDescriptors<ComponentDescriptor>(
			[&](const ComponentDescriptor *pComponentDesc) {
				EventVideoInfo VideoInfo;

				ComponentDescToVideoInfo(pComponentDesc, &VideoInfo);
				List->push_back(VideoInfo);
			});
		return true;
	}

	return false;
}


bool AnalyzerFilter::GetEventAudioInfo(int ServiceIndex, int AudioIndex, ReturnArg<EventAudioInfo> Info, bool Next) const
{
	if (!Info)
		return false;

	BlockLock Lock(m_FilterLock);

	if ((static_cast<unsigned int>(ServiceIndex) < m_ServiceList.size())
			&& (static_cast<unsigned int>(AudioIndex) < m_ServiceList[ServiceIndex].AudioESList.size())) {
		const DescriptorBlock *pDescBlock = GetHEITItemDesc(ServiceIndex, Next);
#ifdef LIBISDB_ANALYZER_FILTER_L_EIT_SUPPORT
		if (pDescBlock == nullptr)
			pDescBlock = GetLEITItemDesc(ServiceIndex, Next);
#endif

		if (pDescBlock != nullptr) {
			const AudioComponentDescriptor *pAudioDesc =
				GetAudioComponentDescByComponentTag(pDescBlock, m_ServiceList[ServiceIndex].AudioESList[AudioIndex].ComponentTag);
			if (pAudioDesc != nullptr) {
				AudioComponentDescToAudioInfo(pAudioDesc, Info);
				return true;
			}
		}
	}

	return false;
}


bool AnalyzerFilter::GetEventAudioList(int ServiceIndex, ReturnArg<EventAudioList> List, bool Next) const
{
	if (!List)
		return false;

	List->clear();

	BlockLock Lock(m_FilterLock);

	const DescriptorBlock *pDescBlock = GetHEITItemDesc(ServiceIndex, Next);
#ifdef LIBISDB_ANALYZER_FILTER_L_EIT_SUPPORT
	if (pDescBlock == nullptr)
		pDescBlock = GetLEITItemDesc(ServiceIndex, Next);
#endif

	if (pDescBlock != nullptr) {
		pDescBlock->EnumDescriptors<AudioComponentDescriptor>(
			[&](const AudioComponentDescriptor *pAudioComponent) {
				EventAudioInfo AudioInfo;

				AudioComponentDescToAudioInfo(pAudioComponent, &AudioInfo);
				List->push_back(AudioInfo);
			});
		return true;
	}

	return false;
}


bool AnalyzerFilter::GetEventContentNibble(int ServiceIndex, ReturnArg<EventContentNibble> Info, bool Next) const
{
	if (!Info)
		return false;

	BlockLock Lock(m_FilterLock);

	const DescriptorBlock *pDescBlock = GetHEITItemDesc(ServiceIndex, Next);
#ifdef LIBISDB_ANALYZER_FILTER_L_EIT_SUPPORT
	if (pDescBlock == nullptr)
		pDescBlock = GetLEITItemDesc(ServiceIndex, Next);
#endif

	if (pDescBlock != nullptr) {
		const ContentDescriptor *pContentDesc = pDescBlock->GetDescriptor<ContentDescriptor>();

		if (pContentDesc != nullptr) {
			Info->NibbleCount = pContentDesc->GetNibbleCount();
			for (int i = 0; i < Info->NibbleCount; i++)
				pContentDesc->GetNibble(i, &Info->NibbleList[i]);
			return true;
		}
	}

	return false;
}


bool AnalyzerFilter::GetEventSeriesInfo(int ServiceIndex, ReturnArg<EventSeriesInfo> Info, bool Next) const
{
	if (!Info)
		return false;

	BlockLock Lock(m_FilterLock);

	const DescriptorBlock *pDescBlock = GetHEITItemDesc(ServiceIndex, Next);

	if (pDescBlock != nullptr) {
		const SeriesDescriptor *pSeriesDesc = pDescBlock->GetDescriptor<SeriesDescriptor>();

		if (pSeriesDesc != nullptr) {
			Info->SeriesID = pSeriesDesc->GetSeriesID();
			Info->RepeatLabel = pSeriesDesc->GetRepeatLabel();
			Info->ProgramPattern = pSeriesDesc->GetProgramPattern();
			if (pSeriesDesc->IsExpireDateValid())
				pSeriesDesc->GetExpireDate(&Info->ExpireDate);
			else
				Info->ExpireDate.Reset();
			Info->EpisodeNumber = pSeriesDesc->GetEpisodeNumber();
			Info->LastEpisodeNumber = pSeriesDesc->GetLastEpisodeNumber();
			ARIBString Name;
			pSeriesDesc->GetSeriesName(&Name);
			m_StringDecoder.Decode(Name, &Info->SeriesName);

			return true;
		}
	}

	return false;
}


bool AnalyzerFilter::GetEventInfo(int ServiceIndex, ReturnArg<EventInfo> Info, bool UseEventGroup, bool Next) const
{
	if (!Info)
		return false;

	BlockLock Lock(m_FilterLock);

	if (static_cast<unsigned int>(ServiceIndex) >= m_ServiceList.size())
		return false;

	const EITTable *pEITTable =
		GetEITPfTableByServiceID(m_ServiceList[ServiceIndex].ServiceID, Next);
	if (pEITTable == nullptr)
		return false;

	Info->NetworkID = pEITTable->GetOriginalNetworkID();
	Info->TransportStreamID = pEITTable->GetTransportStreamID();
	Info->ServiceID = pEITTable->GetServiceID();
	Info->EventID = pEITTable->GetEventID();
	if (const DateTime *pStartTime = pEITTable->GetStartTime(); pStartTime != nullptr)
		Info->StartTime = *pStartTime;
	else
		Info->StartTime.Reset();
	Info->Duration = pEITTable->GetDuration();
	Info->RunningStatus = pEITTable->GetRunningStatus();
	Info->FreeCAMode = pEITTable->GetFreeCAMode();

	if (!GetEventName(ServiceIndex, &Info->EventName, Next))
		Info->EventName.clear();
	if (!GetEventText(ServiceIndex, &Info->EventText, Next))
		Info->EventText.clear();
	if (!GetEventExtendedText(ServiceIndex, &Info->ExtendedText, UseEventGroup, Next))
		Info->ExtendedText.clear();

	GetEventVideoList(ServiceIndex, &Info->VideoList, Next);
	GetEventAudioList(ServiceIndex, &Info->AudioList, Next);

	if (!GetEventContentNibble(ServiceIndex, &Info->ContentNibble, Next))
		Info->ContentNibble.NibbleCount = 0;

	Info->ParentalRating = 0;
	Info->ParentalRatingCountryCode = 0;
	// ABNT NBR 15603-2 8.3.11: Parental Rating priority order is PMT > EIT (for present event)
	if (!Next && (m_ServiceList[ServiceIndex].ParentalRating != 0)) {
		Info->ParentalRating = m_ServiceList[ServiceIndex].ParentalRating;
		Info->ParentalRatingCountryCode = m_ServiceList[ServiceIndex].ParentalRatingCountryCode;
	} else {
		const DescriptorBlock *pEventDescBlock = GetHEITItemDesc(ServiceIndex, Next);
#ifdef LIBISDB_ANALYZER_FILTER_L_EIT_SUPPORT
		if (pEventDescBlock == nullptr)
			pEventDescBlock = GetLEITItemDesc(ServiceIndex, Next);
#endif
		if (pEventDescBlock != nullptr) {
			const ParentalRatingDescriptor *pParentalDesc = pEventDescBlock->GetDescriptor<ParentalRatingDescriptor>();
			if (pParentalDesc != nullptr && pParentalDesc->GetRatingCount() > 0) {
				ParentalRatingDescriptor::RatingInfo Rating;
				if (pParentalDesc->GetPreferredRatingInfo(&Rating)) {
					Info->ParentalRating = Rating.Rating;
					Info->ParentalRatingCountryCode = Rating.CountryCode;
				}
			}
		}
	}

	Info->Type = EventInfo::TypeFlag::Basic | EventInfo::TypeFlag::Extended
		| (Next ? EventInfo::TypeFlag::Following : EventInfo::TypeFlag::Present);

	return true;
}


int AnalyzerFilter::GetEventComponentGroupCount(int ServiceIndex, bool Next) const
{
	BlockLock Lock(m_FilterLock);

	const DescriptorBlock *pDescBlock = GetHEITItemDesc(ServiceIndex, Next);

	if (pDescBlock != nullptr) {
		const ComponentGroupDescriptor *pComponentGroupDesc = pDescBlock->GetDescriptor<ComponentGroupDescriptor>();

		if (pComponentGroupDesc != nullptr)
			return pComponentGroupDesc->GetGroupCount();
	}

	return 0;
}


bool AnalyzerFilter::GetEventComponentGroupInfo(int ServiceIndex, int GroupIndex, ReturnArg<EventComponentGroupInfo> Info, bool Next) const
{
	if (!Info)
		return false;

	BlockLock Lock(m_FilterLock);

	const DescriptorBlock *pDescBlock = GetHEITItemDesc(ServiceIndex, Next);

	if (pDescBlock != nullptr) {
		const ComponentGroupDescriptor *pComponentGroupDesc = pDescBlock->GetDescriptor<ComponentGroupDescriptor>();

		if (pComponentGroupDesc != nullptr) {
			const ComponentGroupDescriptor::GroupInfo *pGroup = pComponentGroupDesc->GetGroupInfo(GroupIndex);

			if (pGroup != nullptr) {
				Info->ComponentGroupID = pGroup->ComponentGroupID;
				Info->NumOfCAUnit = pGroup->NumOfCAUnit;
				std::memcpy(Info->CAUnitList, pGroup->CAUnitList, pGroup->NumOfCAUnit * sizeof(ComponentGroupDescriptor::CAUnitInfo));
				Info->TotalBitRate = pGroup->TotalBitRate;
				m_StringDecoder.Decode(pGroup->Text, &Info->Text);

				return true;
			}
		}
	}

	return false;
}


bool AnalyzerFilter::GetEventComponentGroupList(int ServiceIndex, ReturnArg<EventComponentGroupList> List, bool Next) const
{
	if (!List)
		return false;

	BlockLock Lock(m_FilterLock);

	const DescriptorBlock *pDescBlock = GetHEITItemDesc(ServiceIndex, Next);

	if (pDescBlock != nullptr) {
		const ComponentGroupDescriptor *pComponentGroupDesc = pDescBlock->GetDescriptor<ComponentGroupDescriptor>();

		if (pComponentGroupDesc != nullptr) {
			const int GroupCount = pComponentGroupDesc->GetGroupCount();

			List->clear();
			List->reserve(GroupCount);

			for (int i = 0; i < GroupCount; i++) {
				const ComponentGroupDescriptor::GroupInfo *pGroup = pComponentGroupDesc->GetGroupInfo(i);

				if (pGroup != nullptr) {
					EventComponentGroupInfo &Info = List->emplace_back();

					Info.ComponentGroupID = pGroup->ComponentGroupID;
					Info.NumOfCAUnit = pGroup->NumOfCAUnit;
					std::memcpy(Info.CAUnitList, pGroup->CAUnitList, pGroup->NumOfCAUnit * sizeof(ComponentGroupDescriptor::CAUnitInfo));
					Info.TotalBitRate = pGroup->TotalBitRate;
					m_StringDecoder.Decode(pGroup->Text, &Info.Text);
				}
			}

			return true;
		}
	}

	return false;
}


int AnalyzerFilter::GetEventComponentGroupIndexByComponentTag(int ServiceIndex, uint8_t ComponentTag, bool Next) const
{
	BlockLock Lock(m_FilterLock);

	const DescriptorBlock *pDescBlock = GetHEITItemDesc(ServiceIndex, Next);

	if (pDescBlock != nullptr) {
		const ComponentGroupDescriptor *pComponentGroupDesc = pDescBlock->GetDescriptor<ComponentGroupDescriptor>();

		if (pComponentGroupDesc != nullptr) {
			const int GroupCount = pComponentGroupDesc->GetGroupCount();

			for (int i = 0; i < GroupCount; i++) {
				const ComponentGroupDescriptor::GroupInfo *pInfo = pComponentGroupDesc->GetGroupInfo(i);

				if (pInfo != nullptr) {
					for (int j = 0; j < pInfo->NumOfCAUnit; j++) {
						for (int k = 0; k < pInfo->CAUnitList[j].NumOfComponent; k++) {
							if (pInfo->CAUnitList[j].ComponentTag[k] == ComponentTag)
								return i;
						}
					}
				}
			}
		}
	}

	return -1;
}


const EITTable *AnalyzerFilter::GetEITPfTableByServiceID(uint16_t ServiceID, bool Next) const
{
	const EITTable *pEmptyHEITTable = nullptr;
	const EITPfActualTable *pEITPfTable =
		m_PIDMapManager.GetMapTarget<EITPfActualTable>(PID_HEIT);
	if (pEITPfTable != nullptr) {
		const EITTable *pEITTable = pEITPfTable->GetPfActualTable(ServiceID, Next);
		if (pEITTable != nullptr) {
			if (pEITTable->GetEventCount() > 0)
				return pEITTable;
			pEmptyHEITTable = pEITTable;
		}
	}

#ifdef LIBISDB_ANALYZER_FILTER_L_EIT_SUPPORT
	pEITPfTable = m_PIDMapManager.GetMapTarget<EITPfActualTable>(PID_MEIT);
	if (pEITPfTable != nullptr) {
		const EITTable *pEITTable = pEITPfTable->GetPfActualTable(ServiceID, Next);
		if ((pEITTable != nullptr) && (pEITTable->GetEventCount() > 0))
			return pEITTable;
	}

	pEITPfTable = m_PIDMapManager.GetMapTarget<EITPfActualTable>(PID_LEIT);
	if (pEITPfTable != nullptr) {
		const EITTable *pEITTable = pEITPfTable->GetPfActualTable(ServiceID, Next);
		if ((pEITTable != nullptr) && (pEITTable->GetEventCount() > 0))
			return pEITTable;
	}
#endif

	return pEmptyHEITTable;
}


const DescriptorBlock *AnalyzerFilter::GetHEITItemDesc(int ServiceIndex, bool Next) const
{
	if (static_cast<unsigned int>(ServiceIndex) < m_ServiceList.size()) {
		const EITPfActualTable *pEITPfTable =
			m_PIDMapManager.GetMapTarget<EITPfActualTable>(PID_HEIT);

		if (pEITPfTable != nullptr) {
			const EITTable *pEITTable =
				pEITPfTable->GetPfActualTable(m_ServiceList[ServiceIndex].ServiceID, Next);
			if (pEITTable != nullptr)
				return pEITTable->GetItemDescriptorBlock();
		}
	}

	return nullptr;
}


#ifdef LIBISDB_ANALYZER_FILTER_L_EIT_SUPPORT
const DescriptorBlock *AnalyzerFilter::GetLEITItemDesc(int ServiceIndex, bool Next) const
{
	if (static_cast<unsigned int>(ServiceIndex) < m_ServiceList.size()) {
		const uint16_t ServiceID = m_ServiceList[ServiceIndex].ServiceID;
		for (const uint16_t PID : { PID_MEIT, PID_LEIT }) {
			const EITPfActualTable *pEITPfTable =
				m_PIDMapManager.GetMapTarget<EITPfActualTable>(PID);

			if (pEITPfTable != nullptr) {
				const EITTable *pEITTable = pEITPfTable->GetPfActualTable(ServiceID, Next);
				if (pEITTable != nullptr) {
					const DescriptorBlock *pDesc = pEITTable->GetItemDescriptorBlock();
					if (pDesc != nullptr)
						return pDesc;
				}
			}
		}
	}

	return nullptr;
}
#endif


const ComponentDescriptor *AnalyzerFilter::GetComponentDescByComponentTag(const DescriptorBlock *pDescBlock, uint8_t ComponentTag) const
{
	if (pDescBlock != nullptr) {
		for (int i = 0; i < pDescBlock->GetDescriptorCount(); i++) {
			const DescriptorBase *pDesc = pDescBlock->GetDescriptorByIndex(i);

			if (pDesc->GetTag() == ComponentDescriptor::TAG) {
				const ComponentDescriptor *pComponentDesc = dynamic_cast<const ComponentDescriptor *>(pDesc);

				if ((pComponentDesc != nullptr)
						&& (pComponentDesc->GetComponentTag() == ComponentTag))
					return pComponentDesc;
			}
		}
	}

	return nullptr;
}


const AudioComponentDescriptor *AnalyzerFilter::GetAudioComponentDescByComponentTag(const DescriptorBlock *pDescBlock, uint8_t ComponentTag) const
{
	if (pDescBlock != nullptr) {
		for (int i = 0; i < pDescBlock->GetDescriptorCount(); i++) {
			const DescriptorBase *pDesc = pDescBlock->GetDescriptorByIndex(i);

			if (pDesc->GetTag() == AudioComponentDescriptor::TAG) {
				const AudioComponentDescriptor *pAudioDesc = dynamic_cast<const AudioComponentDescriptor *>(pDesc);

				if ((pAudioDesc != nullptr)
						&& (pAudioDesc->GetComponentTag() == ComponentTag))
					return pAudioDesc;
			}
		}
	}

	return nullptr;
}


void AnalyzerFilter::ComponentDescToVideoInfo(const ComponentDescriptor *pComponentDesc, ReturnArg<EventVideoInfo> Info) const
{
	Info->StreamContent = pComponentDesc->GetStreamContent();
	Info->ComponentType = pComponentDesc->GetComponentType();
	Info->ComponentTag = pComponentDesc->GetComponentTag();
	Info->LanguageCode = pComponentDesc->GetLanguageCode();
	ARIBString Text;
	pComponentDesc->GetText(&Text);
	m_StringDecoder.Decode(Text, &Info->Text);
}


void AnalyzerFilter::AudioComponentDescToAudioInfo(const AudioComponentDescriptor *pAudioDesc, ReturnArg<EventAudioInfo> Info) const
{
	Info->StreamContent = pAudioDesc->GetStreamContent();
	Info->ComponentType = pAudioDesc->GetComponentType();
	Info->ComponentTag = pAudioDesc->GetComponentTag();
	Info->SimulcastGroupTag = pAudioDesc->GetSimulcastGroupTag();
	Info->ESMultiLingualFlag = pAudioDesc->GetESMultiLingualFlag();
	Info->MainComponentFlag = pAudioDesc->GetMainComponentFlag();
	Info->QualityIndicator = pAudioDesc->GetQualityIndicator();
	Info->SamplingRate = pAudioDesc->GetSamplingRate();
	Info->LanguageCode = pAudioDesc->GetLanguageCode();
	Info->LanguageCode2 = pAudioDesc->GetLanguageCode2();
	ARIBString Text;
	pAudioDesc->GetText(&Text);
	m_StringDecoder.Decode(Text, &Info->Text);
}


#endif // LIBISDB_ANALYZER_FILTER_EIT_SUPPORT


bool AnalyzerFilter::GetTOTTime(ReturnArg<DateTime> Time) const
{
	if (!Time)
		return false;

	BlockLock Lock(m_FilterLock);

	const TOTTable *pTOTTable = m_PIDMapManager.GetMapTarget<TOTTable>(PID_TOT);
	if (pTOTTable == nullptr)
		return false;

	return pTOTTable->GetDateTime(Time);
}


bool AnalyzerFilter::GetInterpolatedTOTTime(ReturnArg<DateTime> Time, OptionalReturnArg<bool> Interpolated) const
{
	// PCRで補間したTOT時刻を取得する
	BlockLock Lock(m_FilterLock);

	if (!GetTOTTime(Time))
		return false;

	Interpolated = false;

	if (m_TOTInterpolation.PCRPID != PID_INVALID) {
		for (size_t i = 0; i < m_ServiceList.size(); i++) {
			if (m_ServiceList[i].PCRPID == m_TOTInterpolation.PCRPID) {
				const uint64_t PCRTime = GetPCRTimeStamp(static_cast<int>(i));

				if (PCRTime != PCR_INVALID) {
					long long Diff;

					if (PCRTime >= m_TOTInterpolation.PCRTime)
						Diff = PCRTime - m_TOTInterpolation.PCRTime;
					else
						Diff = (0x200000000ULL - m_TOTInterpolation.PCRTime) + PCRTime;
					if (Diff <= 15 * 90000LL) { // 最大15秒
						Time->OffsetMilliseconds(Diff / 90LL);
						Interpolated = true;
					}
				}
				break;
			}
		}
	}

	return true;
}


bool AnalyzerFilter::GetSatelliteDeliverySystemList(ReturnArg<SatelliteDeliverySystemList> List) const
{
	if (!List)
		return false;

	BlockLock Lock(m_FilterLock);

	List->clear();

	const NITMultiTable *pNITMultiTable =
		m_PIDMapManager.GetMapTarget<NITMultiTable>(PID_NIT);
	if ((pNITMultiTable == nullptr) || !pNITMultiTable->IsNITComplete())
		return false;

	for (uint16_t SectionNo = 0; SectionNo < pNITMultiTable->GetNITSectionCount(); SectionNo++) {
		const NITTable *pNITTable = pNITMultiTable->GetNITTable(SectionNo);
		if (pNITTable == nullptr)
			continue;

		for (int i = 0; i < pNITTable->GetTransportStreamCount(); i++) {
			const DescriptorBlock *pDescBlock = pNITTable->GetItemDescriptorBlock(i);

			if (pDescBlock != nullptr) {
				const SatelliteDeliverySystemDescriptor *pSatelliteDesc =
					pDescBlock->GetDescriptor<SatelliteDeliverySystemDescriptor>();

				if (pSatelliteDesc != nullptr) {
					SatelliteDeliverySystemInfo Info;

					Info.TransportStreamID = pNITTable->GetTransportStreamID(i);
					Info.Frequency = pSatelliteDesc->GetFrequency();
					Info.OrbitalPosition = pSatelliteDesc->GetOrbitalPosition();
					Info.WestEastFlag = pSatelliteDesc->GetWestEastFlag();
					Info.Polarization = pSatelliteDesc->GetPolarization();
					Info.Modulation = pSatelliteDesc->GetModulation();
					Info.SymbolRate = pSatelliteDesc->GetSymbolRate();
					Info.FECInner = pSatelliteDesc->GetFECInner();

					List->push_back(Info);
				}
			}
		}
	}

	return !List->empty();
}


bool AnalyzerFilter::GetTerrestrialDeliverySystemList(ReturnArg<TerrestrialDeliverySystemList> List) const
{
	if (!List)
		return false;

	BlockLock Lock(m_FilterLock);

	List->clear();

	const NITMultiTable *pNITMultiTable =
		dynamic_cast<const NITMultiTable*>(m_PIDMapManager.GetMapTarget(PID_NIT));
	if ((pNITMultiTable == nullptr) || !pNITMultiTable->IsNITComplete())
		return false;

	for (uint16_t SectionNo = 0; SectionNo < pNITMultiTable->GetNITSectionCount(); SectionNo++) {
		const NITTable *pNITTable = pNITMultiTable->GetNITTable(SectionNo);
		if (pNITTable == nullptr)
			continue;

		for (int i = 0; i < pNITTable->GetTransportStreamCount(); i++) {
			const DescriptorBlock *pDescBlock = pNITTable->GetItemDescriptorBlock(i);
			if (pDescBlock != nullptr) {
				const TerrestrialDeliverySystemDescriptor *pTerrestrialDesc =
					pDescBlock->GetDescriptor<TerrestrialDeliverySystemDescriptor>();
				if (pTerrestrialDesc != nullptr) {
					TerrestrialDeliverySystemInfo Info;

					Info.TransportStreamID = pNITTable->GetTransportStreamID(i);
					Info.AreaCode = pTerrestrialDesc->GetAreaCode();
					Info.GuardInterval = pTerrestrialDesc->GetGuardInterval();
					Info.TransmissionMode = pTerrestrialDesc->GetTransmissionMode();
					Info.Frequency.resize(pTerrestrialDesc->GetFrequencyCount());
					for (int j = 0; j < static_cast<int>(Info.Frequency.size()); j++)
						Info.Frequency[j] = pTerrestrialDesc->GetFrequency(j);

					List->push_back(Info);
				}
			}
		}
	}

	return !List->empty();
}


bool AnalyzerFilter::GetCableDeliverySystemList(ReturnArg<CableDeliverySystemList> List) const
{
	if (!List)
		return false;

	BlockLock Lock(m_FilterLock);

	List->clear();

	const NITMultiTable *pNITMultiTable =
		m_PIDMapManager.GetMapTarget<NITMultiTable>(PID_NIT);
	if ((pNITMultiTable == nullptr) || !pNITMultiTable->IsNITComplete())
		return false;

	for (uint16_t SectionNo = 0; SectionNo < pNITMultiTable->GetNITSectionCount(); SectionNo++) {
		const NITTable *pNITTable = pNITMultiTable->GetNITTable(SectionNo);
		if (pNITTable == nullptr)
			continue;

		for (int i = 0; i < pNITTable->GetTransportStreamCount(); i++) {
			const DescriptorBlock *pDescBlock = pNITTable->GetItemDescriptorBlock(i);

			if (pDescBlock != nullptr) {
				const CableDeliverySystemDescriptor *pCableDesc =
					pDescBlock->GetDescriptor<CableDeliverySystemDescriptor>();

				if (pCableDesc != nullptr) {
					CableDeliverySystemInfo Info;

					Info.TransportStreamID = pNITTable->GetTransportStreamID(i);
					Info.Frequency = pCableDesc->GetFrequency();
					Info.FrameType = pCableDesc->GetFrameType();
					Info.FECOuter = pCableDesc->GetFECOuter();
					Info.Modulation = pCableDesc->GetModulation();
					Info.SymbolRate = pCableDesc->GetSymbolRate();
					Info.FECInner = pCableDesc->GetFECInner();

					List->push_back(Info);
				}
			}
		}
	}

	return !List->empty();
}


bool AnalyzerFilter::GetBITNetworkList(ReturnArg<BITNetworkList> List) const
{
	if (!List)
		return false;

	BlockLock Lock(m_FilterLock);

	List->clear();

	const BITMultiTable *pBITMultiTable =
		m_PIDMapManager.GetMapTarget<BITMultiTable>(PID_BIT);
	if ((pBITMultiTable == nullptr) || !pBITMultiTable->IsBITComplete())
		return false;

	for (uint16_t SectionNo = 0; SectionNo < pBITMultiTable->GetBITSectionCount(); SectionNo++) {
		const BITTable *pBITTable = pBITMultiTable->GetBITTable(SectionNo);
		if (pBITTable == nullptr)
			continue;

		BITNetworkInfo &NetworkInfo = List->emplace_back();
		NetworkInfo.OriginalNetworkID = pBITTable->GetOriginalNetworkID();

		// BIT 第1ループ(ネットワークループ)
		if (const DescriptorBlock *pDescBlock = pBITTable->GetBITDescriptorBlock();
				pDescBlock != nullptr) {
			pDescBlock->EnumDescriptors<SIParameterDescriptor>(
				[&](const SIParameterDescriptor *pSIParameterDesc) {
					SIParameterInfo &SIParameter = NetworkInfo.SIParameterList.emplace_back();
					SIParameter.ParameterVersion = pSIParameterDesc->GetParameterVersion();
					pSIParameterDesc->GetUpdateTime(&SIParameter.UpdateTime);
					SIParameter.TableList.resize(pSIParameterDesc->GetTableCount());
					for (int i = 0; i < pSIParameterDesc->GetTableCount(); i++)
						pSIParameterDesc->GetTableInfo(i, &SIParameter.TableList[i]);
				});
		}

		NetworkInfo.BroadcasterList.resize(pBITTable->GetBroadcasterCount());

		// BIT 第2ループ(ブロードキャスタループ)
		for (int i = 0; i < pBITTable->GetBroadcasterCount(); i++) {
			BITBroadcasterInfo &BroadcasterInfo = NetworkInfo.BroadcasterList[i];
			BroadcasterInfo.BroadcasterID = pBITTable->GetBroadcasterID(i);
			BroadcasterInfo.BroadcasterType = 0xFF;

			if (const DescriptorBlock *pDescBlock = pBITTable->GetBroadcasterDescriptorBlock(i);
					pDescBlock != nullptr) {
				if (const BroadcasterNameDescriptor *pBroadcasterNameDesc =
							pDescBlock->GetDescriptor<BroadcasterNameDescriptor>();
						pBroadcasterNameDesc != nullptr) {
					ARIBString Name;
					if (pBroadcasterNameDesc->GetBroadcasterName(&Name))
						m_StringDecoder.Decode(Name, &BroadcasterInfo.BroadcasterName);
				}

				if (const ServiceListDescriptor *pServiceListDesc =
							pDescBlock->GetDescriptor<ServiceListDescriptor>();
						pServiceListDesc != nullptr) {
					BroadcasterInfo.ServiceList.resize(pServiceListDesc->GetServiceCount());
					for (int j = 0; j < pServiceListDesc->GetServiceCount(); j++)
						pServiceListDesc->GetServiceInfo(j, &BroadcasterInfo.ServiceList[j]);
				}

				if (const ExtendedBroadcasterDescriptor *pExtendedBroadcasterDesc =
							pDescBlock->GetDescriptor<ExtendedBroadcasterDescriptor>();
						pExtendedBroadcasterDesc != nullptr) {
					BroadcasterInfo.BroadcasterType = pExtendedBroadcasterDesc->GetBroadcasterType();
					pExtendedBroadcasterDesc->GetTerrestrialBroadcasterInfo(&BroadcasterInfo.TerrestrialBroadcasterInfo);
				}
			}
		}
	}

	return !List->empty();
}


bool AnalyzerFilter::GetEMMPIDList(ReturnArg<EMMPIDList> List) const
{
	if (!List)
		return false;

	BlockLock Lock(m_FilterLock);

	*List = m_EMMPIDList;

	return true;
}


bool AnalyzerFilter::AddEventListener(EventListener *pEventListener)
{
	return m_EventListenerList.AddEventListener(pEventListener);
}


bool AnalyzerFilter::RemoveEventListener(EventListener *pEventListener)
{
	return m_EventListenerList.RemoveEventListener(pEventListener);
}


void AnalyzerFilter::OnPATSection(const PSITableBase *pTable, const PSISection *pSection)
{
	// PAT が更新された
	LIBISDB_TRACE(LIBISDB_STR("AnalyzerFilter::OnPATSection()\n"));

	const PATTable *pPATTable = dynamic_cast<const PATTable *>(pTable);
	if (LIBISDB_TRACE_ERROR_IF(pPATTable == nullptr))
		return;

	// ここで引っ掛かる場合、SDT と PAT で transport_stream_id が違っている
	LIBISDB_ASSERT((m_TransportStreamID == TRANSPORT_STREAM_ID_INVALID) || (m_TransportStreamID == pPATTable->GetTransportStreamID()));

	// トランスポートストリームID更新
	const uint16_t OldTransportStreamID = m_TransportStreamID;
	m_TransportStreamID = pPATTable->GetTransportStreamID();

	const auto IsReservedFixedPID = [](uint16_t PID) noexcept -> bool {
		switch (PID) {
		case PID_PAT:
		case PID_CAT:
		case PID_NIT:
		case PID_SDT:
		case PID_HEIT:
		case PID_TOT:
		case PID_SDTT:
		case PID_BIT:
		case PID_NBIT:
		case PID_MEIT:
		case PID_LEIT:
		case PID_CDT:
		case PID_NULL:
			return true;
		default:
			return PID >= 0x1FFF;
		}
	};

	// 現 PMT/PCR の PID をアンマップする
	for (auto const &e : m_ServiceList) {
		if (!IsReservedFixedPID(e.PMTPID)
				&& m_PIDMapManager.GetMapTarget<PMTTable>(e.PMTPID) != nullptr)
			m_PIDMapManager.UnmapTarget(e.PMTPID);
		if (m_PIDMapManager.GetMapTarget<PCRTable>(e.PCRPID) != nullptr)
			m_PIDMapManager.UnmapTarget(e.PCRPID);
	}

	// 新 PMT をストアする
	const int ServiceCount = pPATTable->GetProgramCount();
	m_ServiceList.resize(ServiceCount);

	for (int i = 0; i < ServiceCount; i++) {
		// サービスリスト更新
		ServiceInfo &Info = m_ServiceList[i];

		Info.IsPMTAcquired = false;
		Info.ServiceID = pPATTable->GetProgramNumber(i);
		Info.PMTPID = pPATTable->GetPMTPID(i);
		Info.ESList.clear();
		Info.VideoESList.clear();
		Info.AudioESList.clear();
		Info.CaptionESList.clear();
		Info.DataCarrouselESList.clear();
		Info.OtherESList.clear();
		Info.PCRPID = PID_INVALID;
		Info.ECMList.clear();
		Info.RunningStatus = 0xFF;
		Info.FreeCAMode = false;
		Info.ProviderName.clear();
		Info.ServiceName.clear();
		Info.ServiceType = SERVICE_TYPE_INVALID;
		Info.LogoID = LOGO_ID_INVALID;
		Info.ParentalRating = 0;
		Info.ParentalRatingCountryCode = 0;
		Info.Emergency = {};
		Info.PMTCopyControl = {};
		Info.SDTCopyControl = {};

		// PMT の PID をマップ (固定 PSI/SI PID を上書きせず、共有 PMT PID の重複登録を防ぐ)
		if (!IsReservedFixedPID(Info.PMTPID)
				&& (m_PIDMapManager.GetMapTarget(Info.PMTPID) == nullptr)) {
			m_PIDMapManager.MapTarget(
				Info.PMTPID,
				PSITableBase::CreateWithHandler<PMTTable>(&AnalyzerFilter::OnPMTSection, this));
		}
	}

#ifdef LIBISDB_ENABLE_TRACE
	LIBISDB_TRACE(LIBISDB_STR("transport_stream_id : {:04X}\n"), m_TransportStreamID);
	for (size_t i = 0; i < m_ServiceList.size(); i++) {
		const ServiceInfo &Info = m_ServiceList[i];
		LIBISDB_TRACE(
			LIBISDB_STR("Service[{:2}] : service_id {:04X} / PMT PID {:04X}\n"),
			i, Info.ServiceID, Info.PMTPID);
	}
#endif

	QueuePendingEvent(PendingEventType::PATUpdated);

#ifdef LIBISDB_ANALYZER_FILTER_EIT_SUPPORT
	// PAT が来る前に EIT が来ていた場合ここで通知する
	if (!m_PATUpdated && m_EITUpdated)
		QueuePendingEvent(PendingEventType::EITUpdated);
#endif

	m_PATUpdated = true;

	if (m_NITUpdated && (m_TransportStreamID != OldTransportStreamID)) {
		UpdateNITCurrentTSInfo();
		QueuePendingEvent(PendingEventType::NITUpdated);
	} else if (m_NITUpdated && !m_NITInfo.EmergencyList.empty()) {
		ApplyNITEmergencyFallback();
	}
}


void AnalyzerFilter::GetSDTServiceInfo(ServiceInfo *pServiceInfo, const SDTTable *pSDTTable, int SDTIndex)
{
	// SDTからサービス情報を取得

	// サービス情報更新
	pServiceInfo->RunningStatus = pSDTTable->GetRunningStatus(SDTIndex);
	pServiceInfo->FreeCAMode = pSDTTable->GetFreeCAMode(SDTIndex);
	pServiceInfo->ProviderName.clear();
	pServiceInfo->ServiceName.clear();
	pServiceInfo->LogoID = LOGO_ID_INVALID;

	const DescriptorBlock *pDescBlock = pSDTTable->GetItemDescriptorBlock(SDTIndex);

	if (pDescBlock != nullptr) {
		// サービス名更新
		const ServiceDescriptor *pServiceDesc = pDescBlock->GetDescriptor<ServiceDescriptor>();
		if (pServiceDesc != nullptr) {
			ARIBString Name;
			if (pServiceDesc->GetProviderName(&Name))
				m_StringDecoder.Decode(Name, &pServiceInfo->ProviderName);
			if (pServiceDesc->GetServiceName(&Name))
				m_StringDecoder.Decode(Name, &pServiceInfo->ServiceName);
			uint8_t ServiceType = pServiceDesc->GetServiceType();
			if (ServiceType == 0x11 || ServiceType == 0x16 || ServiceType == 0x19 || ServiceType == 0x1F)
				ServiceType = SERVICE_TYPE_DIGITAL_TV;
			else if (ServiceType == 0x0A)
				ServiceType = SERVICE_TYPE_DIGITAL_AUDIO;
			else if (ServiceType == 0x0C)
				ServiceType = SERVICE_TYPE_DATA;
			if (ServiceType != 0)
				pServiceInfo->ServiceType = ServiceType;
		}

		// ロゴID更新
		const LogoTransmissionDescriptor *pLogoDesc = pDescBlock->GetDescriptor<LogoTransmissionDescriptor>();
		if (pLogoDesc != nullptr) {
			pServiceInfo->LogoID = pLogoDesc->GetLogoID();
		}

		ExtractCopyControlFromDescriptorBlock(pDescBlock, &pServiceInfo->SDTCopyControl);
	} else {
		pServiceInfo->SDTCopyControl = {};
	}
}


void AnalyzerFilter::OnPMTSection(const PSITableBase *pTable, const PSISection *pSection)
{
	// PMTが更新された
	LIBISDB_TRACE(LIBISDB_STR("AnalyzerFilter::OnPMTSection()\n"));

	const PMTTable *pPMTTable = dynamic_cast<const PMTTable *>(pTable);
	if (LIBISDB_TRACE_ERROR_IF(pPMTTable == nullptr))
		return;

	// サービスインデックスを検索
	const uint16_t ServiceID = pPMTTable->GetProgramNumberID();
	const int ServiceIndex = GetServiceIndexByID(ServiceID);
	if (ServiceIndex < 0)
		return;
	ServiceInfo &Info = m_ServiceList[ServiceIndex];

	// ESのPIDをストア
	Info.ESList.clear();
	Info.VideoESList.clear();
	Info.AudioESList.clear();
	Info.CaptionESList.clear();
	Info.DataCarrouselESList.clear();
	Info.OtherESList.clear();
	Info.ECMList.clear();

	for (int ESIndex = 0; ESIndex < pPMTTable->GetESCount(); ESIndex++) {
		ESInfo ES;

		ES.PID = pPMTTable->GetESPID(ESIndex);
		ES.StreamType = pPMTTable->GetStreamType(ESIndex);

		const DescriptorBlock *pDescBlock = pPMTTable->GetItemDescriptorBlock(ESIndex);
		bool IsDVBAC3 = false;
		bool IsDVBEAC3 = false;
		uint16_t DataComponentID = 0;
		bool HasDataComponentDesc = false;
		if (pDescBlock != nullptr) {
			const StreamIDDescriptor *pStreamIDDesc = pDescBlock->GetDescriptor<StreamIDDescriptor>();
			if (pStreamIDDesc != nullptr)
				ES.ComponentTag = pStreamIDDesc->GetComponentTag();

			const HierarchicalTransmissionDescriptor *pHierarchicalDesc =
				pDescBlock->GetDescriptor<HierarchicalTransmissionDescriptor>();
			if (pHierarchicalDesc != nullptr) {
				ES.QualityLevel = pHierarchicalDesc->GetQualityLevel();
				ES.HierarchicalReferencePID = pHierarchicalDesc->GetReferencePID();
			}

			const ISO639LanguageDescriptor *pLangDesc = pDescBlock->GetDescriptor<ISO639LanguageDescriptor>();
			if (pLangDesc != nullptr) {
				ISO639LanguageDescriptor::LanguageInfo LangInfo;
				if (pLangDesc->GetLanguageInfo(0, &LangInfo)) {
					ES.LanguageCode = LangInfo.LanguageCode;
					ES.AudioType = LangInfo.AudioType;
				}
			}

			const AACDescriptor *pAACDesc = pDescBlock->GetDescriptor<AACDescriptor>();
			if (pAACDesc != nullptr) {
				ES.AACProfileAndLevel = pAACDesc->GetProfileAndLevel();
				if (pAACDesc->HasAACType())
					ES.AACType = pAACDesc->GetAACType();
			}

			if (ES.StreamType == STREAM_TYPE_CAPTION) {
				if (pDescBlock->GetDescriptorByTag(0x6A_u8) != nullptr) {
					IsDVBAC3 = true;
				} else if (pDescBlock->GetDescriptorByTag(0x7A_u8) != nullptr) {
					IsDVBEAC3 = true;
				} else if (const DataComponentDescriptor *pDataCompDesc = pDescBlock->GetDescriptor<DataComponentDescriptor>();
						pDataCompDesc != nullptr) {
					HasDataComponentDesc = true;
					DataComponentID = pDataCompDesc->GetDataComponentID();
				}
			}
		}

		if (IsDVBAC3)
			ES.StreamType = STREAM_TYPE_AC3;
		else if (IsDVBEAC3)
			ES.StreamType = STREAM_TYPE_DOLBY_DIGITAL_PLUS;

		Info.ESList.push_back(ES);

		switch (ES.StreamType) {
		case STREAM_TYPE_MPEG1_VIDEO:
		case STREAM_TYPE_MPEG2_VIDEO:
		case STREAM_TYPE_MPEG4_VISUAL:
		case STREAM_TYPE_H264:
		case STREAM_TYPE_H265:
			Info.VideoESList.push_back(ES);
			break;

		case STREAM_TYPE_MPEG1_AUDIO:
		case STREAM_TYPE_MPEG2_AUDIO:
		case STREAM_TYPE_AAC:
		case STREAM_TYPE_MPEG4_AUDIO:
		case STREAM_TYPE_AC3:
		case STREAM_TYPE_DTS:
		case STREAM_TYPE_TRUEHD:
		case STREAM_TYPE_DOLBY_DIGITAL_PLUS:
			Info.AudioESList.push_back(ES);
			break;

		case STREAM_TYPE_CAPTION:
			if (!HasDataComponentDesc || (DataComponentID == 0x0008_u16) || (DataComponentID == 0x0012_u16))
				Info.CaptionESList.push_back(ES);
			else
				Info.OtherESList.push_back(ES);
			break;

		case STREAM_TYPE_DATA_CARROUSEL:
			Info.DataCarrouselESList.push_back(ES);
			break;

		default:
			Info.OtherESList.push_back(ES);
			break;
		}
	}

	// component_tag 順にソート (音声は ABNT NBR 15602-2 / ARIB の主音声 component_tag 0x10 を最優先)
	const auto ComponentTagCmp =
		[](const ESInfo &Info1, const ESInfo &Info2) -> bool {
			return Info1.ComponentTag < Info2.ComponentTag;
		};
	const auto AudioComponentTagCmp =
		[](const ESInfo &Info1, const ESInfo &Info2) -> bool {
			if ((Info1.ComponentTag == 0x10) != (Info2.ComponentTag == 0x10))
				return Info1.ComponentTag == 0x10;
			return Info1.ComponentTag < Info2.ComponentTag;
		};
	InsertionSort(Info.VideoESList, ComponentTagCmp);
	InsertionSort(Info.AudioESList, AudioComponentTagCmp);
	InsertionSort(Info.CaptionESList, ComponentTagCmp);
	InsertionSort(Info.DataCarrouselESList, ComponentTagCmp);

	if (const uint16_t PCRPID = pPMTTable->GetPCRPID(); PCRPID < 0x1FFF) {
		const uint16_t OldPCRPID = Info.PCRPID;
		Info.PCRPID = PCRPID;
		if (OldPCRPID != PID_INVALID && OldPCRPID != PCRPID) {
			bool UsedByOther = false;
			for (size_t i = 0; i < m_ServiceList.size(); i++) {
				if (static_cast<int>(i) != ServiceIndex && m_ServiceList[i].PCRPID == OldPCRPID) {
					UsedByOther = true;
					break;
				}
			}
			if (!UsedByOther && (m_PIDMapManager.GetMapTarget<PCRTable>(OldPCRPID) != nullptr))
				m_PIDMapManager.UnmapTarget(OldPCRPID);
		}
		if (m_PIDMapManager.GetMapTarget(PCRPID) == nullptr)
			m_PIDMapManager.MapTarget(PCRPID, new PCRTable);
	}

	// ECM, Parental Rating (PMT > EIT), Copy Control (PMT > EIT > SDT) & EWBS (0xFC)
	Info.ParentalRating = 0;
	Info.ParentalRatingCountryCode = 0;
	Info.Emergency = ServiceInfo::EmergencyInfo();
	Info.PMTCopyControl = ServiceInfo::CopyControlInfo();
	if (const DescriptorBlock *pPMTDesc = pPMTTable->GetPMTDescriptorBlock(); pPMTDesc != nullptr) {
		ExtractCopyControlFromDescriptorBlock(pPMTDesc, &Info.PMTCopyControl);

		if (const ParentalRatingDescriptor *pParentalDesc =
				pPMTDesc->GetDescriptor<ParentalRatingDescriptor>();
				pParentalDesc != nullptr && pParentalDesc->GetRatingCount() > 0) {
			ParentalRatingDescriptor::RatingInfo Rating;
			if (pParentalDesc->GetPreferredRatingInfo(&Rating)) {
				Info.ParentalRating = Rating.Rating;
				Info.ParentalRatingCountryCode = Rating.CountryCode;
			}
		}

		pPMTDesc->EnumDescriptors<CADescriptor>(
			[&Info](const CADescriptor *pCADesc) {
				ECMInfo ECM;

				ECM.CASystemID = pCADesc->GetCASystemID();
				ECM.PID = pCADesc->GetCAPID();

				Info.ECMList.push_back(ECM);
			});

		if (const EmergencyInformationDescriptor *pEmergDesc =
				pPMTDesc->GetDescriptor<EmergencyInformationDescriptor>();
				pEmergDesc != nullptr) {
			bool FoundExactService = false;
			for (int i = 0; i < pEmergDesc->GetServiceCount(); i++) {
				EmergencyInformationDescriptor::ServiceInfo Svc;
				if (pEmergDesc->GetServiceInfo(i, &Svc) && (Svc.ServiceID == Info.ServiceID)) {
					FoundExactService = true;
					Info.Emergency.FromPMT = true;
					if (Svc.StartEndFlag) {
						Info.Emergency.IsActive = true;
						Info.Emergency.SignalLevel = Svc.SignalLevel;
						Info.Emergency.ServiceID = Svc.ServiceID;
						Info.Emergency.AreaCodeList = Svc.AreaCodeList;
					}
					break;
				}
			}
			if (!FoundExactService) {
				for (int i = 0; i < pEmergDesc->GetServiceCount(); i++) {
					EmergencyInformationDescriptor::ServiceInfo Svc;
					if (pEmergDesc->GetServiceInfo(i, &Svc) && Svc.StartEndFlag) {
						Info.Emergency.IsActive = true;
						Info.Emergency.FromPMT = true;
						Info.Emergency.SignalLevel = Svc.SignalLevel;
						Info.Emergency.ServiceID = Svc.ServiceID;
						Info.Emergency.AreaCodeList = Svc.AreaCodeList;
						break;
					}
				}
			}
		}
	}

	if (!Info.Emergency.FromPMT && !m_NITInfo.EmergencyList.empty()) {
		for (const auto &Entry : m_NITInfo.EmergencyList) {
			if (Entry.IsActive && Entry.ServiceID == Info.ServiceID) {
				Info.Emergency = Entry;
				break;
			}
		}
	}

	// 更新済みマーク
	Info.IsPMTAcquired = true;

	// SDTからサービス情報を取得
	const SDTTableSet *pSDTTableSet = dynamic_cast<const SDTTableSet *>(m_PIDMapManager.GetMapTarget(PID_SDT));
	if (pSDTTableSet != nullptr) {
		const SDTTable *pSDTTable = pSDTTableSet->GetActualSDTTable();
		if (pSDTTable != nullptr) {
			const int SDTIndex = pSDTTable->GetServiceIndexByID(Info.ServiceID);
			if (SDTIndex >= 0)
				GetSDTServiceInfo(&Info, pSDTTable, SDTIndex);
		}
	}

	if (Info.ServiceType == SERVICE_TYPE_INVALID || Info.ServiceType == 0) {
		for (const auto &Stream : m_NetworkStreamList) {
			if ((m_TransportStreamID != TRANSPORT_STREAM_ID_INVALID)
					&& (Stream.TransportStreamID != m_TransportStreamID))
				continue;
			for (const auto &NetSrv : Stream.ServiceList) {
				if (NetSrv.ServiceID == Info.ServiceID && NetSrv.ServiceType != SERVICE_TYPE_INVALID && NetSrv.ServiceType != 0) {
					if (NetSrv.ServiceType == 0x11 || NetSrv.ServiceType == 0x16 || NetSrv.ServiceType == 0x19 || NetSrv.ServiceType == 0x1F)
						Info.ServiceType = SERVICE_TYPE_DIGITAL_TV;
					else if (NetSrv.ServiceType == 0x0A)
						Info.ServiceType = SERVICE_TYPE_DIGITAL_AUDIO;
					else if (NetSrv.ServiceType == 0x0C)
						Info.ServiceType = SERVICE_TYPE_DATA;
					else
						Info.ServiceType = NetSrv.ServiceType;
					break;
				}
			}
			if (Info.ServiceType != SERVICE_TYPE_INVALID && Info.ServiceType != 0)
				break;
		}
	}
	if (Info.ServiceType == SERVICE_TYPE_INVALID || Info.ServiceType == 0) {
		if (Is1SegService(ServiceIndex))
			Info.ServiceType = SERVICE_TYPE_DATA;
		else if (!Info.VideoESList.empty())
			Info.ServiceType = SERVICE_TYPE_DIGITAL_TV;
		else if (!Info.AudioESList.empty())
			Info.ServiceType = SERVICE_TYPE_DIGITAL_AUDIO;
	}

#ifdef LIBISDB_ENABLE_TRACE
	LIBISDB_TRACE(LIBISDB_STR("service_id : {:04X}\n"), Info.ServiceID);
	for (size_t i = 0; i < Info.ESList.size(); i++) {
		const ESInfo &ES = Info.ESList[i];
		LIBISDB_TRACE(LIBISDB_STR("ES[{:2}] : PID {:04X} / stream_type {:02X}\n"), i, ES.PID, ES.StreamType);
	}
#endif

	QueuePendingEvent(PendingEventType::PMTUpdated, ServiceID);
}


void AnalyzerFilter::UpdateSDTServiceList(const SDTTable *pSDTTable, ReturnArg<SDTServiceList> List)
{
	ARIBString Name;

	List->resize(pSDTTable->GetServiceCount());

	for (int SDTIndex = 0; SDTIndex < pSDTTable->GetServiceCount(); SDTIndex++) {
		SDTServiceInfo &Service = (*List)[SDTIndex];

		Service.ServiceID = pSDTTable->GetServiceID(SDTIndex);
		Service.RunningStatus = pSDTTable->GetRunningStatus(SDTIndex);
		Service.FreeCAMode = pSDTTable->GetFreeCAMode(SDTIndex);

		Service.ProviderName.clear();
		Service.ServiceName.clear();
		Service.ServiceType = SERVICE_TYPE_INVALID;
		Service.LogoID = LOGO_ID_INVALID;

		const DescriptorBlock *pDescBlock = pSDTTable->GetItemDescriptorBlock(SDTIndex);
		if (pDescBlock != nullptr) {
			const ServiceDescriptor *pServiceDesc = pDescBlock->GetDescriptor<ServiceDescriptor>();
			if (pServiceDesc != nullptr) {
				if (pServiceDesc->GetProviderName(&Name))
					m_StringDecoder.Decode(Name, &Service.ProviderName);
				if (pServiceDesc->GetServiceName(&Name))
					m_StringDecoder.Decode(Name, &Service.ServiceName);
				uint8_t ServiceType = pServiceDesc->GetServiceType();
				if (ServiceType == 0x11 || ServiceType == 0x16 || ServiceType == 0x19 || ServiceType == 0x1F)
					ServiceType = SERVICE_TYPE_DIGITAL_TV;
				else if (ServiceType == 0x0A)
					ServiceType = SERVICE_TYPE_DIGITAL_AUDIO;
				else if (ServiceType == 0x0C)
					ServiceType = SERVICE_TYPE_DATA;
				Service.ServiceType = ServiceType;
			}

			const LogoTransmissionDescriptor *pLogoDesc = pDescBlock->GetDescriptor<LogoTransmissionDescriptor>();
			if (pLogoDesc != nullptr) {
				Service.LogoID = pLogoDesc->GetLogoID();
			}
		}
	}
}


void AnalyzerFilter::UpdateSDTStreamMap(const SDTTable *pSDTTable, SDTStreamMap *pStreamMap)
{
	const uint16_t TransportStreamID = pSDTTable->GetTransportStreamID();
	const uint16_t NetworkID = pSDTTable->GetOriginalNetworkID();

	auto Result = pStreamMap->emplace(
		std::piecewise_construct,
		std::forward_as_tuple(SDTStreamMapKey(NetworkID, TransportStreamID)),
		std::forward_as_tuple());

	SDTStreamInfo &Info = Result.first->second;

	Info.TransportStreamID = TransportStreamID;
	Info.OriginalNetworkID = NetworkID;

	UpdateSDTServiceList(pSDTTable, &Info.ServiceList);
}


void AnalyzerFilter::OnSDTSection(const PSITableBase *pTable, const PSISection *pSection)
{
	// SDT が更新された
	LIBISDB_TRACE(LIBISDB_STR("AnalyzerFilter::OnSDTSection()\n"));

	const SDTTableSet *pTableSet = dynamic_cast<const SDTTableSet *>(pTable);
	if (LIBISDB_TRACE_ERROR_IF(pTableSet == nullptr))
		return;

	const uint8_t TableID = pTableSet->GetLastUpdatedTableID();

	if (TableID == SDTTable::TABLE_ID_ACTUAL) {
		// 現在の TS の SDT
		const SDTTable *pSDTTable = pTableSet->GetActualSDTTable();
		if (pSDTTable == nullptr)
			return;

		// ここで引っ掛かる場合、PAT と SDT で transport_stream_id が違っている
		LIBISDB_ASSERT((m_TransportStreamID == TRANSPORT_STREAM_ID_INVALID) || (m_TransportStreamID == pSDTTable->GetTransportStreamID()));
		// ここで引っ掛かる場合、NIT と SDT で network_id が違っている
		LIBISDB_ASSERT((m_NetworkID == NETWORK_ID_INVALID) || (m_NetworkID == pSDTTable->GetOriginalNetworkID()));

		const uint16_t OldTransportStreamID = m_TransportStreamID;
		m_TransportStreamID = pSDTTable->GetTransportStreamID();
		m_NetworkID = pSDTTable->GetOriginalNetworkID();

		LIBISDB_TRACE(LIBISDB_STR("transport_stream_id : {:04X}\n"), m_TransportStreamID);
		LIBISDB_TRACE(LIBISDB_STR("network_id          : {:04X}\n"), m_NetworkID);

		UpdateSDTServiceList(pSDTTable, &m_SDTServiceList);

		for (int SDTIndex = 0; SDTIndex < pSDTTable->GetServiceCount(); SDTIndex++) {
			// サービスIDを検索
			const int ServiceIndex = GetServiceIndexByID(pSDTTable->GetServiceID(SDTIndex));
			if (ServiceIndex >= 0)
				GetSDTServiceInfo(&m_ServiceList[ServiceIndex], pSDTTable, SDTIndex);
		}

		UpdateSDTStreamMap(pSDTTable, &m_SDTStreamMap);

		m_SDTUpdated = true;

		QueuePendingEvent(PendingEventType::SDTUpdated);

		if (m_NITUpdated && (m_TransportStreamID != OldTransportStreamID)) {
			UpdateNITCurrentTSInfo();
			QueuePendingEvent(PendingEventType::NITUpdated);
		}
	} else if (TableID == SDTTable::TABLE_ID_OTHER) {
		// 他のTSのSDT
		const SDTOtherTable *pSDTOtherTable = pTableSet->GetOtherSDTTable();
		if (pSDTOtherTable == nullptr)
			return;

		for (int Table = 0; Table < pSDTOtherTable->GetTableCount(); Table++) {
			if (!pSDTOtherTable->IsSectionComplete(Table))
				continue;

			for (uint16_t Section = 0; Section < pSDTOtherTable->GetSectionCount(Table); Section++) {
				const SDTTable *pSDTTable = dynamic_cast<const SDTTable *>(pSDTOtherTable->GetSection(Table, Section));

				if (pSDTTable != nullptr)
					UpdateSDTStreamMap(pSDTTable, &m_SDTStreamMap);
			}
		}
	}
}


void AnalyzerFilter::UpdateNITCurrentTSInfo()
{
	const NITMultiTable *pNITMultiTable = m_PIDMapManager.GetMapTarget<NITMultiTable>(PID_NIT);
	if ((pNITMultiTable == nullptr) || !pNITMultiTable->IsNITComplete())
		return;

	m_NITInfo.PartialReceptionServiceList.clear();
	m_NITInfo.TSName.clear();
	m_NITInfo.RemoteControlKeyID = 0;
	m_NITInfo.EmergencyList.clear();
	bool MatchedCurrentTS = false;

	if (const NITTable *pFirstNIT = pNITMultiTable->GetNITTable(0); pFirstNIT != nullptr) {
		ExtractEmergencyFromDescriptorBlock(pFirstNIT->GetNetworkDescriptorBlock(), &m_NITInfo.EmergencyList);
	}
	const size_t NetworkEmergencyCount = m_NITInfo.EmergencyList.size();

	const SDTTable *pActualSDT = nullptr;
	if (const SDTTableSet *pSDTTableSet = dynamic_cast<const SDTTableSet *>(m_PIDMapManager.GetMapTarget(PID_SDT));
			pSDTTableSet != nullptr) {
		pActualSDT = pSDTTableSet->GetActualSDTTable();
	}

	for (uint16_t SectionNo = 0; SectionNo < pNITMultiTable->GetNITSectionCount(); SectionNo++) {
		const NITTable *pNITTable = pNITMultiTable->GetNITTable(SectionNo);
		if (pNITTable == nullptr)
			break;

		for (int i = 0; i < pNITTable->GetTransportStreamCount(); i++) {
			const DescriptorBlock *pDescBlock = pNITTable->GetItemDescriptorBlock(i);
			if (pDescBlock == nullptr)
				continue;

			const uint16_t TSID = pNITTable->GetTransportStreamID(i);
			const bool IsCurrentTS =
				(m_TransportStreamID != TRANSPORT_STREAM_ID_INVALID) &&
				(TSID == m_TransportStreamID);

			if (IsCurrentTS || (m_TransportStreamID == TRANSPORT_STREAM_ID_INVALID)) {
				const ServiceListDescriptor *pServiceListDesc =
					pDescBlock->GetDescriptor<ServiceListDescriptor>();
				if (pServiceListDesc != nullptr) {
					for (int j = 0; j < pServiceListDesc->GetServiceCount(); j++) {
						ServiceListDescriptor::ServiceInfo Info;
						if (pServiceListDesc->GetServiceInfo(j, &Info)) {
							if (Info.ServiceType == 0x11 || Info.ServiceType == 0x16 || Info.ServiceType == 0x19 || Info.ServiceType == 0x1F)
								Info.ServiceType = SERVICE_TYPE_DIGITAL_TV;
							else if (Info.ServiceType == 0x0A)
								Info.ServiceType = SERVICE_TYPE_DIGITAL_AUDIO;
							else if (Info.ServiceType == 0x0C)
								Info.ServiceType = SERVICE_TYPE_DATA;
							const int Index = GetServiceIndexByID(Info.ServiceID);
							if (Index >= 0) {
								ServiceInfo &Service = m_ServiceList[Index];
								const bool HasSDTEntry =
									(pActualSDT != nullptr) && (pActualSDT->GetServiceIndexByID(Info.ServiceID) >= 0);
								if (Service.ServiceType == SERVICE_TYPE_INVALID || !HasSDTEntry)
									Service.ServiceType = Info.ServiceType;
							}
						}
					}
				}
			}

			if (IsCurrentTS || (!MatchedCurrentTS && (SectionNo == 0) && (i == 0))) {
				if (IsCurrentTS && !MatchedCurrentTS) {
					m_NITInfo.PartialReceptionServiceList.clear();
					m_NITInfo.TSName.clear();
					m_NITInfo.RemoteControlKeyID = 0;
					m_NITInfo.EmergencyList.resize(NetworkEmergencyCount);
				}

				const PartialReceptionDescriptor *pPartialDesc =
					pDescBlock->GetDescriptor<PartialReceptionDescriptor>();
				if (pPartialDesc != nullptr) {
					for (int j = 0; j < pPartialDesc->GetServiceCount(); j++) {
						const uint16_t PartialServiceID = pPartialDesc->GetServiceID(j);
						if (PartialServiceID != SERVICE_ID_INVALID
								&& std::find(
									m_NITInfo.PartialReceptionServiceList.begin(),
									m_NITInfo.PartialReceptionServiceList.end(),
									PartialServiceID) == m_NITInfo.PartialReceptionServiceList.end()) {
							m_NITInfo.PartialReceptionServiceList.push_back(PartialServiceID);
						}
					}
				}

				const TSInformationDescriptor *pTSInfoDesc =
					pDescBlock->GetDescriptor<TSInformationDescriptor>();
				if (pTSInfoDesc != nullptr) {
					ARIBString Name;
					if (pTSInfoDesc->GetTSName(&Name))
						m_StringDecoder.Decode(Name, &m_NITInfo.TSName);
					const uint8_t KeyID = pTSInfoDesc->GetRemoteControlKeyID();
					m_NITInfo.RemoteControlKeyID = (KeyID >= 1 && KeyID <= 99) ? KeyID : 0;
				}

				ExtractEmergencyFromDescriptorBlock(pDescBlock, &m_NITInfo.EmergencyList);

				if (IsCurrentTS)
					MatchedCurrentTS = true;
			}
		}
	}

	ApplyNITEmergencyFallback();
}


void AnalyzerFilter::OnNITSection(const PSITableBase *pTable, const PSISection *pSection)
{
	// NIT が更新された
	LIBISDB_TRACE(LIBISDB_STR("AnalyzerFilter::OnNITSection()\n"));

	const NITMultiTable *pNITMultiTable = dynamic_cast<const NITMultiTable *>(pTable);
	if (LIBISDB_TRACE_ERROR_IF(pNITMultiTable == nullptr)
			|| !pNITMultiTable->IsNITComplete())
		return;

	const NITTable *pNITTable = pNITMultiTable->GetNITTable(0);
	if (pNITTable == nullptr)
		return;

	if (!m_SDTUpdated || (m_NetworkID == NETWORK_ID_INVALID))
		m_NetworkID = pNITTable->GetNetworkID();

	LIBISDB_TRACE(LIBISDB_STR("network_id : {:04X}\n"), m_NetworkID);

	// ネットワーク情報取得
	{
		m_NITInfo.Reset();

		ARIBString Name;
		if (pNITTable->GetNetworkName(&Name))
			m_StringDecoder.Decode(Name, &m_NITInfo.NetworkName);

		const DescriptorBlock *pDescBlock = pNITTable->GetNetworkDescriptorBlock();
		if (pDescBlock != nullptr) {
			const SystemManagementDescriptor *pSysManageDesc =
				pDescBlock->GetDescriptor<SystemManagementDescriptor>();
			if (pSysManageDesc != nullptr) {
				m_NITInfo.BroadcastingFlag = pSysManageDesc->GetBroadcastingFlag();
				m_NITInfo.BroadcastingID   = pSysManageDesc->GetBroadcastingID();
			}
			ExtractEmergencyFromDescriptorBlock(pDescBlock, &m_NITInfo.EmergencyList);
		}
	}

	// TS リスト取得
	m_NetworkStreamList.clear();
	m_NITInfo.PartialReceptionServiceList.clear();
	bool MatchedCurrentTS = false;

	for (uint16_t SectionNo = 0; SectionNo < pNITMultiTable->GetNITSectionCount(); SectionNo++) {
		if (SectionNo > 0) {
			pNITTable = pNITMultiTable->GetNITTable(SectionNo);
			if (pNITTable == nullptr)
				break;
		}

		for (int i = 0; i < pNITTable->GetTransportStreamCount(); i++) {
			const DescriptorBlock *pDescBlock = pNITTable->GetItemDescriptorBlock(i);

			if (pDescBlock != nullptr) {
				NetworkStreamInfo &StreamInfo = m_NetworkStreamList.emplace_back();

				StreamInfo.TransportStreamID = pNITTable->GetTransportStreamID(i);
				StreamInfo.OriginalNetworkID = pNITTable->GetOriginalNetworkID(i);

				const bool IsCurrentTS =
					(m_TransportStreamID != TRANSPORT_STREAM_ID_INVALID) &&
					(StreamInfo.TransportStreamID == m_TransportStreamID);

				// サービスリスト取得
				const ServiceListDescriptor *pServiceListDesc =
					pDescBlock->GetDescriptor<ServiceListDescriptor>();
				if (pServiceListDesc != nullptr) {
					for (int j = 0; j < pServiceListDesc->GetServiceCount(); j++) {
						ServiceListDescriptor::ServiceInfo Info;

						if (pServiceListDesc->GetServiceInfo(j, &Info)) {
							if (Info.ServiceType == 0x11 || Info.ServiceType == 0x16 || Info.ServiceType == 0x19 || Info.ServiceType == 0x1F)
								Info.ServiceType = SERVICE_TYPE_DIGITAL_TV;
							else if (Info.ServiceType == 0x0A)
								Info.ServiceType = SERVICE_TYPE_DIGITAL_AUDIO;
							else if (Info.ServiceType == 0x0C)
								Info.ServiceType = SERVICE_TYPE_DATA;
							StreamInfo.ServiceList.push_back(Info);

							if (IsCurrentTS || (m_TransportStreamID == TRANSPORT_STREAM_ID_INVALID)) {
								const int Index = GetServiceIndexByID(Info.ServiceID);
								if (Index >= 0) {
									ServiceInfo &Service = m_ServiceList[Index];
									if (Service.ServiceType == SERVICE_TYPE_INVALID || !m_SDTUpdated)
										Service.ServiceType = Info.ServiceType;
								}
							}
						}
					}
				}

				// 部分受信記述子 (1-Seg / ISDB-Tb)
				if (IsCurrentTS || (!MatchedCurrentTS && (SectionNo == 0) && (i == 0))) {
					if (IsCurrentTS && !MatchedCurrentTS) {
						m_NITInfo.PartialReceptionServiceList.clear();
						m_NITInfo.TSName.clear();
						m_NITInfo.RemoteControlKeyID = 0;
					}

					const PartialReceptionDescriptor *pPartialDesc =
						pDescBlock->GetDescriptor<PartialReceptionDescriptor>();
					if (pPartialDesc != nullptr) {
						for (int j = 0; j < pPartialDesc->GetServiceCount(); j++) {
							const uint16_t PartialServiceID = pPartialDesc->GetServiceID(j);
							if (PartialServiceID != SERVICE_ID_INVALID
									&& std::find(
										m_NITInfo.PartialReceptionServiceList.begin(),
										m_NITInfo.PartialReceptionServiceList.end(),
										PartialServiceID) == m_NITInfo.PartialReceptionServiceList.end()) {
								m_NITInfo.PartialReceptionServiceList.push_back(PartialServiceID);
							}
						}
					}

					const TSInformationDescriptor *pTSInfoDesc =
						pDescBlock->GetDescriptor<TSInformationDescriptor>();
					if (pTSInfoDesc != nullptr) {
						ARIBString Name;
						if (pTSInfoDesc->GetTSName(&Name))
							m_StringDecoder.Decode(Name, &m_NITInfo.TSName);
						const uint8_t KeyID = pTSInfoDesc->GetRemoteControlKeyID();
						m_NITInfo.RemoteControlKeyID = (KeyID >= 1 && KeyID <= 99) ? KeyID : 0;
					}

					ExtractEmergencyFromDescriptorBlock(pDescBlock, &m_NITInfo.EmergencyList);

					if (IsCurrentTS)
						MatchedCurrentTS = true;
				}
			}
		}
	}

	ApplyNITEmergencyFallback();

	m_NITUpdated = true;

	QueuePendingEvent(PendingEventType::NITUpdated);
}


void AnalyzerFilter::OnBITSection(const PSITableBase *pTable, const PSISection *pSection)
{
	// BIT が更新された
	LIBISDB_TRACE(LIBISDB_STR("AnalyzerFilter::OnBITSection()\n"));

	QueuePendingEvent(PendingEventType::BITUpdated);
}


#ifdef LIBISDB_ANALYZER_FILTER_EIT_SUPPORT
void AnalyzerFilter::OnEITSection(const PSITableBase *pTable, const PSISection *pSection)
{
	// EITが更新された
	LIBISDB_TRACE(LIBISDB_STR("AnalyzerFilter::OnEITSection()\n"));

	m_EITUpdated = true;

	// 通知イベント設定
	// (PATがまだ来ていない場合は番組情報の取得関数が失敗するため保留にする)
	if (m_PATUpdated)
		QueuePendingEvent(PendingEventType::EITUpdated);
}
#endif


void AnalyzerFilter::OnCATSection(const PSITableBase *pTable, const PSISection *pSection)
{
	// CATが更新された
	LIBISDB_TRACE(LIBISDB_STR("AnalyzerFilter::OnCATSection()\n"));

	const CATTable *pCATTable = dynamic_cast<const CATTable *>(pTable);
	if (LIBISDB_TRACE_ERROR_IF(pCATTable == nullptr))
		return;

	// EMMのPIDリストを取得
	m_EMMPIDList.clear();
	const DescriptorBlock *pDescBlock = pCATTable->GetCATDescriptorBlock();
	pDescBlock->EnumDescriptors<CADescriptor>(
		[this](const CADescriptor *pCADesc) {
			if (pCADesc->GetCAPID() < 0x1FFF)
				m_EMMPIDList.push_back(pCADesc->GetCAPID());
		});

	QueuePendingEvent(PendingEventType::CATUpdated);
}


void AnalyzerFilter::OnTOTSection(const PSITableBase *pTable, const PSISection *pSection)
{
	// TOTが更新された

	// 現在のPCRを記憶
	uint16_t PCRPID = PID_INVALID;

	if (!m_ServiceList.empty()) {
		int Index = -1;

		if (m_TOTInterpolation.PCRPID != PID_INVALID) {
			for (size_t i = 0; i < m_ServiceList.size(); i++) {
				if (m_ServiceList[i].PCRPID == m_TOTInterpolation.PCRPID) {
					Index = static_cast<int>(i);
					break;
				}
			}
		}

		if (Index < 0) {
			for (size_t i = 0; i < m_ServiceList.size(); i++) {
				if (m_ServiceList[i].PCRPID != PID_INVALID) {
					Index = static_cast<int>(i);
					break;
				}
			}
		}

		if (Index >= 0) {
			const uint64_t PCRTime = GetPCRTimeStamp(Index);
			if (PCRTime != PCR_INVALID) {
				PCRPID = m_ServiceList[Index].PCRPID;
				m_TOTInterpolation.PCRTime = PCRTime;
			}
		}
	}

	m_TOTInterpolation.PCRPID = PCRPID;

	QueuePendingEvent(PendingEventType::TOTUpdated);
}


} // namespace LibISDB
