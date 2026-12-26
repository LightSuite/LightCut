// Pruebas rápidas sin herramientas externas. Se ejecutan desde la raíz del proyecto.
#include <windows.h>
#include <math.h>
#include <stdio.h>
#include "../core/cli.h"
#include "../core/json.h"
#include "../core/new_sound.h"
#include "../platform/export_job.h"
#include "../ui/strings.h"

using namespace lc;

static int g_fail, g_count;
#define CHECK(x) do { g_count++; if (!(x)) { g_fail++; printf("FALLA %s:%d: %s\n", __FILE__, __LINE__, #x); } } while (0)

static void test_format() {
    CHECK(format_time(17.3, 1, L',') == L"00:17,3");
    CHECK(format_time(3737.04, 2, L'.') == L"1:02:17.04");
    CHECK(format_time(59.9999, 1, L'.') == L"00:59.9");
    CHECK(format_time(16.0 - 1e-9, 1, L',') == L"00:16,0");
    CHECK(format_size(999, L',') == L"999 B");
    CHECK(format_size(1536, L',') == L"1,5 KB");
    CHECK(format_size(5612652882ull, L'.') == L"5.2 GB");
    double t = 0;
    CHECK(parse_time(L"17.3", t) && t > 17.2999 && t < 17.3001);
    CHECK(parse_time(L"1:02:17,5", t) && t == 3737.5);
    CHECK(parse_time(L"2:05", t) && t == 125);
    CHECK(!parse_time(L"", t) && !parse_time(L"1:75", t) && !parse_time(L"abc", t) && !parse_time(L"-3", t) && !parse_time(L"1:2:3:4", t));
    CHECK(to_utf8(L"ñ\xD83D\xDE00") == "\xC3\xB1\xF0\x9F\x98\x80");
    CHECK(to_utf8(std::wstring(1, wchar_t(0xD800))) == "\xEF\xBF\xBD");
    Json j;
    j.open(nullptr, '{').str("a", std::string("x\"\\\n")).number("b", 7).seconds("c", 1.25).close('}');
    CHECK(j.text == "{\"a\":\"x\\\"\\\\\\u000a\",\"b\":7,\"c\":1.250000}");
}

static void test_cli() {
    Cli c;
    CHECK(parse_cli({L"a.mp4"}, c) && !c.automatic);
    CHECK(parse_cli({L"a.mp4", L"--in", L"17.3", L"--out", L"41.7", L"--o", L"b.mp4", L"--exact"}, c) && c.automatic && c.exact && c.output == L"b.mp4");
    CHECK(c.segments.size() == 1 && c.segments[0].in == 17.3 && c.segments[0].out == 41.7);
    CHECK(parse_cli({L"a.mp4", L"--in", L"1", L"--out", L"2", L"--in", L"3", L"b.mp4", L"--out", L"4", L"c.mp4", L"--o", L"d.mp4"}, c));
    CHECK(c.segments.size() == 4 && c.segments[1].out < 0 && c.segments[2].file == 1 && c.segments[2].in == 0 && c.segments[3].file == 2);
    CHECK(!parse_cli({L"a.mp4", L"--in"}, c) && !parse_cli({L"a.mp4", L"--in", L"5", L"--out", L"4"}, c));
    CHECK(parse_cli({L"a.mp4", L"--gain", L"-6,5"}, c) && c.automatic && c.gain == -6.5 && parse_cli({L"a.mp4", L"--gain", L"+30"}, c) && c.gain == 30);
    CHECK(!parse_cli({L"a.mp4", L"--gain", L"31"}, c) && !parse_cli({L"a.mp4", L"--gain", L"x"}, c) && !parse_cli({L"a.mp4", L"--gain"}, c));
    CHECK(!parse_cli({L"--in", L"5"}, c) && !parse_cli({L"a.mp4", L"--nada", L"5"}, c));
}

// Copia de una semilla con la matriz de tkhd girada 90 grados.
static bool write_rotated(const wchar_t* from, const std::wstring& to) {
    FileSource s;
    if (s.open(from) != Err::Ok) return false;
    std::vector<u8> d(size_t(s.size));
    if (!s.read(0, d.data(), d.size())) return false;
    for (size_t i = 0; i + 100 < d.size(); i++) {
        if (memcmp(&d[i], "tkhd", 4)) continue;
        static const u8 turn[20] = {0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0xFF, 0xFF, 0, 0, 0, 0, 0, 0};
        memcpy(&d[i + 4 + 40], turn, sizeof turn);
        break;
    }
    const HANDLE h = CreateFileW(to.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, 0, nullptr);
    DWORD n = 0;
    const bool ok = WriteFile(h, d.data(), DWORD(d.size()), &n, nullptr) && n == d.size();
    CloseHandle(h);
    return ok;
}

static std::vector<std::wstring> files_in(const wchar_t* dir) {
    std::vector<std::wstring> r;
    WIN32_FIND_DATAW f;
    const HANDLE h = FindFirstFileW((std::wstring(dir) + L"\\*.m*").c_str(), &f);
    if (h == INVALID_HANDLE_VALUE) return r;
    do r.push_back(std::wstring(dir) + L"\\" + f.cFileName); while (FindNextFileW(h, &f));
    FindClose(h);
    return r;
}

static size_t count_files(const std::wstring& dir) {
    size_t n = 0;
    WIN32_FIND_DATAW f;
    const HANDLE h = FindFirstFileW((dir + L"\\*").c_str(), &f);
    if (h == INVALID_HANDLE_VALUE) return 0;
    do if (!(f.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) n++; while (FindNextFileW(h, &f));
    FindClose(h);
    return n;
}

struct CancelAt final : Progress {
    bool step(u64, u64) override { return false; }
};

static void test_fragmented() {
    wchar_t tmp[MAX_PATH];
    GetTempPathW(MAX_PATH, tmp);
    const std::wstring dir = std::wstring(tmp) + L"lightcut-frag-" + format_number(GetCurrentProcessId());
    CreateDirectoryW(dir.c_str(), nullptr);
    const std::wstring out = dir + L"\\corte.mp4";
    {
        FileSource s;
        Movie m;
        CHECK(s.open(L"src\\tests\\seeds\\frag.mp4") == Err::Ok && open_movie(s, m) == Err::Ok);
        CHECK(m.tracks.size() == 2 && m.v().fragmented && m.v().count > 0);
        const FileSource* src[] = {&s};
        Plan p;
        CHECK(make_plan({&m}, {{0, 0.7, 1.5}}, {false, false}, p) == Err::Ok);
        CHECK(export_movie(p, src, 1, out, nullptr).err == Err::Ok);
        CHECK(make_plan({&m}, {{0, 0, 1}, {0, 0, 1}}, {false, false}, p) == Err::Ok);
        CHECK(export_movie(p, src, 1, out, nullptr).err == Err::Exists);
    }
    DeleteFileW(out.c_str());

    // Las opciones de OBS, con el audio 0,3 s más tarde: un hueco y una edición "hasta el final".
    const auto open = [&](const wchar_t* path, FileSource& s, Movie& m, Plan& p) {
        CHECK(s.open(path) == Err::Ok && open_movie(s, m) == Err::Ok && m.tracks.size() == 2);
        CHECK(make_plan({&m}, {{0, 0, 60}}, {false, false}, p) == Err::Ok && p.tracks.size() == 2);
        const FileSource* src[] = {&s};
        CHECK(export_movie(p, src, 1, out, nullptr).err == Err::Ok);
        DeleteFileW(out.c_str());
    };
    {
        FileSource s;
        Movie m;
        Plan p;
        open(L"src\\tests\\seeds\\frag_late.mp4", s, m, p);
        CHECK(m.v().count == 60 && !(p.warnings & (kWarnInconsistent | kWarnTrackDropped)));
        CHECK(m.tracks[1].edits.size() == 2 && m.tracks[1].edits[0].media < 0 && m.tracks[1].edits[1].dur == kTimeMax);
    }
    {  // el primer fragmento está en las tablas del moov
        FileSource s;
        Movie m;
        Plan p;
        open(L"src\\tests\\seeds\\frag_moov.mp4", s, m, p);
        CHECK(m.v().listed == 20 && m.v().count == 60 && p.tracks[0].samples == 60);
        // Para la vista previa, las mismas muestras y en el mismo lugar del archivo.
        std::vector<u8> head;
        CHECK(preview_header(m, head) == Err::Ok && head.size() > 100 && !memcmp(&head[4], "ftyp", 4) && !memcmp(&head[head.size() - 4], "mdat", 4));
    }
    {  // el retraso solo está en tfdt, y hay tiempos de composición negativos
        FileSource s;
        Movie m;
        Plan p;
        open(L"src\\tests\\seeds\\frag_tfdt.mp4", s, m, p);
        Run r;
        CHECK(m.v().count == 60 && m.v().min_cts == 0 && sample_at(s, m.v(), 0, r) && r.pts() == 0);
        CHECK(m.tracks[1].first_dts == 48000 * 3 / 10 - 1024);
        CHECK(preview_delay(m, m.v()) == 0);
        const i64 gap = preview_delay(m, m.tracks[1]) - (m.tracks[1].first_dts - rescale(m.v().first_dts, 48000, m.v().timescale));
        CHECK(gap >= -1 && gap <= 1);
    }
    {  // una grabación interrumpida
        const std::wstring part = dir + L"\\cortada.mp4";
        CHECK(CopyFileW(L"src\\tests\\seeds\\frag_late.mp4", part.c_str(), FALSE));
        const HANDLE h = CreateFileW(part.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
        LARGE_INTEGER size;
        CHECK(GetFileSizeEx(h, &size));
        size.QuadPart = size.QuadPart * 6 / 10;
        CHECK(SetFilePointerEx(h, size, nullptr, FILE_BEGIN) && SetEndOfFile(h));
        CloseHandle(h);
        {
            FileSource s;
            Movie m;
            Plan p;
            open(part.c_str(), s, m, p);
            CHECK(m.cut_short && (p.warnings & kWarnCutShort) && m.v().count > 20 && m.v().count < 60);
        }
        DeleteFileW(part.c_str());
    }
    CHECK(RemoveDirectoryW(dir.c_str()));
}

static void test_export() {
    wchar_t tmp[MAX_PATH];
    GetTempPathW(MAX_PATH, tmp);
    const std::wstring dir = std::wstring(tmp) + L"lightcut-test-" + format_number(GetCurrentProcessId());
    CreateDirectoryW(dir.c_str(), nullptr);
    const std::wstring in = dir + L"\\v\x00eddeo #1%.mp4", link = dir + L"\\enlace.mp4", out = dir + L"\\salida.mp4";
    CHECK(CopyFileW(L"src\\tests\\seeds\\avc.mp4", in.c_str(), TRUE));

    {
        FileSource s;
        Movie m;
        CHECK(s.open(in.c_str()) == Err::Ok && open_movie(s, m) == Err::Ok);
        const FileSource* src[] = {&s};
        Plan p;
        CHECK(make_plan({&m}, {{0, 0.7, 1.5}}, {false, false}, p) == Err::Ok);
        CHECK((p.warnings & kWarnStartMoved) && p.segs[0].real_in < 0.7 && !(p.warnings & kWarnHidden));
        CHECK(!start_notice(p.segs[0]).empty());

        // El original jamás se toca, tampoco a través de otro nombre.
        CHECK(export_movie(p, src, 1, in, nullptr).err == Err::SameFile);
        CHECK(CreateHardLinkW(link.c_str(), in.c_str(), nullptr));
        CHECK(export_movie(p, src, 1, link, nullptr).err == Err::SameFile);
        DeleteFileW(link.c_str());

        // Cancelar o fallar no deja temporales.
        CancelAt c;
        CHECK(export_movie(p, src, 1, out, &c).err == Err::Cancelled && count_files(dir) == 1);
        CHECK(export_movie(p, src, 1, dir + L"\\no\\existe.mp4", nullptr).err != Err::Ok && count_files(dir) == 1);

        CHECK(export_movie(p, src, 1, out, nullptr).err == Err::Ok && count_files(dir) == 2);
        CHECK(export_movie(p, src, 1, out, nullptr).err == Err::Exists && count_files(dir) == 2);
        CHECK(free_name(out, L"corte") == dir + L"\\salida (corte).mp4");

        CHECK(make_plan({&m}, {{0, 0.7, 1.5}}, {true, false}, p) == Err::Ok && (p.warnings & kWarnHidden) && p.segs[0].real_in > 0.6);
        CHECK(make_plan({&m}, {{0, 5, 9}}, {false, false}, p) == Err::EmptyRange);
        CHECK(make_plan({&m}, {{0, 0, 0.6}, {0, 0.7, 1.5}}, {false, false}, p) == Err::NoKeyInGap);

        FileSource s2;
        Movie m2;
        JoinDiff d;
        CHECK(s2.open(L"src\\tests\\seeds\\hevc.mp4") == Err::Ok && open_movie(s2, m2) == Err::Ok);
        CHECK(can_join(m, m, d) == Err::Ok);
        CHECK(can_join(m, m2, d) == Err::JoinMismatch && d.what == JoinDiff::VideoCodec && !diff_text(d).empty());
        FileSource s3;
        Movie m3;
        CHECK(s3.open(out.c_str()) == Err::Ok && open_movie(s3, m3) == Err::Ok && can_join(m, m3, d) == Err::Ok);

        // Quitar algo dentro del primer GOP no puede devolver el comienzo otra vez.
        CHECK(make_plan({&m}, {{0, 0, 0.1}, {0, 0.2, 1.5}}, {false, false}, p) == Err::NoKeyInGap);
        CHECK(make_plan({&m}, {{0, 0.7, 1.5}, {0, 0, 0.6}}, {false, false}, p) == Err::Ok);  // reordenar sí vale

        // Subtítulos: tras un empalme siguen a tiempo y ninguno se queda en pantalla.
        const std::wstring text = dir + L"\\texto.mp4";
        {
            FileSource t, o;
            Movie mt, mo;
            const FileSource* ts[] = {&t};
            CHECK(t.open(L"src\\tests\\seeds\\subs.mp4") == Err::Ok && open_movie(t, mt) == Err::Ok);
            const auto starts = [&](const std::vector<Segment>& segs, const std::vector<int>& want_ms) {
                CHECK(make_plan({&mt}, segs, {false, false}, p) == Err::Ok && export_movie(p, ts, 1, text, nullptr).err == Err::Ok);
                CHECK(o.open(text.c_str()) == Err::Ok && open_movie(o, mo) == Err::Ok && mo.tracks.size() == 2);
                const Track& x = mo.tracks[1];
                CHECK(x.count == want_ms.size());
                for (u32 i = 0; i < x.count; i++) {
                    Run r;
                    CHECK(sample_at(o, x, i, r) && abs(int(r.dts * 1000 / x.timescale) - want_ms[i]) <= 1);
                }
                o.close();
                DeleteFileW(text.c_str());
            };
            starts({{0, 0, 2}, {0, 0, 2}}, {0, 200, 700, 900, 1500, 2000, 2200, 2700, 2900});
            starts({{0, 0, 0.6}, {0, 1.0, 2}}, {0, 200, 666});
        }

        const std::wstring turned = dir + L"\\girado.mp4";
        CHECK(write_rotated(L"src\\tests\\seeds\\avc.mp4", turned));
        {
            FileSource s4;
            Movie m4;
            CHECK(s4.open(turned.c_str()) == Err::Ok && open_movie(s4, m4) == Err::Ok);
            CHECK(can_join(m, m4, d) == Err::JoinMismatch && d.what == JoinDiff::Rotation && d.a0 == 0 && d.b0 == 90 && !diff_text(d).empty());
            CHECK(can_join(m4, m4, d) == Err::Ok);
        }
        DeleteFileW(turned.c_str());

        // Navegación: ir y volver un fotograma deja en el mismo sitio.
        const i64 t = FrameNav::frame_at(m, m.end_ticks() / 2), n = FrameNav::step(m, t, 1);
        CHECK(n > t && FrameNav::step(m, n, -1) == t && FrameNav::frame_end(m, t) == n);
        CHECK(FrameNav::key(m, t, 0) <= t && FrameNav::key(m, t, 1) > t);
    }
    DeleteFileW(in.c_str());
    DeleteFileW(out.c_str());
    CHECK(RemoveDirectoryW(dir.c_str()));
}

static void test_damaged() {
    const std::vector<std::wstring> f = files_in(L"src\\tests\\crashes");
    CHECK(f.size() >= 9);
    for (const std::wstring& x : f) {
        FileSource s;
        Movie m;
        Plan p;
        CHECK(s.open(x.c_str()) == Err::Ok);
        const Err e = open_movie(s, m);  // no debe caerse; puede rechazarlo o no
        if (e == Err::Ok) make_plan({&m}, {{0, 0.2, 1.5}}, {false, false}, p);
        else CHECK(error_text(e)[0]);
    }
}

// Archivos pequeños hechos para que el trabajo crezca con el cuadrado de su tamaño.
static void test_slow() {
    for (const std::wstring& x : files_in(L"src\\tests\\slow")) {
        FileSource s;
        Movie m;
        Plan p;
        WriteResult w;
        CHECK(s.open(x.c_str()) == Err::Ok);
        const ULONGLONG t0 = GetTickCount64();
        Err e = open_movie(s, m);
        if (e == Err::Ok) e = make_plan({&m}, {{0, 0, 1e6}}, {false, false}, p);
        if (e == Err::Ok) e = measure(p, w);
        CHECK(e == Err::Ok || e == Err::TooLarge);
        CHECK(GetTickCount64() - t0 < 3000);
    }
}

static void test_sound() {
    const size_t n = 48000;
    const auto run = [&](float gain, float level, std::vector<float>& f) {  // tono grave con golpes
        f.resize(n * 2);
        for (size_t i = 0; i < n; i++)
            for (size_t c = 0; c < 2; c++) f[i * 2 + c] = level * float(sin(double(i) * 0.02 + double(c))) * (i % 9000 < 40 ? 4.0f : 1.0f);
        const std::vector<float> src = f;
        Sound s;
        s.gain(gain);
        s.init(48000, 2);
        for (size_t i = 0; i < n; i += 480) s.process(&f[i * 2], 480);
        float top = 0;
        for (const float v : f) top = max_of(top, float(fabs(v)));
        bool same = true;  // sin picos no se toca: solo sale 144 muestras después
        for (size_t i = 288; i < f.size(); i++) if (fabs(f[i] - src[i - 288] * gain) > 1e-6) same = false;
        const float least = s.limited();
        CHECK(s.limited() == 1);
        return std::vector<float>{top, same ? 1.0f : 0.0f, least};
    };
    std::vector<float> f;
    std::vector<float> r = run(1, 0.2f, f);
    CHECK(r[1] == 1 && r[2] == 1);
    r = run(0.25f, 0.9f, f);
    CHECK(r[1] == 1 && r[2] == 1);
    r = run(31.6f, 0.9f, f);  // +30 dB sobre algo que ya satura
    CHECK(r[0] <= 1.00001f && r[0] > 0.9f && r[2] < 0.1f);
    bool flat = false;  // no recorta: ningún tramo pegado al techo
    for (size_t i = 8; i < f.size() && !flat; i += 2) flat = fabs(f[i]) > 0.999f && f[i] == f[i - 2] && f[i] == f[i - 4] && f[i] == f[i - 6];
    CHECK(!flat);
    Sound s;
    s.init(48000, 1);
    std::vector<float> bad(960, float(NAN));
    bad[3] = float(INFINITY);
    s.process(bad.data(), bad.size());
    bool clean = true;
    for (const float v : bad) if (!isfinite(v)) clean = false;
    CHECK(clean);
}

static double tone(double t) { return 0.4 * sin(t * 2 * 3.14159265358979 * 440) + 0.2 * sin(t * 2 * 3.14159265358979 * 97); }

static void test_resampler() {
    for (const u32 from : {8000u, 22050u, 44100u, 96000u}) {
        const u32 to = from % 11025 ? 48000 : 44100;
        if (from == to) continue;
        Resampler r;
        r.init(from, to, 2);
        std::vector<float> in, out;
        for (u32 i = 0; i < from; i++) { in.push_back(float(tone(double(i) / from))); in.push_back(-in.back()); }
        for (size_t i = 0; i < from; i += 777) r.push(&in[i * 2], min_of<size_t>(777, from - i), out);
        double worst = 0;
        for (size_t i = to / 20; i < out.size() / 2; i++)  // sin adelanto ni retraso
            worst = max_of(worst, max_of(fabs(out[i * 2] - tone(double(i) / to)), fabs(out[i * 2 + 1] + tone(double(i) / to))));
        CHECK(out.size() / 2 > to * 0.98 && out.size() / 2 <= to && worst < 1e-3);
    }
}

// El sonido de cada tramo tiene que caer en su lugar del corte, sin lo que se decodifica de más.
static void test_render() {
    struct Keep final : PcmSink {
        std::vector<i16> v;
        bool pcm(const i16* s, size_t n) override { v.insert(v.end(), s, s + n); return true; }
    };
    FileSource s;
    Movie m;
    CHECK(s.open(L"src\\tests\\seeds\\avc.mp4") == Err::Ok && open_movie(s, m) == Err::Ok);
    Plan p, q;
    CHECK(make_plan({&m}, {{0, 0, 0.5}, {0, 1.0, 1.7}}, {false, false}, p) == Err::Ok && p.tracks.size() == 2);
    std::vector<Slice> slices;
    const OutTrack& t = p.tracks[1];
    CHECK(decode_plan(p, t, q, slices) == Err::Ok && slices.size() == t.pieces.size() && slices.size() == 2 && q.tracks.size() == 1);
    CHECK(slices[1].from > slices[1].at && q.tracks[0].samples > t.samples);  // el segundo empieza antes
    const u32 rate = m.tracks[t.tmpl].timescale;
    const auto run = [&](u32 block, i64 jitter) {
        Keep k;
        SoundRender r;
        CHECK(r.init(p, t, slices, rate, 1, 0.5f, k) == Err::Ok && r.rate() == 48000);
        const i64 all = q.tracks[0].media_dur;
        std::vector<float> f(block);
        for (i64 at = 0; at < all; at += block) {
            for (u32 i = 0; i < block; i++) {
                const i64 x = at + i;
                f[i] = x < slices[1].from && x >= slices[0].from + slices[0].len ? 0.9f : x < slices[1].from ? 0.2f : -0.4f;  // lo que sobra suena fuerte
            }
            CHECK(r.push(rescale(at + (at / block % 3 ? jitter : 0), 10000000, rate), f.data(), block));
        }
        CHECK(r.finish() && k.v.size() == r.frames() && r.frames() == u64(rescale(t.movie_dur, 48000, p.mts)));
        return k.v;
    };
    const std::vector<i16> a = run(1024, 0), b = run(1024, 1024);
    CHECK(a == b);  // los tiempos que van y vienen no mueven nada
    const double media = double(t.edits[0].media) / rate, joint = double(slices[1].at) / rate - media;
    int peak = 0;
    for (const i16 x : a) peak = max_of(peak, abs(int(x)));
    CHECK(peak < 0.24 * 32767);
    CHECK(abs(int(a[size_t((joint - 0.02) * 48000)]) - int(0.1 * 32767)) < 40 && abs(int(a[size_t((joint + 0.02) * 48000)]) + int(0.2 * 32767)) < 40);
}

// Guardar con otro volumen: el video no cambia, el sonido queda en AAC y no sobran archivos.
static void test_new_sound() {
    wchar_t tmp[MAX_PATH];
    GetTempPathW(MAX_PATH, tmp);
    const std::wstring dir = std::wstring(tmp) + L"lightcut-sound-" + format_number(GetCurrentProcessId()), out = dir + L"\\salida.mov";
    CreateDirectoryW(dir.c_str(), nullptr);
    for (const wchar_t* name : {L"src\\tests\\seeds\\avc.mp4", L"src\\tests\\seeds\\iphone.mov"}) {
        FileSource s, o;
        Movie m, n;
        const FileSource* src[] = {&s};
        Plan p;
        CHECK(s.open(name) == Err::Ok && open_movie(s, m) == Err::Ok && make_plan({&m}, {{0, 0, 1.5}}, {false, false}, p) == Err::Ok);
        const size_t before = p.tracks.size();
        const u64 bytes = p.data;
        const i64 growth = expect_new_sound(p);
        const bool phone = p.dropped.size() == 1;
        CHECK(phone == (wcsstr(name, L"iphone") != nullptr) && p.tracks.size() == before - phone && (p.data < bytes) == phone && growth != 0);
        CancelAt c;
        const Err stopped = export_movie(p, src, 1, out, &c, 2).err;
        CHECK(count_files(dir) == 0);
        const ExportResult r = export_movie(p, src, 1, out, nullptr, 2);
        if (r.err == Err::SoundDecode || r.err == Err::SoundEncode) {  // un Windows sin códecs, o una semilla con sonido inventado
            printf("sin recodificar: %ls\n", error_text(r.err));
            CHECK(count_files(dir) == 0);
            continue;
        }
        CHECK(stopped == Err::Cancelled && r.err == Err::Ok && count_files(dir) == 1);
        CHECK(o.open(out.c_str()) == Err::Ok && open_movie(o, n) == Err::Ok && n.tracks.size() == p.tracks.size());
        CHECK(n.v().count == p.tracks[0].samples && n.v().bytes == p.tracks[0].bytes);
        for (const Track& t : n.tracks) if (t.is_audio()) CHECK(t.codec.fourcc == cc("mp4a") && (t.timescale == 48000 || t.timescale == 44100));
        o.close();
        DeleteFileW(out.c_str());
    }
    CHECK(RemoveDirectoryW(dir.c_str()));
}

int main() {
    test_sound();
    test_resampler();
    test_render();
    test_new_sound();
    test_format();
    test_cli();
    test_damaged();
    test_slow();
    test_fragmented();
    test_export();
    printf("%d comprobaciones, %d fallas\n", g_count, g_fail);
    puts(g_fail ? "TEST_FAIL" : "TEST_OK");
    return g_fail != 0;
}
