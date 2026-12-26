#include "cli.h"
#include "format.h"

namespace lc {

bool parse_cli(const std::vector<std::wstring>& args, Cli& c) {
    c = Cli();
    std::vector<int> open;  // por archivo: segmento con inicio pero sin fin, o -1
    for (size_t i = 0; i < args.size(); i++) {
        const std::wstring& a = args[i];
        const auto fail = [&] { c.bad = a; return false; };
        if (a.compare(0, 2, L"--") != 0) {
            if (a.empty()) return fail();
            c.files.push_back(a);
            open.push_back(-1);
            continue;
        }
        if (a == L"--help") { c.help = true; continue; }
        if (a == L"--version") { c.version = true; continue; }
        c.automatic = true;
        if (a == L"--exact") { c.exact = true; continue; }
        if (a == L"--strip-metadata") { c.strip = true; continue; }
        if (a == L"--dry-run") { c.dry_run = true; continue; }
        if (i + 1 >= args.size()) return fail();
        const std::wstring& v = args[++i];
        if (a == L"--o") { c.output = v; continue; }
        if (a == L"--json") { c.json = v; continue; }
        if (a == L"--gain") {
            const bool down = !v.empty() && v[0] == L'-', sign = down || (!v.empty() && v[0] == L'+');
            if (!parse_time(v.c_str() + sign, c.gain) || c.gain > 30) return fail();
            if (down) c.gain = -c.gain;
            continue;
        }
        if (a != L"--in" && a != L"--out") return fail();
        double t;
        if (c.files.empty() || !parse_time(v.c_str(), t)) return fail();
        const u32 f = u32(c.files.size() - 1);
        if (a == L"--in") {
            c.segments.push_back({f, t, -1});
            open[f] = int(c.segments.size() - 1);
        } else {
            if (open[f] < 0) { c.segments.push_back({f, 0, -1}); open[f] = int(c.segments.size() - 1); }
            CliSegment& s = c.segments[size_t(open[f])];
            if (t <= s.in) return fail();
            s.out = t;
            open[f] = -1;
        }
    }
    if (!c.automatic) return true;
    if (c.files.empty()) return false;
    // Los archivos sin segmentos entran completos, en su lugar.
    std::vector<CliSegment> all;
    for (u32 f = 0; f < c.files.size(); f++) {
        const size_t before = all.size();
        for (const CliSegment& s : c.segments)
            if (s.file == f) all.push_back(s);
        if (all.size() == before) all.push_back({f, 0, -1});
    }
    c.segments.swap(all);
    return true;
}

}  // namespace lc
