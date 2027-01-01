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
 @file   TSSourcePin.cpp
 @brief  TS ソースピン
 @author DBCTRADO
*/


#include "../../../../LibISDBPrivate.hpp"
#include "../../../../LibISDBWindows.hpp"
#include "TSSourcePin.hpp"
#include "TSSourceFilter.hpp"
#include <process.h>
#include "../../../../Base/DebugDef.hpp"


namespace LibISDB::DirectShow
{


static constexpr size_t SAMPLE_PACKETS = 1024;
static constexpr size_t SAMPLE_BUFFER_SIZE = TS_PACKET_SIZE * SAMPLE_PACKETS;




TSSourcePin::TSSourcePin(HRESULT *phr, TSSourceFilter *pFilter)
	: CBaseOutputPin(TEXT("TSSourcePin"), pFilter, pFilter->m_pLock, phr, L"TS")
	, m_pFilter(pFilter)
	, m_InitialPoolPercentage(0)
	, m_Buffering(false)
	, m_OutputWhenPaused(false)
	, m_InputWait(0)
	, m_InputTimeout(false)
	, m_NewSegment(true)
	, m_PendingDiscontinuity(false)
{
	LIBISDB_TRACE(LIBISDB_STR("TSSourcePin::TSSourcePin() {}\n"), static_cast<void *>(this));

	// 基底クラスが *phr に設定したエラーを上書きしないよう、ここでは何もしない
	// (成功時の S_OK は呼び出し元の TSSourceFilter が設定する)
}


TSSourcePin::~TSSourcePin()
{
	LIBISDB_TRACE(LIBISDB_STR("TSSourcePin::~TSSourcePin()\n"));

	StopStreamingThread();
}


HRESULT TSSourcePin::GetMediaType(int iPosition, CMediaType *pMediaType)
{
	CheckPointer(pMediaType, E_POINTER);

	if (iPosition < 0)
		return E_INVALIDARG;
	if (iPosition > 0)
		return VFW_S_NO_MORE_ITEMS;

	pMediaType->InitMediaType();
	pMediaType->SetType(&MEDIATYPE_Stream);
	pMediaType->SetSubtype(&MEDIASUBTYPE_MPEG2_TRANSPORT);
	pMediaType->SetTemporalCompression(FALSE);
	pMediaType->SetSampleSize(TS_PACKET_SIZE);

	return S_OK;
}


HRESULT TSSourcePin::CheckMediaType(const CMediaType *pMediaType)
{
	CheckPointer(pMediaType, E_POINTER);
	CAutoLock AutoLock(&m_pFilter->m_cStateLock);

	CMediaType mt;
	GetMediaType(0, &mt);

	return (*pMediaType == mt) ? S_OK : E_FAIL;
}


HRESULT TSSourcePin::Active()
{
	LIBISDB_TRACE(LIBISDB_STR("TSSourcePin::Active()\n"));

	const HRESULT hr = CBaseOutputPin::Active();
	if (FAILED(hr))
		return hr;

	if (IsStarted())
		return E_UNEXPECTED;

	if (!m_SrcStream.Initialize())
		return E_OUTOFMEMORY;

	m_Buffering = m_InitialPoolPercentage > 0;
	m_InputTimeout = false;

	if (!StartStreamingThread())
		return E_FAIL;

	return S_OK;
}


HRESULT TSSourcePin::Inactive()
{
	LIBISDB_TRACE(LIBISDB_STR("TSSourcePin::Inactive()\n"));

	const HRESULT hr = CBaseOutputPin::Inactive();

	StopStreamingThread();

	return hr;
}


HRESULT TSSourcePin::Run(REFERENCE_TIME tStart)
{
	LIBISDB_TRACE(LIBISDB_STR("TSSourcePin::Run()\n"));

	return CBaseOutputPin::Run(tStart);
}


HRESULT TSSourcePin::DecideBufferSize(IMemAllocator *pAlloc, ALLOCATOR_PROPERTIES *pRequest)
{
	CheckPointer(pAlloc, E_POINTER);
	CheckPointer(pRequest, E_POINTER);

	if (pRequest->cBuffers < 1)
		pRequest->cBuffers = 1;


	if (pRequest->cbBuffer < SAMPLE_BUFFER_SIZE)
		pRequest->cbBuffer = SAMPLE_BUFFER_SIZE;

	ALLOCATOR_PROPERTIES Actual;
	const HRESULT hr = pAlloc->SetProperties(pRequest, &Actual);
	if (FAILED(hr))
		return hr;

	if ((Actual.cBuffers < pRequest->cBuffers)
			|| (Actual.cbBuffer < pRequest->cbBuffer))
		return E_FAIL;

	return S_OK;
}


bool TSSourcePin::InputData(DataBuffer *pData)
{
	const DWORD Wait = m_InputWait;

	if ((Wait != 0) && m_SrcStream.IsBufferFull()) {
		if (m_InputTimeout)
			return false;

		// サンプルが出力されるのを待つ
		const DWORD BeginTime = ::GetTickCount();
		for (;;) {
			::Sleep(10);
			if (!m_SrcStream.IsBufferFull())
				break;
			if (static_cast<DWORD>(::GetTickCount() - BeginTime) >= Wait) {
				LIBISDB_TRACE(LIBISDB_STR("TSSourcePin::InputMedia() : Timeout {} ms\n"), Wait);
				m_InputTimeout = true;
				return false;
			}
		}
	}

	m_SrcStream.InputData(pData);

	m_InputTimeout = false;

	return true;
}


void TSSourcePin::Reset()
{
	m_SrcStream.Reset();
	m_NewSegment.store(true, std::memory_order_release);
	m_PendingDiscontinuity.store(false, std::memory_order_release);
}


void TSSourcePin::Flush()
{
	LIBISDB_TRACE(LIBISDB_STR("TSSourcePin::Flush()\n"));

	m_Flushing.store(true, std::memory_order_release);
	DeliverBeginFlush();
	{
		BlockLock Lock(m_DeliverLock);
		Reset();
		DeliverEndFlush();
		m_Flushing.store(false, std::memory_order_release);
	}
}


bool TSSourcePin::EnableSync(bool bEnable, bool b1Seg)
{
	return m_SrcStream.EnableSync(bEnable, b1Seg);
}


bool TSSourcePin::IsSyncEnabled() const
{
	return m_SrcStream.IsSyncEnabled();
}


void TSSourcePin::SetVideoPID(uint16_t PID)
{
	m_SrcStream.SetVideoPID(PID);
}


void TSSourcePin::SetAudioDescriptionPID(uint16_t PID)
{
	m_ADPID.store(PID, std::memory_order_release);
	m_SrcStream.SetAudioDescriptionPID(PID);
}


void TSSourcePin::SetSidebandPacketCallback(TSSidebandPacketCallback *pCallback)
{
	BlockLock Lock(m_SidebandLock);
	m_pSidebandCallback = pCallback;
}


void TSSourcePin::SetAudioPID(uint16_t PID)
{
	m_SrcStream.SetAudioPID(PID);
}


void TSSourcePin::SetPCRPID(uint16_t PID)
{
	m_SrcStream.SetPCRPID(PID);
}


void TSSourcePin::SetServiceInfo(uint16_t ServiceID, uint16_t PMTPID)
{
	m_SrcStream.SetServiceInfo(ServiceID, PMTPID);
}


bool TSSourcePin::SetBufferSize(size_t Size)
{
	return m_SrcStream.SetQueueSize((Size != 0) ? Size : TSSourceStream::DEFAULT_QUEUE_SIZE);
}


bool TSSourcePin::SetInitialPoolPercentage(int Percentage)
{
	if ((Percentage < 0) || (Percentage > 100))
		return false;

	m_InitialPoolPercentage = Percentage;

	return true;
}


int TSSourcePin::GetBufferFillPercentage()
{
	return m_SrcStream.GetFillPercentage();
}


bool TSSourcePin::SetInputWait(DWORD Wait)
{
	m_InputWait = Wait;
	return true;
}


bool TSSourcePin::MapAudioPID(uint16_t AudioPID, uint16_t MapPID)
{
	m_SrcStream.MapAudioPID(AudioPID, MapPID);
	return true;
}


void TSSourcePin::StreamingLoop()
{
	::CoInitialize(nullptr);

	m_NewSegment.store(true, std::memory_order_release);
	m_PendingDiscontinuity.store(false, std::memory_order_release);

	StreamingThread::StreamingLoop();

	DeliverEndOfStream();

	::CoUninitialize();
}


bool TSSourcePin::ProcessStream()
{
	if (m_Flushing.load(std::memory_order_acquire))
		return false;

	if (m_Buffering) {
		const int PoolPercentage = m_InitialPoolPercentage;

		if ((m_SrcStream.GetFillPercentage() < PoolPercentage)
				/*
					バッファ使用割合のみでは、ワンセグ等ビットレートが低い場合になかなか再生が開始されないので、
					ビットレートを 2MB/s として経過時間でも判定する。
					これも設定できるようにするか、あるいは時間での判定に統一する方がいいかも知れない。
				*/
				&& (m_SrcStream.GetPTSDuration() <
						static_cast<long long>(m_SrcStream.GetQueueSize() * TS_PACKET_SIZE) * PoolPercentage / (2000000LL * 100LL / 90000LL))) {
			return false;
		}

		m_Buffering = false;
	}

	if (m_SrcStream.IsDataAvailable()) {
		BlockLock DeliverLock(m_DeliverLock);
		if (m_Flushing.load(std::memory_order_acquire))
			return false;

		if (m_NewSegment.exchange(false, std::memory_order_acq_rel)) {
			DeliverNewSegment(0, std::numeric_limits<REFERENCE_TIME>::max(), 1.0);
			// サンプルを送れなかった場合も次のサンプルに引き継ぐ
			m_PendingDiscontinuity.store(true, std::memory_order_release);
		}

		IMediaSample *pSample = nullptr;
		HRESULT hr = GetDeliveryBuffer(&pSample, nullptr, nullptr, 0);
		if (SUCCEEDED(hr)) {
			BYTE *pSampleData = nullptr;
			hr = pSample->GetPointer(&pSampleData);
			if (SUCCEEDED(hr)) {
				const size_t Size = m_SrcStream.GetData(pSampleData, SAMPLE_PACKETS);
				if (Size != 0) {
					const uint16_t ADPID = m_ADPID.load(std::memory_order_acquire);
					if (ADPID != PID_INVALID) {
						BlockLock SidebandLock(m_SidebandLock);
						if (m_pSidebandCallback != nullptr) {
							for (size_t i = 0; i < Size; i++) {
								const uint8_t *pPkt = pSampleData + i * TS_PACKET_SIZE;
								if (pPkt[0] == 0x47
										&& (static_cast<uint16_t>(((pPkt[1] & 0x1F) << 8) | pPkt[2]) == ADPID)) {
									m_pSidebandCallback->OnSidebandTSPacket(pPkt);
								}
							}
						}
					}
					pSample->SetActualDataLength(static_cast<long>(Size * TS_PACKET_SIZE));
					const bool bStreamDiscontinuity = m_SrcStream.ConsumeDiscontinuity();
					const bool bPendingDiscontinuity = m_PendingDiscontinuity.exchange(false, std::memory_order_acq_rel);
					pSample->SetDiscontinuity((bPendingDiscontinuity || bStreamDiscontinuity) ? TRUE : FALSE);
					Deliver(pSample);

				}
			}
			// GetPointer() が失敗した場合も解放しないとアロケータのサンプルが尽きる
			pSample->Release();
		}

		return true;
	}

	return false;
}


} // namespace LibISDB::DirectShow
