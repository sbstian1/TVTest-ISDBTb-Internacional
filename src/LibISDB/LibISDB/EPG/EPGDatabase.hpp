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
 @file   EPGDatabase.hpp
 @brief  番組情報データベース
 @author DBCTRADO
*/


#ifndef LIBISDB_EPG_DATABASE_H
#define LIBISDB_EPG_DATABASE_H


#include "EventInfo.hpp"
#include "../Base/EventListener.hpp"
#include "../Utilities/Lock.hpp"
#include "../TS/Tables.hpp"
#include <map>
#include <unordered_map>
#include <unordered_set>
#include <set>
#include <vector>
#include <functional>


namespace LibISDB
{

	/** 番組情報データベースクラス */
	class EPGDatabase
	{
	public:
		struct ServiceInfo {
			uint16_t NetworkID;
			uint16_t TransportStreamID;
			uint16_t ServiceID;
			uint16_t ScopeID;

			ServiceInfo() noexcept
				: NetworkID(NETWORK_ID_INVALID)
				, TransportStreamID(TRANSPORT_STREAM_ID_INVALID)
				, ServiceID(SERVICE_ID_INVALID)
				, ScopeID(0)
			{
			}

			ServiceInfo(uint16_t NID, uint16_t TSID, uint16_t SID, uint16_t Scope = 0) noexcept
				: NetworkID(NID)
				, TransportStreamID(TSID)
				, ServiceID(SID)
				, ScopeID(Scope)
			{
			}

			bool operator == (const ServiceInfo &rhs) const noexcept = default;

			bool operator < (const ServiceInfo &rhs) const noexcept
			{
				return GetKey() < rhs.GetKey();
			}

			unsigned long long GetKey() const noexcept
			{
				return (static_cast<unsigned long long>(ScopeID) << 48)
				     | (static_cast<unsigned long long>(NetworkID) << 32)
				     | (static_cast<unsigned long long>(TransportStreamID) << 16)
				     | (static_cast<unsigned long long>(ServiceID));
			}
		};

		/** イベントリスナ */
		class EventListener
			: public LibISDB::EventListener
		{
		public:
			virtual void OnServiceCompleted(
				EPGDatabase *pEPGDatabase,
				uint16_t NetworkID, uint16_t TransportStreamID, uint16_t ServiceID,
				bool IsExtended) {}
			virtual void OnServiceCompleted(
				EPGDatabase *pEPGDatabase,
				const ServiceInfo &Service,
				bool IsExtended)
			{
				OnServiceCompleted(
					pEPGDatabase,
					Service.NetworkID, Service.TransportStreamID, Service.ServiceID,
					IsExtended);
			}
			virtual void OnScheduleStatusReset(
				EPGDatabase *pEPGDatabase,
				uint16_t NetworkID, uint16_t TransportStreamID, uint16_t ServiceID) {}
		};

		typedef std::vector<EventInfo> EventList;

		typedef std::vector<ServiceInfo> ServiceList;

		struct TimeEventInfo {
			unsigned long long StartTime;
			uint32_t Duration;
			uint16_t EventID;
			unsigned long long UpdatedTime;

			TimeEventInfo(unsigned long long Time);
			TimeEventInfo(const DateTime &StartTime);
			TimeEventInfo(const EventInfo &Info);

			bool operator < (const TimeEventInfo &Obj) const noexcept
			{
				return StartTime < Obj.StartTime;
			}
		};

		typedef std::set<TimeEventInfo> TimeEventMap;

		enum class MergeFlag : unsigned int {
			None               = 0x0000U,
			DiscardOldEvents   = 0x0001U,
			DiscardEndedEvents = 0x0002U,
			Database           = 0x0004U,
			MergeBasicExtended = 0x0008U,
			SetServiceUpdated  = 0x0010U,
			NoOverwrite        = 0x0020U,
			LIBISDB_ENUM_FLAGS_TRAILER
		};

		EPGDatabase() noexcept;

		void Clear();
		int GetServiceCount() const;
		bool GetServiceList(ServiceList *pList) const;
		bool IsServiceUpdated(const ServiceInfo &Service) const;
		bool IsServiceUpdated(uint16_t NetworkID, uint16_t TransportStreamID, uint16_t ServiceID) const
		{
			return IsServiceUpdated(ServiceInfo(NetworkID, TransportStreamID, ServiceID));
		}
		bool ResetServiceUpdated(const ServiceInfo &Service);
		bool ResetServiceUpdated(uint16_t NetworkID, uint16_t TransportStreamID, uint16_t ServiceID)
		{
			return ResetServiceUpdated(ServiceInfo(NetworkID, TransportStreamID, ServiceID));
		}

		bool GetEventList(
			const ServiceInfo &Service,
			ReturnArg<EventList> List, OptionalReturnArg<TimeEventMap> TimeMap = std::nullopt) const;
		bool GetEventList(
			uint16_t NetworkID, uint16_t TransportStreamID, uint16_t ServiceID,
			ReturnArg<EventList> List, OptionalReturnArg<TimeEventMap> TimeMap = std::nullopt) const
		{
			return GetEventList(ServiceInfo(NetworkID, TransportStreamID, ServiceID), List, TimeMap);
		}
		bool GetEventListSortedByTime(
			const ServiceInfo &Service,
			ReturnArg<EventList> List) const;
		bool GetEventListSortedByTime(
			uint16_t NetworkID, uint16_t TransportStreamID, uint16_t ServiceID,
			ReturnArg<EventList> List) const
		{
			return GetEventListSortedByTime(ServiceInfo(NetworkID, TransportStreamID, ServiceID), List);
		}

		bool GetEventInfo(
			const ServiceInfo &Service,
			uint16_t EventID, ReturnArg<EventInfo> Info) const;
		bool GetEventInfo(
			uint16_t NetworkID, uint16_t TransportStreamID, uint16_t ServiceID,
			uint16_t EventID, ReturnArg<EventInfo> Info) const
		{
			return GetEventInfo(ServiceInfo(NetworkID, TransportStreamID, ServiceID), EventID, Info);
		}
		bool GetEventInfo(
			const ServiceInfo &Service,
			const DateTime &Time, ReturnArg<EventInfo> Info) const;
		bool GetEventInfo(
			uint16_t NetworkID, uint16_t TransportStreamID, uint16_t ServiceID,
			const DateTime &Time, ReturnArg<EventInfo> Info) const
		{
			return GetEventInfo(ServiceInfo(NetworkID, TransportStreamID, ServiceID), Time, Info);
		}
		bool GetNextEventInfo(
			const ServiceInfo &Service,
			const DateTime &Time, ReturnArg<EventInfo> Info) const;
		bool GetNextEventInfo(
			uint16_t NetworkID, uint16_t TransportStreamID, uint16_t ServiceID,
			const DateTime &Time, ReturnArg<EventInfo> Info) const
		{
			return GetNextEventInfo(ServiceInfo(NetworkID, TransportStreamID, ServiceID), Time, Info);
		}

		bool EnumEventsUnsorted(
			const ServiceInfo &Service,
			const std::function<bool(const EventInfo &Event)> &Callback) const;
		bool EnumEventsUnsorted(
			uint16_t NetworkID, uint16_t TransportStreamID, uint16_t ServiceID,
			const std::function<bool(const EventInfo &Event)> &Callback) const
		{
			return EnumEventsUnsorted(ServiceInfo(NetworkID, TransportStreamID, ServiceID), Callback);
		}
		bool EnumEventsSortedByTime(
			const ServiceInfo &Service,
			const std::function<bool(const EventInfo &Event)> &Callback) const;
		bool EnumEventsSortedByTime(
			uint16_t NetworkID, uint16_t TransportStreamID, uint16_t ServiceID,
			const std::function<bool(const EventInfo &Event)> &Callback) const
		{
			return EnumEventsSortedByTime(ServiceInfo(NetworkID, TransportStreamID, ServiceID), Callback);
		}
		bool EnumEventsSortedByTime(
			const ServiceInfo &Service,
			const DateTime *pEarliest, const DateTime *pLatest,
			const std::function<bool(const EventInfo &Event)> &Callback) const;
		bool EnumEventsSortedByTime(
			uint16_t NetworkID, uint16_t TransportStreamID, uint16_t ServiceID,
			const DateTime *pEarliest, const DateTime *pLatest,
			const std::function<bool(const EventInfo &Event)> &Callback) const
		{
			return EnumEventsSortedByTime(
				ServiceInfo(NetworkID, TransportStreamID, ServiceID),
				pEarliest, pLatest, Callback);
		}

		bool SetServiceEventList(const ServiceInfo &Info, EventList &&List);

		bool Merge(
			EPGDatabase *pSrcDatabase,
			MergeFlag Flags = MergeFlag::None,
			std::optional<EventInfo::SourceIDType> SourceID = std::nullopt);
		bool MergeService(
			EPGDatabase *pSrcDatabase,
			const ServiceInfo &Service,
			MergeFlag Flags = MergeFlag::None,
			std::optional<EventInfo::SourceIDType> SourceID = std::nullopt);
		bool MergeService(
			EPGDatabase *pSrcDatabase,
			uint16_t NetworkID, uint16_t TransportStreamID, uint16_t ServiceID,
			MergeFlag Flags = MergeFlag::None,
			std::optional<EventInfo::SourceIDType> SourceID = std::nullopt)
		{
			return MergeService(
				pSrcDatabase,
				ServiceInfo(NetworkID, TransportStreamID, ServiceID),
				Flags, SourceID);
		}

		bool IsScheduleComplete(
			const ServiceInfo &Service,
			bool Extended = false) const;
		bool IsScheduleComplete(
			uint16_t NetworkID, uint16_t TransportStreamID, uint16_t ServiceID,
			bool Extended = false) const
		{
			return IsScheduleComplete(ServiceInfo(NetworkID, TransportStreamID, ServiceID), Extended);
		}
		bool IsPresentScheduleComplete(
			const ServiceInfo &Service,
			bool Extended = false) const;
		bool IsPresentScheduleComplete(
			uint16_t NetworkID, uint16_t TransportStreamID, uint16_t ServiceID,
			bool Extended = false) const
		{
			return IsPresentScheduleComplete(ServiceInfo(NetworkID, TransportStreamID, ServiceID), Extended);
		}
		uint32_t GetScheduleUpdateCount(const ServiceInfo &Service) const;
		uint32_t GetScheduleUpdateCount(
			uint16_t NetworkID, uint16_t TransportStreamID, uint16_t ServiceID) const
		{
			return GetScheduleUpdateCount(ServiceInfo(NetworkID, TransportStreamID, ServiceID));
		}
		bool HasSchedule(
			const ServiceInfo &Service,
			bool Extended = false) const;
		bool HasSchedule(
			uint16_t NetworkID, uint16_t TransportStreamID, uint16_t ServiceID,
			bool Extended = false) const
		{
			return HasSchedule(ServiceInfo(NetworkID, TransportStreamID, ServiceID), Extended);
		}
		void ResetScheduleStatus();

		static constexpr uint32_t MakeTransportStreamKey(
			uint16_t NetworkID, uint16_t TransportStreamID) noexcept
		{
			return (static_cast<uint32_t>(NetworkID) << 16)
			     | static_cast<uint32_t>(TransportStreamID);
		}
		void SetScopedTransportStreams(const std::unordered_set<uint32_t> &TSKeys);
		bool IsTransportStreamScoped(uint16_t NetworkID, uint16_t TransportStreamID) const;
		ServiceInfo ResolveServiceInfo(
			uint16_t NetworkID, uint16_t TransportStreamID, uint16_t ServiceID,
			uint16_t ScopeID) const;

		bool IsUpdated() const noexcept { return m_IsUpdated; }
		void SetUpdated(bool Updated) { m_IsUpdated = Updated; }

		void SetScheduleOnly(bool ScheduleOnly);
		bool GetScheduleOnly() const noexcept { return m_ScheduleOnly; }
		void SetNoPastEvents(bool NoPastEvents);
		bool GetNoPastEvents() const noexcept { return m_NoPastEvents; }
		void SetStringDecodeFlags(ARIBStringDecoder::DecodeFlag Flags);
		ARIBStringDecoder::DecodeFlag GetStringDecodeFlags() const noexcept { return m_StringDecodeFlags; }

		bool AddEventListener(EventListener *pEventListener);
		bool RemoveEventListener(EventListener *pEventListener);

		bool UpdateSection(
			const EITPfScheduleTable *pScheduleTable, const EITTable *pEITTable,
			EventInfo::SourceIDType SourceID = 0,
			uint16_t ScopeID = 0);
		bool UpdateTOT(const TOTTable *pTOTTable);
		void ResetTOTTime();

		MutexLock & GetLock() noexcept { return m_Lock; }

	protected:
		class ScheduleInfo
		{
		public:
			void Reset();
			bool IsComplete(int Hour, bool Extended) const;
			bool IsPresentSegmentsComplete(bool Extended) const;
			bool IsTableComplete(int TableIndex, int Hour, bool Extended) const;
			bool HasSchedule(bool Extended) const;
			uint32_t GetSectionUpdateCount() const noexcept { return m_SectionUpdateCount; }
			bool OnSection(const EITTable *pTable, int Hour);

		private:
			struct SegmentInfo {
				uint8_t SectionCount;
				uint8_t SectionFlags;
			};

			struct TableInfo {
				uint8_t Version;
				bool IsComplete;
				SegmentInfo SegmentList[32];
			};

			struct TableList {
				uint8_t TableCount = 0;
				TableInfo Table[8];
			};

			TableList m_Basic;
			TableList m_Extended;
			uint32_t m_SectionUpdateCount = 0;
		};

		typedef std::unordered_map<uint16_t, EventInfo> EventMapType;

		struct ServiceEventMap {
			EventMapType EventMap;
			EventMapType EventExtendedMap;
			TimeEventMap TimeMap;
			bool IsUpdated = false;
			ScheduleInfo Schedule;
			DateTime ScheduleUpdatedTime;
		};

		typedef std::map<ServiceInfo, ServiceEventMap> ServiceMap;

		ServiceMap m_ServiceMap;
		ServiceMap m_PendingServiceMap;
		std::unordered_set<uint32_t> m_ScopedTransportStreams;
		mutable MutexLock m_Lock;
		bool m_IsUpdated;
		bool m_ScheduleOnly;
		bool m_NoPastEvents;
		ARIBStringDecoder m_StringDecoder;
		ARIBStringDecoder::DecodeFlag m_StringDecodeFlags;
		DateTime m_CurTOTTime;
		unsigned long long m_CurTOTSeconds;
		EventListenerList<EventListener> m_EventListenerList;

		const ServiceEventMap * FindServiceEventMap(const ServiceInfo &Info) const;
		const ServiceEventMap * FindServiceEventMap(
			uint16_t NetworkID, uint16_t TransportStreamID, uint16_t ServiceID) const
		{
			return FindServiceEventMap(ServiceInfo(NetworkID, TransportStreamID, ServiceID));
		}
		bool MergeEventMap(
			const ServiceInfo &Info, ServiceEventMap &Map,
			MergeFlag Flags = MergeFlag::None,
			std::optional<EventInfo::SourceIDType> SourceID = std::nullopt);
		bool MergeEventMapEvent(
			ServiceEventMap &Service, EventInfo &&NewEvent,
			MergeFlag Flags = MergeFlag::None);
		bool UpdateTimeMap(ServiceEventMap &Service, const TimeEventInfo &Time, bool *pIsUpdated);
		const EventInfo * GetEventInfoByIDs(
			uint16_t NetworkID, uint16_t TransportStreamID, uint16_t ServiceID, uint16_t EventID,
			uint16_t ScopeID = 0) const;
		bool SetCommonEventInfo(EventInfo *pInfo, uint16_t ScopeID = 0) const;
		bool CopyEventExtendedText(EventInfo *pDstInfo, const EventInfo &SrcInfo) const;
		bool MergeEventExtendedInfo(ServiceEventMap &Service, EventInfo *pEvent);

		static bool RemoveEvent(EventMapType &Map, uint16_t EventID);
	};

} // namespace LibISDB


#endif // ifndef LIBISDB_EPG_DATABASE_H
