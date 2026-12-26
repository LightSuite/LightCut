// Guardar con otro volumen: ubica lo decodificado en la línea de tiempo del corte, le aplica la
// entrada y el limitador, y reemplaza en el plan la pista copiada por la nueva. El video no interviene.
#pragma once
#include "mp4_writer.h"
#include "sound.h"

namespace lc {

constexpr u32 kAacFrame = 1024;

struct PcmSink {
    virtual bool pcm(const i16* s, size_t frames) = 0;  // false = detener
protected:
    ~PcmSink() = default;
};

// Tramo de lo decodificado que va en la pista del corte, en ticks de esa pista.
struct Slice {
    i64 from = 0, len = 0;  // en lo decodificado
    i64 at = 0;             // en el corte
};

// Qué decodificar para obtener la pista t: sus mismos tramos, cada uno desde un poco antes. Un códec
// necesita lo anterior para arrancar bien; eso no entra en slices y se descarta.
Err decode_plan(const Plan& p, const OutTrack& t, Plan& q, std::vector<Slice>& slices);

// Recibe el sonido decodificado de una pista del corte y entrega exactamente lo que se oirá. Sirve una vez.
class SoundRender {
public:
    Err init(const Plan& p, const OutTrack& t, const std::vector<Slice>& slices, u32 rate, u32 channels, float gain, PcmSink& out);
    bool push(i64 at, const float* f, size_t frames);  // at: tiempo de la pista en unidades de 100 ns
    bool finish();
    u32 rate() const { return to_; }      // de salida: 44100 o 48000, lo que admite el codificador
    u64 frames() const { return total_; }  // muestras que se entregan en total

private:
    struct Cut {  // se oye [from, to) de lo decodificado desde at
        i64 from, to, at;
        bool soft_in, soft_out;  // pegado a otro: con un fundido brevísimo no hay chasquido
    };
    void place(i64 at, const float* f, size_t n);
    void line(const float* f, size_t n);
    void silence(i64 n);
    void emit(float* f, size_t n);

    PcmSink* out_ = nullptr;
    u32 from_ = 1, to_ = 1, channels_ = 1;
    std::vector<Cut> cuts_;
    size_t cut_ = 0;
    u32 astray_ = 0;            // bloques seguidos fuera de su lugar
    i64 done_ = 0, length_ = 0;         // muestras ya ubicadas y las que se oirán, a la frecuencia de origen
    std::vector<float> hold_, work_, soft_;  // el último bloque espera: el siguiente puede acortarlo
    i64 hold_at_ = 0, expect_ = 0;
    bool any_ = false, ok_ = true;
    Resampler resampler_;
    Sound sound_;
    u64 total_ = 0, sent_ = 0;
    u32 skip_ = 0;  // retardo del limitador, que se descuenta
    std::vector<i16> pcm_;
};

struct NewTrack {
    size_t track = 0;  // en el plan
    u32 rate = 0, channels = 0;
    u64 frames = 0;    // muestras que se oyen, sin contar la trama inicial de arranque
    u64 data = 0;      // desplazamiento de la primera trama AAC; las demás siguen
    std::vector<u32> sizes;
};

inline u32 aac_bitrate(u32 channels) { return channels * 96000; }
inline u64 aac_frames(u64 frames) { return (frames + 2 * kAacFrame - 1) / kAacFrame; }  // incluye la de arranque

// Reemplaza la pista. Sus tablas quedan en tables y deben ir en m.src desde el desplazamiento at.
void replace_sound(Plan& p, Movie& m, const NewTrack& n, u64 at, std::vector<u8>& tables);

// Ajusta el plan a que su sonido se recodificará y devuelve cuánto cambia el tamaño. Los iPhone graban
// también una versión espacial (APAC) del mismo sonido: Windows no la lee, así que no se conserva.
i64 expect_new_sound(Plan& p);

}  // namespace lc
