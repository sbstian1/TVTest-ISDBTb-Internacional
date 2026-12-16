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
 @file   AACDecoder_FDK.hpp
 @brief  AAC デコーダ (FDK AAC)
 @author DBCTRADO
*/


#ifndef LIBISDB_AAC_DECODER_FDK_H
#define LIBISDB_AAC_DECODER_FDK_H


#ifdef LIBISDB_HAS_FDK_AAC


#include "AACDecoder.hpp"
#include "../../../../MediaParsers/ADTSParser.hpp"
#include <vector>


typedef struct AAC_DECODER_INSTANCE *HANDLE_AACDECODER;


namespace LibISDB::DirectShow
{

	/** AAC デコーダクラス (FDK AAC) */
	class AACDecoder_FDK
		: public AACDecoder
	{
	public:
		AACDecoder_FDK() noexcept;
		~AACDecoder_FDK();

	// AudioDecoder
		bool Open() override;
		void Close() override;
		bool IsOpened() const override;

		bool GetChannelMap(int Channels, int *pMap) const override;
		bool GetDownmixInfo(ReturnArg<DownmixInfo> Info) const override;
		void SetDownmixToStereo(bool Downmix) override;
		bool IsSPDIFSupported() const override { return !UseStreamDecode() && AACDecoder::IsSPDIFSupported(); }

	// AACDecoder_FDK
		static void GetVersion(std::string *pVersion);
		/**
		 @brief  3〜5ch の出力を GetChannelMap(6) の 6ch 配置に並べ替える

		 @param[in] pTypes   各チャンネルの種類 (FDK の AUDIO_CHANNEL_TYPE の値)
		 @param[in] pIndices 同じ種類のチャンネルの中での番号 (CStreamInfo::pChannelIndices)
		 @return 並べ替えられない構成なら false
		*/
		static bool ExpandTo6Channels(
			const int16_t *pSrc, int Channels, const int *pTypes, const uint8_t *pIndices,
			size_t Samples, int16_t *pDst);

	private:
		bool OpenDecoder() override;
		void CloseDecoder() override;
		bool DecodeFrame(const ADTSFrame *pFrame, ReturnArg<DecodeFrameInfo> Info) override;
		bool DecodeStream(const uint8_t *pData, size_t *pDataSize, ReturnArg<DecodeFrameInfo> Info) override;
		bool UseStreamDecode() const noexcept override { return true; }
		bool m_HasDecodedFrame = false;
		int m_SyncErrorCount = 0;

		HANDLE_AACDECODER m_hDecoder;
		uint8_t m_LastChannelConfig;
		bool m_DownmixToStereo = false;
		DataBuffer m_PCMBuffer;
		/** 3〜5ch の出力を 6ch に並べ替えたバッファ */
		std::vector<int16_t> m_ExpandBuffer;
	};

} // namespace LibISDB::DirectShow


#endif // LIBISDB_HAS_FDK_AAC


#endif // ifndef LIBISDB_AAC_DECODER_FDK_H
