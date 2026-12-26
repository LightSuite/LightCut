#include "auto_mode.h"
#include <math.h>
#include <memory>
#include "app_version.h"
#include "core/json.h"
#include "core/new_sound.h"
#include "platform/export_job.h"
#include "ui/strings.h"

namespace lc {

namespace {

// Escribe en la salida heredada (consola, tubería o archivo). La app es de ventana,
// así que hay que engancharse a la consola que la lanzó.
void print(const std::wstring& s, bool error) {
    static bool attached = false;
    HANDLE h = GetStdHandle(error ? STD_ERROR_HANDLE : STD_OUTPUT_HANDLE);
    if ((!h || h == INVALID_HANDLE_VALUE) && !attached) {
        attached = true;
        AttachConsole(ATTACH_PARENT_PROCESS);
        h = GetStdHandle(error ? STD_ERROR_HANDLE : STD_OUTPUT_HANDLE);
    }
    if (!h || h == INVALID_HANDLE_VALUE) return;
    const std::wstring line = s + L"\r\n";
    DWORD mode, n;
    if (GetConsoleMode(h, &mode)) { WriteConsoleW(h, line.c_str(), DWORD(line.size()), &n, nullptr); return; }
    const std::string u = to_utf8(line);
    WriteFile(h, u.data(), DWORD(u.size()), &n, nullptr);
}

// Abre el informe antes de tocar nada. Solo reemplaza un archivo vacío o un informe anterior:
// una ruta equivocada no puede borrar un video ni otro archivo.
HANDLE open_report(const std::wstring& path) {
    const HANDLE h = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return h;
    static const char mark[] = "{\"lightcut\":\"";
    char head[sizeof mark - 1];
    DWORD n = 0;
    LARGE_INTEGER size, zero = {};
    if (GetFileSizeEx(h, &size) && (!size.QuadPart || (ReadFile(h, head, sizeof head, &n, nullptr) && n == sizeof head && !memcmp(head, mark, n))) &&
        SetFilePointerEx(h, zero, nullptr, FILE_BEGIN))
        return h;
    CloseHandle(h);
    return INVALID_HANDLE_VALUE;
}

bool write_report(HANDLE h, const std::string& text) {
    DWORD n = 0;
    const bool ok = WriteFile(h, text.data(), DWORD(text.size()), &n, nullptr) && n == text.size() && SetEndOfFile(h);
    CloseHandle(h);
    return ok;
}

}  // namespace

int print_usage(const Cli& c, bool ok) {
    if (c.version) { print(L"LightCut " LIGHTCUT_VERSION_WIDE, false); return 0; }
    std::wstring s;
    if (!ok) s = std::wstring(error_text(Err::Usage)) + (c.bad.empty() ? L"" : L" (" + c.bad + L")") + L"\r\n\r\n";
    s += tr(
        L"LightCut.exe video.mp4 --in 17.3 --out 41.7 --o salida.mp4 [--exact] [--json info.json]\r\n\r\n"
        L"  --in, --out        inicio y fin, en segundos o h:mm:ss,d; se pueden repetir\r\n"
        L"  --o                archivo de salida; nunca reemplaza uno existente\r\n"
        L"  --exact            ocultar el sobrante hasta el punto pedido\r\n"
        L"  --strip-metadata   quitar ubicación y datos personales\r\n"
        L"  --gain             cambiar el volumen, de -30 a 30 dB; recodifica solo el sonido\r\n"
        L"  --json             guardar un informe\r\n"
        L"  --dry-run          mostrar qué se haría, sin escribir el video\r\n"
        L"  Varios archivos se unen en el orden dado, cada uno con sus propios --in y --out.\r\n\r\n"
        L"Salida: 0 bien, 1 bien con advertencias, 2 error.",
        L"LightCut.exe video.mp4 --in 17.3 --out 41.7 --o output.mp4 [--exact] [--json info.json]\r\n\r\n"
        L"  --in, --out        start and end, in seconds or h:mm:ss.d; can be repeated\r\n"
        L"  --o                output file; never replaces an existing one\r\n"
        L"  --exact            hide the extra part before the requested point\r\n"
        L"  --strip-metadata   remove location and personal data\r\n"
        L"  --gain             change the volume, from -30 to 30 dB; re-encodes the sound only\r\n"
        L"  --json             save a report\r\n"
        L"  --dry-run          show what would be done without writing the video\r\n"
        L"  Several files are joined in the given order, each with its own --in and --out.\r\n\r\n"
        L"Exit code: 0 ok, 1 ok with warnings, 2 error.");
    print(s, !ok);
    return ok ? 0 : 2;
}

int run_auto(const Cli& c) {
    const size_t n = c.files.size();
    HANDLE report = nullptr;
    if (!c.json.empty() && !c.output.empty() && !lstrcmpiW(full_path(c.json).c_str(), full_path(c.output).c_str())) {
        print(tr(L"El informe JSON y el video no pueden ser el mismo archivo.", L"The JSON report and the video cannot be the same file."), true);
        return 2;
    }
    if (!c.json.empty() && (report = open_report(c.json)) == INVALID_HANDLE_VALUE) {
        print(tr(L"No se puede escribir el informe JSON en esa ruta, o ya hay ahí otro archivo. No se exportó nada.",
                 L"The JSON report cannot be written to that path, or another file is already there. Nothing was exported."), true);
        return 2;
    }
    std::unique_ptr<FileSource[]> src(new FileSource[n]);
    std::unique_ptr<Movie[]> movies(new Movie[n]);
    std::vector<const FileSource*> handles;
    std::vector<Movie*> list;
    Err err = Err::Ok;
    size_t failed = 0;
    for (size_t i = 0; i < n && err == Err::Ok; i++) {
        failed = i;
        err = src[i].open(c.files[i].c_str());
        if (err == Err::Ok) err = open_movie(src[i], movies[i]);
        handles.push_back(&src[i]);
        list.push_back(&movies[i]);
    }

    Plan plan;
    std::wstring dest;
    ExportResult res;
    if (err == Err::Ok) {
        std::vector<Segment> segs;
        for (const CliSegment& s : c.segments)
            segs.push_back({s.file, s.in, s.out < 0 ? list[s.file]->seconds(list[s.file]->end_ticks()) : s.out});
        err = make_plan(list, segs, {c.exact, c.strip}, plan);
        failed = plan.diff.file;
    }
    const i64 growth = err == Err::Ok && c.gain != 0 ? expect_new_sound(plan) : 0;
    if (err == Err::Ok) {
        failed = n;  // desde aquí el problema es del destino, no de un archivo de entrada
        const std::wstring first = full_path(c.files[0]);
        dest = c.output.empty() ? free_name(first, n > 1 ? tr(L"unido", L"joined") : tr(L"corte", L"cut")) : full_path(c.output);
        if (c.dry_run) {
            WriteResult w;
            err = measure(plan, w);
            res.bytes = u64(i64(w.total) + growth);
        } else {
            res = export_movie(plan, handles.data(), n, dest, nullptr, float(pow(10, c.gain / 20)));
            err = res.err;
        }
    }

    std::vector<std::wstring> notes;
    if (err == Err::Ok) {
        for (const SegInfo& s : plan.segs) {
            const std::wstring t = start_notice(s);
            if (!t.empty()) notes.push_back(t);
        }
        for (const std::wstring& t : warning_texts(plan)) notes.push_back(t);
    }
    // Lo que el usuario pidió expresamente (--exact, unir) se informa, pero no es advertencia.
    const u32 serious = plan.warnings & ~((c.exact ? u32(kWarnHidden) : 0u) | u32(kWarnJoinMeta));
    int code = err != Err::Ok ? 2 : serious ? 1 : 0;

    std::wstring message = error_text(err);
    if (err == Err::JoinMismatch) message += L" " + diff_text(plan.diff);
    if (err != Err::Ok && n > 1 && failed < n) message += L" (" + c.files[failed] + L")";

    if (report) {
        Json j;
        j.open(nullptr, '{').str("lightcut", std::string(LIGHTCUT_VERSION_ANSI)).number("code", u64(code)).str("error", std::string(err == Err::Ok ? "" : error_code(err)));
        j.str("message", message).number("win32", res.win32);
        j.open("input", '[');
        for (const std::wstring& f : c.files) j.str(nullptr, full_path(f));
        j.close(']').str("output", err == Err::Ok ? dest : std::wstring());
        j.boolean("exact", c.exact).boolean("stripped", c.strip).boolean("dry_run", c.dry_run).seconds("gain", c.gain);
        j.open("segments", '[');
        for (size_t i = 0; i < plan.segs.size(); i++) {
            const SegInfo& s = plan.segs[i];
            j.open(nullptr, '{').number("file", c.segments[i].file).seconds("requested_in", s.want_in).seconds("requested_out", s.want_out);
            j.seconds("start", s.real_in).seconds("end", s.real_out).seconds("data_start", s.key_in).close('}');
        }
        j.close(']').seconds("duration", plan.seconds()).number("bytes", err == Err::Ok ? res.bytes : 0).number("estimate", plan.estimate);
        j.number("tracks", plan.tracks.size()).open("warnings", '[');
        for (const std::wstring& t : notes) j.str(nullptr, t);
        j.close(']').open("lost_tracks", '[');
        for (const u32 h : plan.dropped) j.str(nullptr, fourcc_text(h));
        j.close(']').close('}');
        j.text += "\n";
        if (!write_report(report, j.text)) {
            print(tr(L"No se pudo escribir el informe JSON.", L"The JSON report could not be written."), true);
            code = max_of(code, 1);
        }
    }
    if (err != Err::Ok) { print(message, true); return 2; }
    print((c.dry_run ? std::wstring(tr(L"Se crearía: ", L"Would create: ")) : std::wstring()) + dest + L"  " +
              format_time(plan.seconds(), 1, decimal_point()) + L"  " + format_size(res.bytes, decimal_point()), false);
    for (const std::wstring& t : notes) print(L"- " + t, false);
    return code;
}

}  // namespace lc
