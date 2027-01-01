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
 @file   ViewerEngine.cpp
 @brief  ビューアエンジン
 @author DBCTRADO
*/


#include "../../LibISDBPrivate.hpp"
#include "../../LibISDBWindows.hpp"
#include "ViewerEngine.hpp"
#include "../../Base/DebugDef.hpp"


namespace LibISDB
{


ViewerEngine::ViewerEngine() noexcept
	: m_pViewer(nullptr)
	, m_PlayRadio(true)
{
}


bool ViewerEngine::BuildViewer(const ViewerFilter::OpenSettings &Settings)
{
	const FilterGraph::IDType FilterID = m_FilterGraph.GetFilterID(m_pViewer);
	if (FilterID == 0) {
		return false;
	}

	m_EngineLock.Lock();
	m_FilterGraph.DisconnectFilter(FilterID, FilterGraph::ConnectDirection::Upstream);
	m_EngineLock.Unlock();

	const bool OK = m_pViewer->OpenViewer(Settings);
	if (!OK)
		SetError(m_pViewer->GetLastErrorDescription());

	m_EngineLock.Lock();
	m_FilterGraph.ConnectFilter(FilterID, FilterGraph::ConnectDirection::Upstream);
	m_EngineLock.Unlock();

	UpdateVideoAndAudioPID();

	return OK;
}


bool ViewerEngine::RebuildViewer(const ViewerFilter::OpenSettings &Settings)
{
	const FilterGraph::IDType FilterID = m_FilterGraph.GetFilterID(m_pViewer);
	if (FilterID == 0) {
		return false;
	}

	EnableViewer(false);

	m_EngineLock.Lock();
	m_FilterGraph.DisconnectFilter(FilterID, FilterGraph::ConnectDirection::Upstream);
	m_EngineLock.Unlock();

	m_pViewer->CloseViewer();
	const bool OK = m_pViewer->OpenViewer(Settings);
	if (!OK)
		SetError(m_pViewer->GetLastErrorDescription());

	m_EngineLock.Lock();
	m_FilterGraph.ConnectFilter(FilterID, FilterGraph::ConnectDirection::Upstream);
	m_EngineLock.Unlock();

	UpdateVideoAndAudioPID();

	return OK;
}


bool ViewerEngine::CloseViewer()
{
	if (m_pViewer != nullptr)
		m_pViewer->CloseViewer();
	return true;
}


bool ViewerEngine::IsViewerOpen() const
{
	return (m_pViewer != nullptr) && m_pViewer->IsOpen();
}


bool ViewerEngine::ResetViewer()
{
	if (!IsViewerOpen())
		return false;

	m_pViewer->Reset();

	UpdateVideoAndAudioPID();

	return true;
}


bool ViewerEngine::EnableViewer(bool Enable)
{
	if ((m_pViewer == nullptr) || !m_pViewer->IsOpen())
		return false;

	bool OK;

	if (Enable) {
		// ビューア有効
		OK = m_pViewer->Play();
	} else {
		// ビューア無効
		OK = m_pViewer->Stop();
	}

	return OK;
}


bool ViewerEngine::SetStreamTypePlayable(uint8_t StreamType, bool Playable)
{
	if (StreamType >= m_PlayableStreamType.size())
		return false;
	m_PlayableStreamType[StreamType] = Playable;
	return true;
}


bool ViewerEngine::IsStreamTypePlayable(uint8_t StreamType) const
{
	if (StreamType >= m_PlayableStreamType.size())
		return false;
	return m_PlayableStreamType[StreamType];
}


bool ViewerEngine::IsSelectableService(int Index) const
{
	if (m_pAnalyzer == nullptr)
		return false;

	if ((Index < 0) || (Index >= m_pAnalyzer->GetServiceCount()))
		return false;

	if (m_pAnalyzer->GetVideoESCount(Index) > 0) {
		if (IsStreamTypePlayable(m_pAnalyzer->GetVideoStreamType(Index, 0)))
			return true;
	} else if (m_PlayRadio) {
		if (IsStreamTypePlayable(m_pAnalyzer->GetAudioStreamType(Index, 0)))
			return true;
	}

	return false;
}


int ViewerEngine::GetSelectableServiceCount() const
{
	if (m_pAnalyzer == nullptr)
		return 0;

	const int ServiceCount = m_pAnalyzer->GetServiceCount();
	int Count = 0;

	for (int i = 0; i < ServiceCount; i++) {
		if (IsSelectableService(i))
			Count++;
	}

	return Count;
}


uint16_t ViewerEngine::GetSelectableServiceID(int Index) const
{
	if (m_pAnalyzer == nullptr)
		return SERVICE_ID_INVALID;

	const int ServiceCount = m_pAnalyzer->GetServiceCount();
	int Count = 0;

	for (int i = 0; i < ServiceCount; i++) {
		if (IsSelectableService(i)) {
			if (Count == Index) {
				return m_pAnalyzer->GetServiceID(i);
			}
			Count++;
		}
	}

	return SERVICE_ID_INVALID;
}


uint16_t ViewerEngine::GetDefaultServiceID() const
{
	if (m_pAnalyzer == nullptr)
		return SERVICE_ID_INVALID;

	if (m_pAnalyzer->Is1SegStream())
		return m_pAnalyzer->GetServiceID(-1);

	const int ServiceCount = m_pAnalyzer->GetServiceCount();
	uint16_t LowestFullSegID = SERVICE_ID_INVALID;
	uint16_t Lowest1SegID = SERVICE_ID_INVALID;

	// ABNT NBR 15603-3: Main service is the Full-Seg service with the lowest service_id.
	// Do not stall indefinitely on an unacquired PAT index 0 (e.g. data carousel without PMT),
	// and prefer Full-Seg over 1-Seg so No1Seg mode succeeds even when 1-Seg appears first in PAT.
	for (int i = 0; i < ServiceCount; i++) {
		if (!m_pAnalyzer->IsServicePMTAcquired(i))
			continue;
		if (!IsSelectableService(i))
			continue;
		const uint16_t SID = m_pAnalyzer->GetServiceID(i);
		if (SID == SERVICE_ID_INVALID)
			continue;
		if (m_pAnalyzer->Is1SegService(i)) {
			if (Lowest1SegID == SERVICE_ID_INVALID || SID < Lowest1SegID)
				Lowest1SegID = SID;
		} else {
			if (LowestFullSegID == SERVICE_ID_INVALID || SID < LowestFullSegID)
				LowestFullSegID = SID;
		}
	}

	if (LowestFullSegID != SERVICE_ID_INVALID)
		return LowestFullSegID;

	return Lowest1SegID;
}


int ViewerEngine::GetSelectableServiceIndexByID(uint16_t ServiceID) const
{
	if (m_pAnalyzer == nullptr)
		return -1;

	const int ServiceCount = m_pAnalyzer->GetServiceCount();
	int Count = 0;

	for (int i = 0; i < ServiceCount; i++) {
		if (IsSelectableService(i)) {
			if (m_pAnalyzer->GetServiceID(i) == ServiceID)
				return Count;
			Count++;
		}
	}

	return -1;
}


bool ViewerEngine::GetSelectableServiceList(AnalyzerFilter::ServiceList *pList) const
{
	if (pList == nullptr)
		return false;

	pList->clear();

	if (m_pAnalyzer == nullptr)
		return false;

	const int ServiceCount = m_pAnalyzer->GetServiceCount();

	for (int i = 0; i < ServiceCount; i++) {
		if (IsSelectableService(i))
			m_pAnalyzer->GetServiceInfo(i, &pList->emplace_back());
	}

	return true;
}


void ViewerEngine::OnPATUpdated(AnalyzerFilter *pAnalyzer)
{
	TSEngine::OnPATUpdated(pAnalyzer);

	BlockLock Lock(m_EngineLock);
	if (m_pViewer != nullptr) {
		if (m_CurServiceID != SERVICE_ID_INVALID) {
			const int ServiceIndex = pAnalyzer->GetServiceIndexByID(m_CurServiceID);
			m_pViewer->SetActivePMTPID(
				m_CurServiceID,
				(ServiceIndex >= 0) ? pAnalyzer->GetPMTPID(ServiceIndex) : PID_INVALID);
		} else {
			m_pViewer->SetActivePMTPID(SERVICE_ID_INVALID, PID_INVALID);
		}
	}
}


void ViewerEngine::OnNITUpdated(AnalyzerFilter *pAnalyzer)
{
	TSEngine::OnNITUpdated(pAnalyzer);

	BlockLock Lock(m_EngineLock);
	if ((m_pViewer != nullptr) && (m_CurServiceID != SERVICE_ID_INVALID)) {
		const int ServiceIndex = pAnalyzer->GetServiceIndexByID(m_CurServiceID);
		if (ServiceIndex >= 0) {
			const bool b1Seg = pAnalyzer->Is1SegService(ServiceIndex);
			if (b1Seg != m_pViewer->Get1SegMode()) {
				m_pViewer->Set1SegMode(b1Seg);
				m_pViewer->Flush();
			}
		}
	}
}


void ViewerEngine::OnFilterRegistered(FilterBase *pFilter, FilterGraph::IDType ID)
{
	TSEngine::OnFilterRegistered(pFilter, ID);

	ViewerFilter *pViewer = dynamic_cast<ViewerFilter *>(pFilter);
	if (pViewer != nullptr)
		m_pViewer = pViewer;
}


void ViewerEngine::OnServiceChanged(uint16_t ServiceID)
{
	if ((m_pViewer != nullptr) && (m_pAnalyzer != nullptr)) {
		const int ServiceIndex = m_pAnalyzer->GetServiceIndexByID(ServiceID);
		m_pViewer->Set1SegMode(m_pAnalyzer->Is1SegService(ServiceIndex));
		m_pViewer->SetActivePMTPID(ServiceID, m_pAnalyzer->GetPMTPID(ServiceIndex));
	}
}


void ViewerEngine::OnServiceSwitched(uint16_t ServiceID)
{
	if (m_pViewer != nullptr) {
		m_pViewer->Flush();
	}
}


void ViewerEngine::OnVideoStreamTypeChanged(uint8_t StreamType)
{
}


void ViewerEngine::OnAudioStreamTypeChanged(uint8_t StreamType)
{
	if (m_pViewer != nullptr)
		m_pViewer->SetAudioStreamType(StreamType);
}


void ViewerEngine::UpdateVideoAndAudioPID()
{
	BlockLock Lock(m_EngineLock);

	const int ServiceIndex = GetServiceIndex();

	if (ServiceIndex >= 0) {
		m_pViewer->SetActivePMTPID(m_CurServiceID, m_pAnalyzer->GetPMTPID(ServiceIndex));
		m_pViewer->SetActivePCRPID(m_pAnalyzer->GetPCRPID(ServiceIndex), false);
		const uint16_t VideoPID = m_pAnalyzer->GetVideoESPID(ServiceIndex, m_CurVideoStream);
		if (VideoPID != PID_INVALID)
			m_pViewer->SetActiveVideoPID(VideoPID, false);
		const uint16_t AudioPID = m_pAnalyzer->GetAudioESPID(ServiceIndex, m_CurAudioStream);
		if (AudioPID != PID_INVALID)
			m_pViewer->SetActiveAudioPID(AudioPID, false);
	}
}


} // namespace LibISDB
