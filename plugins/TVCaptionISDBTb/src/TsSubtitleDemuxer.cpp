#include "TsSubtitleDemuxer.hpp"
#include <algorithm>
#include <cstring>

namespace isdbtb {

void PsiSectionCollector::Reset() {
    buffer_.clear();
    last_cc_ = -1;
    collecting_ = false;
}

void PsiSectionCollector::PushTsPayload(const uint8_t* payload, size_t size, bool unit_start, uint8_t cc, const SectionCallback& cb) {
    if (size == 0) return;

    if (last_cc_ != -1 && ((last_cc_ + 1) & 0x0F) != cc) {
        buffer_.clear();
        collecting_ = false;
    }
    last_cc_ = cc;

    if (unit_start) {
        uint8_t pointer_field = payload[0];
        const uint8_t* p = payload + 1;
        size_t remain = size - 1;

        if (pointer_field > remain) {
            buffer_.clear();
            collecting_ = false;
            return;
        }

        // Complete any previous section before pointer_field
        if (collecting_ && pointer_field > 0) {
            buffer_.insert(buffer_.end(), p, p + pointer_field);
            if (buffer_.size() >= 3) {
                size_t sec_len = 3 + (((static_cast<size_t>(buffer_[1]) & 0x0F) << 8) | buffer_[2]);
                if (buffer_.size() >= sec_len && sec_len <= 4096) {
                    cb(buffer_.data(), sec_len);
                }
            }
        }

        p += pointer_field;
        remain -= pointer_field;
        buffer_.clear();
        collecting_ = false;

        while (remain > 0 && p[0] != 0xFF) {
            if (remain >= 3) {
                size_t sec_len = 3 + (((static_cast<size_t>(p[1]) & 0x0F) << 8) | p[2]);
                if (sec_len <= remain) {
                    cb(p, sec_len);
                    p += sec_len;
                    remain -= sec_len;
                    continue;
                }
            }
            buffer_.assign(p, p + remain);
            collecting_ = true;
            break;
        }
    } else if (collecting_) {
        buffer_.insert(buffer_.end(), payload, payload + size);
        if (buffer_.size() >= 3) {
            size_t sec_len = 3 + (((static_cast<size_t>(buffer_[1]) & 0x0F) << 8) | buffer_[2]);
            if (sec_len > 4096) {
                buffer_.clear();
                collecting_ = false;
            } else if (buffer_.size() >= sec_len) {
                cb(buffer_.data(), sec_len);
                buffer_.clear();
                collecting_ = false;
            }
        }
    }
}

void PesAssembler::Reset() {
    buffer_.clear();
    last_cc_ = -1;
}

void PesAssembler::PushTsPayload(const uint8_t* payload, size_t size, bool unit_start, uint8_t cc, const PesCallback& cb) {
    if (size == 0) return;

    if (unit_start) {
        if (buffer_.size() >= 9 && buffer_[0] == 0x00 && buffer_[1] == 0x00 && buffer_[2] == 0x01) {
            size_t prev_pes_len = (static_cast<size_t>(buffer_[4]) << 8) | buffer_[5];
            // Only emit previous buffer if unbounded (length == 0); bounded incomplete PES is truncated/corrupt
            if (prev_pes_len == 0) {
                cb(buffer_.data(), buffer_.size());
            }
        }
        buffer_.assign(payload, payload + size);
        last_cc_ = cc;
    } else if (!buffer_.empty()) {
        if (last_cc_ != -1 && ((last_cc_ + 1) & 0x0F) == cc) {
            last_cc_ = cc;
            buffer_.insert(buffer_.end(), payload, payload + size);
        } else {
            buffer_.clear();
            last_cc_ = -1;
            return;
        }
    } else {
        return;
    }

    if (buffer_.size() >= 6) {
        if (buffer_[0] != 0x00 || buffer_[1] != 0x00 || buffer_[2] != 0x01) {
            buffer_.clear();
            return;
        }
        size_t pes_packet_length = (static_cast<size_t>(buffer_[4]) << 8) | buffer_[5];
        if (pes_packet_length > 0 && buffer_.size() >= 6 + pes_packet_length) {
            cb(buffer_.data(), 6 + pes_packet_length);
            buffer_.clear();
        } else if (buffer_.size() > 65536) {
            buffer_.clear();
        }
    }
}

TsSubtitleDemuxer::TsSubtitleDemuxer() = default;

void TsSubtitleDemuxer::Reset() {
    pat_collector_.Reset();
    heit_collector_.Reset();
    meit_collector_.Reset();
    leit_collector_.Reset();
    pmts_.clear();
    eit_langs_.clear();
    caption_pes_.Reset();
    superimpose_pes_.Reset();
    selected_service_id_ = target_service_id_;
    caption_pid_ = fallback_subtitle_pid_ > 0 ? fallback_subtitle_pid_ : -1;
    superimpose_pid_ = -1;
    pcr_pid_ = -1;
    last_pcr_90k_ = -1;
    is_profile_c_ = false;
}

void TsSubtitleDemuxer::SetActiveService(uint16_t service_id, int video_pid, int fallback_subtitle_pid) {
    bool changed = (target_service_id_ != service_id) ||
                   (target_video_pid_ != video_pid) ||
                   (fallback_subtitle_pid_ != fallback_subtitle_pid);
    target_service_id_ = service_id;
    target_video_pid_ = video_pid;
    fallback_subtitle_pid_ = fallback_subtitle_pid;

    if (changed) {
        caption_pes_.Reset();
        superimpose_pes_.Reset();
        UpdateSelectedPids();
    }
}

void TsSubtitleDemuxer::ProcessTsPacket(const uint8_t* ts_packet, const PacketReadyCallback& on_packet) {
    if (!ts_packet || ts_packet[0] != 0x47) return;

    bool tei = (ts_packet[1] & 0x80) != 0;
    if (tei) return;

    bool unit_start = (ts_packet[1] & 0x40) != 0;
    uint16_t pid = ((static_cast<uint16_t>(ts_packet[1]) & 0x1F) << 8) | ts_packet[2];
    uint8_t scrambling = (ts_packet[3] & 0xC0) >> 6;
    uint8_t adaptation = (ts_packet[3] & 0x30) >> 4;
    uint8_t cc = ts_packet[3] & 0x0F;

    if (scrambling != 0) return;

    size_t header_len = 4;
    if (adaptation & 0x02) {
        uint8_t adapt_len = ts_packet[4];
        // Extract 33-bit 90kHz PCR from active service PCR PID (ISO/IEC 13818-1: 1 flags byte + 6 PCR bytes = 7)
        if (pcr_pid_ > 0 && pid == static_cast<uint16_t>(pcr_pid_) &&
            adapt_len >= 7 && (ts_packet[5] & 0x10) != 0) {
            uint64_t pcr_90k =
                (static_cast<uint64_t>(ts_packet[6]) << 25) |
                (static_cast<uint64_t>(ts_packet[7]) << 17) |
                (static_cast<uint64_t>(ts_packet[8]) << 9) |
                (static_cast<uint64_t>(ts_packet[9]) << 1) |
                (static_cast<uint64_t>(ts_packet[10]) >> 7);
            last_pcr_90k_ = static_cast<int64_t>(pcr_90k & 0x1FFFFFFFFULL);
        }
        header_len += 1 + adapt_len;
    }
    if (!(adaptation & 0x01) || header_len >= 188) {
        return;
    }

    const uint8_t* payload = ts_packet + header_len;
    size_t payload_size = 188 - header_len;

    if (pid == 0x0000) {
        pat_collector_.PushTsPayload(payload, payload_size, unit_start, cc,
            [this](const uint8_t* sec, size_t len) { OnPatSection(sec, len); });
        return;
    }

    // ABNT NBR 15604 Clause 12: identify closed-caption language from EIT[p/f] (H-EIT / M-EIT / L-EIT)
    if (pid == 0x0012) {
        heit_collector_.PushTsPayload(payload, payload_size, unit_start, cc,
            [this](const uint8_t* sec, size_t len) { OnEitSection(sec, len, 3); });
        return;
    } else if (pid == 0x0026) {
        meit_collector_.PushTsPayload(payload, payload_size, unit_start, cc,
            [this](const uint8_t* sec, size_t len) { OnEitSection(sec, len, 2); });
        return;
    } else if (pid == 0x0027) {
        leit_collector_.PushTsPayload(payload, payload_size, unit_start, cc,
            [this](const uint8_t* sec, size_t len) { OnEitSection(sec, len, 1); });
        return;
    }

    // Note: do not break on first match — up to 4 PMT sections may share a single PMT PID
    for (auto& pmt : pmts_) {
        if (pid == pmt.pmt_pid) {
            pmt.collector.PushTsPayload(payload, payload_size, unit_start, cc,
                [this, &pmt](const uint8_t* sec, size_t len) { OnPmtSection(pmt, sec, len); });
        }
    }

    if (caption_pid_ > 0 && pid == static_cast<uint16_t>(caption_pid_)) {
        caption_pes_.PushTsPayload(payload, payload_size, unit_start, cc,
            [this, &on_packet](const uint8_t* pes, size_t len) {
                HandleCompletePes(pes, len, false, on_packet);
            });
    } else if (superimpose_pid_ > 0 && pid == static_cast<uint16_t>(superimpose_pid_)) {
        superimpose_pes_.PushTsPayload(payload, payload_size, unit_start, cc,
            [this, &on_packet](const uint8_t* pes, size_t len) {
                HandleCompletePes(pes, len, true, on_packet);
            });
    }
}

namespace {
bool VerifyMpeg2Crc32(const uint8_t* data, size_t len) noexcept {
    if (!data || len < 4) return false;
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < len; ++i) {
        crc ^= static_cast<uint32_t>(data[i]) << 24;
        for (int b = 0; b < 8; ++b) {
            crc = (crc & 0x80000000u) ? ((crc << 1) ^ 0x04C11DB7u) : (crc << 1);
        }
    }
    return crc == 0;
}

uint32_t ParseIso6392Code(const uint8_t* p) noexcept {
    auto to_lower = [](uint8_t c) noexcept -> uint8_t {
        if (c >= 'A' && c <= 'Z') return static_cast<uint8_t>(c + ('a' - 'A'));
        return c;
    };
    uint8_t c0 = to_lower(p[0]);
    uint8_t c1 = to_lower(p[1]);
    uint8_t c2 = to_lower(p[2]);
    if (c0 < 'a' || c0 > 'z' || c1 < 'a' || c1 > 'z' || c2 < 'a' || c2 > 'z') {
        return 0;
    }
    // Reject generic undefined/no-content markers so better fallback can win
    uint32_t code = (static_cast<uint32_t>(c0) << 16) |
                    (static_cast<uint32_t>(c1) << 8) |
                    static_cast<uint32_t>(c2);
    if (code == 0x00756E64u /* "und" */ || code == 0x007A7878u /* "zxx" */) {
        return 0;
    }
    return code;
}
}  // namespace

void TsSubtitleDemuxer::OnPatSection(const uint8_t* sec, size_t len) {
    if (len < 12 || sec[0] != 0x00) return;  // table_id 0x00 = PAT
    if ((sec[5] & 0x01) == 0) return;        // current_next_indicator == 0
    if (!VerifyMpeg2Crc32(sec, len)) return;

    size_t loop_len = len - 8 - 4;           // exclude 8-byte header and 4-byte CRC32
    const uint8_t* p = sec + 8;

    std::vector<std::pair<uint16_t, uint16_t>> parsed;
    for (size_t i = 0; i + 4 <= loop_len; i += 4) {
        uint16_t prog_num = (static_cast<uint16_t>(p[i]) << 8) | p[i + 1];
        uint16_t pmt_pid = ((static_cast<uint16_t>(p[i + 2]) & 0x1F) << 8) | p[i + 3];
        if (prog_num != 0 && pmt_pid > 0 && pmt_pid < 0x1FFF) {
            parsed.emplace_back(prog_num, pmt_pid);
        }
    }

    if (parsed.empty()) return;

    bool same = (parsed.size() == pmts_.size());
    if (same) {
        for (size_t i = 0; i < parsed.size(); ++i) {
            if (pmts_[i].program_number != parsed[i].first || pmts_[i].pmt_pid != parsed[i].second) {
                same = false;
                break;
            }
        }
    }

    if (!same) {
        std::vector<PmtEntry> next_pmts;
        next_pmts.reserve(parsed.size());
        for (const auto& kv : parsed) {
            PmtEntry e;
            e.program_number = kv.first;
            e.pmt_pid = kv.second;
            for (auto& old : pmts_) {
                if (old.program_number == kv.first && old.pmt_pid == kv.second) {
                    e = std::move(old);
                    break;
                }
            }
            next_pmts.push_back(std::move(e));
        }
        pmts_ = std::move(next_pmts);
        UpdateSelectedPids();
    }
}

void TsSubtitleDemuxer::OnPmtSection(PmtEntry& entry, const uint8_t* sec, size_t len) {
    if (len < 16 || sec[0] != 0x02) return;  // table_id 0x02 = PMT
    if ((sec[5] & 0x01) == 0) return;
    if (!VerifyMpeg2Crc32(sec, len)) return;

    uint16_t prog_num = (static_cast<uint16_t>(sec[3]) << 8) | sec[4];
    if (entry.program_number != 0 && prog_num != entry.program_number) return;

    entry.pcr_pid = ((static_cast<int>(sec[8]) & 0x1F) << 8) | sec[9];
    size_t prog_info_len = ((static_cast<size_t>(sec[10]) & 0x0F) << 8) | sec[11];
    if (12 + prog_info_len + 4 > len) return;

    const uint8_t* p = sec + 12 + prog_info_len;
    const uint8_t* end = sec + len - 4;

    int found_video_pid = -1;
    int tagged_caption_pid = -1;
    int tagged_super_pid = -1;
    int fallback_priv_pid1 = -1;
    int fallback_priv_pid2 = -1;
    bool profile_c_tag = (entry.pmt_pid >= 0x1FC8 && entry.pmt_pid <= 0x1FCF);
    bool explicit_profile_c_dcid = false;

    while (p + 5 <= end) {
        uint8_t stream_type = p[0];
        int elem_pid = ((static_cast<int>(p[1]) & 0x1F) << 8) | p[2];
        size_t es_info_len = ((static_cast<size_t>(p[3]) & 0x0F) << 8) | p[4];
        p += 5;
        if (p + es_info_len > end) break;

        if ((stream_type == 0x02 || stream_type == 0x1B || stream_type == 0x24) && found_video_pid < 0) {
            found_video_pid = elem_pid;
        } else if (stream_type == 0x06) {
            bool has_ca_desc = false;
            bool is_non_isdb_private = false;
            int component_tag = -1;
            int data_component_id = -1;

            const uint8_t* dp = p;
            const uint8_t* dend = p + es_info_len;
            while (dp + 2 <= dend) {
                uint8_t dtag = dp[0];
                uint8_t dlen = dp[1];
                dp += 2;
                if (dp + dlen > dend) break;

                if (dtag == 0x09) {
                    has_ca_desc = true;
                } else if (dtag == 0x6A || dtag == 0x7A || dtag == 0x81 || dtag == 0x56 || dtag == 0x59) {
                    // AC-3 / E-AC-3 audio, DVB Teletext, or DVB Subtitles (not ISDB-Tb ARIB/ABNT CC)
                    is_non_isdb_private = true;
                } else if (dtag == 0x52 && dlen >= 1) {
                    component_tag = dp[0];
                } else if (dtag == 0xFD && dlen >= 2) {
                    data_component_id = (static_cast<int>(dp[0]) << 8) | dp[1];
                }
                dp += dlen;
            }

            if (!has_ca_desc && !is_non_isdb_private) {
                if (fallback_priv_pid1 < 0) {
                    fallback_priv_pid1 = elem_pid;
                } else if (fallback_priv_pid2 < 0 && elem_pid != fallback_priv_pid1) {
                    fallback_priv_pid2 = elem_pid;
                }

                bool is_cap = (component_tag >= 0x30 && component_tag <= 0x37) ||
                              (component_tag == 0x87 || component_tag == 0x89 || component_tag == 0x08) ||
                              (data_component_id == 0x0008) ||
                              (data_component_id == 0x0012);
                bool is_sup = (component_tag >= 0x38 && component_tag <= 0x3F) ||
                              (component_tag == 0x88);

                if (is_cap && tagged_caption_pid < 0) {
                    tagged_caption_pid = elem_pid;
                    if (component_tag == 0x87 || component_tag == 0x89) {
                        profile_c_tag = true;
                    }
                    if (data_component_id == 0x0012) {
                        profile_c_tag = true;
                        explicit_profile_c_dcid = true;
                    }
                } else if (is_sup && tagged_super_pid < 0) {
                    tagged_super_pid = elem_pid;
                }
            }
        }

        p += es_info_len;
    }

    entry.video_pid = found_video_pid;
    entry.caption_pid = (tagged_caption_pid >= 0) ? tagged_caption_pid : fallback_priv_pid1;
    entry.superimpose_pid = (tagged_super_pid >= 0) ? tagged_super_pid :
                            (fallback_priv_pid2 != entry.caption_pid ? fallback_priv_pid2 : -1);
    // Mark as 1-Seg Profile C when PMT is in 1-Seg range, data_component_id is explicitly 0x0012 (ABNT/ARIB C-profile),
    // or component_tag 0x87/0x89 appears on a 1-Seg service_id.
    entry.caption_is_profile_c = (entry.pmt_pid >= 0x1FC8 && entry.pmt_pid <= 0x1FCF) ||
                                 explicit_profile_c_dcid ||
                                 (profile_c_tag && (entry.program_number & 0x0018) == 0x0018);

    UpdateSelectedPids();
}

void TsSubtitleDemuxer::OnEitSection(const uint8_t* sec, size_t len, int eit_tier) {
    // Only inspect EIT actual present/following (0x4E), current_next=1, section_number==0 (present event)
    if (len < 18 || sec[0] != 0x4E) return;
    if ((sec[5] & 0x01) == 0) return;
    if (sec[6] != 0x00) return;
    if (!VerifyMpeg2Crc32(sec, len)) return;

    uint16_t service_id = (static_cast<uint16_t>(sec[3]) << 8) | sec[4];
    if (service_id == 0) return;

    const uint8_t* p = sec + 14;
    const uint8_t* end = sec + len - 4;

    uint32_t c7_lang1 = 0, c7_lang2 = 0;
    uint32_t c4_lang1 = 0, c4_lang2 = 0;
    uint32_t d4_lang1 = 0;

    while (p + 12 <= end) {
        size_t desc_loop_len = ((static_cast<size_t>(p[10]) & 0x0F) << 8) | p[11];
        p += 12;
        if (p + desc_loop_len > end) break;

        const uint8_t* dp = p;
        const uint8_t* dend = p + desc_loop_len;
        while (dp + 2 <= dend) {
            uint8_t dtag = dp[0];
            uint8_t dlen = dp[1];
            dp += 2;
            if (dp + dlen > dend) break;

            if (dtag == 0xC7 && dlen >= 4) {
                // Data Content Descriptor (ABNT NBR 15603-2 / ARIB STD-B10)
                uint16_t dcid = (static_cast<uint16_t>(dp[0]) << 8) | dp[1];
                size_t sel_len = dp[3];
                if ((dcid == 0x0008 || dcid == 0x0012) && 4 + sel_len <= dlen) {
                    const uint8_t* sel = dp + 4;
                    if (sel_len >= 1) {
                        uint8_t num_langs = sel[0];
                        size_t sp = 1;
                        for (uint8_t li = 0; li < num_langs && sp < sel_len; ++li) {
                            uint8_t lang_tag = (sel[sp] >> 5) & 0x07;
                            uint8_t dmf = sel[sp] & 0x0F;
                            sp++;
                            if (dmf == 0x0C || dmf == 0x0D || dmf == 0x0E) {
                                if (sp >= sel_len) break;
                                sp++;  // DC byte
                            }
                            if (sp + 3 > sel_len) break;
                            uint32_t code = ParseIso6392Code(sel + sp);
                            sp += 3;
                            if (code != 0) {
                                if (lang_tag == 0 || c7_lang1 == 0) {
                                    if (c7_lang1 == 0) c7_lang1 = code;
                                    else if (c7_lang2 == 0 && code != c7_lang1) c7_lang2 = code;
                                } else if (c7_lang2 == 0) {
                                    c7_lang2 = code;
                                }
                            }
                        }
                    }
                    // Also check trailing ISO_639_language_code after component_ref[]
                    size_t after_sel = 4 + sel_len;
                    if (after_sel < dlen) {
                        uint8_t num_ref = dp[after_sel];
                        size_t lang_pos = after_sel + 1 + num_ref;
                        if (lang_pos + 3 <= dlen) {
                            uint32_t code = ParseIso6392Code(dp + lang_pos);
                            if (code != 0 && c7_lang1 == 0) {
                                c7_lang1 = code;
                            }
                        }
                    }
                }
            } else if (dtag == 0xC4 && dlen >= 9) {
                // Audio Component Descriptor fallback
                uint32_t code1 = ParseIso6392Code(dp + 6);
                if (code1 != 0 && c4_lang1 == 0) {
                    c4_lang1 = code1;
                }
                if ((dp[5] & 0x80) != 0 && dlen >= 12) {
                    uint32_t code2 = ParseIso6392Code(dp + 9);
                    if (code2 != 0 && c4_lang2 == 0) {
                        c4_lang2 = code2;
                    }
                }
            } else if (dtag == 0x4D && dlen >= 3) {
                // Short Event Descriptor fallback
                uint32_t code = ParseIso6392Code(dp);
                if (code != 0 && d4_lang1 == 0) {
                    d4_lang1 = code;
                }
            }

            dp += dlen;
        }

        p += desc_loop_len;
        break;  // Only need the first (present) event in section 0
    }

    uint32_t best_l1 = 0, best_l2 = 0;
    int source_prio = 0;
    if (c7_lang1 != 0) {
        best_l1 = c7_lang1;
        best_l2 = c7_lang2;
        source_prio = 3;
    } else if (c4_lang1 != 0) {
        best_l1 = c4_lang1;
        best_l2 = c4_lang2;
        source_prio = 2;
    } else if (d4_lang1 != 0) {
        best_l1 = d4_lang1;
        source_prio = 1;
    }

    if (source_prio > 0) {
        int rank = source_prio * 4 + eit_tier;
        auto& slot = eit_langs_[service_id];
        if (rank >= slot.rank) {
            slot.lang1 = best_l1;
            slot.lang2 = best_l2;
            slot.rank = rank;
        }
    }
}

uint32_t TsSubtitleDemuxer::GetEitLanguageCode(bool second_lang) const {
    uint16_t sid = (selected_service_id_ != 0) ? selected_service_id_ : target_service_id_;
    if (sid == 0) return 0;
    auto it = eit_langs_.find(sid);
    if (it == eit_langs_.end()) return 0;
    if (second_lang && it->second.lang2 != 0) {
        return it->second.lang2;
    }
    return it->second.lang1;
}

void TsSubtitleDemuxer::UpdateSelectedPids() {
    const PmtEntry* matched = nullptr;

    // 1. Match by active Service ID
    if (target_service_id_ > 0) {
        for (const auto& pmt : pmts_) {
            if (pmt.program_number == target_service_id_ && (pmt.caption_pid > 0 || pmt.video_pid > 0)) {
                matched = &pmt;
                break;
            }
        }
    }

    // 2. Match by active Video PID
    if (!matched && target_video_pid_ > 0) {
        for (const auto& pmt : pmts_) {
            if (pmt.video_pid == target_video_pid_) {
                matched = &pmt;
                break;
            }
        }
    }

    // 3. Fallback to first non-1Seg PMT with a caption PID, or any PMT with a caption PID
    if (!matched) {
        for (const auto& pmt : pmts_) {
            if (pmt.caption_pid > 0 && !(pmt.pmt_pid >= 0x1FC8 && pmt.pmt_pid <= 0x1FCF)) {
                matched = &pmt;
                break;
            }
        }
    }
    if (!matched) {
        for (const auto& pmt : pmts_) {
            if (pmt.caption_pid > 0) {
                matched = &pmt;
                break;
            }
        }
    }

    int next_cap_pid = -1;
    int next_sup_pid = -1;
    int next_pcr_pid = -1;
    bool next_prof_c = false;

    if (matched) {
        selected_service_id_ = matched->program_number;
        next_cap_pid = matched->caption_pid;
        next_sup_pid = matched->superimpose_pid;
        next_pcr_pid = matched->pcr_pid;
        next_prof_c = matched->caption_is_profile_c;
    } else {
        selected_service_id_ = target_service_id_;
    }

    if (next_cap_pid < 0 && fallback_subtitle_pid_ > 0) {
        next_cap_pid = fallback_subtitle_pid_;
    }

    if (next_cap_pid != caption_pid_) {
        caption_pes_.Reset();
        caption_pid_ = next_cap_pid;
    }
    if (next_sup_pid != superimpose_pid_) {
        superimpose_pes_.Reset();
        superimpose_pid_ = next_sup_pid;
    }
    if (next_pcr_pid != pcr_pid_) {
        pcr_pid_ = next_pcr_pid;
        last_pcr_90k_ = -1;
    }
    is_profile_c_ = next_prof_c;
}

void TsSubtitleDemuxer::HandleCompletePes(const uint8_t* pes, size_t len, bool is_superimpose_stream, const PacketReadyCallback& on_packet) {
    if (len < 9 || pes[0] != 0x00 || pes[1] != 0x00 || pes[2] != 0x01) return;

    uint8_t stream_id = pes[3];
    if (stream_id != 0xBD && stream_id != 0xBF) return;

    size_t payload_offset = 6;
    int64_t pts_ms = -1;
    int64_t pts_90k_val = -1;

    if (stream_id == 0xBD) {
        uint8_t pts_dts_flags = (pes[7] >> 6) & 0x03;
        uint8_t header_data_len = pes[8];
        payload_offset = 9 + header_data_len;
        if (payload_offset >= len) return;

        if (pts_dts_flags >= 2 && header_data_len >= 5 && len >= 14) {
            uint64_t pts_90k =
                (static_cast<uint64_t>((pes[9] >> 1) & 0x07) << 30) |
                (static_cast<uint64_t>(pes[10]) << 22) |
                (static_cast<uint64_t>((pes[11] >> 1) & 0x7F) << 15) |
                (static_cast<uint64_t>(pes[12]) << 7) |
                (static_cast<uint64_t>((pes[13] >> 1) & 0x7F));
            pts_90k_val = static_cast<int64_t>(pts_90k & 0x1FFFFFFFFULL);
            pts_ms = static_cast<int64_t>(pts_90k / 90);
        }
    }

    const uint8_t* payload = pes + payload_offset;
    size_t payload_len = len - payload_offset;
    if (payload_len < 3) return;

    uint8_t data_identifier = payload[0];
    if (data_identifier != 0x80 && data_identifier != 0x81) return;

    SubtitlePesPacket out;
    out.payload.assign(payload, payload + payload_len);
    out.pts_ms = pts_ms;
    out.pts_90k = pts_90k_val;
    out.pcr_90k = last_pcr_90k_;
    out.is_superimpose = (data_identifier == 0x81) || (is_superimpose_stream && data_identifier != 0x80);
    out.is_profile_c = is_profile_c_;
    out.eit_lang1 = GetEitLanguageCode(false);
    out.eit_lang2 = GetEitLanguageCode(true);
    on_packet(std::move(out));
}

}  // namespace isdbtb
