#include "mp4_plan.h"

namespace lc {

namespace {

struct Frame {
    u32 idx;
    i64 pts;
    u32 dur;
    bool key;
};

constexpr size_t kMaxWindow = 1u << 20;

size_t mark_for(const Track& t, i64 dts) {
    size_t lo = 0, hi = t.marks.size();
    while (hi - lo > 1) {
        const size_t mid = lo + (hi - lo) / 2;
        (t.marks[mid].dts <= dts ? lo : hi) = mid;
    }
    return lo;
}

// Fotogramas alrededor de t, en orden de decodificación. Garantiza incluir todos los
// que puedan verse en t o justo después, y algo más para buscar un borde limpio.
struct Window {
    std::vector<Frame> f;
    bool to_end = false;   // llega al final de la pista
    i64 safe = 0;          // ninguna muestra posterior tiene pts menor que esto

    Err load(const Movie& m, i64 t) {
        const Track& v = m.v();
        size_t k = mark_for(v, clamp_time(t - v.max_cts));
        if (k) k--;
        Cursor c(*m.src, v);
        c.set(v.marks[k]);
        f.clear();
        Run r;
        u32 extra = 0;
        while (c.next(r, 1)) {
            if (r.dts + v.min_cts > t && ++extra > 96) { safe = r.dts + v.min_cts; break; }
            if (f.size() >= kMaxWindow) return Err::TooLarge;
            f.push_back({r.index, r.pts(), r.dur, r.key != 0});
        }
        if (c.err() != Err::Ok) return c.err();
        to_end = extra <= 96;
        if (to_end) safe = kTimeMax;
        return f.empty() ? Err::Corrupt : Err::Ok;
    }
    // pts mayor que no supere t; si todos lo superan, el primero.
    i64 at(i64 t) const {
        i64 best = -kTimeMax, low = kTimeMax;
        for (const Frame& x : f) {
            if (x.pts <= t && x.pts > best) best = x.pts;
            low = min_of(low, x.pts);
        }
        return best == -kTimeMax ? low : best;
    }
    // Primer pts >= t, o el final del último fotograma.
    i64 after(i64 t) const {
        i64 best = kTimeMax, end = -kTimeMax;
        for (const Frame& x : f) {
            if (x.pts >= t) best = min_of(best, x.pts);
            end = max_of(end, x.pts + x.dur);
        }
        return best == kTimeMax ? end : best;
    }
};

struct KeyHit {
    u32 idx = 0;
    i64 pts = 0, dts = 0;
    KeyKind kind = KeyKind::Clean;
};

// Último fotograma clave con pts <= t. Con joinable, solo los que admiten empalme.
Err find_key(const Movie& m, i64 t, bool joinable, KeyHit& hit, bool& found) {
    const Track& v = m.v();
    found = false;
    Cursor c(*m.src, v);
    std::vector<Run> keys;
    for (size_t k = mark_for(v, clamp_time(t - v.min_cts)) + 1; k-- > 0 && !found;) {
        c.set(v.marks[k]);
        const u32 stop = k + 1 < v.marks.size() ? v.marks[k + 1].i : v.count;
        keys.clear();
        Run r;
        while (c.state().i < stop && c.next(r)) {
            if (!r.key) continue;
            if (r.count > 1 && r.dur) {  // tramo de fotogramas iguales, todos clave
                const i64 j = t < r.pts() ? 0 : min_of<i64>((t - r.pts()) / r.dur, r.count - 1);
                r.index += u32(j);
                r.dts += j * r.dur;
                r.off += u64(j) * r.size;
            }
            if (r.pts() <= t) keys.push_back(r);
        }
        if (c.err() != Err::Ok) return c.err();
        while (!keys.empty() && !found) {
            const Run& r2 = keys.back();
            const KeyKind kind = key_kind(*m.src, v, r2);
            if (!joinable || kind == KeyKind::Clean || kind == KeyKind::HevcCra) {
                hit = {r2.index, r2.pts(), r2.dts, kind};
                found = true;
            }
            keys.pop_back();
        }
    }
    return Err::Ok;
}

Err first_key(const Movie& m, bool joinable, KeyHit& hit) {
    Cursor c(*m.src, m.v());
    Run r;
    while (c.next(r)) {
        if (!r.key) continue;
        const KeyKind kind = key_kind(*m.src, m.v(), r);
        if (joinable && kind != KeyKind::Clean && kind != KeyKind::HevcCra) continue;
        hit = {r.index, r.pts(), r.dts, kind};
        return Err::Ok;
    }
    return c.err() != Err::Ok ? c.err() : joinable ? Err::NoCleanJoin : Err::Corrupt;
}

// ¿Queda después de t alguna clave donde se pueda empalmar?
Err join_after(const Movie& m, i64 t, bool& found) {
    Cursor c(*m.src, m.v());
    c.seek_dts(clamp_time(t - m.v().max_cts));
    Run r;
    found = false;
    while (!found && c.next(r)) {
        if (!r.key || r.pts() + i64(r.count - 1) * r.dur <= t) continue;
        const KeyKind kind = key_kind(*m.src, m.v(), r);
        found = kind == KeyKind::Clean || kind == KeyKind::HevcCra;
    }
    return c.err();
}

// Bloque: tramo continuo de video de un origen. Tiempos en ticks de su video.
struct Block {
    u32 src = 0, seg = 0;
    i64 toff = 0;             // tiempo de película = tiempo de pista + toff
    u32 key = 0, a = 0, e = 0;  // clave, primera muestra tras las descartadas, fin
    i64 dts_key = 0, dts_a = 0;
    KeyKind kind = KeyKind::Clean;
    i64 B = 0, V = 0, E = 0, M = 0;  // inicio de datos, inicio y fin visibles, fin de datos
    i64 asked_end = 0;               // fin pedido, en tiempo de película
    // en ticks de salida
    i64 OB = 0, OV = 0, OE = 0, OM = 0;
};

struct Builder {
    Plan& p;
    const std::vector<Movie*>& mv;
    std::vector<Block> blocks;
    std::vector<std::vector<int>> map;  // map[película][pista de la 0] = pista o -1

    u32 vts(u32 src) const { return mv[src]->v().timescale; }

    Err add_segment(const Segment& s, u32 seg, bool last_segment);
    Err video_track();
    Err other_track(u32 tmpl);
    bool spread_head(const Block& b, i64 shift, u32 ots, u32& head) const;
    void edits(OutTrack& t, i64 org, u32 ts);
    Err cra_patches(const Block& b, u32 block);
    void check_outside(const Track& t);
};

bool bad(double x) { return !(x == x) || x > 1e12 || x < -1e12; }

i64 to_ticks(double seconds, u32 ts) {
    const double x = seconds * ts, top = double(kTimeMax);
    return x >= top ? kTimeMax : x <= -top ? -kTimeMax : i64(x + (x < 0 ? -0.5 : 0.5));
}

Err Builder::add_segment(const Segment& s, u32 seg, bool last_segment) {
    const Movie& m = *mv[s.src];
    const Track& v = m.v();
    SegInfo info;
    info.want_in = s.in;
    info.want_out = s.out;
    if (bad(s.in) || bad(s.out)) return Err::EmptyRange;
    const i64 lo = m.begin_ticks(), hi = m.end_ticks();
    const i64 T0 = max_of(lo, to_ticks(s.in, v.timescale));
    const i64 T1 = min_of(hi, to_ticks(s.out, v.timescale));
    if (T1 <= T0) return Err::EmptyRange;

    const size_t first_block = blocks.size();
    for (const Edit& ed : v.edits) {
        if (ed.media < 0) continue;
        const i64 es = rescale(ed.start, v.timescale, m.timescale);
        const i64 ee = min_of(hi, clamp_time(es + rescale(ed.dur, v.timescale, m.timescale)));
        if (T1 <= es || T0 >= ee) continue;
        const bool user_start = T0 >= es, user_end = T1 < ee;
        Block b;
        b.src = s.src;
        b.seg = seg;
        b.toff = es - ed.media;
        b.asked_end = T1;
        const i64 ms = max_of(T0, es) - b.toff, me = min_of(T1, ee) - b.toff;
        const bool joined = !blocks.empty();
        // Los empalmes van siempre en un fotograma clave y sin nada oculto: así basta una
        // sola edición. Con varias, los reproductores desplazan video y audio (ver SPEC.md).
        const bool exact = p.opt.exact && !joined;

        KeyHit k;
        bool found = false;
        if (const Err e = find_key(m, ms, joined, k, found); e != Err::Ok) return e;
        if (!found)
            if (const Err e = first_key(m, joined, k); e != Err::Ok) return e;
        if (k.pts >= me) return joined && !found ? Err::NoCleanJoin : Err::EmptyRange;
        b.key = k.idx;
        b.dts_key = k.dts;
        b.kind = k.kind;
        b.B = k.pts;

        Window w;
        if (const Err e = w.load(m, ms); e != Err::Ok) return e;
        i64 half = 0;
        for (const Frame& x : w.f) half = max_of<i64>(half, x.dur);
        half /= 2;
        if (exact || !user_start) b.V = max_of(b.B, w.at(ms));
        else b.V = b.B + half < ed.media ? ed.media : b.B;  // no revelar lo que ya estaba oculto

        // Final: último fotograma pedido y lo que haga falta para decodificarlo.
        if (const Err e = w.load(m, me); e != Err::Ok) return e;
        i64 top = -kTimeMax;
        for (const Frame& x : w.f)
            if (x.pts < me && x.idx >= b.key) b.e = x.idx + 1;
        if (b.e <= b.key) b.e = b.key + 1;
        b.E = w.after(me);
        if (!user_end) {  // respetar el final de la edición original salvo redondeos
            const i64 limit = clamp_time(ed.media + rescale(ed.dur, v.timescale, m.timescale));
            u32 d = 0;
            for (const Frame& x : w.f) if (x.pts < me) d = max_of(d, x.dur);
            if (limit + d / 2 < b.E) b.E = limit;
        }
        const auto max_pts = [&](u32 e) {
            i64 r = -kTimeMax;
            for (const Frame& x : w.f) if (x.idx >= b.key && x.idx < e) r = max_of(r, x.pts);
            return r;
        };
        top = max_pts(b.e);
        if (!last_segment && user_end) {
            // Avanzar hasta el primer punto donde no queda ningún fotograma a medio mostrar.
            const u32 end_idx = min_of(w.f.back().idx + 1, b.e + 256);
            for (u32 e = b.e; e <= end_idx; e++) {
                const i64 mp = max_pts(e);
                i64 rest = w.safe;
                for (const Frame& x : w.f) if (x.idx >= e) rest = min_of(rest, x.pts);
                if (mp < rest) {
                    b.e = e;
                    top = mp;
                    const i64 clean = w.after(mp + 1);
                    if (clean > b.E) p.warnings |= kWarnEndMoved;
                    b.E = max_of(b.E, clean);
                    break;
                }
            }
        }
        b.M = top < b.E ? b.E : w.after(top + 1);
        b.M = max_of(b.M, b.E);
        if (b.E <= b.V) return Err::EmptyRange;
        i64 tail = -kTimeMax;
        for (const Frame& x : w.f) if (x.idx >= b.key && x.idx < b.e) tail = max_of(tail, x.pts + x.dur);
        if (tail <= b.V) return Err::Corrupt;  // tiempos sin sentido: nada que mostrar

        // Fotogramas adelantados de un GOP abierto: van justo tras la clave y se ven
        // antes que ella. En HEVC se pueden quitar; en un empalme hay que quitarlos.
        b.a = b.key + 1;
        b.dts_a = b.dts_key;
        if (b.a < b.e) {
            Cursor c(*m.src, v);
            Run r;
            if (!c.seek(b.a)) return c.err();
            while (c.next(r, 1)) {
                b.dts_a = r.dts;
                if (r.pts() >= b.B || !(joined || v.codec.hevc || v.codec.avc) || b.a >= b.e) break;
                b.a++;
            }
            if (c.err() != Err::Ok) return c.err();
        }

        if (joined) {
            const Block& q = blocks.back();
            // Se quiere quitar lo que hay entre ambos: si la clave cae antes, se repetiría.
            if (user_start && q.src == b.src && q.toff == b.toff && T0 >= q.asked_end && b.B < q.M) {
                KeyHit any;
                bool seen = false;
                if (const Err e = find_key(m, ms, false, any, seen); e != Err::Ok) return e;
                if (seen && any.pts >= q.M) return Err::NoCleanJoin;
                // Ampliar la parte solo sirve si más adelante hay dónde empalmar.
                if (const Err e = join_after(m, ms, seen); e != Err::Ok) return e;
                return seen ? Err::NoKeyInGap : Err::NoCleanJoin;
            }
        }
        blocks.push_back(b);
    }
    if (blocks.size() == first_block) return Err::EmptyRange;

    const Block &f = blocks[first_block], &l = blocks.back();
    info.real_in = m.seconds(f.V + f.toff);
    info.key_in = m.seconds(f.B + f.toff);
    info.real_out = m.seconds(l.E + l.toff);
    i64 want = FrameNav::frame_at(m, T0);
    if (f.V + f.toff != want) p.warnings |= kWarnStartMoved;
    for (size_t i = first_block; i < blocks.size(); i++)
        if (blocks[i].V > blocks[i].B) p.warnings |= kWarnHidden;
    p.segs.push_back(info);
    return Err::Ok;
}

Err bytes_between(const Movie& m, const Track& t, u32 a, u32 b, u64& out) {
    Cursor c(*m.src, t);
    if (!c.seek(a)) return c.err();
    const u64 at = c.state().bytes;
    if (t.data_missing) {
        Run r;
        while (c.state().i < b && c.next(r, b - c.state().i))
            if (r.off > m.src->size || u64(r.size) * r.count > m.src->size - r.off) return Err::DataMissing;
        if (c.err() != Err::Ok) return c.err();
    } else if (!c.seek(b)) {
        return c.err();
    }
    out += c.state().bytes - at;
    return Err::Ok;
}

i64 out_last(const Piece& q, u32 ots, u32 sts) { return q.out_dts + rescale(q.dts_last - q.dts_a, ots, sts); }

Err close_piece(OutTrack& t, i64 next_dts, u32 ots, u32 sts) {
    Piece& q = t.pieces.back();
    const i64 d = next_dts - out_last(q, ots, sts);
    if (d < 0 || d > 0xFFFFFFFFll) return Err::TooLarge;
    q.last_dur = u32(d);
    return Err::Ok;
}

Err finish_track(const std::vector<Movie*>& mv, OutTrack& t, u32 ots) {
    t.samples = t.bytes = 0;
    u64 listed = 0;
    for (const Piece& q : t.pieces) {
        const Track& s = mv[q.src]->tracks[q.track];
        if (const Err e = bytes_between(*mv[q.src], s, q.a, q.b, t.bytes); e != Err::Ok) return e;
        t.samples += q.b - q.a;
        if (!s.same_size()) listed += q.b - q.a;
        if (s.ctts.n || s.frag_cts || q.cts_add) t.ctts = true;
        i32 low = s.min_cts;
        if (q.b - q.a == 1) {
            Run r;
            if (!sample_at(*mv[q.src]->src, s, q.a, r)) return Err::Corrupt;
            low = r.cts;
        }
        if (rescale(low, ots, s.timescale) + q.cts_add < 0) t.ctts_v1 = true;
    }
    if (t.samples > 0xFFFFFFFFull || listed > 50000000 || t.bytes > u64(kTimeMax)) return Err::TooLarge;
    const Piece& q = t.pieces.back();
    t.media_dur = out_last(q, ots, mv[q.src]->tracks[q.track].timescale) + q.last_dur;
    return Err::Ok;
}

Err Builder::cra_patches(const Block& b, u32 block) {
    const Movie& m = *mv[b.src];
    Run r;
    if (!sample_at(*m.src, m.v(), b.key, r)) return Err::Corrupt;
    const u32 ln = m.v().codec.nal_len;
    u64 pos = r.off;
    const u64 end = r.off + r.size;
    for (u32 k = 0; end - pos > ln; k++) {
        u8 h[5] = {};
        if (k > 4096) return Err::NoCleanJoin;
        if (p.patches.size() > 20000 || !m.src->spend(100)) return Err::TooLarge;
        if (!m.src->read(pos, h, ln + 1)) return Err::Read;
        u32 n = 0;
        for (u32 i = 0; i < ln; i++) n = n << 8 | h[i];
        if (!n || n > end - pos - ln) return Err::NoCleanJoin;
        // CRA -> BLA_N_LP: el cambio que el propio estándar prevé para empalmar.
        if ((h[ln] >> 1 & 63) == 21) p.patches.push_back({b.src, block, pos + ln, u8((h[ln] & 0x81) | 18 << 1)});
        pos += ln + n;
    }
    return Err::Ok;
}

// ¿Se puede adelantar el bloque `shift` ticks apretando los dts del comienzo? head: cuántas
// muestras hay que tocar. Exige que ningún fotograma quede antes de su propio dts.
bool Builder::spread_head(const Block& b, i64 shift, u32 ots, u32& head) const {
    const Movie& m = *mv[b.src];
    const u32 sts = vts(b.src);
    for (u32 k = 0, at = b.key; k < 64; k++) {
        if (at == b.key + 1) at = b.a;
        if (at >= b.e) { head = k; return true; }
        Run r;
        if (!sample_at(*m.src, m.v(), at++, r)) return false;
        const i64 dts = rescale(r.dts - b.dts_key, ots, sts) - shift;
        if (dts >= i64(k)) { head = k; return true; }
        if (dts + rescale(r.cts, ots, sts) < i64(k)) return false;
    }
    return false;
}

Err Builder::video_track() {
    OutTrack t;
    t.tmpl = u32(mv[0]->video);
    const u32 ots = vts(0);
    i64 org = 0, base = 0;
    for (size_t i = 0; i < blocks.size(); i++) {
        const Block& b = blocks[i];
        const Movie& m = *mv[b.src];
        const u32 sts = vts(b.src);
        i64 natural = org - base + b.OB - rescale(b.B - b.dts_key, ots, sts);
        u32 head = 0;
        if (!i) {
            org = -natural;
            natural = 0;
            // Hay reproductores que ignoran la lista de edición (Media Foundation). Para que
            // ahí el audio no se desfase, el primer fotograma sale tan retrasado respecto de
            // su dts como en el original.
            Run first;
            if (!sample_at(*m.src, m.v(), 0, first)) return Err::Corrupt;
            const i64 usual = max_of<i64>(0, rescale(first.cts, ots, sts));
            if (org < usual) { base = usual - org; org = usual; }
            else if (org > usual && spread_head(b, org - usual, ots, head)) { natural = usual - org; org = usual; }
        }
        // Cada bloque aporta la clave y, tras lo descartado, el resto. Las `head` primeras
        // muestras van sueltas porque sus dts se aprietan.
        for (u32 at = b.key, k = 0; at < b.e; k++) {
            if (at == b.key + 1) at = b.a;
            if (at >= b.e) break;
            const u32 upto = k < head || (at == b.key && b.a > b.key + 1) ? at + 1 : b.e;
            Piece q;
            q.src = b.src;
            q.track = u32(m.video);
            q.a = at;
            q.b = upto;
            q.block = u32(i);
            at = upto;
            Run ra, rb;
            if (!sample_at(*m.src, m.v(), q.a, ra) || !sample_at(*m.src, m.v(), q.b - 1, rb)) return Err::Corrupt;
            q.dts_a = ra.dts;
            q.dts_last = rb.dts;
            const i64 want = natural + rescale(ra.dts - b.dts_key, ots, sts);
            q.out_dts = want;
            q.cts_add = base;
            const i64 least = t.pieces.empty() ? 0 : out_last(t.pieces.back(), ots, vts(t.pieces.back().src)) + 1;
            if (q.out_dts < least) { q.out_dts = least; q.cts_add += want - least; }
            if (!t.pieces.empty())
                if (const Err e = close_piece(t, q.out_dts, ots, vts(t.pieces.back().src)); e != Err::Ok) return e;
            q.last_dur = u32(min_of<i64>(rescale(rb.dur, ots, sts), 0xFFFFFFFFll));
            t.pieces.push_back(q);
        }
        if (i && b.kind == KeyKind::HevcCra)
            if (const Err e = cra_patches(b, u32(i)); e != Err::Ok) return e;
    }
    if (const Err e = finish_track(mv, t, ots); e != Err::Ok) return e;
    edits(t, org, ots);
    p.tracks.push_back(static_cast<OutTrack&&>(t));
    return Err::Ok;
}

// Primera muestra que cubre t (o la primera posterior); count si no hay.
Err sample_covering(const Movie& m, const Track& t, i64 at, u32& idx) {
    Cursor c(*m.src, t);
    c.seek_dts(at);
    Run r;
    idx = t.count;
    while (c.next(r)) {
        if (r.dts + i64(r.count) * r.dur <= at) continue;
        idx = r.index + (at > r.dts && r.dur ? u32((at - r.dts) / r.dur) : 0);
        return Err::Ok;
    }
    return c.err();
}

// Primera muestra con dts >= t.
Err sample_from(const Movie& m, const Track& t, i64 at, u32& idx) {
    Cursor c(*m.src, t);
    c.seek_dts(at - 1);
    Run r;
    idx = t.count;
    while (c.next(r)) {
        if (r.dts >= at) { idx = r.index; return Err::Ok; }
        if (r.dur && r.dts + i64(r.count) * r.dur >= at) {
            idx = r.index + u32((at - r.dts + r.dur - 1) / r.dur);
            if (idx < r.index + r.count) return Err::Ok;
            idx = t.count;
        }
    }
    return c.err();
}

Err sync_before(const Movie& m, const Track& t, u32& idx) {
    if (t.all_sync()) return Err::Ok;
    Cursor c(*m.src, t);
    size_t k = 0;
    while (k + 1 < t.marks.size() && t.marks[k + 1].i <= idx) k++;
    for (k++; k-- > 0;) {
        c.set(t.marks[k]);
        Run r;
        u32 best = 0;
        bool found = false;
        const u32 stop = k + 1 < t.marks.size() ? min_of(t.marks[k + 1].i, idx + 1) : idx + 1;
        while (c.state().i < stop && c.next(r))
            if (r.key && r.index <= idx) { best = r.index; found = true; }
        if (c.err() != Err::Ok) return c.err();
        if (found) { idx = best; return Err::Ok; }
    }
    idx = 0;
    return Err::Ok;
}

bool is_text(u32 handler) { return handler == cc("sbtl") || handler == cc("subt") || handler == cc("text"); }

// Primera muestra independiente desde idx, sin llegar a end.
Err sync_after(const Movie& m, const Track& t, u32& idx, u32 end) {
    if (t.all_sync()) return Err::Ok;
    Cursor c(*m.src, t);
    if (!c.seek(idx)) return c.err();
    Run r;
    while (c.state().i < end && c.next(r, end - c.state().i))
        if (r.key) { idx = r.index; return Err::Ok; }
    idx = end;
    return c.err();
}

// Muestras previas que el decodificador necesita para arrancar sin defectos.
u32 preroll(const Track& t, u32 dur) {
    if (!t.is_audio() || t.codec.pcm) return 0;
    switch (t.codec.fourcc) {
    case cc("Opus"): return dur ? u32(min_of<u64>((u64(t.timescale) * 80 / 1000 + dur - 1) / dur, 64)) : 4;
    case cc("mp4a"): case cc("ac-3"): case cc("ec-3"): case cc(".mp3"): return 1;
    default: return 0;
    }
}

Err Builder::other_track(u32 tmpl) {
    const Track& t0 = mv[0]->tracks[tmpl];
    const u32 ots = t0.timescale, vo = vts(0);
    const bool many = blocks.size() > 1;
    if (many && (t0.handler == cc("tmcd") || (t0.is_video() && !t0.all_sync()))) {
        p.warnings |= kWarnTrackDropped;
        p.dropped.push_back(t0.handler);
        return Err::Ok;
    }
    // Muestras que no duran nada, como las de reparación de GoPro: no hay instante donde ponerlas.
    if (t0.count && t0.end_pts <= 0) {
        p.warnings |= kWarnTrackDropped;
        p.dropped.push_back(t0.codec.fourcc);
        return Err::Ok;
    }
    OutTrack t;
    t.tmpl = tmpl;
    i64 org = 0, end = 0;
    for (size_t i = 0; i < blocks.size(); i++) {
        const Block& b = blocks[i];
        const int ti = map[b.src][tmpl];
        if (ti < 0) continue;
        const Movie& m = *mv[b.src];
        const Track& s = m.tracks[size_t(ti)];
        const u32 sv = vts(b.src);

        // Edición de esta pista que más se superpone con el bloque.
        const i64 T0 = b.B + b.toff, T1 = b.M + b.toff;
        const Edit* ed = nullptr;
        i64 best = 0, total = 0, est = 0;
        if (!m.src->spend(s.edits.size() * 4)) return Err::TooLarge;
        for (const Edit& x : s.edits) {
            if (x.media < 0) continue;
            const i64 xs = rescale(x.start, sv, m.timescale);
            const i64 xe = clamp_time(xs + rescale(x.dur, sv, m.timescale));
            const i64 over = min_of(T1, xe) - max_of(T0, xs);
            if (over <= 0) continue;
            total += over;
            if (over > best) { best = over; ed = &x; est = xs; }
        }
        if (!ed) continue;
        if (total - best > i64(sv) / 20) p.warnings |= kWarnEdits;

        const i64 mb = ed->media + rescale(T0 - est, s.timescale, sv);
        const i64 me = ed->media + rescale(T1 - est, s.timescale, sv);
        const i64 elim = clamp_time(ed->media + rescale(ed->dur, s.timescale, m.timescale));
        const i64 lo = max_of(mb, ed->media), hi = min_of(me, elim);
        if (lo >= hi) continue;
        u32 a, e;
        if (const Err x = sample_covering(m, s, clamp_time(lo - max_of(0, s.max_cts)), a); x != Err::Ok) return x;
        if (const Err x = sample_from(m, s, clamp_time(hi - min_of(0, s.min_cts)), e); x != Err::Ok) return x;
        if (a >= e) continue;
        // Tras un empalme, el sonido que depende de muestras anteriores espera a la próxima
        // independiente: retroceder haría oír lo que se pidió quitar. Salvo si continúa donde
        // quedó, o si la anterior cae en el tramo oculto del bloque (entre B y V).
        bool wait = i && t0.is_audio() && !s.all_sync();
        const i64 seen = max_of(lo, mb + rescale(b.V - b.B, s.timescale, sv));
        if (wait && !t.pieces.empty()) {
            const Piece& q = t.pieces.back();
            if (q.src == b.src && q.track == u32(ti) && a >= q.a && a <= q.b) wait = false;
        }
        if (wait && b.V > b.B) {
            u32 k = a;
            Run r;
            if (const Err x = sample_covering(m, s, seen, k); x != Err::Ok) return x;
            if (k < e) {
                if (const Err x = sync_before(m, s, k); x != Err::Ok) return x;
                if (!sample_at(*m.src, s, k, r)) return Err::Corrupt;
                if (r.key && r.dts >= mb) { a = k; wait = false; }
            }
        }
        if (wait || !i)
            if (const Err x = wait ? sync_after(m, s, a, e) : sync_before(m, s, a); x != Err::Ok) return x;
        if (a >= e) { p.warnings |= kWarnSilence; continue; }
        Run ra, rb;
        if (!sample_at(*m.src, s, a, ra)) return Err::Corrupt;
        if (wait && ra.dts - seen > i64(s.timescale) / 10) p.warnings |= kWarnSilence;

        const i64 at = rescale(b.OB, ots, vo);  // inicio del bloque respecto del primero
        // Una muestra de datos no se ve antes de su bloque ni de su propia edición.
        const bool clip = !t0.is_audio() && (i || lo > mb);
        if (t.pieces.empty()) {
            const u32 pre = i ? 0 : min_of(a, preroll(s, ra.dur));
            if (pre && !sample_at(*m.src, s, a -= pre, ra)) return Err::Corrupt;
            org = rescale(mb - (clip ? max_of(ra.dts, lo) : ra.dts), ots, s.timescale) - at;
        }
        i64 want = org + at + rescale((clip ? max_of(ra.dts, lo) : ra.dts) - mb, ots, s.timescale);
        if (!t.pieces.empty()) {
            // Recortar el final anterior para que este empiece a tiempo.
            Cursor back;
            size_t bound = 0;
            // Un subtítulo que terminó antes no debe quedarse en pantalla: lo borra una muestra vacía
            // (2 bytes) de su pista o de la que sigue. Un hueco en la lista de edición no sirve: FFmpeg lo ignora.
            Piece gap = t.pieces.back();
            gap.out_dts = out_last(gap, ots, mv[gap.src]->tracks[gap.track].timescale) + gap.last_dur;
            bool stays = is_text(t0.handler) && want - gap.out_dts > ots / 100;
            for (int k = 0; k < 2 && stays; k++) {
                if (k) { gap.src = b.src; gap.track = u32(ti); }
                Source& from = *mv[gap.src]->src;
                Cursor c(from, mv[gap.src]->tracks[gap.track]);
                Run r;
                while (stays && c.next(r)) {
                    if (r.size != 2 || r.off > from.size - 2) continue;
                    gap.a = r.index;
                    gap.b = r.index + 1;
                    gap.dts_a = gap.dts_last = r.dts;
                    t.pieces.push_back(gap);
                    stays = false;
                }
                if (c.err() != Err::Ok) return c.err();
            }
            for (u32 guard = 0; !t.pieces.empty(); guard++) {
                if (guard > 20000) return Err::TooLarge;
                Piece& q = t.pieces.back();
                const Track& qs = mv[q.src]->tracks[q.track];
                Run rl;
                if (bound != t.pieces.size()) { back.bind(*mv[q.src]->src, qs); bound = t.pieces.size(); }
                if (!back.seek(q.b - 1) || !back.next(rl, 1)) return back.err() != Err::Ok ? back.err() : Err::Corrupt;
                q.dts_last = rl.dts;
                const i64 room = want - out_last(q, ots, qs.timescale);
                const i64 need = t0.is_audio() ? max_of<i64>(1, rescale(rl.dur, ots, qs.timescale) / 2) : 1;
                if (room >= need) break;
                if (--q.b == q.a) t.pieces.pop_back();
            }
            if (t.pieces.empty()) org -= want, want = 0;
            else if (const Err x = close_piece(t, want, ots, mv[t.pieces.back().src]->tracks[t.pieces.back().track].timescale); x != Err::Ok) return x;
        }
        Piece q;
        q.src = b.src;
        q.track = u32(ti);
        q.block = u32(i);
        // Tras un empalme, la muestra de datos ya empezada va suelta y dura solo lo que le queda:
        // entera, retrasaría a todas las que siguen.
        for (u32 k = 0; k < 64 && clip && a + 1 < e && ra.dts < lo && want > org + at + rescale(ra.dts - mb, ots, s.timescale); k++) {
            q.a = a;
            q.b = ++a;
            q.out_dts = want;
            q.dts_a = q.dts_last = ra.dts;
            t.pieces.push_back(q);
            if (!sample_at(*m.src, s, a, ra)) return Err::Corrupt;
            want = max_of(want + 1, org + at + rescale(ra.dts - mb, ots, s.timescale));
            if (const Err x = close_piece(t, want, ots, s.timescale); x != Err::Ok) return x;
        }
        if (!sample_at(*m.src, s, e - 1, rb)) return Err::Corrupt;
        q.a = a;
        q.b = e;
        q.out_dts = want;
        q.dts_a = ra.dts;
        q.dts_last = rb.dts;
        q.last_dur = u32(min_of<i64>(rescale(rb.dur, ots, s.timescale), 0xFFFFFFFFll));
        end = org + rescale(b.OM, ots, vo);
        if (!t0.is_audio()) {
            const i64 late = want - (org + at + rescale(ra.dts - mb, ots, s.timescale));  // lo ya transcurrido de una muestra única
            q.last_dur = u32(max_of<i64>(1, min_of<i64>(q.last_dur - (a + 1 == e ? late : 0), end - out_last(q, ots, s.timescale))));
        }
        t.pieces.push_back(q);
    }
    if (t.pieces.empty()) return Err::Ok;
    if (const Err e = finish_track(mv, t, ots); e != Err::Ok) return e;
    edits(t, org, ots);
    if (t.edits.empty()) return Err::Ok;  // en la parte visible esta pista no tiene nada
    p.tracks.push_back(static_cast<OutTrack&&>(t));
    return Err::Ok;
}

// La película de salida dura lo que el video: avisar si algo queda fuera sin haberlo pedido.
void Builder::check_outside(const Track& t) {
    for (const Block& b : blocks) {
        const Movie& m = *mv[b.src];
        const int ti = map[b.src][size_t(&t - mv[0]->tracks.data())];
        if (ti < 0) continue;
        const u32 sv = vts(b.src);
        const i64 lo = m.begin_ticks(), hi = m.end_ticks(), slack = sv / 5;
        if (!m.src->spend(m.tracks[size_t(ti)].edits.size() * 4)) return;  // el plan falla enseguida por el mismo tope
        for (const Edit& e : m.tracks[size_t(ti)].edits) {
            if (e.media < 0) continue;
            const Track& s = m.tracks[size_t(ti)];
            const i64 xs = rescale(e.start, sv, m.timescale);
            const i64 xe = xs + min_of(rescale(e.dur, sv, m.timescale), rescale(max_of<i64>(0, s.end_pts - e.media), sv, s.timescale));
            if ((b.V + b.toff <= lo && xs < lo - slack) || (b.asked_end >= hi && xe > hi + slack)) p.warnings |= kWarnOutside;
        }
    }
}

void Builder::edits(OutTrack& t, i64 org, u32 ts) {
    const u32 vo = vts(0);
    const auto to_movie = [&](i64 v) { return rescale_floor(v, p.mts, vo); };
    i64 shown = 0;
    for (size_t i = 0; i < blocks.size();) {
        size_t j = i;
        i64 len = blocks[i].OE - blocks[i].OV;
        // Bloques contiguos sin nada oculto entre medio forman una sola edición.
        while (j + 1 < blocks.size() && blocks[j].OE == blocks[j].OM && blocks[j + 1].OV == blocks[j + 1].OB) {
            j++;
            len += blocks[j].OE - blocks[j].OV;
        }
        i64 dur = to_movie(shown + len) - to_movie(shown);
        i64 media = org + rescale(blocks[i].OV, ts, vo);
        const bool last = j + 1 == blocks.size();
        shown += len;
        i = j + 1;
        if (media < 0) {
            const i64 gap = min_of(dur, rescale(-media, p.mts, ts));
            if (gap > 0) t.edits.push_back({gap, -1});
            dur -= gap;
            media = 0;
        }
        if (dur <= 0) continue;
        // Con ctts la presentación termina después de media_dur; ahí ya está bien acotada.
        const i64 left = t.ctts ? kTimeMax : t.media_dur - media;
        if (left <= 0) {
            if (!last) t.edits.push_back({dur, -1});
            continue;
        }
        if (last) dur = min_of(dur, max_of<i64>(1, rescale(left, p.mts, ts)));
        t.edits.push_back({dur, media});
    }
    t.movie_dur = 0;
    for (const OutEdit& e : t.edits) t.movie_dur += e.dur;
}

// --- compatibilidad para unir ---

u64 entry_children(Source& s, const Track& t, Box& entry) {
    Box stsd;
    if (!find_box(s, t.stbl.body(), t.stbl.end(), cc("stsd"), stsd) || stsd.len() < 8) return 0;
    BoxIter it(s, stsd.body() + 8, stsd.end());
    if (!it.next(entry)) return 0;
    u32 skip = 78;
    if (t.is_audio()) {
        u8 v[2] = {};
        if (entry.len() < 28 || !s.read(entry.body() + 8, v, 2)) return 0;
        skip = v[1] == 2 ? 64 : v[1] == 1 ? 44 : 28;
    }
    return entry.len() >= skip ? entry.body() + skip : 0;
}

bool same_bytes(Source& a, u64 ao, Source& b, u64 bo, u64 n) {
    u8 x[512], y[512];
    while (n) {
        const size_t k = size_t(min_of<u64>(n, sizeof x));
        if (!a.read(ao, x, k) || !b.read(bo, y, k) || memcmp(x, y, k)) return false;
        ao += k; bo += k; n -= k;
    }
    return true;
}

// Configuración del decodificador dentro de esds (etiqueta 5); los campos de tasa varían.
bool esds_config(Source& s, const Box& b, u8* out, u32& n) {
    u8 d[256];
    const u32 len = u32(min_of<u64>(b.len(), sizeof d));
    if (len < 4 || !s.read(b.body(), d, len)) return false;
    u32 i = 4;
    while (i + 2 <= len) {
        const u8 tag = d[i++];
        u32 size = 0;
        for (int k = 0; k < 4 && i < len; k++) {
            const u8 c = d[i++];
            size = size << 7 | (c & 127);
            if (!(c & 128)) break;
        }
        if (tag == 3) {
            if (i + 3 > len) return false;
            const u8 f = d[i + 2];
            i += 3;
            if (f & 0x80) i += 2;
            if (f & 0x40) { if (i >= len) return false; i += 1u + d[i]; }
            if (f & 0x20) i += 2;
        } else if (tag == 4) {
            i += 13;
        } else if (tag == 5) {
            n = min_of<u32>(size, 64);
            if (i + n > len) return false;
            memcpy(out, d + i, n);
            return true;
        } else {
            i += size;
        }
    }
    return false;
}

bool find_config(Source& s, const Box& entry, u64 from, u32 type, Box& out) {
    if (find_box(s, from, entry.end(), type, out)) return true;
    Box wave;
    return find_box(s, from, entry.end(), cc("wave"), wave) && find_box(s, wave.body(), wave.end(), type, out);
}

bool same_config(Source& a, const Track& ta, Source& b, const Track& tb) {
    Box ea, eb;
    const u64 fa = entry_children(a, ta, ea), fb = entry_children(b, tb, eb);
    if (!fa || !fb) return false;
    static const u32 kinds[] = {cc("avcC"), cc("hvcC"), cc("av1C"), cc("vpcC"), cc("dvcC"), cc("dvvC"), cc("colr"),
                                cc("dOps"), cc("dac3"), cc("dec3"), cc("alac"), cc("dfLa"), cc("pcmC"), cc("esds")};
    for (const u32 k : kinds) {
        Box x, y;
        const bool hx = find_config(a, ea, fa, k, x), hy = find_config(b, eb, fb, k, y);
        if (hx != hy) return false;
        if (!hx) continue;
        if (k == cc("esds")) {
            u8 cx[64], cy[64];
            u32 nx = 0, ny = 0;
            const bool ox = esds_config(a, x, cx, nx), oy = esds_config(b, y, cy, ny);
            if (ox != oy || nx != ny || memcmp(cx, cy, nx)) return false;
        } else if (x.len() != y.len() || !same_bytes(a, x.body(), b, y.body(), x.len())) {
            return false;
        }
    }
    return true;
}

// Grados que gira el video al mostrarse, según tkhd; 1000 + algo si es otra transformación.
u32 rotation(const Movie& m) {
    Box tkhd;
    u8 version = 0, x[20];
    if (!find_box(*m.src, m.v().trak.body(), m.v().trak.end(), cc("tkhd"), tkhd) || !m.src->read(tkhd.body(), &version, 1)) return 0;
    const u64 at = version ? 52 : 40;
    if (tkhd.len() < at + 36 || !m.src->read(tkhd.body() + at, x, sizeof x)) return 0;
    const auto sign = [&](u32 k) { const i32 v = i32(rd32(x + k)); return v > 0 ? 1 : v < 0 ? -1 : 0; };
    const int a = sign(0), b = sign(4), c = sign(12), d = sign(16);
    if (a >= 0 && !b && !c && d >= 0) return 0;
    if (!a && b > 0 && c < 0 && !d) return 90;
    if (a < 0 && !b && !c && d < 0) return 180;
    if (!a && b < 0 && c > 0 && !d) return 270;
    return u32(1000 + (a + 1) * 27 + (b + 1) * 9 + (c + 1) * 3 + d + 1);
}

Err match_tracks(const std::vector<Movie*>& mv, std::vector<std::vector<int>>& map, Plan& p) {
    const Movie& a = *mv[0];
    map.assign(mv.size(), std::vector<int>(a.tracks.size(), -1));
    for (size_t i = 0; i < a.tracks.size(); i++) map[0][i] = int(i);
    for (size_t f = 1; f < mv.size(); f++) {
        const Movie& b = *mv[f];
        const auto differ = [&](JoinDiff::What w, u32 a0, u32 a1, u32 b0, u32 b1) {
            p.diff = {w, u32(f), a0, a1, b0, b1};
            return Err::JoinMismatch;
        };
        const Codec &x = a.v().codec, &y = b.v().codec;
        if (x.fourcc != y.fourcc) return differ(JoinDiff::VideoCodec, x.fourcc, 0, y.fourcc, 0);
        if (x.width != y.width || x.height != y.height) return differ(JoinDiff::Size, x.width, x.height, y.width, y.height);
        const u32 ra = rotation(a), rb = rotation(b);
        if (ra != rb) return differ(JoinDiff::Rotation, ra, 0, rb, 0);
        if (!same_config(*a.src, a.v(), *b.src, b.v())) return differ(JoinDiff::VideoConfig, x.fourcc, 0, y.fourcc, 0);
        map[f][size_t(a.video)] = b.video;

        std::vector<bool> used(b.tracks.size(), false);
        used[size_t(b.video)] = true;
        u32 na = 0, nb = 0;
        for (const Track& t : a.tracks) na += t.is_audio();
        for (const Track& t : b.tracks) nb += t.is_audio();
        if (na != nb) return differ(JoinDiff::AudioCount, na, 0, nb, 0);
        for (size_t i = 0; i < a.tracks.size(); i++) {
            if (int(i) == a.video) continue;
            const Track& t = a.tracks[i];
            for (size_t j = 0; j < b.tracks.size(); j++) {
                const Track& u = b.tracks[j];
                if (used[j] || u.handler != t.handler) continue;
                if (t.is_audio()) {
                    const Codec &c = t.codec, &d = u.codec;
                    if (c.fourcc != d.fourcc) return differ(JoinDiff::AudioCodec, c.fourcc, 0, d.fourcc, 0);
                    if (c.channels != d.channels || c.rate != d.rate || c.bits != d.bits)
                        return differ(JoinDiff::AudioFormat, c.rate, c.channels, d.rate, d.channels);
                    if (!same_config(*a.src, t, *b.src, u)) return differ(JoinDiff::AudioConfig, c.fourcc, 0, d.fourcc, 0);
                } else if (t.codec.fourcc != u.codec.fourcc) {
                    continue;
                }
                map[f][i] = int(j);
                used[j] = true;
                break;
            }
            if (map[f][i] < 0) { p.warnings |= kWarnTrackDropped; p.dropped.push_back(t.handler); }
        }
        for (size_t j = 0; j < b.tracks.size(); j++)
            if (!used[j]) { p.warnings |= kWarnTrackDropped; p.dropped.push_back(b.tracks[j].handler); }
        if (!p.opt.strip) p.warnings |= kWarnJoinMeta;
    }
    return Err::Ok;
}

bool keep_when_stripping(u32 handler) {
    return handler == cc("vide") || handler == cc("soun") || handler == cc("clcp");
}


// Edición de video que contiene t (o la más cercana), en ticks.
struct VideoMap {
    i64 toff = 0, lo = 0, hi = 0;
};
VideoMap map_video(const Movie& m, i64 t) {
    const Track& v = m.v();
    VideoMap best;
    i64 dist = kTimeMax * 2;
    const i64 end = m.end_ticks();
    for (const Edit& e : v.edits) {
        if (e.media < 0) continue;
        const i64 es = rescale(e.start, v.timescale, m.timescale);
        const i64 ee = min_of(end, clamp_time(es + rescale(e.dur, v.timescale, m.timescale)));
        const i64 d = t < es ? es - t : t >= ee ? t - ee + 1 : 0;
        if (d < dist) { dist = d; best = {es - e.media, es, ee}; }
    }
    return best;
}

}  // namespace

static Err build_plan(const std::vector<Movie*>& movies, const std::vector<Segment>& segs, Options opt, Plan& p) {
    p = Plan();
    p.movies = movies;
    p.opt = opt;
    if (movies.empty() || segs.empty()) return Err::EmptyRange;
    for (const Segment& s : segs)
        if (s.src >= movies.size()) return Err::Internal;

    Builder b{p, movies, {}, {}};
    if (const Err e = match_tracks(movies, b.map, p); e != Err::Ok) return e;
    for (size_t i = 0; i < segs.size(); i++)
        if (const Err e = b.add_segment(segs[i], u32(i), i + 1 == segs.size()); e != Err::Ok) return e;
    p.blocks = u32(b.blocks.size());

    const u32 ots = b.vts(0);
    i64 at = 0;
    for (Block& k : b.blocks) {
        const u32 sts = b.vts(k.src);
        k.OB = at;
        k.OV = at + rescale(k.V - k.B, ots, sts);
        k.OE = at + rescale(k.E - k.B, ots, sts);
        k.OM = at + rescale(k.M - k.B, ots, sts);
        at = k.OM;
        if (at > kTimeMax / 4) return Err::TooLarge;
    }
    // Escala de película: múltiplo de la del video, para que las ediciones caigan
    // exactas en un fotograma. Solo se usa la original si la del video es enorme.
    const Movie& m0 = *movies[0];
    p.mts = ots >= 1000 ? ots : ots * ((1000 + ots - 1) / ots);
    if (ots > 200000) p.mts = max_of(m0.timescale, 1000u);

    for (size_t i = 0; i < m0.tracks.size(); i++) {
        const Track& t = m0.tracks[i];
        if (opt.strip && !keep_when_stripping(t.handler)) {
            // Los drones guardan la ruta GPS como subtítulos: se quitan, pero se avisa.
            if (is_text(t.handler)) { p.warnings |= kWarnTrackDropped; p.dropped.push_back(t.handler); }
            continue;
        }
        if (t.is_audio() || is_text(t.handler) || t.handler == cc("clcp")) b.check_outside(t);
        if (const Err e = int(i) == m0.video ? b.video_track() : b.other_track(u32(i)); e != Err::Ok) return e;
        if (t.drops_tables) p.warnings |= kWarnTables;
    }
    u64 samples = 0;
    for (const OutTrack& t : p.tracks) {
        p.movie_dur = max_of(p.movie_dur, t.movie_dur);
        p.data += t.bytes;
        samples += t.samples;
    }
    if (p.data > u64(kTimeMax)) return Err::TooLarge;
    p.estimate = p.data + samples * 9 + 2048;
    for (const Movie* m : movies) {
        if (m->inconsistent) p.warnings |= kWarnInconsistent;
        if (m->cut_short) p.warnings |= kWarnCutShort;
        if (m->top_meta_lost && !opt.strip) p.warnings |= kWarnTopMeta;
    }
    return Err::Ok;
}

Err make_plan(const std::vector<Movie*>& movies, const std::vector<Segment>& segs, Options opt, Plan& p) {
    for (Movie* m : movies) m->src->cap(m->index_bytes ? m->index_bytes : m->moov.size);
    const Err e = build_plan(movies, segs, opt, p);
    for (Movie* m : movies) m->src->uncap();
    return e;
}

Err can_join(Movie& a, Movie& b, JoinDiff& d) {
    std::vector<std::vector<int>> map;
    Plan p;
    const Err e = match_tracks({&a, &b}, map, p);
    d = p.diff;
    return e;
}

i64 preview_delay(const Movie& m, const Track& t) {
    // Se calcula en partes de tick: hay videos con escalas de 30 por segundo.
    const u32 parts = max_of(1u, 1000000 / m.v().timescale), ts = m.v().timescale * parts;
    const auto starts = [&](const Track& x) {  // cuándo se decodifica su primera muestra
        for (const Edit& e : x.edits)
            if (e.media >= 0) return rescale(e.start, ts, m.timescale) + rescale(x.first_dts - e.media, ts, x.timescale);
        return i64(0);
    };
    const i64 video = starts(m.v());
    i64 delay = -i64(m.v().min_cts) * parts;
    for (const Track& x : m.tracks)
        if (x.is_audio()) delay = max_of(delay, video - starts(x));
    delay = (delay > 0 ? delay + parts - 1 : delay) / parts;  // el video se mueve en ticks enteros
    if (&t == &m.v()) return delay;
    return rescale(delay * parts - video + starts(t), t.timescale, ts);
}

double FrameNav::mf_shift(const Movie& m, i64 t) {
    if (m.v().fragmented) return m.seconds(map_video(m, t).toff + m.v().first_dts - preview_delay(m, m.v()));
    if (m.v().edits.size() == 1) return m.seconds(map_video(m, t).toff);
    double empty = 0;
    for (const Edit& e : m.v().edits)
        if (e.media < 0 && rescale(e.start, m.v().timescale, m.timescale) < t) empty += double(e.dur) / m.timescale;
    return empty;
}

i64 FrameNav::frame_at(const Movie& m, i64 t) {
    const VideoMap v = map_video(m, t);
    Window w;
    if (w.load(m, t - v.toff) != Err::Ok) return t;
    return max_of(v.lo, w.at(t - v.toff) + v.toff);
}

i64 FrameNav::frame_end(const Movie& m, i64 t) {
    const VideoMap v = map_video(m, t);
    Window w;
    if (w.load(m, t - v.toff) != Err::Ok) return t;
    return min_of(m.end_ticks(), w.after(w.at(t - v.toff) + 1) + v.toff);
}

i64 FrameNav::step(const Movie& m, i64 t, int dir) {
    const i64 cur = frame_at(m, t);
    const i64 n = dir < 0 ? frame_at(m, cur - 1) : frame_end(m, cur);
    return n >= m.end_ticks() ? cur : max_of(n, m.begin_ticks());
}

i64 FrameNav::key(const Movie& m, i64 t, int dir) {
    const VideoMap v = map_video(m, t);
    const i64 at = t - v.toff;
    KeyHit k;
    bool found = false;
    if (dir <= 0) {
        if (find_key(m, dir ? at - 1 : at, false, k, found) != Err::Ok || !found) return m.begin_ticks();
        return max_of(v.lo, k.pts + v.toff);
    }
    Cursor c(*m.src, m.v());
    c.seek_dts(clamp_time(at - m.v().max_cts));
    Run r;
    while (c.next(r)) {
        if (!r.key) continue;
        i64 pts = r.pts();
        if (r.count > 1 && r.dur && pts <= at) {
            const i64 j = (at - pts) / r.dur + 1;
            if (j >= r.count) continue;
            pts += j * r.dur;
        }
        if (pts > at) return pts + v.toff < v.hi ? pts + v.toff : t;
    }
    return t;
}

static bool gather_keys(const Movie& m, std::vector<i64>& out, size_t max) {
    const Track& v = m.v();
    Cursor c(*m.src, v);
    Run r;
    while (c.next(r)) {
        if (!r.key) continue;
        if (!m.src->spend(v.edits.size() * 4)) return false;
        for (const Edit& e : v.edits) {
            if (e.media < 0) continue;
            const i64 es = rescale(e.start, v.timescale, m.timescale);
            const i64 t = r.pts() - e.media + es;
            const i64 ee = clamp_time(es + rescale(e.dur, v.timescale, m.timescale));
            if (t < es || t >= ee) continue;
            if (out.size() >= max) return false;
            out.push_back(t);
        }
    }
    return c.err() == Err::Ok;
}

bool collect_keys(const Movie& m, std::vector<i64>& out, size_t max) {
    out.clear();
    if (m.v().all_sync()) return false;
    m.src->cap(m.index_bytes ? m.index_bytes : m.moov.size);
    const bool ok = gather_keys(m, out, max);
    m.src->uncap();
    return ok;
}

}  // namespace lc
