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
 @file   AACDecoder_FFmpeg.cpp
 @brief  Multi-codec broadcast audio decoder (FFmpeg libavcodec static)
         Supports AAC-ADTS, AAC-LATM/LOAS, AC-3, E-AC-3, and MPEG-1/2 Audio (MP1/MP2/MP3)
*/


#include "../../../../LibISDBPrivate.hpp"


#ifdef LIBISDB_HAS_FFMPEG


#include "AACDecoder_FFmpeg.hpp"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/avutil.h>
#include <libavutil/channel_layout.h>
#include <libavutil/error.h>
#include <libavutil/frame.h>
#include <libavutil/samplefmt.h>
}

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include "../../../../Base/DebugDef.hpp"


#pragma comment(lib, "avcodec.lib")
#pragma comment(lib, "avutil.lib")
#pragma comment(lib, "bcrypt.lib")


namespace LibISDB::DirectShow
{

namespace
{

void DetectAACTransportFormat(const uint8_t *pData, size_t DataSize, bool *pHasADTS, bool *pHasLOAS) noexcept
{
	*pHasADTS = false;
	*pHasLOAS = false;

	if (pData == nullptr || DataSize < 7)
		return;

	for (size_t i = 0; i + 7 <= DataSize; ++i) {
		if (pData[i] == 0xFF && (pData[i + 1] & 0xF6) == 0xF0) {
			const uint8_t SFI = (pData[i + 2] & 0x3C) >> 2;
			const uint16_t FrameLen = static_cast<uint16_t>(
				((pData[i + 3] & 0x03) << 11) | (pData[i + 4] << 3) | ((pData[i + 5] & 0xE0) >> 5));
			if (SFI < 12 && FrameLen >= 7 && FrameLen <= 8192) {
				const size_t NextPos = i + FrameLen;
				if (NextPos + 3 <= DataSize) {
					if (pData[NextPos] == 0xFF && (pData[NextPos + 1] & 0xF6) == 0xF0
							&& ((pData[NextPos + 2] & 0x3C) >> 2) == SFI) {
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

	for (size_t i = 0; i + 4 <= DataSize; ++i) {
		if (pData[i] == 0x56 && (pData[i + 1] & 0xE0) == 0xE0) {
			const uint16_t MuxLen = static_cast<uint16_t>(((pData[i + 1] & 0x1F) << 8) | pData[i + 2]);
			if (MuxLen >= 3 && MuxLen <= 8192) {
				const size_t NextPos = i + 3 + MuxLen;
				if (NextPos + 3 <= DataSize) {
					const uint16_t NextMuxLen = static_cast<uint16_t>(((pData[NextPos + 1] & 0x1F) << 8) | pData[NextPos + 2]);
					if (pData[NextPos] == 0x56 && (pData[NextPos + 1] & 0xE0) == 0xE0
							&& NextMuxLen >= 3 && NextMuxLen <= 8192) {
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

inline int16_t FloatToInt16(float Sample) noexcept
{
	if (Sample >= 1.0f)
		return 32767;
	if (Sample <= -1.0f)
		return -32768;
	const int Value = static_cast<int>(std::lround(Sample * 32767.0f));
	return static_cast<int16_t>(std::clamp(Value, -32768, 32767));
}

inline float ReadFrameSampleAsFloat(const AVFrame *pFrame, int Channel, int SampleIdx) noexcept
{
	const int Channels = pFrame->ch_layout.nb_channels;
	switch (static_cast<AVSampleFormat>(pFrame->format)) {
	case AV_SAMPLE_FMT_FLTP:
		return reinterpret_cast<const float *>(pFrame->extended_data[Channel])[SampleIdx];

	case AV_SAMPLE_FMT_FLT:
		return reinterpret_cast<const float *>(pFrame->extended_data[0])[SampleIdx * Channels + Channel];

	case AV_SAMPLE_FMT_S16P:
		return static_cast<float>(reinterpret_cast<const int16_t *>(pFrame->extended_data[Channel])[SampleIdx]) / 32768.0f;

	case AV_SAMPLE_FMT_S16:
		return static_cast<float>(reinterpret_cast<const int16_t *>(pFrame->extended_data[0])[SampleIdx * Channels + Channel]) / 32768.0f;

	case AV_SAMPLE_FMT_S32P:
		return static_cast<float>(reinterpret_cast<const int32_t *>(pFrame->extended_data[Channel])[SampleIdx]) / 2147483648.0f;

	case AV_SAMPLE_FMT_S32:
		return static_cast<float>(reinterpret_cast<const int32_t *>(pFrame->extended_data[0])[SampleIdx * Channels + Channel]) / 2147483648.0f;

	case AV_SAMPLE_FMT_DBLP:
		return static_cast<float>(reinterpret_cast<const double *>(pFrame->extended_data[Channel])[SampleIdx]);

	case AV_SAMPLE_FMT_DBL:
		return static_cast<float>(reinterpret_cast<const double *>(pFrame->extended_data[0])[SampleIdx * Channels + Channel]);

	default:
		return 0.0f;
	}
}

} // namespace


void AACDecoder_FFmpeg::GetVersion(std::string *pVersion)
{
	if (pVersion == nullptr)
		return;

	const unsigned CodecVer = ::avcodec_version();
	char szVer[64];
	std::snprintf(
		szVer, sizeof(szVer), "libavcodec %u.%u.%u",
		AV_VERSION_MAJOR(CodecVer),
		AV_VERSION_MINOR(CodecVer),
		AV_VERSION_MICRO(CodecVer));
	*pVersion = szVer;
}


AACDecoder_FFmpeg::AACDecoder_FFmpeg() noexcept
{
}


AACDecoder_FFmpeg::~AACDecoder_FFmpeg()
{
	Close();
}


void AACDecoder_FFmpeg::SetCodecMode(CodecMode Mode) noexcept
{
	m_CodecMode = Mode;
	m_LATMMode = (Mode == CodecMode::AAC_LATM);
}


bool AACDecoder_FFmpeg::Open()
{
	if (!AACDecoder::Open())
		return false;

	return true;
}


void AACDecoder_FFmpeg::Close()
{
	AACDecoder::Close();
	m_StreamBuffer.clear();
	m_PacketBuffer.clear();
	m_PCMBuffer.clear();
}


bool AACDecoder_FFmpeg::IsOpened() const
{
	return m_pCodecCtx != nullptr && m_pFrame != nullptr && m_pPacket != nullptr;
}


bool AACDecoder_FFmpeg::Reset()
{
	m_StreamBuffer.clear();
	m_HasDecodedFrame = false;
	m_SyncErrorCount = 0;

	if (m_pCodecCtx != nullptr)
		::avcodec_flush_buffers(m_pCodecCtx);

	if (m_pParser != nullptr) {
		::av_parser_close(m_pParser);
		m_pParser = nullptr;
		if (m_CodecMode == CodecMode::AC3 || m_CodecMode == CodecMode::EAC3)
			m_pParser = ::av_parser_init(AV_CODEC_ID_AC3);
		else if (m_CodecMode == CodecMode::MPEGAudio)
			m_pParser = ::av_parser_init(AV_CODEC_ID_MP2);
	}

	m_ADTSParser.Reset();
	ClearAudioInfo();
	m_DecodeError = false;
	m_LastChannelConfig = 0xFF;

	return IsOpened();
}


bool AACDecoder_FFmpeg::GetChannelMap(int Channels, int *pMap) const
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


bool AACDecoder_FFmpeg::GetDownmixInfo(ReturnArg<DownmixInfo> Info) const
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


bool AACDecoder_FFmpeg::OpenCodecForID(int CodecID, bool KeepParser)
{
	AVCodecParserContext *pSavedParser = nullptr;
	if (KeepParser) {
		pSavedParser = m_pParser;
		m_pParser = nullptr;
	}

	CloseDecoder();

	if (KeepParser) {
		m_pParser = pSavedParser;
	}

	const AVCodec *pCodec = ::avcodec_find_decoder(static_cast<AVCodecID>(CodecID));
	if (pCodec == nullptr)
		return false;

	m_pCodecCtx = ::avcodec_alloc_context3(pCodec);
	if (m_pCodecCtx == nullptr)
		return false;

	if (::avcodec_open2(m_pCodecCtx, pCodec, nullptr) < 0) {
		CloseDecoder();
		return false;
	}

	m_pFrame = ::av_frame_alloc();
	m_pPacket = ::av_packet_alloc();
	if (m_pFrame == nullptr || m_pPacket == nullptr) {
		CloseDecoder();
		return false;
	}

	if (!KeepParser) {
		if (m_CodecMode == CodecMode::AC3 || m_CodecMode == CodecMode::EAC3) {
			m_pParser = ::av_parser_init(AV_CODEC_ID_AC3);
		} else if (m_CodecMode == CodecMode::MPEGAudio) {
			m_pParser = ::av_parser_init(AV_CODEC_ID_MP2);
		}
		m_StreamBuffer.clear();
	}

	m_ActiveCodecID = CodecID;
	m_LastChannelConfig = 0xFF;
	m_HasDecodedFrame = false;
	m_SyncErrorCount = 0;
	m_DecodeError = false;

	return true;
}


bool AACDecoder_FFmpeg::OpenDecoder()
{
	if (m_LATMMode && m_CodecMode == CodecMode::AAC)
		m_CodecMode = CodecMode::AAC_LATM;

	int CodecID = static_cast<int>(AV_CODEC_ID_AAC);
	switch (m_CodecMode) {
	case CodecMode::AAC:
		CodecID = static_cast<int>(AV_CODEC_ID_AAC);
		break;
	case CodecMode::AAC_LATM:
		CodecID = static_cast<int>(AV_CODEC_ID_AAC_LATM);
		break;
	case CodecMode::AC3:
		CodecID = static_cast<int>(AV_CODEC_ID_AC3);
		break;
	case CodecMode::EAC3:
		CodecID = static_cast<int>(AV_CODEC_ID_EAC3);
		break;
	case CodecMode::MPEGAudio:
		CodecID = static_cast<int>(AV_CODEC_ID_MP2);
		break;
	}

	return OpenCodecForID(CodecID, false);
}


void AACDecoder_FFmpeg::CloseDecoder()
{
	if (m_pParser != nullptr) {
		::av_parser_close(m_pParser);
		m_pParser = nullptr;
	}
	if (m_pPacket != nullptr) {
		::av_packet_free(&m_pPacket);
		m_pPacket = nullptr;
	}
	if (m_pFrame != nullptr) {
		::av_frame_free(&m_pFrame);
		m_pFrame = nullptr;
	}
	if (m_pCodecCtx != nullptr) {
		::avcodec_free_context(&m_pCodecCtx);
		m_pCodecCtx = nullptr;
	}
	m_ActiveCodecID = 0;
}


bool AACDecoder_FFmpeg::ConvertDecodedFrame(
	const AVFrame *pFrame, bool IsDualMono, ReturnArg<DecodeFrameInfo> Info)
{
	if (pFrame == nullptr || pFrame->nb_samples <= 0 || pFrame->sample_rate <= 0
			|| pFrame->ch_layout.nb_channels <= 0) {
		return false;
	}

	const int Samples = pFrame->nb_samples;
	const int InChannels = pFrame->ch_layout.nb_channels;
	int OutChannels = InChannels;

	if (InChannels == 1 || InChannels == 2) {
		OutChannels = InChannels;
		m_PCMBuffer.resize(static_cast<size_t>(Samples) * OutChannels);

		if (pFrame->format == AV_SAMPLE_FMT_FLTP) {
			if (InChannels == 1) {
				const float *pCh0 = reinterpret_cast<const float *>(pFrame->extended_data[0]);
				for (int i = 0; i < Samples; ++i)
					m_PCMBuffer[i] = FloatToInt16(pCh0[i]);
			} else {
				const float *pCh0 = reinterpret_cast<const float *>(pFrame->extended_data[0]);
				const float *pCh1 = reinterpret_cast<const float *>(pFrame->extended_data[1]);
				for (int i = 0; i < Samples; ++i) {
					m_PCMBuffer[i * 2 + 0] = FloatToInt16(pCh0[i]);
					m_PCMBuffer[i * 2 + 1] = FloatToInt16(pCh1[i]);
				}
			}
		} else if (pFrame->format == AV_SAMPLE_FMT_S16P) {
			if (InChannels == 1) {
				std::memcpy(m_PCMBuffer.data(), pFrame->extended_data[0], static_cast<size_t>(Samples) * sizeof(int16_t));
			} else {
				const int16_t *pCh0 = reinterpret_cast<const int16_t *>(pFrame->extended_data[0]);
				const int16_t *pCh1 = reinterpret_cast<const int16_t *>(pFrame->extended_data[1]);
				for (int i = 0; i < Samples; ++i) {
					m_PCMBuffer[i * 2 + 0] = pCh0[i];
					m_PCMBuffer[i * 2 + 1] = pCh1[i];
				}
			}
		} else if (pFrame->format == AV_SAMPLE_FMT_S16) {
			std::memcpy(m_PCMBuffer.data(), pFrame->extended_data[0], static_cast<size_t>(Samples) * OutChannels * sizeof(int16_t));
		} else {
			for (int i = 0; i < Samples; ++i) {
				for (int ch = 0; ch < InChannels; ++ch) {
					m_PCMBuffer[i * OutChannels + ch] = FloatToInt16(ReadFrameSampleAsFloat(pFrame, ch, i));
				}
			}
		}
	} else if (InChannels >= 3 && InChannels <= 6) {
		// Map 3..6ch to canonical 6ch WAVE order (FL=0, FR=1, FC=2, LFE=3, BL=4, BR=5)
		OutChannels = 6;
		m_PCMBuffer.assign(static_cast<size_t>(Samples) * 6, 0);

		const int IdxFL  = ::av_channel_layout_index_from_channel(&pFrame->ch_layout, AV_CHAN_FRONT_LEFT);
		const int IdxFR  = ::av_channel_layout_index_from_channel(&pFrame->ch_layout, AV_CHAN_FRONT_RIGHT);
		const int IdxFC  = ::av_channel_layout_index_from_channel(&pFrame->ch_layout, AV_CHAN_FRONT_CENTER);
		const int IdxLFE = ::av_channel_layout_index_from_channel(&pFrame->ch_layout, AV_CHAN_LOW_FREQUENCY);
		int IdxBL = ::av_channel_layout_index_from_channel(&pFrame->ch_layout, AV_CHAN_BACK_LEFT);
		int IdxBR = ::av_channel_layout_index_from_channel(&pFrame->ch_layout, AV_CHAN_BACK_RIGHT);
		if (IdxBL < 0)
			IdxBL = ::av_channel_layout_index_from_channel(&pFrame->ch_layout, AV_CHAN_SIDE_LEFT);
		if (IdxBR < 0)
			IdxBR = ::av_channel_layout_index_from_channel(&pFrame->ch_layout, AV_CHAN_SIDE_RIGHT);
		const int IdxBC = ::av_channel_layout_index_from_channel(&pFrame->ch_layout, AV_CHAN_BACK_CENTER);

		const bool HasNamedLayout =
			(IdxFL >= 0 || IdxFR >= 0 || IdxFC >= 0 || IdxLFE >= 0 || IdxBL >= 0 || IdxBR >= 0 || IdxBC >= 0);

		if (HasNamedLayout) {
			constexpr float kInvSqrt2 = 0.70710678f;
			for (int i = 0; i < Samples; ++i) {
				int16_t *pOut = &m_PCMBuffer[i * 6];
				if (IdxFL >= 0)  pOut[0] = FloatToInt16(ReadFrameSampleAsFloat(pFrame, IdxFL, i));
				if (IdxFR >= 0)  pOut[1] = FloatToInt16(ReadFrameSampleAsFloat(pFrame, IdxFR, i));
				if (IdxFC >= 0)  pOut[2] = FloatToInt16(ReadFrameSampleAsFloat(pFrame, IdxFC, i));
				if (IdxLFE >= 0) pOut[3] = FloatToInt16(ReadFrameSampleAsFloat(pFrame, IdxLFE, i));
				if (IdxBL >= 0)  pOut[4] = FloatToInt16(ReadFrameSampleAsFloat(pFrame, IdxBL, i));
				if (IdxBR >= 0)  pOut[5] = FloatToInt16(ReadFrameSampleAsFloat(pFrame, IdxBR, i));
				if (IdxBC >= 0 && IdxBL < 0 && IdxBR < 0) {
					const int16_t Val = FloatToInt16(ReadFrameSampleAsFloat(pFrame, IdxBC, i) * kInvSqrt2);
					pOut[4] = Val;
					pOut[5] = Val;
				}
			}
		} else {
			for (int i = 0; i < Samples; ++i) {
				int16_t *pOut = &m_PCMBuffer[i * 6];
				for (int ch = 0; ch < InChannels; ++ch)
					pOut[ch] = FloatToInt16(ReadFrameSampleAsFloat(pFrame, ch, i));
			}
		}
	} else {
		// 7ch+ fallback: downmix cleanly to stereo using ABNT NBR 15602-2 weights
		OutChannels = 2;
		m_PCMBuffer.resize(static_cast<size_t>(Samples) * 2);

		const int IdxFL = ::av_channel_layout_index_from_channel(&pFrame->ch_layout, AV_CHAN_FRONT_LEFT);
		const int IdxFR = ::av_channel_layout_index_from_channel(&pFrame->ch_layout, AV_CHAN_FRONT_RIGHT);
		const int IdxFC = ::av_channel_layout_index_from_channel(&pFrame->ch_layout, AV_CHAN_FRONT_CENTER);
		const int IdxBL = ::av_channel_layout_index_from_channel(&pFrame->ch_layout, AV_CHAN_BACK_LEFT);
		const int IdxBR = ::av_channel_layout_index_from_channel(&pFrame->ch_layout, AV_CHAN_BACK_RIGHT);
		const int IdxSL = ::av_channel_layout_index_from_channel(&pFrame->ch_layout, AV_CHAN_SIDE_LEFT);
		const int IdxSR = ::av_channel_layout_index_from_channel(&pFrame->ch_layout, AV_CHAN_SIDE_RIGHT);
		const int IdxBC = ::av_channel_layout_index_from_channel(&pFrame->ch_layout, AV_CHAN_BACK_CENTER);

		constexpr float kFront = 0.70710678f;
		constexpr float kMix = 0.5f;
		for (int i = 0; i < Samples; ++i) {
			float L = 0.0f;
			float R = 0.0f;
			if (IdxFL >= 0) L += ReadFrameSampleAsFloat(pFrame, IdxFL, i) * kFront;
			if (IdxFR >= 0) R += ReadFrameSampleAsFloat(pFrame, IdxFR, i) * kFront;
			if (IdxFC >= 0) {
				const float C = ReadFrameSampleAsFloat(pFrame, IdxFC, i) * kMix;
				L += C;
				R += C;
			}
			if (IdxSL >= 0) L += ReadFrameSampleAsFloat(pFrame, IdxSL, i) * kMix;
			if (IdxSR >= 0) R += ReadFrameSampleAsFloat(pFrame, IdxSR, i) * kMix;
			if (IdxBL >= 0) L += ReadFrameSampleAsFloat(pFrame, IdxBL, i) * kMix;
			if (IdxBR >= 0) R += ReadFrameSampleAsFloat(pFrame, IdxBR, i) * kMix;
			if (IdxBC >= 0) {
				const float BC = ReadFrameSampleAsFloat(pFrame, IdxBC, i) * kMix;
				L += BC;
				R += BC;
			}
			m_PCMBuffer[i * 2 + 0] = FloatToInt16(L);
			m_PCMBuffer[i * 2 + 1] = FloatToInt16(R);
		}
	}

	m_AudioInfo.Frequency = pFrame->sample_rate;
	m_AudioInfo.ChannelCount = OutChannels;
	m_AudioInfo.OriginalChannelCount = InChannels;
	m_AudioInfo.DualMono = IsDualMono;

	Info->pData = reinterpret_cast<const uint8_t *>(m_PCMBuffer.data());
	Info->SampleCount = static_cast<size_t>(Samples);
	Info->Info = m_AudioInfo;
	Info->Discontinuity = m_DecodeError;

	m_DecodeError = false;
	m_HasDecodedFrame = true;
	m_SyncErrorCount = 0;

	return true;
}


bool AACDecoder_FFmpeg::DecodeFrame(const ADTSFrame *pFrame, ReturnArg<DecodeFrameInfo> Info)
{
	if (!IsOpened() || pFrame == nullptr)
		return false;

	if (pFrame->GetChannelConfig() != m_LastChannelConfig) {
		if (m_LastChannelConfig != 0xFF)
			::avcodec_flush_buffers(m_pCodecCtx);
		m_LastChannelConfig = pFrame->GetChannelConfig();
	}

	const size_t FrameSize = pFrame->GetSize();
	m_PacketBuffer.resize(FrameSize + AV_INPUT_BUFFER_PADDING_SIZE);
	std::memcpy(m_PacketBuffer.data(), pFrame->GetData(), FrameSize);
	std::memset(m_PacketBuffer.data() + FrameSize, 0, AV_INPUT_BUFFER_PADDING_SIZE);

	::av_packet_unref(m_pPacket);
	m_pPacket->data = m_PacketBuffer.data();
	m_pPacket->size = static_cast<int>(FrameSize);

	int Ret = ::avcodec_send_packet(m_pCodecCtx, m_pPacket);
	if (Ret == AVERROR(EAGAIN)) {
		::av_frame_unref(m_pFrame);
		::avcodec_receive_frame(m_pCodecCtx, m_pFrame);
		Ret = ::avcodec_send_packet(m_pCodecCtx, m_pPacket);
	}
	if (Ret < 0) {
		m_DecodeError = true;
		return false;
	}

	::av_frame_unref(m_pFrame);
	Ret = ::avcodec_receive_frame(m_pCodecCtx, m_pFrame);
	if (Ret < 0) {
		if (Ret == AVERROR(EAGAIN)) {
			Info->SampleCount = 0;
			return true;
		}
		m_DecodeError = true;
		return false;
	}

	const bool IsDualMono = (m_pFrame->ch_layout.nb_channels == 2) && (m_LastChannelConfig == 0);
	return ConvertDecodedFrame(m_pFrame, IsDualMono, Info);
}


bool AACDecoder_FFmpeg::ExtractAACFrameFromBuffer(std::vector<uint8_t> &OutPacket)
{
	if (m_ActiveCodecID == static_cast<int>(AV_CODEC_ID_AAC_LATM)) {
		// LOAS AudioSyncStream framing: 11-bit syncword 0x2B7 (0x56 0xE0) + 13-bit audioMuxLengthBytes
		while (m_StreamBuffer.size() >= 3) {
			size_t SyncPos = 0;
			bool Found = false;
			for (size_t i = 0; i + 2 < m_StreamBuffer.size(); ++i) {
				if (m_StreamBuffer[i] == 0x56 && (m_StreamBuffer[i + 1] & 0xE0) == 0xE0) {
					SyncPos = i;
					Found = true;
					break;
				}
			}
			if (!Found) {
				if (m_StreamBuffer.size() > 2)
					m_StreamBuffer.erase(m_StreamBuffer.begin(), m_StreamBuffer.end() - 2);
				return false;
			}
			if (SyncPos > 0) {
				m_StreamBuffer.erase(m_StreamBuffer.begin(), m_StreamBuffer.begin() + SyncPos);
			}
			if (m_StreamBuffer.size() < 3)
				return false;

			const uint16_t MuxLen = static_cast<uint16_t>(
				((m_StreamBuffer[1] & 0x1F) << 8) | m_StreamBuffer[2]);
			if (MuxLen < 3 || MuxLen > 8192) {
				m_StreamBuffer.erase(m_StreamBuffer.begin());
				continue;
			}

			const size_t FrameLen = 3 + static_cast<size_t>(MuxLen);
			if (m_StreamBuffer.size() < FrameLen)
				return false;

			if ((!m_HasDecodedFrame || m_SyncErrorCount > 0) && m_StreamBuffer.size() >= FrameLen + 2) {
				if (!(m_StreamBuffer[FrameLen] == 0x56 && (m_StreamBuffer[FrameLen + 1] & 0xE0) == 0xE0)) {
					m_StreamBuffer.erase(m_StreamBuffer.begin());
					continue;
				}
			}

			OutPacket.resize(FrameLen + AV_INPUT_BUFFER_PADDING_SIZE);
			std::memcpy(OutPacket.data(), m_StreamBuffer.data(), FrameLen);
			std::memset(OutPacket.data() + FrameLen, 0, AV_INPUT_BUFFER_PADDING_SIZE);
			m_StreamBuffer.erase(m_StreamBuffer.begin(), m_StreamBuffer.begin() + FrameLen);
			return true;
		}
		return false;
	}

	// ADTS framing
	while (m_StreamBuffer.size() >= 7) {
		size_t SyncPos = 0;
		bool Found = false;
		for (size_t i = 0; i + 6 < m_StreamBuffer.size(); ++i) {
			if (m_StreamBuffer[i] == 0xFF && (m_StreamBuffer[i + 1] & 0xF6) == 0xF0) {
				SyncPos = i;
				Found = true;
				break;
			}
		}
		if (!Found) {
			if (m_StreamBuffer.size() > 6)
				m_StreamBuffer.erase(m_StreamBuffer.begin(), m_StreamBuffer.end() - 6);
			return false;
		}
		if (SyncPos > 0) {
			m_StreamBuffer.erase(m_StreamBuffer.begin(), m_StreamBuffer.begin() + SyncPos);
		}
		if (m_StreamBuffer.size() < 7)
			return false;

		const uint8_t SFI = (m_StreamBuffer[2] & 0x3C) >> 2;
		const size_t FrameLen = static_cast<size_t>(
			((m_StreamBuffer[3] & 0x03) << 11) | (m_StreamBuffer[4] << 3) | ((m_StreamBuffer[5] & 0xE0) >> 5));
		if (SFI >= 12 || FrameLen < 7 || FrameLen > 8192) {
			m_StreamBuffer.erase(m_StreamBuffer.begin());
			continue;
		}
		if (m_StreamBuffer.size() < FrameLen)
			return false;

		OutPacket.resize(FrameLen + AV_INPUT_BUFFER_PADDING_SIZE);
		std::memcpy(OutPacket.data(), m_StreamBuffer.data(), FrameLen);
		std::memset(OutPacket.data() + FrameLen, 0, AV_INPUT_BUFFER_PADDING_SIZE);
		m_StreamBuffer.erase(m_StreamBuffer.begin(), m_StreamBuffer.begin() + FrameLen);
		return true;
	}

	return false;
}


bool AACDecoder_FFmpeg::DecodeStreamParsed(const uint8_t *pData, size_t *pDataSize, ReturnArg<DecodeFrameInfo> Info)
{
	if (m_pParser == nullptr) {
		*pDataSize = 0;
		Info->SampleCount = 0;
		return false;
	}

	// Drain any already-buffered decoded frame first
	::av_frame_unref(m_pFrame);
	int Ret = ::avcodec_receive_frame(m_pCodecCtx, m_pFrame);
	if (Ret == 0) {
		*pDataSize = 0;
		return ConvertDecodedFrame(m_pFrame, false, Info);
	}

	const size_t TotalIn = (pData != nullptr) ? *pDataSize : 0;
	size_t ConsumedTotal = 0;

	while (ConsumedTotal < TotalIn) {
		uint8_t *pOutBuf = nullptr;
		int OutSize = 0;
		const int Consumed = ::av_parser_parse2(
			m_pParser, m_pCodecCtx,
			&pOutBuf, &OutSize,
			pData + ConsumedTotal, static_cast<int>(TotalIn - ConsumedTotal),
			AV_NOPTS_VALUE, AV_NOPTS_VALUE, 0);
		if (Consumed < 0) {
			m_DecodeError = true;
			*pDataSize = TotalIn;
			Info->SampleCount = 0;
			return true;
		}
		ConsumedTotal += static_cast<size_t>(Consumed);

		if (OutSize <= 0 || pOutBuf == nullptr) {
			if (Consumed == 0)
				break;
			continue;
		}

		// Auto-switch between AC-3 and E-AC-3 based on syncframe bsid (bsid > 10 = E-AC-3)
		if ((m_CodecMode == CodecMode::AC3 || m_CodecMode == CodecMode::EAC3)
				&& OutSize >= 6 && pOutBuf[0] == 0x0B && pOutBuf[1] == 0x77) {
			const uint8_t Bsid = (pOutBuf[5] >> 3) & 0x1F;
			const int DesiredCodec = (Bsid > 10)
				? static_cast<int>(AV_CODEC_ID_EAC3)
				: static_cast<int>(AV_CODEC_ID_AC3);
			if (DesiredCodec != m_ActiveCodecID) {
				if (!OpenCodecForID(DesiredCodec, true))
					return false;
			}
		}

		// Auto-switch between MP1 / MP2 / MP3 based on MPEG audio frame header layer bits
		if (m_CodecMode == CodecMode::MPEGAudio
				&& OutSize >= 4 && pOutBuf[0] == 0xFF && (pOutBuf[1] & 0xE0) == 0xE0) {
			const uint8_t Layer = (pOutBuf[1] >> 1) & 0x03;
			int DesiredCodec = m_ActiveCodecID;
			if (Layer == 3)
				DesiredCodec = static_cast<int>(AV_CODEC_ID_MP1);
			else if (Layer == 2)
				DesiredCodec = static_cast<int>(AV_CODEC_ID_MP2);
			else if (Layer == 1)
				DesiredCodec = static_cast<int>(AV_CODEC_ID_MP3);
			if (DesiredCodec != m_ActiveCodecID) {
				if (!OpenCodecForID(DesiredCodec, true))
					return false;
			}
		}

		m_PacketBuffer.resize(static_cast<size_t>(OutSize) + AV_INPUT_BUFFER_PADDING_SIZE);
		std::memcpy(m_PacketBuffer.data(), pOutBuf, static_cast<size_t>(OutSize));
		std::memset(m_PacketBuffer.data() + OutSize, 0, AV_INPUT_BUFFER_PADDING_SIZE);

		::av_packet_unref(m_pPacket);
		m_pPacket->data = m_PacketBuffer.data();
		m_pPacket->size = OutSize;

		Ret = ::avcodec_send_packet(m_pCodecCtx, m_pPacket);
		if (Ret < 0 && Ret != AVERROR(EAGAIN)) {
			++m_SyncErrorCount;
			m_DecodeError = true;
			continue;
		}

		::av_frame_unref(m_pFrame);
		Ret = ::avcodec_receive_frame(m_pCodecCtx, m_pFrame);
		if (Ret == 0) {
			*pDataSize = ConsumedTotal;
			return ConvertDecodedFrame(m_pFrame, false, Info);
		}
		if (Ret != AVERROR(EAGAIN)) {
			++m_SyncErrorCount;
			m_DecodeError = true;
		}
	}

	*pDataSize = ConsumedTotal;
	Info->SampleCount = 0;
	return true;
}


bool AACDecoder_FFmpeg::DecodeStream(const uint8_t *pData, size_t *pDataSize, ReturnArg<DecodeFrameInfo> Info)
{
	if (!IsOpened() || pDataSize == nullptr)
		return false;

	if (m_CodecMode == CodecMode::AC3 || m_CodecMode == CodecMode::EAC3 || m_CodecMode == CodecMode::MPEGAudio) {
		return DecodeStreamParsed(pData, pDataSize, Info);
	}

	// Append incoming bytes to our framing buffer (bounded to avoid runaway memory on garbage)
	constexpr size_t kMaxStreamBuffer = 65536;
	const size_t InSize = (pData != nullptr) ? *pDataSize : 0;
	if (pData != nullptr && InSize > 0) {
		if (m_StreamBuffer.size() > kMaxStreamBuffer) {
			m_StreamBuffer.clear();
			m_DecodeError = true;
		}
		m_StreamBuffer.insert(m_StreamBuffer.end(), pData, pData + InSize);
	} else {
		*pDataSize = 0;
	}

	// Auto-detect ADTS vs LOAS/LATM on the accumulated buffer before first frame or after repeated sync errors.
	// Handles broadcasters (e.g. ISDB-Tb channels) that signal stream_type 0x0F in PMT while transmitting LOAS/LATM.
	if (m_StreamBuffer.size() >= 7 && (!m_HasDecodedFrame || m_SyncErrorCount >= 6)) {
		bool HasADTS = false;
		bool HasLOAS = false;
		DetectAACTransportFormat(m_StreamBuffer.data(), m_StreamBuffer.size(), &HasADTS, &HasLOAS);
		if (!HasADTS && !HasLOAS && pData != nullptr && InSize >= 7) {
			// Also inspect the PES-aligned incoming packet so 1-frame-per-PES streams are detected
			// even if residual bytes from a partial initial PES shifted offset i > 0 in m_StreamBuffer.
			DetectAACTransportFormat(pData, InSize, &HasADTS, &HasLOAS);
		}
		if (m_ActiveCodecID == static_cast<int>(AV_CODEC_ID_AAC_LATM) && HasADTS && !HasLOAS) {
			LIBISDB_TRACE(LIBISDB_STR("AACDecoder_FFmpeg::DecodeStream Auto-switching LOAS -> ADTS\n"));
			std::vector<uint8_t> Saved = std::move(m_StreamBuffer);
			if (!OpenCodecForID(static_cast<int>(AV_CODEC_ID_AAC), false))
				return false;
			m_StreamBuffer = std::move(Saved);
		} else if (m_ActiveCodecID == static_cast<int>(AV_CODEC_ID_AAC) && HasLOAS && !HasADTS) {
			LIBISDB_TRACE(LIBISDB_STR("AACDecoder_FFmpeg::DecodeStream Auto-switching ADTS -> LOAS\n"));
			std::vector<uint8_t> Saved = std::move(m_StreamBuffer);
			if (!OpenCodecForID(static_cast<int>(AV_CODEC_ID_AAC_LATM), false))
				return false;
			m_StreamBuffer = std::move(Saved);
		}
	}

	// Check if FFmpeg already has a queued frame waiting to be drained
	::av_frame_unref(m_pFrame);
	int Ret = ::avcodec_receive_frame(m_pCodecCtx, m_pFrame);
	if (Ret == 0) {
		const bool IsDualMono =
			(m_pFrame->ch_layout.nb_channels == 2)
			&& (m_pFrame->ch_layout.order == AV_CHANNEL_ORDER_UNSPEC);
		return ConvertDecodedFrame(m_pFrame, IsDualMono, Info);
	}

	// Feed complete LOAS/ADTS frames until one decodes or buffer runs dry
	for (int Retry = 0; Retry < 32; ++Retry) {
		if (!ExtractAACFrameFromBuffer(m_PacketBuffer)) {
			Info->SampleCount = 0;
			return true;
		}

		const int PayloadSize = static_cast<int>(m_PacketBuffer.size() - AV_INPUT_BUFFER_PADDING_SIZE);
		uint8_t AdtsChannelConfig = 0xFF;
		if (m_ActiveCodecID == static_cast<int>(AV_CODEC_ID_AAC) && PayloadSize >= 7) {
			AdtsChannelConfig = static_cast<uint8_t>(
				((m_PacketBuffer[2] & 0x01) << 2) | ((m_PacketBuffer[3] & 0xC0) >> 6));
		}

		::av_packet_unref(m_pPacket);
		m_pPacket->data = m_PacketBuffer.data();
		m_pPacket->size = PayloadSize;

		Ret = ::avcodec_send_packet(m_pCodecCtx, m_pPacket);
		if (Ret < 0 && Ret != AVERROR(EAGAIN)) {
			++m_SyncErrorCount;
			m_DecodeError = true;
			continue;
		}

		::av_frame_unref(m_pFrame);
		Ret = ::avcodec_receive_frame(m_pCodecCtx, m_pFrame);
		if (Ret == 0) {
			const bool IsDualMono =
				(m_pFrame->ch_layout.nb_channels == 2)
				&& ((m_ActiveCodecID == static_cast<int>(AV_CODEC_ID_AAC) && AdtsChannelConfig == 0)
					|| (m_pFrame->ch_layout.order == AV_CHANNEL_ORDER_UNSPEC));
			return ConvertDecodedFrame(m_pFrame, IsDualMono, Info);
		}
		if (Ret != AVERROR(EAGAIN)) {
			++m_SyncErrorCount;
			m_DecodeError = true;
		}
	}

	Info->SampleCount = 0;
	return true;
}


#endif // LIBISDB_HAS_FFMPEG


} // namespace LibISDB::DirectShow
