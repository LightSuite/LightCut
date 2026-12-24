#include <windows.h>
#include <objbase.h>
#include <shellapi.h>
#include "auto_mode.h"
#include "ui/main_window.h"

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int) {
    using namespace lc;
    SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32);  // no cargar DLL de la carpeta del programa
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

    if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE))) return 2;
    int code = 2;
    {
        MainWindow w;
        if (w.create(inst, cli.files)) {
            MSG m;
            while (GetMessageW(&m, nullptr, 0, 0) > 0) {
                TranslateMessage(&m);
                DispatchMessageW(&m);
            }
            code = int(m.wParam);
        }
    }
    CoUninitialize();
    return code;
}
