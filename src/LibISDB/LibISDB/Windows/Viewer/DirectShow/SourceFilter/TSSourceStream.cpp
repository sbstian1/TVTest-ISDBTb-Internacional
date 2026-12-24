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
 @file   TSSourceStream.cpp
 @brief  TS ソースストリーム
 @author DBCTRADO
*/


#include "../../../../LibISDBPrivate.hpp"
#include "TSSourceStream.hpp"
#include "../../../../TS/TSPacket.hpp"
#include "../../../../Utilities/CRC.hpp"
#include "../../../../Base/DebugDef.hpp"


namespace LibISDB::DirectShow
{

namespace
{


constexpr long long PTS_CLOCK = 90000LL; // 90kHz

constexpr long long ERR_PTS_DIFF    = PTS_CLOCK * 5;
constexpr long long MAX_AUDIO_DELAY = PTS_CLOCK;
constexpr long long MIN_AUDIO_DELAY = PTS_CLOCK / 5;
constexpr int FALLBACK_PCR_THRESHOLD = 3;




inline long long DiffPTS33(long long a, long long b) noexcept
{
	return static_cast<long long>(static_cast<uint64_t>(a - b) << 31) >> 31;
}


inline long long GetPTS(const uint8_t *p)
{
	return (static_cast<long long>(
	           (static_cast<unsigned long>(p[0] & 0x0E) << 14) |
	           (static_cast<unsigned long>(p[1]) << 7) |
	           (static_cast<unsigned long>(p[2]) >> 1)) << 15) |
	        static_cast<long long>(
	           (static_cast<unsigned long>(p[3]) << 7) |
	           (static_cast<unsigned long>(p[4]) >> 1));
}


inline long long GetPacketPTS(const TSPacket *pPacket)
{
	if (pPacket->GetPayloadSize() >= 14) {
		const uint8_t *pData = pPacket->GetPayloadData();
		if (pData != nullptr) {
			if ((pData[0] == 0) && (pData[1] == 0) && (pData[2] == 1)) { // PES
				if ((pData[7] & 0x80) != 0) { // pts_flag
					return GetPTS(&pData[9]);
				}
			}
		}
	}

	return -1;
}


} // namespace




TSSourceStream::TSSourceStream()
	: m_QueueSize(DEFAULT_QUEUE_SIZE)
	, m_PoolSize(DEFAULT_POOL_SIZE)
	, m_EnableSync(false)
	, m_SyncFor1Seg(false)
	, m_VideoPID(PID_INVALID)
	, m_AudioPID(PID_INVALID)
	, m_ADPID(PID_INVALID)
	, m_MapAudioPID(PID_INVALID)
	, m_PCRPID(PID_INVALID)
	, m_ServiceID(SERVICE_ID_INVALID)
	, m_PMTPID(PID_INVALID)
	, m_DeclaredPCRSeen(false)
	, m_VideoPCRCount(0)
	, m_AudioPCRCount(0)
	, m_OverridePCRPID(PID_INVALID)
	, m_PMTVersionBump(0)
	, m_PMTSectionTargetSize(0)
{
	Reset();
}


bool TSSourceStream::Initialize()
{
	Reset();

	const size_t QueueSize = m_QueueSize.load(std::memory_order_relaxed);
	const size_t PoolSize = m_PoolSize.load(std::memory_order_relaxed);
	const bool EnableSync = m_EnableSync.load(std::memory_order_relaxed);

	if (!ResizeQueue(QueueSize, EnableSync ? PoolSize : 0))
		return false;

	if (EnableSync) {
		if (!m_PacketPool.Allocate(PoolSize))
			return false;
	}

	return true;
}


bool TSSourceStream::InputData(DataBuffer *pData)
{
	BlockLock Lock(m_Lock);

	const TSPacket *pPacket = static_cast<const TSPacket *>(pData);
	const uint16_t PID = pPacket->GetPID();
	const uint8_t *pBytes = pData->GetData();

	// Detect non-compliant muxers whose PMT declares a PCR_PID carrying no PCRs
	// while actual PCRs are transported on the active service's audio or video PID.
	if (!pPacket->GetTransportErrorIndicator()
			&& pPacket->HaveAdaptationField()
			&& pPacket->GetPCRFlag()
			&& pPacket->GetOptionSize() >= 6) {
		if (PID == m_PCRPID) {
			if (!m_DeclaredPCRSeen) {
				FlushMultiPacketPMT();
				m_DeclaredPCRSeen = true;
				m_OverridePCRPID = PID_INVALID;
				m_VideoPCRCount = 0;
				m_AudioPCRCount = 0;
			}
		} else if (!m_DeclaredPCRSeen) {
			int *pCounter = nullptr;
			if (PID == m_VideoPID)
				pCounter = &m_VideoPCRCount;
			else if (PID == m_AudioPID)
				pCounter = &m_AudioPCRCount;

			if (pCounter != nullptr) {
				if (*pCounter < FALLBACK_PCR_THRESHOLD)
					++(*pCounter);
				if (*pCounter >= FALLBACK_PCR_THRESHOLD && m_OverridePCRPID == PID_INVALID) {
					m_OverridePCRPID = PID;
					BumpPMTVersionOffset();
					LIBISDB_TRACE(
						LIBISDB_STR("TSSourceStream::InputData() : Declared PCR PID {:04X} has no PCR; overriding PMT {:04X} PCR_PID -> {:04X} (ver+{})\n"),
						m_PCRPID, m_PMTPID, m_OverridePCRPID, m_PMTVersionBump);
				}
			}
		}
	}

	if (PID != m_VideoPID && PID != m_AudioPID) {
		if (PID == m_ADPID && m_ADPID != PID_INVALID) {
			// Keep receiver-mixed Audio Description aligned with the main audio sync pool
			if (m_EnableSync.load(std::memory_order_relaxed)
					&& !m_SyncFor1Seg.load(std::memory_order_relaxed)
					&& m_PacketPool.GetCapacity() > 0
					&& m_AudioPTS >= 0) {
				long long ADPTS = m_AudioPTS;
				if (pPacket->GetPayloadUnitStartIndicator()) {
					const long long ParsedPTS = GetPacketPTS(pPacket);
					if (ParsedPTS >= 0)
						ADPTS = ParsedPTS;
				}
				if (m_PacketPool.IsFull())
					AddPoolPacket();
				PacketPTSData *pPacketData = m_PacketPool.Push();
				std::memcpy(pPacketData->Data, pBytes, TS_PACKET_SIZE);
				pPacketData->PTS = ADPTS;
			} else {
				AddData(pBytes);
			}
			return true;
		}
		if (PID != m_MapAudioPID) {
			if (PID == m_PMTPID && m_PMTPID != PID_INVALID && m_OverridePCRPID != PID_INVALID) {
				if (!m_PMTPacketBuf.empty()) {
					ProcessMultiPacketPMT(pPacket, pBytes);
					return true;
				}
				bool IsMultiPacket = false;
				pBytes = PatchSinglePacketPMTPCRPID(pPacket, pBytes, &IsMultiPacket);
				if (IsMultiPacket) {
					ProcessMultiPacketPMT(pPacket, pBytes);
					return true;
				}
			}
			AddData(pBytes);
		}
		return true;
	}

	const bool bVideoPacket = (PID == m_VideoPID);

	if (!bVideoPacket && m_MapAudioPID != PID_INVALID) {
		pBytes = RemapAudioPID(pBytes);
	}

	if (pPacket->GetPayloadUnitStartIndicator()) {
		const long long PTS = GetPacketPTS(pPacket);
		if (PTS >= 0) {
			if (bVideoPacket) {
				m_VideoPTSPrev = m_VideoPTS;
				m_VideoPTS = PTS;
			} else {
				if (m_AudioPTS >= 0) {
					const long long Diff = DiffPTS33(PTS, m_AudioPTS);
					if (Diff > 0 && Diff < ERR_PTS_DIFF)
						m_PTSDuration.fetch_add(Diff, std::memory_order_relaxed);
				}
				m_AudioPTSPrev = m_AudioPTS;
				m_AudioPTS = PTS;
			}
		}
	}

	if (!m_EnableSync.load(std::memory_order_relaxed) || m_PacketPool.GetCapacity() == 0) {
		AddData(pBytes);
		return true;
	}

	if (m_SyncFor1Seg.load(std::memory_order_relaxed)) {
		long long AudioPTS = m_AudioPTS;
		if (m_AudioPTSPrev >= 0 && AudioPTS >= 0) {
			const long long Diff = DiffPTS33(AudioPTS, m_AudioPTSPrev);
			if (Diff < 0 || Diff >= ERR_PTS_DIFF) {
				LIBISDB_TRACE(
					LIBISDB_STR("Reset Audio PTS : Diff={} Cur={:X} Prev={:X}\n"),
					Diff, m_AudioPTS, m_AudioPTSPrev);
				m_PacketPool.Clear();
				m_Discontinuity.store(true, std::memory_order_release);
				ResetSync();
				AudioPTS = -1;
			}
		}

		if (bVideoPacket && m_VideoPTS >= 0) {
			if (m_PacketPool.IsFull())
				AddPoolPacket();
			PacketPTSData *pPacketData = m_PacketPool.Push();
			std::memcpy(pPacketData->Data, pBytes, TS_PACKET_SIZE);
			pPacketData->PTS = m_VideoPTS;
		} else {
			AddData(pBytes);
		}

		while (!m_PacketPool.IsEmpty() && !m_PacketQueue.IsFull()) {
			PacketPTSData *pPacketData = m_PacketPool.Front();
			if (AudioPTS < 0) {
				AddPacket(pPacketData);
				m_PacketPool.Pop();
			} else {
				const long long Lead = DiffPTS33(pPacketData->PTS, AudioPTS);
				if (Lead <= MAX_AUDIO_DELAY || Lead >= ERR_PTS_DIFF) {
					AddPacket(pPacketData);
					m_PacketPool.Pop();
				} else {
					break;
				}
			}
		}
	} else {
		long long VideoPTS = m_VideoPTS;
		if (m_VideoPTSPrev >= 0 && VideoPTS >= 0) {
			const long long Diff = DiffPTS33(VideoPTS, m_VideoPTSPrev);
			if (std::llabs(Diff) >= ERR_PTS_DIFF) {
				LIBISDB_TRACE(
					LIBISDB_STR("Reset Video PTS : Diff={} Cur={:X} Prev={:X}\n"),
					Diff, m_VideoPTS, m_VideoPTSPrev);
				m_PacketPool.Clear();
				m_Discontinuity.store(true, std::memory_order_release);
				ResetSync();
				VideoPTS = -1;
			}
		}

		if (!bVideoPacket && m_AudioPTS >= 0) {
			if (m_PacketPool.IsFull())
				AddPoolPacket();
			PacketPTSData *pPacketData = m_PacketPool.Push();
			std::memcpy(pPacketData->Data, pBytes, TS_PACKET_SIZE);
			pPacketData->PTS = m_AudioPTS;
		} else {
			AddData(pBytes);
		}

		while (!m_PacketPool.IsEmpty() && !m_PacketQueue.IsFull()) {
			PacketPTSData *pPacketData = m_PacketPool.Front();
			if (VideoPTS < 0) {
				AddPacket(pPacketData);
				m_PacketPool.Pop();
			} else {
				const long long Lag = DiffPTS33(VideoPTS, pPacketData->PTS);
				if (Lag >= MIN_AUDIO_DELAY || Lag <= -ERR_PTS_DIFF) {
					AddPacket(pPacketData);
					m_PacketPool.Pop();
				} else {
					break;
				}
			}
		}
	}

	return true;
}


void TSSourceStream::AddData(const uint8_t *pData)
{
	if (m_PacketQueue.IsFull()) {
		m_PacketQueue.Pop(std::max<size_t>(m_QueueSize / 16, 1));
		m_Discontinuity.store(true, std::memory_order_release);
	}
	m_PacketQueue.Write(pData);
}


const uint8_t * TSSourceStream::RemapAudioPID(const uint8_t *pData)
{
	std::memcpy(m_RemapPacket, pData, TS_PACKET_SIZE);
	m_RemapPacket[1] = static_cast<uint8_t>((m_RemapPacket[1] & 0xE0) | ((m_MapAudioPID >> 8) & 0x1F));
	m_RemapPacket[2] = static_cast<uint8_t>(m_MapAudioPID & 0xFF);
	return m_RemapPacket;
}


uint16_t TSSourceStream::GetEffectiveOverridePCRPID() const noexcept
{
	if (m_OverridePCRPID == PID_INVALID)
		return PID_INVALID;
	const uint16_t Effective =
		(m_OverridePCRPID == m_AudioPID && m_MapAudioPID != PID_INVALID)
			? m_MapAudioPID
			: m_OverridePCRPID;
	return (Effective < 0x1FFF_u16) ? Effective : PID_INVALID;
}


void TSSourceStream::BumpPMTVersionOffset() noexcept
{
	m_PMTVersionBump = static_cast<uint8_t>((m_PMTVersionBump % 31) + 1);
}


const uint8_t * TSSourceStream::PatchSinglePacketPMTPCRPID(
	const TSPacket *pPacket, const uint8_t *pData, bool *pIsMultiPacket)
{
	*pIsMultiPacket = false;

	if (pPacket->GetTransportErrorIndicator()
			|| !pPacket->HavePayload()
			|| !pPacket->GetPayloadUnitStartIndicator())
		return pData;

	const uint16_t EffectivePCRPID = GetEffectiveOverridePCRPID();
	if (EffectivePCRPID == PID_INVALID)
		return pData;

	const uint8_t *pPayload = pPacket->GetPayloadData();
	const uint8_t PayloadSize = pPacket->GetPayloadSize();
	if (pPayload == nullptr || PayloadSize < 2)
		return pData;

	const size_t PayloadOffset = static_cast<size_t>(pPayload - pData);
	if (PayloadOffset >= TS_PACKET_SIZE)
		return pData;

	const size_t PointerField = pPayload[0];
	size_t SectionOffset = PayloadOffset + 1 + PointerField;
	bool Patched = false;
	const uint8_t *pOut = pData;

	// Scan all complete PMT sections in this TS packet (supports up to 4+ shared PMT sections/packet)
	while (SectionOffset < TS_PACKET_SIZE && pOut[SectionOffset] != 0xFF_u8) {
		if (SectionOffset + 3 > TS_PACKET_SIZE)
			break;

		const uint8_t TableID = pOut[SectionOffset];
		const bool SyntaxIndicator = (pOut[SectionOffset + 1] & 0x80_u8) != 0;
		const size_t SectionLength =
			(static_cast<size_t>(pOut[SectionOffset + 1] & 0x0F_u8) << 8) | pOut[SectionOffset + 2];

		if (TableID != 0x02_u8 || !SyntaxIndicator)
			break;

		if (SectionLength < 13 || SectionLength > 1021)
			break;

		const size_t TotalSectionSize = 3 + SectionLength;
		if (SectionOffset + TotalSectionSize > TS_PACKET_SIZE) {
			// Multi-packet PMT (>183 bytes): delegate to multi-packet assembler if this is our service
			if (!Patched && SectionOffset + 10 <= TS_PACKET_SIZE && (pOut[SectionOffset + 5] & 0x01_u8) != 0) {
				const uint16_t ProgramNumber =
					(static_cast<uint16_t>(pOut[SectionOffset + 3]) << 8) | pOut[SectionOffset + 4];
				const uint16_t CurPCRPID =
					(static_cast<uint16_t>(pOut[SectionOffset + 8] & 0x1F_u8) << 8) | pOut[SectionOffset + 9];
				if ((m_ServiceID == SERVICE_ID_INVALID || ProgramNumber == m_ServiceID)
						&& CurPCRPID != EffectivePCRPID) {
					*pIsMultiPacket = true;
				}
			}
			break;
		}

		if ((pOut[SectionOffset + 5] & 0x01_u8) != 0) {
			const uint16_t ProgramNumber =
				(static_cast<uint16_t>(pOut[SectionOffset + 3]) << 8) | pOut[SectionOffset + 4];
			if (m_ServiceID == SERVICE_ID_INVALID || ProgramNumber == m_ServiceID) {
				const uint16_t CurPCRPID =
					(static_cast<uint16_t>(pOut[SectionOffset + 8] & 0x1F_u8) << 8) | pOut[SectionOffset + 9];
				// Verify original CRC32 before re-signing so OTA bit errors are never masked
				if (CurPCRPID != EffectivePCRPID
						&& CRC32MPEG2::Calc(&pOut[SectionOffset], TotalSectionSize) == 0) {
					if (!Patched) {
						std::memcpy(m_RemapPacket, pData, TS_PACKET_SIZE);
						pOut = m_RemapPacket;
						Patched = true;
					}

					const uint8_t VersionBump = (m_PMTVersionBump != 0) ? m_PMTVersionBump : 1;
					const uint8_t NewVersion =
						static_cast<uint8_t>(((m_RemapPacket[SectionOffset + 5] >> 1) + VersionBump) & 0x1F);
					m_RemapPacket[SectionOffset + 5] =
						static_cast<uint8_t>((m_RemapPacket[SectionOffset + 5] & 0xC1) | (NewVersion << 1));

					m_RemapPacket[SectionOffset + 8] =
						static_cast<uint8_t>((m_RemapPacket[SectionOffset + 8] & 0xE0) | ((EffectivePCRPID >> 8) & 0x1F));
					m_RemapPacket[SectionOffset + 9] = static_cast<uint8_t>(EffectivePCRPID & 0xFF);

					const size_t CRCDataLen = TotalSectionSize - 4;
					const uint32_t CRC = CRC32MPEG2::Calc(&m_RemapPacket[SectionOffset], CRCDataLen);
					const size_t CRCOffset = SectionOffset + CRCDataLen;
					m_RemapPacket[CRCOffset + 0] = static_cast<uint8_t>(CRC >> 24);
					m_RemapPacket[CRCOffset + 1] = static_cast<uint8_t>(CRC >> 16);
					m_RemapPacket[CRCOffset + 2] = static_cast<uint8_t>(CRC >> 8);
					m_RemapPacket[CRCOffset + 3] = static_cast<uint8_t>(CRC);
				}
			}
		}

		SectionOffset += TotalSectionSize;
	}

	return pOut;
}


void TSSourceStream::FlushMultiPacketPMT()
{
	for (const auto &Pkt : m_PMTPacketBuf) {
		AddData(Pkt.Data.data());
	}
	m_PMTPacketBuf.clear();
	m_PMTSectionBuf.clear();
	m_PMTSectionTargetSize = 0;
}


void TSSourceStream::ProcessMultiPacketPMT(const TSPacket *pPacket, const uint8_t *pData)
{
	if (pPacket->GetTransportErrorIndicator() || !pPacket->HavePayload()) {
		FlushMultiPacketPMT();
		AddData(pData);
		return;
	}

	const uint8_t *pPayload = pPacket->GetPayloadData();
	const uint8_t PayloadSize = pPacket->GetPayloadSize();
	if (pPayload == nullptr || PayloadSize == 0) {
		FlushMultiPacketPMT();
		AddData(pData);
		return;
	}
	const size_t PayloadOffset = static_cast<size_t>(pPayload - pData);

	if (m_PMTPacketBuf.empty()) {
		// Starting a new multi-packet PMT section
		if (!pPacket->GetPayloadUnitStartIndicator() || PayloadSize < 2) {
			AddData(pData);
			return;
		}
		const size_t SectionOffset = PayloadOffset + 1 + pPayload[0];
		if (SectionOffset + 10 > TS_PACKET_SIZE) {
			AddData(pData);
			return;
		}
		const size_t SectionLength =
			(static_cast<size_t>(pData[SectionOffset + 1] & 0x0F_u8) << 8) | pData[SectionOffset + 2];
		const size_t TotalSectionSize = 3 + SectionLength;
		if (SectionLength < 13 || SectionLength > 1021 || SectionOffset + TotalSectionSize <= TS_PACKET_SIZE) {
			AddData(pData);
			return;
		}

		const size_t CopyLen = TS_PACKET_SIZE - SectionOffset;
		BufferedPMTPacket Pkt{};
		std::memcpy(Pkt.Data.data(), pData, TS_PACKET_SIZE);
		Pkt.PayloadOffset = static_cast<uint8_t>(PayloadOffset);
		Pkt.CopyOffset = static_cast<uint8_t>(SectionOffset);
		Pkt.CopyLen = static_cast<uint8_t>(CopyLen);
		m_PMTPacketBuf.push_back(Pkt);
		m_PMTSectionBuf.assign(&pData[SectionOffset], &pData[SectionOffset] + CopyLen);
		m_PMTSectionTargetSize = TotalSectionSize;
		return;
	}

	// Continuing an in-progress multi-packet PMT section
	size_t CopyOffset = PayloadOffset;
	size_t Avail = PayloadSize;
	if (pPacket->GetPayloadUnitStartIndicator()) {
		// Pointer field tells how many bytes belong to the previous section before a new section starts
		const size_t PointerField = pPayload[0];
		CopyOffset = PayloadOffset + 1;
		Avail = std::min<size_t>(PointerField, PayloadSize - 1);
	}

	const size_t Remaining = (m_PMTSectionTargetSize > m_PMTSectionBuf.size())
		? (m_PMTSectionTargetSize - m_PMTSectionBuf.size()) : 0;
	const size_t CopyLen = std::min(Avail, Remaining);

	if (CopyLen == 0 || m_PMTPacketBuf.size() >= 16) {
		FlushMultiPacketPMT();
		AddData(pData);
		return;
	}

	BufferedPMTPacket Pkt{};
	std::memcpy(Pkt.Data.data(), pData, TS_PACKET_SIZE);
	Pkt.PayloadOffset = static_cast<uint8_t>(PayloadOffset);
	Pkt.CopyOffset = static_cast<uint8_t>(CopyOffset);
	Pkt.CopyLen = static_cast<uint8_t>(CopyLen);
	m_PMTPacketBuf.push_back(Pkt);
	m_PMTSectionBuf.insert(m_PMTSectionBuf.end(), &pData[CopyOffset], &pData[CopyOffset] + CopyLen);

	if (m_PMTSectionBuf.size() < m_PMTSectionTargetSize) {
		if (pPacket->GetPayloadUnitStartIndicator()) {
			// A new section started before this one completed -> malformed/packet drop; flush unmodified
			FlushMultiPacketPMT();
		}
		return;
	}

	// Complete multi-packet PMT section assembled: verify original CRC32 before patching
	const uint16_t EffectivePCRPID = GetEffectiveOverridePCRPID();
	if (EffectivePCRPID != PID_INVALID
			&& m_PMTSectionBuf.size() == m_PMTSectionTargetSize
			&& CRC32MPEG2::Calc(m_PMTSectionBuf.data(), m_PMTSectionTargetSize) == 0) {
		const uint8_t VersionBump = (m_PMTVersionBump != 0) ? m_PMTVersionBump : 1;
		const uint8_t NewVersion = static_cast<uint8_t>(((m_PMTSectionBuf[5] >> 1) + VersionBump) & 0x1F);
		m_PMTSectionBuf[5] = static_cast<uint8_t>((m_PMTSectionBuf[5] & 0xC1) | (NewVersion << 1));
		m_PMTSectionBuf[8] = static_cast<uint8_t>((m_PMTSectionBuf[8] & 0xE0) | ((EffectivePCRPID >> 8) & 0x1F));
		m_PMTSectionBuf[9] = static_cast<uint8_t>(EffectivePCRPID & 0xFF);

		const size_t CRCDataLen = m_PMTSectionTargetSize - 4;
		const uint32_t CRC = CRC32MPEG2::Calc(m_PMTSectionBuf.data(), CRCDataLen);
		m_PMTSectionBuf[CRCDataLen + 0] = static_cast<uint8_t>(CRC >> 24);
		m_PMTSectionBuf[CRCDataLen + 1] = static_cast<uint8_t>(CRC >> 16);
		m_PMTSectionBuf[CRCDataLen + 2] = static_cast<uint8_t>(CRC >> 8);
		m_PMTSectionBuf[CRCDataLen + 3] = static_cast<uint8_t>(CRC);

		// Write patched section bytes back into the buffered TS packets
		size_t SrcPos = 0;
		for (auto &BufPkt : m_PMTPacketBuf) {
			std::memcpy(&BufPkt.Data[BufPkt.CopyOffset], &m_PMTSectionBuf[SrcPos], BufPkt.CopyLen);
			SrcPos += BufPkt.CopyLen;
		}
	}

	FlushMultiPacketPMT();
}


void TSSourceStream::AddPoolPacket()
{
	if (!m_PacketPool.IsEmpty()) {
		AddPacket(m_PacketPool.Front());
		m_PacketPool.Pop();
	}
}


void TSSourceStream::AddPoolPackets()
{
	while (!m_PacketPool.IsEmpty()) {
		AddPacket(m_PacketPool.Front());
		m_PacketPool.Pop();
	}
}


size_t TSSourceStream::GetData(uint8_t *pData, size_t Size)
{
	if (pData == nullptr || Size == 0)
		return 0;

	BlockLock Lock(m_Lock);

	if (m_PacketQueue.IsEmpty())
		return 0;

	const size_t ActualSize = m_PacketQueue.Read(pData, Size);

	// 不要そうなメモリを解放
	if (m_PacketQueue.GetAllocatedChunkCount() >= 8
			&& m_PacketQueue.GetUsed() + m_PacketQueue.GetChunkSize() < m_PacketQueue.GetAllocatedSize() / 2) {
		LIBISDB_TRACE(LIBISDB_STR("TSSourceStream::GetData() : Shrink to fit\n"));
		m_PacketQueue.ShrinkToFit();
	}

	return ActualSize;
}


void TSSourceStream::Reset()
{
	BlockLock Lock(m_Lock);

	ResetSync();
	ResetPCRFallback();
	m_Discontinuity.store(false, std::memory_order_release);
	//m_PacketQueue.Clear();
	m_PacketQueue.Free();
}


void TSSourceStream::ResetPCRFallback()
{
	m_DeclaredPCRSeen = false;
	m_VideoPCRCount = 0;
	m_AudioPCRCount = 0;
	m_OverridePCRPID = PID_INVALID;
	m_PMTPacketBuf.clear();
	m_PMTSectionBuf.clear();
	m_PMTSectionTargetSize = 0;
}


void TSSourceStream::ResetSync()
{
	m_VideoPTS = -1;
	m_VideoPTSPrev = -1;
	m_AudioPTS = -1;
	m_AudioPTSPrev = -1;
	m_PTSDuration = 0;
	m_PacketPool.Clear();
}


bool TSSourceStream::IsDataAvailable()
{
	BlockLock Lock(m_Lock);

	return !m_PacketQueue.IsEmpty();
}


bool TSSourceStream::IsBufferFull()
{
	BlockLock Lock(m_Lock);

	return m_PacketQueue.GetUsed() >= m_QueueSize;
}


bool TSSourceStream::IsBufferActuallyFull()
{
	BlockLock Lock(m_Lock);

	return m_PacketQueue.IsFull();
}


int TSSourceStream::GetFillPercentage()
{
	BlockLock Lock(m_Lock);

	if (m_PacketQueue.GetCapacity() == 0)
		return 0;

	return static_cast<int>(m_PacketQueue.GetUsed() * 100 / m_PacketQueue.GetCapacity());
}


bool TSSourceStream::SetQueueSize(size_t Size)
{
	if (Size == 0)
		return false;

	BlockLock Lock(m_Lock);

	if (m_QueueSize.load(std::memory_order_relaxed) != Size) {
		const size_t PoolSize = m_EnableSync.load(std::memory_order_relaxed) ? m_PoolSize.load(std::memory_order_relaxed) : 0;
		if (!ResizeQueue(Size, PoolSize))
			return false;
		m_QueueSize.store(Size, std::memory_order_relaxed);
	}

	return true;
}


bool TSSourceStream::SetPoolSize(size_t Size)
{
	if (Size == 0)
		return false;

	BlockLock Lock(m_Lock);

	if (m_PoolSize != Size) {
		if (m_PacketPool.IsAllocated()) {
			if (!m_PacketPool.Resize(Size))
				return false;
		}
		m_PoolSize = Size;
	}

	return true;
}


bool TSSourceStream::EnableSync(bool Enable, bool OneSeg)
{
	BlockLock Lock(m_Lock);

	if (m_EnableSync != Enable || m_SyncFor1Seg != OneSeg) {
		LIBISDB_TRACE(LIBISDB_STR("TSSourceStream::EnableSync({}, {})\n"), Enable, OneSeg);

		ResetSync();

		if (!m_EnableSync && Enable) {
			if (!m_PacketPool.Allocate(m_PoolSize))
				return false;
		}

		m_EnableSync = Enable;
		m_SyncFor1Seg = OneSeg;
	}

	return true;
}


void TSSourceStream::SetVideoPID(uint16_t PID)
{
	BlockLock Lock(m_Lock);

	if ((m_VideoPID != PID_INVALID) && (m_VideoPID != PID)) {
		if (m_EnableSync && !m_SyncFor1Seg)
			AddPoolPackets();
		ResetSync();
	}
	if (m_VideoPID != PID && (m_OverridePCRPID == m_VideoPID || m_VideoPCRCount > 0))
		ResetPCRFallback();
	m_VideoPID = PID;
}


void TSSourceStream::SetAudioDescriptionPID(uint16_t PID)
{
	BlockLock Lock(m_Lock);

	m_ADPID = PID;
}


void TSSourceStream::SetAudioPID(uint16_t PID)
{
	BlockLock Lock(m_Lock);

	if ((m_AudioPID != PID_INVALID) && (m_AudioPID != PID)) {
		if (m_EnableSync && m_SyncFor1Seg)
			AddPoolPackets();
		ResetSync();
	}
	if (m_AudioPID != PID && (m_OverridePCRPID == m_AudioPID || m_AudioPCRCount > 0))
		ResetPCRFallback();
	m_AudioPID = PID;
	m_MapAudioPID = PID_INVALID;
}


void TSSourceStream::SetPCRPID(uint16_t PID)
{
	BlockLock Lock(m_Lock);

	if (m_PCRPID != PID) {
		m_PCRPID = PID;
		ResetPCRFallback();
	}
}


void TSSourceStream::SetServiceInfo(uint16_t ServiceID, uint16_t PMTPID)
{
	BlockLock Lock(m_Lock);

	if (m_ServiceID != ServiceID || m_PMTPID != PMTPID) {
		m_ServiceID = ServiceID;
		m_PMTPID = PMTPID;
		ResetPCRFallback();
	}
}


void TSSourceStream::MapAudioPID(uint16_t AudioPID, uint16_t MapPID)
{
	LIBISDB_TRACE(LIBISDB_STR("TSSourceStream::MapAudioPID() : {:04x} -> {:04x}\n"), AudioPID, MapPID);

	BlockLock Lock(m_Lock);

	const uint16_t NewMapPID = (AudioPID == MapPID) ? PID_INVALID : MapPID;
	if (m_AudioPID != AudioPID && (m_OverridePCRPID == m_AudioPID || m_AudioPCRCount > 0)) {
		ResetPCRFallback();
	} else if (m_OverridePCRPID == m_AudioPID && m_MapAudioPID != NewMapPID) {
		BumpPMTVersionOffset();
	}
	m_AudioPID = AudioPID;
	m_MapAudioPID = NewMapPID;
}


bool TSSourceStream::ResizeQueue(size_t QueueSize, size_t PoolSize)
{
	const size_t ChunkSize = m_PacketQueue.GetChunkSize();
	return m_PacketQueue.Resize((QueueSize + PoolSize + ChunkSize - 1) / ChunkSize);
}


} // namespace LibISDB::DirectShow
