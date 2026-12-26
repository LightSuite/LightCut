// Procesa el sonido de la vista previa dentro de Media Foundation.
#pragma once
#include "../core/sound.h"

struct IUnknown;

namespace lc {

// Devuelve el efecto con una referencia; sound vale mientras se conserve.
IUnknown* make_sound_effect(Sound*& sound);

}  // namespace lc
