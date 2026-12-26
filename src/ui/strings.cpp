#include "strings.h"
#include "../core/format.h"

namespace lc {

Lang g_lang = Lang::Es;

const wchar_t* error_text(Err e) {
    switch (e) {
    case Err::Ok: return L"";
    case Err::Read: return tr(L"No se pudo leer el archivo. Comprueba que el disco siga conectado.", L"The file could not be read. Check that the drive is still connected.");
    case Err::NotMp4: return tr(L"Este archivo no es MP4, MOV ni M4V. MKV y AVI todavía no se admiten.", L"This file is not MP4, MOV or M4V. MKV and AVI are not supported yet.");
    case Err::NoIndex: return tr(L"El video está incompleto: le falta el índice. Suele pasar si la grabación o la copia se interrumpió.", L"The video is incomplete: its index is missing. This usually means the recording or copy was interrupted.");
    case Err::Corrupt: return tr(L"El índice del video está dañado y no se puede cortar con seguridad.", L"The video index is damaged, so it cannot be cut safely.");
    case Err::Fragmented: return tr(L"El MP4 fragmentado está dañado o no tiene muestras que se puedan leer.", L"This fragmented MP4 is damaged or has no readable samples.");
    case Err::Encrypted: return tr(L"El video está protegido y no se puede cortar.", L"The video is protected and cannot be cut.");
    case Err::External: return tr(L"El video guarda sus datos en otro archivo y no se puede cortar.", L"The video keeps its data in another file, so it cannot be cut.");
    case Err::CompressedIndex: return tr(L"El video usa un índice comprimido antiguo que no se admite.", L"The video uses an old compressed index that is not supported.");
    case Err::NoVideo: return tr(L"El archivo no contiene video.", L"The file contains no video.");
    case Err::EditRate: return tr(L"El video usa una edición con cambio de velocidad y no se admite.", L"The video uses an edit with speed changes, which is not supported.");
    case Err::LegacyAudio: return tr(L"El audio usa un formato antiguo de QuickTime que no se admite.", L"The audio uses an old QuickTime format that is not supported.");
    case Err::TooLarge: return tr(L"El índice del video supera los límites admitidos.", L"The video index exceeds the supported limits.");
    case Err::EmptyRange: return tr(L"La parte elegida no contiene ningún fotograma.", L"The selected part contains no frames.");
    case Err::DataMissing: return tr(L"El archivo está incompleto: faltan datos de la parte elegida.", L"The file is incomplete: data for the selected part is missing.");
    case Err::NoKeyInGap: return tr(L"No hay ningún fotograma clave dentro de lo que quieres quitar. Amplía esa parte.", L"There is no keyframe inside the part you want to remove. Make that part longer.");
    case Err::NoCleanJoin: return tr(L"Cerca de ahí no hay un punto donde este video se pueda empalmar sin recodificar. Sí puedes cortar solo el comienzo o el final.", L"There is no nearby point where this video can be joined without re-encoding. You can still trim just the beginning or the end.");
    case Err::JoinMismatch: return tr(L"Los videos no se pueden unir sin recodificar.", L"The videos cannot be joined without re-encoding.");
    case Err::Write: return tr(L"No se pudo escribir el archivo nuevo. El original no cambió.", L"The new file could not be written. The original was not changed.");
    case Err::Cancelled: return tr(L"Cancelado. No se guardó nada.", L"Cancelled. Nothing was saved.");
    case Err::Validate: return tr(L"La comprobación final falló y el archivo nuevo se descartó. El original no cambió.", L"The final check failed and the new file was discarded. The original was not changed.");
    case Err::Internal: return tr(L"Error interno de LightCut. El original no cambió.", L"LightCut internal error. The original was not changed.");
    case Err::SoundDecode: return tr(L"Windows no puede leer el sonido de este video para cambiarle el volumen. Desmarca esa opción para guardarlo tal cual.", L"Windows cannot read this video's sound to change its volume. Clear that option to save it as is.");
    case Err::SoundFormat: return tr(L"El sonido tiene una cantidad de canales que Windows no puede recodificar. Desmarca la opción de volumen para guardarlo tal cual.", L"The sound has a number of channels that Windows cannot re-encode. Clear the volume option to save it as is.");
    case Err::SoundEncode: return tr(L"Windows no pudo recodificar el sonido. Desmarca la opción de volumen para guardarlo tal cual.", L"Windows could not re-encode the sound. Clear the volume option to save it as is.");
    case Err::OpenFail: return tr(L"No se pudo abrir el archivo. Puede que otro programa lo esté usando.", L"The file could not be opened. Another program may be using it.");
    case Err::SameFile: return tr(L"El destino es el video original. Elige otro nombre.", L"The destination is the original video. Choose another name.");
    case Err::Exists: return tr(L"Ya existe un archivo con ese nombre. Elige otro; LightCut nunca reemplaza archivos.", L"A file with that name already exists. Choose another one; LightCut never replaces files.");
    case Err::NoSpace: return tr(L"No hay espacio suficiente en el disco de destino.", L"There is not enough space on the destination drive.");
    case Err::Fat32: return tr(L"El disco de destino usa FAT32 y no admite archivos de más de 4 GB. Elige otro disco.", L"The destination drive uses FAT32, which cannot hold files over 4 GB. Choose another drive.");
    case Err::CreateFail: return tr(L"No se puede escribir en esa carpeta. Elige otra.", L"That folder is not writable. Choose another one.");
    case Err::RenameFail: return tr(L"No se pudo dar el nombre final al archivo nuevo.", L"The new file could not be given its final name.");
    case Err::Usage: return tr(L"Argumentos incorrectos. Usa --help para ver las opciones.", L"Invalid arguments. Use --help to see the options.");
    case Err::Count: break;
    }
    return L"";
}

const char* error_code(Err e) {
    static const char* const names[] = {
        "ok", "read", "not_mp4", "no_index", "corrupt", "fragmented", "encrypted", "external_data", "compressed_index",
        "no_video", "edit_rate", "legacy_audio", "too_large", "empty_range", "data_missing", "no_key_in_gap",
        "no_clean_join", "join_mismatch", "write", "cancelled", "validate", "internal", "sound_decode", "sound_format", "sound_encode", "open", "same_file", "exists",
        "no_space", "fat32", "create", "rename", "usage"};
    static_assert(sizeof names / sizeof *names == size_t(Err::Count), "falta un código");
    return e < Err::Count ? names[size_t(e)] : "?";
}

std::wstring codec_name(u32 f) {
    switch (f) {
    case cc("avc1"): case cc("avc3"): return L"H.264";
    case cc("hvc1"): case cc("hev1"): case cc("dvh1"): case cc("dvhe"): return L"HEVC";
    case cc("av01"): return L"AV1";
    case cc("vp09"): return L"VP9";
    case cc("mp4v"): return L"MPEG-4";
    case cc("jpeg"): case cc("mjpa"): return L"MJPEG";
    case cc("apch"): case cc("apcn"): case cc("apcs"): case cc("apco"): case cc("ap4h"): case cc("ap4x"): return L"ProRes";
    case cc("mp4a"): return L"AAC";
    case cc("ac-3"): return L"AC-3";
    case cc("ec-3"): return L"E-AC-3";
    }
    std::wstring r;
    for (const char c : fourcc_text(f)) r += wchar_t(c);
    return r;
}

std::wstring track_kind(u32 h) {
    switch (h) {
    case cc("vide"): return tr(L"video secundario", L"secondary video");
    case cc("soun"): return tr(L"audio", L"audio");
    case cc("apac"): return tr(L"la versión espacial del sonido", L"the spatial version of the sound");
    case cc("tmcd"): return tr(L"código de tiempo", L"timecode");
    case cc("text"): case cc("sbtl"): case cc("subt"): case cc("clcp"): return tr(L"subtítulos", L"subtitles");
    case cc("meta"): return tr(L"datos de la cámara", L"camera data");
    case cc("fdsc"): return tr(L"datos internos de reparación de GoPro", L"internal GoPro repair data");
    }
    return tr(L"datos auxiliares", L"auxiliary data");
}

static std::wstring pair(u32 a, const wchar_t* sep, u32 b) { return format_number(a) + sep + format_number(b); }

std::wstring diff_text(const JoinDiff& d) {
    std::wstring what, x, y;
    switch (d.what) {
    case JoinDiff::None: return L"";
    case JoinDiff::VideoCodec: what = tr(L"El códec de video es distinto", L"The video codec differs"); x = codec_name(d.a0); y = codec_name(d.b0); break;
    case JoinDiff::Size: what = tr(L"La resolución es distinta", L"The resolution differs"); x = pair(d.a0, L"×", d.a1); y = pair(d.b0, L"×", d.b1); break;
    case JoinDiff::Rotation: {
        what = tr(L"La orientación es distinta", L"The orientation differs");
        const auto turn = [](u32 a) { return a < 360 ? format_number(a) + L"°" : std::wstring(tr(L"en espejo", L"mirrored")); };
        x = turn(d.a0);
        y = turn(d.b0);
        break;
    }
    case JoinDiff::VideoConfig: return tr(L"El video se grabó con otra configuración (perfil, color o ajustes del codificador).", L"The video was recorded with a different configuration (profile, color or encoder settings).");
    case JoinDiff::AudioCount: what = tr(L"La cantidad de pistas de audio es distinta", L"The number of audio tracks differs"); x = format_number(d.a0); y = format_number(d.b0); break;
    case JoinDiff::AudioCodec: what = tr(L"El códec de audio es distinto", L"The audio codec differs"); x = codec_name(d.a0); y = codec_name(d.b0); break;
    case JoinDiff::AudioFormat: what = tr(L"El formato de audio es distinto", L"The audio format differs"); x = pair(d.a0, tr(L" Hz, canales: ", L" Hz, channels: "), d.a1); y = pair(d.b0, tr(L" Hz, canales: ", L" Hz, channels: "), d.b1); break;
    case JoinDiff::AudioConfig: return tr(L"El audio se grabó con otra configuración.", L"The audio was recorded with a different configuration.");
    }
    return what + L": " + x + tr(L" en el primero, ", L" in the first, ") + y + tr(L" en este.", L" in this one.");
}

std::vector<std::wstring> warning_texts(const Plan& p) {
    std::vector<std::wstring> r;
    if (p.warnings & kWarnEndMoved)
        r.push_back(tr(L"El corte del medio termina unos fotogramas después de lo pedido.", L"The middle cut ends a few frames later than requested."));
    if (p.warnings & kWarnHidden) {
        r.push_back(tr(L"Algunos reproductores pueden ignorar el inicio exacto y mostrar el anterior.", L"Some players may ignore the exact start and show the earlier one."));
        r.push_back(tr(L"Lo oculto sigue dentro del archivo: no sirve para borrar algo privado.", L"The hidden part is still inside the file: do not use this to delete something private."));
    }
    if (!p.dropped.empty()) {
        std::wstring s = tr(L"Se perderá: ", L"This will be lost: ");
        for (size_t i = 0; i < p.dropped.size(); i++) {
            const std::wstring k = track_kind(p.dropped[i]);
            if (s.find(k) != std::wstring::npos) continue;
            if (i) s += L", ";
            s += k;
        }
        r.push_back(s + L".");
    }
    if (p.warnings & kWarnOutside) r.push_back(tr(L"Hay sonido o texto antes o después del video, y esa parte no se copia.", L"There is sound or text before or after the video, and that part is not copied."));
    if (p.warnings & kWarnSilence) r.push_back(tr(L"Tras una unión faltará parte del sonido: su códec no permite retomarlo antes.", L"Some sound will be missing after a join: its codec cannot resume sooner."));
    if (p.warnings & kWarnTables) r.push_back(tr(L"Se perderán tablas auxiliares del índice; el video y el audio no cambian.", L"Auxiliary index tables will be lost; video and audio are unchanged."));
    if (p.warnings & kWarnTopMeta) r.push_back(tr(L"Se perderán metadatos externos al índice del video.", L"Metadata stored outside the video index will be lost."));
    if (p.warnings & kWarnInconsistent) r.push_back(tr(L"El índice original tiene tablas que no coinciden; se usa solo lo que es seguro.", L"The original index has mismatched tables; only the safe part is used."));
    if (p.warnings & kWarnCutShort) r.push_back(tr(L"La grabación se interrumpió y le falta el final; se usa lo que llegó a guardarse.", L"The recording was interrupted and its end is missing; what was saved is used."));
    if (p.warnings & kWarnEdits) r.push_back(tr(L"Una pista usa una edición compleja y no se copiará completa.", L"One track uses a complex edit and will not be copied in full."));
    if (p.warnings & kWarnJoinMeta) r.push_back(tr(L"La fecha, la ubicación y el título salen del primer video.", L"Date, location and title come from the first video."));
    return r;
}

std::wstring start_notice(const SegInfo& s) {
    const double d = s.real_in - s.want_in;
    if (d < 0.0005 && d > -0.0005) return L"";
    int dec = 1;
    std::wstring a, b;
    for (; dec <= 3; dec++) {
        a = format_time(s.want_in, dec, decimal_point());
        b = format_time(s.real_in, dec, decimal_point());
        if (a != b) break;
    }
    if (a == b) return L"";
    return std::wstring(tr(L"Pediste ", L"You asked for ")) + a + tr(L"; empezará en ", L"; it will start at ") + b + L".";
}

}  // namespace lc
