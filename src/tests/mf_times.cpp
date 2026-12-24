// Muestra qué tiempos entrega Media Foundation: ¿respeta la lista de edición (elst)?
#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <stdio.h>
#include <propvarutil.h>

int wmain(int n, wchar_t** v) {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    MFStartup(MF_VERSION);
    for (int i = 1; i < n; i++) {
        IMFSourceReader* r = nullptr;
        if (FAILED(MFCreateSourceReaderFromURL(v[i], nullptr, &r))) { wprintf(L"%ls: MF no lo abre\n", v[i]); continue; }
        PROPVARIANT d;
        PropVariantInit(&d);
        r->GetPresentationAttribute(DWORD(MF_SOURCE_READER_MEDIASOURCE), MF_PD_DURATION, &d);
        const wchar_t* name = wcsrchr(v[i], L'\\');
        const wchar_t* slash = wcsrchr(v[i], L'/');
        wprintf(L"%-34ls dur %.4f", (name > slash ? name : slash) ? (name > slash ? name : slash) + 1 : v[i], double(d.uhVal.QuadPart) / 1e7);
        const DWORD s[2] = {DWORD(MF_SOURCE_READER_FIRST_VIDEO_STREAM), DWORD(MF_SOURCE_READER_FIRST_AUDIO_STREAM)};
        for (int k = 0; k < 2; k++) {
            if (k) { r->Release(); r = nullptr; if (FAILED(MFCreateSourceReaderFromURL(v[i], nullptr, &r))) break; }
            r->SetStreamSelection(DWORD(MF_SOURCE_READER_ALL_STREAMS), FALSE);
            if (FAILED(r->SetStreamSelection(s[k], TRUE))) continue;
            LONGLONG t, lo = 0, hi = 0;
            int c = 0;
            for (;;) {
                DWORD f = 0;
                IMFSample* x = nullptr;
                if (FAILED(r->ReadSample(s[k], 0, nullptr, &f, &t, &x)) || (f & MF_SOURCE_READERF_ENDOFSTREAM)) break;
                if (!x) continue;
                x->Release();
                if (!c++) { lo = hi = t; }
                if (t < lo) lo = t;
                if (t > hi) hi = t;
            }
            wprintf(L" | %ls n=%d primero %.4f ultimo %.4f", k ? L"audio" : L"video", c, double(lo) / 1e7, double(hi) / 1e7);
        }
        wprintf(L"\n");
        if (r) r->Release();
    }
    MFShutdown();
    return 0;
}
