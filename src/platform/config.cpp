#include "config.h"
#include <shlobj.h>
#include <string>

namespace lc {

static const struct { const wchar_t* key; int Config::*field; int lo, hi; } kFields[] = {
    {L"language", &Config::lang, 0, 2}, {L"theme", &Config::theme, 0, 2}, {L"exact_start", &Config::exact, 0, 1},
    {L"strip_metadata", &Config::strip, 0, 1}, {L"loop_playback", &Config::loop, 0, 1}, {L"volume", &Config::volume, 0, 100}, {L"apply_input_volume", &Config::apply, 0, 1},
    {L"width", &Config::w, 0, 20000}, {L"height", &Config::h, 0, 20000}, {L"maximized", &Config::maximized, 0, 1}};

static std::wstring config_path(bool create) {
    wchar_t* base = nullptr;
    std::wstring p;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &base))) {
        p = std::wstring(base) + L"\\LightCut";
        if (create) CreateDirectoryW(p.c_str(), nullptr);
        p += L"\\config.ini";
    }
    CoTaskMemFree(base);
    return p;
}

void load_config(Config& c) {
    const std::wstring p = config_path(false);
    if (p.empty()) return;
    for (const auto& f : kFields) {
        const int v = int(GetPrivateProfileIntW(L"LightCut", f.key, c.*f.field, p.c_str()));
        if (v >= f.lo && v <= f.hi) c.*f.field = v;
    }
}

void save_config(const Config& c) {
    const std::wstring p = config_path(true);
    if (p.empty()) return;
    for (const auto& f : kFields) {
        wchar_t v[16];
        wsprintfW(v, L"%d", c.*f.field);
        WritePrivateProfileStringW(L"LightCut", f.key, v, p.c_str());
    }
}

}  // namespace lc
