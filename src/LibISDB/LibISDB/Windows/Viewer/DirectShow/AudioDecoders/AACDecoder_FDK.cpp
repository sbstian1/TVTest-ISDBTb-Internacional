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
 @file   AACDecoder_FDK.cpp
 @brief  AAC デコーダ (FDK_AAC)
 @author DBCTRADO
*/


#include "../../../../LibISDBPrivate.hpp"


#ifdef LIBISDB_HAS_FDK_AAC


#include "AACDecoder_FDK.hpp"
#include "../../../../../Thirdparty/fdk-aac/libAACdec/include/aacdecoder_lib.h"
#include <algorithm>
#include <cmath>
#include "../../../../Base/DebugDef.hpp"


#pragma comment(lib, "fdk-aac.lib")


namespace LibISDB::DirectShow
{


void AACDecoder_FDK::GetVersion(std::string *pVersion)
{
	LIB_INFO InfoList[FDK_MODULE_LAST];

	::FDKinitLibInfo(InfoList);
	::aacDecoder_GetLibInfo(InfoList);

	for (const LIB_INFO &Info : InfoList) {
		if (Info.module_id == FDK_AACDEC) {
			*pVersion = Info.versionStr;
			return;
		}
	}

	pVersion->clear();
}


AACDecoder_FDK::AACDecoder_FDK() noexcept
	: m_hDecoder(nullptr)
	, m_LastChannelConfig(0xFF)
{
}


AACDecoder_FDK::~AACDecoder_FDK()
{
	Close();
}


bool AACDecoder_FDK::Open()
{
	if (!AACDecoder::Open())
		return false;

	constexpr size_t PCM_BUFFER_SIZE = 8 * sizeof(int16_t) * 4096;
	if (m_PCMBuffer.AllocateBuffer(PCM_BUFFER_SIZE) < PCM_BUFFER_SIZE) {
		Close();
		return false;
	}

	return true;
}


void AACDecoder_FDK::Close()
{
	AACDecoder::Close();

	m_PCMBuffer.FreeBuffer();
}


bool AACDecoder_FDK::IsOpened() const
{
	return m_hDecoder != nullptr;
}


bool AACDecoder_FDK::GetChannelMap(int Channels, int *pMap) const
{
	switch (Channels) {
	case 2:
		pMap[CHANNEL_2_L] = 0;
		pMap[CHANNEL_2_R] = 1;
		break;

	case 6:
		pMap[CHANNEL_6_FL]  = 0;
		pMap[CHANNEL_6_FR]  = 1;
		pMap[CHANNEL_6_FC]  = 2;
		pMap[CHANNEL_6_LFE] = 3;
		pMap[CHANNEL_6_BL]  = 4;
		pMap[CHANNEL_6_BR]  = 5;
		break;

	default:
		return false;
	}

	return true;
}


bool AACDecoder_FDK::ExpandTo6Channels(
	const int16_t *pSrc, int Channels, const int *pTypes, const uint8_t *pIndices,
	size_t Samples, int16_t *pDst)
{
	constexpr int FL = 0, FR = 1, FC = 2, LFE = 3, BL = 4, BR = 5;
	constexpr int BothSurround = -1;
	constexpr int TypeFront = ACT_FRONT, TypeSide = ACT_SIDE, TypeBack = ACT_BACK, TypeLFE = ACT_LFE;

	if ((Channels <= 0) || (Channels > 6))
		return false;

	int FrontCount = 0, SideCount = 0, BackCount = 0, LFECount = 0;
	for (int i = 0; i < Channels; i++) {
		switch (pTypes[i]) {
		case TypeFront: FrontCount++; break;
		case TypeSide:  SideCount++;  break;
		case TypeBack:  BackCount++;  break;
		case TypeLFE:   LFECount++;   break;
		default:
			return false;
		}
	}
	if ((FrontCount > 3) || (SideCount > 2) || (BackCount > 2) || (LFECount > 1)
			|| ((SideCount > 0) && (BackCount > 0)))
		return false;

	const bool HasCenter = (FrontCount % 2) != 0;
	const int SurroundCount = SideCount + BackCount;
	int Map[6];
	unsigned int UsedMask = 0;

	for (int i = 0; i < Channels; i++) {
		const int Index = pIndices[i];
		int Pos;

		switch (pTypes[i]) {
		case TypeFront:
			if (HasCenter)
				Pos = (Index == 0) ? FC : (Index == 1) ? FL : (Index == 2) ? FR : -2;
			else
				Pos = (Index == 0) ? FL : (Index == 1) ? FR : -2;
			break;
		case TypeSide:
		case TypeBack:
			if (SurroundCount == 1)
				Pos = (Index == 0) ? BothSurround : -2;
			else
				Pos = (Index == 0) ? BL : (Index == 1) ? BR : -2;
			break;
		default: // LFE
			Pos = (Index == 0) ? LFE : -2;
			break;
		}
		if (Pos == -2)
			return false;

		const unsigned int Mask = (Pos == BothSurround) ? ((1U << BL) | (1U << BR)) : (1U << Pos);
		if (UsedMask & Mask)
			return false;
		UsedMask |= Mask;
		Map[i] = Pos;
	}

	std::fill_n(pDst, Samples * 6, int16_t(0));

	for (size_t s = 0; s < Samples; s++) {
		const int16_t *pIn = pSrc + s * Channels;
		int16_t *pOut = pDst + s * 6;

		for (int i = 0; i < Channels; i++) {
			if (Map[i] == BothSurround) {
				const int16_t Value = static_cast<int16_t>((static_cast<int>(pIn[i]) * 181) / 256);
				pOut[BL] = Value;
				pOut[BR] = Value;
			} else {
				pOut[Map[i]] = pIn[i];
			}
		}
	}

	return true;
}


bool AACDecoder_FDK::GetDownmixInfo(ReturnArg<DownmixInfo> Info) const
{
	if (!Info)
		return false;

	// ABNT NBR 15602-2 / ARIB STD-B21 scaled stereo downmix:
	// L' = 0.707 * (L + 0.707 * C + 0.707 * Ls) = 0.707*L + 0.5*C + 0.5*Ls
	constexpr double PSQR = 1.0 / 1.4142135623730950488016887242097;

	Info->Center = 0.5;
	Info->Front  = PSQR;
	Info->Rear   = 0.5;
	Info->LFE    = 0.0;

	return true;
}


void AACDecoder_FDK::SetDownmixToStereo(bool Downmix)
{
	if (m_DownmixToStereo == Downmix)
		return;
	m_DownmixToStereo = Downmix;
	if (m_hDecoder != nullptr) {
		::aacDecoder_SetParam(m_hDecoder, AAC_PCM_MAX_OUTPUT_CHANNELS, m_DownmixToStereo ? 2 : 6);
	}
}


bool AACDecoder_FDK::OpenDecoder()
{
	CloseDecoder();

	// FDK AAC オープン (LATMモード時は TT_MP4_LOAS、通常時は TT_MP4_ADTS)
	const TRANSPORT_TYPE Transport = m_LATMMode ? TT_MP4_LOAS : TT_MP4_ADTS;
	m_hDecoder = ::aacDecoder_Open(Transport, 1);
	if (m_hDecoder == nullptr)
		return false;

	// デコーダのパラメータを設定
	::aacDecoder_SetParam(m_hDecoder, AAC_PCM_OUTPUT_CHANNEL_MAPPING, 1);
	::aacDecoder_SetParam(m_hDecoder, AAC_PCM_MAX_OUTPUT_CHANNELS, m_DownmixToStereo ? 2 : 6);
	// Enable transparent PCM limiter to prevent clipping on DRC/loudness boost and downmix
	::aacDecoder_SetParam(m_hDecoder, AAC_PCM_LIMITER_ENABLE, 1);
	// ABNT NBR 15602-2 (ISDB-Tb) / ARIB STD-B21 downmix profile (PCE matrix_mixdown_idx & AMD 4 DSE)
	::aacDecoder_SetParam(m_hDecoder, AAC_METADATA_PROFILE, AAC_MD_PROFILE_ARIB_JAPAN);
	// Enable MPEG-4 DRC with clipping-guard parameter handling (ABNT NBR 15602-2)
	::aacDecoder_SetParam(m_hDecoder, AAC_DRC_ATTENUATION_FACTOR, 127);
	::aacDecoder_SetParam(m_hDecoder, AAC_DRC_BOOST_FACTOR, 127);
	::aacDecoder_SetParam(m_hDecoder, AAC_DRC_DEFAULT_PRESENTATION_MODE, AAC_DRC_PARAMETER_HANDLING_ENABLED);
	// Energy interpolation concealment for minor bitstream errors
	::aacDecoder_SetParam(m_hDecoder, AAC_CONCEAL_METHOD, 2);

	m_LastChannelConfig = 0xFF;
	m_HasDecodedFrame = false;
	m_SyncErrorCount = 0;
	m_DecodeError = false;

	return true;
}


void AACDecoder_FDK::CloseDecoder()
{
	// ADK AAC クローズ
	if (m_hDecoder != nullptr) {
		::aacDecoder_Close(m_hDecoder);
		m_hDecoder = nullptr;
	}
}


bool AACDecoder_FDK::DecodeFrame(const ADTSFrame *pFrame, ReturnArg<DecodeFrameInfo> Info)
{
	if (m_hDecoder == nullptr) {
		return false;
	}

	// 初回フレーム解析
	if (pFrame->GetChannelConfig() != m_LastChannelConfig) {
		// チャンネル設定が変化した、デコーダリセット
		LIBISDB_TRACE(
			LIBISDB_STR("AACDecoder_FDK::DecodeFrame() Channel config changed {} -> {}\n"),
			m_LastChannelConfig,
			pFrame->GetChannelConfig());
		if (!ResetDecoder())
			return false;

		m_LastChannelConfig = pFrame->GetChannelConfig();
	}

	// デコード
	bool OK = false;
	UCHAR *p = const_cast<UCHAR *>(pFrame->GetData());
	UINT Avail = static_cast<UINT>(pFrame->GetSize());

	while (Avail > 0) {
		const UINT Size = Avail;
		AAC_DECODER_ERROR Err = ::aacDecoder_Fill(m_hDecoder, &p, &Size, &Avail);
		if (Err != AAC_DEC_OK) {
			LIBISDB_TRACE(
				LIBISDB_STR("aacDecoder_Fill() error {:#X}\n"),
				static_cast<std::underlying_type_t<AAC_DECODER_ERROR>>(Err));
			break;
		}
		p += Size - Avail;

		Err = ::aacDecoder_DecodeFrame(
			m_hDecoder,
			reinterpret_cast<INT_PCM *>(m_PCMBuffer.GetBuffer()),
			static_cast<INT>(m_PCMBuffer.GetBufferSize() / sizeof(int16_t)),
			m_DecodeError ? AACDEC_INTR : 0);
		if (Err == AAC_DEC_TRANSPORT_SYNC_ERROR || Err == AAC_DEC_NOT_ENOUGH_BITS)
			continue;

		if (Err == AAC_DEC_OK) {
			const ::CStreamInfo *pStreamInfo = ::aacDecoder_GetStreamInfo(m_hDecoder);

			const uint8_t *pPCM = m_PCMBuffer.GetBuffer();
			int OutChannels = pStreamInfo->numChannels;

			if ((OutChannels >= 3) && (OutChannels <= 5)
					&& (pStreamInfo->pChannelType != nullptr) && (pStreamInfo->pChannelIndices != nullptr)) {
				int Types[5];
				for (int i = 0; i < OutChannels; i++)
					Types[i] = pStreamInfo->pChannelType[i];
				const size_t Samples = static_cast<size_t>(pStreamInfo->frameSize);
				bool Allocated = true;
				try {
					m_ExpandBuffer.resize(Samples * 6);
				} catch (...) {
					Allocated = false;
				}
				if (Allocated
						&& ExpandTo6Channels(
							reinterpret_cast<const int16_t *>(pPCM), OutChannels,
							Types, pStreamInfo->pChannelIndices, Samples, m_ExpandBuffer.data())) {
					pPCM = reinterpret_cast<const uint8_t *>(m_ExpandBuffer.data());
					OutChannels = 6;
				} else {
					LIBISDB_TRACE(LIBISDB_STR("AACDecoder_FDK::DecodeFrame() Unsupported channel layout ({}ch)\n"), OutChannels);
				}
			}

			m_AudioInfo.Frequency = pStreamInfo->sampleRate;
			m_AudioInfo.ChannelCount = OutChannels;
			m_AudioInfo.OriginalChannelCount = pStreamInfo->numChannels;
			m_AudioInfo.DualMono = (pStreamInfo->numChannels == 2) && (m_LastChannelConfig == 0);

			Info->pData = pPCM;
			Info->SampleCount = pStreamInfo->frameSize;
			Info->Info = m_AudioInfo;
			Info->Discontinuity = m_DecodeError;

			OK = true;
			break;
		} else {
			// エラー発生
			LIBISDB_TRACE(
				LIBISDB_STR("aacDecoder_DecodeFrame() error {:#X}\n"),
				static_cast<std::underlying_type_t<AAC_DECODER_ERROR>>(Err));

			// リセットする
			//ResetDecoder();
		}
	}

	return OK;
}


namespace
{

void DetectAACTransportFormat(const uint8_t *pData, size_t DataSize, bool *pHasADTS, bool *pHasLOAS) noexcept
{
	*pHasADTS = false;
	*pHasLOAS = false;

	if (pData == nullptr || DataSize < 7)
		return;

	// Check for chained or exact ADTS frames (syncword 0xFFF, layer 00)
	for (size_t i = 0; i + 7 <= DataSize; ++i) {
		if (pData[i] == 0xFF && (pData[i + 1] & 0xF6) == 0xF0) {
			const uint8_t SFI = (pData[i + 2] & 0x3C) >> 2;
			const uint16_t FrameLen = static_cast<uint16_t>(
				((pData[i + 3] & 0x03) << 11) | (pData[i + 4] << 3) | ((pData[i + 5] & 0xE0) >> 5));
			if (SFI < 12 && FrameLen >= 7 && FrameLen <= 4096) {
				const size_t NextPos = i + FrameLen;
				if (NextPos + 3 <= DataSize) {
					if (pData[NextPos] == 0xFF && (pData[NextPos + 1] & 0xF6) == 0xF0 &&
							((pData[NextPos + 2] & 0x3C) >> 2) == SFI) {
						*pHasADTS = true;
						break;
					}
				} else if (i == 0 && FrameLen == DataSize) {
					*pHasADTS = true;
					break;
				}
			}
		}
	}

	// Check for chained or exact LOAS frames (syncword 0x2B7 -> 0x56 0xE0)
	for (size_t i = 0; i + 4 <= DataSize; ++i) {
		if (pData[i] == 0x56 && (pData[i + 1] & 0xE0) == 0xE0) {
			const uint16_t MuxLen = static_cast<uint16_t>(((pData[i + 1] & 0x1F) << 8) | pData[i + 2]);
			if (MuxLen >= 6 && MuxLen <= 4096) {
				const size_t NextPos = i + 3 + MuxLen;
				if (NextPos + 3 <= DataSize) {
					const uint16_t NextMuxLen = static_cast<uint16_t>(((pData[NextPos + 1] & 0x1F) << 8) | pData[NextPos + 2]);
					if (pData[NextPos] == 0x56 && (pData[NextPos + 1] & 0xE0) == 0xE0 &&
							NextMuxLen >= 6 && NextMuxLen <= 4096) {
						*pHasLOAS = true;
						break;
					}
				} else if (i == 0 && 3 + MuxLen == DataSize) {
					*pHasLOAS = true;
					break;
				}
			}
		}
	}
}

} // namespace


bool AACDecoder_FDK::DecodeStream(const uint8_t *pData, size_t *pDataSize, ReturnArg<DecodeFrameInfo> Info)
{
	if (m_hDecoder == nullptr || pDataSize == nullptr)
		return false;

	// Auto-detect ADTS vs LOAS/LATM before first frame or after repeated sync errors
	if (pData != nullptr && *pDataSize >= 7 && (!m_HasDecodedFrame || m_SyncErrorCount >= 6)) {
		bool HasADTS = false;
		bool HasLOAS = false;
		DetectAACTransportFormat(pData, *pDataSize, &HasADTS, &HasLOAS);
		if (m_LATMMode && HasADTS && !HasLOAS) {
			LIBISDB_TRACE(LIBISDB_STR("AACDecoder_FDK::DecodeStream Auto-switching LOAS -> ADTS\n"));
			m_LATMMode = false;
			if (!OpenDecoder())
				return false;
		} else if (!m_LATMMode && HasLOAS && !HasADTS) {
			LIBISDB_TRACE(LIBISDB_STR("AACDecoder_FDK::DecodeStream Auto-switching ADTS -> LOAS\n"));
			m_LATMMode = true;
			if (!OpenDecoder())
				return false;
		}
	}

	const size_t OrigDataSize = *pDataSize;

	// First, if there is input data to feed and decoder can accept it, feed it
	if (pData != nullptr && OrigDataSize > 0) {
		UCHAR *p = const_cast<UCHAR *>(pData);
		UINT Avail = static_cast<UINT>(OrigDataSize);
		const UINT InSize = Avail;

		AAC_DECODER_ERROR FillErr = ::aacDecoder_Fill(m_hDecoder, &p, &InSize, &Avail);
		if (FillErr != AAC_DEC_OK) {
			LIBISDB_TRACE(
				LIBISDB_STR("AACDecoder_FDK::DecodeStream aacDecoder_Fill error {:#X}\n"),
				static_cast<std::underlying_type_t<AAC_DECODER_ERROR>>(FillErr));
		}
		// InDataPos in caller advances by how many bytes FDK-AAC consumed into its internal buffer
		*pDataSize = InSize - Avail;
	} else {
		*pDataSize = 0;
	}

	bool Restarted = false;
	bool BufferCleared = false;

	// Now try to decode a frame from the internal bitstream buffer (bounded retries on sync/parse skip)
	for (int Retry = 0; Retry < 32; ++Retry) {
		UINT FreeBytesBefore = 0;
		::aacDecoder_GetFreeBytes(m_hDecoder, &FreeBytesBefore);

		AAC_DECODER_ERROR Err = ::aacDecoder_DecodeFrame(
			m_hDecoder,
			reinterpret_cast<INT_PCM *>(m_PCMBuffer.GetBuffer()),
			static_cast<INT>(m_PCMBuffer.GetBufferSize() / sizeof(int16_t)),
			m_DecodeError ? AACDEC_INTR : 0);

		if (Err == AAC_DEC_NOT_ENOUGH_BITS) {
			// Guard against jammed full internal buffer with unparseable data
			if (pData != nullptr && OrigDataSize > 0 && *pDataSize == 0
					&& FreeBytesBefore == 0 && !BufferCleared) {
				BufferCleared = true;
				m_DecodeError = true;
				::aacDecoder_SetParam(m_hDecoder, AAC_TPDEC_CLEAR_BUFFER, 1);
				UCHAR *p = const_cast<UCHAR *>(pData);
				UINT Avail = static_cast<UINT>(OrigDataSize);
				const UINT InSize = Avail;
				::aacDecoder_Fill(m_hDecoder, &p, &InSize, &Avail);
				*pDataSize = InSize - Avail;
				continue;
			}
			// Needs more data to form an audio frame; return with SampleCount = 0
			Info->SampleCount = 0;
			return true;
		}

		const bool IsConcealed = (IS_DECODE_ERROR(Err) != 0);
		if (Err == AAC_DEC_OK
				|| (IsConcealed && m_HasDecodedFrame)
				|| Err == AAC_DEC_ANC_DATA_ERROR
				|| Err == AAC_DEC_TOO_SMALL_ANC_BUFFER
				|| Err == AAC_DEC_TOO_MANY_ANC_ELEMENTS) {
			const ::CStreamInfo *pStreamInfo = ::aacDecoder_GetStreamInfo(m_hDecoder);
			if (pStreamInfo == nullptr || pStreamInfo->sampleRate <= 0 || pStreamInfo->frameSize <= 0 || pStreamInfo->numChannels <= 0) {
				if (IsConcealed) {
					++m_SyncErrorCount;
					m_DecodeError = true;
				}
				continue;
			}

			const uint8_t *pOutPCM = m_PCMBuffer.GetBuffer();
			const int OrigChannels =
				(pStreamInfo->aacNumChannels > pStreamInfo->numChannels)
					? pStreamInfo->aacNumChannels
					: pStreamInfo->numChannels;
			int OutChannels = pStreamInfo->numChannels;

			// Expand 3-5ch surround layouts to canonical 6ch so AudioDecoderFilter can apply
			// its surround/downmix matrix cleanly without locking FDK-AAC to 2ch.
			if ((OutChannels >= 3) && (OutChannels <= 5)
					&& (pStreamInfo->pChannelType != nullptr) && (pStreamInfo->pChannelIndices != nullptr)) {
				int Types[5];
				for (int i = 0; i < OutChannels; ++i)
					Types[i] = pStreamInfo->pChannelType[i];
				const size_t Samples = static_cast<size_t>(pStreamInfo->frameSize);
				bool Allocated = true;
				try {
					m_ExpandBuffer.resize(Samples * 6);
				} catch (...) {
					Allocated = false;
				}
				if (Allocated
						&& ExpandTo6Channels(
							reinterpret_cast<const int16_t *>(pOutPCM), OutChannels,
							Types, pStreamInfo->pChannelIndices, Samples, m_ExpandBuffer.data())) {
					pOutPCM = reinterpret_cast<const uint8_t *>(m_ExpandBuffer.data());
					OutChannels = 6;
				}
			}

			// Fallback for 7/8ch or unmappable multi-channel layouts: downmix frame in-place to 2ch
			// using ABNT NBR 15602-2 coefficients without mutating AAC_PCM_MAX_OUTPUT_CHANNELS.
			if (OutChannels != 1 && OutChannels != 2 && OutChannels != 6) {
				int16_t *pPCM = reinterpret_cast<int16_t *>(m_PCMBuffer.GetBuffer());
				const int FrameSize = pStreamInfo->frameSize;
				int FrontCount = 0;
				int BackCount = 0;
				if (pStreamInfo->pChannelType != nullptr) {
					for (int ch = 0; ch < OutChannels; ++ch) {
						if (pStreamInfo->pChannelType[ch] == ACT_FRONT)
							++FrontCount;
						else if (pStreamInfo->pChannelType[ch] == ACT_BACK)
							++BackCount;
					}
				}
				constexpr double PSQR = 0.7071067811865475;
				for (int i = 0; i < FrameSize; ++i) {
					double L = 0.0;
					double R = 0.0;
					if (pStreamInfo->pChannelType != nullptr && pStreamInfo->pChannelIndices != nullptr) {
						for (int ch = 0; ch < OutChannels; ++ch) {
							const double Sample = static_cast<double>(pPCM[i * OutChannels + ch]);
							const AUDIO_CHANNEL_TYPE Type = pStreamInfo->pChannelType[ch];
							const UCHAR Idx = pStreamInfo->pChannelIndices[ch];
							if (Type == ACT_FRONT) {
								if (FrontCount == 1) {
									L += Sample;
									R += Sample;
								} else if (FrontCount == 3 && Idx == 0) {
									L += Sample * PSQR;
									R += Sample * PSQR;
								} else if ((FrontCount == 3 && Idx == 1) || (FrontCount == 2 && Idx == 0)) {
									L += Sample;
								} else {
									R += Sample;
								}
							} else if (Type == ACT_SIDE || Type == ACT_BACK) {
								if (Type == ACT_BACK && BackCount == 1) {
									L += Sample * PSQR;
									R += Sample * PSQR;
								} else if ((Idx & 1) == 0) {
									L += Sample * PSQR;
								} else {
									R += Sample * PSQR;
								}
							}
						}
					} else {
						L = static_cast<double>(pPCM[i * OutChannels + 0]);
						R = (OutChannels >= 2) ? static_cast<double>(pPCM[i * OutChannels + 1]) : L;
					}
					pPCM[i * 2 + 0] = static_cast<int16_t>(std::clamp(static_cast<int>(std::lround(L)), -32768, 32767));
					pPCM[i * 2 + 1] = static_cast<int16_t>(std::clamp(static_cast<int>(std::lround(R)), -32768, 32767));
				}
				pOutPCM = m_PCMBuffer.GetBuffer();
				OutChannels = 2;
			}

			m_AudioInfo.Frequency = pStreamInfo->sampleRate;
			m_AudioInfo.ChannelCount = static_cast<uint8_t>(OutChannels);
			m_AudioInfo.OriginalChannelCount = static_cast<uint8_t>(OrigChannels);
			m_AudioInfo.DualMono =
				(OrigChannels == 2)
				&& (pStreamInfo->aacNumChannels == 2)
				&& ((pStreamInfo->flags & AC_PS_PRESENT) == 0)
				&& ((pStreamInfo->flags & AC_DUAL_MONO_ELEMENTS) != 0);

			Info->pData = pOutPCM;
			Info->SampleCount = pStreamInfo->frameSize;
			Info->Info = m_AudioInfo;
			Info->Discontinuity = m_DecodeError || IsConcealed;
			m_DecodeError = IsConcealed;
			m_HasDecodedFrame = true;
			if (!IsConcealed)
				m_SyncErrorCount = 0;

			return true;
		}

		UINT FreeBytesAfter = 0;
		::aacDecoder_GetFreeBytes(m_hDecoder, &FreeBytesAfter);

		if (Err == AAC_DEC_NEED_TO_RESTART) {
			LIBISDB_TRACE(LIBISDB_STR("AACDecoder_FDK::DecodeStream AAC_DEC_NEED_TO_RESTART -> reopening decoder\n"));
			if (!OpenDecoder()) {
				m_DecodeError = true;
				Info->SampleCount = 0;
				return false;
			}
			m_DecodeError = true;
			if (!Restarted && pData != nullptr && OrigDataSize > 0) {
				Restarted = true;
				UCHAR *p = const_cast<UCHAR *>(pData);
				UINT Avail = static_cast<UINT>(OrigDataSize);
				const UINT InSize = Avail;
				::aacDecoder_Fill(m_hDecoder, &p, &InSize, &Avail);
				*pDataSize = InSize - Avail;
				continue;
			}
			Info->SampleCount = 0;
			return true;
		}

		if (Err == AAC_DEC_TRANSPORT_SYNC_ERROR || IS_DECODE_ERROR(Err)) {
			++m_SyncErrorCount;
			m_DecodeError = true;
			// Only retry if the internal bitstream buffer actually advanced
			if (FreeBytesAfter > FreeBytesBefore) {
				continue;
			}
			if (pData != nullptr && OrigDataSize > 0 && *pDataSize == 0
					&& FreeBytesAfter == 0 && !BufferCleared) {
				BufferCleared = true;
				::aacDecoder_SetParam(m_hDecoder, AAC_TPDEC_CLEAR_BUFFER, 1);
				UCHAR *p = const_cast<UCHAR *>(pData);
				UINT Avail = static_cast<UINT>(OrigDataSize);
				const UINT InSize = Avail;
				::aacDecoder_Fill(m_hDecoder, &p, &InSize, &Avail);
				*pDataSize = InSize - Avail;
				continue;
			}
			Info->SampleCount = 0;
			return true;
		}

		// Fatal decoder error
		LIBISDB_TRACE(
			LIBISDB_STR("AACDecoder_FDK::DecodeStream DecodeFrame fatal error {:#X}\n"),
			static_cast<std::underlying_type_t<AAC_DECODER_ERROR>>(Err));
		Info->SampleCount = 0;
		return false;
	}

	Info->SampleCount = 0;
	return true;
}


#endif // LIBISDB_HAS_FDK_AAC


} // namespace LibISDB::DirectShow
