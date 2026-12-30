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
 @file   AACDecoder_FFmpeg.hpp
 @brief  Multi-codec broadcast audio decoder (FFmpeg libavcodec static)
         Supports AAC-ADTS, AAC-LATM/LOAS, AC-3, E-AC-3, and MPEG-1/2 Audio (MP1/MP2/MP3)
*/


#ifndef LIBISDB_AAC_DECODER_FFMPEG_H
#define LIBISDB_AAC_DECODER_FFMPEG_H


#ifdef LIBISDB_HAS_FFMPEG


#include "AACDecoder.hpp"
#include <vector>


struct AVCodecContext;
struct AVCodecParserContext;
struct AVFrame;
struct AVPacket;


namespace LibISDB::DirectShow
{

	/** Broadcast audio decoder using statically linked FFmpeg libavcodec */
	class AACDecoder_FFmpeg
		: public AACDecoder
	{
	public:
		enum class CodecMode {
			AAC,
			AAC_LATM,
			AC3,
			EAC3,
			MPEGAudio,
		};

		AACDecoder_FFmpeg() noexcept;
		~AACDecoder_FFmpeg();

	// AudioDecoder
		bool Open() override;
		void Close() override;
		bool IsOpened() const override;
		bool Reset() override;

		bool GetChannelMap(int Channels, int *pMap) const override;
		bool GetDownmixInfo(ReturnArg<DownmixInfo> Info) const override;
		bool IsSPDIFSupported() const override { return false; }

	// AACDecoder_FFmpeg
		void SetCodecMode(CodecMode Mode) noexcept;
		CodecMode GetCodecMode() const noexcept { return m_CodecMode; }

		static bool IsAvailable() noexcept { return true; }
		static void GetVersion(std::string *pVersion);

	private:
		bool OpenDecoder() override;
		void CloseDecoder() override;
		bool DecodeFrame(const ADTSFrame *pFrame, ReturnArg<DecodeFrameInfo> Info) override;
		bool DecodeStream(const uint8_t *pData, size_t *pDataSize, ReturnArg<DecodeFrameInfo> Info) override;
		bool UseStreamDecode() const noexcept override { return true; }

		bool OpenCodecForID(int CodecID, bool KeepParser = false);
		bool ExtractAACFrameFromBuffer(std::vector<uint8_t> &OutPacket);
		bool DecodeStreamParsed(const uint8_t *pData, size_t *pDataSize, ReturnArg<DecodeFrameInfo> Info);
		bool ConvertDecodedFrame(const AVFrame *pFrame, bool IsDualMono, ReturnArg<DecodeFrameInfo> Info);

		CodecMode m_CodecMode = CodecMode::AAC;
		AVCodecContext *m_pCodecCtx = nullptr;
		AVCodecParserContext *m_pParser = nullptr;
		AVFrame *m_pFrame = nullptr;
		AVPacket *m_pPacket = nullptr;
		int m_ActiveCodecID = 0;
		uint8_t m_LastChannelConfig = 0xFF;
		bool m_HasDecodedFrame = false;
		int m_SyncErrorCount = 0;

		std::vector<uint8_t> m_StreamBuffer;
		std::vector<uint8_t> m_PacketBuffer;
		std::vector<int16_t> m_PCMBuffer;
	};

} // namespace LibISDB::DirectShow


#endif // LIBISDB_HAS_FFMPEG


#endif // ifndef LIBISDB_AAC_DECODER_FFMPEG_H
