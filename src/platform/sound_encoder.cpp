#include <initguid.h>
#include "sound_encoder.h"
#include "media.h"
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mftransform.h>

namespace lc {

namespace {

DEFINE_GUID(kAacEncoder, 0x93AF0C51, 0x2275, 0x45D2, 0xA3, 0x5B, 0xF2, 0xBA, 0x21, 0xCA, 0xED, 0x00);

struct Api {
    HRESULT(WINAPI* startup)(ULONG, DWORD);
    HRESULT(WINAPI* shutdown)();
    HRESULT(WINAPI* stream)(IStream*, IMFByteStream**);
    HRESULT(WINAPI* type)(IMFMediaType**);
    HRESULT(WINAPI* sample)(IMFSample**);
    HRESULT(WINAPI* buffer)(DWORD, IMFMediaBuffer**);
    HRESULT(WINAPI* reader)(IMFByteStream*, IMFAttributes*, IMFSourceReader**);
    bool load() {
        const HMODULE plat = system_dll(L"mfplat.dll"), rw = system_dll(L"mfreadwrite.dll");
        return bind(plat, "MFStartup", startup) && bind(plat, "MFShutdown", shutdown) && bind(plat, "MFCreateMFByteStreamOnStream", stream) &&
               bind(plat, "MFCreateMediaType", type) && bind(plat, "MFCreateSample", sample) && bind(plat, "MFCreateMemoryBuffer", buffer) &&
               bind(rw, "MFCreateSourceReaderFromByteStream", reader);
    }
};

// Codificador AAC. Cada trama abarca lo suyo y lo siguiente: la primera sale sobre silencio y se oculta.
class Encoder final : public PcmSink {
public:
    ~Encoder() { drop(sample_); drop(buffer_); drop(mft_); }
    Encoder(const Api& api, SideFile& file, NewTrack& track, double before, double all, Progress* progress)
        : api_(api), file_(file), t_(track), before_(before), all_(all), progress_(progress) {}
    Encoder(const Encoder&) = delete;
    Encoder& operator=(const Encoder&) = delete;

    Err start() {
        IMFMediaType *in = nullptr, *out = nullptr;
        MFT_OUTPUT_STREAM_INFO info = {};
        const u32 frame = t_.channels * 2;
        bool ok = SUCCEEDED(CoCreateInstance(kAacEncoder, nullptr, CLSCTX_INPROC_SERVER, IID_IMFTransform, reinterpret_cast<void**>(&mft_))) &&
                  SUCCEEDED(api_.type(&in)) && SUCCEEDED(api_.type(&out));
        for (IMFMediaType* t : {in, out}) {
            if (!ok) break;
            ok = SUCCEEDED(t->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio)) && SUCCEEDED(t->SetGUID(MF_MT_SUBTYPE, t == in ? MFAudioFormat_PCM : MFAudioFormat_AAC)) &&
                 SUCCEEDED(t->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16)) && SUCCEEDED(t->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, t_.rate)) &&
                 SUCCEEDED(t->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, t_.channels)) &&
                 SUCCEEDED(t->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, t == in ? t_.rate * frame : aac_bitrate(t_.channels) / 8));
        }
        ok = ok && SUCCEEDED(in->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, frame)) && SUCCEEDED(mft_->SetInputType(0, in, 0)) &&
             SUCCEEDED(mft_->SetOutputType(0, out, 0)) && SUCCEEDED(mft_->GetOutputStreamInfo(0, &info)) &&
             SUCCEEDED(mft_->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0)) && SUCCEEDED(mft_->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0)) &&
             SUCCEEDED(api_.sample(&sample_)) && SUCCEEDED(api_.buffer(max_of<DWORD>(info.cbSize, 16384), &buffer_)) && SUCCEEDED(sample_->AddBuffer(buffer_));
        drop(in);
        drop(out);
        if (!ok) return Err::SoundEncode;
        held_.assign(size_t(kAacFrame) * t_.channels, 0);
        return Err::Ok;
    }

    bool pcm(const i16* s, size_t frames) override {
        held_.insert(held_.end(), s, s + frames * t_.channels);
        given_ += frames;
        const size_t whole = held_.size() / t_.channels / kAacFrame * kAacFrame;
        if (whole >= 4 * kAacFrame) feed(whole);
        if (err == Err::Ok && progress_ && !progress_->step(u64((before_ + double(given_) / t_.rate) * 1000), u64(all_ * 1000))) err = Err::Cancelled;
        return err == Err::Ok;
    }

    Err finish() {
        const size_t frame = size_t(kAacFrame) * t_.channels;
        held_.resize((held_.size() + frame - 1) / frame * frame);
        if (!held_.empty()) feed(held_.size() / t_.channels);
        if (err == Err::Ok) {
            mft_->ProcessMessage(MFT_MESSAGE_NOTIFY_END_OF_STREAM, 0);
            if (FAILED(mft_->ProcessMessage(MFT_MESSAGE_COMMAND_DRAIN, 0))) err = Err::SoundEncode;
            else pull();
        }
        if (err != Err::Ok) return err;
        t_.frames = given_;
        const u64 want = aac_frames(given_);
        if (t_.sizes.size() < want) return Err::SoundEncode;
        t_.sizes.resize(size_t(want));
        return Err::Ok;
    }
    Err err = Err::Ok;

private:
    void feed(size_t frames) {
        IMFSample* s = nullptr;
        IMFMediaBuffer* b = nullptr;
        BYTE* p = nullptr;
        const DWORD n = DWORD(frames * t_.channels * 2);
        const bool ok = SUCCEEDED(api_.sample(&s)) && SUCCEEDED(api_.buffer(n, &b)) && SUCCEEDED(b->Lock(&p, nullptr, nullptr)) &&
                        (memcpy(p, held_.data(), n), true) && SUCCEEDED(b->Unlock()) && SUCCEEDED(b->SetCurrentLength(n)) && SUCCEEDED(s->AddBuffer(b)) &&
                        SUCCEEDED(s->SetSampleTime(rescale(i64(fed_), 10000000, t_.rate))) &&
                        SUCCEEDED(s->SetSampleDuration(rescale(i64(frames), 10000000, t_.rate))) && SUCCEEDED(mft_->ProcessInput(0, s, 0));
        drop(b);
        drop(s);
        if (!ok) { err = Err::SoundEncode; return; }
        fed_ += frames;
        held_.erase(held_.begin(), held_.begin() + i64(frames * t_.channels));
        pull();
    }

    void pull() {
        while (err == Err::Ok) {
            MFT_OUTPUT_DATA_BUFFER o = {};
            o.pSample = sample_;
            DWORD status = 0, n = 0;
            BYTE* p = nullptr;
            buffer_->SetCurrentLength(0);
            const HRESULT r = mft_->ProcessOutput(0, 1, &o, &status);
            drop(o.pEvents);
            if (r == MF_E_TRANSFORM_NEED_MORE_INPUT) return;
            if (FAILED(r) || FAILED(buffer_->Lock(&p, nullptr, &n))) { err = Err::SoundEncode; return; }
            t_.sizes.push_back(n);
            err = file_.add(p, n);
            buffer_->Unlock();
        }
    }

    const Api& api_;
    SideFile& file_;
    NewTrack& t_;
    double before_, all_;
    Progress* progress_;
    IMFTransform* mft_ = nullptr;
    IMFSample* sample_ = nullptr;
    IMFMediaBuffer* buffer_ = nullptr;
    std::vector<i16> held_;
    u64 given_ = 0, fed_ = 0;
};

Err open_reader(const Api& api, Plan& p, const FileSource* const* sources, IMFSourceReader*& reader) {
    std::vector<u8> head;
    if (const Err e = joined_header(p, head); e != Err::Ok) return e;
    std::unique_ptr<FileSource[]> files(new FileSource[p.movies.size()]);
    size_t n = 0;
    for (; n < p.movies.size() && p.movies[n]->src == sources[n]; n++)
        if (!files[n].share(*sources[n])) return Err::Read;
    IStream* s = joined_stream(static_cast<std::vector<u8>&&>(head), static_cast<std::unique_ptr<FileSource[]>&&>(files), n);
    IMFByteStream* bytes = nullptr;
    IMFAttributes* attr = nullptr;
    IMFMediaType* want = nullptr;
    const bool ok = SUCCEEDED(api.stream(s, &bytes)) && SUCCEEDED(bytes->QueryInterface(IID_IMFAttributes, reinterpret_cast<void**>(&attr))) &&
                    SUCCEEDED(attr->SetString(MF_BYTESTREAM_CONTENT_TYPE, L"video/mp4")) && SUCCEEDED(api.reader(bytes, nullptr, &reader)) &&
                    SUCCEEDED(api.type(&want)) && SUCCEEDED(want->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio)) &&
                    SUCCEEDED(want->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_Float)) &&
                    SUCCEEDED(reader->SetCurrentMediaType(DWORD(MF_SOURCE_READER_FIRST_AUDIO_STREAM), nullptr, want));
    drop(want);
    drop(attr);
    drop(bytes);
    s->Release();
    return ok ? Err::Ok : Err::SoundDecode;
}

}  // namespace

std::wstring temp_name(const std::wstring& folder, DWORD k) {
    wchar_t name[48];
    wsprintfW(name, L"~lightcut-%08x.tmp", GetTickCount() ^ GetCurrentProcessId() << 12 ^ k * 0x9E3779B9u);
    return folder + name;
}

Err SideFile::create(const std::wstring& folder) {
    for (DWORD k = 100; k < 116; k++) {
        h_ = CreateFileW(temp_name(folder, k).c_str(), GENERIC_READ | GENERIC_WRITE | DELETE, 0, nullptr, CREATE_NEW,
                         FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
        if (h_ != INVALID_HANDLE_VALUE) return Err::Ok;
        error = GetLastError();
        if (error != ERROR_FILE_EXISTS) break;
    }
    return Err::CreateFail;
}

Err SideFile::add(const void* p, size_t n) {
    const u8* b = static_cast<const u8*>(p);
    pending_.insert(pending_.end(), b, b + n);
    return pending_.size() < (1u << 20) ? Err::Ok : flush();
}

Err SideFile::flush() {
    DWORD n = 0;
    if (!WriteFile(h_, pending_.data(), DWORD(pending_.size()), &n, nullptr) || n != pending_.size()) {
        error = GetLastError();
        return error == ERROR_DISK_FULL ? Err::NoSpace : Err::Write;
    }
    size += n;
    pending_.clear();
    return Err::Ok;
}

bool SideFile::read(u64 off, void* dst, size_t n) {
    if (off > size || n > size - off) return false;
    OVERLAPPED ov = {};
    ov.Offset = DWORD(off);
    ov.OffsetHigh = DWORD(off >> 32);
    DWORD got = 0;
    return !n || (ReadFile(h_, dst, DWORD(n), &got, &ov) && got == n);  // siempre se pide menos de un bloque de escritura
}

Err NewSound::track(Plan& p, size_t i, const FileSource* const* sources, float gain, double before, double all, Progress* progress) {
    Api api;
    if (!api.load()) return Err::SoundEncode;  // ediciones N de Windows sin el paquete multimedia
    IMFSourceReader* reader = nullptr;
    Plan source;
    std::vector<Slice> slices;
    Err err = decode_plan(p, p.tracks[i], source, slices);
    if (err == Err::Ok) err = open_reader(api, source, sources, reader);
    NewTrack made;
    made.track = i;
    made.data = file_.size;
    std::unique_ptr<SoundRender> render;
    std::unique_ptr<Encoder> encoder;
    bool fresh = true;  // hay que consultar el formato, que puede conocerse recién con la primera trama
    u32 rate = 0, channels = 0;
    while (err == Err::Ok) {
        DWORD flags = 0;
        LONGLONG time = 0;
        IMFSample* s = nullptr;
        if (FAILED(reader->ReadSample(DWORD(MF_SOURCE_READER_FIRST_AUDIO_STREAM), 0, nullptr, &flags, &time, &s)) || (flags & MF_SOURCE_READERF_ERROR)) err = Err::SoundDecode;
        if (flags & MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED) fresh = true;
        if (err == Err::Ok && s && fresh) {
            IMFMediaType* t = nullptr;
            UINT32 r = 0, c = 0;
            if (FAILED(reader->GetCurrentMediaType(DWORD(MF_SOURCE_READER_FIRST_AUDIO_STREAM), &t)) || FAILED(t->GetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, &r)) ||
                FAILED(t->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &c)) || (render && (r != rate || c != channels))) err = Err::SoundDecode;
            drop(t);
            if (err == Err::Ok && !render) {
                rate = r;
                channels = c;
                render.reset(new SoundRender);
                encoder.reset(new Encoder(api, file_, made, before, all, progress));
                err = render->init(p, p.tracks[i], slices, rate, channels, gain, *encoder);
                made.rate = render->rate();
                made.channels = channels;
                if (err == Err::Ok) err = encoder->start();
            }
            fresh = false;
        }
        IMFMediaBuffer* b = nullptr;
        BYTE* f = nullptr;
        DWORD n = 0;
        if (err == Err::Ok && s) {
            if (FAILED(s->ConvertToContiguousBuffer(&b)) || FAILED(b->Lock(&f, nullptr, &n))) err = Err::SoundDecode;
            else {
                if (!render->push(time, reinterpret_cast<const float*>(f), n / sizeof(float) / channels)) err = encoder->err;
                b->Unlock();
            }
        }
        drop(b);
        drop(s);
        if (flags & MF_SOURCE_READERF_ENDOFSTREAM) break;
    }
    drop(reader);
    if (err == Err::Ok && !render) err = Err::SoundDecode;
    if (err == Err::Ok && !render->finish()) err = encoder->err;
    if (err == Err::Ok) err = encoder->finish();
    if (err == Err::Ok) err = file_.flush();
    if (err != Err::Ok) return err;
    std::vector<u8> tables;
    movie_.src = &file_;
    replace_sound(p, movie_, made, file_.size, tables);
    err = file_.add(tables.data(), tables.size());
    return err == Err::Ok ? file_.flush() : err;
}

Err NewSound::apply(Plan& p, const FileSource* const* sources, const std::wstring& folder, float gain, Progress* progress) {
    double all = 0, before = 0;
    const auto is_sound = [&](const OutTrack& t) { return p.movies[0]->tracks[t.tmpl].is_audio(); };
    for (const OutTrack& t : p.tracks) if (is_sound(t)) all += double(t.movie_dur) / p.mts;
    if (all <= 0) return Err::Ok;
    Err err = file_.create(folder);
    if (err != Err::Ok) return err;
    const bool com = SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED));
    Api api;
    const bool started = api.load() && SUCCEEDED(api.startup(MF_VERSION, MFSTARTUP_LITE));
    if (!started) err = Err::SoundEncode;
    for (size_t i = 0; i < p.tracks.size() && err == Err::Ok; i++) {
        if (!is_sound(p.tracks[i])) continue;
        const double seconds = double(p.tracks[i].movie_dur) / p.mts;
        err = track(p, i, sources, gain, before, all, progress);
        before += seconds;
    }
    if (started) api.shutdown();
    if (com) CoUninitialize();
    return err;
}

}  // namespace lc
