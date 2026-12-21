#pragma once

#include <cstdint>
#include <cstddef>
#include <vector>
#include <array>
#include <unordered_map>
#include <functional>

namespace isdbtb {

struct SubtitlePesPacket {
    std::vector<uint8_t> payload;  // Starts at data_identifier (0x80 or 0x81)
    int64_t pts_ms = -1;           // PTS in milliseconds (-1 if no PTS)
    int64_t pts_90k = -1;          // Raw 33-bit 90kHz PTS (-1 if no PTS)
    int64_t pcr_90k = -1;          // Snapshot of stream 33-bit 90kHz PCR (-1 if unknown)
    bool is_superimpose = false;
    bool is_profile_c = false;
    uint32_t eit_lang1 = 0;        // ISO-639-2 ThreeCC from EIT (ABNT NBR 15604 Clause 12)
    uint32_t eit_lang2 = 0;        // Optional 2nd caption language from EIT
};

class PsiSectionCollector {
public:
    using SectionCallback = std::function<void(const uint8_t* section, size_t length)>;

    void Reset();
    void PushTsPayload(const uint8_t* payload, size_t size, bool unit_start, uint8_t cc, const SectionCallback& cb);

private:
    std::vector<uint8_t> buffer_;
    int last_cc_ = -1;
    bool collecting_ = false;
};

class PesAssembler {
public:
    using PesCallback = std::function<void(const uint8_t* pes, size_t length)>;

    void Reset();
    void PushTsPayload(const uint8_t* payload, size_t size, bool unit_start, uint8_t cc, const PesCallback& cb);

private:
    std::vector<uint8_t> buffer_;
    int last_cc_ = -1;
};

class TsSubtitleDemuxer {
public:
    using PacketReadyCallback = std::function<void(SubtitlePesPacket&& pkt)>;

    TsSubtitleDemuxer();
    void Reset();

    void SetActiveService(uint16_t service_id, int video_pid, int fallback_subtitle_pid);
    void ProcessTsPacket(const uint8_t* ts_packet, const PacketReadyCallback& on_packet);

    int GetCaptionPid() const { return caption_pid_; }
    int GetSuperimposePid() const { return superimpose_pid_; }
    int GetPcrPid() const { return pcr_pid_; }
    int64_t GetStreamPcr90k() const { return last_pcr_90k_; }
    bool IsProfileC() const { return is_profile_c_; }
    uint32_t GetEitLanguageCode(bool second_lang = false) const;

private:
    struct PmtEntry {
        uint16_t program_number = 0;
        uint16_t pmt_pid = 0;
        int pcr_pid = -1;
        int video_pid = -1;
        int caption_pid = -1;
        int superimpose_pid = -1;
        bool caption_is_profile_c = false;
        PsiSectionCollector collector;
    };

    struct ServiceEitLang {
        uint32_t lang1 = 0;
        uint32_t lang2 = 0;
        int rank = 0;  // Higher = more authoritative (0xC7 > 0xC4 > 0x4D, H-EIT > M-EIT > L-EIT)
    };

    void OnPatSection(const uint8_t* sec, size_t len);
    void OnPmtSection(PmtEntry& entry, const uint8_t* sec, size_t len);
    void OnEitSection(const uint8_t* sec, size_t len, int eit_tier);
    void UpdateSelectedPids();
    void HandleCompletePes(const uint8_t* pes, size_t len, bool is_superimpose_stream, const PacketReadyCallback& on_packet);

    uint16_t target_service_id_ = 0;
    uint16_t selected_service_id_ = 0;
    int target_video_pid_ = -1;
    int fallback_subtitle_pid_ = -1;

    int caption_pid_ = -1;
    int superimpose_pid_ = -1;
    int pcr_pid_ = -1;
    int64_t last_pcr_90k_ = -1;
    bool is_profile_c_ = false;

    PsiSectionCollector pat_collector_;
    PsiSectionCollector heit_collector_;
    PsiSectionCollector meit_collector_;
    PsiSectionCollector leit_collector_;
    std::vector<PmtEntry> pmts_;
    std::unordered_map<uint16_t, ServiceEitLang> eit_langs_;

    PesAssembler caption_pes_;
    PesAssembler superimpose_pes_;
};

}  // namespace isdbtb
