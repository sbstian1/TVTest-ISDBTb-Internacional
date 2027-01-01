#pragma once

#define NOMINMAX
#include <windows.h>
#include <vector>
#include <memory>
#include "aribcaption/image.hpp"

namespace isdbtb {

class RegionOsdWindow {
public:
    RegionOsdWindow();
    ~RegionOsdWindow();

    static bool RegisterWindowClass(HINSTANCE hinst);
    static void UnregisterWindowClass(HINSTANCE hinst);

    bool Create(HWND hwndContainer, HINSTANCE hinst);
    void Destroy();
    void SetRegionImage(const aribcaption::Image& img, int screen_x, int screen_y);
    void UpdateScreenPos(int screen_x, int screen_y);
    void Show();
    void Hide();

    int OffsetX() const { return offset_x_; }
    int OffsetY() const { return offset_y_; }
    void SetRelativeOffset(int ox, int oy) { offset_x_ = ox; offset_y_ = oy; }

private:
    static LRESULT CALLBACK WndProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam);

    HWND hwnd_ = nullptr;
    HWND hwnd_container_ = nullptr;
    int offset_x_ = 0;
    int offset_y_ = 0;
    int width_ = 0;
    int height_ = 0;
    bool visible_ = false;
};

class SubtitleOverlayManager {
public:
    SubtitleOverlayManager() = default;
    ~SubtitleOverlayManager();

    void Initialize(HINSTANCE hinst);
    void Finalize();
    void SetContainerWindow(HWND hwndContainer);
    void RenderImages(int stream_index, const std::vector<aribcaption::Image>& images, const RECT& rcVideo, bool is_profile_c);
    void ClearStream(int stream_index);
    void ClearAll();
    void OnContainerMoved(const RECT& rcVideo);

private:
    HINSTANCE hinst_ = nullptr;
    HWND hwnd_container_ = nullptr;
    HWND hwnd_root_ = nullptr;
    std::vector<std::unique_ptr<RegionOsdWindow>> pool_[2];
    size_t active_count_[2] = {0, 0};
};

}  // namespace isdbtb
