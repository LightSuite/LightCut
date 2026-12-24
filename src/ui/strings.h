// Textos en español e inglés.
#pragma once
#include <string>
#include "../core/mp4_plan.h"

namespace lc {

enum class Lang : u8 { Es, En };

// Cada texto se escribe en ambos idiomas donde se usa: tr(L"Cortar", L"Cut").
extern Lang g_lang;
inline const wchar_t* tr(const wchar_t* es, const wchar_t* en) { return g_lang == Lang::Es ? es : en; }
inline wchar_t decimal_point() { return g_lang == Lang::Es ? L',' : L'.'; }

const wchar_t* error_text(Err e);
const char* error_code(Err e);
std::wstring diff_text(const JoinDiff& d);
std::wstring track_kind(u32 handler);
std::wstring codec_name(u32 fourcc);
// Avisos sobre lo que cambia o se pierde, uno por elemento.
std::vector<std::wstring> warning_texts(const Plan& p);
// "Pediste 00:17,3; empezará en 00:16,0." Vacío si coinciden.
std::wstring start_notice(const SegInfo& s);

}  // namespace lc
