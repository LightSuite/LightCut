#include "sound.h"
#include <math.h>

namespace lc {

static constexpr double kLookahead = 0.003;    // segundos
static constexpr double kHold = 0.010;         // no ondular con los graves
static constexpr double kRelease = 0.050;      // los golpes sueltos se recuperan rápido
static constexpr double kSlowAttack = 0.400;   // y un volumen alto sostenido, despacio
static constexpr double kSlowRelease = 0.200;

static double one_pole(double seconds, double rate) { return 1 - exp(-1 / (seconds * rate)); }

void Limiter::Box::init(u32 n) {
    data.assign(n, 1.0);
    reset();
}

void Limiter::Box::reset() {
    pos = 0;
    for (double& v : data) v = 1;
    sum = double(data.size());
}

double Limiter::Box::push(double x) {
    sum += x - data[pos];
    data[pos] = x;
    if (++pos == data.size()) {  // una vez por vuelta se suma de nuevo, para no acumular error
        pos = 0;
        sum = 0;
        for (const double v : data) sum += v;
    }
    return sum / double(data.size());
}

void Limiter::init(double rate, u32 channels, double ceiling) {
    channels_ = channels;
    ceiling_ = ceiling;
    length_ = max_of<u32>(8, u32(kLookahead * rate + 0.5));
    window_ = length_ + 1 + u32(kHold * rate);
    release_ = one_pole(kRelease, rate);
    slow_attack_ = one_pole(kSlowAttack, rate);
    slow_release_ = one_pole(kSlowRelease, rate);
    delay_.assign(size_t(length_) * channels, 0.0f);
    min_time_.assign(size_t(window_) + 1, 0);
    min_gain_.assign(size_t(window_) + 1, 1.0);
    box_[0].init(length_ / 2);  // las tres medias juntas abarcan justo la anticipación
    box_[1].init(length_ / 3);
    box_[2].init(length_ - length_ / 2 - length_ / 3 + 2);
    reset();
}

void Limiter::reset() {
    for (float& v : delay_) v = 0;
    at_ = head_ = count_ = 0;
    time_ = 0;
    fast_ = slow_ = gain_ = 1;
    for (Box& b : box_) b.reset();
}

double Limiter::next(double peak) {
    const double need = peak > ceiling_ ? ceiling_ / peak : 1;
    const size_t cap = min_time_.size();
    while (count_ && min_gain_[(head_ + count_ - 1) % cap] >= need) count_--;
    const size_t slot = (head_ + count_) % cap;
    min_time_[slot] = time_;
    min_gain_[slot] = need;
    count_++;
    while (min_time_[head_] <= time_ - i64(window_)) {
        head_ = (head_ + 1) % cap;
        count_--;
    }
    time_++;
    const double held = min_gain_[head_];

    fast_ = min_of(held, fast_ + (1 - fast_) * release_);
    slow_ += (held - slow_) * (held < slow_ ? slow_attack_ : slow_release_);
    if (held >= 1) {
        if (fast_ > 0.99999) fast_ = 1;
        if (slow_ > 0.99999) slow_ = 1;
    }
    return box_[2].push(box_[1].push(box_[0].push(min_of(fast_, slow_))));
}

void Limiter::frame(float* f) {
    double peak = 0;
    for (u32 c = 0; c < channels_; c++) {
        if (!isfinite(f[c])) f[c] = 0;
        peak = max_of(peak, fabs(double(f[c])));
    }
    gain_ = next(peak);
    float* old = &delay_[at_ * channels_];
    for (u32 c = 0; c < channels_; c++) {
        const float y = float(old[c] * gain_);
        old[c] = f[c];
        f[c] = y;
    }
    if (++at_ == length_) at_ = 0;
}

void Sound::init(double rate, u32 channels, double ceiling) {
    channels_ = channels;
    glide_ = float(one_pole(0.005, rate));  // sin chasquidos al mover los controles
    gain_ = want_;
    limiter_.init(rate, channels, ceiling);
}

void Sound::process(float* f, size_t frames) {
    const float want = want_;
    double least = 1;
    for (size_t i = 0; i < frames; i++, f += channels_) {
        gain_ += (want - gain_) * glide_;
        for (u32 c = 0; c < channels_; c++) f[c] *= gain_;
        limiter_.frame(f);
        least = min_of(least, limiter_.gain());
    }
    if (float(least) < least_) least_ = float(least);
}

static double bessel0(double x) {
    double sum = 1, term = 1;
    for (int k = 1; k < 40; k++) { term *= x * x / (4.0 * k * k); sum += term; }
    return sum;
}

void Resampler::init(u32 from, u32 to, u32 channels) {
    u32 a = from, b = to;
    while (b) { const u32 r = a % b; a = b; b = r; }
    up_ = to / a;
    down_ = from / a;
    channels_ = channels;
    const double ratio = min_of(1.0, double(to) / from), cut = ratio * 0.92, pi = 3.14159265358979323846;
    half_ = u32(ceil(48 / ratio));
    phases_ = min_of(up_, 512u);
    taps_.resize(size_t(phases_) * 2 * half_);
    for (u32 p = 0; p < phases_; p++) {
        float* h = &taps_[size_t(p) * 2 * half_];
        double sum = 0;
        for (u32 k = 0; k < 2 * half_; k++) {
            const double x = double(k) - (half_ - 1) - double(p) / phases_, w = x / half_;
            const double v = (x == 0 ? cut : sin(pi * cut * x) / (pi * x)) * bessel0(8 * sqrt(max_of(0.0, 1 - w * w)));
            h[k] = float(v);
            sum += v;
        }
        for (u32 k = 0; k < 2 * half_; k++) h[k] = float(h[k] / sum);
    }
    in_.assign(size_t(half_ - 1) * channels, 0.0f);
    at_ = half_ - 1;
    frac_ = 0;
}

void Resampler::push(const float* f, size_t frames, std::vector<float>& out) {
    in_.insert(in_.end(), f, f + frames * channels_);
    const size_t have = in_.size() / channels_;
    while (at_ + half_ < have) {
        const float* h = &taps_[size_t(u64(frac_) * phases_ / up_) * 2 * half_];
        const float* x = &in_[(at_ + 1 - half_) * channels_];
        for (u32 c = 0; c < channels_; c++) {
            float y = 0;
            for (u32 k = 0; k < 2 * half_; k++) y += h[k] * x[k * channels_ + c];
            out.push_back(y);
        }
        frac_ += down_;
        at_ += frac_ / up_;
        frac_ %= up_;
    }
    const size_t used = min_of(have, at_ + 1 - half_);
    in_.erase(in_.begin(), in_.begin() + i64(used * channels_));
    at_ -= used;
}

}  // namespace lc
