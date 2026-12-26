// Archivos de Win32: lectura por posición y escritura sin caché en un hilo aparte.
#pragma once
#include <windows.h>
#include <string>
#include "../core/io.h"

namespace lc {

struct FileSource final : Source {
    FileSource() = default;
    ~FileSource() { close(); }
    FileSource(const FileSource&) = delete;
    FileSource& operator=(const FileSource&) = delete;
    Err open(const wchar_t* path);
    bool share(const FileSource& other);  // el mismo archivo, para leerlo desde otro lado
    void close();
    bool read(u64 off, void* dst, size_t n) override;
    HANDLE handle() const { return h_; }
private:
    HANDLE h_ = INVALID_HANDLE_VALUE;
};

// El que llama llena un bloque mientras el hilo escribe los anteriores.
struct FileSink final : Sink {
    FileSink() = default;
    ~FileSink() { discard(); }
    FileSink(const FileSink&) = delete;
    FileSink& operator=(const FileSink&) = delete;
    Err create(const wchar_t* path, u64 expected);
    bool reserve(u8*& p, size_t& cap) override;
    bool commit(size_t n) override;
    bool finish();   // espera, fija el tamaño exacto y cierra
    void discard();  // detiene y borra
    bool doom(bool on);
    bool doomed_ = false;
    DWORD error() const { return error_; }
private:
    static constexpr u32 kBlocks = 4;
    static constexpr u32 kBlock = 4u << 20;
    static DWORD WINAPI thread(void* self);
    void work();
    void stop_thread();
    std::wstring path_;
    HANDLE h_ = INVALID_HANDLE_VALUE, thread_ = nullptr;
    u8* mem_ = nullptr;
    u32 len_[kBlocks] = {};
    u32 head_ = 0, tail_ = 0;  // próximo a llenar, próximo a escribir
    u64 written_ = 0;
    bool stop_ = false, failed_ = false;
    DWORD error_ = 0;
    SRWLOCK lock_ = SRWLOCK_INIT;
    CONDITION_VARIABLE cv_ = CONDITION_VARIABLE_INIT;
};

}  // namespace lc
