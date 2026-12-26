#include "media.h"

namespace lc {

namespace {

// Media Foundation lee desde sus propios hilos.
struct Joined final : IStream {
    LONG refs = 1;
    SRWLOCK lock = SRWLOCK_INIT;
    std::vector<u8> head;
    std::unique_ptr<FileSource[]> files;
    size_t count = 0;
    u64 pos = 0, size = 0;
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void** out) override {
        if (id == IID_IUnknown || id == IID_ISequentialStream || id == IID_IStream) { *out = this; AddRef(); return S_OK; }
        *out = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ULONG(InterlockedIncrement(&refs)); }
    ULONG STDMETHODCALLTYPE Release() override {
        const LONG n = InterlockedDecrement(&refs);
        if (!n) delete this;
        return ULONG(n);
    }
    HRESULT STDMETHODCALLTYPE Read(void* out, ULONG n, ULONG* got) override {
        AcquireSRWLockExclusive(&lock);
        const ULONG want = ULONG(min_of<u64>(n, pos < size ? size - pos : 0));
        u8* p = static_cast<u8*>(out);
        const ULONG a = ULONG(min_of<u64>(want, pos < head.size() ? head.size() - pos : 0));
        if (a) memcpy(p, head.data() + pos, a);
        bool ok = true;
        u64 at = head.size();  // dónde empieza cada archivo
        for (size_t i = 0; ok && i < count; at += files[i++].size) {
            const u64 lo = max_of(pos + a, at), hi = min_of(pos + want, at + files[i].size);
            if (lo < hi) ok = files[i].read(lo - at, p + (lo - pos), size_t(hi - lo));
        }
        if (ok) pos += want;
        ReleaseSRWLockExclusive(&lock);
        if (got) *got = ok ? want : 0;
        return !ok ? STG_E_READFAULT : want == n ? S_OK : S_FALSE;
    }
    HRESULT STDMETHODCALLTYPE Seek(LARGE_INTEGER to, DWORD from, ULARGE_INTEGER* at) override {
        AcquireSRWLockExclusive(&lock);
        const i64 v = to.QuadPart + (from == STREAM_SEEK_CUR ? i64(pos) : from == STREAM_SEEK_END ? i64(size) : 0);
        if (v >= 0) pos = u64(v);
        if (at) at->QuadPart = pos;
        ReleaseSRWLockExclusive(&lock);
        return v < 0 ? STG_E_INVALIDFUNCTION : S_OK;
    }
    HRESULT STDMETHODCALLTYPE Stat(STATSTG* st, DWORD) override {
        *st = {};
        st->type = STGTY_STREAM;
        st->cbSize.QuadPart = size;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE Write(const void*, ULONG, ULONG*) override { return STG_E_ACCESSDENIED; }
    HRESULT STDMETHODCALLTYPE SetSize(ULARGE_INTEGER) override { return STG_E_ACCESSDENIED; }
    HRESULT STDMETHODCALLTYPE CopyTo(IStream*, ULARGE_INTEGER, ULARGE_INTEGER*, ULARGE_INTEGER*) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE Commit(DWORD) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE Revert() override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE LockRegion(ULARGE_INTEGER, ULARGE_INTEGER, DWORD) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE UnlockRegion(ULARGE_INTEGER, ULARGE_INTEGER, DWORD) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE Clone(IStream**) override { return E_NOTIMPL; }
    virtual ~Joined() = default;
};

}  // namespace

HMODULE system_dll(const wchar_t* name) { return LoadLibraryExW(name, nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32); }

IStream* joined_stream(std::vector<u8>&& head, std::unique_ptr<FileSource[]> files, size_t n) {
    Joined* s = new Joined;
    s->head.swap(head);
    s->files.swap(files);
    s->count = n;
    s->size = s->head.size();
    for (size_t i = 0; i < n; i++) s->size += s->files[i].size;
    return s;
}

}  // namespace lc
