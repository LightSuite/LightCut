#include <initguid.h>
#include "player.h"
#include "file.h"
#include <d3d10.h>
#include <d3d11.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfmediaengine.h>

namespace lc {

namespace {

// Media Foundation y Direct3D se cargan solo al abrir un video: la ventana vacía no los paga.
template <class F> bool bind(HMODULE m, const char* name, F& f) {
    f = m ? reinterpret_cast<F>(reinterpret_cast<void*>(GetProcAddress(m, name))) : nullptr;
    return f != nullptr;
}
struct Api {
    HRESULT(WINAPI* startup)(ULONG, DWORD);
    HRESULT(WINAPI* shutdown)();
    HRESULT(WINAPI* attributes)(IMFAttributes**, UINT32);
    HRESULT(WINAPI* file)(MF_FILE_ACCESSMODE, MF_FILE_OPENMODE, MF_FILE_FLAGS, LPCWSTR, IMFByteStream**);
    HRESULT(WINAPI* stream)(IStream*, IMFByteStream**);
    HRESULT(WINAPI* dxgi)(UINT*, IMFDXGIDeviceManager**);
    decltype(&D3D11CreateDevice) device;
} g_api;

constexpr WPARAM kStarted = 0xFFFF;  // propio; los de MF_MEDIA_ENGINE_EVENT no llegan ahí

HMODULE system_dll(const wchar_t* n) { return LoadLibraryExW(n, nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32); }

// Vive más que el Player: Media Foundation puede avisar durante el cierre.
struct Notify final : IMFMediaEngineNotify {
    LONG refs = 1;
    HWND hwnd;
    UINT msg;
    LPARAM generation;
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void** out) override {
        if (id == IID_IUnknown || id == IID_IMFMediaEngineNotify) { *out = this; AddRef(); return S_OK; }
        *out = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ULONG(InterlockedIncrement(&refs)); }
    ULONG STDMETHODCALLTYPE Release() override {
        const LONG n = InterlockedDecrement(&refs);
        if (!n) delete this;
        return ULONG(n);
    }
    HRESULT STDMETHODCALLTYPE EventNotify(DWORD event, DWORD_PTR, DWORD) override {
        PostMessageW(hwnd, msg, event, generation);
        return S_OK;
    }
    virtual ~Notify() = default;
};

// Un índice en memoria seguido del archivo. Media Foundation lee desde sus propios hilos.
struct Joined final : IStream {
    LONG refs = 1;
    SRWLOCK lock = SRWLOCK_INIT;
    FileSource file;
    std::vector<u8> head;
    u64 pos = 0;
    u64 size() const { return head.size() + file.size; }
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
        const ULONG want = ULONG(min_of<u64>(n, pos < size() ? size() - pos : 0));
        const ULONG a = ULONG(min_of<u64>(want, pos < head.size() ? head.size() - pos : 0));
        if (a) memcpy(out, head.data() + pos, a);
        const bool ok = want == a || file.read(pos + a - head.size(), static_cast<u8*>(out) + a, want - a);
        if (ok) pos += want;
        ReleaseSRWLockExclusive(&lock);
        if (got) *got = ok ? want : 0;
        return !ok ? STG_E_READFAULT : want == n ? S_OK : S_FALSE;
    }
    HRESULT STDMETHODCALLTYPE Seek(LARGE_INTEGER to, DWORD from, ULARGE_INTEGER* at) override {
        AcquireSRWLockExclusive(&lock);
        const i64 v = to.QuadPart + (from == STREAM_SEEK_CUR ? i64(pos) : from == STREAM_SEEK_END ? i64(size()) : 0);
        if (v >= 0) pos = u64(v);
        if (at) at->QuadPart = pos;
        ReleaseSRWLockExclusive(&lock);
        return v < 0 ? STG_E_INVALIDFUNCTION : S_OK;
    }
    HRESULT STDMETHODCALLTYPE Stat(STATSTG* st, DWORD) override {
        *st = {};
        st->type = STGTY_STREAM;
        st->cbSize.QuadPart = size();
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

template <class T> void drop(T*& p) {
    if (p) p->Release();
    p = nullptr;
}

}  // namespace

// Cargar todo esto tarda: va en otro hilo para que la línea de tiempo responda enseguida.
DWORD WINAPI Player::start_thread(void* self) {
    Player* p = static_cast<Player*>(self);
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    p->mf_ok_ = p->start_mf();
    system_dll(L"mfmediaengine.dll");
    CoUninitialize();
    PostMessageW(p->notify_, p->msg_, kStarted, 0);
    return 0;
}

bool Player::start_mf() {
    const HMODULE plat = system_dll(L"mfplat.dll");
    if (!bind(plat, "MFStartup", g_api.startup) || !bind(plat, "MFShutdown", g_api.shutdown) ||
        !bind(plat, "MFCreateAttributes", g_api.attributes) || !bind(plat, "MFCreateFile", g_api.file) ||
        !bind(plat, "MFCreateMFByteStreamOnStream", g_api.stream))
        return false;  // ediciones N de Windows sin el paquete multimedia
    if (FAILED(g_api.startup(MF_VERSION, MFSTARTUP_LITE))) return false;
    create_device();
    return true;
}

void Player::create_device() {
    // Decodificación por hardware si se puede; si no, el motor usa la CPU.
    drop(device_);
    drop(manager_);
    ID3D11Device* dev = nullptr;
    UINT token = 0;
    IMFDXGIDeviceManager* mgr = nullptr;
    if (bind(system_dll(L"mfplat.dll"), "MFCreateDXGIDeviceManager", g_api.dxgi) && bind(system_dll(L"d3d11.dll"), "D3D11CreateDevice", g_api.device) &&
        SUCCEEDED(g_api.device(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_VIDEO_SUPPORT | D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                               nullptr, 0, D3D11_SDK_VERSION, &dev, nullptr, nullptr))) {
        ID3D10Multithread* mt = nullptr;
        if (SUCCEEDED(dev->QueryInterface(IID_ID3D10Multithread, reinterpret_cast<void**>(&mt)))) {
            mt->SetMultithreadProtected(TRUE);
            mt->Release();
        }
        if (SUCCEEDED(g_api.dxgi(&token, &mgr)) && FAILED(mgr->ResetDevice(dev, token))) drop(mgr);
    }
    device_ = dev;
    manager_ = mgr;
}

bool Player::open(HWND video, HWND notify, UINT msg, const wchar_t* path, std::vector<u8>&& head) {
    close();
    video_ = video;
    notify_ = notify;
    msg_ = msg;
    path_ = path;
    head_.swap(head);
    state_ = PlayerState::Loading;
    if (mf_ok_ && !thread_) return create();
    if (!thread_) thread_ = CreateThread(nullptr, 0, start_thread, this, 0, nullptr);
    if (!thread_) state_ = PlayerState::Failed;
    return thread_ != nullptr;
}

bool Player::create() {
    if (device_ && FAILED(device_->GetDeviceRemovedReason())) create_device();  // la GPU se reinició
    IMFMediaEngineClassFactory* factory = nullptr;
    IMFAttributes* attr = nullptr;
    IMFMediaEngine* base = nullptr;
    IMFByteStream* bytes = nullptr;
    Notify* n = new Notify;
    n->hwnd = notify_;
    n->msg = msg_;
    n->generation = ++generation_;
    bool ok = SUCCEEDED(CoCreateInstance(CLSID_MFMediaEngineClassFactory, nullptr, CLSCTX_INPROC_SERVER, IID_IMFMediaEngineClassFactory,
                                         reinterpret_cast<void**>(&factory))) &&
              SUCCEEDED(g_api.attributes(&attr, 4)) && SUCCEEDED(attr->SetUnknown(MF_MEDIA_ENGINE_CALLBACK, n)) &&
              SUCCEEDED(attr->SetUINT64(MF_MEDIA_ENGINE_PLAYBACK_HWND, UINT64(reinterpret_cast<UINT_PTR>(video_)))) &&
              (!manager_ || SUCCEEDED(attr->SetUnknown(MF_MEDIA_ENGINE_DXGI_MANAGER, manager_))) &&
              SUCCEEDED(factory->CreateInstance(0, attr, &base)) &&
              SUCCEEDED(base->QueryInterface(IID_IMFMediaEngineEx, reinterpret_cast<void**>(&engine_)));
    if (ok) {
        engine_->SetPreload(MF_MEDIA_ENGINE_PRELOAD_AUTOMATIC);
        engine_->SetAutoPlay(FALSE);
        // Por flujo y no por URL: así sirven nombres con #, % o acentos.
        const BSTR url = SysAllocString(path_.c_str());
        if (head_.empty()) {
            ok = SUCCEEDED(g_api.file(MF_ACCESSMODE_READ, MF_OPENMODE_FAIL_IF_NOT_EXIST, MF_FILEFLAGS_NONE, path_.c_str(), &bytes));
        } else {
            Joined* s = new Joined;
            s->head.swap(head_);
            ok = s->file.open(path_.c_str()) == Err::Ok && SUCCEEDED(g_api.stream(s, &bytes));
            s->Release();
        }
        ok = ok && url && SUCCEEDED(engine_->SetSourceFromByteStream(bytes, url));
        SysFreeString(url);
    }
    drop(bytes);
    drop(base);
    drop(attr);
    drop(factory);
    n->Release();
    if (!ok) { close(); state_ = PlayerState::Failed; }
    return ok;
}

void Player::close() {
    generation_++;
    if (engine_) engine_->Shutdown();
    drop(engine_);
    state_ = PlayerState::Closed;
    seeking_ = seeked_ = false;
    want_ = -1;
}

void Player::shutdown() {
    close();
    join();
    drop(manager_);
    drop(device_);
    if (mf_ok_) g_api.shutdown();
    mf_ok_ = false;
}

void Player::join() {
    if (!thread_) return;
    WaitForSingleObject(thread_, INFINITE);
    CloseHandle(thread_);
    thread_ = nullptr;
}

void Player::on_event(WPARAM event, LPARAM generation) {
    if (event == kStarted) {
        join();
        if (state_ == PlayerState::Loading && !engine_ && (!mf_ok_ || !create())) state_ = PlayerState::Failed;
        return;
    }
    if (!engine_ || LONG(generation) != generation_) return;
    switch (event) {
    case MF_MEDIA_ENGINE_EVENT_LOADEDMETADATA:
        if (!engine_->HasVideo()) state_ = PlayerState::NoVideo;  // hay audio, falta el decodificador
        break;
    case MF_MEDIA_ENGINE_EVENT_LOADEDDATA:
    case MF_MEDIA_ENGINE_EVENT_CANPLAY:
        if (state_ == PlayerState::Loading) { state_ = PlayerState::Ready; resized(); apply_seek(); }
        break;
    case MF_MEDIA_ENGINE_EVENT_ERROR: state_ = PlayerState::Failed; break;
    case MF_MEDIA_ENGINE_EVENT_SEEKED:
        seeking_ = false;
        seeked_ = true;
        apply_seek();
        break;
    }
}

void Player::play() { if (state_ == PlayerState::Ready) engine_->Play(); }
void Player::pause() { if (state_ == PlayerState::Ready && !engine_->IsPaused()) engine_->Pause(); }
bool Player::playing() const { return state_ == PlayerState::Ready && !engine_->IsPaused() && !engine_->IsEnded(); }
bool Player::ended() const { return state_ == PlayerState::Ready && engine_->IsEnded(); }
double Player::time() const { return state_ == PlayerState::Ready ? engine_->GetCurrentTime() : -1; }

void Player::seek(double seconds) {
    want_ = seconds;
    apply_seek();
}

void Player::apply_seek() {
    if (state_ != PlayerState::Ready || seeking_ || want_ < 0) return;
    if (engine_->IsEnded()) pause();  // si no, al salir del final sigue reproduciendo solo
    if (SUCCEEDED(engine_->SetCurrentTimeEx(want_, MF_MEDIA_ENGINE_SEEK_MODE_NORMAL))) seeking_ = true;
    want_ = -1;
}

void Player::resized() {
    if (!engine_) return;
    RECT r;
    GetClientRect(video_, &r);
    const MFARGB black = {0, 0, 0, 255};
    engine_->UpdateVideoStream(nullptr, &r, &black);
}

}  // namespace lc
