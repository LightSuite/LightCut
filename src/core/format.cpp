#include "format.h"

namespace lc {

static void put(std::wstring& s, u64 v, int width) {
    wchar_t b[24];
    int n = 0;
    do { b[n++] = wchar_t(L'0' + v % 10); v /= 10; } while (v || n < width);
    while (n) s += b[--n];
}

std::wstring format_time(double seconds, int decimals, wchar_t point) {
    std::wstring s;
    if (seconds < 0 || !(seconds == seconds)) seconds = 0;
    if (seconds > 1e9) seconds = 1e9;
    u64 unit = 1;
    for (int i = 0; i < decimals; i++) unit *= 10;
    const u64 v = u64(seconds * double(unit) + 1e-4);
    const u64 t = v / unit;
    if (t >= 3600) { put(s, t / 3600, 1); s += L':'; }
    put(s, t / 60 % 60, 2);
    s += L':';
    put(s, t % 60, 2);
    if (decimals) { s += point; put(s, v % unit, decimals); }
    return s;
}

std::wstring format_size(u64 bytes, wchar_t point) {
    static const wchar_t* const units[] = {L" B", L" KB", L" MB", L" GB", L" TB"};
    int u = 0;
    double v = double(bytes);
    while (v >= 1000 && u < 4) { v /= 1024; u++; }
    std::wstring s;
    if (!u || v >= 100) {
        put(s, u64(v + 0.5), 1);
    } else {
        const u64 t = u64(v * 10 + 0.5);
        put(s, t / 10, 1);
        s += point;
        put(s, t % 10, 1);
    }
    return s + units[u];
}

std::wstring format_number(u64 n) {
    std::wstring s;
    put(s, n, 1);
    return s;
}

bool parse_time(const wchar_t* p, double& seconds) {
    double total = 0;
    for (int parts = 0; parts < 3; parts++) {
        double v = 0, scale = 1;
        int digits = 0;
        for (; *p >= L'0' && *p <= L'9' && digits < 12; p++, digits++) v = v * 10 + (*p - L'0');
        if (!digits) return false;
        if (parts && v >= 60) return false;
        total = total * 60 + v;
        if (*p == L':') { p++; continue; }
        if (*p == L'.' || *p == L',')
            for (p++; *p >= L'0' && *p <= L'9'; p++) total += (*p - L'0') * (scale /= 10);
        seconds = total;
        return !*p;
    }
    return false;
}

std::string to_utf8(const std::wstring& s) {
    std::string r;
    for (size_t i = 0; i < s.size(); i++) {
        u32 c = u32(s[i]);
        if (c >= 0xD800 && c < 0xDC00 && i + 1 < s.size() && u32(s[i + 1]) >= 0xDC00 && u32(s[i + 1]) < 0xE000)
            c = 0x10000 + ((c - 0xD800) << 10) + (u32(s[++i]) - 0xDC00);
        else if (c >= 0xD800 && c < 0xE000)
            c = 0xFFFD;
        if (c < 0x80) r += char(c);
        else if (c < 0x800) { r += char(0xC0 | c >> 6); r += char(0x80 | (c & 63)); }
        else if (c < 0x10000) { r += char(0xE0 | c >> 12); r += char(0x80 | (c >> 6 & 63)); r += char(0x80 | (c & 63)); }
        else { r += char(0xF0 | c >> 18); r += char(0x80 | (c >> 12 & 63)); r += char(0x80 | (c >> 6 & 63)); r += char(0x80 | (c & 63)); }
    }
    return r;
}

std::string fourcc_text(u32 v) {
    std::string r;
    for (int i = 24; i >= 0; i -= 8) {
        const u32 c = v >> i & 255;
        r += c >= 32 && c < 127 ? char(c) : '?';
    }
    while (!r.empty() && r.back() == ' ') r.pop_back();
    return r;
}

}  // namespace lc
