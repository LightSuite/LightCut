// Vista previa con Media Foundation (IMFMediaEngine) dentro de una ventana hija.
#pragma once
#include <windows.h>
#include "../core/bytes.h"

struct IMFMediaEngineEx;

namespace lc {

enum class PlayerState : u8 { Closed, Loading, Ready, NoVideo, Failed };

class Player {
public:
    // Los avisos llegan a notify como mensaje msg, con el evento en wParam y la
    // generación en lParam (para descartar los de un archivo ya cerrado).
    bool open(HWND video, HWND notify, UINT msg, const wchar_t* path);
    void close();
    void shutdown();
    void on_event(WPARAM event, LPARAM generation);
    PlayerState state() const { return state_; }
    void play();
    void pause();
    bool playing() const;
    void seek(double seconds);  // agrupa: si hay uno en curso, queda solo el último
    double time() const;
    void resized();
    bool take_seeked() { const bool r = seeked_; seeked_ = false; return r; }

private:
    bool start_mf();
    void apply_seek();
    IMFMediaEngineEx* engine_ = nullptr;
    struct IUnknown* manager_ = nullptr;
    HWND video_ = nullptr;
    LONG generation_ = 0;
    PlayerState state_ = PlayerState::Closed;
    bool mf_ = false, seeking_ = false, seeked_ = false;
    double want_ = -1;
};

}  // namespace lc
