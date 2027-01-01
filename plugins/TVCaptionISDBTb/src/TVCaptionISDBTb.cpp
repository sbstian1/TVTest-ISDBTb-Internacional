#include "TVCaptionISDBTb.hpp"
#include "base/wchar_helper.hpp"
#include <tchar.h>
#include <algorithm>
#include <cmath>

namespace {

const wchar_t kPluginName[] = L"TVCaptionISDBTb";
const wchar_t kPluginCopyright[] = L"ISDB-Tb / SBTVD Subtitle Plugin (libaribcaption master)";
const wchar_t kPluginDescription[] = L"Subtítulos Closed Caption para ISDB-Tb Internacional (ABNT NBR 15606-1)";
const wchar_t kWorkerWndClass[] = L"TVCaptionISDBTb_WorkerWnd";

constexpr UINT WM_APP_PES_READY      = WM_APP + 1;
constexpr UINT WM_APP_RESET_STREAMS  = WM_APP + 2;
constexpr UINT WM_APP_REBIND_OVERLAY = WM_APP + 3;
constexpr UINT WM_APP_CONTAINER_MOVE = WM_APP + 4;

constexpr UINT_PTR TIMER_ID_EXPIRE      = 1;
constexpr UINT_PTR TIMER_ID_SYNC_LAYOUT = 2;

enum {
    CMD_SWITCH_LANG = 1,
    CMD_TOGGLE_BG   = 2,
};

struct EnumVideoContainerCtx {
    DWORD pid;
    HWND hwndFound;
};

BOOL CALLBACK EnumVideoContainerProc(HWND hwnd, LPARAM lParam) {
    auto* ctx = reinterpret_cast<EnumVideoContainerCtx*>(lParam);
    DWORD wndPid = 0;
    GetWindowThreadProcessId(hwnd, &wndPid);
    if (wndPid == ctx->pid) {
        wchar_t cls[64] = {};
        if (GetClassNameW(hwnd, cls, _countof(cls)) > 0 && wcscmp(cls, L"TVTest Video Container") == 0) {
            ctx->hwndFound = hwnd;
            return FALSE;
        }
        EnumChildWindows(hwnd, EnumVideoContainerProc, lParam);
        if (ctx->hwndFound) return FALSE;
    }
    return TRUE;
}

}  // namespace

TVTest::CTVTestPlugin* CreatePluginClass() {
    return new CTVCaptionISDBTb();
}

CTVCaptionISDBTb::CTVCaptionISDBTb() = default;

CTVCaptionISDBTb::~CTVCaptionISDBTb() = default;

bool CTVCaptionISDBTb::GetPluginInfo(TVTest::PluginInfo* pInfo) {
    pInfo->Type           = TVTest::PLUGIN_TYPE_NORMAL;
    pInfo->Flags          = TVTest::PLUGIN_FLAG_HASSETTINGS;
    pInfo->pszPluginName  = kPluginName;
    pInfo->pszCopyright   = kPluginCopyright;
    pInfo->pszDescription = kPluginDescription;
    return true;
}

bool CTVCaptionISDBTb::Initialize() {
    wchar_t modulePath[MAX_PATH] = {};
    if (GetModuleFileNameW(g_hinstDLL, modulePath, _countof(modulePath)) > 0) {
        ini_path_ = modulePath;
        size_t dotPos = ini_path_.find_last_of(L'.');
        if (dotPos != std::wstring::npos) {
            ini_path_.replace(dotPos, std::wstring::npos, L".ini");
        } else {
            ini_path_ += L".ini";
        }
    }

    LoadSettings();
    overlay_.Initialize(g_hinstDLL);

    WNDCLASSW wc = {};
    if (!GetClassInfoW(g_hinstDLL, kWorkerWndClass, &wc)) {
        wc.lpfnWndProc   = WorkerWndProc;
        wc.hInstance     = g_hinstDLL;
        wc.lpszClassName = kWorkerWndClass;
        RegisterClassW(&wc);
    }

    m_pApp->RegisterCommand(CMD_SWITCH_LANG, L"SwitchLang", L"Cambiar idioma de subtítulos (1/2)");
    m_pApp->RegisterCommand(CMD_TOGGLE_BG,   L"ToggleBackground", L"Alternar fondo de subtítulos");
    m_pApp->SetEventCallback(EventCallback, this);

    return true;
}

bool CTVCaptionISDBTb::Finalize() {
    if (m_pApp->IsPluginEnabled() || hwnd_worker_.load() != nullptr) {
        EnablePlugin(false);
    }
    overlay_.Finalize();
    UnregisterClassW(kWorkerWndClass, g_hinstDLL);
    return true;
}

void CTVCaptionISDBTb::LoadSettings() {
    if (ini_path_.empty()) return;

    int configured = GetPrivateProfileIntW(L"Settings", L"Configured", 0, ini_path_.c_str());
    wchar_t fontBuf[128] = {};
    GetPrivateProfileStringW(L"Settings", L"FontName", L"Arial", fontBuf, _countof(fontBuf), ini_path_.c_str());
    settings_.font_name = fontBuf;

    settings_.use_freetype       = GetPrivateProfileIntW(L"Settings", L"UseFreeType", 1, ini_path_.c_str()) != 0;
    settings_.no_background      = GetPrivateProfileIntW(L"Settings", L"NoBackground", 0, ini_path_.c_str()) != 0;
    settings_.force_stroke       = GetPrivateProfileIntW(L"Settings", L"ForceStroke", 0, ini_path_.c_str()) != 0;
    settings_.proportional_latin = GetPrivateProfileIntW(L"Settings", L"ProportionalLatin", 1, ini_path_.c_str()) != 0;
    int stroke_tenths       = GetPrivateProfileIntW(L"Settings", L"StrokeWidthTenths", 25, ini_path_.c_str());
    settings_.stroke_width  = std::max(0.0f, static_cast<float>(stroke_tenths) / 10.0f);
    settings_.encoding_mode = GetPrivateProfileIntW(L"Settings", L"EncodingScheme", 0, ini_path_.c_str());
    settings_.normalize_nsz = GetPrivateProfileIntW(L"Settings", L"NormalizeLatinSpacing", 1, ini_path_.c_str()) != 0;

    settings_.bg_opacity_pct = std::clamp<int>(GetPrivateProfileIntW(L"Settings", L"BgOpacityPct", 85, ini_path_.c_str()), 0, 100);
    settings_.text_scale_pct = std::clamp<int>(GetPrivateProfileIntW(L"Settings", L"TextScalePct", 100, ini_path_.c_str()), 50, 150);
    settings_.bg_width_pct   = std::clamp<int>(GetPrivateProfileIntW(L"Settings", L"BgWidthPct", 100, ini_path_.c_str()), 60, 150);
    settings_.bg_height_pad  = std::clamp<int>(GetPrivateProfileIntW(L"Settings", L"BgHeightPad", 16, ini_path_.c_str()), 0, 40);
    settings_.line_gap_px    = std::clamp<int>(GetPrivateProfileIntW(L"Settings", L"LineGapPx", 0, ini_path_.c_str()), 0, 30);
    settings_.sync_delay_ms  = std::clamp<int>(static_cast<int>(GetPrivateProfileIntW(L"Settings", L"SyncDelayMs", 400, ini_path_.c_str())), -2000, 2000);

    if (!configured) {
        SaveSettings();
    }
}

void CTVCaptionISDBTb::SaveSettings() const {
    if (ini_path_.empty()) return;

    auto writeInt = [&](const wchar_t* key, int val) {
        wchar_t buf[32] = {};
        swprintf_s(buf, L"%d", val);
        WritePrivateProfileStringW(L"Settings", key, buf, ini_path_.c_str());
    };

    WritePrivateProfileStringW(L"Settings", L"Configured", L"1", ini_path_.c_str());
    WritePrivateProfileStringW(L"Settings", L"FontName", settings_.font_name.c_str(), ini_path_.c_str());
    writeInt(L"UseFreeType",           settings_.use_freetype ? 1 : 0);
    writeInt(L"NoBackground",          settings_.no_background ? 1 : 0);
    writeInt(L"ForceStroke",           settings_.force_stroke ? 1 : 0);
    writeInt(L"ProportionalLatin",     settings_.proportional_latin ? 1 : 0);
    writeInt(L"StrokeWidthTenths",     static_cast<int>(std::round(settings_.stroke_width * 10.0f)));
    writeInt(L"EncodingScheme",        settings_.encoding_mode);
    writeInt(L"NormalizeLatinSpacing", settings_.normalize_nsz ? 1 : 0);
    writeInt(L"BgOpacityPct",          settings_.bg_opacity_pct);
    writeInt(L"TextScalePct",          settings_.text_scale_pct);
    writeInt(L"BgWidthPct",            settings_.bg_width_pct);
    writeInt(L"BgHeightPad",           settings_.bg_height_pad);
    writeInt(L"LineGapPx",             settings_.line_gap_px);
    writeInt(L"SyncDelayMs",           settings_.sync_delay_ms);
}

bool CTVCaptionISDBTb::OpenSettingsDialog(HWND hwndOwner) {
    isdbtb::PluginSettings copy = settings_;
    if (!isdbtb::ShowSettingsDialog(hwndOwner, g_hinstDLL, copy)) {
        return false;
    }

    settings_ = std::move(copy);
    SaveSettings();

    if (m_pApp->IsPluginEnabled()) {
        ApplyLiveSettings();
    }
    return true;
}

void CTVCaptionISDBTb::ApplyLiveSettings() {
    m_pApp->SetPluginCommandState(CMD_TOGGLE_BG, settings_.no_background ? TVTest::PLUGIN_COMMAND_STATE_CHECKED : 0);

    for (int i = 0; i < STREAM_MAX; ++i) {
        auto idx = static_cast<StreamIndex>(i);
        auto saved_cap = last_raw_caption_[i];
        int64_t saved_pts = last_render_pts_[i];
        ULONGLONG saved_exp = expire_tick_[i];

        if (InitAribCaption(idx)) {
            last_raw_caption_[i] = saved_cap;
            last_render_pts_[i]  = saved_pts;
            expire_tick_[i]      = saved_exp;

            if (saved_cap.has_value() && saved_pts >= 0 && renderer_[i]) {
                aribcaption::Caption capCopy = *saved_cap;
                NormalizeLatinCaption(capCopy, profile_c_, last_eit_lang_[i]);
                renderer_[i]->AppendCaption(std::move(capCopy));
                RenderStream(idx, true);
            }
        }
    }
}

bool CTVCaptionISDBTb::EnablePlugin(bool fEnable) {
    if (fEnable) {
        LoadSettings();
        second_language_ = false;
        profile_c_ = false;

        if (!InitAribCaption(STREAM_CAPTION) || !InitAribCaption(STREAM_SUPERIMPOSE)) {
            return false;
        }

        {
            std::lock_guard<std::mutex> lock(demux_mutex_);
            demuxer_.Reset();
            pes_queue_.clear();
        }
        pending_pes_.clear();
        UpdateActiveServiceInfo();

        HWND worker = CreateWindowExW(0, kWorkerWndClass, nullptr, 0, 0, 0, 0, 0,
                                      HWND_MESSAGE, nullptr, g_hinstDLL, this);
        if (!worker) {
            return false;
        }
        hwnd_worker_.store(worker);

        m_pApp->SetStreamCallback(0, StreamCallback, this);
        m_pApp->SetWindowMessageCallback(WindowMsgCallback, this);
        m_pApp->SetPluginCommandState(CMD_SWITCH_LANG, 0);
        m_pApp->SetPluginCommandState(CMD_TOGGLE_BG, settings_.no_background ? TVTest::PLUGIN_COMMAND_STATE_CHECKED : 0);

        m_pApp->AddLog(L"TVCaptionISDBTb: Plugin activado (libaribcaption master + FreeType estático).");
        return true;
    } else {
        m_pApp->SetWindowMessageCallback(nullptr, nullptr);
        m_pApp->SetStreamCallback(TVTest::STREAM_CALLBACK_REMOVE, StreamCallback);

        HWND worker = hwnd_worker_.exchange(nullptr);
        if (worker) {
            DestroyWindow(worker);
        }

        overlay_.ClearAll();
        overlay_.SetContainerWindow(nullptr);
        pending_pes_.clear();

        for (int i = 0; i < STREAM_MAX; ++i) {
            renderer_[i].reset();
            decoder_[i].reset();
            context_[i].reset();
        }

        m_pApp->SetPluginCommandState(CMD_SWITCH_LANG, TVTest::PLUGIN_COMMAND_STATE_DISABLED);
        m_pApp->SetPluginCommandState(CMD_TOGGLE_BG, TVTest::PLUGIN_COMMAND_STATE_DISABLED);
        return true;
    }
}

bool CTVCaptionISDBTb::InitAribCaption(StreamIndex index) {
    auto ctx = std::make_unique<aribcaption::Context>();
    auto dec = std::make_unique<aribcaption::Decoder>(*ctx);
    auto ren = std::make_unique<aribcaption::Renderer>(*ctx);

    aribcaption::CaptionType capType = (index == STREAM_CAPTION)
        ? aribcaption::CaptionType::kCaption
        : aribcaption::CaptionType::kSuperimpose;

    aribcaption::EncodingScheme scheme = aribcaption::EncodingScheme::kABNT_NBR_15606_1_Latin;
    if (settings_.encoding_mode == 0) {
        scheme = aribcaption::EncodingScheme::kAuto;
    } else if (settings_.encoding_mode == 1) {
        scheme = aribcaption::EncodingScheme::kARIB_STD_B24_JIS;
    } else if (settings_.encoding_mode == 2) {
        scheme = aribcaption::EncodingScheme::kARIB_STD_B24_UTF8;
    }

    if (!dec->Initialize(scheme,
                         capType,
                         profile_c_ ? aribcaption::Profile::kProfileC : aribcaption::Profile::kProfileA,
                         second_language_ ? aribcaption::LanguageId::kSecond : aribcaption::LanguageId::kFirst)) {
        return false;
    }
    dec->SetReplaceMSZFullWidthAlphanumeric(true);
    dec->SetReplaceMSZFullWidthJapanese(true);

    aribcaption::TextRendererType textRenType = settings_.use_freetype
        ? aribcaption::TextRendererType::kFreetype
        : aribcaption::TextRendererType::kDirectWrite;

    if (!ren->Initialize(capType, aribcaption::FontProviderType::kAuto, textRenType)) {
        // Fallback to Auto if requested renderer fails
        if (!ren->Initialize(capType, aribcaption::FontProviderType::kAuto, aribcaption::TextRendererType::kAuto)) {
            return false;
        }
    }

    std::vector<std::string> fonts;
    if (!settings_.font_name.empty()) {
        fonts.push_back(aribcaption::wchar::WideStringToUTF8(settings_.font_name));
    }
    fonts.push_back("Arial");
    fonts.push_back("Segoe UI");
    fonts.push_back("Segoe UI Symbol");
    fonts.push_back("sans-serif");
    ren->SetDefaultFontFamily(fonts, true);

    ren->SetForceNoBackground(settings_.no_background || settings_.bg_opacity_pct == 0);
    ren->SetForceStrokeText(settings_.force_stroke);
    ren->SetStrokeWidth(settings_.stroke_width);
    ren->SetProportionalLatin(settings_.proportional_latin);
    ren->SetLatinTrackingScale(static_cast<float>(std::clamp(settings_.bg_width_pct, 60, 150)) / 100.0f);
    ren->SetReplaceDRCS(true);

    // Destroy old Renderer and Decoder BEFORE destroying the old Context (libaribcaption contract)
    renderer_[index].reset();
    decoder_[index].reset();
    context_[index].reset();

    context_[index]  = std::move(ctx);
    decoder_[index]  = std::move(dec);
    renderer_[index] = std::move(ren);

    last_render_pts_[index] = -1;
    expire_tick_[index] = 0;
    return true;
}

void CTVCaptionISDBTb::ResetDecoders() {
    overlay_.ClearAll();
    pending_pes_.clear();
    for (int i = 0; i < STREAM_MAX; ++i) {
        if (decoder_[i]) {
            decoder_[i]->Flush();
            decoder_[i]->SetProfile(profile_c_ ? aribcaption::Profile::kProfileC : aribcaption::Profile::kProfileA);
            decoder_[i]->SwitchLanguage(second_language_ ? aribcaption::LanguageId::kSecond : aribcaption::LanguageId::kFirst);
        }
        if (renderer_[i]) {
            renderer_[i]->Flush();
        }
        last_raw_caption_[i].reset();
        last_render_pts_[i] = -1;
        expire_tick_[i] = 0;
        last_eit_lang_[i] = 0;
    }
}

void CTVCaptionISDBTb::UpdateActiveServiceInfo() {
    uint16_t serviceId = 0;
    int videoPid = -1;
    int subPid = -1;

    int sIdx = m_pApp->GetService();
    TVTest::ServiceInfo si = {};
    if (sIdx >= 0 && m_pApp->GetServiceInfo(sIdx, &si)) {
        serviceId = si.ServiceID;
        if (si.VideoPID > 0) videoPid = si.VideoPID;
        if (si.SubtitlePID > 0) subPid = si.SubtitlePID;
    }

    std::lock_guard<std::mutex> lock(demux_mutex_);
    demuxer_.SetActiveService(serviceId, videoPid, subPid);
}

void CTVCaptionISDBTb::NormalizeLatinCaption(aribcaption::Caption& caption, bool is_profile_c, uint32_t eit_lang_code) const {
    if (caption.iso6392_language_code == 0) {
        // ABNT NBR 15604 Clause 12: prefer EIT-signaled caption language before defaulting to Spanish
        caption.iso6392_language_code = (eit_lang_code != 0) ? eit_lang_code : aribcaption::ThreeCC("spa");
    }

    const float text_scale = static_cast<float>(std::clamp(settings_.text_scale_pct, 50, 150)) / 100.0f;
    const float width_scale = static_cast<float>(std::clamp(settings_.bg_width_pct, 60, 150)) / 100.0f;
    const int target_vpad = is_profile_c
        ? std::max(2, (settings_.bg_height_pad * 6) / 16)
        : settings_.bg_height_pad;
    const uint8_t target_alpha = static_cast<uint8_t>((std::clamp(settings_.bg_opacity_pct, 0, 100) * 255) / 100);

    for (auto& region : caption.regions) {
        if (region.chars.empty()) continue;

        const int orig_center_x = region.x + region.width / 2;
        const int orig_center_y = region.y + region.height / 2;
        bool need_repack_x = (settings_.text_scale_pct != 100 ||
                              (!settings_.proportional_latin && settings_.bg_width_pct != 100));

        for (auto& ch : region.chars) {
            if (settings_.normalize_nsz && !is_profile_c &&
                ch.char_width >= ch.char_height && ch.char_width >= 30 &&
                ch.char_horizontal_scale > 0.6f && ch.char_vertical_scale <= 1.1f) {
                ch.char_horizontal_scale = 0.5f;
                ch.char_horizontal_spacing = 2;
                need_repack_x = true;
            }

            if (settings_.text_scale_pct != 100) {
                ch.char_width  = std::max(8, static_cast<int>(std::round(ch.char_width * text_scale)));
                ch.char_height = std::max(8, static_cast<int>(std::round(ch.char_height * text_scale)));
            }

            if (!settings_.proportional_latin && settings_.bg_width_pct != 100) {
                ch.char_width = std::max(8, static_cast<int>(std::round(ch.char_width * width_scale)));
                ch.char_horizontal_spacing = std::max(0, static_cast<int>(std::round(ch.char_horizontal_spacing * width_scale)));
            }

            ch.char_vertical_spacing = target_vpad;

            if (ch.back_color.a > 0) {
                ch.back_color.a = target_alpha;
            }
        }

        if (need_repack_x) {
            int total_w = 0;
            for (const auto& ch : region.chars) {
                total_w += ch.section_width();
            }
            int new_x = std::clamp(orig_center_x - total_w / 2, 0, std::max(0, caption.plane_width - total_w));
            region.x = new_x;
            int cur_x = new_x;
            for (auto& ch : region.chars) {
                ch.x = cur_x;
                cur_x += ch.section_width();
            }
            region.width = cur_x - region.x;
        }

        int max_h = 0;
        for (const auto& ch : region.chars) {
            max_h = std::max(max_h, ch.section_height());
        }
        if (max_h > 0 && max_h != region.height) {
            int new_y = std::clamp(orig_center_y - max_h / 2, 0, std::max(0, caption.plane_height - max_h));
            region.y = new_y;
            region.height = max_h;
            for (auto& ch : region.chars) {
                ch.y = new_y;
            }
        }
    }

    // Prevent vertical & horizontal collisions between subtitle blocks/lines
    const int min_gap = is_profile_c
        ? std::max(0, (settings_.line_gap_px + 1) / 2)
        : std::max(0, settings_.line_gap_px);

    if (caption.regions.size() > 1) {
        std::vector<size_t> order(caption.regions.size());
        for (size_t i = 0; i < order.size(); ++i) order[i] = i;

        std::sort(order.begin(), order.end(), [&](size_t a, size_t b) {
            const auto& ra = caption.regions[a];
            const auto& rb = caption.regions[b];
            if (std::abs(ra.y - rb.y) > std::min(ra.height, rb.height) / 2) {
                return ra.y < rb.y;
            }
            return ra.x < rb.x;
        });

        // Group regions into visual rows (regions on the same vertical band)
        std::vector<std::vector<size_t>> rows;
        for (size_t idx : order) {
            const auto& r = caption.regions[idx];
            if (rows.empty()) {
                rows.push_back({idx});
            } else {
                const auto& prev = caption.regions[rows.back().front()];
                if (std::abs(r.y - prev.y) <= std::max(8, std::min(r.height, prev.height) / 2)) {
                    rows.back().push_back(idx);
                } else {
                    rows.push_back({idx});
                }
            }
        }

        // Resolve horizontal collisions within the same row
        for (auto& row : rows) {
            for (size_t j = 1; j < row.size(); ++j) {
                auto& left_r  = caption.regions[row[j - 1]];
                auto& right_r = caption.regions[row[j]];
                int min_x = left_r.x + left_r.width + min_gap;
                if (right_r.x < min_x) {
                    int dx = min_x - right_r.x;
                    right_r.x += dx;
                    for (auto& ch : right_r.chars) {
                        ch.x += dx;
                    }
                }
            }
        }

        // Resolve vertical collisions bottom-up so bottom lines stay anchored
        for (size_t r = rows.size(); r-- > 1; ) {
            int lower_top = caption.plane_height;
            for (size_t idx : rows[r]) {
                lower_top = std::min(lower_top, caption.regions[idx].y);
            }
            int upper_bottom = 0;
            for (size_t idx : rows[r - 1]) {
                upper_bottom = std::max(upper_bottom, caption.regions[idx].y + caption.regions[idx].height);
            }
            int required_bottom = lower_top - min_gap;
            if (upper_bottom > required_bottom) {
                int shift_up = upper_bottom - required_bottom;
                for (size_t idx : rows[r - 1]) {
                    auto& reg = caption.regions[idx];
                    int new_y = std::max(0, reg.y - shift_up);
                    int dy = new_y - reg.y;
                    reg.y = new_y;
                    for (auto& ch : reg.chars) {
                        ch.y += dy;
                    }
                }
            }
        }
    }
}

void CTVCaptionISDBTb::OnPesPacketsReady() {
    std::deque<isdbtb::SubtitlePesPacket> batch;
    {
        std::lock_guard<std::mutex> lock(demux_mutex_);
        batch.swap(pes_queue_);
    }

    const ULONGLONG now_ms = GetTickCount64();
    for (auto& pkt : batch) {
        // ARIB STD-B37 §9.3.1: synchronize 0xBD caption PES packets against stream PCR + viewer delay
        if (!pkt.is_superimpose && pkt.pts_90k >= 0 && pkt.pcr_90k >= 0) {
            int64_t diff_90k = (pkt.pts_90k - pkt.pcr_90k) & 0x1FFFFFFFFLL;
            if (diff_90k >= 0x100000000LL) {
                diff_90k -= 0x200000000LL;
            }
            int64_t wait_ms = (diff_90k / 90) + settings_.sync_delay_ms;
            if (wait_ms > 20 && wait_ms <= 5000) {
                if (pending_pes_.size() < 128) {
                    PendingPes item;
                    item.pkt = std::move(pkt);
                    item.release_tick_ms = now_ms + static_cast<ULONGLONG>(wait_ms);
                    pending_pes_.push_back(std::move(item));
                }
                continue;
            }
        }
        ProcessCaptionPacket(pkt);
    }

    DrainDuePendingPes();
}

void CTVCaptionISDBTb::DrainDuePendingPes() {
    if (pending_pes_.empty()) return;
    const ULONGLONG now_ms = GetTickCount64();

    while (!pending_pes_.empty()) {
        // Release in order once due (or if head is due)
        auto it = pending_pes_.begin();
        if (now_ms < it->release_tick_ms) {
            break;
        }
        PendingPes due = std::move(*it);
        pending_pes_.erase(it);
        ProcessCaptionPacket(due.pkt);
    }
}

void CTVCaptionISDBTb::MergeIncrementalCaption(aribcaption::Caption& base, const aribcaption::Caption& delta) const {
    base.pts = delta.pts;
    base.wait_duration = delta.wait_duration;
    base.flags = delta.flags;
    if (delta.iso6392_language_code != 0) {
        base.iso6392_language_code = delta.iso6392_language_code;
    }
    for (const auto& kv : delta.drcs_map) {
        base.drcs_map[kv.first] = kv.second;
    }

    for (const auto& nr : delta.regions) {
        if (nr.chars.empty()) continue;

        bool merged = false;
        for (auto& er : base.regions) {
            int row_tol = std::max(8, std::min(er.height, nr.height) / 2);
            if (std::abs(er.y - nr.y) <= row_tol) {
                // Same visual line: check if contiguous or overlapping horizontally
                int er_right = er.x + er.width;
                int nr_right = nr.x + nr.width;
                if (nr.x >= er_right - 4 && nr.x <= er_right + 4) {
                    er.chars.insert(er.chars.end(), nr.chars.begin(), nr.chars.end());
                    er.width = nr_right - er.x;
                    er.height = std::max(er.height, nr.height);
                    merged = true;
                    break;
                } else if (nr.x < er_right && nr_right > er.x) {
                    // Overwrite overlapping character positions cleanly
                    er.chars.erase(
                        std::remove_if(er.chars.begin(), er.chars.end(), [&](const aribcaption::CaptionChar& c) {
                            return c.x >= nr.x && c.x < nr_right;
                        }),
                        er.chars.end());
                    er.chars.insert(er.chars.end(), nr.chars.begin(), nr.chars.end());
                    std::sort(er.chars.begin(), er.chars.end(), [](const aribcaption::CaptionChar& a, const aribcaption::CaptionChar& b) {
                        return a.x < b.x;
                    });
                    if (!er.chars.empty()) {
                        er.x = er.chars.front().x;
                        er.width = (er.chars.back().x + er.chars.back().section_width()) - er.x;
                    }
                    er.height = std::max(er.height, nr.height);
                    merged = true;
                    break;
                }
            }
        }

        if (!merged) {
            base.regions.push_back(nr);
        }
    }

    // Keep at most 4 visual lines during live Roll-Up / Paint-On so old lines scroll off cleanly
    if (base.regions.size() > 4) {
        std::vector<int> ys;
        for (const auto& r : base.regions) {
            bool found = false;
            for (int y : ys) {
                if (std::abs(y - r.y) <= std::max(8, r.height / 2)) {
                    found = true;
                    break;
                }
            }
            if (!found) ys.push_back(r.y);
        }
        if (ys.size() > 4) {
            std::sort(ys.begin(), ys.end());
            int min_keep_y = ys[ys.size() - 4];
            base.regions.erase(
                std::remove_if(base.regions.begin(), base.regions.end(), [&](const aribcaption::CaptionRegion& r) {
                    return r.y < min_keep_y - std::max(8, r.height / 2);
                }),
                base.regions.end());
        }
    }
}

void CTVCaptionISDBTb::ProcessCaptionPacket(const isdbtb::SubtitlePesPacket& pkt) {
    if (!preview_enabled_ || pkt.payload.empty()) return;

    if (pkt.is_profile_c != profile_c_) {
        profile_c_ = pkt.is_profile_c;
        for (int i = 0; i < STREAM_MAX; ++i) {
            if (decoder_[i]) {
                decoder_[i]->SetProfile(profile_c_ ? aribcaption::Profile::kProfileC : aribcaption::Profile::kProfileA);
                decoder_[i]->Flush();
            }
        }
    }

    StreamIndex idx = pkt.is_superimpose ? STREAM_SUPERIMPOSE : STREAM_CAPTION;
    if (!decoder_[idx] || !renderer_[idx]) return;

    ULONGLONG now_ms = GetTickCount64();
    int64_t decode_pts = std::max<int64_t>(static_cast<int64_t>(now_ms), last_render_pts_[idx] + 1);

    aribcaption::DecodeResult decRes;
    aribcaption::DecodeStatus status = decoder_[idx]->Decode(
        pkt.payload.data(), pkt.payload.size(), decode_pts, decRes);

    if (status != aribcaption::DecodeStatus::kGotCaption || !decRes.caption) {
        return;
    }

    bool clear_screen = (decRes.caption->flags & aribcaption::CaptionFlags::kCaptionFlagsClearScreen) != 0;
    bool has_regions  = !decRes.caption->regions.empty();
    int64_t wait_dur  = decRes.caption->wait_duration;

    if (clear_screen && !has_regions) {
        overlay_.ClearStream(idx);
        renderer_[idx]->Flush();
        last_raw_caption_[idx].reset();
        last_render_pts_[idx] = -1;
        expire_tick_[idx] = 0;
        return;
    }

    // ARIB STD-B37 §4.2: Support incremental / Paint-On / Roll-Up updates when CS (0x0C) is omitted
    if (!clear_screen && has_regions && last_raw_caption_[idx].has_value() &&
        last_raw_caption_[idx]->plane_width == decRes.caption->plane_width &&
        last_raw_caption_[idx]->plane_height == decRes.caption->plane_height) {
        MergeIncrementalCaption(*last_raw_caption_[idx], *decRes.caption);
    } else {
        last_raw_caption_[idx] = *decRes.caption;
    }

    uint32_t eit_lang = (second_language_ && pkt.eit_lang2 != 0) ? pkt.eit_lang2 : pkt.eit_lang1;
    last_eit_lang_[idx] = eit_lang;

    aribcaption::Caption renderCap = *last_raw_caption_[idx];
    NormalizeLatinCaption(renderCap, profile_c_, eit_lang);

    if ((decRes.caption->flags & aribcaption::CaptionFlags::kCaptionFlagsWaitDuration) &&
        wait_dur > 0 && wait_dur != aribcaption::DURATION_INDEFINITE) {
        expire_tick_[idx] = now_ms + static_cast<ULONGLONG>(wait_dur);
    } else {
        // Default safety timeout (12 seconds) in case broadcaster omits clear packet
        expire_tick_[idx] = now_ms + 12000;
    }

    renderer_[idx]->AppendCaption(std::move(renderCap));
    last_render_pts_[idx] = decode_pts;
    RenderStream(idx, false);
}

void CTVCaptionISDBTb::RenderStream(StreamIndex index, bool redraw_only) {
    if (last_render_pts_[index] < 0 || !renderer_[index]) return;

    if (!hwnd_container_ || !IsWindow(hwnd_container_)) {
        hwnd_container_ = FindVideoContainer();
        overlay_.SetContainerWindow(hwnd_container_);
    }

    RECT rcVideo = {};
    if (!GetVideoContainerRect(&rcVideo)) return;

    int video_w = rcVideo.right - rcVideo.left;
    int video_h = rcVideo.bottom - rcVideo.top;
    if (video_w < 16 || video_h < 16) return;

    if (!renderer_[index]->SetFrameSize(video_w, video_h)) return;

    aribcaption::RenderResult renRes;
    aribcaption::RenderStatus status = renderer_[index]->Render(last_render_pts_[index], renRes);

    if (status == aribcaption::RenderStatus::kGotImage ||
        (status == aribcaption::RenderStatus::kGotImageUnchanged && redraw_only)) {
        overlay_.RenderImages(index, renRes.images, rcVideo, profile_c_);
    } else if (status == aribcaption::RenderStatus::kNoImage) {
        overlay_.ClearStream(index);
    }
}

void CTVCaptionISDBTb::CheckExpirations() {
    ULONGLONG now_ms = GetTickCount64();
    for (int i = 0; i < STREAM_MAX; ++i) {
        if (expire_tick_[i] > 0 && now_ms >= expire_tick_[i]) {
            expire_tick_[i] = 0;
            last_raw_caption_[i].reset();
            last_render_pts_[i] = -1;
            overlay_.ClearStream(i);
            if (renderer_[i]) {
                renderer_[i]->Flush();
            }
        }
    }
}

HWND CTVCaptionISDBTb::FindVideoContainer() const {
    EnumVideoContainerCtx ctx = {GetCurrentProcessId(), nullptr};
    EnumWindows(EnumVideoContainerProc, reinterpret_cast<LPARAM>(&ctx));
    return ctx.hwndFound;
}

bool CTVCaptionISDBTb::GetVideoContainerRect(RECT* pVideoRect) const {
    if (!hwnd_container_ || !GetClientRect(hwnd_container_, pVideoRect)) {
        return false;
    }

    RECT rc = *pVideoRect;
    int aspectX = 16;
    int aspectY = 9;
    double cropX = 1.0;

    TVTest::VideoInfo vi = {};
    if (m_pApp->GetVideoInfo(&vi)) {
        if (vi.Height > 0 && vi.Height <= 576 &&
            vi.XAspect > 0 && vi.YAspect > 0 && vi.YAspect * 4 == 3 * vi.XAspect) {
            aspectX = 4;
            aspectY = 3;
        }
        if (vi.Width > 0 && vi.SourceRect.right > vi.SourceRect.left) {
            cropX = static_cast<double>(vi.SourceRect.right - vi.SourceRect.left) / vi.Width;
        }
    }

    if (cropX <= 0.0) cropX = 1.0;

    if (aspectX * cropX * rc.bottom < aspectY * rc.right) {
        pVideoRect->left   = (rc.right - static_cast<int>(aspectX * cropX * rc.bottom / aspectY)) / 2;
        pVideoRect->right  = rc.right - pVideoRect->left;
        pVideoRect->top    = 0;
        pVideoRect->bottom = rc.bottom;
    } else {
        pVideoRect->top    = (rc.bottom - static_cast<int>(aspectY * rc.right / (aspectX * cropX))) / 2;
        pVideoRect->bottom = rc.bottom - pVideoRect->top;
        pVideoRect->left   = 0;
        pVideoRect->right  = rc.right;
    }
    return true;
}

LRESULT CALLBACK CTVCaptionISDBTb::EventCallback(UINT Event, LPARAM lParam1, LPARAM lParam2, void* pClientData) {
    (void)lParam2;
    auto* pThis = static_cast<CTVCaptionISDBTb*>(pClientData);

    switch (Event) {
    case TVTest::EVENT_PLUGINENABLE:
        return pThis->EnablePlugin(lParam1 != 0) ? TRUE : FALSE;

    case TVTest::EVENT_PLUGINSETTINGS:
        return pThis->OpenSettingsDialog(reinterpret_cast<HWND>(lParam1)) ? TRUE : FALSE;

    case TVTest::EVENT_CHANNELCHANGE:
    case TVTest::EVENT_SERVICECHANGE:
        if (pThis->m_pApp->IsPluginEnabled()) {
            pThis->UpdateActiveServiceInfo();
            if (Event == TVTest::EVENT_CHANNELCHANGE) {
                pThis->reset_demux_requested_.store(true);
            } else {
                // Same-mux service switch: discard stale queued PES packets from the previous service
                std::lock_guard<std::mutex> lock(pThis->demux_mutex_);
                pThis->pes_queue_.clear();
            }
            if (HWND worker = pThis->hwnd_worker_.load()) {
                PostMessageW(worker, WM_APP_RESET_STREAMS, 0, 0);
            }
        }
        break;

    case TVTest::EVENT_SERVICEUPDATE:
        if (pThis->m_pApp->IsPluginEnabled()) {
            int prevCapPid = -1;
            {
                std::lock_guard<std::mutex> lock(pThis->demux_mutex_);
                prevCapPid = pThis->demuxer_.GetCaptionPid();
            }
            pThis->UpdateActiveServiceInfo();
            int newCapPid = -1;
            {
                std::lock_guard<std::mutex> lock(pThis->demux_mutex_);
                newCapPid = pThis->demuxer_.GetCaptionPid();
            }
            // Only reset active decoders/overlay if the caption PID actually changed;
            // periodic PMT/SDT/EIT refreshes must not clear live on-screen captions.
            if (newCapPid != prevCapPid) {
                if (HWND worker = pThis->hwnd_worker_.load()) {
                    PostMessageW(worker, WM_APP_RESET_STREAMS, 0, 0);
                }
            }
        }
        break;

    case TVTest::EVENT_FULLSCREENCHANGE:
        if (pThis->m_pApp->IsPluginEnabled()) {
            if (HWND worker = pThis->hwnd_worker_.load()) {
                PostMessageW(worker, WM_APP_REBIND_OVERLAY, 0, 0);
            }
        }
        break;

    case TVTest::EVENT_STANDBY:
        if (pThis->m_pApp->IsPluginEnabled()) {
            if (lParam1 != 0) {
                pThis->overlay_.ClearAll();
            } else if (HWND worker = pThis->hwnd_worker_.load()) {
                PostMessageW(worker, WM_APP_REBIND_OVERLAY, 0, 0);
            }
        }
        break;

    case TVTest::EVENT_PREVIEWCHANGE:
        if (pThis->m_pApp->IsPluginEnabled()) {
            pThis->preview_enabled_ = (lParam1 != 0);
            if (!pThis->preview_enabled_) {
                pThis->overlay_.ClearAll();
            }
        }
        break;

    case TVTest::EVENT_COMMAND:
        if (pThis->m_pApp->IsPluginEnabled()) {
            switch (static_cast<int>(lParam1)) {
            case CMD_SWITCH_LANG:
                pThis->second_language_ = !pThis->second_language_;
                pThis->m_pApp->SetPluginCommandState(
                    CMD_SWITCH_LANG,
                    pThis->second_language_ ? TVTest::PLUGIN_COMMAND_STATE_CHECKED : 0);
                if (HWND worker = pThis->hwnd_worker_.load()) {
                    PostMessageW(worker, WM_APP_RESET_STREAMS, 0, 0);
                }
                break;

            case CMD_TOGGLE_BG:
                pThis->settings_.no_background = !pThis->settings_.no_background;
                pThis->m_pApp->SetPluginCommandState(
                    CMD_TOGGLE_BG,
                    pThis->settings_.no_background ? TVTest::PLUGIN_COMMAND_STATE_CHECKED : 0);
                for (int i = 0; i < STREAM_MAX; ++i) {
                    if (pThis->renderer_[i]) {
                        pThis->renderer_[i]->SetForceNoBackground(
                            pThis->settings_.no_background || pThis->settings_.bg_opacity_pct == 0);
                    }
                }
                pThis->SaveSettings();
                pThis->RenderStream(STREAM_CAPTION, true);
                pThis->RenderStream(STREAM_SUPERIMPOSE, true);
                break;
            }
        }
        return TRUE;
    }
    return 0;
}

BOOL CALLBACK CTVCaptionISDBTb::StreamCallback(BYTE* pData, void* pClientData) {
    auto* pThis = static_cast<CTVCaptionISDBTb*>(pClientData);

    bool notify = false;
    {
        std::lock_guard<std::mutex> lock(pThis->demux_mutex_);
        if (pThis->reset_demux_requested_.exchange(false)) {
            pThis->demuxer_.Reset();
            pThis->pes_queue_.clear();
        }

        pThis->demuxer_.ProcessTsPacket(pData, [pThis, &notify](isdbtb::SubtitlePesPacket&& pkt) {
            if (pThis->pes_queue_.size() < 128) {
                pThis->pes_queue_.push_back(std::move(pkt));
                notify = true;
            }
        });
    }

    if (notify) {
        if (HWND worker = pThis->hwnd_worker_.load()) {
            PostMessageW(worker, WM_APP_PES_READY, 0, 0);
        }
    }
    return TRUE;
}

BOOL CALLBACK CTVCaptionISDBTb::WindowMsgCallback(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam, LRESULT* pResult, void* pUserData) {
    (void)hwnd;
    (void)lParam;
    (void)pResult;
    auto* pThis = static_cast<CTVCaptionISDBTb*>(pUserData);

    switch (uMsg) {
    case WM_MOVE:
        if (HWND worker = pThis->hwnd_worker_.load()) {
            PostMessageW(worker, WM_APP_CONTAINER_MOVE, 0, 0);
        }
        break;
    case WM_SIZE:
        if (wParam == SIZE_MINIMIZED) {
            pThis->overlay_.ClearAll();
        } else if (HWND worker = pThis->hwnd_worker_.load()) {
            PostMessageW(worker, WM_APP_CONTAINER_MOVE, 0, 0);
            SetTimer(worker, TIMER_ID_SYNC_LAYOUT, 150, nullptr);
        }
        break;
    }
    return FALSE;
}

LRESULT CALLBACK CTVCaptionISDBTb::WorkerWndProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam) {
    auto* pThis = reinterpret_cast<CTVCaptionISDBTb*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));

    switch (uMsg) {
    case WM_CREATE: {
        auto* pcs = reinterpret_cast<LPCREATESTRUCTW>(lParam);
        pThis = static_cast<CTVCaptionISDBTb*>(pcs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(pThis));
        pThis->preview_enabled_ = pThis->m_pApp->GetPreview();
        SetTimer(hwnd, TIMER_ID_EXPIRE, 40, nullptr);
        PostMessageW(hwnd, WM_APP_REBIND_OVERLAY, 0, 0);
        return 0;
    }
    case WM_DESTROY:
        KillTimer(hwnd, TIMER_ID_EXPIRE);
        KillTimer(hwnd, TIMER_ID_SYNC_LAYOUT);
        if (pThis) {
            pThis->overlay_.ClearAll();
        }
        return 0;

    case WM_TIMER:
        if (!pThis) return 0;
        if (wParam == TIMER_ID_EXPIRE) {
            pThis->DrainDuePendingPes();
            pThis->CheckExpirations();
            // Periodically refresh service info in case PMT arrived after service switch
            int capPid = -1;
            {
                std::lock_guard<std::mutex> lock(pThis->demux_mutex_);
                capPid = pThis->demuxer_.GetCaptionPid();
            }
            if (capPid < 0) {
                pThis->UpdateActiveServiceInfo();
            }
            return 0;
        } else if (wParam == TIMER_ID_SYNC_LAYOUT) {
            KillTimer(hwnd, TIMER_ID_SYNC_LAYOUT);
            pThis->RenderStream(STREAM_CAPTION, true);
            pThis->RenderStream(STREAM_SUPERIMPOSE, true);
            return 0;
        }
        break;

    case WM_APP_PES_READY:
        if (pThis) {
            pThis->OnPesPacketsReady();
        }
        return 0;

    case WM_APP_RESET_STREAMS:
        if (pThis) {
            pThis->UpdateActiveServiceInfo();
            pThis->ResetDecoders();
        }
        return 0;

    case WM_APP_REBIND_OVERLAY:
        if (pThis) {
            pThis->hwnd_container_ = pThis->FindVideoContainer();
            pThis->overlay_.SetContainerWindow(pThis->hwnd_container_);
            pThis->RenderStream(STREAM_CAPTION, true);
            pThis->RenderStream(STREAM_SUPERIMPOSE, true);
        }
        return 0;

    case WM_APP_CONTAINER_MOVE:
        if (pThis) {
            RECT rcVideo = {};
            if (pThis->GetVideoContainerRect(&rcVideo)) {
                pThis->overlay_.OnContainerMoved(rcVideo);
            }
        }
        return 0;
    }
    return DefWindowProcW(hwnd, uMsg, wParam, lParam);
}
