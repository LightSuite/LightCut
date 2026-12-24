// Escritor mínimo de JSON en UTF-8.
#pragma once
#include <string>
#include "format.h"

namespace lc {

class Json {
public:
    std::string text;
    Json& open(const char* key, char c) { name(key); text += c; first_ = true; return *this; }
    Json& close(char c) { text += c; first_ = false; return *this; }
    Json& str(const char* key, const std::string& v) { name(key); quote(v); return *this; }
    Json& str(const char* key, const std::wstring& v) { return str(key, to_utf8(v)); }
    Json& boolean(const char* key, bool v) { name(key); text += v ? "true" : "false"; return *this; }
    Json& number(const char* key, u64 v) { name(key); text += to_utf8(format_number(v)); return *this; }
    Json& seconds(const char* key, double v) {  // microsegundos
        name(key);
        if (v < 0) { text += '-'; v = -v; }
        const u64 us = v < 1e12 ? u64(v * 1e6 + 0.5) : 0;
        std::string frac = to_utf8(format_number(us % 1000000 + 1000000));
        frac[0] = '.';
        text += to_utf8(format_number(us / 1000000)) + frac;
        return *this;
    }
private:
    void name(const char* key) {
        if (!first_) text += ',';
        first_ = false;
        if (key) { quote(key); text += ':'; }
    }
    void quote(const std::string& s) {
        static const char hex[] = "0123456789abcdef";
        text += '"';
        for (const char ch : s) {
            const u8 c = u8(ch);
            if (c == '"' || c == '\\') { text += '\\'; text += ch; }
            else if (c < 32) { text += "\\u00"; text += hex[c >> 4]; text += hex[c & 15]; }
            else text += ch;
        }
        text += '"';
    }
    bool first_ = true;
};

}  // namespace lc
