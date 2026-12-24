// Reemplaza las partes de libstdc++ que arrastran excepciones y volcado de símbolos.
// La app se compila sin excepciones: quedarse sin memoria termina el proceso de forma
// ordenada. El temporal de una exportación en curso nunca lleva el nombre final.
#include <windows.h>
#include <cstddef>
#include <new>

[[noreturn]] static void die() {
    MessageBoxW(nullptr, L"LightCut: memoria insuficiente / out of memory.", L"LightCut", MB_ICONERROR);
    ExitProcess(2);
}

static void* take(size_t n) {
    void* p = HeapAlloc(GetProcessHeap(), 0, n ? n : 1);
    if (!p) die();
    return p;
}

void* operator new(size_t n) { return take(n); }
void* operator new[](size_t n) { return take(n); }
void operator delete(void* p) noexcept { if (p) HeapFree(GetProcessHeap(), 0, p); }
void operator delete[](void* p) noexcept { if (p) HeapFree(GetProcessHeap(), 0, p); }
void operator delete(void* p, size_t) noexcept { if (p) HeapFree(GetProcessHeap(), 0, p); }
void operator delete[](void* p, size_t) noexcept { if (p) HeapFree(GetProcessHeap(), 0, p); }

extern "C" void __cxa_pure_virtual() { die(); }

namespace std {
void __throw_length_error(const char*) { die(); }
void __throw_logic_error(const char*) { die(); }
void __throw_out_of_range(const char*) { die(); }
void __throw_out_of_range_fmt(const char*, ...) { die(); }
void __throw_bad_alloc() { die(); }
void __throw_bad_array_new_length() { die(); }
// Comprobaciones de límites de vector y string: un índice errado termina, nunca corrompe.
void __glibcxx_assert_fail(const char*, int, const char*, const char*) noexcept { __builtin_trap(); }
}  // namespace std
