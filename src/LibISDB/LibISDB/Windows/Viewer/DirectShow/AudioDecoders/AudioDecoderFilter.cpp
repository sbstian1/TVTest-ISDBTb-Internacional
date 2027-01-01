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
 @file   AudioDecoderFilter.cpp
 @brief  音声デコーダフィルタ
 @author DBCTRADO
*/


#include "../../../../LibISDBPrivate.hpp"
#include "../../../../LibISDBWindows.hpp"
#include "AudioDecoderFilter.hpp"
#include "AACDecoder_FAAD2.hpp"
#ifdef LIBISDB_HAS_FDK_AAC
#include "AACDecoder_FDK.hpp"
#endif
#ifdef LIBISDB_HAS_FFMPEG
#include "AACDecoder_FFmpeg.hpp"
#endif
#include "MPEGAudioDecoder.hpp"
#include "AC3Decoder.hpp"
#include <mmreg.h>
#include <algorithm>
#include <cmath>
#include <vector>
#include "../../../../Base/DebugDef.hpp"


namespace LibISDB::DirectShow
{

namespace
{


// デフォルト周波数(48kHz)
constexpr int FREQUENCY = 48000;

// フレーム当たりのサンプル数(最大)
// AAC        : 4096 (upsampled to 48kHz -> up to 8192)
// MPEG Audio : 1152
// AC-3       : 1536 == 256 * 6
constexpr int SAMPLES_PER_FRAME = 8192;

// REFERENCE_TIMEの一秒
constexpr REFERENCE_TIME REFERENCE_TIME_SECOND = 10000000LL;

// サンプルのバッファサイズ
// (フレーム当たりのサンプル数 * 16ビット * 5.1ch)
constexpr long SAMPLE_BUFFER_SIZE = SAMPLES_PER_FRAME * 2 * 6;

// MediaSample用に確保するバッファ数 (複数LATMフレーム/PESバースト対応)
constexpr long NUM_SAMPLE_BUFFERS = 32;

// ジッタの許容上限
constexpr REFERENCE_TIME MAX_JITTER = REFERENCE_TIME_SECOND / 5LL;


template<typename T> constexpr int16_t ClampSample16(T v)
{
	return v > std::numeric_limits<int16_t>::max() ? std::numeric_limits<int16_t>::max() :
	       v < std::numeric_limits<int16_t>::min() ? std::numeric_limits<int16_t>::min() :
	       static_cast<int16_t>(v);
}


} // namespace




AudioDecoderFilter::AudioDecoderFilter(LPUNKNOWN pUnk, HRESULT *phr)
	: CTransformFilter(TEXT("Audio Decoder Filter"), pUnk, __uuidof(AudioDecoderFilter))
	, m_DecoderType(DecoderType::Invalid)
	, m_OutChannelNum(0)
	, m_CurChannelNum(0)
	, m_DualMono(false)

	, m_DualMonoMode(DualMonoMode::Main)
	, m_StereoMode(StereoMode::Stereo)
	, m_DownMixSurround(true)
	, m_EnableCustomMixingMatrix(false)
	, m_EnableCustomDownMixMatrix(false)

	, m_GainControl(false)
	, m_Gain(1.0f)
	, m_SurroundGain(1.0f)

	, m_JitterCorrection(false)
	, m_Delay(0)
	, m_DelayAdjustment(0)
	, m_StartTime(-1)
	, m_SampleCount(0)
	, m_Discontinuity(true)
	, m_InputDiscontinuity(true)

	, m_Passthrough(false)
	, m_PassthroughError(false)

	, m_pSampleCallback(nullptr)
{
	LIBISDB_TRACE(LIBISDB_STR("AudioDecoderFilter::AudioDecoderFilter {}\n"), static_cast<void *>(this));

	*phr = S_OK;

	// メディアタイプ設定
	m_MediaType.InitMediaType();
	m_MediaType.SetType(&MEDIATYPE_Audio);
	m_MediaType.SetSubtype(&MEDIASUBTYPE_PCM);
	m_MediaType.SetTemporalCompression(FALSE);
	m_MediaType.SetSampleSize(0);
	m_MediaType.SetFormatType(&FORMAT_WaveFormatEx);

	 // フォーマット構造体確保
#if 1
	// 2ch
	WAVEFORMATEX *pWaveInfo = reinterpret_cast<WAVEFORMATEX *>(m_MediaType.AllocFormatBuffer(sizeof(WAVEFORMATEX)));
	if (pWaveInfo == nullptr) {
		*phr = E_OUTOFMEMORY;
		return;
	}
	// WAVEFORMATEX構造体設定(48kHz 16bit ステレオ固定)
	pWaveInfo->wFormatTag = WAVE_FORMAT_PCM;
	pWaveInfo->nChannels = 2;
	pWaveInfo->nSamplesPerSec = FREQUENCY;
	pWaveInfo->wBitsPerSample = 16;
	pWaveInfo->nBlockAlign = pWaveInfo->wBitsPerSample * pWaveInfo->nChannels / 8;
	pWaveInfo->nAvgBytesPerSec = pWaveInfo->nSamplesPerSec * pWaveInfo->nBlockAlign;
	pWaveInfo->cbSize = 0;
#else
	// 5.1ch
	WAVEFORMATEXTENSIBLE *pWaveInfo = reinterpret_cast<WAVEFORMATEXTENSIBLE *>(m_MediaType.AllocFormatBuffer(sizeof(WAVEFORMATEXTENSIBLE)));
	if (pWaveInfo == nullptr) {
		*phr = E_OUTOFMEMORY;
		return;
	}
	// WAVEFORMATEXTENSIBLE構造体設定(48KHz 16bit 5.1ch固定)
	pWaveInfo->Format.wFormatTag = WAVE_FORMAT_EXTENSIBLE;
	pWaveInfo->Format.nChannels = 6;
	pWaveInfo->Format.nSamplesPerSec = FREQUENCY;
	pWaveInfo->Format.wBitsPerSample = 16;
	pWaveInfo->Format.nBlockAlign = pWaveInfo->Format.wBitsPerSample * pWaveInfo->Format.nChannels / 8;
	pWaveInfo->Format.nAvgBytesPerSec = pWaveInfo->Format.nSamplesPerSec * pWaveInfo->Format.nBlockAlign;
	pWaveInfo->Format.cbSize  = sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX);
	pWaveInfo->dwChannelMask =
		SPEAKER_FRONT_LEFT | SPEAKER_FRONT_RIGHT |
		SPEAKER_FRONT_CENTER | SPEAKER_LOW_FREQUENCY |
		SPEAKER_BACK_LEFT | SPEAKER_BACK_RIGHT;
	pWaveInfo->Samples.wValidBitsPerSample = 16;
	pWaveInfo->SubFormat = MEDIASUBTYPE_PCM;
#endif

	if (m_OutData.AllocateBuffer(SAMPLE_BUFFER_SIZE) < SAMPLE_BUFFER_SIZE)
		*phr = E_OUTOFMEMORY;
}


AudioDecoderFilter::~AudioDecoderFilter()
{
	LIBISDB_TRACE(LIBISDB_STR("AudioDecoderFilter::~AudioDecoderFilter\n"));
}


IBaseFilter * WINAPI AudioDecoderFilter::CreateInstance(LPUNKNOWN pUnk, HRESULT *phr)
{
	// インスタンスを作成する
	AudioDecoderFilter *pNewFilter = new AudioDecoderFilter(pUnk, phr);
	if (FAILED(*phr))
		goto OnError;

	IBaseFilter *pFilter;
	*phr = pNewFilter->QueryInterface(IID_PPV_ARGS(&pFilter));
	if (FAILED(*phr))
		goto OnError;

	return pFilter;

OnError:
	delete pNewFilter;
	return nullptr;
}


HRESULT AudioDecoderFilter::CheckInputType(const CMediaType *mtIn)
{
	CheckPointer(mtIn, E_POINTER);

	// 何でもOK

	return S_OK;
}


HRESULT AudioDecoderFilter::CheckTransform(const CMediaType *mtIn, const CMediaType *mtOut)
{
	CheckPointer(mtIn, E_POINTER);
	CheckPointer(mtOut, E_POINTER);

	if (*mtOut->Type() == MEDIATYPE_Audio) {
		if (*mtOut->Subtype() == MEDIASUBTYPE_PCM) {

			// GUID_NULLではデバッグアサートが発生するのでダミーを設定して回避
			CMediaType MediaType;
			MediaType.InitMediaType();
			MediaType.SetType(&MEDIATYPE_Stream);
			MediaType.SetSubtype(&MEDIASUBTYPE_None);

			m_pInput->SetMediaType(&MediaType);

			return S_OK;
		}
	}

	return VFW_E_TYPE_NOT_ACCEPTED;
}


HRESULT AudioDecoderFilter::DecideBufferSize(IMemAllocator *pAllocator, ALLOCATOR_PROPERTIES *pprop)
{
	CheckPointer(pAllocator, E_POINTER);
	CheckPointer(pprop, E_POINTER);

	if (pprop->cBuffers < NUM_SAMPLE_BUFFERS)
		pprop->cBuffers = NUM_SAMPLE_BUFFERS;

	if (pprop->cbBuffer < SAMPLE_BUFFER_SIZE)
		pprop->cbBuffer = SAMPLE_BUFFER_SIZE;

	// アロケータプロパティを設定しなおす
	ALLOCATOR_PROPERTIES Actual;
	const HRESULT hr = pAllocator->SetProperties(pprop, &Actual);
	if (FAILED(hr))
		return hr;

	// 要求を受け入れられたか判定
	if ((Actual.cBuffers < pprop->cBuffers) || (Actual.cbBuffer < pprop->cbBuffer))
		return E_FAIL;

	return S_OK;
}


HRESULT AudioDecoderFilter::GetMediaType(int iPosition, CMediaType *pMediaType)
{
	CheckPointer(pMediaType, E_POINTER);
	CAutoLock AutoLock(m_pLock);
	CAutoLock PropLock(&m_cPropLock);

	if (iPosition < 0)
		return E_INVALIDARG;
	if (iPosition > 0)
		return VFW_S_NO_MORE_ITEMS;

	*pMediaType = m_MediaType;

	return S_OK;
}


HRESULT AudioDecoderFilter::StartStreaming()
{
	CAutoLock AutoLock(&m_cPropLock);

	if (m_Decoder) {
		m_Decoder->Open();
	}

	ResetSync();
	ResetAudioDescription();

	m_PassthroughError = false;

	return S_OK;
}


HRESULT AudioDecoderFilter::StopStreaming()
{
	CAutoLock AutoLock(&m_cPropLock);

	if (m_Decoder) {
		m_Decoder->Close();
	}

	ResetAudioDescription();
	if (m_ADDecoder) {
		m_ADDecoder->Close();
		m_ADDecoder.reset();
		m_ADOpenDecoderType = DecoderType::Invalid;
	}

	return S_OK;
}




void AudioDecoderFilter::Reset()
{
	CAutoLock AutoLock(&m_cPropLock);

	if (m_Decoder) {
		m_Decoder->Reset();
	}

	ResetSync();
	ResetAudioDescription();
}
HRESULT AudioDecoderFilter::BeginFlush()
{
	const HRESULT hr = CTransformFilter::BeginFlush();

	CAutoLock AutoLock(&m_cPropLock);

	if (m_Decoder) {
		m_Decoder->Reset();
	}

	ResetSync();
	ResetAudioDescription();

	return hr;
}


HRESULT AudioDecoderFilter::EndFlush()
{
	// Reset again after upstream streaming has stopped so no in-flight sample from
	// the old mux can leave stale decoder/timestamp state across BeginFlush().
	{
		CAutoLock AutoLock(&m_cPropLock);

		if (m_Decoder) {
			m_Decoder->Reset();
		}

		ResetSync();
		ResetAudioDescription();
	}

	return CTransformFilter::EndFlush();
}


HRESULT AudioDecoderFilter::NewSegment(REFERENCE_TIME tStart, REFERENCE_TIME tStop, double dRate)
{
	const HRESULT hr = CTransformFilter::NewSegment(tStart, tStop, dRate);

	CAutoLock AutoLock(&m_cPropLock);

	ResetSync();

	return hr;
}


HRESULT AudioDecoderFilter::Transform(IMediaSample *pIn, IMediaSample *pOut)
{
	// 入力データポインタを取得する
	const size_t InSize = pIn->GetActualDataLength();
	BYTE *pInData = nullptr;
	HRESULT hr = pIn->GetPointer(&pInData);
	if (FAILED(hr))
		return hr;

	{
		CAutoLock Lock(&m_cPropLock);

		if (m_DecoderType == DecoderType::Invalid)
			return S_OK;

		if (!m_Decoder) {
			m_Decoder.reset(CreateDecoder(m_DecoderType));
			if (!m_Decoder)
				return E_UNEXPECTED;
			m_Decoder->Open();
		}

		REFERENCE_TIME rtStart, rtEnd;
		hr = pIn->GetTime(&rtStart, &rtEnd);
		if (FAILED(hr))
			rtStart = -1;
		const bool fHasTime = ((hr == S_OK) || (hr == VFW_S_NO_STOP_TIME)) && (rtStart >= 0);
		if (pIn->IsDiscontinuity() == S_OK) {
			m_Discontinuity = true;
			m_InputDiscontinuity = true;
		} else if (fHasTime) {
			if (!m_JitterCorrection) {
				m_StartTime = rtStart;
				m_DurationRemainder = 0;
			} else if ((m_StartTime >= 0) && (m_SampleCount > 0)) {
				const REFERENCE_TIME Diff = rtStart - m_StartTime;
				if (std::llabs(Diff) > MAX_JITTER) {
					LIBISDB_TRACE(
						LIBISDB_STR("Resync audio stream time ({} -> {} [{}])\n"),
						m_StartTime, rtStart,
						static_cast<double>(Diff) / static_cast<double>(REFERENCE_TIME_SECOND));
					m_StartTime = rtStart;
					m_DurationRemainder = 0;
					m_Discontinuity = true;
					m_InputDiscontinuity = true;
				}
			}
		}
		if (fHasTime) {
			// Always sync to the latest PTS when starting, waiting for first LATM frame, or after a discontinuity.
			if ((m_StartTime < 0) || (m_SampleCount == 0) || m_Discontinuity) {
				m_StartTime = rtStart;
				m_DurationRemainder = 0;
			}
		}
	}

	size_t InDataPos = 0;
	FrameSampleInfo SampleInfo;
	SampleInfo.pData = &m_OutData;

	hr = S_OK;

	for (int LoopCount = 0; LoopCount < 64; ++LoopCount) {
		AudioDecoder::DecodeFrameInfo FrameInfo;

		{
			CAutoLock Lock(&m_cPropLock);

			if (m_DecoderType == DecoderType::Invalid)
				break;
			if (!m_Decoder) {
				m_Decoder.reset(CreateDecoder(m_DecoderType));
				if (!m_Decoder) {
					hr = E_UNEXPECTED;
					break;
				}
				m_Decoder->SetDownmixToStereo(m_DownMixSurround && !m_EnableCustomDownMixMatrix);
				m_Decoder->Open();
			} else {
				m_Decoder->SetDownmixToStereo(m_DownMixSurround && !m_EnableCustomDownMixMatrix);
			}

			const size_t DataSize = (InDataPos < InSize) ? (InSize - InDataPos) : 0;
			size_t DecodeSize = DataSize;
			const uint8_t *pData = (DataSize > 0) ? &pInData[InDataPos] : nullptr;
			if (!m_Decoder->Decode(pData, &DecodeSize, &FrameInfo)) {
#ifdef LIBISDB_HAS_FDK_AAC
				// Handle broadcasters that declare stream_type 0x0F (ADTS) in PMT while transmitting LOAS/LATM.
				// FAAD2 cannot decode LOAS/LATM, so fall back to AAC_LATM (FDK-AAC) automatically.
				if (m_DecoderType == DecoderType::AAC && pData != nullptr && DataSize >= 6) {
					bool HasLOAS = false;
					bool HasADTS = false;
					for (size_t i = 0; i + 4 <= DataSize; ++i) {
						if (pData[i] == 0x56 && (pData[i + 1] & 0xE0) == 0xE0) {
							const uint16_t MuxLen = static_cast<uint16_t>(((pData[i + 1] & 0x1F) << 8) | pData[i + 2]);
							if (MuxLen >= 3 && MuxLen <= 8192) {
								const size_t NextPos = i + 3 + MuxLen;
								if (NextPos + 3 <= DataSize) {
									if (pData[NextPos] == 0x56 && (pData[NextPos + 1] & 0xE0) == 0xE0) {
										HasLOAS = true;
										break;
									}
								} else if (i == 0 && 3 + MuxLen == DataSize) {
									HasLOAS = true;
									break;
								}
							}
						}
					}
					if (HasLOAS) {
						for (size_t i = 0; i + 7 <= DataSize; ++i) {
							if (pData[i] == 0xFF && (pData[i + 1] & 0xF6) == 0xF0) {
								const uint8_t SFI = (pData[i + 2] & 0x3C) >> 2;
								const uint16_t FrameLen = static_cast<uint16_t>(
									((pData[i + 3] & 0x03) << 11) | (pData[i + 4] << 3) | ((pData[i + 5] & 0xE0) >> 5));
								if (SFI < 12 && FrameLen >= 7 && FrameLen <= 8192) {
									const size_t NextPos = i + FrameLen;
									if ((NextPos + 2 <= DataSize && pData[NextPos] == 0xFF && (pData[NextPos + 1] & 0xF6) == 0xF0)
											|| (i == 0 && FrameLen == DataSize)) {
										HasADTS = true;
										break;
									}
								}
							}
						}
					}
					if (HasLOAS && !HasADTS) {
						LIBISDB_TRACE(LIBISDB_STR("AudioDecoderFilter: LOAS/LATM detected on stream_type 0x0F with FAAD2 -> falling back to AAC_LATM\n"));
						m_DecoderType = DecoderType::AAC_LATM;
						m_Decoder.reset(CreateDecoder(m_DecoderType));
						if (m_Decoder) {
							m_Decoder->SetDownmixToStereo(m_DownMixSurround && !m_EnableCustomDownMixMatrix);
							m_Decoder->Open();
							continue;
						}
					}
				}
#endif
				if (DecodeSize < DataSize && DecodeSize > 0) {
					InDataPos += DecodeSize;
					continue;
				}
				break;
			}
			InDataPos += DecodeSize;

			if (FrameInfo.SampleCount == 0) {
				if (DecodeSize == 0)
					break; // No more data consumed and no frame produced; done with this sample and drained
				continue;
			}

			if (FrameInfo.Discontinuity)
				m_Discontinuity = true;

			SampleInfo.MediaTypeChanged = false;

			hr = OnFrame(FrameInfo.pData, FrameInfo.SampleCount, FrameInfo.Info, &SampleInfo);
		}

		if (SUCCEEDED(hr)) {
			CMediaType PrevMediaType;
			if (SampleInfo.MediaTypeChanged) {
				{
					CAutoLock PropLock(&m_cPropLock);
					PrevMediaType = m_MediaType;
				}
				hr = ReconnectOutput(SampleInfo.MediaBufferSize, SampleInfo.MediaType);
				if (FAILED(hr))
					break;
				LIBISDB_TRACE(LIBISDB_STR("出力メディアタイプを更新します。\n"));
				hr = m_pOutput->SetMediaType(&SampleInfo.MediaType);
				if (FAILED(hr)) {
					LIBISDB_TRACE(LIBISDB_STR("出力メディアタイプを設定できません。({:08x})\n"), hr);
					break;
				}
				{
					CAutoLock PropLock(&m_cPropLock);
					m_Discontinuity = true;
					m_InputDiscontinuity = true;
					m_HasPrevResamplePCM = false;
					m_ResampleNumeratorRem = 0;
				}
			}

			IMediaSample *pOutSample = nullptr;
			hr = m_pOutput->GetDeliveryBuffer(&pOutSample, nullptr, nullptr, 0);
			if (FAILED(hr)) {
				if (SampleInfo.MediaTypeChanged)
					m_pOutput->SetMediaType(&PrevMediaType);
				LIBISDB_TRACE(LIBISDB_STR("出力メディアサンプルを取得できません。({:08x})\n"), hr);
				break;
			}

			if (SampleInfo.MediaTypeChanged)
				pOutSample->SetMediaType(&SampleInfo.MediaType);

			// 出力ポインタ取得
			BYTE *pOutBuff = nullptr;
			hr = pOutSample->GetPointer(&pOutBuff);
			if (FAILED(hr)) {
				if (SampleInfo.MediaTypeChanged)
					m_pOutput->SetMediaType(&PrevMediaType);
				LIBISDB_TRACE(LIBISDB_STR("出力サンプルのバッファを取得できません。({:08x})\n"), hr);
				pOutSample->Release();
				break;
			}

			const long OutBuffSize = pOutSample->GetSize();
			if (OutBuffSize < 0 || m_OutData.GetSize() > static_cast<size_t>(OutBuffSize)) {
				if (SampleInfo.MediaTypeChanged)
					m_pOutput->SetMediaType(&PrevMediaType);
				pOutSample->Release();
				hr = E_FAIL;
				break;
			}

			std::memcpy(pOutBuff, m_OutData.GetData(), m_OutData.GetSize());
			pOutSample->SetActualDataLength(static_cast<long>(m_OutData.GetSize()));

			{
				CAutoLock PropLock(&m_cPropLock);

				m_SampleCount += static_cast<LONGLONG>(SampleInfo.SampleCount);

				if (m_StartTime >= 0) {
					const int OutFrequency = (m_Passthrough && FrameInfo.Info.Frequency > 0) ? FrameInfo.Info.Frequency : FREQUENCY;
					if (m_LastDurationFrequency != OutFrequency) {
						m_DurationRemainder = 0;
						m_LastDurationFrequency = OutFrequency;
					}
					REFERENCE_TIME rtDuration, rtStart, rtEnd;
					const LONGLONG Numerator = REFERENCE_TIME_SECOND * static_cast<LONGLONG>(SampleInfo.SampleCount) + m_DurationRemainder;
					rtDuration = Numerator / OutFrequency;
					m_DurationRemainder = Numerator % OutFrequency;
					rtStart = m_StartTime + m_Delay - m_DelayAdjustment;
					m_StartTime += rtDuration;
					// 音ずれ補正用時間シフト
					if (m_DelayAdjustment > 0) {
						// 最大2倍まで時間を遅らせる
						if (rtDuration >= m_DelayAdjustment) {
							rtDuration += m_DelayAdjustment;
							m_DelayAdjustment = 0;
						} else {
							m_DelayAdjustment -= rtDuration;
							rtDuration *= 2;
						}
					} else if (m_DelayAdjustment < 0) {
						// 最短1/2まで時間を早める
						if (rtDuration >= -m_DelayAdjustment * 2) {
							rtDuration += m_DelayAdjustment;
							m_DelayAdjustment = 0;
						} else {
							const REFERENCE_TIME Adjust = rtDuration - rtDuration / 2;
							m_DelayAdjustment += Adjust;
							rtDuration -= Adjust;
						}
					}
					rtEnd = rtStart + rtDuration;
					pOutSample->SetTime(&rtStart, &rtEnd);
				}
				pOutSample->SetMediaTime(nullptr, nullptr);
				pOutSample->SetPreroll(FALSE);
#if 0
				// Discontinuityを設定すると倍速再生がおかしくなる模様
				pOutSample->SetDiscontinuity(m_Discontinuity);
#else
				pOutSample->SetDiscontinuity(m_InputDiscontinuity);
#endif
				m_Discontinuity = false;
				m_InputDiscontinuity = false;
				pOutSample->SetSyncPoint(TRUE);
			}

			hr = m_pOutput->Deliver(pOutSample);
			if (SUCCEEDED(hr)) {
				if (SampleInfo.MediaTypeChanged) {
					CAutoLock PropLock(&m_cPropLock);
					m_MediaType = SampleInfo.MediaType;
				}
			} else {
				if (SampleInfo.MediaTypeChanged)
					m_pOutput->SetMediaType(&PrevMediaType);
				LIBISDB_TRACE(LIBISDB_STR("サンプルを送信できません。({:08x})\n"), hr);
				bool NotifyError = false;
				{
					CAutoLock PropLock(&m_cPropLock);
					if (m_Passthrough && !m_PassthroughError) {
						m_PassthroughError = true;
						NotifyError = true;
					}
				}
				if (NotifyError)
					m_EventListenerList.CallEventListener(&EventListener::OnSPDIFPassthroughError, hr);
			}
			pOutSample->Release();
			if (FAILED(hr))
				break;
		}
	}

	return hr;
}


HRESULT AudioDecoderFilter::Receive(IMediaSample *pSample)
{
	const AM_SAMPLE2_PROPERTIES *pProps = m_pInput->SampleProps();
	if (pProps->dwStreamId != AM_STREAM_MEDIA)
		return m_pOutput->Deliver(pSample);

	HRESULT hr;

	hr = Transform(pSample, nullptr);
	if (SUCCEEDED(hr)) {
		hr = S_OK;
		m_bSampleSkipped = FALSE;
	}

	return hr;
}


bool AudioDecoderFilter::SetDecoderType(DecoderType Type)
{
	CAutoLock AutoLock(&m_cPropLock);

	if (Type == DecoderType::Invalid) {
		m_Decoder.reset();
		m_DecoderType = DecoderType::Invalid;
		m_CurChannelNum = 0;
		m_OutChannelNum = 0;
		m_DualMono = false;
		ResetSync();
		return true;
	}

	if (m_Decoder) {
		AudioDecoder *pDecoder = CreateDecoder(Type);
		if (!pDecoder)
			return false;
		const bool WasOpened = m_Decoder->IsOpened();
		m_Decoder.reset(pDecoder);
		if (WasOpened)
			m_Decoder->Open();
	}

	m_DecoderType = Type;
	m_CurChannelNum = 0;
	m_DualMono = false;
	ResetSync();

	return true;
}


uint8_t AudioDecoderFilter::GetCurrentChannelCount() const
{
	CAutoLock AutoLock(&m_cPropLock);

	if (m_CurChannelNum == 0)
		return ChannelCount_Invalid;
	if (m_DualMono)
		return ChannelCount_DualMono;
	return m_CurChannelNum;
}


uint8_t AudioDecoderFilter::GetOutputChannelCount() const
{
	CAutoLock AutoLock(&m_cPropLock);

	if (m_CurChannelNum == 0)
		return ChannelCount_Invalid;
	if (m_Passthrough)
		return m_CurChannelNum;
	if (m_OutChannelNum == 0)
		return ChannelCount_Invalid;
	return m_OutChannelNum;
}


bool AudioDecoderFilter::GetAudioInfo(ReturnArg<AudioInfo> Info) const
{
	CAutoLock AutoLock(&m_cPropLock);

	if (!m_Decoder)
		return false;

	return m_Decoder->GetAudioInfo(Info);
}


bool AudioDecoderFilter::SetDualMonoMode(DualMonoMode Mode)
{
	CAutoLock AutoLock(&m_cPropLock);

	switch (Mode) {
	case DualMonoMode::Invalid:
	case DualMonoMode::Main:
	case DualMonoMode::Sub:
	case DualMonoMode::Both:
		LIBISDB_TRACE(
			LIBISDB_STR("AudioDecoderFilter::SetDualMonoMode() : Mode {}\n"),
			static_cast<std::underlying_type_t<DualMonoMode>>(Mode));
		m_DualMonoMode = Mode;
		if (m_DualMono)
			SelectDualMonoStereoMode();
		return true;
	}

	return false;
}


bool AudioDecoderFilter::SetStereoMode(StereoMode Mode)
{
	CAutoLock AutoLock(&m_cPropLock);

	switch (Mode) {
	case StereoMode::Stereo:
	case StereoMode::Left:
	case StereoMode::Right:
		m_StereoMode = Mode;
		LIBISDB_TRACE(
			LIBISDB_STR("AudioDecoderFilter::SetStereoMode() : Stereo mode {}\n"),
			static_cast<std::underlying_type_t<StereoMode>>(Mode));
		return true;
	}

	return false;
}


bool AudioDecoderFilter::SetDownMixSurround(bool DownMix)
{
	CAutoLock AutoLock(&m_cPropLock);

	m_DownMixSurround = DownMix;
	return true;
}


bool AudioDecoderFilter::SetSurroundMixingMatrix(const SurroundMixingMatrix *pMatrix)
{
	CAutoLock AutoLock(&m_cPropLock);

	if (pMatrix) {
		m_EnableCustomMixingMatrix = true;
		m_MixingMatrix = *pMatrix;
	} else {
		m_EnableCustomMixingMatrix = false;
	}

	return true;
}


bool AudioDecoderFilter::SetDownMixMatrix(const DownMixMatrix *pMatrix)
{
	CAutoLock AutoLock(&m_cPropLock);

	if (pMatrix) {
		m_EnableCustomDownMixMatrix = true;
		m_DownMixMatrix = *pMatrix;
	} else {
		m_EnableCustomDownMixMatrix = false;
	}

	return true;
}


bool AudioDecoderFilter::SetGainControl(bool GainControl, float Gain, float SurroundGain)
{
	CAutoLock AutoLock(&m_cPropLock);

	m_GainControl = GainControl;
	m_Gain = Gain;
	m_SurroundGain = SurroundGain;
	return true;
}


bool AudioDecoderFilter::GetGainControl(float *pGain, float *pSurroundGain) const
{
	CAutoLock AutoLock(&m_cPropLock);

	if (pGain)
		*pGain = m_Gain;
	if (pSurroundGain)
		*pSurroundGain = m_SurroundGain;
	return m_GainControl;
}


bool AudioDecoderFilter::SetSPDIFOptions(const SPDIFOptions &Options)
{
	CAutoLock AutoLock(&m_cPropLock);

	m_SPDIFOptions = Options;

	return true;
}


bool AudioDecoderFilter::GetSPDIFOptions(SPDIFOptions *pOptions) const
{
	if (!pOptions)
		return false;

	CAutoLock AutoLock(&m_cPropLock);

	*pOptions = m_SPDIFOptions;

	return true;
}


bool AudioDecoderFilter::SetJitterCorrection(bool Enable)
{
	CAutoLock AutoLock(&m_cPropLock);

	if (m_JitterCorrection != Enable) {
		m_JitterCorrection = Enable;

		m_StartTime = -1;
		m_SampleCount = 0;
	}

	return true;
}


bool AudioDecoderFilter::SetDelay(LONGLONG Delay)
{
	CAutoLock AutoLock(&m_cPropLock);

	LIBISDB_TRACE(LIBISDB_STR("AudioDecoderFilter::SetDelay() : {}\n"), Delay);

	m_DelayAdjustment += Delay - m_Delay;
	m_Delay = Delay;

	return true;
}


bool AudioDecoderFilter::SetSampleCallback(SampleCallback *pCallback)
{
	CAutoLock AutoLock(&m_cPropLock);

	m_pSampleCallback = pCallback;

	return true;
}


bool AudioDecoderFilter::AddEventListener(EventListener *pEventListener)
{
	return m_EventListenerList.AddEventListener(pEventListener);
}


bool AudioDecoderFilter::RemoveEventListener(EventListener *pEventListener)
{
	return m_EventListenerList.RemoveEventListener(pEventListener);
}


HRESULT AudioDecoderFilter::OnFrame(
	const uint8_t *pData, size_t Samples,
	const AudioDecoder::AudioInfo &Info,
	FrameSampleInfo *pSampleInfo)
{
	if (Info.ChannelCount != 1 && Info.ChannelCount != 2 && Info.ChannelCount != 6)
		return E_FAIL;

	const bool DualMono = (Info.ChannelCount == 2 && Info.DualMono);

	bool Passthrough = false;
	if (m_Decoder->IsSPDIFSupported()) {
		if (m_SPDIFOptions.Mode == SPDIFMode::Passthrough) {
			Passthrough = true;
		} else if (m_SPDIFOptions.Mode == SPDIFMode::Auto) {
			UINT ChannelFlag;
			if (DualMono) {
				ChannelFlag = SPDIFOptions::Channel_DualMono;
			} else {
				switch (Info.ChannelCount) {
				case 1: ChannelFlag = SPDIFOptions::Channel_Mono;     break;
				case 2: ChannelFlag = SPDIFOptions::Channel_Stereo;   break;
				case 6: ChannelFlag = SPDIFOptions::Channel_Surround; break;
				}
			}
			if ((m_SPDIFOptions.PassthroughChannels & ChannelFlag) != 0)
				Passthrough = true;
		}
	}

	if (m_Passthrough != Passthrough)
		m_PassthroughError = false;
	m_Passthrough = Passthrough;

	if (DualMono != m_DualMono) {
		m_DualMono = DualMono;
		if (DualMono) {
			SelectDualMonoStereoMode();
		} else {
			m_StereoMode = StereoMode::Stereo;
		}
	}

	m_CurChannelNum = Info.OriginalChannelCount;

	HRESULT hr;

	if (m_Passthrough) {
		hr = ProcessSPDIF(Info, pSampleInfo);
	} else {
		hr = ProcessPCM(pData, Samples, Info, pSampleInfo);
	}

	return hr;
}


HRESULT AudioDecoderFilter::ProcessPCM(
	const uint8_t *pData, size_t Samples,
	const AudioDecoder::AudioInfo &Info,
	FrameSampleInfo *pSampleInfo)
{
	const bool Surround = (Info.ChannelCount == 6 && !m_DownMixSurround);
	const int OutChannels = Surround ? 6 : 2;
	const int OutFrequency = FREQUENCY;

	// メディアタイプの更新 (常に 48kHz PCM で出力し、DirectSound Renderer の動的周波数変更失敗を防ぐ)
	WAVEFORMATEX *pwfx = reinterpret_cast<WAVEFORMATEX *>(m_MediaType.Format());
	if ((*m_MediaType.FormatType() != FORMAT_WaveFormatEx)
			|| (!Surround && (pwfx->wFormatTag != WAVE_FORMAT_PCM))
			|| (Surround && (pwfx->wFormatTag != WAVE_FORMAT_EXTENSIBLE))
			|| (pwfx->nSamplesPerSec != static_cast<DWORD>(OutFrequency))) {
		CMediaType &mt = pSampleInfo->MediaType;
		mt.SetType(&MEDIATYPE_Audio);
		mt.SetSubtype(&MEDIASUBTYPE_PCM);
		mt.SetFormatType(&FORMAT_WaveFormatEx);

		pwfx = reinterpret_cast<WAVEFORMATEX *>(
			mt.AllocFormatBuffer(Surround ? sizeof (WAVEFORMATEXTENSIBLE) : sizeof(WAVEFORMATEX)));
		if (pwfx == nullptr)
			return E_OUTOFMEMORY;
		if (!Surround) {
			pwfx->wFormatTag = WAVE_FORMAT_PCM;
			pwfx->nChannels = 2;
			pwfx->cbSize = 0;
		} else {
			WAVEFORMATEXTENSIBLE *pExtensible = reinterpret_cast<WAVEFORMATEXTENSIBLE *>(pwfx);
			pExtensible->Format.wFormatTag = WAVE_FORMAT_EXTENSIBLE;
			pExtensible->Format.nChannels = 6;
			pExtensible->Format.cbSize  = sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX);
			pExtensible->dwChannelMask =
				SPEAKER_FRONT_LEFT | SPEAKER_FRONT_RIGHT |
				SPEAKER_FRONT_CENTER | SPEAKER_LOW_FREQUENCY |
				SPEAKER_BACK_LEFT | SPEAKER_BACK_RIGHT;
			pExtensible->Samples.wValidBitsPerSample = 16;
			pExtensible->SubFormat = MEDIASUBTYPE_PCM;
		}
		pwfx->nSamplesPerSec = OutFrequency;
		pwfx->wBitsPerSample = 16;
		pwfx->nBlockAlign = pwfx->nChannels * pwfx->wBitsPerSample / 8;
		pwfx->nAvgBytesPerSec = pwfx->nSamplesPerSec * pwfx->nBlockAlign;
		mt.SetSampleSize(pwfx->nBlockAlign);

		pSampleInfo->MediaTypeChanged = true;
		pSampleInfo->MediaBufferSize = SAMPLES_PER_FRAME * pwfx->nBlockAlign;
	}

	size_t OutSamples = Samples;
	if (Info.Frequency > 0 && Info.Frequency != OutFrequency) {
		if (m_PrevResampleFreq != Info.Frequency || m_Discontinuity) {
			m_ResampleNumeratorRem = 0;
		}
		const uint64_t TotalNum =
			static_cast<uint64_t>(Samples) * OutFrequency + m_ResampleNumeratorRem;
		OutSamples = static_cast<size_t>(TotalNum / Info.Frequency);
		m_ResampleNumeratorRem = TotalNum % Info.Frequency;
		if (OutSamples > SAMPLES_PER_FRAME) {
			OutSamples = SAMPLES_PER_FRAME;
			m_ResampleNumeratorRem = 0;
		}
	} else {
		m_HasPrevResamplePCM = false;
		m_PrevResampleFreq = 0;
		m_ResampleNumeratorRem = 0;
	}

	const size_t MaxSamples = (OutSamples > Samples) ? OutSamples : Samples;
	const size_t AllocBuffSize = MaxSamples * OutChannels * sizeof(int16_t);
	if (pSampleInfo->pData->SetSize(AllocBuffSize) < AllocBuffSize)
		return E_OUTOFMEMORY;
	uint8_t *pOutBuff = pSampleInfo->pData->GetData();

	if (pData != nullptr) {
		size_t OutSize = 0;

		// ダウンミックス
		switch (Info.ChannelCount) {
		case 1:
			OutSize = MonoToStereo(
				reinterpret_cast<int16_t *>(pOutBuff),
				reinterpret_cast<const int16_t *>(pData),
				Samples);
			break;

		case 2:
			OutSize = DownMixStereo(
				reinterpret_cast<int16_t *>(pOutBuff),
				reinterpret_cast<const int16_t *>(pData),
				Samples);
			break;

		case 6:
			if (Surround) {
				OutSize = MapSurroundChannels(
					reinterpret_cast<int16_t *>(pOutBuff),
					reinterpret_cast<const int16_t *>(pData),
					Samples);
			} else {
				OutSize = DownMixSurround(
					reinterpret_cast<int16_t *>(pOutBuff),
					reinterpret_cast<const int16_t *>(pData),
					Samples);
			}
			break;

		default:
			return E_UNEXPECTED;
		}

		// 48kHz 以外 (24kHz, 32kHz, 44.1kHz 等) の場合は 48kHz に線形補間リサンプリング
		if (OutSamples != Samples && Samples > 0 && OutSamples > 0) {
			if (!m_HasPrevResamplePCM || m_PrevResampleFreq != Info.Frequency
					|| m_OutChannelNum != static_cast<uint8_t>(OutChannels) || m_Discontinuity) {
				for (int ch = 0; ch < OutChannels; ch++)
					m_PrevResamplePCM[ch] = reinterpret_cast<const int16_t *>(pOutBuff)[ch];
				m_HasPrevResamplePCM = true;
				m_PrevResampleFreq = Info.Frequency;
			}
			thread_local std::vector<int16_t> TempPCM;
			TempPCM.resize((Samples + 1) * OutChannels);
			for (int ch = 0; ch < OutChannels; ch++)
				TempPCM[ch] = m_PrevResamplePCM[ch];
			std::memcpy(TempPCM.data() + OutChannels, pOutBuff, Samples * OutChannels * sizeof(int16_t));
			for (int ch = 0; ch < OutChannels; ch++)
				m_PrevResamplePCM[ch] = TempPCM[Samples * OutChannels + ch];
			int16_t *pDst = reinterpret_cast<int16_t *>(pOutBuff);
			for (size_t i = 0; i < OutSamples; i++) {
				const uint64_t PosFP = ((static_cast<uint64_t>(i + 1) * Samples) << 16) / OutSamples;
				size_t Idx0 = static_cast<size_t>(PosFP >> 16);
				if (Idx0 > Samples)
					Idx0 = Samples;
				const size_t Idx1 = (Idx0 < Samples) ? (Idx0 + 1) : Idx0;
				const int32_t Frac = static_cast<int32_t>(PosFP & 0xFFFF);
				for (int ch = 0; ch < OutChannels; ch++) {
					const int32_t s0 = TempPCM[Idx0 * OutChannels + ch];
					const int32_t s1 = TempPCM[Idx1 * OutChannels + ch];
					pDst[i * OutChannels + ch] = static_cast<int16_t>(s0 + (((s1 - s0) * Frac) >> 16));
				}
			}
			OutSize = OutSamples * OutChannels * sizeof(int16_t);
		}

		if (m_ADEnabled.load(std::memory_order_acquire) && !m_Passthrough && OutSamples > 0) {
			MixAudioDescription(
				reinterpret_cast<int16_t *>(pOutBuff), OutSamples, OutChannels);
		}

		if (m_GainControl && (Info.ChannelCount < 6 || Surround)) {
			GainControl(
				reinterpret_cast<int16_t *>(pOutBuff), OutSize / sizeof(int16_t),
				(Surround || Info.OriginalChannelCount >= 6) ? m_SurroundGain : m_Gain);
		}
	} else {
		std::memset(pOutBuff, 0, OutSamples * OutChannels * sizeof(int16_t));
	}

	const size_t FinalBuffSize = OutSamples * OutChannels * sizeof(int16_t);
	pSampleInfo->pData->SetSize(FinalBuffSize);

	m_OutChannelNum = static_cast<uint8_t>(OutChannels);

	if (m_pSampleCallback) {
		m_pSampleCallback->OnSamples(reinterpret_cast<int16_t *>(pOutBuff), OutSamples, OutChannels);
	}

	pSampleInfo->SampleCount = OutSamples;

	return S_OK;
}


HRESULT AudioDecoderFilter::ProcessSPDIF(
	const AudioDecoder::AudioInfo &Info, FrameSampleInfo *pSampleInfo)
{
	constexpr int PREAMBLE_SIZE = sizeof(WORD) * 4;

	AudioDecoder::SPDIFFrameInfo FrameInfo;
	if (!m_Decoder->GetSPDIFFrameInfo(&FrameInfo))
		return E_FAIL;

	const int FrameSize = FrameInfo.FrameSize;
	const int DataBurstSize = PREAMBLE_SIZE + FrameSize;
	const int PacketSize = FrameInfo.SamplesPerFrame * 4;
	if (DataBurstSize > PacketSize) {
		LIBISDB_TRACE(
			LIBISDB_STR("S/PDIFビットレートが不正です。(Frame size {} / Data-burst size {} / Packet size {})\n"),
			FrameSize, DataBurstSize, PacketSize);
		return E_FAIL;
	}

#ifdef LIBISDB_DEBUG
	static bool First = true;
	if (First) {
		LIBISDB_TRACE(
			LIBISDB_STR("S/PDIF出力開始(Frame size {} / Data-burst size {} / Packet size {})\n"),
			FrameSize, DataBurstSize, PacketSize);
		First = false;
	}
#endif

	WAVEFORMATEX *pwfx = reinterpret_cast<WAVEFORMATEX*>(m_MediaType.Format());
	if ((*m_MediaType.FormatType() != FORMAT_WaveFormatEx)
			|| (pwfx->wFormatTag != WAVE_FORMAT_DOLBY_AC3_SPDIF)
			|| (pwfx->nSamplesPerSec != Info.Frequency)) {
		CMediaType &mt = pSampleInfo->MediaType;
		mt.SetType(&MEDIATYPE_Audio);
		mt.SetSubtype(&MEDIASUBTYPE_PCM);
		mt.SetFormatType(&FORMAT_WaveFormatEx);

		pwfx = reinterpret_cast<WAVEFORMATEX*>(mt.AllocFormatBuffer(sizeof(WAVEFORMATEX)));
		if (pwfx == nullptr)
			return E_OUTOFMEMORY;
		pwfx->wFormatTag = WAVE_FORMAT_DOLBY_AC3_SPDIF;
		pwfx->nChannels = 2;
		pwfx->nSamplesPerSec = Info.Frequency;
		pwfx->wBitsPerSample = 16;
		pwfx->nBlockAlign = pwfx->nChannels * pwfx->wBitsPerSample / 8;
		pwfx->nAvgBytesPerSec = pwfx->nSamplesPerSec * pwfx->nBlockAlign;
		pwfx->cbSize = 0;
		mt.SetSampleSize(pwfx->nBlockAlign);

		pSampleInfo->MediaTypeChanged = true;
		pSampleInfo->MediaBufferSize = PacketSize;
	}

	if (pSampleInfo->pData->SetSize(PacketSize) < static_cast<DWORD>(PacketSize))
		return E_OUTOFMEMORY;
	BYTE *pOutBuff = pSampleInfo->pData->GetData();
	WORD *pWordData = reinterpret_cast<WORD*>(pOutBuff);
	// Burst-preamble
	pWordData[0] = 0xF872;        // Pa(Sync word 1)
	pWordData[1] = 0x4E1F;        // Pb(Sync word 2)
	pWordData[2] = FrameInfo.Pc;  // Pc(Burst-info)
	//pWordData[3] = ((FrameSize + 1) & ~1) * 8; // Pd(Length-code)
	pWordData[3] = FrameSize * 8; // Pd(Length-code)
	// Burst-payload
	int PayloadSize = m_Decoder->GetSPDIFBurstPayload(
			&pOutBuff[PREAMBLE_SIZE],
			pSampleInfo->pData->GetBufferSize() - PREAMBLE_SIZE);
	if ((PayloadSize < 1) || (PREAMBLE_SIZE + PayloadSize > PacketSize)) {
		LIBISDB_TRACE(
			LIBISDB_STR("S/PDIF Burst-payload サイズが不正です。(Packet size {} / Payload size {})\n"),
			PacketSize, PayloadSize);
		return E_FAIL;
	}
	// Stuffing
	PayloadSize += PREAMBLE_SIZE;
	if (PayloadSize < PacketSize)
		::ZeroMemory(&pOutBuff[PayloadSize], PacketSize - PayloadSize);

	pSampleInfo->SampleCount = FrameInfo.SamplesPerFrame;

	return S_OK;
}


HRESULT AudioDecoderFilter::ReconnectOutput(long BufferSize, const CMediaType &mt)
{
	HRESULT hr;

	IPin *pPin = m_pOutput->GetConnected();
	if (pPin == nullptr)
		return E_POINTER;

	IMemInputPin *pMemInputPin = nullptr;
	hr = pPin->QueryInterface(IID_IMemInputPin, reinterpret_cast<void**>(&pMemInputPin));
	if (FAILED(hr)) {
		LIBISDB_TRACE(LIBISDB_STR("IMemInputPinインターフェースが取得できません。({:08x})\n"), hr);
	} else {
		IMemAllocator *pAllocator = nullptr;
		hr = pMemInputPin->GetAllocator(&pAllocator);
		if (FAILED(hr)) {
			LIBISDB_TRACE(LIBISDB_STR("IMemAllocatorインターフェースが取得できません。({:08x})\n"), hr);
		} else {
			ALLOCATOR_PROPERTIES Props;
			hr = pAllocator->GetProperties(&Props);
			if (FAILED(hr)) {
				LIBISDB_TRACE(LIBISDB_STR("IMemAllocatorのプロパティが取得できません。({:08x})\n"), hr);
			} else {
				if ((mt != m_pOutput->CurrentMediaType())
						|| (Props.cBuffers < NUM_SAMPLE_BUFFERS)
						|| (Props.cbBuffer < BufferSize)) {
					hr = S_OK;
					if ((Props.cBuffers < NUM_SAMPLE_BUFFERS)
							|| (Props.cbBuffer < BufferSize)) {
						const ALLOCATOR_PROPERTIES PrevProps = Props;
						ALLOCATOR_PROPERTIES ActualProps;

						Props.cBuffers = NUM_SAMPLE_BUFFERS;
						Props.cbBuffer = BufferSize * 3 / 2;
						LIBISDB_TRACE(LIBISDB_STR("バッファサイズを設定します。({} bytes)\n"), Props.cbBuffer);
						hr = m_pOutput->DeliverBeginFlush();
						if (SUCCEEDED(hr)) {
							const HRESULT hrEndFlush = m_pOutput->DeliverEndFlush();
							hr = hrEndFlush;
						}
						if (SUCCEEDED(hr)) {
							hr = pAllocator->Decommit();
							if (SUCCEEDED(hr)) {
								hr = pAllocator->SetProperties(&Props, &ActualProps);
								if (SUCCEEDED(hr)) {
									hr = pAllocator->Commit();
								}
								if (FAILED(hr)) {
									ALLOCATOR_PROPERTIES RestoreProps = PrevProps;
									ALLOCATOR_PROPERTIES RestoredActual;
									pAllocator->SetProperties(&RestoreProps, &RestoredActual);
									pAllocator->Commit();
								}
							}
						}
						if (SUCCEEDED(hr)) {
							if ((ActualProps.cBuffers < Props.cBuffers)
									|| (ActualProps.cbBuffer < BufferSize)) {
								LIBISDB_TRACE(LIBISDB_STR("バッファサイズの要求が受け付けられません。({} / {})\n"),
										  ActualProps.cbBuffer, Props.cbBuffer);
								hr = E_FAIL;
								NotifyEvent(EC_ERRORABORT, hr, 0);
							} else {
								LIBISDB_TRACE(LIBISDB_STR("ピンの再接続成功\n"));
								hr = S_OK;
							}
						} else {
							LIBISDB_TRACE(LIBISDB_STR("ピンの再接続ができません。({:08x})\n"), hr);
						}
					}
				} else {
					hr = S_FALSE;
				}
			}

			pAllocator->Release();
		}

		pMemInputPin->Release();
	}

	return hr;
}


void AudioDecoderFilter::ResetSync()
{
	m_DelayAdjustment = 0;
	m_StartTime = -1;
	m_DurationRemainder = 0;
	m_LastDurationFrequency = 0;
	m_SampleCount = 0;
	m_Discontinuity = true;
	m_InputDiscontinuity = true;
	m_HasPrevResamplePCM = false;
	m_PrevResampleFreq = 0;
	m_ResampleNumeratorRem = 0;
}


size_t AudioDecoderFilter::MonoToStereo(int16_t *pDst, const int16_t *pSrc, size_t Samples)
{
	// 1ch → 2ch 二重化
	const int16_t *p = pSrc, *pEnd = pSrc + Samples;
	int16_t *q = pDst;

#ifdef LIBISDB_SSE2_SUPPORT
	if (Samples >= 16 && IsSSE2Enabled()) {
		const int16_t *pSimdEnd = pSrc + (Samples & ~15_z);
		do {
			__m128i v1, v2, r1, r2, r3, r4;
			v1 = _mm_loadu_si128(reinterpret_cast<const __m128i *>(p) + 0);
			v2 = _mm_loadu_si128(reinterpret_cast<const __m128i *>(p) + 1);
			r1 = _mm_unpacklo_epi16(v1, v1);
			r2 = _mm_unpackhi_epi16(v1, v1);
			r3 = _mm_unpacklo_epi16(v2, v2);
			r4 = _mm_unpackhi_epi16(v2, v2);
			_mm_store_si128(reinterpret_cast<__m128i *>(q) + 0, r1);
			_mm_store_si128(reinterpret_cast<__m128i *>(q) + 1, r2);
			_mm_store_si128(reinterpret_cast<__m128i *>(q) + 2, r3);
			_mm_store_si128(reinterpret_cast<__m128i *>(q) + 3, r4);
			q += 32;
			p += 16;
		} while (p < pSimdEnd);
	}
#endif

	while (p < pEnd) {
		int16_t Value = *p++;
		*q++ = Value; // L
		*q++ = Value; // R
	}

	return Samples * (sizeof(int16_t) * 2);
}


size_t AudioDecoderFilter::DownMixStereo(int16_t *pDst, const int16_t *pSrc, size_t Samples)
{
	if (m_StereoMode == StereoMode::Stereo) {
		// 2ch → 2ch スルー
		std::memcpy(pDst, pSrc, Samples * (sizeof(int16_t) * 2));
	} else {
		const size_t Length = Samples * 2;
		const int16_t *p = pSrc, *pEnd = pSrc + Length;
		int16_t *q = pDst;

		if (m_StereoMode == StereoMode::Left) {
			// 左のみ

#ifdef LIBISDB_SSE2_SUPPORT
			if (Length >= 32 && IsSSE2Enabled()) {
				const int16_t *pSimdEnd = pSrc + (Length & ~31_z);
				do {
					__m128i v1, v2, v3, v4;
					v1 = _mm_loadu_si128(reinterpret_cast<const __m128i *>(p) + 0);
					v2 = _mm_loadu_si128(reinterpret_cast<const __m128i *>(p) + 1);
					v3 = _mm_loadu_si128(reinterpret_cast<const __m128i *>(p) + 2);
					v4 = _mm_loadu_si128(reinterpret_cast<const __m128i *>(p) + 3);
					v1 = _mm_shufflelo_epi16(v1, _MM_SHUFFLE(2, 2, 0, 0));
					v2 = _mm_shufflelo_epi16(v2, _MM_SHUFFLE(2, 2, 0, 0));
					v3 = _mm_shufflelo_epi16(v3, _MM_SHUFFLE(2, 2, 0, 0));
					v4 = _mm_shufflelo_epi16(v4, _MM_SHUFFLE(2, 2, 0, 0));
					v1 = _mm_shufflehi_epi16(v1, _MM_SHUFFLE(2, 2, 0, 0));
					v2 = _mm_shufflehi_epi16(v2, _MM_SHUFFLE(2, 2, 0, 0));
					v3 = _mm_shufflehi_epi16(v3, _MM_SHUFFLE(2, 2, 0, 0));
					v4 = _mm_shufflehi_epi16(v4, _MM_SHUFFLE(2, 2, 0, 0));
					_mm_store_si128(reinterpret_cast<__m128i *>(q) + 0, v1);
					_mm_store_si128(reinterpret_cast<__m128i *>(q) + 1, v2);
					_mm_store_si128(reinterpret_cast<__m128i *>(q) + 2, v3);
					_mm_store_si128(reinterpret_cast<__m128i *>(q) + 3, v4);
					q += 32;
					p += 32;
				} while (p < pSimdEnd);
			}
#endif

			while (p < pEnd) {
				int16_t Value = *p;
				*q++ = Value; // L
				*q++ = Value; // R
				p += 2;
			}
		} else {
			// 右のみ

#ifdef LIBISDB_SSE2_SUPPORT
			if (Length >= 32 && IsSSE2Enabled()) {
				const int16_t *pSimdEnd = pSrc + (Length & ~31_z);
				do {
					__m128i v1, v2, v3, v4;
					v1 = _mm_loadu_si128(reinterpret_cast<const __m128i *>(p) + 0);
					v2 = _mm_loadu_si128(reinterpret_cast<const __m128i *>(p) + 1);
					v3 = _mm_loadu_si128(reinterpret_cast<const __m128i *>(p) + 2);
					v4 = _mm_loadu_si128(reinterpret_cast<const __m128i *>(p) + 3);
					v1 = _mm_shufflelo_epi16(v1, _MM_SHUFFLE(3, 3, 1, 1));
					v2 = _mm_shufflelo_epi16(v2, _MM_SHUFFLE(3, 3, 1, 1));
					v3 = _mm_shufflelo_epi16(v3, _MM_SHUFFLE(3, 3, 1, 1));
					v4 = _mm_shufflelo_epi16(v4, _MM_SHUFFLE(3, 3, 1, 1));
					v1 = _mm_shufflehi_epi16(v1, _MM_SHUFFLE(3, 3, 1, 1));
					v2 = _mm_shufflehi_epi16(v2, _MM_SHUFFLE(3, 3, 1, 1));
					v3 = _mm_shufflehi_epi16(v3, _MM_SHUFFLE(3, 3, 1, 1));
					v4 = _mm_shufflehi_epi16(v4, _MM_SHUFFLE(3, 3, 1, 1));
					_mm_store_si128(reinterpret_cast<__m128i *>(q) + 0, v1);
					_mm_store_si128(reinterpret_cast<__m128i *>(q) + 1, v2);
					_mm_store_si128(reinterpret_cast<__m128i *>(q) + 2, v3);
					_mm_store_si128(reinterpret_cast<__m128i *>(q) + 3, v4);
					q += 32;
					p += 32;
				} while (p < pSimdEnd);
			}
#endif

			while (p < pEnd) {
				int16_t Value = p[1];
				*q++ = Value; // L
				*q++ = Value; // R
				p += 2;
			}
		}
	}

	return Samples * (sizeof(int16_t) * 2);
}


size_t AudioDecoderFilter::DownMixSurround(int16_t *pDst, const int16_t *pSrc, size_t Samples)
{
	// 5.1ch → 2ch ダウンミックス

	const double Level = m_GainControl ? m_SurroundGain : 1.0;
	int ChannelMap[6];

	if (!m_Decoder->GetChannelMap(6, ChannelMap)) {
		for (int i = 0; i < 6; i++)
			ChannelMap[i] = i;
	}

	if (m_EnableCustomDownMixMatrix) {
		// カスタムマトリックスを使用
		for (size_t Pos = 0; Pos < Samples; Pos++) {
			double Data[6];

			for (int i = 0; i < 6; i++)
				Data[i] = static_cast<double>(pSrc[Pos * 6 + ChannelMap[i]]);

			for (int i = 0; i < 2; i++) {
				const int Value = static_cast<int>((
					Data[0] * m_DownMixMatrix.Matrix[i][0] +
					Data[1] * m_DownMixMatrix.Matrix[i][1] +
					Data[2] * m_DownMixMatrix.Matrix[i][2] +
					Data[3] * m_DownMixMatrix.Matrix[i][3] +
					Data[4] * m_DownMixMatrix.Matrix[i][4] +
					Data[5] * m_DownMixMatrix.Matrix[i][5]
					) * Level);
				pDst[Pos * 2 + i] = ClampSample16(Value);
			}
		}
	} else {
		// デフォルトの係数を使用
		AudioDecoder::DownmixInfo Info;
		m_Decoder->GetDownmixInfo(&Info);

		for (size_t Pos = 0; Pos < Samples; Pos++) {
			const int Left = static_cast<int>((
				static_cast<double>(pSrc[Pos * 6 + ChannelMap[AudioDecoder::CHANNEL_6_FL ]]) * Info.Front +
				static_cast<double>(pSrc[Pos * 6 + ChannelMap[AudioDecoder::CHANNEL_6_BL ]]) * Info.Rear +
				static_cast<double>(pSrc[Pos * 6 + ChannelMap[AudioDecoder::CHANNEL_6_FC ]]) * Info.Center +
				static_cast<double>(pSrc[Pos * 6 + ChannelMap[AudioDecoder::CHANNEL_6_LFE]]) * Info.LFE
				) * Level);

			const int Right = static_cast<int>((
				static_cast<double>(pSrc[Pos * 6 + ChannelMap[AudioDecoder::CHANNEL_6_FR ]]) * Info.Front +
				static_cast<double>(pSrc[Pos * 6 + ChannelMap[AudioDecoder::CHANNEL_6_BR ]]) * Info.Rear +
				static_cast<double>(pSrc[Pos * 6 + ChannelMap[AudioDecoder::CHANNEL_6_FC ]]) * Info.Center +
				static_cast<double>(pSrc[Pos * 6 + ChannelMap[AudioDecoder::CHANNEL_6_LFE]]) * Info.LFE
				) * Level);

			pDst[Pos * 2 + 0] = ClampSample16(Left);
			pDst[Pos * 2 + 1] = ClampSample16(Right);
		}
	}

	// バッファサイズを返す
	return Samples * (sizeof(int16_t) * 2);
}


size_t AudioDecoderFilter::MapSurroundChannels(int16_t *pDst, const int16_t *pSrc, size_t Samples)
{
	if (m_EnableCustomMixingMatrix) {
		// カスタムマトリックスを使用
		int ChannelMap[6];

		if (!m_Decoder->GetChannelMap(6, ChannelMap)) {
			for (int i = 0; i < 6; i++)
				ChannelMap[i] = i;
		}

		for (size_t i = 0 ; i < Samples ; i++) {
			double Data[6];

			for (int j = 0; j < 6; j++)
				Data[j] = static_cast<double>(pSrc[i * 6 + ChannelMap[j]]);

			for (int j = 0; j < 6; j++) {
				const int Value = static_cast<int>(
					Data[0] * m_MixingMatrix.Matrix[j][0] +
					Data[1] * m_MixingMatrix.Matrix[j][1] +
					Data[2] * m_MixingMatrix.Matrix[j][2] +
					Data[3] * m_MixingMatrix.Matrix[j][3] +
					Data[4] * m_MixingMatrix.Matrix[j][4] +
					Data[5] * m_MixingMatrix.Matrix[j][5]);
				pDst[i * 6 + j] = ClampSample16(Value);
			}
		}
	} else {
		// デフォルトの割り当てを使用
		int ChannelMap[6];

		if (m_Decoder->GetChannelMap(6, ChannelMap)) {
			for (size_t i = 0 ; i < Samples ; i++) {
				pDst[i * 6 + 0] = pSrc[i * 6 + ChannelMap[AudioDecoder::CHANNEL_6_FL]];
				pDst[i * 6 + 1] = pSrc[i * 6 + ChannelMap[AudioDecoder::CHANNEL_6_FR]];
				pDst[i * 6 + 2] = pSrc[i * 6 + ChannelMap[AudioDecoder::CHANNEL_6_FC]];
				pDst[i * 6 + 3] = pSrc[i * 6 + ChannelMap[AudioDecoder::CHANNEL_6_LFE]];
				pDst[i * 6 + 4] = pSrc[i * 6 + ChannelMap[AudioDecoder::CHANNEL_6_BL]];
				pDst[i * 6 + 5] = pSrc[i * 6 + ChannelMap[AudioDecoder::CHANNEL_6_BR]];
			}
		} else {
			std::memcpy(pDst, pSrc, Samples * 6 * sizeof(int16_t));
		}
	}

	return Samples * (sizeof(int16_t) * 6);
}


void AudioDecoderFilter::GainControl(int16_t *pBuffer, size_t Samples, float Gain)
{
	constexpr int Factor = 0x1000;
	// 大きなゲインで int をオーバーフローさせないよう、レベルを制限して 64 ビットで計算する
	// (0x10000000 / Factor = 65536 倍あれば、どのサンプルも飽和する)
	constexpr double MaxLevel = 0x10000000;
	const double ScaledGain = static_cast<double>(Gain) * Factor;
	const int64_t Level =
		!(ScaledGain > -MaxLevel) ? static_cast<int64_t>(-MaxLevel) :
		!(ScaledGain <  MaxLevel) ? static_cast<int64_t>( MaxLevel) :
		static_cast<int64_t>(ScaledGain);

	if (Level != Factor) {
		int16_t *p, *pEnd;

		p = pBuffer;
		pEnd= p + Samples;
		while (p < pEnd) {
			const int64_t Value = (static_cast<int64_t>(*p) * Level) / Factor;
			*p++ = ClampSample16(Value);
		}
	}
}


void AudioDecoderFilter::SelectDualMonoStereoMode()
{
	switch (m_DualMonoMode) {
	case DualMonoMode::Main: m_StereoMode = StereoMode::Left;   break;
	case DualMonoMode::Sub:  m_StereoMode = StereoMode::Right;  break;
	case DualMonoMode::Both: m_StereoMode = StereoMode::Stereo; break;
	}
}


AudioDecoder * AudioDecoderFilter::CreateDecoder(DecoderType Type)
{
	switch (Type) {
	case DecoderType::AAC:
		return new AACDecoder_FAAD2;

	case DecoderType::MPEGAudio:
		return new MPEGAudioDecoder;

	case DecoderType::AC3:
		return new AC3Decoder;

#ifdef LIBISDB_HAS_FDK_AAC
	case DecoderType::FDK_AAC:
		return new AACDecoder_FDK;

	case DecoderType::AAC_LATM:
		{
			auto *pDecoder = new AACDecoder_FDK;
			pDecoder->SetLATMMode(true);
			return pDecoder;
		}
#endif

#ifdef LIBISDB_HAS_FFMPEG
	case DecoderType::FFmpeg_AAC:
		{
			auto *pDecoder = new AACDecoder_FFmpeg;
			pDecoder->SetCodecMode(AACDecoder_FFmpeg::CodecMode::AAC);
			return pDecoder;
		}

	case DecoderType::FFmpeg_AAC_LATM:
		{
			auto *pDecoder = new AACDecoder_FFmpeg;
			pDecoder->SetCodecMode(AACDecoder_FFmpeg::CodecMode::AAC_LATM);
			return pDecoder;
		}

	case DecoderType::FFmpeg_AC3:
		{
			auto *pDecoder = new AACDecoder_FFmpeg;
			pDecoder->SetCodecMode(AACDecoder_FFmpeg::CodecMode::AC3);
			return pDecoder;
		}

	case DecoderType::FFmpeg_EAC3:
		{
			auto *pDecoder = new AACDecoder_FFmpeg;
			pDecoder->SetCodecMode(AACDecoder_FFmpeg::CodecMode::EAC3);
			return pDecoder;
		}

	case DecoderType::FFmpeg_MPEGAudio:
		{
			auto *pDecoder = new AACDecoder_FFmpeg;
			pDecoder->SetCodecMode(AACDecoder_FFmpeg::CodecMode::MPEGAudio);
			return pDecoder;
		}
#endif

	}

	return nullptr;
}


bool AudioDecoderFilter::GetDecoderVersion(DecoderType Type, std::string *pVersion)
{
	if (pVersion == nullptr)
		return false;

	switch (Type) {
	case DecoderType::AAC:
		AACDecoder_FAAD2::GetVersion(pVersion);
		return true;

	case DecoderType::MPEGAudio:
		MPEGAudioDecoder::GetVersion(pVersion);
		return true;

	case DecoderType::AC3:
		AC3Decoder::GetVersion(pVersion);
		return true;

#ifdef LIBISDB_HAS_FDK_AAC
	case DecoderType::FDK_AAC:
	case DecoderType::AAC_LATM:
		AACDecoder_FDK::GetVersion(pVersion);
		return true;
#endif

#ifdef LIBISDB_HAS_FFMPEG
	case DecoderType::FFmpeg_AAC:
	case DecoderType::FFmpeg_AAC_LATM:
	case DecoderType::FFmpeg_AC3:
	case DecoderType::FFmpeg_EAC3:
	case DecoderType::FFmpeg_MPEGAudio:
		AACDecoder_FFmpeg::GetVersion(pVersion);
		return true;
#endif
	}

	pVersion->clear();

	return false;
}


void AudioDecoderFilter::SetAudioDescriptionEnabled(bool Enable)
{
	const bool Prev = m_ADEnabled.exchange(Enable, std::memory_order_acq_rel);
	if (Prev != Enable)
		ResetAudioDescription();
}


void AudioDecoderFilter::SetAudioDescriptionDecoderType(DecoderType Type)
{
	const DecoderType Prev = m_ADDecoderType.exchange(Type, std::memory_order_acq_rel);
	if (Prev != Type)
		ResetAudioDescription();
}


void AudioDecoderFilter::ResetAudioDescription()
{
	{
		BlockLock Lock(m_ADQueueLock);
		m_ADPESParser.Reset();
		m_ADPESQueue.clear();
	}
	m_ADDecoderResetPending.store(true, std::memory_order_release);
}


void AudioDecoderFilter::InputADTSPacket(const uint8_t *pPacketData)
{
	if (!m_ADEnabled.load(std::memory_order_acquire) || pPacketData == nullptr)
		return;

	BlockLock Lock(m_ADQueueLock);
	if (m_ADTSPacket.SetData(pPacketData, TS_PACKET_SIZE) == TS_PACKET_SIZE
			&& m_ADTSPacket.ParsePacket() == TSPacket::ParseResult::OK) {
		m_ADPESParser.StorePacket(&m_ADTSPacket);
	}
}


void AudioDecoderFilter::ADPESHandler::OnPESPacket(const PESParser *pParser, const PESPacket *pPacket)
{
	if (pPacket == nullptr)
		return;

	const uint8_t *pPayload = pPacket->GetPayloadData();
	const size_t PayloadSize = pPacket->GetPayloadSize();
	if (pPayload == nullptr || PayloadSize == 0)
		return;

	ADPESItem Item;
	Item.Payload.assign(pPayload, pPayload + PayloadSize);

	uint8_t PrivData[16];
	if (pPacket->GetPrivateData(PrivData)) {
		// ABNT NBR 15602-3 / ETSI TS 101 154 Annex E AD_descriptor
		// byte 0: 0xF0 | AD_descriptor_length (>= 7)
		// bytes 1..5: 'D','T','G','A','D' (0x4454474144)
		// byte 6: version ('1' = 0x31 or '2' = 0x32)
		// byte 7: AD_fade_byte (0x00=0dB, 0.3dB/step, 0xFF=mute)
		// byte 8: AD_pan_byte (signed int8, -128..+127; 0xFF/omitted = center)
		const uint8_t DescLen = PrivData[0] & 0x0F;
		if ((PrivData[0] & 0xF0) == 0xF0
				&& DescLen >= 7
				&& PrivData[1] == 0x44 && PrivData[2] == 0x54
				&& PrivData[3] == 0x47 && PrivData[4] == 0x41 && PrivData[5] == 0x44
				&& (PrivData[6] == 0x31 || PrivData[6] == 0x32)) {
			Item.HasADDesc = true;
			Item.FadeByte = PrivData[7];
			if (DescLen >= 8 && PrivData[8] != 0xFF)
				Item.PanByte = static_cast<int8_t>(PrivData[8]);
			else
				Item.PanByte = 0;
		}
	}

	constexpr size_t MAX_AD_PES_QUEUE = 24;
	if (m_pOwner->m_ADPESQueue.size() >= MAX_AD_PES_QUEUE)
		m_pOwner->m_ADPESQueue.pop_front();
	m_pOwner->m_ADPESQueue.push_back(std::move(Item));
}


void AudioDecoderFilter::MixAudioDescription(int16_t *pMainPCM, size_t OutSamples, int OutChannels)
{
	if (m_ADDecoderResetPending.exchange(false, std::memory_order_acq_rel)) {
		if (m_ADDecoder) {
			m_ADDecoder->Close();
			m_ADDecoder.reset();
		}
		m_ADOpenDecoderType = DecoderType::Invalid;
		m_ADPCMFIFO.clear();
		m_ADHasDescriptor = false;
		m_ADCurFadeGain = 1.0f;
		m_ADTargetFadeGain = 1.0f;
		m_ADTargetPan = 0.0f;
	}

	std::deque<ADPESItem> LocalQueue;
	{
		BlockLock Lock(m_ADQueueLock);
		if (!m_ADPESQueue.empty())
			LocalQueue.swap(m_ADPESQueue);
	}

	if (!LocalQueue.empty()) {
		const DecoderType WantedType = m_ADDecoderType.load(std::memory_order_acquire);
		if (!m_ADDecoder || m_ADOpenDecoderType != WantedType) {
			if (m_ADDecoder) {
				m_ADDecoder->Close();
				m_ADDecoder.reset();
			}
			m_ADDecoder.reset(CreateDecoder(WantedType));
			if (m_ADDecoder) {
				m_ADDecoder->SetDownmixToStereo(true);
				if (m_ADDecoder->Open()) {
					m_ADOpenDecoderType = WantedType;
				} else {
					m_ADDecoder.reset();
					m_ADOpenDecoderType = DecoderType::Invalid;
				}
			}
		}

		if (m_ADDecoder) {
			constexpr size_t MAX_AD_FIFO_SAMPLES = FREQUENCY; // 0.5s of stereo (24000 frames * 2 ch)
			thread_local std::vector<int16_t> ADStereoBuf;

			for (const ADPESItem &Item : LocalQueue) {
				if (Item.HasADDesc) {
					m_ADHasDescriptor = true;
					m_ADTargetFadeGain = (Item.FadeByte == 0xFF)
						? 0.0f
						: std::pow(10.0f, -0.3f * static_cast<float>(Item.FadeByte) / 20.0f);
					m_ADTargetPan = std::clamp(static_cast<float>(Item.PanByte) / 127.0f, -1.0f, 1.0f);
				}

				size_t Pos = 0;
				const size_t TotalSize = Item.Payload.size();
				for (int Loop = 0; Loop < 16; Loop++) {
					const size_t Remain = (Pos < TotalSize) ? (TotalSize - Pos) : 0;
					size_t Consume = Remain;
					const uint8_t *pIn = (Remain > 0) ? &Item.Payload[Pos] : nullptr;
					AudioDecoder::DecodeFrameInfo FrameInfo;
					if (!m_ADDecoder->Decode(pIn, &Consume, &FrameInfo)) {
						if (Consume > 0 && Consume < Remain) {
							Pos += Consume;
							continue;
						}
						break;
					}
					Pos += Consume;
					if (FrameInfo.SampleCount == 0 || FrameInfo.pData == nullptr) {
						if (Consume == 0)
							break;
						continue;
					}

					const size_t InSamples = FrameInfo.SampleCount;
					const int InCh = FrameInfo.Info.ChannelCount;
					const int InFreq = FrameInfo.Info.Frequency > 0 ? FrameInfo.Info.Frequency : FREQUENCY;
					const int16_t *pSrc = reinterpret_cast<const int16_t *>(FrameInfo.pData);

					ADStereoBuf.resize(InSamples * 2);
					if (InCh == 1) {
						for (size_t s = 0; s < InSamples; s++) {
							ADStereoBuf[s * 2]     = pSrc[s];
							ADStereoBuf[s * 2 + 1] = pSrc[s];
						}
					} else if (InCh == 2) {
						std::memcpy(ADStereoBuf.data(), pSrc, InSamples * 2 * sizeof(int16_t));
					} else if (InCh >= 6) {
						int ChannelMap[6];
						if (!m_ADDecoder->GetChannelMap(6, ChannelMap)) {
							for (int c = 0; c < 6; c++)
								ChannelMap[c] = c;
						}
						const int IdxFL = ChannelMap[AudioDecoder::CHANNEL_6_FL];
						const int IdxFR = ChannelMap[AudioDecoder::CHANNEL_6_FR];
						const int IdxFC = ChannelMap[AudioDecoder::CHANNEL_6_FC];
						for (size_t s = 0; s < InSamples; s++) {
							const int32_t c = static_cast<int32_t>(pSrc[s * InCh + IdxFC] * 0.707f);
							ADStereoBuf[s * 2]     = ClampSample16(static_cast<int32_t>(pSrc[s * InCh + IdxFL]) + c);
							ADStereoBuf[s * 2 + 1] = ClampSample16(static_cast<int32_t>(pSrc[s * InCh + IdxFR]) + c);
						}
					} else {
						continue;
					}

					if (InFreq == FREQUENCY) {
						m_ADPCMFIFO.insert(m_ADPCMFIFO.end(), ADStereoBuf.begin(), ADStereoBuf.end());
					} else {
						const size_t ResampSamples = static_cast<size_t>(
							(static_cast<uint64_t>(InSamples) * FREQUENCY + InFreq / 2) / InFreq);
						for (size_t s = 0; s < ResampSamples; s++) {
							const uint64_t PosFP = (static_cast<uint64_t>(s) * InSamples << 16) / std::max<size_t>(ResampSamples, 1);
							size_t Idx0 = static_cast<size_t>(PosFP >> 16);
							if (Idx0 >= InSamples)
								Idx0 = InSamples - 1;
							const size_t Idx1 = (Idx0 + 1 < InSamples) ? (Idx0 + 1) : Idx0;
							const int32_t Frac = static_cast<int32_t>(PosFP & 0xFFFF);
							const int32_t l0 = ADStereoBuf[Idx0 * 2];
							const int32_t l1 = ADStereoBuf[Idx1 * 2];
							const int32_t r0 = ADStereoBuf[Idx0 * 2 + 1];
							const int32_t r1 = ADStereoBuf[Idx1 * 2 + 1];
							m_ADPCMFIFO.push_back(static_cast<int16_t>(l0 + (((l1 - l0) * Frac) >> 16)));
							m_ADPCMFIFO.push_back(static_cast<int16_t>(r0 + (((r1 - r0) * Frac) >> 16)));
						}
					}

					while (m_ADPCMFIFO.size() > MAX_AD_FIFO_SAMPLES) {
						m_ADPCMFIFO.pop_front();
						m_ADPCMFIFO.pop_front();
					}
				}
			}
		}
	}

	if (m_ADPCMFIFO.size() < 2 && m_ADCurFadeGain >= 0.9999f)
		return;

	float TargetFade = 1.0f;
	if (m_ADPCMFIFO.size() >= 2) {
		if (m_ADHasDescriptor) {
			TargetFade = m_ADTargetFadeGain;
		} else {
			// Fallback ducking (-6 dB) when broadcaster omits AD_descriptor and AD narration is active
			const size_t ProbeCount = std::min<size_t>(m_ADPCMFIFO.size(), OutSamples * 2);
			int32_t Peak = 0;
			for (size_t k = 0; k < ProbeCount; k++) {
				const int32_t v = std::abs(static_cast<int32_t>(m_ADPCMFIFO[k]));
				if (v > Peak)
					Peak = v;
			}
			TargetFade = (Peak > 256) ? 0.5f : 1.0f;
		}
	}

	const float PanGainL = std::clamp(1.0f - m_ADTargetPan, 0.0f, 1.0f);
	const float PanGainR = std::clamp(1.0f + m_ADTargetPan, 0.0f, 1.0f);
	constexpr float RAMP_STEP = 1.0f / 384.0f; // ~8 ms smooth ramp at 48 kHz

	for (size_t i = 0; i < OutSamples; i++) {
		if (m_ADPCMFIFO.size() < 2)
			TargetFade = 1.0f;

		if (m_ADCurFadeGain < TargetFade)
			m_ADCurFadeGain = std::min(TargetFade, m_ADCurFadeGain + RAMP_STEP);
		else if (m_ADCurFadeGain > TargetFade)
			m_ADCurFadeGain = std::max(TargetFade, m_ADCurFadeGain - RAMP_STEP);

		float adL = 0.0f;
		float adR = 0.0f;
		if (m_ADPCMFIFO.size() >= 2) {
			adL = static_cast<float>(m_ADPCMFIFO.front()) * PanGainL;
			m_ADPCMFIFO.pop_front();
			adR = static_cast<float>(m_ADPCMFIFO.front()) * PanGainR;
			m_ADPCMFIFO.pop_front();
		}

		if (OutChannels == 2) {
			const size_t idx = i * 2;
			pMainPCM[idx]     = ClampSample16(static_cast<int32_t>(pMainPCM[idx]     * m_ADCurFadeGain + adL));
			pMainPCM[idx + 1] = ClampSample16(static_cast<int32_t>(pMainPCM[idx + 1] * m_ADCurFadeGain + adR));
		} else if (OutChannels == 6) {
			const size_t idx = i * 6;
			pMainPCM[idx]     = ClampSample16(static_cast<int32_t>(pMainPCM[idx]     * m_ADCurFadeGain + adL));
			pMainPCM[idx + 1] = ClampSample16(static_cast<int32_t>(pMainPCM[idx + 1] * m_ADCurFadeGain + adR));
			for (int ch = 2; ch < 6; ch++)
				pMainPCM[idx + ch] = ClampSample16(static_cast<int32_t>(pMainPCM[idx + ch] * m_ADCurFadeGain));
		}
	}
}


} // namespace LibISDB::DirectShow
