// Vista previa con Media Foundation (IMFMediaEngine) dentro de una ventana hija.
#pragma once
#include <windows.h>
#include <string>
#include <vector>
#include "../core/sound.h"

struct IMFMediaEngineEx;
struct ID3D11Device;

namespace lc {

enum class PlayerState : u8 { Closed, Loading, Ready, NoVideo, Failed };

class Player {
public:
    // Los avisos llegan a notify como mensaje msg, con el evento en wParam y la
    // generación en lParam (para descartar los de un archivo ya cerrado).
    // head: índice que se antepone al archivo (ver preview_header); vacío = se abre tal cual.
    bool open(HWND video, HWND notify, UINT msg, const wchar_t* path, std::vector<u8>&& head);
    void close();
    void shutdown();
    void on_event(WPARAM event, LPARAM generation);
    PlayerState state() const { return state_; }
    void play();
    void pause();
    bool playing() const;
    bool ended() const;
    void seek(double seconds);  // agrupa: si hay uno en curso, queda solo el último
    double time() const;
    void mark(double seconds);  // avisar al llegar ahí; negativo = no avisar
    void levels(float in, float out);  // lineales: la entrada pasa por el limitador; la salida, de 0 a 1
    float limited() { return sound_ ? sound_->limited() : 1; }  // menor ganancia del limitador desde la última consulta
    void resized();
    bool take_seeked() { const bool r = seeked_; seeked_ = false; return r; }
    bool take_marked() { const bool r = marked_; marked_ = false; return r; }

private:
    static DWORD WINAPI start_thread(void* self);
    bool start_mf();
    void create_device();
    bool create();
    void join();
    void apply_seek();
    IMFMediaEngineEx* engine_ = nullptr;
    struct IUnknown* manager_ = nullptr;
    ID3D11Device* device_ = nullptr;
    HWND video_ = nullptr, notify_ = nullptr;
    UINT msg_ = 0;
    std::wstring path_;
    std::vector<u8> head_;
    HANDLE thread_ = nullptr;
    LONG generation_ = 0;
    PlayerState state_ = PlayerState::Closed;
    bool mf_ok_ = false, seeking_ = false, seeked_ = false, marked_ = false;
    double want_ = -1;
    struct IUnknown* effect_ = nullptr;
    Sound* sound_ = nullptr;  // vive dentro de effect_
    float in_ = 1, out_ = 1;
};

}  // namespace lc
