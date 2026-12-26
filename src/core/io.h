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
    Write, Cancelled, Validate, Internal, SoundDecode, SoundFormat, SoundEncode,
    // plataforma
    OpenFail, SameFile, Exists, NoSpace, Fat32, CreateFail, RenameFail, Usage,
    Count
};

struct Source {
    u64 size = 0;
    // Trabajo gastado en recorrer índices, en pasos de unos 10 ns. El tope crece con el
    // tamaño del índice: así un archivo pequeño y hostil no puede tener ocupada la app.
    u64 work = 0, limit = ~u64(0);
    bool spend(u64 steps) { work += steps; return work <= limit; }
    void cap(u64 index_bytes, u64 passes = 1) { work = 0; limit = 50000000 + min_of(index_bytes, u64(128) << 20) * 4 * passes; }
    void uncap() { limit = ~u64(0); }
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
    volatile bool sound = false;  // ahora se recodifica el sonido, no se copia
    // Devuelve false para cancelar.
    virtual bool step(u64 done, u64 total) = 0;
protected:
    ~Progress() = default;
};

}  // namespace lc
