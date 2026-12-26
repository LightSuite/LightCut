// Exportación segura: temporal en la carpeta de destino, validación y renombrado.
#pragma once
#include <string>
#include "../core/mp4_writer.h"
#include "file.h"

namespace lc {

struct ExportResult {
    Err err = Err::Ok;
    DWORD win32 = 0;
    u64 bytes = 0;
};

// Destino imposible (original, ya existe, sin espacio, FAT32), antes de escribir nada.
Err check_destination(const Plan& p, const FileSource* const* sources, size_t n, const std::wstring& dest, u64 total);
ExportResult export_movie(const Plan& p, const FileSource* const* sources, size_t n, const std::wstring& dest, Progress* progress);
// gain distinto de 1: recodifica el sonido con ese volumen; el video se copia igual.
ExportResult export_movie(Plan p, const FileSource* const* sources, size_t n, const std::wstring& dest, Progress* progress, float gain);

std::wstring full_path(const std::wstring& path);
std::wstring folder_of(const std::wstring& path);
// "carpeta\video.mp4" -> "carpeta\video <sufijo>.mp4", con número si ya existe.
std::wstring free_name(const std::wstring& source, const wchar_t* suffix);

}  // namespace lc
