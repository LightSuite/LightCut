// Interfaces de entrada y salida. El núcleo nunca toca el sistema operativo.
#pragma once
#include "bytes.h"

namespace lc {

enum class Err : u8 {
    Ok = 0,
    // lectura
    Read, NotMp4, NoIndex, Corrupt, Fragmented, Encrypted, External, CompressedIndex,
    NoVideo, EditRate, LegacyAudio, TooLarge,
    // plan
    EmptyRange, DataMissing, NoKeyInGap, NoCleanJoin, JoinMismatch,
    // exportación
    Write, Cancelled, Validate, Internal,
    // plataforma
    OpenFail, SameFile, Exists, NoSpace, Fat32, CreateFail, RenameFail, Usage,
    Count
};

struct Source {
    u64 size = 0;
    // Lee exactamente n bytes o devuelve false.
    virtual bool read(u64 off, void* dst, size_t n) = 0;
protected:
    ~Source() = default;
};

struct Sink {
    // Entrega un búfer donde escribir; cap >= 1. commit() confirma n <= cap bytes.
    virtual bool reserve(u8*& p, size_t& cap) = 0;
    virtual bool commit(size_t n) = 0;
protected:
    ~Sink() = default;
};

struct Progress {
    // Devuelve false para cancelar.
    virtual bool step(u64 done, u64 total) = 0;
protected:
    ~Progress() = default;
};

}  // namespace lc
