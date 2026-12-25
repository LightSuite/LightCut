// Lector del índice MP4/MOV. Trata el archivo como hostil: nada se reserva según
// un número leído del archivo y toda tabla se recorre por ventanas acotadas.
#pragma once
#include <vector>
#include "io.h"

namespace lc {

struct Box {
    u32 type = 0;
    u64 off = 0, size = 0;
    u32 hdr = 8;
    u64 body() const { return off + hdr; }
    u64 len() const { return size - hdr; }
    u64 end() const { return off + size; }
};

// Recorre las cajas hijas de un rango. Al terminar, err() distingue fin de daño.
class BoxIter {
public:
    BoxIter(Source& s, u64 begin, u64 end) : s_(s), pos_(begin), end_(end) {}
    bool next(Box& b);
    Err err() const { return err_; }
private:
    Source& s_;
    u64 pos_, end_;
    Err err_ = Err::Ok;
};

bool find_box(Source& s, u64 begin, u64 end, u32 type, Box& out);

// Tabla de n entradas de tamaño fijo dentro del archivo.
struct Table {
    u64 off = 0;
    u32 n = 0;
};

struct GroupTable {
    Table t;
    u32 type = 0, param = 0;
    bool has_param = false;
};

struct Edit {
    i64 start = 0;   // tiempo de película (escala de mvhd)
    i64 dur = 0;     // ídem
    i64 media = -1;  // tiempo de pista; -1 = vacío
};

struct Codec {
    u32 fourcc = 0;
    u32 width = 0, height = 0;             // video
    u32 channels = 0, bits = 0, rate = 0;  // audio
    u32 nal_len = 0;                       // 1..4 en H.264/HEVC, 0 en el resto
    bool avc = false, hevc = false, pcm = false;
};

// Estado reanudable de un cursor.
struct CursorState {
    u32 i = 0;
    u32 stts_i = 0, stts_left = 0, dur = 0;
    u32 ctts_i = 0, ctts_left = 0;
    i32 cts = 0;
    u32 stss_i = 0, next_sync = 0;
    u32 stps_i = 0, next_psync = 0;
    u32 stsc_i = 0, next_first = 1, spc = 0, desc = 1;
    u32 chunk = 0, left = 0;
    u64 off = 0;
    i64 dts = 0;
    u64 bytes = 0;
    u32 frag = 0, frag_i = 0;  // muestra dentro de FragPart en MP4 fragmentado
};

// Un trun de una pista fragmentada: cabecera ya validada y desplazamiento de sus entradas.
struct FragPart {
    u64 entry = 0;  // primera entrada del trun
    u64 data = 0;   // primer byte de datos
    u32 count = 0;
    u32 dur = 0, size = 0, flags = 0, first_flags = 0, desc = 1;
    u8 bits = 0;        // 1 duración, 2 tamaño, 4 flags, 8 tiempo de composición por muestra
    u8 has_first = 0;
    i64 pad = 0;        // lo que cambia la última muestra para que el siguiente empiece en su tfdt
};

struct Track {
    u32 id = 0, handler = 0, timescale = 0;
    bool enabled = false;
    Box trak, stbl;
    Codec codec;
    std::vector<Edit> edits;
    // tablas
    Table stts, ctts, stss, stps, stsc, stco, stsz;
    u64 sdtp = 0;  // desplazamiento del cuerpo; 0 = no hay
    u8 size_bits = 32;
    u32 fixed_size = 0;
    bool co64 = false, has_stss = false, has_stps = false;
    std::vector<GroupTable> groups;
    bool drops_tables = false;  // trae tablas por muestra que no se conservan
    // resumen calculado al abrir
    u32 count = 0;
    i64 duration = 0;  // suma de stts
    i32 min_cts = 0, max_cts = 0;
    i64 end_pts = 0;
    u64 bytes = 0;
    bool data_missing = false;  // alguna muestra apunta fuera del archivo
    // Las primeras `listed` muestras salen de las tablas y las demás, de los fragmentos.
    u32 listed = 0;
    bool listed_sync = false;  // las tablas no traen stss ni stps: todas son clave
    i64 listed_pad = 0;        // como FragPart::pad, para la última de las tablas
    i64 first_dts = 0;         // tfdt inicial; puede ser negativo
    i32 cts_shift = 0;         // se suma al tiempo de composición y se resta al de decodificación
    bool fragmented = false, frag_cts = false;
    std::vector<FragPart> frags;
    std::vector<CursorState> marks;

    bool is_video() const { return handler == cc("vide"); }
    bool is_audio() const { return handler == cc("soun"); }
    bool all_sync() const { return !has_stss && !has_stps; }
    u32 same_size() const { return fragmented ? 0 : fixed_size; }  // el de todas las muestras; 0 = varía
};

struct Movie {
    Source* src = nullptr;
    Box ftyp, moov, mvhd;
    u32 timescale = 0;
    u64 duration = 0;
    std::vector<Track> tracks;  // solo pistas con muestras
    int video = -1;
    u32 empty_tracks = 0;
    std::vector<Box> top_uuid;    // cajas uuid de nivel superior que se copian
    bool top_meta_lost = false;   // hay meta de nivel superior con posiciones absolutas
    bool inconsistent = false;    // las tablas no coinciden entre sí; se usa lo común
    u64 index_bytes = 0;          // moov más moof: tamaño del índice que se recorre
    std::vector<u64> moofs;       // desplazamientos de moof mientras se abre
    bool cut_short = false;       // fragmentado al que le falta el final: se usa lo que llegó a guardarse

    const Track& v() const { return tracks[size_t(video)]; }
    // Rango presentable del video, en ticks del video sobre el tiempo de película.
    i64 begin_ticks() const;
    i64 end_ticks() const;
    double seconds(i64 ticks) const { return double(ticks) / v().timescale; }
};

Err open_movie(Source& s, Movie& m);

// Lee una tabla por ventanas; nunca sale de [t.off, t.off + n * w).
class TableWindow {
public:
    void bind(Source* s, const Table& t, u32 width);
    const u8* at(u32 i) {
        if (i - first_ < have_) return buf_.data() + size_t(i - first_) * w_;
        return load(i);
    }
private:
    const u8* load(u32 i);
    Source* s_ = nullptr;
    Table t_;
    u32 w_ = 4, first_ = 0, have_ = 0;
    std::vector<u8> buf_;
};

// Grupo de muestras consecutivas del mismo trozo con iguales propiedades.
struct Run {
    u32 index = 0, count = 0;
    i64 dts = 0;
    u32 dur = 0;
    i32 cts = 0;
    u64 off = 0;
    u32 size = 0;
    u32 desc = 1;
    u8 key = 0;  // 1 = stss, 2 = stps (GOP abierto declarado)
    bool new_chunk = false;
    i64 pts() const { return dts + cts; }
};

class Cursor {
public:
    Cursor() = default;
    Cursor(Source& s, const Track& t) { bind(s, t); }
    void bind(Source& s, const Track& t);
    bool seek(u32 index);        // queda antes de la muestra index
    void seek_dts(i64 dts);      // queda en una marca con dts <= el pedido
    void set(const CursorState& st) { c_ = st; err_ = Err::Ok; }
    const CursorState& state() const { return c_; }
    bool next(Run& r, u32 max = 0xFFFFFFFFu);  // false = fin o error
    Err err() const { return err_; }
private:
    bool fail(Err e) { err_ = e; return false; }
    bool next_frag(Run& r, u32 max);
    const u8* frag_at(const FragPart& q, u32 i, u32 width);
    Source* s_ = nullptr;
    const Track* t_ = nullptr;
    CursorState c_;
    Err err_ = Err::Ok;
    TableWindow stts_, ctts_, stss_, stps_, stsc_, stco_, stsz_;
    std::vector<u8> fbuf_;
    u32 fpart_ = 0xFFFFFFFFu, ffirst_ = 0, fhave_ = 0;
};

bool sample_at(Source& s, const Track& t, u32 index, Run& r);

// Tipo de fotograma clave, leído del propio flujo de video.
enum class KeyKind : u8 { Clean, HevcCra, OpenAvc, Unknown };
KeyKind key_kind(Source& s, const Track& t, const Run& r);

}  // namespace lc
