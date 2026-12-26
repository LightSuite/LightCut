#include "file.h"

namespace lc {

Err FileSource::open(const wchar_t* path) {
    close();
    // Nadie puede modificarlo mientras está abierto: el índice leído sigue siendo válido.
    h_ = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                     FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (h_ == INVALID_HANDLE_VALUE) return Err::OpenFail;
    LARGE_INTEGER n;
    if (GetFileType(h_) != FILE_TYPE_DISK || !GetFileSizeEx(h_, &n)) { close(); return Err::OpenFail; }
    size = u64(n.QuadPart);
    return Err::Ok;
}

bool FileSource::share(const FileSource& o) {
    close();
    const HANDLE me = GetCurrentProcess();
    if (!DuplicateHandle(me, o.h_, me, &h_, 0, FALSE, DUPLICATE_SAME_ACCESS)) { h_ = INVALID_HANDLE_VALUE; return false; }
    size = o.size;
    return true;
}

void FileSource::close() {
    if (h_ != INVALID_HANDLE_VALUE) CloseHandle(h_);
    h_ = INVALID_HANDLE_VALUE;
    size = 0;
}

bool FileSource::read(u64 off, void* dst, size_t n) {
    if (off > size || n > size - off) return false;
    u8* p = static_cast<u8*>(dst);
    while (n) {
        OVERLAPPED ov = {};
        ov.Offset = DWORD(off);
        ov.OffsetHigh = DWORD(off >> 32);
        const DWORD want = DWORD(min_of<size_t>(n, 64u << 20));
        DWORD got = 0;
        if (!ReadFile(h_, p, want, &got, &ov) || !got) return false;
        p += got; off += got; n -= got;
    }
    return true;
}

// Mientras se escribe, el temporal queda marcado para borrarse: si el proceso muere, Windows
// lo elimina al cerrar. Donde el disco no lo admite, solo se pierde esa protección.
bool FileSink::doom(bool on) {
    FILE_DISPOSITION_INFO d = {on};
    return SetFileInformationByHandle(h_, FileDispositionInfo, &d, sizeof d);
}

Err FileSink::create(const wchar_t* path, u64 expected) {
    path_ = path;
    h_ = CreateFileW(path, GENERIC_WRITE | DELETE, 0, nullptr, CREATE_NEW,
                     FILE_ATTRIBUTE_NORMAL | FILE_FLAG_NO_BUFFERING, nullptr);
    if (h_ == INVALID_HANDLE_VALUE) { error_ = GetLastError(); path_.clear(); return Err::CreateFail; }
    doomed_ = doom(true);
    FILE_ALLOCATION_INFO a;
    a.AllocationSize.QuadPart = LONGLONG(expected);
    if (!SetFileInformationByHandle(h_, FileAllocationInfo, &a, sizeof a) && GetLastError() == ERROR_DISK_FULL) {
        error_ = ERROR_DISK_FULL;
        discard();
        return Err::NoSpace;
    }
    mem_ = static_cast<u8*>(VirtualAlloc(nullptr, size_t(kBlock) * kBlocks, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
    if (mem_) thread_ = CreateThread(nullptr, 64 * 1024, thread, this, STACK_SIZE_PARAM_IS_A_RESERVATION, nullptr);
    if (!thread_) { error_ = GetLastError(); discard(); return Err::CreateFail; }
    return Err::Ok;
}

DWORD WINAPI FileSink::thread(void* self) {
    static_cast<FileSink*>(self)->work();
    return 0;
}

void FileSink::work() {
    for (;;) {
        AcquireSRWLockExclusive(&lock_);
        while (tail_ == head_ && !stop_) SleepConditionVariableSRW(&cv_, &lock_, INFINITE, 0);
        const bool idle = tail_ == head_, skip = failed_;
        ReleaseSRWLockExclusive(&lock_);
        if (idle) return;
        const u32 i = tail_ % kBlocks;
        // Sin caché se escribe en múltiplos del sector; el sobrante se recorta al final.
        const DWORD n = (len_[i] + 4095u) & ~4095u;
        DWORD put = 0;
        const bool ok = skip || (WriteFile(h_, mem_ + size_t(i) * kBlock, n, &put, nullptr) && put == n);
        const DWORD why = ok ? 0 : GetLastError();
        AcquireSRWLockExclusive(&lock_);
        if (!ok) { failed_ = true; error_ = why; }
        written_ += len_[i];
        tail_++;
        ReleaseSRWLockExclusive(&lock_);
        WakeAllConditionVariable(&cv_);
    }
}

bool FileSink::reserve(u8*& p, size_t& cap) {
    AcquireSRWLockExclusive(&lock_);
    while (head_ - tail_ == kBlocks && !failed_) SleepConditionVariableSRW(&cv_, &lock_, INFINITE, 0);
    const bool ok = !failed_;
    ReleaseSRWLockExclusive(&lock_);
    p = mem_ + size_t(head_ % kBlocks) * kBlock;
    cap = kBlock;
    return ok;
}

bool FileSink::commit(size_t n) {
    if (!n) return true;
    const u32 i = head_ % kBlocks;
    if (n < kBlock) ZeroMemory(mem_ + size_t(i) * kBlock + n, min_of<size_t>(4096, kBlock - n));
    AcquireSRWLockExclusive(&lock_);
    len_[i] = u32(n);
    head_++;
    const bool ok = !failed_;
    ReleaseSRWLockExclusive(&lock_);
    WakeAllConditionVariable(&cv_);
    return ok;
}

void FileSink::stop_thread() {
    if (!thread_) return;
    AcquireSRWLockExclusive(&lock_);
    stop_ = true;
    ReleaseSRWLockExclusive(&lock_);
    WakeAllConditionVariable(&cv_);
    WaitForSingleObject(thread_, INFINITE);
    CloseHandle(thread_);
    thread_ = nullptr;
}

bool FileSink::finish() {
    stop_thread();
    bool ok = !failed_;
    if (ok) {
        FILE_END_OF_FILE_INFO e;
        e.EndOfFile.QuadPart = LONGLONG(written_);
        ok = SetFileInformationByHandle(h_, FileEndOfFileInfo, &e, sizeof e) && FlushFileBuffers(h_) && (!doomed_ || doom(false));
        if (!ok) error_ = GetLastError();
    }
    if (!ok) { discard(); return false; }
    CloseHandle(h_);
    h_ = INVALID_HANDLE_VALUE;
    VirtualFree(mem_, 0, MEM_RELEASE);
    mem_ = nullptr;
    return true;
}

void FileSink::discard() {
    if (h_ == INVALID_HANDLE_VALUE) return;
    AcquireSRWLockExclusive(&lock_);
    failed_ = true;  // lo pendiente ya no se escribe
    ReleaseSRWLockExclusive(&lock_);
    stop_thread();
    const bool gone = doom(true);
    CloseHandle(h_);
    h_ = INVALID_HANDLE_VALUE;
    if (!gone) DeleteFileW(path_.c_str());
    if (mem_) VirtualFree(mem_, 0, MEM_RELEASE);
    mem_ = nullptr;
}

}  // namespace lc
