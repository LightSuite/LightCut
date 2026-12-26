// Piezas comunes de Media Foundation, que se carga solo cuando hace falta.
#pragma once
#include <windows.h>
#include <memory>
#include <vector>
#include <objidl.h>
#include "file.h"

namespace lc {

template <class F> bool bind(HMODULE m, const char* name, F& f) {
    f = m ? reinterpret_cast<F>(reinterpret_cast<void*>(GetProcAddress(m, name))) : nullptr;
    return f != nullptr;
}

template <class T> void drop(T*& p) {
    if (p) p->Release();
    p = nullptr;
}

HMODULE system_dll(const wchar_t* name);

// Un índice en memoria seguido de n archivos, como un solo flujo de lectura.
IStream* joined_stream(std::vector<u8>&& head, std::unique_ptr<FileSource[]> files, size_t n);

}  // namespace lc
