#include "SubtitleOverlay.hpp"
#include <algorithm>

namespace isdbtb {

namespace {
const wchar_t kOsdWindowClassName[] = L"TVCaptionISDBTb_RegionOSD";
}

RegionOsdWindow::RegionOsdWindow() = default;

RegionOsdWindow::~RegionOsdWindow() {
    Destroy();
}

bool RegionOsdWindow::RegisterWindowClass(HINSTANCE hinst) {
    WNDCLASSW wc = {};
    if (GetClassInfoW(hinst, kOsdWindowClassName, &wc)) {
        return true;
    }
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hinst;
    wc.lpszClassName = kOsdWindowClassName;
    return RegisterClassW(&wc) != 0;
}

void RegionOsdWindow::UnregisterWindowClass(HINSTANCE hinst) {
    if (hinst) {
        UnregisterClassW(kOsdWindowClassName, hinst);
    }
}

bool RegionOsdWindow::Create(HWND hwndContainer, HINSTANCE hinst) {
    HWND hwndOwner = hwndContainer ? GetAncestor(hwndContainer, GA_ROOT) : nullptr;
    if (hwnd_ && !IsWindow(hwnd_)) {
        hwnd_ = nullptr;
        visible_ = false;
    }
    if (hwnd_) {
        if (hwnd_container_ == hwndContainer && GetWindow(hwnd_, GW_OWNER) == hwndOwner) {
            return true;
        }
        Destroy();
    }

    hwnd_container_ = hwndContainer;
    if (!hwndContainer) return false;

    hwnd_ = CreateWindowExW(
        WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW,
        kOsdWindowClassName,
        nullptr,
        WS_POPUP,
        0, 0, 0, 0,
        hwndOwner ? hwndOwner : hwndContainer,
        nullptr,
        hinst,
        this);

    visible_ = false;
    return hwnd_ != nullptr;
}

void RegionOsdWindow::Destroy() {
    if (hwnd_) {
        HWND h = hwnd_;
        hwnd_ = nullptr;
        if (IsWindow(h)) {
            DestroyWindow(h);
        }
    }
    visible_ = false;
}

void RegionOsdWindow::SetRegionImage(const aribcaption::Image& img, int screen_x, int screen_y) {
    if (!hwnd_ || img.width <= 0 || img.height <= 0 || img.pixel_format != aribcaption::PixelFormat::kRGBA8888) {
        return;
    }
    const size_t min_row_bytes = static_cast<size_t>(img.width) * 4;
    if (static_cast<size_t>(img.stride) < min_row_bytes ||
        img.bitmap.size() < static_cast<size_t>(img.height) * static_cast<size_t>(img.stride)) {
        return;
    }

    width_ = img.width;
    height_ = img.height;

    BITMAPINFO bmi = {};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = width_;
    bmi.bmiHeader.biHeight = -height_;  // top-down DIB
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    void* pBits = nullptr;
    HDC hdcScreen = GetDC(nullptr);
    HDC hdcMem = CreateCompatibleDC(hdcScreen);
    HBITMAP hbm = CreateDIBSection(hdcScreen, &bmi, DIB_RGB_COLORS, &pBits, nullptr, 0);

    if (hbm && pBits) {
        for (int y = 0; y < height_; ++y) {
            const uint8_t* src = img.bitmap.data() + static_cast<size_t>(y) * img.stride;
            uint8_t* dst = static_cast<uint8_t*>(pBits) + static_cast<size_t>(y) * width_ * 4;
            for (int x = 0; x < width_; ++x) {
                uint8_t r = src[0];
                uint8_t g = src[1];
                uint8_t b = src[2];
                uint8_t a = src[3];
                // Exact premultiply for UpdateLayeredWindow (guarantees channel <= alpha)
                dst[0] = static_cast<uint8_t>((static_cast<uint16_t>(b) * a + 127) / 255);
                dst[1] = static_cast<uint8_t>((static_cast<uint16_t>(g) * a + 127) / 255);
                dst[2] = static_cast<uint8_t>((static_cast<uint16_t>(r) * a + 127) / 255);
                dst[3] = a;
                src += 4;
                dst += 4;
            }
        }

        HGDIOBJ hbmOld = SelectObject(hdcMem, hbm);
        POINT ptDst = {screen_x, screen_y};
        SIZE szWnd = {width_, height_};
        POINT ptSrc = {0, 0};
        BLENDFUNCTION blend = {AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};

        UpdateLayeredWindow(hwnd_, hdcScreen, &ptDst, &szWnd, hdcMem, &ptSrc, 0, &blend, ULW_ALPHA);
        SelectObject(hdcMem, hbmOld);
    }

    if (hbm) DeleteObject(hbm);
    if (hdcMem) DeleteDC(hdcMem);
    if (hdcScreen) ReleaseDC(nullptr, hdcScreen);
}

void RegionOsdWindow::UpdateScreenPos(int screen_x, int screen_y) {
    if (hwnd_) {
        SetWindowPos(hwnd_, nullptr, screen_x, screen_y, 0, 0,
                     SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    }
}

void RegionOsdWindow::Show() {
    if (hwnd_ && !visible_) {
        ShowWindow(hwnd_, SW_SHOWNOACTIVATE);
        visible_ = true;
    }
}

void RegionOsdWindow::Hide() {
    if (hwnd_ && visible_) {
        ShowWindow(hwnd_, SW_HIDE);
        visible_ = false;
    }
}

LRESULT CALLBACK RegionOsdWindow::WndProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam) {
    if (uMsg == WM_NCCREATE) {
        auto* pCS = reinterpret_cast<CREATESTRUCTW*>(lParam);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(pCS->lpCreateParams));
        return TRUE;
    }
    if (uMsg == WM_NCDESTROY) {
        auto* pThis = reinterpret_cast<RegionOsdWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (pThis && pThis->hwnd_ == hwnd) {
            pThis->hwnd_ = nullptr;
            pThis->visible_ = false;
        }
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        return DefWindowProcW(hwnd, uMsg, wParam, lParam);
    }
    switch (uMsg) {
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    case WM_NCHITTEST:
        return HTTRANSPARENT;
    }
    return DefWindowProcW(hwnd, uMsg, wParam, lParam);
}

SubtitleOverlayManager::~SubtitleOverlayManager() {
    ClearAll();
    pool_[0].clear();
    pool_[1].clear();
}

void SubtitleOverlayManager::Initialize(HINSTANCE hinst) {
    hinst_ = hinst;
    RegionOsdWindow::RegisterWindowClass(hinst);
}

void SubtitleOverlayManager::Finalize() {
    ClearAll();
    pool_[0].clear();
    pool_[1].clear();
    hwnd_container_ = nullptr;
    hwnd_root_ = nullptr;
    if (hinst_) {
        RegionOsdWindow::UnregisterWindowClass(hinst_);
        hinst_ = nullptr;
    }
}

void SubtitleOverlayManager::SetContainerWindow(HWND hwndContainer) {
    HWND hwndRoot = hwndContainer ? GetAncestor(hwndContainer, GA_ROOT) : nullptr;
    if (hwnd_container_ != hwndContainer || hwnd_root_ != hwndRoot) {
        ClearAll();
        pool_[0].clear();
        pool_[1].clear();
        hwnd_container_ = hwndContainer;
        hwnd_root_ = hwndRoot;
    }
}

void SubtitleOverlayManager::RenderImages(int stream_index, const std::vector<aribcaption::Image>& images, const RECT& rcVideo, bool is_profile_c) {
    if (stream_index < 0 || stream_index > 1 || !hwnd_container_) return;

    POINT ptContainer = {0, 0};
    if (!ClientToScreen(hwnd_container_, &ptContainer)) return;

    int shift_y = 0;
    if (is_profile_c && !images.empty()) {
        int video_h = rcVideo.bottom - rcVideo.top;
        shift_y = video_h;
        for (const auto& img : images) {
            shift_y = std::min(shift_y, video_h - (img.dst_y + img.height));
        }
    }

    auto& list = pool_[stream_index];
    size_t needed = images.size();
    while (list.size() < needed) {
        list.push_back(std::make_unique<RegionOsdWindow>());
    }

    for (size_t i = 0; i < needed; ++i) {
        const auto& img = images[i];
        int rel_x = rcVideo.left + img.dst_x;
        int rel_y = rcVideo.top + shift_y + img.dst_y;
        int scr_x = ptContainer.x + rel_x;
        int scr_y = ptContainer.y + rel_y;

        list[i]->Create(hwnd_container_, hinst_);
        list[i]->SetRelativeOffset(rel_x, rel_y);
        list[i]->SetRegionImage(img, scr_x, scr_y);
        list[i]->Show();
    }

    for (size_t i = needed; i < active_count_[stream_index] && i < list.size(); ++i) {
        list[i]->Hide();
    }
    active_count_[stream_index] = needed;
}

void SubtitleOverlayManager::ClearStream(int stream_index) {
    if (stream_index < 0 || stream_index > 1) return;
    auto& list = pool_[stream_index];
    for (size_t i = 0; i < active_count_[stream_index] && i < list.size(); ++i) {
        list[i]->Hide();
    }
    active_count_[stream_index] = 0;
}

void SubtitleOverlayManager::ClearAll() {
    ClearStream(0);
    ClearStream(1);
}

void SubtitleOverlayManager::OnContainerMoved(const RECT& /*rcVideo*/) {
    if (!hwnd_container_) return;
    POINT ptContainer = {0, 0};
    if (!ClientToScreen(hwnd_container_, &ptContainer)) return;

    for (int s = 0; s < 2; ++s) {
        auto& list = pool_[s];
        for (size_t i = 0; i < active_count_[s] && i < list.size(); ++i) {
            list[i]->UpdateScreenPos(ptContainer.x + list[i]->OffsetX(),
                                     ptContainer.y + list[i]->OffsetY());
        }
    }
}

}  // namespace isdbtb
