// Tipos básicos, lectura big-endian y aritmética de tiempos sin desbordes.
#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace lc {

using u8 = uint8_t;
using u16 = uint16_t;
using u32 = uint32_t;
using u64 = uint64_t;
using i16 = int16_t;
using i32 = int32_t;
using i64 = int64_t;

inline u16 rd16(const u8* p) { return u16(p[0] << 8 | p[1]); }
inline u32 rd32(const u8* p) { return u32(p[0]) << 24 | u32(p[1]) << 16 | u32(p[2]) << 8 | p[3]; }
inline u64 rd64(const u8* p) { return u64(rd32(p)) << 32 | rd32(p + 4); }
inline void wr32(u8* p, u32 v) { p[0] = u8(v >> 24); p[1] = u8(v >> 16); p[2] = u8(v >> 8); p[3] = u8(v); }
inline void wr64(u8* p, u64 v) { wr32(p, u32(v >> 32)); wr32(p + 4, u32(v)); }

constexpr u32 cc(const char (&s)[5]) {
    return u32(u8(s[0])) << 24 | u32(u8(s[1])) << 16 | u32(u8(s[2])) << 8 | u32(u8(s[3]));
}

// Ningún tiempo ni suma de bytes legítimos pasa de aquí; todo se limita a esto.
constexpr i64 kTimeMax = i64(1) << 56;

inline i64 clamp_time(i64 v) { return v > kTimeMax ? kTimeMax : v < -kTimeMax ? -kTimeMax : v; }

// v * num / den redondeado al más cercano, saturado a +-kTimeMax.
inline i64 rescale(i64 v, u32 num, u32 den) {
    if (num == den) return v;
    __int128 x = __int128(v) * num * 2 + (v < 0 ? -__int128(den) : __int128(den));
    x /= __int128(den) * 2;
    if (x > kTimeMax) return kTimeMax;
    if (x < -kTimeMax) return -kTimeMax;
    return i64(x);
}

inline i64 rescale_floor(i64 v, u32 num, u32 den) {
    __int128 x = __int128(v) * num;
    __int128 q = x / den;
    if (x % den != 0 && x < 0) q--;
    if (q > kTimeMax) return kTimeMax;
    if (q < -kTimeMax) return -kTimeMax;
    return i64(q);
}

template <class T> T min_of(T a, T b) { return a < b ? a : b; }
template <class T> T max_of(T a, T b) { return a > b ? a : b; }

}  // namespace lc
