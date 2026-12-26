#include "export_job.h"
#include "sound_encoder.h"

namespace lc {

std::wstring full_path(const std::wstring& path) {
    const DWORD n = GetFullPathNameW(path.c_str(), 0, nullptr, nullptr);
    if (!n) return path;
    std::wstring r(n, L'\0');
    const DWORD got = GetFullPathNameW(path.c_str(), n, &r[0], nullptr);
    if (got >= n) return path;
    r.resize(got);
    return r;
}

std::wstring folder_of(const std::wstring& path) {
    const size_t at = path.find_last_of(L"\\/");
    if (at == std::wstring::npos) return L".";
    return path.substr(0, at + 1);
}

std::wstring free_name(const std::wstring& source, const wchar_t* suffix) {
    const size_t slash = source.find_last_of(L"\\/");
    size_t dot = source.find_last_of(L'.');
    if (dot == std::wstring::npos || (slash != std::wstring::npos && dot < slash)) dot = source.size();
    const std::wstring stem = source.substr(0, dot) + L" (" + suffix, ext = source.substr(dot);
    for (int i = 1; i < 10000; i++) {
        std::wstring r = stem;
        if (i > 1) {
            wchar_t n[16];
            wsprintfW(n, L" %d", i);
            r += n;
        }
        r += L")" + ext;
        if (GetFileAttributesW(r.c_str()) == INVALID_FILE_ATTRIBUTES) return r;
    }
    return stem + L")" + ext;
}

static bool same_file(HANDLE a, HANDLE b) {
    FILE_ID_INFO x, y;
    if (GetFileInformationByHandleEx(a, FileIdInfo, &x, sizeof x) && GetFileInformationByHandleEx(b, FileIdInfo, &y, sizeof y))
        return x.VolumeSerialNumber == y.VolumeSerialNumber && !memcmp(&x.FileId, &y.FileId, sizeof x.FileId);
    BY_HANDLE_FILE_INFORMATION u, v;
    return GetFileInformationByHandle(a, &u) && GetFileInformationByHandle(b, &v) &&
           u.dwVolumeSerialNumber == v.dwVolumeSerialNumber && u.nFileIndexHigh == v.nFileIndexHigh &&
           u.nFileIndexLow == v.nFileIndexLow;
}

Err check_destination(const Plan&, const FileSource* const* sources, size_t n, const std::wstring& dest, u64 total) {
    // Sin pedir acceso de lectura, para detectar también enlaces al original.
    const HANDLE h = CreateFileW(dest.c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                 OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (h != INVALID_HANDLE_VALUE) {
        bool same = false;
        for (size_t i = 0; i < n; i++) same |= same_file(h, sources[i]->handle());
        CloseHandle(h);
        return same ? Err::SameFile : Err::Exists;
    }
    if (GetFileAttributesW(dest.c_str()) != INVALID_FILE_ATTRIBUTES) return Err::Exists;
    const std::wstring dir = folder_of(dest);
    ULARGE_INTEGER avail;
    // Margen: la reserva se redondea al clúster y el sistema necesita aire.
    if (GetDiskFreeSpaceExW(dir.c_str(), &avail, nullptr, nullptr) && avail.QuadPart < total + (16u << 20)) return Err::NoSpace;
    wchar_t root[MAX_PATH + 1], fs[32];
    if (total > 0xFFFFFFFFull && GetVolumePathNameW(dir.c_str(), root, MAX_PATH) &&
        GetVolumeInformationW(root, nullptr, 0, nullptr, nullptr, nullptr, fs, 32) && !wcsncmp(fs, L"FAT", 3))
        return Err::Fat32;
    return Err::Ok;
}

// Un antivirus puede retener un instante el archivo recién cerrado.
template <class F> static bool insist(F action) {
    for (int k = 0;; k++) {
        if (action()) return true;
        const DWORD e = GetLastError();
        if (k == 20 || (e != ERROR_SHARING_VIOLATION && e != ERROR_ACCESS_DENIED)) { SetLastError(e); return false; }
        Sleep(50);
    }
}

ExportResult export_movie(const Plan& p, const FileSource* const* sources, size_t n, const std::wstring& dest, Progress* progress) {
    ExportResult r;
    WriteResult w;
    if ((r.err = measure(p, w, progress)) != Err::Ok) return r;
    if ((r.err = check_destination(p, sources, n, dest, w.total)) != Err::Ok) return r;

    FileSink sink;
    std::wstring tmp;
    for (DWORD k = 0; k < 16; k++) {
        tmp = temp_name(folder_of(dest), k);
        r.err = sink.create(tmp.c_str(), w.total);
        r.win32 = sink.error();
        if (r.err != Err::CreateFail || r.win32 != ERROR_FILE_EXISTS) break;
    }
    if (r.err != Err::Ok) return r;

    r.err = write_movie(p, sink, progress, w);
    if (r.err != Err::Ok) {
        r.win32 = sink.error();
        if (r.err == Err::Write && r.win32 == ERROR_DISK_FULL) r.err = Err::NoSpace;
        return r;  // el destructor del sink borra el temporal
    }
    if (!sink.finish()) { r.err = Err::Write; r.win32 = sink.error(); return r; }

    FileSource check;
    r.err = insist([&] { return check.open(tmp.c_str()) == Err::Ok; }) ? Err::Ok : Err::OpenFail;
    if (r.err == Err::Ok) r.err = validate_output(p, check);
    r.bytes = check.size;
    check.close();
    if (r.err == Err::Ok && progress && !progress->step(p.data, p.data)) r.err = Err::Cancelled;
    if (r.err == Err::Ok && !insist([&] { return MoveFileExW(tmp.c_str(), dest.c_str(), MOVEFILE_WRITE_THROUGH) != 0; })) {
        r.win32 = GetLastError();
        r.err = r.win32 == ERROR_ALREADY_EXISTS || r.win32 == ERROR_FILE_EXISTS ? Err::Exists : Err::RenameFail;
    }
    if (r.err != Err::Ok) insist([&] { return DeleteFileW(tmp.c_str()) != 0; });
    return r;
}

ExportResult export_movie(Plan p, const FileSource* const* sources, size_t n, const std::wstring& dest, Progress* progress, float gain) {
    if (gain == 1) return export_movie(p, sources, n, dest, progress);
    ExportResult r;
    if ((r.err = check_destination(p, sources, n, dest, p.estimate)) != Err::Ok) return r;
    NewSound sound;
    if (progress) progress->sound = true;
    r.err = sound.apply(p, sources, folder_of(dest), gain, progress);
    if (progress) progress->sound = false;
    r.win32 = sound.error();
    return r.err == Err::Ok ? export_movie(p, sources, n, dest, progress) : r;
}

}  // namespace lc
