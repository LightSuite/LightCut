// Textos de tiempos y tamaños, y conversión a UTF-8. Sin dependencias del sistema.
#pragma once
#include <string>
#include "bytes.h"

namespace lc {

// "00:17,3" o "1:02:17,3"; decimals 0..3. Trunca, igual que un reproductor.
std::wstring format_time(double seconds, int decimals, wchar_t point);
std::wstring format_size(u64 bytes, wchar_t point);
std::wstring format_number(u64 n);
// Acepta "17.3", "1:02", "1:02:17,3". Devuelve false si no es un tiempo.
bool parse_time(const wchar_t* text, double& seconds);
std::string to_utf8(const std::wstring& s);
std::string fourcc_text(u32 v);

}  // namespace lc
