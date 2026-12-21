#pragma once

#define NOMINMAX
#include <windows.h>
#include <string>
#include <vector>
#include <deque>
#include <mutex>
#include <memory>
#include <atomic>
#include <optional>

#include "aribcaption/aribcaption.hpp"
#include "TsSubtitleDemuxer.hpp"
#include "SubtitleOverlay.hpp"
#include "SettingsDialog.hpp"

#include <algorithm>
using std::min;
using std::max;

#define TVTEST_PLUGIN_CLASS_IMPLEMENT
#define TVTEST_PLUGIN_VERSION TVTEST_PLUGIN_VERSION_(0, 0, 14)
#include "TVTestPlugin.h"

class CTVCaptionISDBTb : public TVTest::CTVTestPlugin {
public:
    CTVCaptionISDBTb();
    ~CTVCaptionISDBTb() override;

    bool GetPluginInfo(TVTest::PluginInfo* pInfo) override;
    bool Initialize() override;
    bool Finalize() override;

private:
    enum StreamIndex {
        STREAM_CAPTION = 0,
        STREAM_SUPERIMPOSE = 1,
        STREAM_MAX = 2
    };

    bool EnablePlugin(bool fEnable);
    bool OpenSettingsDialog(HWND hwndOwner);
    void LoadSettings();
    void SaveSettings() const;
    void ApplyLiveSettings();

    bool InitAribCaption(StreamIndex index);
    void ResetDecoders();
    void UpdateActiveServiceInfo();

    void OnPesPacketsReady();
    void DrainDuePendingPes();
    void ProcessCaptionPacket(const isdbtb::SubtitlePesPacket& pkt);
    void MergeIncrementalCaption(aribcaption::Caption& base, const aribcaption::Caption& delta) const;
    void NormalizeLatinCaption(aribcaption::Caption& caption, bool is_profile_c, uint32_t eit_lang_code) const;
    void RenderStream(StreamIndex index, bool redraw_only);
    void CheckExpirations();

    HWND FindVideoContainer() const;
    bool GetVideoContainerRect(RECT* pVideoRect) const;

    static LRESULT CALLBACK EventCallback(UINT Event, LPARAM lParam1, LPARAM lParam2, void* pClientData);
    static BOOL CALLBACK StreamCallback(BYTE* pData, void* pClientData);
    static BOOL CALLBACK WindowMsgCallback(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam, LRESULT* pResult, void* pUserData);
    static LRESULT CALLBACK WorkerWndProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam);

private:
    std::wstring ini_path_;
    isdbtb::PluginSettings settings_;
    bool second_language_ = false;

    std::atomic<HWND> hwnd_worker_{nullptr};
    HWND hwnd_container_ = nullptr;
    bool preview_enabled_ = true;
    bool profile_c_ = false;

    struct PendingPes {
        isdbtb::SubtitlePesPacket pkt;
        ULONGLONG release_tick_ms = 0;
    };

    std::mutex demux_mutex_;
    isdbtb::TsSubtitleDemuxer demuxer_;
    std::deque<isdbtb::SubtitlePesPacket> pes_queue_;
    std::deque<PendingPes> pending_pes_;
    std::atomic<bool> reset_demux_requested_{false};

    std::unique_ptr<aribcaption::Context> context_[STREAM_MAX];
    std::unique_ptr<aribcaption::Decoder> decoder_[STREAM_MAX];
    std::unique_ptr<aribcaption::Renderer> renderer_[STREAM_MAX];

    int64_t last_render_pts_[STREAM_MAX] = {-1, -1};
    ULONGLONG expire_tick_[STREAM_MAX] = {0, 0};
    uint32_t last_eit_lang_[STREAM_MAX] = {0, 0};
    std::optional<aribcaption::Caption> last_raw_caption_[STREAM_MAX];

    isdbtb::SubtitleOverlayManager overlay_;
};
