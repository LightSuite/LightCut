#include "mp4_reader.h"

namespace lc {

namespace {

constexpr u32 kWindowBytes = 64 * 1024;
constexpr u32 kMaxTracks = 64;
constexpr u32 kMaxEdits = 1000;
constexpr u32 kMaxTopBoxes = 200000;
constexpr u32 kRunsPerMark = 1024;
constexpr u32 kMaxListed = 50000000;  // muestras con tamaño propio: más de nueve días a 60 por segundo
constexpr u32 kMaxUseless = 100000;   // entradas de tabla que no describen ninguna muestra
constexpr u64 kMaxUuid = 16u << 20;

bool known_top(u32 t) {
    return t == cc("ftyp") || t == cc("moov") || t == cc("mdat") || t == cc("free") || t == cc("skip") ||
           t == cc("wide") || t == cc("uuid") || t == cc("pnot") || t == cc("styp") || t == cc("moof") ||
           t == cc("sidx") || t == cc("meta") || t == cc("udta") || t == cc("pdin");
}

// Tabla con cabecera versión+banderas (4) y cantidad (4).
Err read_table(Source& s, const Box& b, u32 width, Table& t) {
    u8 h[8];
    if (b.len() < 8) return Err::Corrupt;
    if (!s.read(b.body(), h, 8)) return Err::Read;
    t.off = b.body() + 8;
    t.n = rd32(h + 4);
    return u64(t.n) * width <= b.len() - 8 ? Err::Ok : Err::Corrupt;
}

Err read_edits(Source& s, const Box& elst, std::vector<Edit>& out) {
    u8 h[8];
    if (elst.len() < 8) return Err::Corrupt;
    if (!s.read(elst.body(), h, 8)) return Err::Read;
    const u32 n = rd32(h + 4), w = h[0] ? 20 : 12;
    if (h[0] > 1 || u64(n) * w > elst.len() - 8) return Err::Corrupt;
    if (n > kMaxEdits) return Err::TooLarge;
    Table t{elst.body() + 8, n};
    TableWindow win;
    win.bind(&s, t, w);
    i64 at = 0;
    for (u32 i = 0; i < n; i++) {
        const u8* p = win.at(i);
        if (!p) return Err::Read;
        const u64 dur = w == 20 ? rd64(p) : rd32(p);
        const i64 media = w == 20 ? i64(rd64(p + 8)) : i64(i32(rd32(p + 4)));
        const u32 rate = rd32(p + w - 4);
        if (dur > u64(kTimeMax) || media > kTimeMax || media < -1) return Err::Corrupt;
        if (media >= 0 && rate != 0x10000) return Err::EditRate;
        Edit e;
        e.start = at;
        e.dur = i64(dur);
        e.media = media;
        // Una única edición de duración 0 significa "hasta el final".
        if (!dur) {
            if (n > 1 || media < 0) continue;
            e.dur = kTimeMax;
        }
        out.push_back(e);
        at = clamp_time(at + e.dur);
    }
    return Err::Ok;
}

u32 pcm_bytes(u32 f, u32 ch, u32 bits) {
    if (f == cc("in24")) return ch * 3;
    if (f == cc("in32") || f == cc("fl32")) return ch * 4;
    if (f == cc("fl64")) return ch * 8;
    if (f == cc("ulaw") || f == cc("alaw")) return ch;
    if (f == cc("sowt") || f == cc("twos") || f == cc("raw ") || f == cc("NONE") || f == cc("ipcm") ||
        f == cc("fpcm"))
        return ch * (bits / 8);
    return 0;
}

Err read_codec(Source& s, Track& t, const Box& stsd) {
    u8 h[8];
    if (stsd.len() < 8) return Err::Corrupt;
    if (!s.read(stsd.body(), h, 8)) return Err::Read;
    BoxIter it(s, stsd.body() + 8, stsd.end());
    Box e;
    bool first = true;
    u32 lpcm_packet = 0;
    for (u32 k = 0; k < 256 && it.next(e); k++) {
        if (e.type == cc("encv") || e.type == cc("enca") || e.type == cc("enct") || e.type == cc("encs") ||
            e.type == cc("drmi") || e.type == cc("drms"))
            return Err::Encrypted;
        if (!first) continue;
        first = false;
        Codec& c = t.codec;
        c.fourcc = e.type;
        u8 b[64] = {};
        const size_t got = size_t(min_of<u64>(e.len(), sizeof b));
        if (!s.read(e.body(), b, got)) return Err::Read;
        if (t.is_video() && e.len() >= 78) {
            c.width = rd16(b + 24);
            c.height = rd16(b + 26);
            Box cfg;
            u8 v[23];
            if (find_box(s, e.body() + 78, e.end(), cc("avcC"), cfg) && cfg.len() >= 7) {
                if (!s.read(cfg.body(), v, 5)) return Err::Read;
                c.avc = true;
                c.nal_len = (v[4] & 3) + 1u;
            } else if (find_box(s, e.body() + 78, e.end(), cc("hvcC"), cfg) && cfg.len() >= 23) {
                if (!s.read(cfg.body(), v, 23)) return Err::Read;
                c.hevc = true;
                c.nal_len = (v[21] & 3) + 1u;
            }
        } else if (t.is_audio() && e.len() >= 28) {
            const u32 ver = rd16(b + 8);
            c.channels = rd16(b + 16);
            c.bits = rd16(b + 18);
            c.rate = rd16(b + 24);
            if (ver == 2 && e.len() >= 64) {
                c.channels = rd32(b + 40);
                c.bits = rd32(b + 48);
                lpcm_packet = rd32(b + 56);
            }
        }
    }
    if (it.err() != Err::Ok) return it.err();
    if (first) return Err::Corrupt;

    if (t.is_audio() && t.fixed_size) {
        const u32 want = t.codec.fourcc == cc("lpcm") ? lpcm_packet
                       : t.codec.channels <= 256      ? pcm_bytes(t.codec.fourcc, t.codec.channels, t.codec.bits)
                                                      : 0;
        t.codec.pcm = want != 0;
        // QuickTime antiguo declara muestras de 1 byte que no lo son.
        if (want ? t.fixed_size != want : t.fixed_size == 1) return Err::LegacyAudio;
    }
    return Err::Ok;
}

// Entradas que ninguna muestra usa. Toda búsqueda que pase por ellas tiene que saltarlas.
Err check_useless(Source& s, const Table& t, u32 width, bool rising) {
    TableWindow w;
    w.bind(&s, t, width);
    u32 last = 0, bad = 0;
    for (u32 i = 0; i < t.n; i++) {
        const u8* p = w.at(i);
        if (!p) return Err::Read;
        const u32 v = rd32(p);
        if (rising ? v <= last : !v) bad++;
        if (bad > kMaxUseless) return Err::Corrupt;
        last = max_of(last, v);
    }
    return Err::Ok;
}

// Cantidad de muestras que respaldan stts y stsc a la vez.
Err backed_samples(Source& s, const Track& t, u64& stts_total, u64& stsc_total) {
    TableWindow w;
    stts_total = stsc_total = 0;
    w.bind(&s, t.stts, 8);
    for (u32 i = 0; i < t.stts.n; i++) {
        const u8* p = w.at(i);
        if (!p) return Err::Read;
        stts_total += rd32(p);
    }
    w.bind(&s, t.stsc, 12);
    u32 first = 0, spc = 0;
    for (u32 i = 0; i <= t.stsc.n; i++) {
        u32 nf = 0, nspc = 0;
        if (i < t.stsc.n) {
            const u8* p = w.at(i);
            if (!p) return Err::Read;
            nf = rd32(p);
            nspc = rd32(p + 4);
            if (!nspc || (i == 0 ? nf != 1 : nf <= first)) return Err::Corrupt;
        }
        const u64 last = u64(t.stco.n) + 1;
        const u64 until = i < t.stsc.n ? min_of<u64>(nf, last) : last;
        if (i && until > first) {
            stsc_total += (until - first) * spc;
            if (stsc_total > (u64(1) << 40)) stsc_total = u64(1) << 40;
        }
        first = nf;
        spc = nspc;
    }
    return Err::Ok;
}

Err scan_track(Source& s, Track& t) {
    Cursor cur(s, t);
    Run r;
    u32 runs = 0;
    bool first = true;
    t.marks.push_back(cur.state());
    for (;;) {
        const CursorState before = cur.state();
        if (!cur.next(r)) break;
        if (++runs % kRunsPerMark == 0) t.marks.push_back(before);
        if (first || r.cts < t.min_cts) t.min_cts = r.cts;
        if (first || r.cts > t.max_cts) t.max_cts = r.cts;
        first = false;
        t.end_pts = max_of(t.end_pts, r.pts() + i64(r.count) * r.dur);
        const u64 bytes = u64(r.count) * r.size;
        if (r.off > s.size || bytes > s.size - r.off) t.data_missing = true;
    }
    if (cur.err() != Err::Ok) return cur.err();
    t.duration = cur.state().dts;
    t.bytes = cur.state().bytes;
    return Err::Ok;
}

Err read_stbl(Source& s, Track& t, bool& inconsistent) {
    Box stsd;
    bool has_size = false, has_off = false;
    BoxIter it(s, t.stbl.body(), t.stbl.end());
    Box b;
    u32 declared = 0;
    while (it.next(b)) {
        Err e = Err::Ok;
        switch (b.type) {
        case cc("stsd"): stsd = b; break;
        case cc("stts"): e = read_table(s, b, 8, t.stts); break;
        case cc("ctts"): e = read_table(s, b, 8, t.ctts); break;
        case cc("stss"): e = read_table(s, b, 4, t.stss); t.has_stss = true; break;
        case cc("stps"): e = read_table(s, b, 4, t.stps); t.has_stps = true; break;
        case cc("stsc"): e = read_table(s, b, 12, t.stsc); break;
        case cc("stco"): e = read_table(s, b, 4, t.stco); t.co64 = false; has_off = true; break;
        case cc("co64"): e = read_table(s, b, 8, t.stco); t.co64 = true; has_off = true; break;
        case cc("stsz"):
        case cc("stz2"): {
            u8 h[12];
            if (b.len() < 12) return Err::Corrupt;
            if (!s.read(b.body(), h, 12)) return Err::Read;
            declared = rd32(h + 8);
            const u32 v = rd32(h + 4);
            t.fixed_size = b.type == cc("stsz") ? v : 0;
            t.size_bits = b.type == cc("stsz") ? 32 : u8(v & 0xFF);
            if (t.size_bits != 32 && t.size_bits != 16 && t.size_bits != 8 && t.size_bits != 4) return Err::Corrupt;
            t.stsz.off = b.body() + 12;
            t.stsz.n = 0;
            if (!t.fixed_size) {
                if ((u64(declared) * t.size_bits + 7) / 8 > b.len() - 12) return Err::Corrupt;
                t.stsz.n = t.size_bits == 4 ? declared / 2 + declared % 2 : declared;
            }
            has_size = true;
            break;
        }
        case cc("sdtp"): t.sdtp = b.len() > 4 ? b.off : 0; break;
        case cc("sbgp"): {
            u8 h[16];
            const u32 hdr = b.len() >= 1 && s.read(b.body(), h, 1) && h[0] == 1 ? 16 : 12;
            if (b.len() < hdr) return Err::Corrupt;
            if (!s.read(b.body(), h, hdr)) return Err::Read;
            GroupTable g;
            g.type = rd32(h + 4);
            g.has_param = hdr == 16;
            g.param = g.has_param ? rd32(h + 8) : 0;
            g.t.off = b.body() + hdr;
            g.t.n = rd32(h + hdr - 4);
            if (u64(g.t.n) * 8 > b.len() - hdr) return Err::Corrupt;
            if (t.groups.size() < 32) t.groups.push_back(g);
            break;
        }
        case cc("sgpd"): case cc("cslg"): case cc("free"): case cc("skip"): break;
        default: t.drops_tables = true; break;
        }
        if (e != Err::Ok) return e;
    }
    if (it.err() != Err::Ok) return it.err();
    if (!stsd.size) return Err::Corrupt;
    if (!has_size || !declared) return Err::Ok;  // pista vacía
    if (!has_off || !t.stts.n || !t.stsc.n) return Err::Corrupt;
    if (const Err e = read_codec(s, t, stsd); e != Err::Ok) return e;

    u64 a, c;
    if (const Err e = backed_samples(s, t, a, c); e != Err::Ok) return e;
    t.count = u32(min_of<u64>(declared, min_of(a, c)));
    if (t.count != declared) inconsistent = true;
    if (!t.fixed_size && t.count > kMaxListed) return Err::TooLarge;
    if (const Err e = check_useless(s, t.stts, 8, false); e != Err::Ok) return e;
    if (const Err e = check_useless(s, t.ctts, 8, false); e != Err::Ok) return e;
    if (const Err e = check_useless(s, t.stss, 4, true); e != Err::Ok) return e;
    if (const Err e = check_useless(s, t.stps, 4, true); e != Err::Ok) return e;
    if (t.sdtp) {  // sdtp tiene un byte por muestra; si no alcanza, se ignora
        Box d;
        if (find_box(s, t.stbl.body(), t.stbl.end(), cc("sdtp"), d) && d.len() >= 4 + u64(t.count)) t.sdtp = d.body() + 4;
        else t.sdtp = 0;
    }
    return t.count ? scan_track(s, t) : Err::Ok;
}

Err check_dref(Source& s, const Box& minf) {
    Box dinf, dref;
    if (!find_box(s, minf.body(), minf.end(), cc("dinf"), dinf) ||
        !find_box(s, dinf.body(), dinf.end(), cc("dref"), dref) || dref.len() < 8)
        return Err::Ok;
    BoxIter it(s, dref.body() + 8, dref.end());
    Box b;
    for (u32 k = 0; k < 256 && it.next(b); k++) {
        u8 f[4];
        if (b.len() < 4) continue;
        if (!s.read(b.body(), f, 4)) return Err::Read;
        if (!(f[3] & 1)) return Err::External;
    }
    return Err::Ok;
}

Err read_track(Source& s, const Box& trak, Track& t, bool& inconsistent) {
    t.trak = trak;
    Box tkhd, mdia, mdhd, hdlr, minf, edts, elst;
    u8 h[24];
    if (!find_box(s, trak.body(), trak.end(), cc("tkhd"), tkhd) || !find_box(s, trak.body(), trak.end(), cc("mdia"), mdia) ||
        !find_box(s, mdia.body(), mdia.end(), cc("mdhd"), mdhd) || !find_box(s, mdia.body(), mdia.end(), cc("hdlr"), hdlr) ||
        !find_box(s, mdia.body(), mdia.end(), cc("minf"), minf) || !find_box(s, minf.body(), minf.end(), cc("stbl"), t.stbl))
        return Err::Corrupt;
    if (tkhd.len() < 84 || mdhd.len() < 24 || hdlr.len() < 12) return Err::Corrupt;
    if (!s.read(tkhd.body(), h, 24)) return Err::Read;
    if (h[0] > 1 || (h[0] == 1 && tkhd.len() < 96)) return Err::Corrupt;
    t.enabled = h[3] & 1;
    t.id = rd32(h + (h[0] ? 20 : 12));
    if (!s.read(mdhd.body(), h, 24)) return Err::Read;
    if (h[0] > 1 || (h[0] == 1 && mdhd.len() < 36)) return Err::Corrupt;
    t.timescale = rd32(h + (h[0] ? 20 : 12));
    if (!t.timescale) return Err::Corrupt;
    if (!s.read(hdlr.body(), h, 12)) return Err::Read;
    t.handler = rd32(h + 8);
    if (const Err e = check_dref(s, minf); e != Err::Ok) return e;
    if (find_box(s, trak.body(), trak.end(), cc("edts"), edts) && find_box(s, edts.body(), edts.end(), cc("elst"), elst))
        if (const Err e = read_edits(s, elst, t.edits); e != Err::Ok) return e;
    if (t.edits.empty()) t.edits.push_back({0, kTimeMax, 0});
    return read_stbl(s, t, inconsistent);
}

Err scan_top(Source& s, Movie& m) {
    u64 pos = 0;
    for (u32 k = 0; k < kMaxTopBoxes && s.size - pos >= 8; k++) {
        u8 h[16];
        if (!s.read(pos, h, 8)) return Err::Read;
        Box b;
        b.off = pos;
        b.type = rd32(h + 4);
        b.size = rd32(h);
        if (!k && !known_top(b.type)) return Err::NotMp4;
        if (b.size == 1) {
            if (s.size - pos < 16) break;
            if (!s.read(pos + 8, h + 8, 8)) return Err::Read;
            b.size = rd64(h + 8);
            b.hdr = 16;
        } else if (!b.size) {
            b.size = s.size - pos;
        }
        if (b.type == cc("moof")) return Err::Fragmented;
        if (b.size < b.hdr) return m.moov.size ? Err::Ok : Err::Corrupt;
        if (b.size > s.size - pos) return m.moov.size ? Err::Ok : Err::NoIndex;  // archivo incompleto
        if (b.type == cc("ftyp") && !m.ftyp.size) m.ftyp = b;
        if (b.type == cc("moov") && !m.moov.size) m.moov = b;
        if (b.type == cc("uuid") && b.len() <= kMaxUuid && m.top_uuid.size() < 16) m.top_uuid.push_back(b);
        if (b.type == cc("meta") || b.type == cc("udta")) m.top_meta_lost = true;
        pos += b.size;
    }
    return m.moov.size ? Err::Ok : Err::NoIndex;
}

}  // namespace

bool BoxIter::next(Box& b) {
    // Menos de 8 bytes sobrantes, o un cero final, es el cierre normal en QuickTime.
    if (err_ != Err::Ok || end_ - pos_ < 8 || pos_ > end_) return false;
    u8 h[16];
    if (!s_.spend(100)) { err_ = Err::TooLarge; return false; }
    if (!s_.read(pos_, h, 8)) { err_ = Err::Read; return false; }
    b.off = pos_;
    b.size = rd32(h);
    b.type = rd32(h + 4);
    b.hdr = 8;
    if (!b.size) { pos_ = end_; return false; }
    if (b.size == 1) {
        if (end_ - pos_ < 16) { err_ = Err::Corrupt; return false; }
        if (!s_.read(pos_ + 8, h + 8, 8)) { err_ = Err::Read; return false; }
        b.size = rd64(h + 8);
        b.hdr = 16;
    }
    if (b.size < b.hdr || b.size > end_ - pos_) { err_ = Err::Corrupt; return false; }
    pos_ += b.size;
    return true;
}

bool find_box(Source& s, u64 begin, u64 end, u32 type, Box& out) {
    BoxIter it(s, begin, end);
    Box b;
    while (it.next(b))
        if (b.type == type) { out = b; return true; }
    return false;
}

void TableWindow::bind(Source* s, const Table& t, u32 width) {
    s_ = s;
    t_ = t;
    w_ = width;
    first_ = have_ = 0;
}

const u8* TableWindow::load(u32 i) {
    have_ = 0;
    if (i >= t_.n) return nullptr;
    const u32 n = min_of(t_.n - i, kWindowBytes / w_);
    s_->spend(200 + u64(n) * w_ / 64);
    if (buf_.size() < size_t(n) * w_) buf_.resize(size_t(n) * w_);
    if (!s_->read(t_.off + u64(i) * w_, buf_.data(), size_t(n) * w_)) return nullptr;
    first_ = i;
    have_ = n;
    return buf_.data();
}

void Cursor::bind(Source& s, const Track& t) {
    s_ = &s;
    t_ = &t;
    c_ = CursorState();
    err_ = Err::Ok;
    stts_.bind(&s, t.stts, 8);
    ctts_.bind(&s, t.ctts, 8);
    stss_.bind(&s, t.stss, 4);
    stps_.bind(&s, t.stps, 4);
    stsc_.bind(&s, t.stsc, 12);
    stco_.bind(&s, t.stco, t.co64 ? 8 : 4);
    stsz_.bind(&s, t.stsz, t.size_bits == 32 ? 4 : t.size_bits == 16 ? 2 : 1);
}

bool Cursor::next(Run& r, u32 max) {
    if (err_ != Err::Ok || c_.i >= t_->count || !max) return false;
    if (!s_->spend(1)) return fail(Err::TooLarge);
    const u8* p;
    r.new_chunk = !c_.left;
    if (!c_.left) {
        c_.chunk++;
        if (c_.stsc_i < t_->stsc.n && c_.chunk == c_.next_first) {
            if (!(p = stsc_.at(c_.stsc_i))) return fail(Err::Read);
            c_.spc = rd32(p + 4);
            c_.desc = rd32(p + 8);
            c_.next_first = 0;
            if (++c_.stsc_i < t_->stsc.n) {
                if (!(p = stsc_.at(c_.stsc_i))) return fail(Err::Read);
                c_.next_first = rd32(p);
            }
        }
        if (!c_.spc || c_.chunk > t_->stco.n) return fail(Err::Corrupt);
        if (!(p = stco_.at(c_.chunk - 1))) return fail(Err::Read);
        c_.off = t_->co64 ? rd64(p) : rd32(p);
        if (c_.off > u64(kTimeMax)) return fail(Err::Corrupt);
        c_.left = c_.spc;
    }
    while (!c_.stts_left) {
        if (c_.stts_i >= t_->stts.n) return fail(Err::Corrupt);
        if (!(p = stts_.at(c_.stts_i++))) return fail(Err::Read);
        c_.stts_left = rd32(p);
        c_.dur = rd32(p + 4);
    }
    while (!c_.ctts_left) {
        if (c_.ctts_i >= t_->ctts.n) {
            c_.ctts_left = 0xFFFFFFFFu;  // sin tabla, o más corta que las muestras: 0
            c_.cts = 0;
            break;
        }
        if (!(p = ctts_.at(c_.ctts_i++))) return fail(Err::Read);
        c_.ctts_left = rd32(p);
        c_.cts = i32(rd32(p + 4));
    }

    u32 n = min_of(max, min_of(t_->count - c_.i, min_of(c_.left, min_of(c_.stts_left, c_.ctts_left))));
    r.key = t_->all_sync() ? 1 : 0;
    if (!t_->all_sync()) {
        const u32 number = c_.i + 1;
        while (c_.next_sync < number && c_.stss_i < t_->stss.n) {
            if (!(p = stss_.at(c_.stss_i++))) return fail(Err::Read);
            c_.next_sync = rd32(p);
        }
        while (c_.next_psync < number && c_.stps_i < t_->stps.n) {
            if (!(p = stps_.at(c_.stps_i++))) return fail(Err::Read);
            c_.next_psync = rd32(p);
        }
        if (c_.next_sync == number) r.key = 1;
        else if (c_.next_psync == number) r.key = 2;
        if (r.key) n = 1;
        if (c_.next_sync > number) n = min_of(n, c_.next_sync - number);
        if (c_.next_psync > number) n = min_of(n, c_.next_psync - number);
    }
    if (t_->fixed_size) {
        r.size = t_->fixed_size;
    } else {
        n = 1;
        const u32 at = t_->size_bits == 4 ? c_.i / 2 : c_.i;
        if (!(p = stsz_.at(at))) return fail(Err::Read);
        r.size = t_->size_bits == 32 ? rd32(p) : t_->size_bits == 16 ? rd16(p) : t_->size_bits == 8 ? p[0]
               : c_.i % 2 ? p[0] & 15u : u32(p[0] >> 4);
    }
    r.index = c_.i;
    r.count = n;
    r.dts = c_.dts;
    r.dur = c_.dur;
    r.cts = c_.cts;
    r.off = c_.off;
    r.desc = c_.desc;

    const u64 ticks = u64(n) * c_.dur, bytes = u64(n) * r.size;
    if (ticks > u64(kTimeMax) || bytes > u64(kTimeMax)) return fail(Err::Corrupt);
    c_.dts += i64(ticks);
    c_.bytes += bytes;
    c_.off += bytes;
    if (c_.dts > kTimeMax || c_.bytes > u64(kTimeMax)) return fail(Err::Corrupt);
    c_.i += n;
    c_.left -= n;
    c_.stts_left -= n;
    c_.ctts_left -= n;
    return true;
}

bool Cursor::seek(u32 index) {
    size_t lo = 0, hi = t_->marks.size();
    while (hi - lo > 1) {
        const size_t mid = lo + (hi - lo) / 2;
        (t_->marks[mid].i <= index ? lo : hi) = mid;
    }
    if (c_.i > index || t_->marks[lo].i > c_.i) c_ = t_->marks[lo];
    err_ = Err::Ok;
    Run r;
    while (c_.i < index)
        if (!next(r, index - c_.i)) return false;
    return true;
}

void Cursor::seek_dts(i64 dts) {
    size_t lo = 0, hi = t_->marks.size();
    while (hi - lo > 1) {
        const size_t mid = lo + (hi - lo) / 2;
        (t_->marks[mid].dts <= dts ? lo : hi) = mid;
    }
    set(t_->marks[lo]);
}

bool sample_at(Source& s, const Track& t, u32 index, Run& r) {
    Cursor c(s, t);
    return index < t.count && c.seek(index) && c.next(r, 1);
}

KeyKind key_kind(Source& s, const Track& t, const Run& r) {
    if (!t.codec.nal_len) return KeyKind::Clean;
    const u32 ln = t.codec.nal_len;
    u64 pos = r.off;
    const u64 end = r.off + r.size;
    if (end > s.size) return KeyKind::Unknown;
    for (int k = 0; k < 64 && end - pos > ln; k++) {
        u8 h[5] = {};
        if (!s.spend(100) || !s.read(pos, h, ln + 1)) return KeyKind::Unknown;
        u32 n = 0;
        for (u32 i = 0; i < ln; i++) n = n << 8 | h[i];
        if (!n || n > end - pos - ln) return KeyKind::Unknown;
        if (t.codec.avc) {
            const u32 type = h[ln] & 31;
            if (type == 5) return KeyKind::Clean;
            if (type >= 1 && type <= 4) return KeyKind::OpenAvc;
        } else {
            const u32 type = h[ln] >> 1 & 63;
            if (type >= 16 && type <= 20) return KeyKind::Clean;
            if (type == 21) return KeyKind::HevcCra;
            if (type < 16) return KeyKind::Unknown;
        }
        pos += ln + n;
    }
    return KeyKind::Unknown;
}

i64 Movie::begin_ticks() const {
    for (const Edit& e : v().edits)
        if (e.media >= 0) return rescale(e.start, v().timescale, timescale);
    return 0;
}

i64 Movie::end_ticks() const {
    i64 end = 0;
    for (const Edit& e : v().edits) {
        if (e.media < 0 || e.media >= v().end_pts) continue;
        const i64 st = rescale(e.start, v().timescale, timescale);
        const i64 media_left = v().end_pts - e.media;
        end = max_of(end, st + min_of(rescale(e.dur, v().timescale, timescale), media_left));
    }
    return end;
}

static Err read_index(Source& s, Movie& m) {

    BoxIter it(s, m.moov.body(), m.moov.end());
    Box b;
    std::vector<Box> traks;
    while (it.next(b)) {
        if (b.type == cc("mvhd") && !m.mvhd.size) m.mvhd = b;
        if (b.type == cc("mvex")) return Err::Fragmented;
        if (b.type == cc("cmov")) return Err::CompressedIndex;
        if (b.type == cc("trak")) {
            if (traks.size() >= kMaxTracks) return Err::TooLarge;
            traks.push_back(b);
        }
    }
    if (it.err() != Err::Ok) return it.err();

    u8 h[32];
    if (m.mvhd.len() < 100 || !m.mvhd.size) return Err::Corrupt;
    if (!s.read(m.mvhd.body(), h, 32)) return Err::Read;
    if (h[0] > 1 || (h[0] == 1 && m.mvhd.len() < 112)) return Err::Corrupt;
    m.timescale = rd32(h + (h[0] ? 20 : 12));
    m.duration = h[0] ? rd64(h + 24) : rd32(h + 16);
    if (!m.timescale) return Err::Corrupt;

    m.tracks.reserve(traks.size());
    for (const Box& tb : traks) {
        Track t;
        if (const Err e = read_track(s, tb, t, m.inconsistent); e != Err::Ok) return e;
        if (!t.count) { m.empty_tracks++; continue; }
        m.tracks.push_back(static_cast<Track&&>(t));
    }
    for (int pass = 0; pass < 2 && m.video < 0; pass++)
        for (size_t i = 0; i < m.tracks.size() && m.video < 0; i++)
            if (m.tracks[i].is_video() && (pass || (m.tracks[i].enabled && m.tracks[i].count > 1))) m.video = int(i);
    if (m.video < 0) return Err::NoVideo;
    return m.end_ticks() > 0 ? Err::Ok : Err::Corrupt;
}

Err open_movie(Source& s, Movie& m) {
    m = Movie();
    m.src = &s;
    if (const Err e = scan_top(s, m); e != Err::Ok) return e;
    s.cap(m.moov.size);
    const Err e = read_index(s, m);
    s.uncap();
    return e;
}

}  // namespace lc
