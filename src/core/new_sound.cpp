#include "new_sound.h"
#include <math.h>

namespace lc {

static constexpr double kCeiling = 0.891;  // -1 dB: el AAC puede sobrepasar un poco lo que recibe
static constexpr size_t kBlock = 4096;

Err decode_plan(const Plan& p, const OutTrack& t, Plan& q, std::vector<Slice>& slices) {
    const u32 ts = p.scale(t);
    q = Plan();
    q.movies = p.movies;
    q.mts = p.mts;
    OutTrack d;
    d.tmpl = t.tmpl;
    for (size_t i = 0; i < t.pieces.size(); i++) {
        Piece x = t.pieces[i];
        const Track& s = p.movies[x.src]->tracks[x.track];
        Source& src = *p.movies[x.src]->src;
        Run a, b;
        if (!sample_at(src, s, x.a, a)) return Err::Corrupt;
        const i64 start = a.dts;
        // Una décima de segundo alcanza para todos los códecs; una PCM no lo necesita.
        const u32 lead = s.codec.pcm || !a.dur ? 0 : min_of(x.a, min_of(64u, 1 + s.timescale / 10 / a.dur));
        if (lead && !sample_at(src, s, x.a -= lead, a)) return Err::Corrupt;
        if (!sample_at(src, s, x.b - 1, b)) return Err::Corrupt;
        x.out_dts = d.media_dur;
        x.dts_a = a.dts;
        x.dts_last = b.dts;
        x.last_dur = u32(max_of<i64>(1, min_of<i64>(rescale(b.dur, ts, s.timescale), 0xFFFFFFFFll)));
        d.media_dur += rescale(b.dts - a.dts, ts, s.timescale) + x.last_dur;
        Slice c;
        c.from = x.out_dts + rescale(start - a.dts, ts, s.timescale);
        c.len = d.media_dur - c.from;
        c.at = t.pieces[i].out_dts;
        if (i + 1 < t.pieces.size()) c.len = min_of(c.len, t.pieces[i + 1].out_dts - c.at);
        slices.push_back(c);
        d.samples += x.b - x.a;
        d.pieces.push_back(x);
    }
    d.movie_dur = q.movie_dur = rescale(d.media_dur, q.mts, ts);
    q.tracks.push_back(static_cast<OutTrack&&>(d));
    return Err::Ok;
}

Err SoundRender::init(const Plan& p, const OutTrack& t, const std::vector<Slice>& slices, u32 rate, u32 channels, float gain, PcmSink& out) {
    if (channels != 1 && channels != 2 && channels != 6) return Err::SoundFormat;
    if (rate < 4000 || rate > 768000) return Err::SoundFormat;
    if (t.movie_dur / p.mts > 100 * 3600) return Err::TooLarge;
    out_ = &out;
    from_ = rate;
    channels_ = channels;
    to_ = rate % 11025 ? 48000 : 44100;
    // Cada edición muestra un rango de la pista, y la pista sale de los tramos decodificados.
    const u32 ts = p.scale(t);
    i64 shown = 0;
    for (const OutEdit& e : t.edits) {
        const i64 start = rescale(shown, rate, p.mts), end = rescale(shown += e.dur, rate, p.mts);
        if (e.media < 0) continue;
        const i64 m0 = rescale(e.media, rate, ts), m1 = m0 + end - start;
        for (const Slice& s : slices) {
            const i64 s0 = rescale(s.at, rate, ts), s1 = rescale(s.at + s.len, rate, ts), a = max_of(m0, s0), b = min_of(m1, s1);
            if (a >= b) continue;
            const i64 from = rescale(s.from, rate, ts) + a - s0, at = start + a - m0;
            const bool joined = !cuts_.empty() && (cuts_.back().to != from || cuts_.back().at + cuts_.back().to - cuts_.back().from != at);
            if (joined) cuts_.back().soft_out = true;
            cuts_.push_back({from, from + b - a, at, joined, false});
        }
    }
    length_ = rescale(t.movie_dur, rate, p.mts);
    total_ = u64(rescale(t.movie_dur, to_, p.mts));
    if (from_ != to_) resampler_.init(from_, to_, channels_);
    sound_.gain(gain);
    sound_.init(to_, channels_, kCeiling);
    skip_ = sound_.delay();
    return Err::Ok;
}

bool SoundRender::push(i64 time, const float* f, size_t n) {
    if (!ok_ || !n) return ok_;
    i64 at = rescale(time, from_, 10000000);
    const i64 off = at > expect_ ? at - expect_ : expect_ - at;
    // Un desvío corto solo cuenta si se mantiene: hay archivos con tiempos que van y vienen.
    astray_ = off > from_ / 200 ? astray_ + 1 : 0;
    const bool jump = any_ && (off > max_of(i64(from_ / 10), i64(n + n / 2)) || astray_ > 8);
    if (jump) astray_ = 0;
    if (any_ && !jump) at = expect_;
    const size_t fade = from_ / 500;
    if (jump) {
        const i64 have = i64(hold_.size() / channels_), keep = max_of<i64>(0, min_of(have, at - hold_at_));
        hold_.resize(size_t(keep) * channels_);
        const size_t k = min_of(size_t(keep), fade);
        for (size_t i = 0; i < k * channels_; i++) hold_[hold_.size() - 1 - i] *= float(i / channels_) / float(k);
    }
    place(hold_at_, hold_.data(), hold_.size() / channels_);
    hold_.assign(f, f + n * channels_);
    if (jump) for (size_t i = 0; i < min_of(n, fade) * channels_; i++) hold_[i] *= float(i / channels_) / float(fade);
    hold_at_ = at;
    expect_ = at + i64(n);
    any_ = true;
    return ok_;
}

bool SoundRender::finish() {
    place(hold_at_, hold_.data(), hold_.size() / channels_);
    silence(length_ - done_);
    while (ok_ && sent_ < total_) {  // lo que falta salir del cambio de frecuencia y del limitador
        const std::vector<float> zero(size_t(channels_) * 1024, 0.0f);
        line(zero.data(), 1024);
    }
    return ok_;
}

void SoundRender::place(i64 at, const float* f, size_t n) {
    const i64 end = at + i64(n);
    for (; ok_ && cut_ < cuts_.size() && at < end; cut_++) {
        const Cut& c = cuts_[cut_];
        const i64 to = min_of(end, c.to);
        i64 from = max_of(at, c.from), shown = c.at + from - c.from;
        if (from < to) {
            if (shown < done_) { from += done_ - shown; shown = done_; }
            if (from < to) {
                silence(shown - done_);
                const i64 fade = from_ / 500;
                const float* x = f + size_t(from - at) * channels_;
                if ((c.soft_in && from < c.from + fade) || (c.soft_out && to > c.to - fade)) {
                    soft_.assign(x, x + size_t(to - from) * channels_);
                    for (i64 i = from; i < to; i++) {
                        const i64 near = min_of(c.soft_in ? i - c.from : fade, c.soft_out ? c.to - 1 - i : fade);
                        if (near < fade) for (u32 k = 0; k < channels_; k++) soft_[size_t(i - from) * channels_ + k] *= float(near) / float(fade);
                    }
                    x = soft_.data();
                }
                line(x, size_t(to - from));
                done_ += to - from;
            }
        }
        if (end < c.to) return;
    }
}

void SoundRender::silence(i64 n) {
    if (n <= 0) return;
    const std::vector<float> zero(kBlock * channels_, 0.0f);
    done_ += n;
    for (; ok_ && n > 0; n -= i64(kBlock)) line(zero.data(), size_t(min_of<i64>(n, kBlock)));
}

void SoundRender::line(const float* f, size_t n) {
    for (; ok_ && n; ) {
        const size_t k = min_of(n, kBlock);
        work_.clear();
        if (from_ != to_) resampler_.push(f, k, work_);
        else work_.assign(f, f + k * channels_);
        emit(work_.data(), work_.size() / channels_);
        f += k * channels_;
        n -= k;
    }
}

void SoundRender::emit(float* f, size_t n) {
    sound_.process(f, n);
    const size_t drop = min_of<size_t>(skip_, n);
    skip_ -= u32(drop);
    n = size_t(min_of<u64>(n - drop, total_ - sent_));
    if (!n) return;
    f += drop * channels_;
    pcm_.resize(n * channels_);
    for (size_t i = 0; i < pcm_.size(); i++) pcm_[i] = i16(lrintf(max_of(-1.0f, min_of(1.0f, f[i])) * 32767));
    sent_ += n;
    ok_ = out_->pcm(pcm_.data(), n);
}

// Descripción de una pista AAC-LC. QuickTime la guarda en otra versión, con la configuración dentro de wave.
static std::vector<u8> aac_entry(u32 rate, u32 channels, u32 bitrate, bool quicktime) {
    std::vector<u8> v;
    const auto put = [&](u32 x, int bytes) { while (bytes) v.push_back(u8(x >> 8 * --bytes)); };
    const auto open = [&](u32 type) { put(0, 4); put(type, 4); return v.size() - 8; };
    const auto close = [&](size_t at) { wr32(&v[at], u32(v.size() - at)); };
    const size_t entry = open(cc("mp4a"));
    put(0, 4); put(1, 4);  // reservado y referencia de datos
    put(quicktime ? 1u << 16 : 0, 4);
    put(0, 4);
    put(channels, 2);
    put(16, 2);
    put(quicktime ? 0xFFFE0000u : 0, 4);
    put(rate << 16, 4);
    size_t wave = 0;
    if (quicktime) {
        put(kAacFrame, 4); put(0, 4); put(0, 4); put(2, 4);
        wave = open(cc("wave"));
        put(12, 4); put(cc("frma"), 4); put(cc("mp4a"), 4);
        put(12, 4); put(cc("mp4a"), 4); put(0, 4);
    }
    const size_t esds = open(cc("esds"));
    put(0, 4);
    put(0x0319, 2); put(0, 2); put(0, 1);                       // ES, sin campos opcionales
    put(0x0411, 2); put(0x4015, 2); put(0, 3);                  // AAC, flujo de audio
    put(bitrate, 4); put(bitrate, 4);
    put(0x0502, 2); put(2u << 11 | (rate == 48000 ? 3u : 4u) << 7 | channels << 3, 2);  // AudioSpecificConfig
    put(0x060102, 3);
    close(esds);
    if (quicktime) { put(8, 4); put(0, 4); close(wave); }
    close(entry);
    return v;
}

void replace_sound(Plan& p, Movie& m, const NewTrack& n, u64 at, std::vector<u8>& tables) {
    static constexpr u32 kPerChunk = 22;  // cerca de medio segundo
    const u32 count = u32(n.sizes.size());
    const auto put = [&](u32 x) { u8 b[4]; wr32(b, x); tables.insert(tables.end(), b, b + 4); };
    const auto here = [&] { return at + tables.size(); };
    tables.clear();
    Track s;
    s.handler = cc("soun");
    s.timescale = n.rate;
    s.count = s.listed = count;
    s.listed_sync = s.co64 = true;
    s.duration = i64(count) * kAacFrame;
    s.stts = {here(), 1};
    put(count); put(kAacFrame);
    s.stsc = {here(), 1};
    put(1); put(kPerChunk); put(1);
    s.stsz = {here(), count};
    for (const u32 z : n.sizes) put(z);
    s.stco = {here(), (count + kPerChunk - 1) / kPerChunk};
    for (u32 i = 0; i < count; i++) {
        if (i % kPerChunk == 0) { const u64 off = n.data + s.bytes; put(u32(off >> 32)); put(u32(off)); }
        s.bytes += n.sizes[i];
    }
    s.marks.push_back(CursorState());

    if (p.movies.back() != &m) p.movies.push_back(&m);
    u8 brand[4] = {'q', 't', ' ', ' '};  // sin ftyp es un QuickTime antiguo
    const Movie& m0 = *p.movies[0];
    if (m0.ftyp.size) m0.src->read(m0.ftyp.body(), brand, 4);
    OutTrack& t = p.tracks[n.track];
    p.data = p.data - t.bytes + s.bytes;
    t.rate = n.rate;
    t.entry = aac_entry(n.rate, n.channels, aac_bitrate(n.channels), rd32(brand) == cc("qt  "));
    t.samples = count;
    t.bytes = s.bytes;
    t.media_dur = i64(n.frames + kAacFrame);
    t.edits.assign(1, {t.movie_dur, i64(kAacFrame)});
    t.ctts = t.ctts_v1 = false;
    Piece q;
    q.src = u32(p.movies.size() - 1);
    q.track = u32(m.tracks.size());
    q.b = count;
    q.dts_last = i64(count - 1) * kAacFrame;
    q.last_dur = u32(t.media_dur - q.dts_last);
    t.pieces.assign(1, q);
    m.index_bytes += tables.size();
    m.tracks.push_back(static_cast<Track&&>(s));
}

i64 expect_new_sound(Plan& p) {
    const auto of = [&](const OutTrack& t) -> const Track& { return p.movies[0]->tracks[t.tmpl]; };
    const auto spatial = [&](const OutTrack& t) { return of(t).is_audio() && of(t).codec.fourcc == cc("apac"); };
    bool other = false;
    for (const OutTrack& t : p.tracks) if (of(t).is_audio() && !spatial(t)) other = true;
    for (size_t i = p.tracks.size(); other && i--;) {
        if (!spatial(p.tracks[i])) continue;
        p.data -= p.tracks[i].bytes;
        p.estimate -= p.tracks[i].bytes;
        p.dropped.push_back(cc("apac"));
        p.warnings |= kWarnTrackDropped;
        p.tracks.erase(p.tracks.begin() + i64(i));
    }
    i64 r = 0;
    for (const OutTrack& t : p.tracks)
        if (of(t).is_audio()) r += i64(double(t.movie_dur) / p.mts * aac_bitrate(of(t).codec.channels) / 8) - i64(t.bytes);
    p.estimate = u64(i64(p.estimate) + r);
    return r;
}

}  // namespace lc
