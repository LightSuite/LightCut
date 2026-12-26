#include "mp4_writer.h"

namespace lc {

namespace {

struct OutRun {
    u32 count = 0, dur = 0;
    i32 cts = 0;
    u32 size = 0, desc = 1;
    u64 off = 0;
    u32 src = 0, track = 0, index = 0;
    u8 key = 0;
    u32 piece = 0, block = 0;
    i64 dts = 0;  // en la pista de salida
    bool new_chunk = false;
};

// Recorre las muestras de salida de una pista, ya con tiempos definitivos.
class TrackIter {
public:
    void bind(const Plan& p, const OutTrack& t) {
        p_ = &p;
        t_ = &t;
        ts_ = p.scale(t);
        dts_ = 0;
        piece_ = 0;
        open_ = false;
        err_ = Err::Ok;
    }
    Err err() const { return err_; }
    // Bloque de la próxima muestra, o -1 si no quedan.
    i64 block() const { return piece_ < t_->pieces.size() ? i64(t_->pieces[piece_].block) : -1; }

    bool next(OutRun& o) {
        if (err_ != Err::Ok || piece_ >= t_->pieces.size()) return false;
        const Piece& q = t_->pieces[piece_];
        const Movie& m = *p_->movies[q.src];
        const Track& s = m.tracks[q.track];
        if (!open_) {
            cur_.bind(*m.src, s);
            if (!cur_.seek(q.a)) { err_ = cur_.err() != Err::Ok ? cur_.err() : Err::Corrupt; return false; }
            open_ = true;
        }
        const u32 left = q.b - cur_.state().i;
        const bool scaled = s.timescale != ts_;
        Run r;
        if (!cur_.next(r, scaled || left == 1 ? 1 : left - 1)) {
            err_ = cur_.err() != Err::Ok ? cur_.err() : Err::Corrupt;
            return false;
        }
        o.count = r.count;
        o.size = r.size;
        o.desc = r.desc;
        o.off = r.off + (p_->bases.empty() ? 0 : p_->bases[q.src]);
        o.src = q.src;
        o.track = q.track;
        o.index = r.index;
        o.key = r.key;
        o.piece = u32(piece_);
        o.block = q.block;
        o.new_chunk = r.new_chunk;
        const i64 cts = rescale(r.cts, ts_, s.timescale) + q.cts_add;
        if (cts != i32(cts)) { err_ = Err::TooLarge; return false; }
        o.cts = i32(cts);
        if (left == 1) o.dur = q.last_dur;
        else if (scaled) o.dur = u32(rescale(r.dts + r.dur - q.dts_a, ts_, s.timescale) - rescale(r.dts - q.dts_a, ts_, s.timescale));
        else o.dur = r.dur;
        o.dts = dts_;
        dts_ += i64(o.dur) * o.count;
        if (r.count == left) { piece_++; open_ = false; }
        return true;
    }

private:
    const Plan* p_ = nullptr;
    const OutTrack* t_ = nullptr;
    u32 ts_ = 1;
    i64 dts_ = 0;
    size_t piece_ = 0;
    bool open_ = false;
    Cursor cur_;
    Err err_ = Err::Ok;
};

// Orden de los datos en la salida: bloque a bloque, y dentro de cada uno el mismo orden
// que tenían en el origen. Así la copia es casi una lectura continua. El sonido recodificado
// viene de otro archivo: cada trozo entra cuando le toca por tiempo.
class Merger {
public:
    explicit Merger(const Plan& p, Progress* progress = nullptr) : p_(p), progress_(progress), it_(p.tracks.size()), run_(p.tracks.size()), have_(p.tracks.size(), 0), blk_(p.tracks.size(), -1) {
        for (size_t i = 0; i < it_.size(); i++) {
            it_[i].bind(p, p.tracks[i]);
            if (p.tracks[i].rate) timed_.resize(it_.size());
        }
    }
    bool next(u32& track, OutRun& r) {
        if (!p_.movies[0]->src->spend(1 + it_.size() / 8)) { err_ = Err::TooLarge; return false; }
        if (progress_ && !(++steps_ & 0xFFFF) && !progress_->step(0, p_.data)) { err_ = Err::Cancelled; return false; }
        for (;;) {
            size_t best = it_.size(), fresh = best;
            bool pending = false;
            for (size_t i = 0; i < it_.size(); i++) {
                if (!have_[i]) {
                    blk_[i] = it_[i].block();
                    if (blk_[i] < 0) continue;
                    if (!it_[i].next(run_[i])) { err_ = it_[i].err(); return false; }
                    have_[i] = 1;
                    if (!timed_.empty() && (run_[i].new_chunk || !p_.tracks[i].rate)) shown(i, run_[i].dts);
                }
                if (p_.tracks[i].rate) {
                    if (fresh == it_.size() || timed_[i].at < timed_[fresh].at) fresh = i;
                    continue;
                }
                pending = true;
                if (blk_[i] == block_ && (best == it_.size() || run_[i].off < run_[best].off)) best = i;
            }
            if (pending && best == it_.size()) { block_++; continue; }
            if (fresh != it_.size() && (!pending || timed_[fresh].at <= timed_[best].at)) best = fresh;
            if (best == it_.size()) return false;
            have_[best] = 0;
            track = u32(best);
            r = run_[best];
            return true;
        }
    }
    Err err() const { return err_; }
private:
    // Segundo en que se presenta el momento dts de la pista i; llegan en orden.
    void shown(size_t i, i64 dts) {
        const OutTrack& t = p_.tracks[i];
        Timed& x = timed_[i];
        for (; x.next < t.edits.size(); x.next++) {
            const OutEdit& e = t.edits[x.next];
            if (e.media >= 0) {
                if (x.any && e.media > dts) break;
                x.media = e.media;
                x.start = x.total;
                x.any = true;
            }
            x.total += e.dur;
        }
        x.at = double(x.start) / p_.mts + double(dts - x.media) / p_.scale(t);
    }
    struct Timed {
        size_t next = 0;
        i64 media = 0, start = 0, total = 0;
        double at = 0;
        bool any = false;
    };
    const Plan& p_;
    Progress* progress_;
    std::vector<Timed> timed_;  // vacío si todo se copia
    u32 steps_ = 0;
    std::vector<TrackIter> it_;
    std::vector<OutRun> run_;
    std::vector<u8> have_;
    std::vector<i64> blk_;
    i64 block_ = 0;
    Err err_ = Err::Ok;
};

// Agrupa las muestras en trozos de salida.
class ChunkIter {
public:
    ChunkIter(const Plan& p, Progress* progress) : m_(p, progress), n_(p.tracks.size()), in_place_(p.in_place) { have_ = m_.next(track_, run_); }
    // Trozo: pista, muestras, descripción y desplazamiento relativo al inicio de los datos.
    bool next(u32& track, u32& count, u32& desc, u64& off) {
        if (!have_) return false;
        track = track_;
        desc = run_.desc;
        off = in_place_ ? run_.off : pos_;
        u64 bytes = 0, samples = 0;
        do {
            samples += run_.count;
            bytes += u64(run_.count) * run_.size;
            have_ = m_.next(track_, run_);
        } while (have_ && track_ == track && run_.desc == desc && (!in_place_ || run_.off == off + bytes) && samples + run_.count <= 0x7FFFFFFF &&
                 (n_ == 1 ? bytes < (1u << 20) : !run_.new_chunk || bytes < (1u << 20)));
        count = u32(samples);
        pos_ += bytes;
        return true;
    }
    Err err() const { return m_.err(); }
private:
    Merger m_;
    size_t n_;
    bool in_place_;
    u32 track_ = 0;
    OutRun run_;
    bool have_ = false;
    u64 pos_ = 0;
};

// Emite bytes al Sink, o solo los cuenta. Los tamaños y cantidades que se conocen al
// final se anotan en la primera pasada y se usan en la segunda.
class Emitter {
public:
    void start(Sink* out) { out_ = out; pos_ = 0; k_ = 0; p_ = end_ = base_ = nullptr; }
    u64 pos() const { return pos_ + u64(p_ - base_); }
    Err err() const { return err_; }
    void fail(Err e) { if (err_ == Err::Ok) err_ = e; }
    bool counting() const { return !out_; }

    void bytes(const void* d, size_t n) {
        if (!out_) { pos_ += n; return; }
        const u8* s = static_cast<const u8*>(d);
        while (n && err_ == Err::Ok) {
            if (p_ == end_ && !refill()) return;
            const size_t k = min_of<size_t>(n, size_t(end_ - p_));
            memcpy(p_, s, k);
            p_ += k; s += k; n -= k;
        }
    }
    void u8v(u8 v) { if (!out_) pos_++; else bytes(&v, 1); }
    void u32v(u32 v) {
        if (!out_) { pos_ += 4; return; }
        if (end_ - p_ >= 4) { wr32(p_, v); p_ += 4; return; }
        u8 b[4];
        wr32(b, v);
        bytes(b, 4);
    }
    void u64v(u64 v) { u32v(u32(v >> 32)); u32v(u32(v)); }

    size_t defer() {
        const size_t h = k_++;
        if (!out_) { if (late_.size() <= h) late_.resize(h + 1); u32v(0); }
        else if (h < late_.size()) u32v(late_[h]);
        else fail(Err::Internal);
        return h;
    }
    void resolve(size_t h, u64 v) {
        if (v > 0xFFFFFFFFull) { fail(Err::TooLarge); return; }
        if (!out_) late_[h] = u32(v);
        else if (h >= late_.size() || late_[h] != u32(v)) fail(Err::Internal);
    }
    struct Open { size_t h; u64 at; };
    Open begin(u32 type) {
        Open o;
        o.at = pos();
        o.h = defer();
        u32v(type);
        return o;
    }
    void end(Open o) { resolve(o.h, pos() - o.at); }

    void copy(Source& s, u64 off, u64 n) {
        if (!out_) { pos_ += n; return; }
        while (n && err_ == Err::Ok) {
            if (p_ == end_ && !refill()) return;
            const size_t k = size_t(min_of<u64>(n, u64(end_ - p_)));
            if (!s.read(off, p_, k)) { fail(Err::Read); return; }
            p_ += k; off += k; n -= k;
        }
    }
    // Entrega el búfer en curso para escribir directamente en él.
    bool room(u8*& p, size_t& cap) {
        if (p_ == end_ && !refill()) return false;
        p = p_;
        cap = size_t(end_ - p_);
        return true;
    }
    void advance(size_t n) { p_ += n; }
    void flush() {
        if (!out_ || !base_) return;
        const size_t n = size_t(p_ - base_);
        if (err_ == Err::Ok && !out_->commit(n)) fail(Err::Write);
        pos_ += n;
        p_ = end_ = base_ = nullptr;
    }

private:
    bool refill() {
        flush();
        size_t cap = 0;
        if (err_ != Err::Ok) return false;
        if (!out_->reserve(p_, cap) || !cap) { p_ = end_ = base_ = nullptr; fail(Err::Write); return false; }
        base_ = p_;
        end_ = p_ + cap;
        return true;
    }
    Sink* out_ = nullptr;
    u64 pos_ = 0;
    u8 *p_ = nullptr, *end_ = nullptr, *base_ = nullptr;
    size_t k_ = 0;
    std::vector<u32> late_;
    Err err_ = Err::Ok;
};

class MovieWriter {
public:
    MovieWriter(const Plan& p, Emitter& w, Progress* progress) : p_(p), w_(w), progress_(progress), m0_(*p.movies[0]), s0_(*p.movies[0]->src) {}

    void header(bool co64, u64 data_base) {
        co64_ = co64;
        base_ = data_base;
        if (m0_.ftyp.size) w_.copy(s0_, m0_.ftyp.off, m0_.ftyp.size);
        moov();
        if (!p_.opt.strip)
            for (const Box& b : m0_.top_uuid) w_.copy(s0_, b.off, b.size);
        if (p_.data + 8 > 0xFFFFFFFFull) { w_.u32v(1); w_.u32v(cc("mdat")); w_.u64v(p_.data + 16); }
        else { w_.u32v(u32(p_.data + 8)); w_.u32v(cc("mdat")); }
    }

private:
    // Cabecera de duración: v0 si cabe, v1 si no.
    void timed(const Box& b, u32 type, u32 ts, i64 dur, bool track) {
        u8 h[128] = {};
        const u32 fixed = track ? 84 : type == cc("mvhd") ? 100 : 24;
        if (!s0_.read(b.body(), h, size_t(min_of<u64>(b.len(), sizeof h)))) { w_.fail(Err::Read); return; }
        const bool v1 = h[0] == 1;
        const u32 tail = v1 ? (track ? 36 : 32) : (track ? 24 : 20);
        u64 made = v1 ? rd64(h + 4) : rd32(h + 4), changed = v1 ? rd64(h + 12) : rd32(h + 8);
        if (p_.opt.strip) made = changed = 0;
        const bool wide = u64(dur) >= 0xFFFFFFFFull || made > 0xFFFFFFFFull || changed > 0xFFFFFFFFull;
        const Emitter::Open o = w_.begin(type);
        w_.u32v((rd32(h) & 0xFFFFFF) | (wide ? 1u << 24 : 0));
        if (wide) { w_.u64v(made); w_.u64v(changed); } else { w_.u32v(u32(made)); w_.u32v(u32(changed)); }
        if (track) { w_.u32v(rd32(h + (v1 ? 20 : 12))); w_.u32v(0); }
        else w_.u32v(ts);
        if (wide) w_.u64v(u64(dur)); else w_.u32v(u32(dur));
        const u32 rest = fixed - (track ? 24 : 20);
        if (type == cc("mvhd")) memset(h + tail + 52, 0, 24);  // vista previa y selección de QuickTime
        w_.bytes(h + tail, rest);
        w_.end(o);
    }

    void moov() {
        const Emitter::Open o = w_.begin(cc("moov"));
        BoxIter it(s0_, m0_.moov.body(), m0_.moov.end());
        Box b;
        while (it.next(b)) {
            if (b.type == cc("mvhd")) { if (b.off == m0_.mvhd.off) timed(b, b.type, p_.mts, p_.movie_dur, false); }
            else if (b.type == cc("trak")) {
                for (size_t i = 0; i < p_.tracks.size(); i++)
                    if (m0_.tracks[p_.tracks[i].tmpl].trak.off == b.off) trak(u32(i));
            } else if (b.type == cc("mvex") || b.type == cc("free") || b.type == cc("skip")) {
            } else if (!p_.opt.strip) w_.copy(s0_, b.off, b.size);
        }
        w_.end(o);
    }

    void trak(u32 ti) {
        const OutTrack& t = p_.tracks[ti];
        const Track& s = m0_.tracks[t.tmpl];
        const Emitter::Open o = w_.begin(cc("trak"));
        BoxIter it(s0_, s.trak.body(), s.trak.end());
        Box b;
        bool head = false, body = false;
        while (it.next(b)) {
            switch (b.type) {
            case cc("tkhd"): if (!head) { timed(b, b.type, 0, t.movie_dur, true); if (!t.edits.empty()) edts(t); head = true; } break;
            case cc("edts"): case cc("free"): case cc("skip"): break;
            case cc("tref"): tref(b); break;
            case cc("mdia"): if (!body) mdia(b, ti); body = true; break;
            case cc("tapt"): case cc("clip"): case cc("matt"): case cc("load"): w_.copy(s0_, b.off, b.size); break;
            default: if (!p_.opt.strip) w_.copy(s0_, b.off, b.size); break;
            }
        }
        w_.end(o);
    }

    void edts(const OutTrack& t) {
        bool wide = false;
        for (const OutEdit& e : t.edits) wide |= e.dur > 0xFFFFFFFFll || e.media > 0x7FFFFFFF;
        const Emitter::Open o = w_.begin(cc("edts")), l = w_.begin(cc("elst"));
        w_.u32v(wide ? 1u << 24 : 0);
        w_.u32v(u32(t.edits.size()));
        for (const OutEdit& e : t.edits) {
            if (wide) { w_.u64v(u64(e.dur)); w_.u64v(u64(e.media)); }
            else { w_.u32v(u32(e.dur)); w_.u32v(u32(i32(e.media))); }
            w_.u32v(0x10000);
        }
        w_.end(l);
        w_.end(o);
    }

    bool track_kept(u32 id) const {
        for (const OutTrack& t : p_.tracks)
            if (m0_.tracks[t.tmpl].id == id) return true;
        return false;
    }

    // Referencias entre pistas: solo hacia las que siguen existiendo.
    void tref(const Box& b) {
        std::vector<u32> ids;
        bool open = false;
        Emitter::Open o{};
        BoxIter it(s0_, b.body(), b.end());
        Box r;
        while (it.next(r)) {
            ids.clear();
            for (u64 i = 0; i + 4 <= r.len() && i < 4 * 1024; i += 4) {
                u8 v[4];
                if (!s0_.spend(100)) { w_.fail(Err::TooLarge); return; }
                if (!s0_.read(r.body() + i, v, 4)) { w_.fail(Err::Read); return; }
                if (track_kept(rd32(v))) ids.push_back(rd32(v));
            }
            if (ids.empty()) continue;
            if (!open) { o = w_.begin(cc("tref")); open = true; }
            const Emitter::Open x = w_.begin(r.type);
            for (const u32 id : ids) w_.u32v(id);
            w_.end(x);
        }
        if (open) w_.end(o);
    }

    static bool private_box(u32 t) { return t == cc("udta") || t == cc("meta") || t == cc("uuid"); }

    void hdlr(const Box& b) {  // sin el nombre, que suele delatar la cámara
        u8 h[24] = {};
        if (!s0_.read(b.body(), h, size_t(min_of<u64>(b.len(), 24)))) { w_.fail(Err::Read); return; }
        const Emitter::Open x = w_.begin(cc("hdlr"));
        w_.bytes(h, 24);
        w_.u8v(0);
        w_.end(x);
    }

    void mdia(const Box& m, u32 ti) {
        const OutTrack& t = p_.tracks[ti];
        const Track& s = m0_.tracks[t.tmpl];
        const Emitter::Open o = w_.begin(cc("mdia"));
        BoxIter it(s0_, m.body(), m.end());
        Box b;
        while (it.next(b)) {
            if (b.type == cc("mdhd")) timed(b, b.type, p_.scale(t), t.media_dur, false);
            else if (b.type == cc("hdlr") && p_.opt.strip) hdlr(b);
            else if (b.type == cc("minf")) {
                const Emitter::Open x = w_.begin(cc("minf"));
                BoxIter mi(s0_, b.body(), b.end());
                Box c;
                while (mi.next(c)) {
                    if (c.type == cc("stbl")) { if (c.off == s.stbl.off) stbl(ti); }
                    else if (p_.opt.strip && c.type == cc("hdlr")) hdlr(c);
                    else if (p_.opt.strip && private_box(c.type)) continue;
                    else w_.copy(s0_, c.off, c.size);
                }
                w_.end(x);
            } else if (b.type == cc("free") || b.type == cc("skip") || (p_.opt.strip && private_box(b.type))) {
            } else w_.copy(s0_, b.off, b.size);
        }
        w_.end(o);
    }

    template <class F> void runs(u32 type, u32 version, const OutTrack& t, F value) {
        const Emitter::Open o = w_.begin(type);
        w_.u32v(version << 24);
        const size_t n = w_.defer();
        TrackIter it;
        it.bind(p_, t);
        OutRun r;
        u32 entries = 0, val = 0;
        u64 count = 0;
        while (it.next(r)) {
            const u32 v = value(r);
            if (count && v == val) { count += r.count; continue; }
            if (count) { w_.u32v(u32(count)); w_.u32v(val); entries++; }
            val = v;
            count = r.count;
        }
        if (count) { w_.u32v(u32(count)); w_.u32v(val); entries++; }
        w_.fail(it.err());
        w_.resolve(n, entries);
        w_.end(o);
    }

    void sync(u32 type, u8 key, const OutTrack& t) {
        const Emitter::Open o = w_.begin(type);
        w_.u32v(0);
        const size_t n = w_.defer();
        TrackIter it;
        it.bind(p_, t);
        OutRun r;
        u32 at = 1, entries = 0;
        while (it.next(r)) {
            if (r.key == key) {
                if (!s0_.spend(r.count)) { w_.fail(Err::TooLarge); return; }
                for (u32 i = 0; i < r.count; i++, entries++) w_.u32v(at + i);
            }
            at += r.count;
        }
        w_.fail(it.err());
        w_.resolve(n, entries);
        w_.end(o);
    }

    bool only_first(const OutTrack& t) const {
        for (const Piece& q : t.pieces)
            if (q.src) return false;
        return true;
    }

    void stsd(const Box& b, bool video, const std::vector<u8>& entry) {
        if (!entry.empty()) {
            const Emitter::Open o = w_.begin(cc("stsd"));
            w_.u32v(0);
            w_.u32v(1);
            w_.bytes(entry.data(), entry.size());
            w_.end(o);
            return;
        }
        u64 at = b.off;
        if (p_.opt.strip && video) {  // el nombre del codificador también delata la cámara
            static const u8 blank[32] = {};
            BoxIter it(s0_, b.body() + 8, b.end());
            Box e;
            while (it.next(e)) {
                if (e.len() < 78) continue;
                w_.copy(s0_, at, e.body() + 42 - at);
                w_.bytes(blank, sizeof blank);
                at = e.body() + 74;
            }
        }
        w_.copy(s0_, at, b.end() - at);
    }

    void stbl(u32 ti) {
        const OutTrack& t = p_.tracks[ti];
        const Track& s = m0_.tracks[t.tmpl];
        const Emitter::Open o = w_.begin(cc("stbl"));
        BoxIter it(s0_, s.stbl.body(), s.stbl.end());
        Box b;
        while (it.next(b))
            if (b.type == cc("stsd")) { stsd(b, s.is_video(), t.entry); break; }

        runs(cc("stts"), 0, t, [](const OutRun& r) { return r.dur; });
        if (t.ctts) runs(cc("ctts"), t.ctts_v1 ? 1 : 0, t, [](const OutRun& r) { return u32(r.cts); });
        bool stss = false, stps = false;
        for (const Piece& q : t.pieces) {
            const Track& x = p_.movies[q.src]->tracks[q.track];
            stss |= !x.all_sync();
            stps |= x.has_stps;
        }
        if (stss) sync(cc("stss"), 1, t);
        if (stps) sync(cc("stps"), 2, t);
        if (only_first(t)) {
            if (s.sdtp) sdtp(t, s);
            for (const GroupTable& g : s.groups) sbgp(t, g);
            BoxIter sg(s0_, s.stbl.body(), s.stbl.end());
            while (sg.next(b))
                if (b.type == cc("sgpd")) w_.copy(s0_, b.off, b.size);
        }
        stsz(t);
        chunks(ti, cc("stsc"));
        chunks(ti, co64_ ? cc("co64") : cc("stco"));
        w_.end(o);
    }

    void sdtp(const OutTrack& t, const Track& s) {
        const Emitter::Open o = w_.begin(cc("sdtp"));
        w_.u32v(0);
        for (const Piece& q : t.pieces) w_.copy(s0_, s.sdtp + q.a, q.b - q.a);
        w_.end(o);
    }

    void sbgp(const OutTrack& t, const GroupTable& g) {
        const Emitter::Open o = w_.begin(cc("sbgp"));
        w_.u32v(g.has_param ? 1u << 24 : 0);
        w_.u32v(g.type);
        if (g.has_param) w_.u32v(g.param);
        const size_t n = w_.defer();
        u32 entries = 0, val = 0;
        u64 count = 0;
        const auto put = [&](u64 c, u32 v) {
            if (!c) return;
            if (count && v == val) { count += c; return; }
            if (count) { w_.u32v(u32(count)); w_.u32v(val); entries++; }
            count = c;
            val = v;
        };
        TableWindow win;
        win.bind(&s0_, g.t, 8);
        for (const Piece& q : t.pieces) {
            u64 at = 0, done = q.a;
            for (u32 i = 0; i < g.t.n && done < q.b; i++) {
                if (!s0_.spend(1)) { w_.fail(Err::TooLarge); return; }
                const u8* e = win.at(i);
                if (!e) { w_.fail(Err::Read); return; }
                const u64 to = at + rd32(e);
                const u64 hi = min_of<u64>(to, q.b);
                if (hi > done) { put(hi - done, rd32(e + 4)); done = hi; }
                at = to;
            }
            put(q.b - done, 0);
        }
        if (count) { w_.u32v(u32(count)); w_.u32v(val); entries++; }
        w_.resolve(n, entries);
        w_.end(o);
    }

    void stsz(const OutTrack& t) {
        u32 fixed = p_.movies[t.pieces[0].src]->tracks[t.pieces[0].track].same_size();
        for (const Piece& q : t.pieces)
            if (p_.movies[q.src]->tracks[q.track].same_size() != fixed) fixed = 0;
        const Emitter::Open o = w_.begin(cc("stsz"));
        w_.u32v(0);
        w_.u32v(fixed);
        w_.u32v(u32(t.samples));
        if (!fixed) {
            TrackIter it;
            it.bind(p_, t);
            OutRun r;
            while (it.next(r)) {
                if (!s0_.spend(r.count)) { w_.fail(Err::TooLarge); return; }
                for (u32 i = 0; i < r.count; i++) w_.u32v(r.size);
            }
            w_.fail(it.err());
        }
        w_.end(o);
    }

    struct Tally {
        u32 chunks = 0, entries = 0, count = 0, desc = 0;
        std::vector<u8> stsc, stco;
    };

    // Un solo recorrido basta para saber cuánto ocuparán las tablas de todas las pistas.
    void count_chunks() {
        tally_.resize(p_.tracks.size());
        ChunkIter it(p_, progress_);
        u32 track, count, desc;
        u64 off;
        while (it.next(track, count, desc, off)) {
            Tally& t = tally_[track];
            if (!t.chunks++ || count != t.count || desc != t.desc) t.entries++;
            t.count = count;
            t.desc = desc;
        }
        w_.fail(it.err());
    }

    static void push(std::vector<u8>& v, u32 x) {
        u8 b[4];
        wr32(b, x);
        v.insert(v.end(), b, b + 4);
    }

    // Arma en memoria las tablas de ti y de las pistas siguientes que quepan: con muchas
    // pistas evita recorrer todo dos veces por cada una. Lo que no cabe se escribe al vuelo.
    void gather(u32 ti) {
        for (u32 i = first_; i < last_; i++) tally_[i] = Tally{tally_[i].chunks, tally_[i].entries, 0, 0, {}, {}};
        first_ = last_ = ti;
        u64 room = 16u << 20;
        for (; last_ < tally_.size(); last_++) {
            Tally& t = tally_[last_];
            const u64 a = u64(t.entries) * 12, b = u64(t.chunks) * (co64_ ? 8 : 4);
            if (a + b > room) break;
            room -= a + b;
            t.stsc.reserve(size_t(a));
            t.stco.reserve(size_t(b));
            t.count = t.desc = 0;
        }
        if (first_ == last_) return;
        ChunkIter it(p_, progress_);
        std::vector<u32> chunk(tally_.size(), 0);
        u32 track, count, desc;
        u64 off;
        while (it.next(track, count, desc, off)) {
            if (track < first_ || track >= last_) continue;
            Tally& t = tally_[track];
            if (!chunk[track]++ || count != t.count || desc != t.desc) {
                push(t.stsc, chunk[track]);
                push(t.stsc, count);
                push(t.stsc, desc);
            }
            t.count = count;
            t.desc = desc;
            if (co64_) push(t.stco, u32((base_ + off) >> 32));
            push(t.stco, u32(base_ + off));
        }
        w_.fail(it.err());
    }

    void chunks(u32 ti, u32 type) {
        const Emitter::Open o = w_.begin(type);
        w_.u32v(0);
        const size_t n = w_.defer();
        if (tally_.empty()) count_chunks();
        const bool map = type == cc("stsc");
        const u32 k = map ? tally_[ti].entries : tally_[ti].chunks;
        if (!w_.counting() && (ti < first_ || ti >= last_)) gather(ti);
        if (w_.counting() || (ti >= first_ && ti < last_)) {
            const std::vector<u8>& v = map ? tally_[ti].stsc : tally_[ti].stco;
            w_.bytes(v.data(), w_.counting() ? size_t(k) * (map ? 12 : co64_ ? 8 : 4) : v.size());
            w_.resolve(n, k);
            w_.end(o);
            return;
        }
        ChunkIter it(p_, progress_);
        u32 track, count, desc, chunk = 0, entries = 0, pc = 0, pd = 0;
        u64 off;
        while (it.next(track, count, desc, off)) {
            if (track != ti) continue;
            chunk++;
            if (type == cc("stsc")) {
                if (chunk > 1 && count == pc && desc == pd) continue;
                w_.u32v(chunk);
                w_.u32v(count);
                w_.u32v(desc);
                pc = count;
                pd = desc;
                entries++;
            } else {
                if (type == cc("co64")) w_.u64v(base_ + off);
                else w_.u32v(u32(base_ + off));
                entries++;
            }
        }
        w_.fail(it.err());
        w_.resolve(n, entries);
        w_.end(o);
    }

    const Plan& p_;
    Emitter& w_;
    Progress* progress_;
    const Movie& m0_;
    Source& s0_;
    std::vector<Tally> tally_;
    u32 first_ = 0, last_ = 0;  // pistas con sus tablas en memoria
    bool co64_ = false;
    u64 base_ = 0;
};

// Escribe (o mide) todo lo que va antes de los datos. Las tablas de trozos recorren todas las
// pistas por cada pista, así que el tope de trabajo crece con la cantidad de pistas.
Err write_header(const Plan& p, Emitter& w, bool co64, u64 data_base, Progress* progress) {
    u64 index = 0;  // de todos: mezclar cuesta según las muestras de todos los archivos
    for (Movie* m : p.movies) index += m->index_bytes ? m->index_bytes : m->moov.size;
    for (Movie* m : p.movies) m->src->cap(index, 1 + 2 * p.tracks.size());
    MovieWriter(p, w, progress).header(co64, data_base);
    for (Movie* m : p.movies) m->src->uncap();
    return w.err();
}

Err measure_into(const Plan& p, Emitter& w, WriteResult& r, bool& co64, Progress* progress) {
    if (p.tracks.empty()) return Err::EmptyRange;
    co64 = p.in_place || p.data > 0xF0000000ull;  // en su sitio, una muestra dañada puede apuntar a cualquier parte
    for (int k = 0; k < 2; k++) {
        w.start(nullptr);
        if (const Err e = write_header(p, w, co64, 0, progress); e != Err::Ok) return e;
        r.data_off = w.pos();
        r.total = r.data_off + p.data;
        if (co64 || r.total <= 0xFFFFFFFFull) break;
        co64 = true;
    }
    return Err::Ok;
}

}  // namespace

Err measure(const Plan& p, WriteResult& r, Progress* progress) {
    Emitter w;
    bool co64;
    return measure_into(p, w, r, co64, progress);
}

static Err header_in_memory(const Plan& p, u64 index, std::vector<u8>& head) {
    struct Buffer final : Sink {
        u8* p;
        size_t n;
        bool reserve(u8*& q, size_t& cap) override { q = p; cap = n; return n > 0; }
        bool commit(size_t k) override { p += k; n -= k; return true; }
    } out;
    Emitter w;
    bool co64;
    WriteResult r;
    if (const Err e = measure_into(p, w, r, co64, nullptr); e != Err::Ok) return e;
    if (r.data_off > index * 4 + (16u << 20)) return Err::TooLarge;  // pocas entradas que declaran millones de muestras
    head.resize(size_t(r.data_off));
    out.p = head.data();
    out.n = head.size();
    w.start(&out);
    if (const Err e = write_header(p, w, co64, r.data_off, nullptr); e != Err::Ok) return e;
    w.flush();
    return w.err() != Err::Ok ? w.err() : w.pos() == r.data_off ? Err::Ok : Err::Internal;
}

Err joined_header(Plan& p, std::vector<u8>& head) {
    u64 index = 0;
    p.data = 0;
    p.bases.clear();
    for (const Movie* m : p.movies) {
        p.bases.push_back(p.data);
        p.data += m->src->size;
        index += m->index_bytes ? m->index_bytes : m->moov.size;
    }
    p.opt.strip = p.in_place = true;
    return header_in_memory(p, index, head);
}

Err preview_header(Movie& m, std::vector<u8>& head) {
    Plan p;
    p.movies = {&m};
    p.opt.strip = p.in_place = true;
    p.mts = m.timescale;
    p.data = m.src->size;
    for (size_t i = 0; i < m.tracks.size(); i++) {
        const Track& s = m.tracks[i];
        if (int(i) != m.video && !s.is_audio()) continue;
        Run r;
        OutTrack t;
        t.tmpl = u32(i);
        const i64 delay = preview_delay(m, s);
        Piece q;
        q.track = u32(i);
        if (s.is_audio() && delay && s.count > 1) {  // el sonido espera alargando su primera muestra
            if (!sample_at(*m.src, s, 0, r)) return Err::Corrupt;
            if (delay > 0xFFFFFFFFll - i64(r.dur)) return Err::TooLarge;
            q.b = 1;
            q.last_dur = u32(r.dur + delay);
            t.pieces.push_back(q);
            q.a = 1;
        }
        if (!sample_at(*m.src, s, s.count - 1, r)) return Err::Corrupt;
        q.b = s.count;
        q.last_dur = r.dur;
        if (s.is_video()) q.cts_add = delay;
        t.pieces.push_back(q);
        t.samples = s.count;
        t.ctts = s.is_video();
        t.media_dur = max_of(s.duration, s.end_pts) - s.first_dts + delay;  // hasta aquí deja moverse Windows
        t.movie_dur = rescale(t.media_dur, p.mts, s.timescale);
        p.movie_dur = max_of(p.movie_dur, t.movie_dur);
        p.tracks.push_back(static_cast<OutTrack&&>(t));
    }
    return header_in_memory(p, m.index_bytes, head);
}

Err write_movie(const Plan& p, Sink& out, Progress* progress, WriteResult& r) {
    Emitter w;
    bool co64;
    if (const Err e = measure_into(p, w, r, co64, progress); e != Err::Ok) return e;
    w.start(&out);
    if (const Err e = write_header(p, w, co64, r.data_off, progress); e != Err::Ok) return e;
    if (w.pos() != r.data_off) return Err::Internal;

    Merger m(p);
    u32 track;
    OutRun run;
    bool have = m.next(track, run);
    u64 done = 0;
    while (have) {
        // Unir muestras contiguas en el origen en una sola lectura.
        const u32 src = run.src, block = run.block;
        u64 off = run.off, end = run.off;
        do {
            end += u64(run.count) * run.size;
            have = m.next(track, run);
        } while (have && run.src == src && run.block == block && run.off == end);
        Source& s = *p.movies[src]->src;
        if (end > s.size) return Err::DataMissing;
        while (off < end) {
            u8* b;
            size_t cap;
            if (!w.room(b, cap)) return w.err();
            const size_t n = size_t(min_of<u64>(cap, end - off));
            if (!s.read(off, b, n)) return Err::Read;
            for (const Patch& x : p.patches)
                if (x.src == src && x.block == block && x.off >= off && x.off < off + n) b[x.off - off] = x.value;
            w.advance(n);
            off += n;
            done += n;
            if (progress && !progress->step(done, p.data)) return Err::Cancelled;
        }
    }
    if (m.err() != Err::Ok) return m.err();
    w.flush();
    if (w.err() != Err::Ok) return w.err();
    return done == p.data && w.pos() == r.total ? Err::Ok : Err::Internal;
}

Err validate_output(const Plan& p, Source& out, int* where) {
    const auto reject = [&](int line) { if (where) *where = line; return Err::Validate; };
    Movie m;
    if (open_movie(out, m) != Err::Ok) return reject(__LINE__);
    if (m.tracks.size() != p.tracks.size() || m.inconsistent) return reject(__LINE__);
    WriteResult r;
    if (measure(p, r) != Err::Ok || r.total != out.size) return reject(__LINE__);
    for (size_t i = 0; i < m.tracks.size(); i++) {
        const OutTrack& t = p.tracks[i];
        const Track& o = m.tracks[i];
        if (o.count != t.samples || o.bytes != t.bytes || o.duration != t.media_dur || o.data_missing) return reject(__LINE__);
        TrackIter a;
        a.bind(p, t);
        Cursor c(out, o);
        OutRun x;
        Run y;
        u32 piece = 0xFFFFFFFFu;
        while (a.next(x)) {
            for (u32 left = x.count, k = 0; left;) {
                if (!c.next(y, left) || y.size != x.size || y.dur != x.dur || y.cts != x.cts || y.desc != x.desc || y.key != x.key)
                    return reject(__LINE__);
                if (y.off < r.data_off || y.off > out.size || u64(y.size) * y.count > out.size - y.off) return reject(__LINE__);
                // Comparar datos al comenzar cada tramo: detecta cualquier desplazamiento errado.
                if (x.piece != piece) {
                    piece = x.piece;
                    u8 p1[64], p2[64];
                    const u64 off = x.off + u64(k) * x.size;
                    const size_t n = min_of<size_t>(x.size, sizeof p1);
                    if (!out.read(y.off, p1, n) || !p.movies[x.src]->src->read(off, p2, n)) return reject(__LINE__);
                    for (const Patch& h : p.patches)
                        if (h.src == x.src && h.block == x.block && h.off >= off && h.off < off + n) p2[h.off - off] = h.value;
                    if (memcmp(p1, p2, n)) return reject(__LINE__);
                }
                left -= y.count;
                k += y.count;
            }
        }
        if (a.err() != Err::Ok || c.next(y)) return reject(__LINE__);
    }
    return Err::Ok;
}

}  // namespace lc
