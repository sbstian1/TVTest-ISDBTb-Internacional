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
 @file   TSSourceStream.hpp
 @brief  TS ソースストリーム
 @author DBCTRADO
*/


#ifndef LIBISDB_TS_SOURCE_STREAM_H
#define LIBISDB_TS_SOURCE_STREAM_H


#include "RingBuffer.hpp"
#include "../../../../Base/DataBuffer.hpp"
#include "../../../../Utilities/Lock.hpp"
#include <atomic>
#include <array>
#include <vector>


namespace LibISDB
{
	class TSPacket;
}


namespace LibISDB::DirectShow
{

	/** TS サイドバンドパケットコールバック */
	class TSSidebandPacketCallback
	{
	public:
		virtual ~TSSidebandPacketCallback() = default;
		virtual void OnSidebandTSPacket(const uint8_t *pPacketData) = 0;
	};

	/** TS ソースストリームクラス */
	class TSSourceStream
	{
	public:
		static constexpr size_t DEFAULT_QUEUE_SIZE = 0x10000;
		static constexpr size_t DEFAULT_POOL_SIZE  = 0x4000;

		TSSourceStream();

		bool Initialize();
		bool InputData(DataBuffer *pData);
		size_t GetData(uint8_t *pData, size_t Size);
		void Reset();
		bool IsDataAvailable();
		bool IsBufferFull();
		bool IsBufferActuallyFull();
		int GetFillPercentage();
		bool SetQueueSize(size_t Size);
		size_t GetQueueSize() const noexcept { return m_QueueSize.load(std::memory_order_acquire); }
		bool SetPoolSize(size_t Size);
		size_t GetPoolSize() const noexcept { return m_PoolSize.load(std::memory_order_acquire); }
		bool EnableSync(bool Enable, bool OneSeg = false);
		bool IsSyncEnabled() const noexcept { return m_EnableSync.load(std::memory_order_acquire); }
		bool IsSyncFor1Seg() const noexcept { return m_SyncFor1Seg.load(std::memory_order_acquire); }
		void SetVideoPID(uint16_t PID);
		void SetAudioDescriptionPID(uint16_t PID);
		void SetAudioPID(uint16_t PID);
		void SetPCRPID(uint16_t PID);
		void SetServiceInfo(uint16_t ServiceID, uint16_t PMTPID);
		void MapAudioPID(uint16_t AudioPID, uint16_t MapPID);
		long long GetPTSDuration() const noexcept { return m_PTSDuration.load(std::memory_order_acquire); }
		bool ConsumeDiscontinuity() noexcept { return m_Discontinuity.exchange(false, std::memory_order_acq_rel); }

	private:
		struct PacketPTSData {
			uint8_t Data[TS_PACKET_SIZE];
			long long PTS;
		};

		void ResetSync();
		void ResetPCRFallback();
		void AddData(const uint8_t *pData);
		void AddData(const DataBuffer *pData) { AddData(pData->GetData()); }
		void AddPacket(const PacketPTSData *pPacket) { AddData(pPacket->Data); }
		void AddPoolPacket();
		void AddPoolPackets();
		bool ResizeQueue(size_t QueueSize, size_t PoolSize);
		const uint8_t * RemapAudioPID(const uint8_t *pData);
		const uint8_t * PatchSinglePacketPMTPCRPID(const TSPacket *pPacket, const uint8_t *pData, bool *pIsMultiPacket);
		void ProcessMultiPacketPMT(const TSPacket *pPacket, const uint8_t *pData);
		void FlushMultiPacketPMT();
		uint16_t GetEffectiveOverridePCRPID() const noexcept;
		void BumpPMTVersionOffset() noexcept;

		MutexLock m_Lock;
		/** 音声 PID を付け替えたパケットのコピー (m_Lock 下で使用) */
		uint8_t m_RemapPacket[TS_PACKET_SIZE];
		ChunkedRingBuffer<uint8_t, TS_PACKET_SIZE, 1024> m_PacketQueue;
		RingBuffer<PacketPTSData> m_PacketPool;

		std::atomic<size_t> m_QueueSize;
		std::atomic<size_t> m_PoolSize;
		std::atomic<bool> m_EnableSync;
		std::atomic<bool> m_SyncFor1Seg;
		long long m_VideoPTS;
		long long m_VideoPTSPrev;
		long long m_AudioPTS;
		long long m_AudioPTSPrev;
		std::atomic<long long> m_PTSDuration;
		std::atomic<bool> m_Discontinuity{false};
		uint16_t m_VideoPID;
		uint16_t m_ADPID;
		uint16_t m_AudioPID;
		uint16_t m_MapAudioPID;
		uint16_t m_PCRPID;
		uint16_t m_ServiceID;
		uint16_t m_PMTPID;
		bool m_DeclaredPCRSeen;
		int m_VideoPCRCount;
		int m_AudioPCRCount;
		uint16_t m_OverridePCRPID;
		uint8_t m_PMTVersionBump;
		struct BufferedPMTPacket {
			std::array<uint8_t, TS_PACKET_SIZE> Data;
			uint8_t PayloadOffset;
			uint8_t CopyOffset;
			uint8_t CopyLen;
		};
		std::vector<BufferedPMTPacket> m_PMTPacketBuf;
		std::vector<uint8_t> m_PMTSectionBuf;
		size_t m_PMTSectionTargetSize;
	};

} // namespace LibISDB::DirectShow


#endif // ifndef LIBISDB_TS_SOURCE_STREAM_H
