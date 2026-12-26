// Escribe la salida: índice al principio y datos copiados sin tocar.
#pragma once
#include "mp4_plan.h"

namespace lc {

struct WriteResult {
    u64 total = 0;     // bytes escritos
    u64 data_off = 0;  // inicio de los datos dentro de mdat
};

// Tamaño exacto de la salida, sin escribir nada.
Err measure(const Plan& p, WriteResult& r, Progress* progress = nullptr);
Err write_movie(const Plan& p, Sink& out, Progress* progress, WriteResult& r);

// Índice normal para un fragmentado: seguido del archivo entero, forma un MP4 corriente sin copiar
// nada. Es para la vista previa: Windows no sabe moverse bien dentro de un fragmentado.
Err preview_header(Movie& m, std::vector<u8>& head);

// Lo mismo con las pistas de un plan cualquiera: detrás van todos sus archivos, seguidos.
Err joined_header(Plan& p, std::vector<u8>& head);

// Relee la salida y la compara muestra a muestra con el plan. where: línea de la
// comprobación que falló, para diagnóstico.
Err validate_output(const Plan& p, Source& out, int* where = nullptr);

}  // namespace lc
