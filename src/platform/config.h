// Preferencias en %APPDATA%\LightCut\config.ini.
#pragma once
#include <windows.h>

namespace lc {

struct Config {
    int lang = 0;   // 0 sistema, 1 español, 2 inglés
    int theme = 0;  // 0 sistema, 1 claro, 2 oscuro
    int exact = 0, strip = 0, loop = 0;
    int apply = 0;  // guardar con el volumen de entrada: recodifica el sonido
    int volume = 100;
    int w = 0, h = 0, maximized = 0;  // tamaño en DIP
};

void load_config(Config& c);
void save_config(const Config& c);

}  // namespace lc
