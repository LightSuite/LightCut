#include <initguid.h>
#include "sound_effect.h"
#include <windows.h>
#include <mfapi.h>
#include <mferror.h>
#include <mftransform.h>

namespace lc {

namespace {

// Transformación de una entrada y una salida que trabaja sobre la misma muestra. Solo acepta
// sonido en coma flotante: Media Foundation convierte lo demás.
struct Effect final : IMFTransform {
    LONG refs = 1;
    SRWLOCK lock = SRWLOCK_INIT;
    Sound sound;
    IMFMediaType *in = nullptr, *out = nullptr;
    IMFSample* held = nullptr;
    UINT32 channels = 0;

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void** o) override {
        if (id == IID_IUnknown || id == IID_IMFTransform) { *o = this; AddRef(); return S_OK; }
        *o = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ULONG(InterlockedIncrement(&refs)); }
    ULONG STDMETHODCALLTYPE Release() override {
        const LONG n = InterlockedDecrement(&refs);
        if (!n) delete this;
        return ULONG(n);
    }

    HRESULT STDMETHODCALLTYPE GetStreamLimits(DWORD* a, DWORD* b, DWORD* c, DWORD* d) override { *a = *b = *c = *d = 1; return S_OK; }
    HRESULT STDMETHODCALLTYPE GetStreamCount(DWORD* a, DWORD* b) override { *a = *b = 1; return S_OK; }
    HRESULT STDMETHODCALLTYPE GetStreamIDs(DWORD, DWORD*, DWORD, DWORD*) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE GetInputStreamInfo(DWORD, MFT_INPUT_STREAM_INFO* i) override {
        *i = {};
        i->dwFlags = MFT_INPUT_STREAM_WHOLE_SAMPLES | MFT_INPUT_STREAM_PROCESSES_IN_PLACE;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetOutputStreamInfo(DWORD, MFT_OUTPUT_STREAM_INFO* i) override {
        *i = {};
        i->dwFlags = MFT_OUTPUT_STREAM_WHOLE_SAMPLES | MFT_OUTPUT_STREAM_PROVIDES_SAMPLES;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetAttributes(IMFAttributes**) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE GetInputStreamAttributes(DWORD, IMFAttributes**) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE GetOutputStreamAttributes(DWORD, IMFAttributes**) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE DeleteInputStream(DWORD) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE AddInputStreams(DWORD, DWORD*) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE GetInputAvailableType(DWORD, DWORD i, IMFMediaType** t) override { return i ? MF_E_NO_MORE_TYPES : offer(out, t); }
    HRESULT STDMETHODCALLTYPE GetOutputAvailableType(DWORD, DWORD i, IMFMediaType** t) override { return i ? MF_E_NO_MORE_TYPES : offer(in, t); }
    HRESULT STDMETHODCALLTYPE SetInputType(DWORD, IMFMediaType* t, DWORD flags) override { return set(in, out, t, flags); }
    HRESULT STDMETHODCALLTYPE SetOutputType(DWORD, IMFMediaType* t, DWORD flags) override { return set(out, in, t, flags); }
    HRESULT STDMETHODCALLTYPE GetInputCurrentType(DWORD, IMFMediaType** t) override { return current(in, t); }
    HRESULT STDMETHODCALLTYPE GetOutputCurrentType(DWORD, IMFMediaType** t) override { return current(out, t); }
    HRESULT STDMETHODCALLTYPE GetInputStatus(DWORD, DWORD* f) override { *f = held ? 0 : DWORD(MFT_INPUT_STATUS_ACCEPT_DATA); return S_OK; }
    HRESULT STDMETHODCALLTYPE GetOutputStatus(DWORD* f) override { *f = held ? DWORD(MFT_OUTPUT_STATUS_SAMPLE_READY) : 0; return S_OK; }
    HRESULT STDMETHODCALLTYPE SetOutputBounds(LONGLONG, LONGLONG) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE ProcessEvent(DWORD, IMFMediaEvent*) override { return E_NOTIMPL; }

    HRESULT STDMETHODCALLTYPE ProcessMessage(MFT_MESSAGE_TYPE m, ULONG_PTR) override {
        if (m != MFT_MESSAGE_COMMAND_FLUSH && m != MFT_MESSAGE_NOTIFY_START_OF_STREAM) return S_OK;
        AcquireSRWLockExclusive(&lock);
        if (m == MFT_MESSAGE_COMMAND_FLUSH) drop(held);
        sound.reset();
        ReleaseSRWLockExclusive(&lock);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE ProcessInput(DWORD, IMFSample* s, DWORD) override {
        AcquireSRWLockExclusive(&lock);
        const HRESULT r = !in || !out ? MF_E_TRANSFORM_TYPE_NOT_SET : held ? MF_E_NOTACCEPTING : S_OK;
        if (r == S_OK) { held = s; s->AddRef(); }
        ReleaseSRWLockExclusive(&lock);
        return r;
    }
    HRESULT STDMETHODCALLTYPE ProcessOutput(DWORD, DWORD, MFT_OUTPUT_DATA_BUFFER* o, DWORD* status) override {
        *status = 0;
        AcquireSRWLockExclusive(&lock);
        HRESULT r = held ? S_OK : MF_E_TRANSFORM_NEED_MORE_INPUT;
        if (held) {
            IMFMediaBuffer* b = nullptr;
            BYTE* p = nullptr;
            DWORD n = 0;
            r = held->ConvertToContiguousBuffer(&b);
            if (SUCCEEDED(r)) r = b->Lock(&p, nullptr, &n);
            if (SUCCEEDED(r)) {
                sound.process(reinterpret_cast<float*>(p), n / (channels * sizeof(float)));
                b->Unlock();
                o->pSample = held;  // la referencia pasa a quien llama
                held = nullptr;
            }
            if (b) b->Release();
        }
        ReleaseSRWLockExclusive(&lock);
        return r;
    }

private:
    template <class T> static void drop(T*& p) {
        if (p) p->Release();
        p = nullptr;
    }
    // El mismo tipo que el otro lado o, si aún no se fijó, cualquiera en coma flotante.
    HRESULT offer(IMFMediaType* other, IMFMediaType** t) {
        if (other) return current(other, t);
        HRESULT(WINAPI* create)(IMFMediaType**) = reinterpret_cast<decltype(create)>(reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"mfplat.dll"), "MFCreateMediaType")));
        const HRESULT r = create ? create(t) : E_FAIL;
        if (SUCCEEDED(r)) {
            (*t)->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
            (*t)->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_Float);
            (*t)->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 32);
        }
        return r;
    }
    HRESULT current(IMFMediaType* mine, IMFMediaType** t) {
        *t = mine;
        if (!mine) return MF_E_TRANSFORM_TYPE_NOT_SET;
        mine->AddRef();
        return S_OK;
    }
    HRESULT set(IMFMediaType*& mine, IMFMediaType* other, IMFMediaType* t, DWORD flags) {
        AcquireSRWLockExclusive(&lock);
        HRESULT r = S_OK;
        GUID g = {};
        UINT32 rate = 0, bits = 0, ch = 0;
        DWORD same = 0;
        if (held) r = MF_E_TRANSFORM_CANNOT_CHANGE_MEDIATYPE_WHILE_PROCESSING;
        else if (t) {
            const bool ok = SUCCEEDED(t->GetGUID(MF_MT_MAJOR_TYPE, &g)) && g == MFMediaType_Audio && SUCCEEDED(t->GetGUID(MF_MT_SUBTYPE, &g)) &&
                            g == MFAudioFormat_Float && SUCCEEDED(t->GetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, &bits)) && bits == 32 &&
                            SUCCEEDED(t->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &ch)) && ch >= 1 && ch <= 32 &&
                            SUCCEEDED(t->GetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, &rate)) && rate >= 1000 && rate <= 768000;
            if (!ok || (other && t->IsEqual(other, &same) != S_OK)) r = MF_E_INVALIDMEDIATYPE;
        }
        if (r == S_OK && !(flags & MFT_SET_TYPE_TEST_ONLY)) {
            drop(mine);
            if (t) {
                mine = t;
                t->AddRef();
                channels = ch;
                sound.init(rate, ch);
            }
        }
        ReleaseSRWLockExclusive(&lock);
        return r;
    }
    ~Effect() { drop(in); drop(out); drop(held); }
};

}  // namespace

IUnknown* make_sound_effect(Sound*& sound) {
    Effect* e = new Effect;
    sound = &e->sound;
    return e;
}

}  // namespace lc
