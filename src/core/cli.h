// Interpretación de la línea de comandos del modo automático.
#pragma once
#include <string>
#include <vector>
#include "bytes.h"

namespace lc {

struct CliSegment {
    u32 file = 0;
    double in = 0, out = -1;  // out < 0: hasta el final
};

struct Cli {
    bool automatic = false;  // false: abrir la ventana
    bool help = false, version = false;
    bool exact = false, strip = false, dry_run = false;
    double gain = 0;  // dB; 0 = copiar el sonido
    std::vector<std::wstring> files;
    std::vector<CliSegment> segments;  // completado: todo archivo tiene al menos uno
    std::wstring output, json;
    std::wstring bad;  // argumento que no se entendió
};

// args sin el nombre del programa. Devuelve false si hay un argumento inválido.
bool parse_cli(const std::vector<std::wstring>& args, Cli& out);

}  // namespace lc
