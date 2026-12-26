// Recodifica el sonido de un corte con otro volumen, con los códecs de Windows.
#pragma once
#include <string>
#include "../core/new_sound.h"
#include "file.h"

namespace lc {

// Archivo auxiliar con el sonido nuevo. Windows lo borra al cerrarlo, aunque el programa termine mal.
struct SideFile final : Source {
    SideFile() = default;
    ~SideFile() { if (h_ != INVALID_HANDLE_VALUE) CloseHandle(h_); }
    SideFile(const SideFile&) = delete;
    SideFile& operator=(const SideFile&) = delete;
    Err create(const std::wstring& folder);
    Err add(const void* p, size_t n);
    Err flush();
    bool read(u64 off, void* dst, size_t n) override;
    DWORD error = 0;
private:
    HANDLE h_ = INVALID_HANDLE_VALUE;
    std::vector<u8> pending_;
};

// Nombre libre para un temporal en esa carpeta; k es el intento.
std::wstring temp_name(const std::wstring& folder, DWORD k);

class NewSound {
public:
    // Reemplaza en p las pistas de sonido. Este objeto debe vivir mientras se use el plan.
    Err apply(Plan& p, const FileSource* const* sources, const std::wstring& folder, float gain, Progress* progress);
    DWORD error() const { return file_.error; }
private:
    Err track(Plan& p, size_t i, const FileSource* const* sources, float gain, double before, double all, Progress* progress);
    SideFile file_;
    Movie movie_;
};

}  // namespace lc
