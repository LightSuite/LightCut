// Planificador: convierte los segmentos pedidos en muestras, tiempos y ediciones.
#pragma once
#include "mp4_reader.h"

namespace lc {

struct Segment {
    u32 src = 0;
    double in = 0, out = 0;  // segundos sobre el tiempo de película de src
};

struct Options {
    bool exact = false;  // ocultar con elst el sobrante del comienzo en vez de mostrarlo
    bool strip = false;  // quitar ubicación y datos personales
};

enum Warn : u32 {
    kWarnStartMoved = 1,     // empieza en un punto distinto del pedido
    kWarnEndMoved = 2,       // un corte intermedio terminó unos fotogramas después
    kWarnHidden = 4,         // queda contenido oculto dentro del archivo
    kWarnTrackDropped = 8,   // alguna pista no se puede conservar
    kWarnTables = 16,        // se pierden tablas auxiliares por muestra
    kWarnTopMeta = 32,       // se pierden metadatos de nivel superior
    kWarnInconsistent = 64,  // el índice original traía tablas que no coinciden
    kWarnEdits = 128,        // una pista usa una edición que no se copia completa
    kWarnJoinMeta = 256,     // al unir, los metadatos salen del primer archivo
    kWarnOutside = 512,      // hay sonido o texto antes o después del video, y no se copia
    kWarnSilence = 1024,     // tras un empalme, el sonido tarda en volver
    kWarnCutShort = 2048,    // a la grabación fragmentada le falta el final
};

// Muestras [a, b) consecutivas de una pista de origen, colocadas en la salida.
struct Piece {
    u32 src = 0, track = 0;
    u32 a = 0, b = 0;
    u32 block = 0;
    i64 out_dts = 0;    // dts de salida de la muestra a
    i64 dts_a = 0;      // dts de origen de la muestra a
    i64 dts_last = 0;   // dts de origen de la muestra b-1
    u32 last_dur = 0;   // duración de salida de la muestra b-1
    i64 cts_add = 0;
};

struct OutEdit {
    i64 dur = 0;     // escala de película
    i64 media = -1;  // escala de pista
};

struct OutTrack {
    u32 tmpl = 0;  // pista de la película 0 de la que se copian las cabeceras
    u32 rate = 0;           // sonido recodificado: su escala de tiempo; 0 = pista copiada
    std::vector<u8> entry;  // y su descripción, que reemplaza a la original
    std::vector<Piece> pieces;
    std::vector<OutEdit> edits;
    u64 samples = 0, bytes = 0;
    i64 media_dur = 0, movie_dur = 0;
    bool ctts = false, ctts_v1 = false;
};

struct Patch {
    u32 src = 0, block = 0;
    u64 off = 0;
    u8 value = 0;
};

struct SegInfo {
    double want_in = 0, want_out = 0;
    double real_in = 0, real_out = 0;  // lo que se verá
    double key_in = 0;                 // desde dónde hay datos en el archivo
};

struct JoinDiff {
    enum What : u8 { None, VideoCodec, Size, VideoConfig, AudioCount, AudioCodec, AudioFormat, AudioConfig, Rotation } what = None;
    u32 file = 0;           // archivo que no coincide con el primero
    u32 a0 = 0, a1 = 0;     // valores del primero
    u32 b0 = 0, b1 = 0;     // valores del otro
};

struct Plan {
    std::vector<Movie*> movies;
    Options opt;
    std::vector<OutTrack> tracks;
    std::vector<Patch> patches;
    std::vector<SegInfo> segs;
    u32 blocks = 0;
    u32 mts = 0;
    i64 movie_dur = 0;
    u64 data = 0;
    u64 estimate = 0;  // tamaño total aproximado
    u32 warnings = 0;
    std::vector<u32> dropped;  // handler de cada pista que no se conserva, o su formato si no dura nada
    JoinDiff diff;
    bool in_place = false;     // las tablas apuntan a los datos donde están en el original
    std::vector<u64> bases;    // y dónde empieza cada archivo si van varios seguidos
    u32 scale(const OutTrack& t) const { return t.rate ? t.rate : movies[0]->tracks[t.tmpl].timescale; }
    double seconds() const { return mts ? double(movie_dur) / mts : 0; }
};

Err make_plan(const std::vector<Movie*>& movies, const std::vector<Segment>& segs, Options opt, Plan& p);

// ¿Se puede unir b a continuación de a sin recodificar? Si no, d explica qué difiere.
Err can_join(Movie& a, Movie& b, JoinDiff& d);

// Navegación por fotogramas del video principal, en ticks sobre el tiempo de película.
struct FrameNav {
    static i64 frame_at(const Movie& m, i64 t);            // fotograma visible en t
    static i64 step(const Movie& m, i64 t, int dir);       // fotograma vecino
    static i64 key(const Movie& m, i64 t, int dir);        // 0: clave <= t; -1: anterior; 1: siguiente
    static i64 frame_end(const Movie& m, i64 t);           // final del fotograma visible en t
    // Segundos que hay que restar al tiempo de película t para obtener el de Media Foundation,
    // que ignora la lista de edición si tiene una entrada y descarta los huecos si tiene más.
    // Un fragmentado se le muestra con el índice de preview_header.
    static double mf_shift(const Movie& m, i64 t);
};

// Cuánto se retrasa cada pista en la vista previa de un fragmentado, en sus ticks: lo justo para
// que ninguna empiece antes de 0 y sigan a tiempo entre sí sin usar la lista de edición.
i64 preview_delay(const Movie& m, const Track& t);

// Tiempos de los fotogramas clave en orden de decodificación; hasta max.
bool collect_keys(const Movie& m, std::vector<i64>& out, size_t max);

}  // namespace lc
