// Fuzzing del lector, el planificador y el escritor. Determinista por semilla.
// Uso: fuzz desde hasta semilla1.mp4 [semilla2.mp4 ...]   |   fuzz --file archivo...
// Compilar con -fsanitize=address,undefined. Falla ante cualquier error de memoria, un
// caso lento, o una salida que se dio por buena y no supera la validación.
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>
#include "../core/new_sound.h"

using namespace lc;

struct MemSource final : Source {
    const std::vector<u8>* d = nullptr;
    void set(const std::vector<u8>& v) { d = &v; size = v.size(); }
    bool read(u64 off, void* dst, size_t n) override {
        if (off > size || n > size - off) return false;
        if (n) memcpy(dst, d->data() + off, n);
        return true;
    }
};

struct MemSink final : Sink {
    std::vector<u8> out, buf = std::vector<u8>(4096);
    bool reserve(u8*& p, size_t& cap) override { p = buf.data(); cap = buf.size(); return out.size() < (64u << 20); }
    bool commit(size_t n) override { out.insert(out.end(), buf.begin(), buf.begin() + long(n)); return true; }
};

struct Rng {
    u64 s;
    u64 next() { s ^= s << 13; s ^= s >> 7; s ^= s << 17; return s; }
    u32 below(u64 n) { return n ? u32(next() % n) : 0; }
};

static std::vector<u8> load(const char* path) {
    std::vector<u8> v;
    if (FILE* f = fopen(path, "rb")) {
        u8 b[65536];
        for (size_t n; (n = fread(b, 1, sizeof b, f)) > 0;) v.insert(v.end(), b, b + n);
        fclose(f);
    }
    return v;
}

static long g_opened, g_planned, g_written, g_sounds;

struct CountPcm final : PcmSink {
    u64 n = 0;
    bool pcm(const i16*, size_t frames) override { n += frames; return true; }
};

// Lo que hace la app al guardar con otro volumen, con un decodificador y un codificador inventados.
static const char* new_sound(Plan& p, MemSource& side, std::vector<u8>& bytes, Movie& extra, Rng& r) {
    expect_new_sound(p);
    for (size_t i = 0; i < p.tracks.size(); i++) {
        if (!p.movies[0]->tracks[p.tracks[i].tmpl].is_audio()) continue;
        Plan q;
        std::vector<Slice> slices;
        if (decode_plan(p, p.tracks[i], q, slices) != Err::Ok) return nullptr;
        std::vector<u8> head;
        const Err e = joined_header(q, head);
        if (e == Err::Internal) return "error interno en el índice del sonido";
        if (e != Err::Ok) return nullptr;
        static const u32 rates[] = {8000, 11025, 22050, 44100, 48000, 96000, 3000}, channels[] = {1, 2, 6, 4};
        NewTrack n;
        n.track = i;
        n.channels = channels[r.below(r.below(8) ? 3 : 4)];
        const u32 rate = rates[r.below(r.below(8) ? 6 : 7)];
        if (double(p.tracks[i].movie_dur) / p.mts > 20) return nullptr;
        CountPcm sink;
        SoundRender render;
        if (render.init(p, p.tracks[i], slices, rate, n.channels, r.below(40) / 4.0f, sink) != Err::Ok) return nullptr;
        std::vector<float> f(2048 * n.channels, 0.5f);
        i64 at = i64(r.below(3000)) - 1000;
        for (u32 k = r.below(60); k; k--) {
            const u32 len = 1 + r.below(2048);
            if (!render.push(rescale(at, 10000000, rate), f.data(), len)) return "el sonido se detuvo solo";
            at += r.below(6) ? len : i64(r.below(9000)) - 3000;
        }
        if (!render.finish() || sink.n != render.frames()) return "el sonido no dura lo que el corte";
        n.rate = render.rate();
        n.frames = render.frames();
        n.data = bytes.size();
        for (u64 k = aac_frames(n.frames); k; k--) {
            n.sizes.push_back(1 + r.below(300));
            bytes.resize(bytes.size() + n.sizes.back(), u8(k));
        }
        std::vector<u8> tables;
        extra.src = &side;
        replace_sound(p, extra, n, bytes.size(), tables);
        bytes.insert(bytes.end(), tables.begin(), tables.end());
        side.set(bytes);
        g_sounds++;
    }
    return nullptr;
}

static const char* exercise(const std::vector<u8>& a, const std::vector<u8>& b, Rng& r) {
    MemSource sa, sb;
    sa.set(a);
    sb.set(b);
    Movie m, m2;
    if (open_movie(sa, m) != Err::Ok) return nullptr;
    g_opened++;
    const double end = m.seconds(m.end_ticks());
    std::vector<i64> keys;
    collect_keys(m, keys, 1000);
    const i64 t = i64(r.next() % u64(max_of<i64>(1, min_of<i64>(m.end_ticks(), 1 << 30))));
    FrameNav::step(m, t, 1);
    FrameNav::step(m, t, -1);
    FrameNav::key(m, t, 1);
    FrameNav::key(m, t, -1);

    if (m.v().fragmented) {
        // El índice de la vista previa, delante del archivo, tiene que llevar a los mismos datos.
        std::vector<u8> head;
        const Err e = preview_header(m, head);
        if (e == Err::Internal) return "error interno en el índice de la vista previa";
        if (e == Err::Ok) {
            const u64 n = head.size();
            head.insert(head.end(), a.begin(), a.end());
            MemSource sv;
            sv.set(head);
            Movie v;
            Run x, y;
            if (open_movie(sv, v) != Err::Ok) return "la vista previa no abre";
            const u32 last = m.v().count - 1;
            if (v.v().count != last + 1 || !sample_at(sa, m.v(), last, x) || !sample_at(sv, v.v(), last, y) || y.off != x.off + n || y.size != x.size ||
                y.pts() != x.pts() - m.v().first_dts + preview_delay(m, m.v()))
                return "la vista previa no coincide";
        }
    }

    std::vector<Movie*> mv = {&m};
    if (r.below(4) == 0 && open_movie(sb, m2) == Err::Ok) mv.push_back(&m2);
    std::vector<Segment> segs;
    double at = 0;
    for (u32 i = 0, n = 1 + r.below(3); i < n; i++) {
        const double x = at + r.below(1000) / 1000.0 * end * 0.4, y = x + r.below(1000) / 1000.0 * end * 0.5 + 0.01;
        segs.push_back({r.below(mv.size()), r.below(200) ? x : -1e12, r.below(100) ? y : 1e12});
        at = y;
    }
    Plan p;
    if (make_plan(mv, segs, {r.below(2) != 0, r.below(3) == 0}, p) != Err::Ok) return nullptr;
    g_planned++;
    MemSource side;
    std::vector<u8> bytes;
    Movie extra;
    if (r.below(3) == 0)
        if (const char* bad = new_sound(p, side, bytes, extra, r)) return bad;
    if (p.data > (8u << 20)) return nullptr;
    MemSink sink;
    WriteResult w;
    const Err e = write_movie(p, sink, nullptr, w);
    if (e == Err::Internal) return "error interno al escribir";
    if (e != Err::Ok) return nullptr;
    g_written++;
    MemSource so;
    so.set(sink.out);
    if (sink.out.size() != w.total) return "tamaño distinto del medido";
    static char why[80];
    int line = 0;
    if (validate_output(p, so, &line) == Err::Ok) return nullptr;
    Movie check;
    snprintf(why, sizeof why, "salida rechazada en mp4_writer.cpp:%d (apertura %d)", line, int(open_movie(so, check)));
    return why;
}

static void mutate(std::vector<u8>& v, Rng& r) {
    static const u32 odd[] = {0, 1, 2, 7, 8, 9, 15, 16, 0x7FFFFFFF, 0x80000000, 0xFFFFFFFF, 0xFFFFFFFE, 0x10000, 0xFFFF, 0x01000000, 100000};
    // La mayoría de los cambios cae en el índice, que es donde está el riesgo.
    size_t lo = 0, hi = v.size(), moff = 0, mlen = 0;
    for (size_t i = 4; i + 4 < v.size() && i < v.size(); i++)
        if (!memcmp(&v[i], "moov", 4)) { lo = i - 4; hi = min_of(v.size(), lo + rd32(&v[lo])); break; }
    for (size_t i = 4; i + 4 < v.size(); i++)
        if (!memcmp(&v[i], "moof", 4)) { moff = i - 4; mlen = min_of<size_t>(v.size() - moff, rd32(&v[moff])); break; }
    if (moff && r.below(2) == 0) { lo = moff; hi = moff + mlen; }
    if (r.below(8) == 0) { lo = 0; hi = v.size(); }
    if (hi <= lo + 8) return;
    for (u32 k = 0, n = 1 + r.below(6); k < n; k++) {
        const size_t at = lo + r.below(hi - lo - 4);
        switch (r.below(9)) {
        case 0: v[at] ^= u8(1u << r.below(8)); break;
        case 1: v[at] = u8(r.next()); break;
        case 2: wr32(&v[at], odd[r.below(sizeof odd / 4)]); break;
        case 3: wr32(&v[at], u32(r.next())); break;
        case 4: wr32(&v[at], rd32(&v[at]) + r.below(9) - 4); break;
        case 5: { const size_t from = lo + r.below(hi - lo - 4), len = min_of<size_t>(1 + r.below(64), min_of(hi - at, hi - from)); memmove(&v[at], &v[from], len); break; }
        case 6: if (r.below(4) == 0) { v.resize(at + 4); return; } break;
        case 7: {  // dañar una caja conocida: tamaño, tipo o cantidad de entradas
            static const char* const kinds[] = {"mvhd", "tkhd", "mdhd", "hdlr", "elst", "stsd", "stts", "ctts", "stss", "stsc", "stsz", "stco", "avcC", "hvcC", "esds", "dref", "sbgp", "trak", "stbl", "moof", "traf", "tfhd", "trun", "tfdt", "trex", "mvex"};
            const char* want = kinds[r.below(sizeof kinds / sizeof *kinds)];
            for (size_t i = lo + 4 + r.below((hi - lo) / 2); i + 16 < hi; i++) {
                if (memcmp(&v[i], want, 4)) continue;
                const u32 where = r.below(6);
                if (where == 0) wr32(&v[i - 4], r.below(2) ? odd[r.below(sizeof odd / 4)] : rd32(&v[i - 4]) + r.below(33) - 16);
                else if (where == 1) v[i + r.below(4)] ^= 0x20;
                else wr32(&v[i + 4 + 4 * r.below(3)], r.below(2) ? odd[r.below(sizeof odd / 4)] : r.below(500));
                break;
            }
            break;
        }
        case 8: if (at + 8 < hi) { const u32 x = rd32(&v[at]); wr32(&v[at], rd32(&v[at + 4])); wr32(&v[at + 4], x); } break;
        }
    }
}

int main(int c, char** a) {
    if (c > 2 && !strcmp(a[1], "--file")) {
        for (int i = 2; i < c; i++) {
            const std::vector<u8> v = load(a[i]);
            for (u64 s = 1; s < 40; s++) {
                Rng r{s * 0x9E3779B97F4A7C15ull};
                if (const char* e = exercise(v, v, r)) { printf("FALLA %s: %s\n", a[i], e); return 1; }
            }
        }
        printf("FILES_OK %d\n", c - 2);
        return 0;
    }
    if (c < 4) return 2;
    const u64 from = strtoull(a[1], nullptr, 10), to = strtoull(a[2], nullptr, 10);
    std::vector<std::vector<u8>> seeds;
    for (int i = 3; i < c; i++) seeds.push_back(load(a[i]));
    double slowest = 0;
    for (u64 k = from; k < to; k++) {
        Rng r{(k + 1) * 0x9E3779B97F4A7C15ull};
        r.next();
        std::vector<u8> v = seeds[r.below(seeds.size())];
        const std::vector<u8>& other = seeds[r.below(seeds.size())];
        if (r.below(200)) mutate(v, r);
        const auto t0 = std::chrono::steady_clock::now();
        const char* e = exercise(v, other, r);
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        slowest = ms > slowest ? ms : slowest;
        if (!e && ms > 3000) e = "caso demasiado lento";
        if (e) {
            char name[64];
            snprintf(name, sizeof name, "falla_%llu.mp4", static_cast<unsigned long long>(k));
            if (FILE* f = fopen(name, "wb")) { fwrite(v.data(), 1, v.size(), f); fclose(f); }
            printf("FALLA caso %llu: %s\n", static_cast<unsigned long long>(k), e);
            return 1;
        }
    }
    printf("FUZZ_OK %llu-%llu abiertos=%ld planificados=%ld escritos=%ld sonidos=%ld peor=%.0f ms\n", static_cast<unsigned long long>(from),
           static_cast<unsigned long long>(to), g_opened, g_planned, g_written, g_sounds, slowest);
    return 0;
}
