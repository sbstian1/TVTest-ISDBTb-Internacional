#pragma once

#define NOMINMAX
#include <windows.h>
#include <string>

namespace isdbtb {

struct PluginSettings {
    std::wstring font_name = L"Arial";
    bool use_freetype = true;
    bool no_background = false;
    bool force_stroke = false;
    bool proportional_latin = true;
    float stroke_width = 2.5f;
    int encoding_mode = 0;         // 0 = Auto (ABNT NBR 15606-1 Latin por defecto + soporte UTF-8 TCS=1)
    bool normalize_nsz = true;

    int bg_opacity_pct = 85;       // 0..100% (0 = transparente, 100 = opaco)
    int text_scale_pct = 100;      // 50..150% (tamaño general)
    int bg_width_pct = 100;        // 60..150% (ancho de celdas / fondo)
    int bg_height_pad = 16;        // 0..40 px (alto / margen vertical del fondo)
    int line_gap_px = 0;           // 0..30 px (separación mínima entre bloques/líneas)
    int sync_delay_ms = 400;       // -2000..+2000 ms (retardo de sincronización PCR/PTS)
};

// Shows the modal configuration dialog in Spanish.
// Returns true if the user clicked "Aceptar" (and updated `settings`).
bool ShowSettingsDialog(HWND hwndOwner, HINSTANCE hinst, PluginSettings& settings);

}  // namespace isdbtb
