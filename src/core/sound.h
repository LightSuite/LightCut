// Volumen de entrada y limitador suave: para la vista previa y para guardar con otro volumen.
#pragma once
#include <atomic>
#include <vector>
#include "bytes.h"

namespace lc {

// Limitador de picos con anticipación, adaptado de LightAPO (licencia MIT, ver NOTICE.md).
// Sigue a Geraint Luff, "Designing a straightforward limiter" (2022): mínimo móvil de la ganancia
// permitida, recuperación y medias móviles, con el sonido retrasado lo mismo. La ganancia nunca
// supera la que cada muestra necesita: la salida queda bajo el techo sin recortar la onda.
class Limiter {
public:
    void init(double rate, u32 channels, double ceiling);  // techo lineal; solo aquí se reserva memoria
    void reset();
    void frame(float* f);  // una muestra de cada canal, en el sitio
    double gain() const { return gain_; }
    u32 delay() const { return length_; }

private:
    struct Box {
        std::vector<double> data;
        size_t pos = 0;
        double sum = 0;
        void init(u32 n);
        void reset();
        double push(double x);
    };
    double next(double peak);

    u32 channels_ = 0, length_ = 0, window_ = 0;
    double ceiling_ = 1, release_ = 0, slow_attack_ = 0, slow_release_ = 0;
    std::vector<float> delay_;
    size_t at_ = 0;
    std::vector<i64> min_time_;     // anillo de candidatos con ganancia creciente
    std::vector<double> min_gain_;
    size_t head_ = 0, count_ = 0;
    i64 time_ = 0;
    double fast_ = 1, slow_ = 1, gain_ = 1;
    Box box_[3];
};

// La ventana cambia la ganancia mientras el sonido se procesa en otro hilo.
class Sound {
public:
    void gain(float linear) { want_ = linear; }
    float limited() { return least_.exchange(1.0f); }  // menor ganancia del limitador desde la última consulta
    void init(double rate, u32 channels, double ceiling = 1);
    u32 delay() const { return limiter_.delay(); }
    void reset() { limiter_.reset(); }  // tras un salto: que no suene lo anterior
    void process(float* f, size_t frames);

private:
    std::atomic<float> want_{1.0f}, least_{1.0f};
    float gain_ = 1, glide_ = 1;
    u32 channels_ = 1;
    Limiter limiter_;
};

// Cambia la frecuencia de un sonido continuo sin correrlo en el tiempo (seno cardinal con ventana de Kaiser).
class Resampler {
public:
    void init(u32 from, u32 to, u32 channels);
    void push(const float* f, size_t frames, std::vector<float>& out);  // agrega a out lo que ya se puede calcular

private:
    u32 up_ = 1, down_ = 1, channels_ = 1, half_ = 0, phases_ = 1;
    std::vector<float> taps_, in_;
    size_t at_ = 0;  // muestra de in_ en la que cae la próxima salida
    u32 frac_ = 0;   // y su fracción, en partes de up_
};

}  // namespace lc
