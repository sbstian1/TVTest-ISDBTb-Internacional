#include "SettingsDialog.hpp"
#include <commctrl.h>
#include <cstdio>
#include <vector>
#include <set>
#include <algorithm>

#pragma comment(lib, "comctl32.lib")

namespace isdbtb {

namespace {

int CALLBACK EnumFontFamExProcW(const LOGFONTW* lpelfe, const TEXTMETRICW* /*lpntme*/, DWORD /*FontType*/, LPARAM lParam) {
    auto* fonts = reinterpret_cast<std::set<std::wstring>*>(lParam);
    if (lpelfe && lpelfe->lfFaceName[0] != L'\0' && lpelfe->lfFaceName[0] != L'@') {
        fonts->insert(lpelfe->lfFaceName);
    }
    return 1;
}

void PopulateFontCombo(HWND hCombo, const std::wstring& selectedFont) {
    SendMessageW(hCombo, CB_RESETCONTENT, 0, 0);
    std::set<std::wstring> fonts;
    HDC hdc = GetDC(nullptr);
    if (hdc) {
        LOGFONTW lf = {};
        lf.lfCharSet = DEFAULT_CHARSET;
        EnumFontFamiliesExW(hdc, &lf, EnumFontFamExProcW, reinterpret_cast<LPARAM>(&fonts), 0);
        ReleaseDC(nullptr, hdc);
    }
    for (const auto& name : fonts) {
        SendMessageW(hCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(name.c_str()));
    }
    if (!selectedFont.empty()) {
        LRESULT idx = SendMessageW(hCombo, CB_FINDSTRINGEXACT, static_cast<WPARAM>(-1),
                                   reinterpret_cast<LPARAM>(selectedFont.c_str()));
        if (idx != CB_ERR) {
            SendMessageW(hCombo, CB_SETCURSEL, static_cast<WPARAM>(idx), 0);
        } else {
            SetWindowTextW(hCombo, selectedFont.c_str());
        }
    }
}

int GetEffectiveDpi(HWND hwnd) {
    HMODULE hUser32 = GetModuleHandleW(L"user32.dll");
    if (hUser32) {
        using GetDpiForWindowFn = UINT(WINAPI*)(HWND);
        auto fn = reinterpret_cast<GetDpiForWindowFn>(GetProcAddress(hUser32, "GetDpiForWindow"));
        if (fn) {
            UINT dpi = fn(hwnd);
            if (dpi >= 96) return static_cast<int>(dpi);
        }
    }
    HDC hdc = GetDC(hwnd);
    int dpi = 96;
    if (hdc) {
        dpi = GetDeviceCaps(hdc, LOGPIXELSX);
        ReleaseDC(hwnd, hdc);
    }
    return dpi >= 96 ? dpi : 96;
}

enum ControlIds {
    IDC_SLIDER_OPACITY  = 1001,
    IDC_LABEL_OPACITY   = 1002,
    IDC_SLIDER_SCALE    = 1003,
    IDC_LABEL_SCALE     = 1004,
    IDC_SLIDER_WIDTH    = 1005,
    IDC_LABEL_WIDTH     = 1006,
    IDC_SLIDER_HEIGHT   = 1007,
    IDC_LABEL_HEIGHT    = 1008,
    IDC_SLIDER_LINEGAP  = 1009,
    IDC_LABEL_LINEGAP   = 1010,
    IDC_SLIDER_STROKE   = 1011,
    IDC_LABEL_STROKE    = 1012,
    IDC_SLIDER_SYNCDELAY = 1018,
    IDC_LABEL_SYNCDELAY  = 1019,
    IDC_EDIT_FONT       = 1013,
    IDC_CHECK_NOBG      = 1014,
    IDC_CHECK_STROKE    = 1015,
    IDC_CHECK_FREETYPE  = 1016,
    IDC_CHECK_PROPORTIONAL = 1020,
    IDC_BTN_RESET       = 1017,
};

struct DialogContext {
    PluginSettings* settings = nullptr;
    HFONT hFont = nullptr;
    int dpi = 96;
};

void UpdateSliderLabels(HWND hDlg) {
    wchar_t buf[64];

    int opacity = static_cast<int>(SendDlgItemMessageW(hDlg, IDC_SLIDER_OPACITY, TBM_GETPOS, 0, 0));
    swprintf_s(buf, L"%d%%", opacity);
    SetDlgItemTextW(hDlg, IDC_LABEL_OPACITY, buf);

    int scale = static_cast<int>(SendDlgItemMessageW(hDlg, IDC_SLIDER_SCALE, TBM_GETPOS, 0, 0));
    swprintf_s(buf, L"%d%%", scale);
    SetDlgItemTextW(hDlg, IDC_LABEL_SCALE, buf);

    int width = static_cast<int>(SendDlgItemMessageW(hDlg, IDC_SLIDER_WIDTH, TBM_GETPOS, 0, 0));
    swprintf_s(buf, L"%d%%", width);
    SetDlgItemTextW(hDlg, IDC_LABEL_WIDTH, buf);

    int height = static_cast<int>(SendDlgItemMessageW(hDlg, IDC_SLIDER_HEIGHT, TBM_GETPOS, 0, 0));
    swprintf_s(buf, L"%d px", height);
    SetDlgItemTextW(hDlg, IDC_LABEL_HEIGHT, buf);

    int linegap = static_cast<int>(SendDlgItemMessageW(hDlg, IDC_SLIDER_LINEGAP, TBM_GETPOS, 0, 0));
    swprintf_s(buf, L"%d px", linegap);
    SetDlgItemTextW(hDlg, IDC_LABEL_LINEGAP, buf);

    int stroke = static_cast<int>(SendDlgItemMessageW(hDlg, IDC_SLIDER_STROKE, TBM_GETPOS, 0, 0));
    swprintf_s(buf, L"%.1f px", static_cast<double>(stroke) / 10.0);
    SetDlgItemTextW(hDlg, IDC_LABEL_STROKE, buf);

    // Trackbar stores 0..80 mapped to -2000..+2000 ms in 50ms steps
    int syncStep = static_cast<int>(SendDlgItemMessageW(hDlg, IDC_SLIDER_SYNCDELAY, TBM_GETPOS, 0, 0));
    int syncMs = (syncStep - 40) * 50;
    swprintf_s(buf, L"%+d ms", syncMs);
    SetDlgItemTextW(hDlg, IDC_LABEL_SYNCDELAY, buf);
}

void PopulateControls(HWND hDlg, const PluginSettings& s) {
    SendDlgItemMessageW(hDlg, IDC_SLIDER_OPACITY, TBM_SETPOS, TRUE, std::clamp(s.bg_opacity_pct, 0, 100));
    SendDlgItemMessageW(hDlg, IDC_SLIDER_SCALE,   TBM_SETPOS, TRUE, std::clamp(s.text_scale_pct, 50, 150));
    SendDlgItemMessageW(hDlg, IDC_SLIDER_WIDTH,   TBM_SETPOS, TRUE, std::clamp(s.bg_width_pct, 60, 150));
    SendDlgItemMessageW(hDlg, IDC_SLIDER_HEIGHT,  TBM_SETPOS, TRUE, std::clamp(s.bg_height_pad, 0, 40));
    SendDlgItemMessageW(hDlg, IDC_SLIDER_LINEGAP, TBM_SETPOS, TRUE, std::clamp(s.line_gap_px, 0, 30));
    SendDlgItemMessageW(hDlg, IDC_SLIDER_STROKE,  TBM_SETPOS, TRUE, std::clamp(static_cast<int>(s.stroke_width * 10.0f + 0.5f), 0, 60));
    int syncStep = std::clamp((s.sync_delay_ms / 50) + 40, 0, 80);
    SendDlgItemMessageW(hDlg, IDC_SLIDER_SYNCDELAY, TBM_SETPOS, TRUE, syncStep);

    HWND hCombo = GetDlgItem(hDlg, IDC_EDIT_FONT);
    if (hCombo) {
        LRESULT idx = SendMessageW(hCombo, CB_FINDSTRINGEXACT, static_cast<WPARAM>(-1),
                                   reinterpret_cast<LPARAM>(s.font_name.c_str()));
        if (idx != CB_ERR) {
            SendMessageW(hCombo, CB_SETCURSEL, static_cast<WPARAM>(idx), 0);
        } else {
            SetWindowTextW(hCombo, s.font_name.c_str());
        }
    }
    CheckDlgButton(hDlg, IDC_CHECK_NOBG,         s.no_background      ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(hDlg, IDC_CHECK_STROKE,       s.force_stroke       ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(hDlg, IDC_CHECK_FREETYPE,     s.use_freetype       ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(hDlg, IDC_CHECK_PROPORTIONAL, s.proportional_latin ? BST_CHECKED : BST_UNCHECKED);

    UpdateSliderLabels(hDlg);
}

void CreateChildControls(HWND hDlg, DialogContext* ctx) {
    HINSTANCE hInst = reinterpret_cast<HINSTANCE>(GetWindowLongPtrW(hDlg, GWLP_HINSTANCE));
    const int dpi = ctx->dpi;
    auto S = [dpi](int px) -> int { return MulDiv(px, dpi, 96); };

    LOGFONTW lf = {};
    lf.lfHeight = -MulDiv(9, dpi, 72);  // Clean 9pt Segoe UI scaled to exact window DPI
    lf.lfWeight = FW_NORMAL;
    lf.lfCharSet = DEFAULT_CHARSET;
    lf.lfQuality = CLEARTYPE_QUALITY;
    wcscpy_s(lf.lfFaceName, L"Segoe UI");
    ctx->hFont = CreateFontIndirectW(&lf);

    auto makeCtrl = [&](const wchar_t* cls, const wchar_t* text, DWORD style, DWORD exStyle,
                        int x, int y, int w, int h, int id) -> HWND {
        HWND hw = CreateWindowExW(exStyle, cls, text, WS_CHILD | WS_VISIBLE | style,
                                  S(x), S(y), S(w), S(h), hDlg,
                                  reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), hInst, nullptr);
        if (hw && ctx->hFont) {
            SendMessageW(hw, WM_SETFONT, reinterpret_cast<WPARAM>(ctx->hFont), TRUE);
        }
        return hw;
    };

    int y = 16;
    const int lblX = 16, lblW = 225;
    const int sldX = 248, sldW = 190;
    const int valX = 446, valW = 64;
    const int rowH = 34;

    auto addSliderRow = [&](const wchar_t* label, int sliderId, int valId, int minVal, int maxVal, int freq) {
        makeCtrl(L"STATIC", label, SS_LEFT | SS_CENTERIMAGE, 0, lblX, y, lblW, 24, 0);
        HWND sld = makeCtrl(TRACKBAR_CLASSW, L"", TBS_HORZ | TBS_AUTOTICKS | WS_TABSTOP, 0, sldX, y, sldW, 26, sliderId);
        SendMessageW(sld, TBM_SETRANGE, TRUE, MAKELPARAM(minVal, maxVal));
        SendMessageW(sld, TBM_SETTICFREQ, freq, 0);
        makeCtrl(L"STATIC", L"", SS_RIGHT | SS_CENTERIMAGE, 0, valX, y, valW, 24, valId);
        y += rowH;
    };

    addSliderRow(L"Opacidad del fondo negro:",          IDC_SLIDER_OPACITY, IDC_LABEL_OPACITY, 0,   100, 10);
    addSliderRow(L"Tamaño general (texto y fondo):",    IDC_SLIDER_SCALE,   IDC_LABEL_SCALE,   50,  150, 10);
    addSliderRow(L"Ancho del fondo / celdas:",          IDC_SLIDER_WIDTH,   IDC_LABEL_WIDTH,   60,  150, 10);
    addSliderRow(L"Alto / margen vertical del fondo:",  IDC_SLIDER_HEIGHT,  IDC_LABEL_HEIGHT,  0,   40,  4);
    addSliderRow(L"Separación entre bloques / líneas:", IDC_SLIDER_LINEGAP, IDC_LABEL_LINEGAP, 0,   30,  5);
    addSliderRow(L"Grosor de borde de texto:",          IDC_SLIDER_STROKE,  IDC_LABEL_STROKE,  0,   60,  10);
    addSliderRow(L"Sincronización PCR/PTS (retardo):",  IDC_SLIDER_SYNCDELAY, IDC_LABEL_SYNCDELAY, 0, 80, 10);

    y += 8;
    makeCtrl(L"STATIC", L"Fuente (Font):", SS_LEFT | SS_CENTERIMAGE, 0, lblX, y, 125, 24, 0);
    HWND hCombo = makeCtrl(L"COMBOBOX", L"", CBS_DROPDOWN | CBS_AUTOHSCROLL | WS_VSCROLL | WS_TABSTOP,
                           0, 150, y, 360, 220, IDC_EDIT_FONT);
    if (hCombo && ctx->settings) {
        PopulateFontCombo(hCombo, ctx->settings->font_name);
    }
    y += 38;

    makeCtrl(L"BUTTON", L"Sin fondo negro (solo texto con borde)",          BS_AUTOCHECKBOX | WS_TABSTOP, 0, lblX, y, 480, 24, IDC_CHECK_NOBG);
    y += 28;
    makeCtrl(L"BUTTON", L"Forzar borde negro en el texto",                  BS_AUTOCHECKBOX | WS_TABSTOP, 0, lblX, y, 480, 24, IDC_CHECK_STROKE);
    y += 28;
    makeCtrl(L"BUTTON", L"Espaciado proporcional de fuente (recomendado)",  BS_AUTOCHECKBOX | WS_TABSTOP, 0, lblX, y, 480, 24, IDC_CHECK_PROPORTIONAL);
    y += 28;
    makeCtrl(L"BUTTON", L"Usar motor FreeType integrado (recomendado)",     BS_AUTOCHECKBOX | WS_TABSTOP, 0, lblX, y, 480, 24, IDC_CHECK_FREETYPE);
    y += 40;

    makeCtrl(L"BUTTON", L"Restablecer", BS_PUSHBUTTON | WS_TABSTOP,    0, lblX, y, 120, 30, IDC_BTN_RESET);
    makeCtrl(L"BUTTON", L"Aceptar",     BS_DEFPUSHBUTTON | WS_TABSTOP, 0, 294,  y, 102, 30, IDOK);
    makeCtrl(L"BUTTON", L"Cancelar",    BS_PUSHBUTTON | WS_TABSTOP,    0, 408,  y, 102, 30, IDCANCEL);
}

INT_PTR CALLBACK SettingsDlgProc(HWND hDlg, UINT uMsg, WPARAM wParam, LPARAM lParam) {
    auto* ctx = reinterpret_cast<DialogContext*>(GetWindowLongPtrW(hDlg, GWLP_USERDATA));

    switch (uMsg) {
    case WM_INITDIALOG: {
        ctx = reinterpret_cast<DialogContext*>(lParam);
        SetWindowLongPtrW(hDlg, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(ctx));
        ctx->dpi = GetEffectiveDpi(hDlg);
        auto S = [&](int px) -> int { return MulDiv(px, ctx->dpi, 96); };

        SetWindowTextW(hDlg, L"Configuración de TVCaptionISDBTb");
        RECT rc = {0, 0, S(528), S(470)};
        AdjustWindowRectEx(&rc, static_cast<DWORD>(GetWindowLongPtrW(hDlg, GWL_STYLE)), FALSE,
                           static_cast<DWORD>(GetWindowLongPtrW(hDlg, GWL_EXSTYLE)));
        int w = rc.right - rc.left;
        int h = rc.bottom - rc.top;

        HWND hwndOwner = GetParent(hDlg);
        RECT rcOwner = {};
        if (hwndOwner && GetWindowRect(hwndOwner, &rcOwner)) {
            int x = rcOwner.left + ((rcOwner.right - rcOwner.left) - w) / 2;
            int y = rcOwner.top + ((rcOwner.bottom - rcOwner.top) - h) / 2;
            SetWindowPos(hDlg, nullptr, x, y, w, h, SWP_NOZORDER);
        } else {
            SetWindowPos(hDlg, nullptr, 0, 0, w, h, SWP_NOMOVE | SWP_NOZORDER);
        }

        CreateChildControls(hDlg, ctx);
        PopulateControls(hDlg, *ctx->settings);
        return TRUE;
    }

    case WM_HSCROLL:
        UpdateSliderLabels(hDlg);
        return TRUE;

    case WM_COMMAND:
        switch (LOWORD(wParam)) {
        case IDC_BTN_RESET: {
            PluginSettings def;
            PopulateControls(hDlg, def);
            return TRUE;
        }
        case IDOK:
            if (ctx && ctx->settings) {
                auto& s = *ctx->settings;
                s.bg_opacity_pct = static_cast<int>(SendDlgItemMessageW(hDlg, IDC_SLIDER_OPACITY, TBM_GETPOS, 0, 0));
                s.text_scale_pct = static_cast<int>(SendDlgItemMessageW(hDlg, IDC_SLIDER_SCALE,   TBM_GETPOS, 0, 0));
                s.bg_width_pct   = static_cast<int>(SendDlgItemMessageW(hDlg, IDC_SLIDER_WIDTH,   TBM_GETPOS, 0, 0));
                s.bg_height_pad  = static_cast<int>(SendDlgItemMessageW(hDlg, IDC_SLIDER_HEIGHT,  TBM_GETPOS, 0, 0));
                s.line_gap_px    = static_cast<int>(SendDlgItemMessageW(hDlg, IDC_SLIDER_LINEGAP, TBM_GETPOS, 0, 0));
                int stroke_t     = static_cast<int>(SendDlgItemMessageW(hDlg, IDC_SLIDER_STROKE,  TBM_GETPOS, 0, 0));
                s.stroke_width   = static_cast<float>(stroke_t) / 10.0f;
                int syncStep     = static_cast<int>(SendDlgItemMessageW(hDlg, IDC_SLIDER_SYNCDELAY, TBM_GETPOS, 0, 0));
                s.sync_delay_ms  = (syncStep - 40) * 50;

                wchar_t fontBuf[128] = {};
                GetDlgItemTextW(hDlg, IDC_EDIT_FONT, fontBuf, _countof(fontBuf));
                s.font_name = fontBuf;

                s.no_background      = (IsDlgButtonChecked(hDlg, IDC_CHECK_NOBG)         == BST_CHECKED);
                s.force_stroke       = (IsDlgButtonChecked(hDlg, IDC_CHECK_STROKE)       == BST_CHECKED);
                s.use_freetype       = (IsDlgButtonChecked(hDlg, IDC_CHECK_FREETYPE)     == BST_CHECKED);
                s.proportional_latin = (IsDlgButtonChecked(hDlg, IDC_CHECK_PROPORTIONAL) == BST_CHECKED);
            }
            EndDialog(hDlg, IDOK);
            return TRUE;

        case IDCANCEL:
            EndDialog(hDlg, IDCANCEL);
            return TRUE;
        }
        break;

    case WM_DESTROY:
        if (ctx && ctx->hFont) {
            DeleteObject(ctx->hFont);
            ctx->hFont = nullptr;
        }
        return TRUE;
    }
    return FALSE;
}

}  // namespace

bool ShowSettingsDialog(HWND hwndOwner, HINSTANCE hinst, PluginSettings& settings) {
    INITCOMMONCONTROLSEX icc = {sizeof(icc), ICC_BAR_CLASSES};
    InitCommonControlsEx(&icc);

    std::vector<uint8_t> buf(sizeof(DLGTEMPLATE) + 16, 0);
    auto* tmpl = reinterpret_cast<DLGTEMPLATE*>(buf.data());
    tmpl->style = DS_MODALFRAME | WS_POPUP | WS_CAPTION | WS_SYSMENU;
    tmpl->dwExtendedStyle = 0;
    tmpl->cdit = 0;
    tmpl->x = 0;
    tmpl->y = 0;
    tmpl->cx = 300;
    tmpl->cy = 240;

    DialogContext ctx;
    ctx.settings = &settings;

    INT_PTR res = DialogBoxIndirectParamW(
        hinst,
        tmpl,
        hwndOwner,
        SettingsDlgProc,
        reinterpret_cast<LPARAM>(&ctx));

    return res == IDOK;
}

}  // namespace isdbtb
