#include <windows.h>
#include <shellapi.h>
#include "auto_mode.h"
#include "ui/strings.h"

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    using namespace lc;
    g_lang = PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_SPANISH ? Lang::Es : Lang::En;
    int n = 0;
    std::vector<std::wstring> args;
    if (wchar_t** v = CommandLineToArgvW(GetCommandLineW(), &n)) {
        for (int i = 1; i < n; i++) args.push_back(v[i]);
        LocalFree(v);
    }
    Cli cli;
    const bool ok = parse_cli(args, cli);
    if (!ok || cli.help || cli.version) return print_usage(cli, ok);
    if (cli.automatic) return run_auto(cli);
    return 0;
}
