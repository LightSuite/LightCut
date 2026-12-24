// Paletas propias y detección del tema del sistema.
#pragma once
#include <windows.h>
#include "../core/bytes.h"

namespace lc {

enum class ThemeMode : u8 { System, Light, Dark };

struct Palette {
    u32 back, surface, text, muted, line, accent, on_accent, select, track, warn, bad;
    bool dark, contrast;
    u32 off;  // texto e íconos deshabilitados
};

Palette make_palette(ThemeMode mode);
void apply_window_theme(HWND h, const Palette& p);  // barra de título y menús

}  // namespace lc
