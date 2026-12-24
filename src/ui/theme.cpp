#include "theme.h"

namespace lc {

namespace {

u32 sys(int i) {
    const COLORREF c = GetSysColor(i);
    return u32(GetRValue(c)) << 16 | u32(GetGValue(c)) << 8 | GetBValue(c);
}

bool system_dark() {
    DWORD light = 1, n = sizeof light;
    RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                 L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &light, &n);
    return !light;
}

template <class F> F load(const wchar_t* dll, const char* name) {
    const HMODULE m = LoadLibraryExW(dll, nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    return m ? reinterpret_cast<F>(reinterpret_cast<void*>(GetProcAddress(m, name))) : nullptr;
}

}  // namespace

Palette make_palette(ThemeMode mode) {
    HIGHCONTRASTW hc = {sizeof hc, 0, nullptr};
    if (SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof hc, &hc, 0) && (hc.dwFlags & HCF_HIGHCONTRASTON)) {
        const u32 back = sys(COLOR_WINDOW), text = sys(COLOR_WINDOWTEXT), hi = sys(COLOR_HIGHLIGHT);
        const bool dark = ((back >> 16) + (back >> 8 & 255) + (back & 255)) < 384;
        return {back, back, text, text, text, hi, sys(COLOR_HIGHLIGHTTEXT), hi, back, text, text, dark, true, sys(COLOR_GRAYTEXT)};
    }
    if (mode == ThemeMode::Dark || (mode == ThemeMode::System && system_dark()))
        return {0x1B1A19, 0x282624, 0xF3F0EB, 0xABA69D, 0x45413C, 0xFF8F52, 0x24130A, 0x6B3F28, 0x33302D, 0xF5C451, 0xFF9C8F, true, false, 0xABA69D};
    return {0xF8F6F2, 0xFFFFFF, 0x211F1C, 0x67625A, 0xD6D1C7, 0xB93F0B, 0xFFFFFF, 0xF3C9B3, 0xE7E3DA, 0x8A5A00, 0xB3261E, false, false, 0x67625A};
}

void apply_window_theme(HWND h, const Palette& p) {
    const auto set = load<HRESULT(WINAPI*)(HWND, DWORD, LPCVOID, DWORD)>(L"dwmapi.dll", "DwmSetWindowAttribute");
    const BOOL dark = p.dark && !p.contrast;
    if (set) {
        set(h, 20, &dark, sizeof dark);  // DWMWA_USE_IMMERSIVE_DARK_MODE
        if (!p.contrast) {
            const COLORREF bar = RGB(p.back >> 16 & 255, p.back >> 8 & 255, p.back & 255);
            set(h, 35, &bar, sizeof bar);  // DWMWA_CAPTION_COLOR, solo Windows 11
        }
    }
    // Menús nativos oscuros: SetPreferredAppMode, ordinal 135 de uxtheme.
    if (const HMODULE m = GetModuleHandleW(L"uxtheme.dll")) {
        using Fn = int(WINAPI*)(int);
        using Flush = void(WINAPI*)();
        if (const auto f = reinterpret_cast<Fn>(reinterpret_cast<void*>(GetProcAddress(m, MAKEINTRESOURCEA(135))))) f(dark ? 2 : 3);
        if (const auto f = reinterpret_cast<Flush>(reinterpret_cast<void*>(GetProcAddress(m, MAKEINTRESOURCEA(136))))) f();
    }
}

}  // namespace lc
