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
 @file   CaptionFilter.cpp
 @brief  字幕フィルタ
 @author DBCTRADO
*/


#include "../LibISDBPrivate.hpp"
#include "CaptionFilter.hpp"
#include "../TS/Tables.hpp"
#include "../Base/DebugDef.hpp"


namespace LibISDB
{


namespace
{


class CaptionStream : public PIDMapTarget
{
// PIDMapTarget
	bool StorePacket(const TSPacket *pPacket) override
	{
		m_CaptionParser.StorePacket(pPacket);
		return false;
	}

	void OnPIDUnmapped(uint16_t PID) override
	{
		delete this;
	}

	CaptionParser m_CaptionParser;
	bool m_OneSeg;

public:
	CaptionStream(bool OneSeg)
		: m_CaptionParser(OneSeg)
		, m_OneSeg(OneSeg)
	{
	}

	bool IsOneSeg() const noexcept { return m_OneSeg; }

	void SetCaptionHandler(CaptionParser::CaptionHandler *pHandler)
	{
		m_CaptionParser.SetCaptionHandler(pHandler);
	}

	void SetDRCSMap(CaptionParser::DRCSMap *pDRCSMap)
	{
		m_CaptionParser.SetDRCSMap(pDRCSMap);
	}

	CaptionParser * GetParser() { return &m_CaptionParser; }
};


}




CaptionFilter::CaptionFilter()
	: m_FollowActiveService(true)
	, m_TargetServiceID(SERVICE_ID_INVALID)
	, m_TargetComponentTag(0xFF)
	, m_TargetESPID(PID_INVALID)

	, m_pCaptionHandler(nullptr)
	, m_pDRCSMap(nullptr)
{
	Reset();
}


void CaptionFilter::Reset()
{
	BlockLock Lock(m_FilterLock);

	m_ServiceList.clear();

	m_TargetESPID = PID_INVALID;

	m_PIDMapManager.UnmapAllTargets();

	m_PIDMapManager.MapTarget(
		PID_PAT, PSITableBase::CreateWithHandler<PATTable>(&CaptionFilter::OnPATSection, this));
}


void CaptionFilter::SetActiveServiceID(uint16_t ServiceID)
{
	if (m_FollowActiveService)
		SetTargetStream(ServiceID);
}


bool CaptionFilter::ProcessData(DataStream *pData)
{
	if (pData->Is<TSPacket>())
		m_PIDMapManager.StorePacketStream(pData);

	return true;
}


bool CaptionFilter::SetTargetStream(uint16_t ServiceID, uint8_t ComponentTag)
{
	BlockLock Lock(m_FilterLock);

	LIBISDB_TRACE(LIBISDB_STR("Select caption : service_id {:04X} / component_tag {:02X}\n"), ServiceID, ComponentTag);

	if (m_TargetESPID != PID_INVALID) {
		CaptionStream *pStream = m_PIDMapManager.GetMapTarget<CaptionStream>(m_TargetESPID);

		if (pStream != nullptr) {
			pStream->SetCaptionHandler(nullptr);
			pStream->SetDRCSMap(nullptr);
		}

		m_TargetESPID = PID_INVALID;
	}

	const int Index = GetServiceIndexByID(ServiceID);
	if (Index >= 0) {
		uint16_t TargetESPID = PID_INVALID;

		if (ComponentTag == 0xFF) {
			if (!m_ServiceList[Index].CaptionESList.empty())
				TargetESPID = m_ServiceList[Index].CaptionESList[0].PID;
		} else {
			for (auto const &e : m_ServiceList[Index].CaptionESList) {
				if (e.ComponentTag == ComponentTag) {
					TargetESPID = e.PID;
					break;
				}
			}
		}

		if (TargetESPID != PID_INVALID) {
			CaptionStream *pStream = m_PIDMapManager.GetMapTarget<CaptionStream>(TargetESPID);

			if (pStream != nullptr) {
				pStream->SetCaptionHandler(this);
				pStream->SetDRCSMap(m_pDRCSMap);
				m_TargetESPID = TargetESPID;
			}
		}
	}

	m_TargetServiceID = ServiceID;
	m_TargetComponentTag = ComponentTag;

	return true;
}


void CaptionFilter::SetFollowActiveService(bool Follow)
{
	BlockLock Lock(m_FilterLock);

	m_FollowActiveService = Follow;
}


void CaptionFilter::SetCaptionHandler(Handler *pHandler)
{
	BlockLock Lock(m_FilterLock);

	m_pCaptionHandler = pHandler;
}


void CaptionFilter::SetDRCSMap(DRCSMap *pDRCSMap)
{
	BlockLock Lock(m_FilterLock);

	m_pDRCSMap = pDRCSMap;

	CaptionParser *pParser = GetCurrentCaptionParser();
	if (pParser != nullptr)
		pParser->SetDRCSMap(pDRCSMap);
}


int CaptionFilter::GetLanguageCount() const
{
	BlockLock Lock(m_FilterLock);

	const CaptionParser *pParser = GetCurrentCaptionParser();
	if (pParser == nullptr)
		return 0;

	return pParser->GetLanguageCount();
}


uint32_t CaptionFilter::GetLanguageCode(uint8_t LanguageTag) const
{
	BlockLock Lock(m_FilterLock);

	const CaptionParser *pParser = GetCurrentCaptionParser();
	if (pParser == nullptr)
		return 0;

	return pParser->GetLanguageCodeByTag(LanguageTag);
}


void CaptionFilter::OnLanguageUpdate(CaptionParser *pParser)
{
	if (m_pCaptionHandler != nullptr)
		m_pCaptionHandler->OnLanguageUpdate(this, pParser);
}


void CaptionFilter::OnCaption(
	CaptionParser *pParser, uint8_t Language, const CharType *pText,
	const ARIBStringDecoder::FormatList *pFormatList)
{
	if (m_pCaptionHandler != nullptr)
		m_pCaptionHandler->OnCaption(this, pParser, Language, pText, pFormatList);
}


int CaptionFilter::GetServiceIndexByID(uint16_t ServiceID) const
{
	for (size_t i = 0; i < m_ServiceList.size(); i++) {
		if (m_ServiceList[i].ServiceID == ServiceID)
			return static_cast<int>(i);
	}
	return -1;
}


CaptionParser * CaptionFilter::GetCurrentCaptionParser() const
{
	if (m_TargetESPID != PID_INVALID) {
		CaptionStream *pStream = m_PIDMapManager.GetMapTarget<CaptionStream>(m_TargetESPID);

		if (pStream != nullptr)
			return pStream->GetParser();
	}

	return nullptr;
}


void CaptionFilter::OnPATSection(const PSITableBase *pTable, const PSISection *pSection)
{
	const PATTable *pPATTable = dynamic_cast<const PATTable *>(pTable);
	if (LIBISDB_TRACE_ERROR_IF(pPATTable == nullptr))
		return;

	// 現PMTのPIDをアンマップする
	for (size_t i = 0; i < m_ServiceList.size(); i++) {
		if (m_ServiceList[i].PMTPID != PID_PAT
				&& m_PIDMapManager.GetMapTarget<PMTTable>(m_ServiceList[i].PMTPID) != nullptr)
			m_PIDMapManager.UnmapTarget(m_ServiceList[i].PMTPID);
		for (size_t j = 0; j < m_ServiceList[i].CaptionESList.size(); j++) {
			const uint16_t CapPID = m_ServiceList[i].CaptionESList[j].PID;
			if (CapPID != PID_PAT
					&& m_PIDMapManager.GetMapTarget<CaptionStream>(CapPID) != nullptr)
				m_PIDMapManager.UnmapTarget(CapPID);
		}
	}

	m_TargetESPID = PID_INVALID;

	m_ServiceList.resize(pPATTable->GetProgramCount());

	for (size_t i = 0; i < m_ServiceList.size(); i++) {
		const uint16_t PMTPID = pPATTable->GetPMTPID(static_cast<uint16_t>(i));

		m_ServiceList[i].ServiceID = pPATTable->GetProgramNumber(static_cast<uint16_t>(i));
		m_ServiceList[i].PMTPID = PMTPID;
		m_ServiceList[i].CaptionESList.clear();

		if (PMTPID != PID_PAT && PMTPID < 0x1FFF
				&& (m_PIDMapManager.GetMapTarget(PMTPID) == nullptr
					|| m_PIDMapManager.GetMapTarget<PMTTable>(PMTPID) != nullptr)) {
			m_PIDMapManager.MapTarget(PMTPID, PSITableBase::CreateWithHandler<PMTTable>(&CaptionFilter::OnPMTSection, this));
		}
	}
}


void CaptionFilter::OnPMTSection(const PSITableBase *pTable, const PSISection *pSection)
{
	const PMTTable *pPMTTable = dynamic_cast<const PMTTable *>(pTable);
	if (LIBISDB_TRACE_ERROR_IF(pPMTTable == nullptr))
		return;

	const int ServiceIndex = GetServiceIndexByID(pPMTTable->GetProgramNumberID());
	if (ServiceIndex < 0)
		return;

	ServiceInfo &Info = m_ServiceList[ServiceIndex];

	const std::vector<CaptionESInfo> OldCaptionESList = Info.CaptionESList;
	Info.CaptionESList.clear();

	for (int ESIndex = 0; ESIndex < pPMTTable->GetESCount(); ESIndex++) {
		const uint8_t StreamType = pPMTTable->GetStreamType(ESIndex);

		if (StreamType == STREAM_TYPE_CAPTION) {
			CaptionESInfo CaptionInfo;

			CaptionInfo.PID = pPMTTable->GetESPID(ESIndex);
			CaptionInfo.ComponentTag = 0xFF;

			bool IsCaptionStream = true;
			bool IsProfileC = Is1SegPMTPID(Info.PMTPID);

			const DescriptorBlock *pDescBlock = pPMTTable->GetItemDescriptorBlock(ESIndex);
			if (pDescBlock != nullptr) {
				if ((pDescBlock->GetDescriptorByTag(0x6A_u8) != nullptr)
						|| (pDescBlock->GetDescriptorByTag(0x7A_u8) != nullptr)) {
					// DVB AC-3 / E-AC-3 audio carried in stream_type 0x06
					IsCaptionStream = false;
				}

				const DataComponentDescriptor *pDataCompDesc = pDescBlock->GetDescriptor<DataComponentDescriptor>();
				if (pDataCompDesc != nullptr) {
					const uint16_t DataCompID = pDataCompDesc->GetDataComponentID();
					if (DataCompID == 0x0012_u16)
						IsProfileC = true;
					else if (DataCompID != 0x0008_u16)
						IsCaptionStream = false;
				}

				const StreamIDDescriptor *pStreamIDDesc = pDescBlock->GetDescriptor<StreamIDDescriptor>();
				if (pStreamIDDesc != nullptr) {
					CaptionInfo.ComponentTag = pStreamIDDesc->GetComponentTag();
					if (CaptionInfo.ComponentTag == 0x87_u8)
						IsProfileC = true;
				}
			}

			if (!IsCaptionStream)
				continue;

			PIDMapTarget *pExistingTarget = m_PIDMapManager.GetMapTarget(CaptionInfo.PID);
			if (pExistingTarget == nullptr) {
				Info.CaptionESList.push_back(CaptionInfo);
				CaptionStream *pStream = new CaptionStream(IsProfileC);
				m_PIDMapManager.MapTarget(CaptionInfo.PID, pStream);
			} else if (CaptionStream *pExistingStream = dynamic_cast<CaptionStream *>(pExistingTarget);
					pExistingStream != nullptr) {
				Info.CaptionESList.push_back(CaptionInfo);
				if (pExistingStream->IsOneSeg() != IsProfileC) {
					CaptionStream *pStream = new CaptionStream(IsProfileC);
					m_PIDMapManager.MapTarget(CaptionInfo.PID, pStream);
				}
			}
		}
	}

	// Sort by ComponentTag ascending so closed captions (0x30) precede superimpose (0x38)
	for (size_t i = 1; i < Info.CaptionESList.size(); i++) {
		const CaptionESInfo Key = Info.CaptionESList[i];
		size_t j = i;
		while (j > 0 && Key.ComponentTag < Info.CaptionESList[j - 1].ComponentTag) {
			Info.CaptionESList[j] = Info.CaptionESList[j - 1];
			--j;
		}
		Info.CaptionESList[j] = Key;
	}

	// Unmap old caption PIDs that are no longer referenced by any service
	for (const auto &OldES : OldCaptionESList) {
		bool StillUsed = false;
		for (const auto &Svc : m_ServiceList) {
			for (const auto &CurES : Svc.CaptionESList) {
				if (CurES.PID == OldES.PID) {
					StillUsed = true;
					break;
				}
			}
			if (StillUsed)
				break;
		}
		if (!StillUsed && (m_PIDMapManager.GetMapTarget<CaptionStream>(OldES.PID) != nullptr))
			m_PIDMapManager.UnmapTarget(OldES.PID);
	}

	SetTargetStream(m_TargetServiceID, m_TargetComponentTag);
}


} // namespace LibISDB
