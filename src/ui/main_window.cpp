#include "main_window.h"
#include "../core/new_sound.h"
#include <math.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <windowsx.h>
#include <algorithm>
#include "../app_version.h"
#include "../core/format.h"

namespace lc {

namespace {

enum Id : int {
    kOpen = 1, kUndo, kMore, kPrev, kPlay, kNext, kMarkIn, kMarkOut, kIn, kOut, kMove, kKeep, kRemove, kExact, kStrip, kCut,
    kCancel, kFolder, kCopy, kCodec, kDrop, kAdd, kBack, kJoin, kLoop, kMute, kGain, kVolume, kApply, kKeys, kPlayCut,
    kTxtFile = 40, kTxtInfo, kTxtIn, kTxtOut, kTxtLen, kTxtSize, kTxtNote, kTxtPreview, kTxtTitle, kTxtMore,
    kRows = 100,  // fila i: +0 texto, +1 subir, +2 bajar, +3 quitar
    kKeyRow = 1000, kKeyTitle = 1100,  // página de atajos
    kMenuSaveAs = 2000, kMenuJoin, kMenuKeys, kMenuAbout, kMenuLang = 2010, kMenuTheme = 2020,
};

constexpr UINT kMsgPlayer = WM_APP + 1, kMsgProgress = WM_APP + 2, kMsgDone = WM_APP + 3, kMsgCommand = WM_APP + 4;
constexpr UINT_PTR kTimer = 1;
constexpr float kMargin = 16, kBottom = 286, kTop = 52;
constexpr float kKnob = 7;  // radio del botón de los deslizadores
constexpr double kMaxGain = 30;
constexpr size_t kMaxKeys = 200000;
constexpr size_t kMaxJoin = 100;

const wchar_t kIcoPlay[] = L"\xE768", kIcoPause[] = L"\xE769", kIcoPrev[] = L"\xE892", kIcoNext[] = L"\xE893", kIcoCut[] = L"\xE8C6",
              kIcoFolder[] = L"\xE838", kIcoCopy[] = L"\xE8C8", kIcoUndo[] = L"\xE7A7", kIcoMore[] = L"\xE712", kIcoVideo[] = L"\xE714",
              kIcoWarn[] = L"\xE7BA", kIcoInfo[] = L"\xE946", kIcoOk[] = L"\xE73E", kIcoUp[] = L"\xE70E", kIcoDown[] = L"\xE70D",
              kIcoClose[] = L"\xE711", kIcoAdd[] = L"\xE710", kIcoSound[] = L"\xE767", kIcoMute[] = L"\xE74F", kIcoKeys[] = L"\xE765";

MainWindow* self(HWND h) { return reinterpret_cast<MainWindow*>(GetWindowLongPtrW(h, GWLP_USERDATA)); }

std::wstring fps_text(const Movie& m) {
    const Track& v = m.v();
    if (v.duration <= 0) return L"";
    const u64 c = u64(double(v.count) * v.timescale / double(v.duration) * 100 + 0.5);
    std::wstring s = format_number(c / 100);
    if (c % 100) {
        s += decimal_point();
        s += wchar_t(L'0' + c % 100 / 10);
        if (c % 10) s += wchar_t(L'0' + c % 10);
    }
    return s + L" fps";
}

// Página de atajos: dos columnas. «&» une teclas que se pulsan juntas y «/» separa alternativas.
struct Shortcut { const wchar_t *keys, *keys_en, *es, *en; };  // sin teclas: título de un grupo
const Shortcut kShortcuts[] = {
    {nullptr, nullptr, L"Reproducir", L"Playback"},
    {L"Espacio", L"Space", L"Reproducir o pausar", L"Play or pause"},
    {L"Ctrl & L", L"Ctrl & L", L"Repetir lo marcado", L"Loop the marked part"},
    {L"↑ / ↓", L"↑ / ↓", L"Volumen de salida", L"Output volume"},
    {L"M", L"M", L"Silenciar", L"Mute"},
    {nullptr, nullptr, L"Moverse", L"Navigation"},
    {L"← / →", L"← / →", L"Un fotograma", L"One frame"},
    {L"Mayús & ← / →", L"Shift & ← / →", L"Un fotograma clave", L"One keyframe"},
    {L"Inicio / Fin", L"Home / End", L"Al comienzo o al final", L"To the beginning or end"},
    {nullptr, nullptr, L"Marcar", L"Marking"},
    {L"I / O", L"I / O", L"Empezar o terminar aquí", L"Start or end here"},
    {L"Ctrl & A", L"Ctrl & A", L"Marcar todo el video", L"Mark the whole video"},
    {L"Ctrl & Z", L"Ctrl & Z", L"Deshacer", L"Undo"},
    {nullptr, nullptr, L"Línea de tiempo", L"Timeline"},  // desde aquí, segunda columna
    {L"Z / X", L"Z / X", L"Acercar a lo marcado, ver todo", L"Zoom to marked part, show all"},
    {L"+ / −", L"+ / −", L"Acercar o alejar", L"Zoom in or out"},
    {L"Ctrl & Rueda", L"Ctrl & Wheel", L"Acercar o alejar", L"Zoom in or out"},
    {L"Rueda", L"Wheel", L"Desplazar", L"Scroll"},
    {nullptr, nullptr, L"Archivo", L"File"},
    {L"Ctrl & O", L"Ctrl & O", L"Abrir", L"Open"},
    {L"Ctrl & Mayús & R", L"Ctrl & Shift & R", L"Cortar", L"Cut"},
    {L"Ctrl & S", L"Ctrl & S", L"Cortar y guardar como", L"Cut and save as"},
    {L"Esc", L"Esc", L"Cancelar", L"Cancel"},
    {nullptr, nullptr, L"Controles", L"Controls"},
    {L"Tab", L"Tab", L"Pasar al siguiente", L"Go to the next one"},
    {L"← / →", L"← / →", L"Mover el control enfocado", L"Move the focused control"},
};
constexpr int kSecondColumn = 13;

bool is_level(int id) { return id == kGain || id == kVolume; }

bool is_sound(int id) { return is_level(id) || id == kApply; }

bool is_handle(int id) { return id == kIn || id == kOut || id == kMove; }

// El límite entre fotogramas más cercano a t.
i64 edge(const Movie& m, i64 t) {
    const i64 f = FrameNav::frame_at(m, min_of(t, m.end_ticks() - 1)), e = FrameNav::frame_end(m, f);
    return t - f < e - t ? f : e;
}

}  // namespace

std::wstring Doc::name() const {
    const size_t at = path.find_last_of(L"\\/");
    return at == std::wstring::npos ? path : path.substr(at + 1);
}

bool Job::step(u64 done, u64 total) {
    const LONG p = total ? LONG(double(done) / double(total) * 1000) : 1000;
    if (InterlockedExchange(&permille, p) != p) PostMessageW(notify, kMsgProgress, 0, 0);
    return !cancel;
}

DWORD WINAPI Job::run(void* arg) {
    Job* j = static_cast<Job*>(arg);
    SetThreadExecutionState(ES_CONTINUOUS | ES_SYSTEM_REQUIRED);  // no suspender a mitad de una copia
    j->result = export_movie(j->plan, j->sources.data(), j->sources.size(), j->dest, j, j->gain);
    PostMessageW(j->notify, kMsgDone, 0, 0);
    return 0;
}

// --- creación y mensajes ---

bool MainWindow::create(HINSTANCE inst, const std::vector<std::wstring>& files) {
    load_config(cfg_);
    apply_language();
    pal_ = make_palette(ThemeMode(cfg_.theme));
    if (!cv_.init()) return false;

    WNDCLASSEXW c = {};
    c.cbSize = sizeof c;
    c.style = CS_DBLCLKS;
    c.lpfnWndProc = proc;
    c.hInstance = inst;
    c.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(101));
    c.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    c.lpszClassName = L"LightCutWindow";
    RegisterClassExW(&c);
    c.lpfnWndProc = video_proc;
    c.hbrBackground = HBRUSH(GetStockObject(BLACK_BRUSH));
    c.lpszClassName = L"LightCutVideo";
    RegisterClassExW(&c);

    h_ = CreateWindowExW(WS_EX_ACCEPTFILES, L"LightCutWindow", L"LightCut", WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, CW_USEDEFAULT, CW_USEDEFAULT,
                         CW_USEDEFAULT, CW_USEDEFAULT, nullptr, nullptr, inst, this);
    if (!h_) return false;
    s_ = float(GetDpiForWindow(h_)) / 96;
#ifdef LIGHTCUT_TEST_SCALE  // capturas a otra escala sin tocar la del monitor
    s_ = LIGHTCUT_TEST_SCALE;
#endif
    video_ = CreateWindowExW(0, L"LightCutVideo", tr(L"Vista previa", L"Preview"), WS_CHILD | WS_CLIPSIBLINGS, 0, 0, 16, 16, h_, nullptr, inst, nullptr);
    apply_window_theme(h_, pal_);

    // Tamaño guardado, sin salirse nunca del monitor.
    MONITORINFO mi = {};
    mi.cbSize = sizeof mi;
    GetMonitorInfoW(MonitorFromWindow(h_, MONITOR_DEFAULTTONEAREST), &mi);
    const int mw = mi.rcWork.right - mi.rcWork.left, mh = mi.rcWork.bottom - mi.rcWork.top;
    const int w = min_of(int(float(cfg_.w ? cfg_.w : 1040) * s_), mw), h = min_of(int(float(cfg_.h ? cfg_.h : 760) * s_), mh);
    SetWindowPos(h_, nullptr, mi.rcWork.left + (mw - w) / 2, mi.rcWork.top + (mh - h) / 2, w, h, SWP_NOZORDER | SWP_NOACTIVATE);
    layout();
    ShowWindow(h_, cfg_.maximized ? SW_SHOWMAXIMIZED : SW_SHOWDEFAULT);
    UpdateWindow(h_);
    if (!files.empty()) open_files(files);
    return true;
}

LRESULT CALLBACK MainWindow::proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_NCCREATE) SetWindowLongPtrW(h, GWLP_USERDATA, LONG_PTR(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams));
    MainWindow* t = self(h);
    if (!t) return DefWindowProcW(h, m, w, l);
    t->h_ = h;
    return t->handle(m, w, l);
}

LRESULT CALLBACK MainWindow::video_proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_NCHITTEST) return HTTRANSPARENT;  // los clics y archivos soltados llegan a la ventana
    return DefWindowProcW(h, m, w, l);
}

LRESULT MainWindow::handle(UINT m, WPARAM w, LPARAM l) {
    const float x = float(GET_X_LPARAM(l)) / s_, y = float(GET_Y_LPARAM(l)) / s_;
    switch (m) {
    case WM_PAINT: paint(); return 0;
    case WM_ERASEBKGND: return 1;
    case WM_SIZE:
        if (w != SIZE_MINIMIZED && video_) refresh();
        return 0;
    case WM_GETMINMAXINFO:
    {
        // Con mucha escala, el mínimo nunca pasa del área de trabajo.
        MONITORINFO mi = {};
        mi.cbSize = sizeof mi;
        GetMonitorInfoW(MonitorFromWindow(h_, MONITOR_DEFAULTTONEAREST), &mi);
        reinterpret_cast<MINMAXINFO*>(l)->ptMinTrackSize = {min_of(LONG(820 * s_), mi.rcWork.right - mi.rcWork.left),
                                                            min_of(LONG(560 * s_), mi.rcWork.bottom - mi.rcWork.top)};
        return 0;
    }
    case WM_DPICHANGED: {
        s_ = float(HIWORD(w)) / 96;
        const RECT& r = *reinterpret_cast<RECT*>(l);
        SetWindowPos(h_, nullptr, r.left, r.top, r.right - r.left, r.bottom - r.top, SWP_NOZORDER | SWP_NOACTIVATE);
        refresh();
        return 0;
    }
    case WM_SETTINGCHANGE: case WM_SYSCOLORCHANGE: case WM_THEMECHANGED:
        pal_ = make_palette(ThemeMode(cfg_.theme));
        apply_window_theme(h_, pal_);
        refresh();
        break;
    case WM_GETOBJECT: return uia_get_object(h_, w, l, this);
    case WM_SETFOCUS: case WM_KILLFOCUS: InvalidateRect(h_, nullptr, FALSE); return 0;

    case WM_DROPFILES: {
        const HDROP d = HDROP(w);
        std::vector<std::wstring> files;
        for (UINT i = 0, n = DragQueryFileW(d, 0xFFFFFFFF, nullptr, 0); i < n && i < kMaxJoin; i++) {
            std::wstring f(DragQueryFileW(d, i, nullptr, 0) + 1, L'\0');
            f.resize(DragQueryFileW(d, i, &f[0], UINT(f.size())));
            files.push_back(f);
        }
        DragFinish(d);
        if (!IsWindowEnabled(h_)) return 0;  // hay un diálogo abierto
        SetForegroundWindow(h_);
        open_files(files);
        return 0;
    }

    case WM_LBUTTONDOWN: case WM_LBUTTONDBLCLK: {
        SetFocus(h_);
        cut_preview_ = false;
        focus_ring_ = false;
        const int id = hit(x, y);
        const Widget* t = find(id);
        // Con doble clic en Cortar, el segundo caería en Cancelar o cortaría otra vez.
        if (m == WM_LBUTTONDBLCLK && t && (id != pressed_ || t->kind == Kind::Primary)) return 0;
        pressed_ = id;
        if (t && t->kind == Kind::Handle && t->enabled) {
            drag_ = id == kIn ? Drag::In : id == kOut ? Drag::Out : Drag::Move;
            drag_start_ = marks_;
            drag_pos_ = pos_;
            drag_moved_ = false;
            drag_off_ = id == kMove ? x : x - x_of(double(id == kIn ? marks_.in : marks_.out));
            drag_grab_ = t_of(x) - double(marks_.in);
            focus_ = id;
            resume_drag_ = player_.playing();
            loop_pending_ = false;
            player_.pause();
        } else if (t && t->kind == Kind::Slider && t->enabled) {
            focus_ = id;
            if (m == WM_LBUTTONDBLCLK) set_level(id, id == kGain ? 0 : 100);
            else { drag_ = Drag::Slider; drag_to(x); }
        } else if (t && t->focusable()) {
            down_ = id;
            focus_ = id;
        } else if (screen_ == Screen::Edit && !job_ && scroll_.w > 0 && scroll_.has(x, y)) {
            drag_ = Drag::Scroll;
            drag_off_ = x;
        } else if (screen_ == Screen::Edit && !job_ && tl_hit_.has(x, y)) {
            drag_ = Drag::Head;
            resume_drag_ = player_.playing();
            player_.pause();
            drag_to(x);
        } else if (screen_ == Screen::Edit && preview_.has(x, y)) {
            toggle_play();
        }
        if (drag_ != Drag::None || down_) SetCapture(h_);
        InvalidateRect(h_, nullptr, FALSE);
        return 0;
    }
    case WM_MOUSEMOVE: {
        if (drag_ != Drag::None) { drag_to(x); return 0; }
        const int id = hit(x, y);
        if (id != hover_) {
            hover_ = id;
            TRACKMOUSEEVENT t = {sizeof t, TME_LEAVE, h_, 0};
            TrackMouseEvent(&t);
            InvalidateRect(h_, nullptr, FALSE);
        }
        return 0;
    }
    case WM_MOUSELEAVE: hover_ = 0; InvalidateRect(h_, nullptr, FALSE); return 0;
    case WM_LBUTTONUP: {
        const int id = down_;
        if (drag_ == Drag::Move && !drag_moved_) { drag_ = Drag::Head; drag_to(x); }  // solo fue un clic
        if (GetCapture() == h_) ReleaseCapture();
        if (id && hit(x, y) == id) command(id);
        return 0;
    }
    case WM_CAPTURECHANGED:
        if ((drag_ == Drag::In || drag_ == Drag::Out || drag_ == Drag::Move) && !(drag_start_ == marks_)) undo_.push_back(drag_start_);
        if (resume_drag_) {  // venía reproduciendo: seguir desde donde quedó el cabezal
            resume_drag_ = false;
            if (screen_ == Screen::Edit && !job_ && player_.state() == PlayerState::Ready) {
                go(pos_);
                loop_pending_ = true;
            }
        }
        drag_ = Drag::None;
        down_ = 0;
        refresh();
        return 0;
    case WM_SETCURSOR: {
        POINT p;
        GetCursorPos(&p);
        ScreenToClient(h_, &p);
        const Widget* t = LOWORD(l) == HTCLIENT ? find(hit(float(p.x) / s_, float(p.y) / s_)) : nullptr;
        if (drag_ == Drag::Move || (drag_ == Drag::None && t && t->id == kMove && t->enabled)) { SetCursor(LoadCursorW(nullptr, IDC_SIZEALL)); return TRUE; }
        if (drag_ == Drag::In || drag_ == Drag::Out || (t && t->kind == Kind::Handle && t->enabled)) { SetCursor(LoadCursorW(nullptr, IDC_SIZEWE)); return TRUE; }
        if (t && t->kind == Kind::Drop) { SetCursor(LoadCursorW(nullptr, IDC_HAND)); return TRUE; }
        break;
    }
    case WM_MOUSEWHEEL: {
        POINT p = {GET_X_LPARAM(l), GET_Y_LPARAM(l)};
        ScreenToClient(h_, &p);
        const double n = GET_WHEEL_DELTA_WPARAM(w) / 120.0;
        const int over = hit(float(p.x) / s_, float(p.y) / s_);
        if (is_level(over)) {
            const Widget* t = find(over);
            wheel_ += GET_WHEEL_DELTA_WPARAM(w);
            if (t->enabled && wheel_ / WHEEL_DELTA) set_level(over, t->num + wheel_ / WHEEL_DELTA * t->small_step);
            wheel_ %= WHEEL_DELTA;
        } else if (screen_ == Screen::Edit) {
            if (GET_KEYSTATE_WPARAM(w) & MK_CONTROL) zoom(float(p.x) / s_, pow(0.8, n));
            else pan(-n * (v1_ - v0_) * 0.1);
        } else if (screen_ == Screen::Join) {
            wheel_ += GET_WHEEL_DELTA_WPARAM(w);  // los paneles táctiles mandan fracciones
            list_first_ = max_of(0, list_first_ - wheel_ / WHEEL_DELTA);
            wheel_ %= WHEEL_DELTA;
            refresh();
        }
        return 0;
    }
    case WM_CONTEXTMENU: {
        POINT p = {GET_X_LPARAM(l), GET_Y_LPARAM(l)};
        if (p.x == -1 && p.y == -1) { p = {LONG(kMargin * s_), LONG(kTop * s_)}; ClientToScreen(h_, &p); }
        menu(p);
        return 0;
    }
    case WM_KEYDOWN: case WM_SYSKEYDOWN:
        // Mantener Enter no debe cortar y enseguida cancelar, ni Ctrl+Mayús+R cortar varias veces.
        if ((w == VK_RETURN || w == VK_SPACE || w == 'R' || w == 'L' || w == 'M') && (l & 1 << 30)) return 0;
        if (m == WM_KEYDOWN && key(w)) return 0;
        break;

    case WM_TIMER:
        if (w == kTimer && screen_ == Screen::Edit) {
            if (loop_pending_) return 0;  // la búsqueda al inicio avisará cuándo reproducir
            const double t = player_.time() + FrameNav::mf_shift(mov(), pos_);
            const bool seen = double(pos_) >= v0_ && double(pos_) <= v1_;  // si se desplazó la vista, no pelear con la persona
            const i64 now = i64(t * mov().v().timescale);
            const bool playing = player_.playing();
            if (cfg_.loop && !job_ && (playing ? now >= marks_.out : player_.ended())) {
                loop_back();
            } else if (playing) {
                pos_ = min_of(now, mov().end_ticks());
                if (seen) follow(pos_);
                if (cut_preview_ && !cfg_.loop && !job_ && now >= marks_.out) {  // la prueba termina en el fin; con bucle, loop_back ya repite
                    cut_preview_ = false;
                    player_.pause();
                    KillTimer(h_, kTimer);
                    go(FrameNav::frame_at(mov(), marks_.out - 1));
                    refresh();
                } else {
                    invalidate({0, preview_.b(), 10000, 8 + 32 + 6 + 76});
                    const bool was = limited_ != 0;
                    if (player_.limited() < 0.94f) limited_ = GetTickCount64() + 800;  // más de medio dB
                    else if (limited_ && GetTickCount64() > limited_) limited_ = 0;
                    if (was != (limited_ != 0)) refresh();
                }
            } else {
                cut_preview_ = false;
                KillTimer(h_, kTimer);
                refresh();
            }
        }
        return 0;
    case kMsgPlayer: {
        const PlayerState before = player_.state();
        player_.on_event(w, l);
        const bool seeked = player_.take_seeked();
        if (player_.take_marked() && cfg_.loop && screen_ == Screen::Edit && !job_ && !loop_pending_ && player_.playing()) loop_back();
        if (seeked && loop_pending_) {
            loop_pending_ = false;
            if (screen_ == Screen::Edit && !job_ && player_.state() == PlayerState::Ready) {
                player_.play();
                arm_loop();
                SetTimer(h_, kTimer, 33, nullptr);
                refresh();
            } else {
                KillTimer(h_, kTimer);
                refresh();
            }
        }
        if (player_.state() != before) {
            if (player_.state() != PlayerState::Ready) loop_pending_ = false;
            place_video();
            refresh();
        }
        return 0;
    }
    case kMsgProgress: invalidate(data_); return 0;
    case kMsgDone: finish_export(); return 0;
    case kMsgCommand: {
        const Widget* t = find(int(w));
        if (t && t->focusable() && IsWindowEnabled(h_) && drag_ == Drag::None) command(int(w));
        return 0;
    }

    case WM_CLOSE:
        if (job_) {  // cancelar y cerrar cuando el temporal ya esté borrado
            closing_ = true;
            InterlockedExchange(&job_->cancel, 1);
            return 0;
        }
        DestroyWindow(h_);
        return 0;
    case WM_QUERYENDSESSION:
        if (job_) {
            ShutdownBlockReasonCreate(h_, tr(L"Terminando de guardar el video", L"Finishing saving the video"));
            return FALSE;
        }
        return TRUE;
    case WM_DESTROY: {
        WINDOWPLACEMENT p = {};
        p.length = sizeof p;
        if (GetWindowPlacement(h_, &p)) {
            cfg_.w = int(float(p.rcNormalPosition.right - p.rcNormalPosition.left) / s_ + 0.5f);
            cfg_.h = int(float(p.rcNormalPosition.bottom - p.rcNormalPosition.top) / s_ + 0.5f);
            cfg_.maximized = p.showCmd == SW_SHOWMAXIMIZED;
        }
        save_config(cfg_);
        player_.shutdown();
        uia_detach(h_);
        PostQuitMessage(0);
        return 0;
    }
    }
    return DefWindowProcW(h_, m, w, l);
}

// --- archivos ---

void MainWindow::show_empty(const std::wstring& error) {
    ReleaseCapture();
    player_.close();
    loop_pending_ = false;
    KillTimer(h_, kTimer);
    screen_ = Screen::Empty;
    doc_.reset();
    list_.clear();
    keys_.clear();
    undo_.clear();
    empty_error_ = error;
    focus_ = kDrop;
    SetWindowTextW(h_, L"LightCut");
    place_video();
    refresh();
    screen_changed();
    uia_announce(h_, this, error);
}

// UI Automation no puede quedar esperando a que se cierre un diálogo o un menú.
void MainWindow::uia_invoke(int id) { PostMessageW(h_, kMsgCommand, WPARAM(id), 0); }

void MainWindow::toggle_keys() {
    if (job_) return;
    if (screen_ == Screen::Keys) {
        screen_ = back_;
        focus_ = back_focus_;
    } else {
        ReleaseCapture();
        if (player_.playing() || loop_pending_) toggle_play();
        back_ = screen_;
        back_focus_ = focus_;
        screen_ = Screen::Keys;
        focus_ = kKeys;
    }
    refresh();
    screen_changed();
}

void MainWindow::screen_changed() {
    uia_structure_changed(h_, this);
    uia_focus_changed(h_, this, focus_);
}

void MainWindow::open_files(std::vector<std::wstring> files) {
    if (job_ || files.empty()) return;
    if (screen_ == Screen::Keys) toggle_keys();
    loop_pending_ = false;
    ReleaseCapture();  // un arrastre a medias es del video que se va
    const HCURSOR old = SetCursor(LoadCursorW(nullptr, IDC_WAIT));
    std::sort(files.begin(), files.end(), [](const std::wstring& a, const std::wstring& b) { return StrCmpLogicalW(a.c_str(), b.c_str()) < 0; });
    const bool join = files.size() > 1 || screen_ == Screen::Join;
    std::vector<std::unique_ptr<Doc>> opened;
    std::wstring error;
    for (const std::wstring& f : files) {
        std::unique_ptr<Doc> d(new Doc);
        d->path = full_path(f);
        Err e = d->src.open(d->path.c_str());
        if (e == Err::Ok) e = open_movie(d->src, d->movie);
        if (e == Err::Ok) opened.push_back(static_cast<std::unique_ptr<Doc>&&>(d));
        else error = d->name() + L": " + error_text(e);
    }
    SetCursor(old);
    done_text_.clear();
    done_path_.clear();
    if (screen_ == Screen::Edit && opened.size() < (join ? 2 : 1)) {  // conservar lo que ya estaba abierto
        replan();
        notes_.insert(notes_.begin(), {error, true});
        refresh();
        uia_announce(h_, this, error);
        return;
    }

    if (join) {
        if (screen_ != Screen::Join) {
            if (opened.empty()) { show_empty(error); return; }
            player_.close();
            doc_.reset();
            list_.clear();
            list_first_ = 0;
        }
        for (auto& d : opened)
            if (list_.size() < kMaxJoin) list_.push_back(static_cast<std::unique_ptr<Doc>&&>(d));
        screen_ = Screen::Join;
        focus_ = kJoin;
        SetWindowTextW(h_, L"LightCut");
        check_join();
        if (!error.empty()) notes_.insert(notes_.begin(), {error, true});
        place_video();
        refresh();
        screen_changed();
        uia_announce(h_, this, error);
        return;
    }
    if (opened.empty()) { show_empty(error); return; }

    player_.close();
    KillTimer(h_, kTimer);
    list_.clear();
    doc_ = static_cast<std::unique_ptr<Doc>&&>(opened[0]);
    screen_ = Screen::Edit;
    gain_ = 0;
    limited_ = 0;
    apply_levels();
    keys_ok_ = collect_keys(mov(), keys_, kMaxKeys);
    std::sort(keys_.begin(), keys_.end());
    marks_ = {mov().begin_ticks(), mov().end_ticks(), false};
    length_ = marks_.out - marks_.in;
    undo_.clear();
    pos_ = marks_.in;
    v0_ = double(marks_.in);
    v1_ = double(marks_.out);
    focus_ = kPlay;
    SetWindowTextW(h_, (doc_->name() + L" - LightCut").c_str());
    replan();
    refresh();
    UpdateWindow(h_);  // la línea de tiempo aparece antes de cargar el reproductor
    std::vector<u8> head;
    const bool shows = !mov().v().fragmented || preview_header(doc_->movie, head) == Err::Ok;
    player_.open(video_, h_, kMsgPlayer, shows ? doc_->path.c_str() : L"", static_cast<std::vector<u8>&&>(head));
    go(pos_);  // puede haber una parte oculta antes del comienzo
    place_video();
    refresh();
    screen_changed();
}

void MainWindow::open_dialog(bool add) {
    IFileOpenDialog* d = nullptr;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&d)))) return;
    const COMDLG_FILTERSPEC types[] = {{tr(L"Videos MP4, MOV y M4V", L"MP4, MOV and M4V videos"), L"*.mp4;*.mov;*.m4v"}, {tr(L"Todos los archivos", L"All files"), L"*.*"}};
    d->SetFileTypes(2, types);
    DWORD o = 0;
    d->GetOptions(&o);
    d->SetOptions(o | FOS_ALLOWMULTISELECT | FOS_FILEMUSTEXIST | FOS_FORCEFILESYSTEM);
    std::vector<std::wstring> files;
    IShellItemArray* items = nullptr;
    if (SUCCEEDED(d->Show(h_)) && SUCCEEDED(d->GetResults(&items))) {
        DWORD n = 0;
        items->GetCount(&n);
        for (DWORD i = 0; i < n && i < kMaxJoin; i++) {
            IShellItem* it = nullptr;
            wchar_t* p = nullptr;
            if (SUCCEEDED(items->GetItemAt(i, &it)) && SUCCEEDED(it->GetDisplayName(SIGDN_FILESYSPATH, &p))) files.push_back(p);
            CoTaskMemFree(p);
            if (it) it->Release();
        }
        items->Release();
    }
    d->Release();
    if (files.empty()) return;
    if (add && screen_ == Screen::Edit) {  // unir el video abierto con otros
        files.insert(files.begin(), doc_->path);
        if (files.size() > 1 && files[1] == files[0] && files.size() == 2) files.pop_back();
    }
    open_files(files);
}

std::wstring MainWindow::save_dialog() {
    IFileSaveDialog* d = nullptr;
    std::wstring r;
    const Doc& first = screen_ == Screen::Join ? *list_[0] : *doc_;
    if (FAILED(CoCreateInstance(CLSID_FileSaveDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&d)))) return r;
    const std::wstring name = free_name(first.path, screen_ == Screen::Join ? tr(L"unido", L"joined") : tr(L"corte", L"cut"));
    const wchar_t* dot = PathFindExtensionW(name.c_str());
    const std::wstring ext = *dot ? dot + 1 : L"mp4", mask = L"*." + ext;
    const COMDLG_FILTERSPEC type = {L"Video", mask.c_str()};
    d->SetFileTypes(1, &type);
    d->SetDefaultExtension(ext.c_str());
    d->SetFileName(name.substr(name.find_last_of(L"\\/") + 1).c_str());
    DWORD o = 0;
    d->GetOptions(&o);
    d->SetOptions((o | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST) & ~DWORD(FOS_OVERWRITEPROMPT));  // nunca se reemplaza nada
    IShellItem* it = nullptr;
    wchar_t* p = nullptr;
    if (SUCCEEDED(d->Show(h_)) && SUCCEEDED(d->GetResult(&it)) && SUCCEEDED(it->GetDisplayName(SIGDN_FILESYSPATH, &p))) r = p;
    CoTaskMemFree(p);
    if (it) it->Release();
    d->Release();
    return r;
}

void MainWindow::check_join() {
    list_error_.assign(list_.size(), std::wstring());
    notes_.clear();
    plan_err_ = list_.size() < 2 ? Err::EmptyRange : Err::Ok;
    std::vector<Movie*> movies;
    std::vector<Segment> segs;
    for (size_t i = 0; i < list_.size(); i++) {
        Movie& m = list_[i]->movie;
        JoinDiff d;
        if (i && can_join(list_[0]->movie, m, d) != Err::Ok) {
            list_error_[i] = diff_text(d);
            plan_err_ = Err::JoinMismatch;
        }
        movies.push_back(&m);
        segs.push_back({u32(i), m.seconds(m.begin_ticks()), m.seconds(m.end_ticks())});
    }
    if (plan_err_ == Err::JoinMismatch) { notes_.push_back({error_text(plan_err_), true}); return; }
    if (plan_err_ != Err::Ok) return;
    plan_err_ = make_plan(movies, segs, {false, cfg_.strip != 0}, plan_);
    if (plan_err_ != Err::Ok) notes_.push_back({error_text(plan_err_), true});
    else for (const std::wstring& t : warning_texts(plan_)) notes_.push_back({t, false});
}

// --- edición ---

std::wstring MainWindow::clock(double seconds, int dec) const { return format_time(seconds, dec, decimal_point()); }

void MainWindow::replan() {
    if (!doc_) return;
    const i64 a = mov().begin_ticks(), b = mov().end_ticks();
    std::vector<Segment> segs;
    if (!marks_.remove) segs.push_back({0, sec(marks_.in), sec(marks_.out)});
    else {
        if (marks_.in > a) segs.push_back({0, sec(a), sec(marks_.in)});
        if (marks_.out < b) segs.push_back({0, sec(marks_.out), sec(b)});
    }
    plan_err_ = make_plan({&doc_->movie}, segs, {cfg_.exact != 0, cfg_.strip != 0}, plan_);
    notes_.clear();
    if (plan_err_ != Err::Ok) { notes_.push_back({error_text(plan_err_), true}); return; }
    if (resound()) expect_new_sound(plan_);
    const bool middle = marks_.remove && plan_.segs.size() == 2;
    std::wstring t = start_notice(plan_.segs[0]);
    if (!t.empty()) notes_.push_back({t, false});
    if (middle) {
        const SegInfo& s = plan_.segs[1];
        if (s.real_in < s.want_in - 0.0005)
            notes_.push_back({std::wstring(tr(L"Pediste seguir en ", L"You asked to resume at ")) + clock(s.want_in) + tr(L"; seguirá en ", L"; it will resume at ") +
                              clock(s.real_in) + tr(L", el fotograma clave anterior.", L", the previous keyframe."), false});
    }
    if (resound())
        notes_.push_back({std::wstring(tr(L"El sonido se guardará a ", L"The sound will be saved at ")) + gain_text() + tr(L", recodificado en AAC; el video se copia intacto.", L", re-encoded to AAC; the video is copied untouched."), false});
    for (const std::wstring& x : warning_texts(plan_)) notes_.push_back({x, false});
}

void MainWindow::set_marks(const Marks& m, bool undoable, i64 length) {
    if (marks_ == m) return;
    if (undoable) undo_.push_back(marks_);
    if (undo_.size() > 500) undo_.erase(undo_.begin());
    marks_ = m;
    length_ = length ? length : m.out - m.in;
    done_text_.clear();
    arm_loop();
    replan();
    const bool bar = find(kMove) != nullptr;
    refresh();
    uia_value_changed(h_, this, kIn);
    uia_value_changed(h_, this, kOut);
    if (bar != (find(kMove) != nullptr)) uia_structure_changed(h_, this);
    else if (bar) uia_value_changed(h_, this, kMove);
}

Marks MainWindow::moved(i64 t) const {
    const Movie& m = mov();
    const i64 a = m.begin_ticks(), b = m.end_ticks(), last = b - length_;
    Marks k = marks_;
    k.in = min_of(edge(m, max_of(a, min_of(t, last))), FrameNav::frame_at(m, b - 1));
    k.out = t >= last ? b : max_of(edge(m, min_of(k.in + length_, b)), FrameNav::frame_end(m, k.in));
    return k;
}

i64 MainWindow::mark_at(int id) const {
    const i64 t = min_of(pos_, mov().end_ticks() - 1);
    return id == kMarkIn ? FrameNav::frame_at(mov(), t) : FrameNav::frame_end(mov(), t);
}

void MainWindow::go(i64 t, bool show) {
    loop_pending_ = false;
    pos_ = max_of(mov().begin_ticks(), min_of(t, mov().end_ticks()));
    if (show) follow(pos_);
    // Un milisegundo dentro del fotograma, para que el redondeo no muestre el anterior.
    player_.seek(max_of(0.0, sec(pos_) - FrameNav::mf_shift(mov(), pos_) + 0.001));
    invalidate({0, preview_.b(), 10000, kBottom});
}

void MainWindow::follow(i64 t) {
    const double len = v1_ - v0_, x = double(t);
    if (x >= v0_ && x <= v1_) return;
    v0_ = x < v0_ ? x - len * 0.1 : x - len * 0.9;
    v1_ = v0_ + len;
    pan(0);
}

void MainWindow::pan(double d) {
    const double a = double(mov().begin_ticks()), b = double(mov().end_ticks()), len = v1_ - v0_;
    v0_ = max_of(a, min_of(v0_ + d, b - len));
    v1_ = v0_ + len;
    refresh();
}

void MainWindow::zoom(float x, double f) {
    const double a = double(mov().begin_ticks()), b = double(mov().end_ticks());
    const double at = max_of(v0_, min_of(t_of(x), v1_)), least = min_of(b - a, 0.5 * mov().v().timescale);
    const double len = max_of(least, min_of((v1_ - v0_) * f, b - a));
    v0_ = at - (at - v0_) / (v1_ - v0_) * len;
    v1_ = v0_ + len;
    pan(0);
}

void MainWindow::view(i64 a, i64 b) {
    v0_ = double(a);
    v1_ = double(b);
    zoom(tl_.x, 1);  // corrige un tramo demasiado corto
}

void MainWindow::toggle_play() {
    if (player_.state() != PlayerState::Ready || job_) return;
    cut_preview_ = false;
    if (loop_pending_) {  // ya está en pausa, volviendo al inicio
        loop_pending_ = false;
        KillTimer(h_, kTimer);
    } else if (player_.playing()) {
        player_.pause();
        const double t = player_.time() + FrameNav::mf_shift(mov(), pos_);
        const i64 now = i64(t * mov().v().timescale);
        go(FrameNav::frame_at(mov(), cfg_.loop ? min_of(now, marks_.out - 1) : now));
        KillTimer(h_, kTimer);
    } else {
        SetTimer(h_, kTimer, 33, nullptr);
        if (cfg_.loop && (pos_ < marks_.in || pos_ >= FrameNav::frame_at(mov(), marks_.out - 1))) { loop_back(); return; }
        if (pos_ >= FrameNav::frame_at(mov(), mov().end_ticks() - 1)) go(restart_ticks());
        player_.play();
        arm_loop();
    }
    refresh();
}

// El reloj de la ventana llega varios fotogramas tarde. El aviso del reproductor también se atrasa un
// poco: se pide 33 ms antes para que no asome lo que sigue a lo marcado.
void MainWindow::arm_loop() {
    player_.mark(cfg_.loop ? sec(marks_.out) - FrameNav::mf_shift(mov(), marks_.out - 1) - 0.033 : -1);
}

// En pausa y sin reproducir hasta que termine la búsqueda: buscando en marcha, a veces no termina nunca.
void MainWindow::loop_back() {
    player_.pause();
    go(marks_.in, double(pos_) >= v0_ && double(pos_) <= v1_);
    loop_pending_ = true;
    refresh();
}

void MainWindow::set_level(int id, double v) {
    if (id == kGain) {
        const int old = gain_;
        gain_ = int(max_of(-kMaxGain, min_of(floor(v + 0.5), kMaxGain)));
        if (cfg_.apply && gain_ != old) { done_text_.clear(); replan(); }
    } else {
        cfg_.volume = int(max_of(0.0, min_of(floor(v + 0.5), 100.0)));
        muted_ = false;
    }
    apply_levels();
    refresh();
    uia_value_changed(h_, this, id);
}

void MainWindow::apply_levels() {
    const double v = muted_ ? 0 : cfg_.volume / 100.0;
    player_.levels(float(pow(10, gain_ / 20.0)), float(v * v));  // el oído no es lineal
}

bool MainWindow::audible() const {
    for (const Track& t : mov().tracks) if (t.is_audio()) return true;
    return false;
}

std::wstring MainWindow::gain_text() const {
    return (gain_ ? gain_ > 0 ? L"+" : L"\x2212" : L"") + format_number(u64(abs(gain_))) + L" dB";
}

void MainWindow::drag_to(float x) {
    if (drag_ == Drag::Slider) {
        if (const Widget* t = find(focus_)) set_level(focus_, t->lo + double((x - t->r.x - kKnob) / (t->r.w - 2 * kKnob)) * (t->hi - t->lo));
        return;
    }
    const Movie& m = mov();
    if (drag_ == Drag::Scroll) {
        const double total = double(m.end_ticks() - m.begin_ticks());
        pan(double(x - drag_off_) / scroll_.w * total);
        drag_off_ = x;
        return;
    }
    if (drag_ == Drag::Move) {
        if (!drag_moved_ && fabsf(x - drag_off_) * s_ < float(GetSystemMetrics(SM_CXDRAG))) return;
        drag_moved_ = true;
        const Marks k = moved(i64(t_of(x) - drag_grab_));
        if (k == marks_) return;
        follow(k.in + i64(drag_grab_));  // la vista sigue al puntero: el inicio puede quedar fuera
        set_marks(k, false, length_);  // el cabezal queda donde estaba: es el índice de la persona
        return;
    }
    const i64 a = m.begin_ticks(), b = m.end_ticks();
    const i64 t = max_of(a, min_of(i64(t_of(drag_ == Drag::Head ? x : x - drag_off_)), b));
    if (drag_ == Drag::Head) { go(FrameNav::frame_at(m, min_of(t, b - 1))); return; }
    Marks k = marks_;
    if (drag_ == Drag::In) {
        k.in = FrameNav::frame_at(m, min_of(t, k.out - 1));
        if (!(k == marks_)) set_marks(k, false);  // sin go(): el cabezal no salta a la manija
    } else {
        k.out = max_of(edge(m, t), FrameNav::frame_end(m, k.in));
        if (!(k == marks_)) set_marks(k, false);
    }
}

// Mueve la manija o la barra enfocada o, si no hay, el cabezal.
void MainWindow::step_focus(int dir, bool key) {
    if (screen_ != Screen::Edit || job_) return;
    loop_pending_ = false;
    cut_preview_ = false;
    player_.pause();
    const Movie& m = mov();
    if (focus_ == kIn && focus_ring_) {
        const i64 t = key ? FrameNav::key(m, marks_.in, dir) : FrameNav::step(m, marks_.in, dir);
        if (t < marks_.out) { follow(t); set_marks({t, marks_.out, marks_.remove}); go(t); }
    } else if (focus_ == kOut && focus_ring_) {
        const i64 o = marks_.out;
        const i64 t = key ? (dir > 0 && FrameNav::key(m, o, 1) <= o ? m.end_ticks() : FrameNav::key(m, o, dir))
                          : dir > 0 ? (o >= m.end_ticks() ? o : FrameNav::frame_end(m, o)) : FrameNav::frame_at(m, o - 1);
        if (t > marks_.in) { follow(t); set_marks({marks_.in, t, marks_.remove}); go(FrameNav::frame_at(m, t - 1)); }
    } else if (focus_ == kMove && focus_ring_) {
        const i64 t = key ? FrameNav::key(m, marks_.in, dir) : FrameNav::step(m, marks_.in, dir);
        const Marks k = moved(t);
        if (!(k == marks_) && !(key && t + length_ > m.end_ticks())) { follow(k.in); set_marks(k, true, length_); go(k.in); }
    } else {
        go(key ? FrameNav::key(m, pos_, dir) : FrameNav::step(m, pos_, dir));
    }
}

void MainWindow::uia_set(int id, double value) {
    if (is_level(id) && !job_ && doc_) { set_level(id, value); return; }
    if (!is_handle(id) || job_ || !doc_) return;
    const Movie& m = mov();
    const i64 t = i64(value * m.v().timescale + 0.5);
    Marks k = marks_;
    if (id == kIn) k.in = FrameNav::frame_at(m, max_of(m.begin_ticks(), min_of(t, k.out - 1)));
    else if (id == kMove) k = moved(t);
    else k.out = max_of(FrameNav::frame_end(m, k.in), t >= m.end_ticks() ? m.end_ticks() : FrameNav::frame_at(m, t));
    follow(id == kOut ? k.out : k.in);
    set_marks(k, true, id == kMove ? length_ : 0);
}

// --- exportación ---

void MainWindow::start_export(const std::wstring& dest) {
    if (job_ || plan_err_ != Err::Ok || dest.empty()) return;
    loop_pending_ = false;
    player_.pause();
    KillTimer(h_, kTimer);
    done_text_.clear();
    done_path_.clear();
    ReleaseCapture();
    drag_ = Drag::None;  // desde aquí el video es del hilo que exporta
    job_.reset(new Job);
    job_->notify = h_;
    job_->plan = plan_;
    job_->dest = dest;
    if (resound()) job_->gain = float(pow(10, gain_ / 20.0));
    if (screen_ == Screen::Join) for (const auto& d : list_) job_->sources.push_back(&d->src);
    else job_->sources.push_back(&doc_->src);
    job_->thread = CreateThread(nullptr, 0, Job::run, job_.get(), 0, nullptr);
    if (!job_->thread) { job_.reset(); notes_.insert(notes_.begin(), {error_text(Err::Internal), true}); }
    focus_ = kCancel;
    refresh();
    screen_changed();
}

void MainWindow::finish_export() {
    if (!job_) return;
    WaitForSingleObject(job_->thread, INFINITE);
    CloseHandle(job_->thread);
    const std::unique_ptr<Job> j(job_.release());
    ShutdownBlockReasonDestroy(h_);
    if (closing_) { DestroyWindow(h_); return; }
    focus_ = screen_ == Screen::Join ? kJoin : kCut;
    if (j->result.err == Err::Ok) {
        const size_t at = j->dest.find_last_of(L"\\/");
        done_path_ = j->dest;
        done_text_ = std::wstring(tr(L"Listo: ", L"Done: ")) + j->dest.substr(at + 1) + L" (" + format_size(j->result.bytes, decimal_point()) + L")";
        focus_ = kFolder;
    } else {
        done_text_ = error_text(j->result.err);
    }
    refresh();
    screen_changed();
    uia_announce(h_, this, done_text_);
    if (j->result.err == Err::CreateFail) {  // carpeta sin permiso: elegir otra
        const std::wstring d = save_dialog();
        if (!d.empty()) start_export(d);
    }
}

void MainWindow::show_result(bool folder) {
    if (done_path_.empty()) return;
    if (folder) {
        LPITEMIDLIST id = nullptr;
        if (SUCCEEDED(SHParseDisplayName(done_path_.c_str(), nullptr, &id, 0, nullptr))) SHOpenFolderAndSelectItems(id, 0, nullptr, 0);
        CoTaskMemFree(id);
        return;
    }
    const size_t n = (done_path_.size() + 2) * sizeof(wchar_t);
    const HGLOBAL g = GlobalAlloc(GHND, sizeof(DROPFILES) + n);
    if (!g) return;
    DROPFILES* d = static_cast<DROPFILES*>(GlobalLock(g));
    d->pFiles = sizeof(DROPFILES);
    d->fWide = TRUE;
    memcpy(d + 1, done_path_.c_str(), (done_path_.size() + 1) * sizeof(wchar_t));
    GlobalUnlock(g);
    bool ok = false;
    if (OpenClipboard(h_)) {
        EmptyClipboard();
        ok = SetClipboardData(CF_HDROP, g) != nullptr;
        CloseClipboard();
    }
    if (!ok) { GlobalFree(g); return; }
    done_text_ = tr(L"Archivo copiado. Pégalo en una carpeta, un correo o un chat.", L"File copied. Paste it into a folder, an email or a chat.");
    refresh();
    uia_announce(h_, this, done_text_);
}

// --- interfaz ---

void MainWindow::apply_language() {
    const bool es = cfg_.lang == 1 || (cfg_.lang == 0 && PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_SPANISH);
    g_lang = es ? Lang::Es : Lang::En;
}

void MainWindow::invalidate(const Rect& r) {
    const RECT p = {LONG(r.x * s_) - 1, LONG(r.y * s_) - 1, LONG(r.r() * s_) + 2, LONG(r.b() * s_) + 2};
    InvalidateRect(h_, &p, FALSE);
}

void MainWindow::refresh() {
    layout();
    place_video();
    InvalidateRect(h_, nullptr, FALSE);
}

Widget& MainWindow::add(int id, Kind k, const Rect& r, const std::wstring& label, const wchar_t* icon) {
    Widget w;
    w.id = id;
    w.kind = k;
    w.r = r;
    w.label = label;
    w.icon = icon;
    wid_.push_back(w);
    return wid_.back();
}

const Widget* MainWindow::find(int id) const {
    for (const Widget& w : wid_)
        if (w.id == id) return &w;
    return nullptr;
}

int MainWindow::hit(float x, float y) const {
    for (size_t i = wid_.size(); i-- > 0;) {
        const Widget& w = wid_[i];
        if (w.kind == Kind::Text) continue;
        Rect r = w.r;
        if (w.id == kMove) r.h += 4;  // hacia arriba taparía el triángulo del cabezal
        else if (w.kind == Kind::Handle) r = {r.x - 6, r.y - 4, r.w + 12, r.h + 8};
        if (r.has(x, y)) return w.id;
    }
    return 0;
}

void MainWindow::layout() {
    RECT c;
    GetClientRect(h_, &c);
    const float w = float(c.right) / s_, h = float(c.bottom) / s_;
    wid_.clear();
    tl_hit_ = scroll_ = preview_ = Rect();
    if (screen_ == Screen::Edit) layout_edit(w, h);
    else if (screen_ == Screen::Join) layout_join(w, h);
    else if (screen_ == Screen::Keys) layout_keys(w, h);
    else {
        add_keys_button(w - kMargin, true);
        const float bw = min_of(w - 48, 600.0f), bh = min_of(h - 48, 320.0f);
        add(kDrop, Kind::Drop, {(w - bw) / 2, (h - bh) / 2, bw, bh}, tr(L"Suelta un video aquí", L"Drop a video here")).name =
            tr(L"Suelta un video aquí o pulsa para elegirlo", L"Drop a video here or press to choose one");
        if (!empty_error_.empty()) add(kTxtNote, Kind::Text, {(w - bw) / 2 + 24, (h + bh) / 2 - 76, bw - 48, 60}, empty_error_);
    }
    // Una manija puede salir un momento de la vista ampliada sin perder el foco.
    if (!find(focus_) && !(screen_ == Screen::Edit && is_handle(focus_) && !(focus_ == kMove && whole()))) focus_ = 0;
}

// Devuelve dónde empieza el botón.
float MainWindow::add_keys_button(float right, bool enabled) {
    const wchar_t* t = tr(L"Atajos", L"Shortcuts");
    const float w = cv_.measure(t, Font::Body) + 50;
    Widget& a = add(kKeys, Kind::Button, {right - w, 10, w, 32}, t, kIcoKeys);
    a.name = tr(L"Atajos de teclado (F1)", L"Keyboard shortcuts (F1)");
    a.enabled = enabled;
    return right - w;
}

void MainWindow::layout_keys(float w, float h) {
    const wchar_t* back = tr(L"Volver", L"Back");
    const float bw = cv_.measure(back, Font::Body) + 28, col = (w - 2 * kMargin - 24) / 2, head = 34;
    const float row = max_of(24.0f, min_of((h - 72 - 12 - 3 * head) / 12, 32.0f));
    add(kTxtTitle, Kind::Text, {kMargin, 10, w - 2 * kMargin - bw - 12, 32}, tr(L"Atajos de teclado", L"Keyboard shortcuts"));
    add(kTxtInfo, Kind::Text, {kMargin, 42, w - 2 * kMargin, 18}, tr(L"F1 abre y cierra esta página", L"F1 opens and closes this page"));
    add(kKeys, Kind::Button, {w - kMargin - bw, 10, bw, 32}, back).name = tr(L"Volver (Esc)", L"Back (Esc)");
    float x = kMargin, y = 66;
    int i = 0;
    for (const Shortcut& s : kShortcuts) {
        if (i == kSecondColumn) { x += col + 24; y = 66; }
        const float high = s.keys ? row : head;
        Widget& a = add((s.keys ? kKeyRow : kKeyTitle) + i++, Kind::Text, {x, y, col, high}, tr(s.es, s.en));
        y += high;
        if (!s.keys) continue;
        a.value = tr(s.keys, s.keys_en);
        for (const wchar_t c : a.value) a.name += c == L'&' ? L'+' : c;
        a.name += L": " + a.label;
    }
}

void MainWindow::layout_edit(float w, float h) {
    const bool busy = job_ != nullptr;
    const Movie& m = mov();
    const float right = w - kMargin;
    const auto width = [&](const wchar_t* t, float extra) { return cv_.measure(t, Font::Body) + extra; };

    // Cabecera
    const Codec& c = m.v().codec;
    const std::wstring info = format_number(c.width) + L"×" + format_number(c.height) + L"  ·  " + codec_name(c.fourcc) + L"  ·  " + fps_text(m) +
                              L"  ·  " + clock(sec(m.end_ticks() - m.begin_ticks()), 0) + L"  ·  " + format_size(doc_->src.size, decimal_point());
    const wchar_t* open = tr(L"Abrir", L"Open");
    const float ow = width(open, 28);
    const float btn = right - 36 - 8 - ow - 8 - 36, left = add_keys_button(btn - 8, !busy);
    add(kTxtFile, Kind::Text, {kMargin, 8, left - kMargin - 12, 20}, doc_->name());
    add(kTxtInfo, Kind::Text, {kMargin, 28, left - kMargin - 12, 16}, info);
    Widget& u = add(kUndo, Kind::Icon, {btn, 10, 36, 32}, L"", kIcoUndo);
    u.name = tr(L"Deshacer (Ctrl+Z)", L"Undo (Ctrl+Z)");
    u.enabled = !undo_.empty() && !busy;
    add(kOpen, Kind::Button, {btn + 44, 10, ow, 32}, open).enabled = !busy;
    Widget& mo = add(kMore, Kind::Icon, {right - 36, 10, 36, 32}, L"", kIcoMore);
    mo.name = tr(L"Más opciones", L"More options");
    mo.enabled = !busy;

    // Vista previa
    const float extra = done_text_.empty() ? 20.0f * max_of(0.0f, float(notes_.size()) - 3) : 0;  // todos los avisos a la vista
    preview_ = {kMargin, kTop, w - 2 * kMargin, max_of(80.0f, h - kTop - kBottom - extra)};
    const PlayerState ps = player_.state();
    if (ps == PlayerState::NoVideo || ps == PlayerState::Failed) {
        const bool hevc = c.hevc, av1 = c.fourcc == cc("av01"), vp9 = c.fourcc == cc("vp09");
        std::wstring t = std::wstring(tr(L"Windows no puede mostrar este video (", L"Windows cannot show this video (")) + codec_name(c.fourcc) + L"). " +
                         tr(L"Puedes cortarlo igual, guiándote por el tiempo.", L"You can still cut it, using the times.");
        if (hevc || av1 || vp9) {
            const std::wstring n = codec_name(c.fourcc);
            t += std::wstring(tr(L" Para verlo, instala la extensión de video ", L" To see it, install the ")) + n + tr(L" desde Microsoft Store.", L" video extension from Microsoft Store.");
            const std::wstring b = tr(L"Abrir Microsoft Store", L"Open Microsoft Store");
            const float bw = width(b.c_str(), 32);
            add(kCodec, Kind::Button, {preview_.x + (preview_.w - bw) / 2, preview_.y + preview_.h / 2 + 26, bw, 32}, b);
        }
        add(kTxtPreview, Kind::Text, {preview_.x + max_of(24.0f, preview_.w / 2 - 260), preview_.y + preview_.h / 2 - 44, min_of(preview_.w - 48, 520.0f), 60}, t);
    }

    // Reproducción
    float y = preview_.b() + 8;
    const wchar_t *mi = tr(L"Empezar aquí  (I)", L"Start here  (I)"), *mf = tr(L"Terminar aquí  (O)", L"End here  (O)");
    const float cx = w / 2, wi = width(mi, 44), wf = width(mf, 44);
    const bool can_play = ps == PlayerState::Ready && !busy;
    Widget& bi = add(kMarkIn, Kind::Button, {kMargin, y, wi, 32}, mi, L"[");
    bi.name = tr(L"Empezar aquí (I): lo marcado empezará en el fotograma que ves", L"Start here (I): the marked part will start at the frame you see");
    bi.enabled = !busy;
    Widget& pv = add(kPrev, Kind::Icon, {cx - 66, y, 40, 32}, L"", kIcoPrev);
    pv.name = tr(L"Fotograma anterior", L"Previous frame");
    pv.enabled = !busy;
    Widget& pl = add(kPlay, Kind::Icon, {cx - 22, y, 44, 32}, L"", player_.playing() || loop_pending_ ? kIcoPause : kIcoPlay);
    pl.name = player_.playing() || loop_pending_ ? tr(L"Pausar", L"Pause") : tr(L"Reproducir", L"Play");
    pl.enabled = can_play;
    Widget& nx = add(kNext, Kind::Icon, {cx + 26, y, 40, 32}, L"", kIcoNext);
    nx.name = tr(L"Fotograma siguiente", L"Next frame");
    nx.enabled = !busy;
    const wchar_t* pc = tr(L"Probar corte", L"Preview cut");
    Widget& pv2 = add(kPlayCut, Kind::Button, {cx - 66 - 12 - width(pc, 44), y, width(pc, 44), 32}, pc, kIcoPlay);
    pv2.name = tr(L"Probar corte: reproduce desde el inicio hasta el fin de lo marcado", L"Preview cut: play from the start to the end of the marked part");
    pv2.enabled = can_play;
    const wchar_t* lpTxt = tr(L"Bucle", L"Loop");
    const float lw = width(lpTxt, 30);
    Widget& lp = add(kLoop, Kind::Check, {right - wf - 16 - lw, y + 2, lw, 28}, lpTxt);
    lp.checked = cfg_.loop != 0;
    lp.enabled = !busy;
    lp.name = tr(L"Reproducir en bucle (Ctrl+L): repite solo lo marcado", L"Loop playback (Ctrl+L): repeat only the marked part");
    Widget& bf = add(kMarkOut, Kind::Button, {right - wf, y, wf, 32}, mf, L"]");
    bf.name = tr(L"Terminar aquí (O): lo marcado terminará en el fotograma que ves", L"End here (O): the marked part will end at the frame you see");
    bf.enabled = !busy;

    // Línea de tiempo
    y += 38;
    tl_ = {kMargin + 14, y + 18, w - 2 * kMargin - 28, 38};
    tl_hit_ = {kMargin, y, w - 2 * kMargin, 58};
    if (v1_ - v0_ < double(m.end_ticks() - m.begin_ticks()) - 1) scroll_ = {tl_.x, y + 60, tl_.w, 8};
    const double frame = m.v().count ? sec(m.v().duration) / m.v().count : 0.04;
    for (int k = 0; k < 2; k++) {
        const i64 t = k ? marks_.out : marks_.in;
        const float x = x_of(double(t));
        if (x < tl_.x - 1 || x > tl_.r() + 1) continue;  // fuera de la vista ampliada
        Widget& a = add(k ? kOut : kIn, Kind::Handle, {k ? x : x - 6, tl_.y - 3, 6, tl_.h + 6}, k ? L"]" : L"[");
        a.name = k ? tr(L"Fin", L"End") : tr(L"Inicio", L"Start");
        a.value = clock(sec(t));
        a.num = sec(t);
        a.lo = sec(k ? marks_.in : m.begin_ticks());
        a.hi = sec(k ? m.end_ticks() : marks_.out);
        a.small_step = frame;
        a.large_step = 1;
        a.enabled = !busy;
    }
    // Barra para mover lo marcado entero. Si es angosta, se apoya sobre la parte alta de las manijas.
    float bx = max_of(tl_.x, x_of(double(marks_.in))), be = min_of(tl_.r(), x_of(double(marks_.out)));
    if (!whole() && be >= bx) {
        if (be - bx < 28) { bx = (bx + be) / 2 - 14; be = bx + 28; }
        Widget& a = add(kMove, Kind::Handle, {bx, tl_.y - 3, be - bx, 6}, L"");
        a.name = tr(L"Mover lo marcado", L"Move the marked part");
        a.value = clock(sec(marks_.in)) + tr(L" a ", L" to ") + clock(sec(marks_.out));
        a.num = sec(marks_.in);
        a.lo = sec(m.begin_ticks());
        a.hi = sec(max_of(marks_.in, m.end_ticks() - length_));
        a.small_step = frame;
        a.large_step = 1;
        a.enabled = !busy;
    }

    // Datos y botón principal
    y += 84;
    data_ = {0, y, w, 44};
    const std::wstring vals[4] = {clock(sec(marks_.in)), clock(sec(marks_.out)), plan_err_ == Err::Ok ? clock(plan_.seconds()) : L"-",
                                  plan_err_ == Err::Ok ? L"≈ " + format_size(plan_.estimate, decimal_point()) : L"-"};
    const wchar_t* names[4] = {tr(L"Inicio", L"Start"), tr(L"Fin", L"End"), tr(L"Duración", L"Duration"), tr(L"Tamaño", L"Size")};
    const float col = max_of(88.0f, min_of((w - 480) / 4, 116.0f));
    for (int i = 0; i < 4; i++) add(kTxtIn + i, Kind::Text, {kMargin + float(i) * col, y, col - 8, 44}, vals[i]).name = std::wstring(names[i]) + L": " + vals[i];
    if (!busy) {  // el avance de la copia ocupa ese lugar
        const float left = kMargin + 4 * col, each = min_of((right - 186 - left - 40 - 12) / 2, 170.0f);
        Widget& mu = add(kMute, Kind::Icon, {left, y + 6, 36, 32}, L"", muted_ || !cfg_.volume ? kIcoMute : kIcoSound);
        mu.name = muted_ ? tr(L"Activar el sonido (M)", L"Unmute (M)") : tr(L"Silenciar (M)", L"Mute (M)");
        mu.enabled = audible();
        for (const int id : {kGain, kVolume}) {
            const bool in = id == kGain;
            Widget& a = add(id, Kind::Slider, {left + 40 + (in ? 0 : each + 12), y, each, 44}, in ? tr(L"Entrada", L"Input") : tr(L"Salida", L"Output"));
            a.name = in ? tr(L"Volumen de entrada", L"Input volume") : tr(L"Volumen de salida", L"Output volume");
            const int v = in ? gain_ : cfg_.volume;
            a.value = in ? gain_text() : format_number(u64(v)) + L" %";
            if (!in && muted_) a.value = tr(L"Silencio", L"Muted");
            a.checked = in ? limited_ && (player_.playing() || loop_pending_) : muted_;
            if (in && a.checked) a.name += tr(L", limitando", L", limiting");
            a.num = v;
            a.lo = in ? -kMaxGain : 0;
            a.hi = in ? kMaxGain : 100;
            a.small_step = in ? 1 : 5;
            a.large_step = in ? 6 : 20;
            a.enabled = audible();
        }
    }
    if (busy) add(kCancel, Kind::Button, {right - 110, y + 4, 110, 36}, tr(L"Cancelar", L"Cancel"));
    else add(kCut, Kind::Primary, {right - 170, y, 170, 44}, tr(L"Cortar", L"Cut"), kIcoCut).enabled = plan_err_ == Err::Ok;

    // Opciones
    y += 52;
    struct Label { const wchar_t *full, *brief; };
    const Label strip = {tr(L"Quitar ubicación y datos personales", L"Remove location and personal data"), tr(L"Sin datos personales", L"No personal data")},
                save = {tr(L"Aplicar Entrada al guardar", L"Apply Input when saving"), tr(L"Aplicar Entrada", L"Apply Input")};
    const wchar_t *keep = tr(L"Conservar lo marcado", L"Keep the marked part"), *remove = tr(L"Quitar lo marcado", L"Remove the marked part"), *exact = tr(L"Inicio exacto", L"Exact start");
    const float others = width(keep, 44) + width(remove, 44) + width(exact, 44);
    const bool tight = others + width(strip.full, 44) + width(save.full, 30) > right - kMargin;
    float x = kMargin;
    const auto option = [&](int id, Kind k, const wchar_t* t, bool on, bool enabled) {
        const float ww = width(t, 30);
        Widget& a = add(id, k, {x, y, ww, 28}, t);
        a.checked = on;
        a.enabled = enabled && !busy;
        x += ww + 14;
        return &a;
    };
    option(kKeep, Kind::Option, keep, !marks_.remove, true);
    option(kRemove, Kind::Option, remove, marks_.remove, true);
    option(kExact, Kind::Check, exact, cfg_.exact, !marks_.remove || marks_.in == m.begin_ticks());
    option(kStrip, Kind::Check, tight ? strip.brief : strip.full, cfg_.strip, true)->name = strip.full;
    option(kApply, Kind::Check, tight ? save.brief : save.full, cfg_.apply, audible())->name =
        std::wstring(save.full) + tr(L": recodifica solo el sonido; el video queda intacto", L": re-encodes only the sound; the video stays untouched");

    notes_rect_ = {kMargin, y + 34, w - 2 * kMargin, 60 + extra};
    if (!done_text_.empty()) {
        add(kTxtNote, Kind::Text, notes_rect_, done_text_);
        if (!done_path_.empty()) {
            const wchar_t *f = tr(L"Abrir carpeta", L"Open folder"), *k = tr(L"Copiar archivo", L"Copy file");
            const float fw = width(f, 50), kw = width(k, 50);
            add(kFolder, Kind::Button, {right - 12 - kw - 8 - fw, y + 46, fw, 36}, f, kIcoFolder);
            add(kCopy, Kind::Button, {right - 12 - kw, y + 46, kw, 36}, k, kIcoCopy);
        }
    } else if (!notes_.empty()) {
        std::wstring all;
        for (const Note& n : notes_) all += (all.empty() ? L"" : L" ") + n.text;
        add(kTxtNote, Kind::Text, notes_rect_, all);
    }
}

void MainWindow::layout_join(float w, float h) {
    const bool busy = job_ != nullptr;
    const float right = w - kMargin;
    const auto width = [&](const wchar_t* t, float extra) { return cv_.measure(t, Font::Body) + extra; };
    add(kTxtTitle, Kind::Text, {kMargin, 12, w - 200, 32}, tr(L"Unir videos en este orden", L"Join videos in this order"));
    add(kTxtInfo, Kind::Text, {kMargin, 44, w - 2 * kMargin, 18}, tr(L"Se unen sin recodificar, así que deben compartir códec, resolución y configuración.", L"They are joined without re-encoding, so they must share codec, resolution and configuration."));
    Widget& mo = add(kMore, Kind::Icon, {right - 36, 10, 36, 32}, L"", kIcoMore);
    mo.name = tr(L"Más opciones", L"More options");
    mo.enabled = !busy;
    add_keys_button(right - 36 - 8, !busy);

    const float extra = done_text_.empty() ? 20.0f * max_of(0.0f, float(notes_.size()) - 3) : 0;
    const float top = 72, bottom = h - 176 - extra;
    const int rows = list_rows_ = max_of(1, int((bottom - top) / 58));
    list_first_ = max_of(0, min_of(list_first_, int(list_.size()) - rows));
    for (int i = list_first_; i < int(list_.size()) && i < list_first_ + rows; i++) {
        const float y = top + float(i - list_first_) * 58;
        const Doc& d = *list_[size_t(i)];
        const std::wstring detail = list_error_[size_t(i)].empty()
            ? clock(d.movie.seconds(d.movie.end_ticks() - d.movie.begin_ticks()), 1) + L"  ·  " + format_size(d.src.size, decimal_point()) : list_error_[size_t(i)];
        Widget& r = add(kRows + i * 4, Kind::Text, {kMargin, y, w - 2 * kMargin, 50}, d.name());
        r.value = detail;
        r.checked = !list_error_[size_t(i)].empty();
        r.name = format_number(u64(i + 1)) + L". " + d.name() + L". " + detail;
        const struct { int off; const wchar_t* icon; const wchar_t* name; bool on; } b[3] = {
            {1, kIcoUp, tr(L"Subir", L"Move up"), i > 0}, {2, kIcoDown, tr(L"Bajar", L"Move down"), i + 1 < int(list_.size())}, {3, kIcoClose, tr(L"Quitar de la lista", L"Remove from list"), true}};
        for (int k = 0; k < 3; k++) {
            Widget& q = add(kRows + i * 4 + b[k].off, Kind::Icon, {right - 8 - float(3 - k) * 40, y + 7, 36, 36}, L"", b[k].icon);
            q.name = std::wstring(b[k].name) + L": " + d.name();
            q.enabled = b[k].on && !busy;
        }
    }

    if (int(list_.size()) > rows) {
        const std::wstring t = std::wstring(tr(L"Videos ", L"Videos ")) + format_number(u64(list_first_ + 1)) + L"-" + format_number(u64(min_of(int(list_.size()), list_first_ + rows))) +
                               tr(L" de ", L" of ") + format_number(list_.size()) + tr(L"  ·  la rueda o Tab muestran el resto", L"  ·  use the wheel or Tab to see the rest");
        add(kTxtMore, Kind::Text, {kMargin, h - 172 - extra, w - 2 * kMargin, 18}, t);
    }
    float y = h - 144 - extra;
    data_ = {0, y, w, 44};
    const wchar_t *ad = tr(L"Agregar más", L"Add more"), *ba = tr(L"Volver", L"Back"), *st = tr(L"Quitar ubicación y datos personales", L"Remove location and personal data");
    const float aw = width(ad, 50), bw = width(ba, 28);
    if (busy) {
        add(kCancel, Kind::Button, {right - 110, y + 4, 110, 36}, tr(L"Cancelar", L"Cancel"));
    } else {
        add(kAdd, Kind::Button, {kMargin, y + 4, aw, 36}, ad, kIcoAdd).enabled = list_.size() < kMaxJoin;
        add(kBack, Kind::Button, {kMargin + aw + 8, y + 4, bw, 36}, ba);
        Widget& s = add(kStrip, Kind::Check, {kMargin + aw + bw + 28, y + 8, width(st, 30), 28}, st);
        s.checked = cfg_.strip;
        const std::wstring n = std::wstring(tr(L"Unir ", L"Join ")) + format_number(list_.size()) + tr(L" videos", L" videos");
        add(kJoin, Kind::Primary, {right - 170, y, 170, 44}, n).enabled = plan_err_ == Err::Ok;
    }
    notes_rect_ = {kMargin, y + 60, w - 2 * kMargin, 60 + extra};
    if (!done_text_.empty()) {
        add(kTxtNote, Kind::Text, notes_rect_, done_text_);
        if (!done_path_.empty()) {
            const wchar_t *f = tr(L"Abrir carpeta", L"Open folder"), *k = tr(L"Copiar archivo", L"Copy file");
            const float fw = width(f, 50), kw = width(k, 50);
            add(kFolder, Kind::Button, {right - 12 - kw - 8 - fw, y + 72, fw, 36}, f, kIcoFolder);
            add(kCopy, Kind::Button, {right - 12 - kw, y + 72, kw, 36}, k, kIcoCopy);
        }
    } else if (!notes_.empty()) {
        std::wstring all;
        for (const Note& n : notes_) all += (all.empty() ? L"" : L" ") + n.text;
        add(kTxtNote, Kind::Text, notes_rect_, all);
    }
}

void MainWindow::place_video() {
    const bool show = screen_ == Screen::Edit && player_.state() == PlayerState::Ready;
    if (show) {
        RECT now;
        GetWindowRect(video_, &now);
        MapWindowPoints(nullptr, h_, reinterpret_cast<POINT*>(&now), 2);
        const RECT want = {LONG(preview_.x * s_), LONG(preview_.y * s_), LONG(preview_.r() * s_), LONG(preview_.b() * s_)};
        if (!EqualRect(&now, &want)) {
            SetWindowPos(video_, nullptr, want.left, want.top, want.right - want.left, want.bottom - want.top, SWP_NOZORDER | SWP_NOACTIVATE);
            player_.resized();
        }
    }
    if (show != (IsWindowVisible(video_) != 0)) ShowWindow(video_, show ? SW_SHOWNA : SW_HIDE);
}

void MainWindow::set_focus(int id, bool visible) {
    if (!find(id)) return;
    focus_ = id;
    focus_ring_ = visible;
    InvalidateRect(h_, nullptr, FALSE);
    uia_focus_changed(h_, this, id);
}

void MainWindow::next_focus(int dir) {
    if (screen_ == Screen::Join && focus_ >= kRows) {  // la lista se desplaza con el foco
        const int row = (focus_ - kRows) / 4;
        const int first = list_first_;
        if (dir > 0 && row + 1 >= list_first_ + list_rows_) list_first_ = min_of(row + 2, int(list_.size())) - list_rows_;
        if (dir < 0 && row <= list_first_) list_first_ = max_of(0, row - 1);
        if (list_first_ != first) layout();
    }
    if (is_handle(focus_) && !find(focus_)) {  // la manija quedó fuera de la vista ampliada
        follow(focus_ == kOut ? marks_.out : marks_.in);
        layout();
    }
    const int n = int(wid_.size());
    int at = -1;
    for (int i = 0; i < n; i++) if (wid_[size_t(i)].id == focus_) at = i;
    if (at < 0 && dir < 0) at = n;
    for (int k = 0; k < n; k++) {
        at = (at + dir + n) % n;
        const int id = wid_[size_t(at)].id;
        if (!wid_[size_t(at)].focusable()) continue;
        if (screen_ == Screen::Join && id >= kRows && focus_ < kRows) {  // se entra a la lista por su extremo
            const int first = dir > 0 ? 0 : max_of(0, int(list_.size()) - list_rows_);
            if (list_first_ != first) { list_first_ = first; layout(); next_focus(dir); return; }
        }
        set_focus(id, true);
        return;
    }
}

bool MainWindow::key(WPARAM k) {
    const bool ctrl = GetKeyState(VK_CONTROL) < 0, shift = GetKeyState(VK_SHIFT) < 0;
    const Widget* f = find(focus_);
    const bool edit = screen_ == Screen::Edit && !job_;
    if (k == VK_ESCAPE) {
        if (screen_ == Screen::Keys) toggle_keys();
        else if (drag_ == Drag::In || drag_ == Drag::Out || drag_ == Drag::Move) { const Marks b = drag_start_; set_marks(b, false); go(drag_pos_); ReleaseCapture(); }
        else if (job_) command(kCancel);
        else { focus_ring_ = false; InvalidateRect(h_, nullptr, FALSE); }
        return true;
    }
    if (drag_ != Drag::None) return true;  // a medio arrastre solo se puede cancelar
    if (k == VK_F1) { toggle_keys(); return true; }
    if (k == VK_TAB) { next_focus(shift ? -1 : 1); return true; }
    if (ctrl) {
        if (k == 'O') command(kOpen);
        else if (k == 'Z') command(kUndo);
        else if (k == 'S' && (edit || screen_ == Screen::Join) && !job_) command(kMenuSaveAs);
        else if (k == 'R' && shift && (edit || screen_ == Screen::Join)) command(edit ? kCut : kJoin);
        else if (k == 'L' && edit) command(kLoop);
        else if (k == 'A' && edit) set_marks({mov().begin_ticks(), mov().end_ticks(), false});
        else if ((k == VK_OEM_PLUS || k == VK_ADD) && edit) zoom(x_of(double(pos_)), 0.7);
        else if ((k == VK_OEM_MINUS || k == VK_SUBTRACT) && edit) zoom(x_of(double(pos_)), 1 / 0.7);
        else return false;
        return true;
    }
    // Espacio reproduce, salvo que el foco visible esté en un botón: ahí lo activa.
    const bool act = f && f->enabled && f->kind != Kind::Handle && f->kind != Kind::Slider && f->kind != Kind::Text;
    if (k == VK_RETURN || k == VK_SPACE) {
        if (act && (focus_ring_ || screen_ != Screen::Edit)) command(focus_);
        else if (k == VK_SPACE && edit) toggle_play();
        return true;
    }
    if (!edit) return false;
    const bool up = k == VK_UP || k == VK_RIGHT;
    if (k == VK_UP || k == VK_DOWN || (f && f->kind == Kind::Slider && focus_ring_ && (k == VK_LEFT || k == VK_RIGHT))) {
        const Widget* t = f && f->kind == Kind::Slider && focus_ring_ ? f : find(kVolume);
        if (t && t->enabled) set_level(t->id, t->num + (up ? 1 : -1) * (shift ? t->large_step : t->small_step));
        return true;
    }
    switch (k) {
    case 'M': command(kMute); return true;
    case VK_LEFT: step_focus(-1, shift); return true;
    case VK_RIGHT: step_focus(1, shift); return true;
    case VK_HOME: player_.pause(); go(mov().begin_ticks()); return true;
    case VK_END: player_.pause(); go(FrameNav::frame_at(mov(), mov().end_ticks() - 1)); return true;
    case 'I': command(kMarkIn); return true;
    case 'O': command(kMarkOut); return true;
    case 'Z': view(marks_.in, marks_.out); return true;
    case 'X': view(mov().begin_ticks(), mov().end_ticks()); return true;
    case VK_OEM_PLUS: case VK_ADD: zoom(x_of(double(pos_)), 0.7); return true;
    case VK_OEM_MINUS: case VK_SUBTRACT: zoom(x_of(double(pos_)), 1 / 0.7); return true;
    }
    return false;
}

void MainWindow::command(int id) {
    if (job_) {
        if (id == kCancel) InterlockedExchange(&job_->cancel, 1);
        return;
    }
    const bool edit = screen_ == Screen::Edit;
    if (id >= kRows && id < kRows + int(kMaxJoin) * 4 && screen_ == Screen::Join) {
        const size_t i = size_t(id - kRows) / 4;
        const int what = (id - kRows) % 4;
        if (i >= list_.size()) return;
        if (what == 1 && i) std::swap(list_[i], list_[i - 1]);
        if (what == 2 && i + 1 < list_.size()) std::swap(list_[i], list_[i + 1]);
        if (what == 3) list_.erase(list_.begin() + long(i));
        if (list_.empty()) { show_empty(L""); return; }
        if (what != 3) {  // el foco acompaña al video que se movió
            const int to = int(i) + (what == 1 ? -1 : 1), last = int(list_.size()) - 1;
            focus_ = kRows + to * 4 + (to == 0 ? 2 : to == last ? 1 : what);
            list_first_ = max_of(min_of(list_first_, to), to - list_rows_ + 1);
        }
        done_text_.clear();
        check_join();
        refresh();
        if (what != 3) uia_focus_changed(h_, this, focus_);
        return;
    }
    switch (id) {
    case kOpen: case kDrop: open_dialog(false); return;
    case kAdd: case kMenuJoin: open_dialog(true); return;
    case kBack: show_empty(L""); return;
    case kMore: {
        const Widget* w = find(kMore);
        POINT p = {w ? LONG(w->r.x * s_) : 0, w ? LONG(w->r.b() * s_) : 0};
        ClientToScreen(h_, &p);
        menu(p);
        return;
    }
    case kFolder: show_result(true); return;
    case kCopy: show_result(false); return;
    case kStrip:
        cfg_.strip = !cfg_.strip;
        done_text_.clear();
        if (edit) replan(); else check_join();
        refresh();
        uia_state_changed(h_, this, id);
        return;
    case kJoin: if (plan_err_ == Err::Ok) start_export(free_name(list_[0]->path, tr(L"unido", L"joined"))); return;
    case kMenuSaveAs: if (plan_err_ == Err::Ok && screen_ != Screen::Empty) start_export(save_dialog()); return;
    case kMenuKeys: case kKeys: toggle_keys(); return;
    case kMenuAbout:
        MessageBoxW(h_, tr(L"LightCut " LIGHTCUT_VERSION_WIDE L"\n\nCorta videos MP4, MOV y M4V sin recodificar.\nNunca modifica el original.\nNo se conecta a Internet.",
                           L"LightCut " LIGHTCUT_VERSION_WIDE L"\n\nCuts MP4, MOV and M4V videos without re-encoding.\nIt never changes the original.\nIt never connects to the Internet."), L"LightCut", MB_OK);
        return;
    }
    if (id >= kMenuLang && id < kMenuLang + 3) {
        cfg_.lang = id - kMenuLang;
        apply_language();
        if (edit) replan(); else if (screen_ == Screen::Join) check_join();
        refresh();
        return;
    }
    if (id >= kMenuTheme && id < kMenuTheme + 3) {
        cfg_.theme = id - kMenuTheme;
        pal_ = make_palette(ThemeMode(cfg_.theme));
        apply_window_theme(h_, pal_);
        refresh();
        return;
    }
    if (!edit) return;
    const Movie& m = mov();
    switch (id) {
    case kPlay: toggle_play(); return;
    case kPlayCut: {  // probar el corte tal como saldría: desde el inicio hasta el fin
        if (player_.state() != PlayerState::Ready || job_) return;
        cut_preview_ = true;
        loop_back();  // pausa, búsqueda al inicio y reproducción al terminar
        SetTimer(h_, kTimer, 33, nullptr);
        return;
    }
    case kPrev: player_.pause(); go(FrameNav::step(m, pos_, -1)); return;
    case kNext: player_.pause(); go(FrameNav::step(m, pos_, 1)); return;
    case kMarkIn: {
        const i64 t = mark_at(id);
        set_marks({t, t < marks_.out ? marks_.out : m.end_ticks(), marks_.remove});
        return;
    }
    case kMarkOut: {
        const i64 t = mark_at(id);
        set_marks({t > marks_.in ? marks_.in : m.begin_ticks(), t, marks_.remove});
        return;
    }
    case kKeep: case kRemove: set_marks({marks_.in, marks_.out, id == kRemove}); uia_state_changed(h_, this, id); return;
    case kExact: cfg_.exact = !cfg_.exact; done_text_.clear(); replan(); refresh(); uia_state_changed(h_, this, id); return;
    case kApply:
        if (!audible()) return;
        cfg_.apply = !cfg_.apply;
        done_text_.clear();
        replan();
        refresh();
        uia_state_changed(h_, this, id);
        return;
    case kMute:
        if (const Widget* t = find(kMute); !t || !t->enabled) return;
        if (!muted_ && !cfg_.volume) { set_level(kVolume, 100); return; }
        muted_ = !muted_;
        apply_levels();
        refresh();
        uia_value_changed(h_, this, kVolume);
        return;
    case kLoop:
        cfg_.loop = !cfg_.loop;
        if (!cfg_.loop) loop_pending_ = false;
        arm_loop();
        if (cfg_.loop && player_.playing() && pos_ < marks_.in) loop_back();
        refresh();
        uia_state_changed(h_, this, id);
        return;
    case kUndo:
        if (undo_.empty()) return;
        {
            const Marks b = undo_.back();
            undo_.pop_back();
            set_marks(b, false);
        }
        return;
    case kCut: start_export(free_name(doc_->path, tr(L"corte", L"cut"))); return;
    case kCodec: {
        const Codec& c = m.v().codec;
        const wchar_t* u = c.hevc ? L"ms-windows-store://pdp/?ProductId=9NMZLZ57R3T7" : c.fourcc == cc("av01") ? L"ms-windows-store://pdp/?ProductId=9MVZQVXJBQ9V"
                                                                                                             : L"ms-windows-store://pdp/?ProductId=9N4D0MSMP0PT";
        ShellExecuteW(h_, L"open", u, nullptr, nullptr, SW_SHOWNORMAL);
        return;
    }
    }
}

void MainWindow::menu(POINT p) {
    if (job_ || screen_ == Screen::Keys) return;
    const HMENU m = CreatePopupMenu(), lang = CreatePopupMenu(), theme = CreatePopupMenu();
    const auto item = [](HMENU a, int id, const wchar_t* t, bool on = true, bool mark = false) {
        AppendMenuW(a, UINT(MF_STRING | (on ? 0 : MF_GRAYED) | (mark ? MF_CHECKED : 0)), UINT_PTR(id), t);
    };
    const bool ready = screen_ != Screen::Empty && plan_err_ == Err::Ok;
    item(m, kOpen, tr(L"Abrir…\tCtrl+O", L"Open…\tCtrl+O"));
    item(m, kMenuSaveAs, tr(L"Cortar y guardar como…\tCtrl+S", L"Cut and save as…\tCtrl+S"), ready);
    if (screen_ == Screen::Edit) item(m, kMenuJoin, tr(L"Unir con otros videos…", L"Join with other videos…"));
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    item(lang, kMenuLang, tr(L"El de Windows", L"Same as Windows"), true, cfg_.lang == 0);
    item(lang, kMenuLang + 1, L"Español", true, cfg_.lang == 1);
    item(lang, kMenuLang + 2, L"English", true, cfg_.lang == 2);
    item(theme, kMenuTheme, tr(L"El de Windows", L"Same as Windows"), true, cfg_.theme == 0);
    item(theme, kMenuTheme + 1, tr(L"Claro", L"Light"), true, cfg_.theme == 1);
    item(theme, kMenuTheme + 2, tr(L"Oscuro", L"Dark"), true, cfg_.theme == 2);
    AppendMenuW(m, MF_POPUP, UINT_PTR(lang), tr(L"Idioma", L"Language"));
    AppendMenuW(m, MF_POPUP, UINT_PTR(theme), tr(L"Tema", L"Theme"));
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    item(m, kMenuKeys, tr(L"Atajos de teclado\tF1", L"Keyboard shortcuts\tF1"));
    item(m, kMenuAbout, tr(L"Acerca de LightCut", L"About LightCut"));
    const int id = TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON, p.x, p.y, 0, h_, nullptr);
    DestroyMenu(m);
    if (id) command(id);
}

// --- dibujo ---

void MainWindow::paint() {
    PAINTSTRUCT ps;
    const HDC dc = BeginPaint(h_, &ps);
    RECT c;
    GetClientRect(h_, &c);
    if (cv_.begin(dc, c.right, c.bottom, s_)) {
        cv_.clip(ps.rcPaint);
        cv_.clear(pal_.back);
        const float w = float(c.right) / s_, h = float(c.bottom) / s_;
        if (screen_ == Screen::Edit) paint_edit(w, h);
        else if (screen_ == Screen::Join) paint_join(w, h);
        else if (screen_ == Screen::Keys) paint_keys();
        for (const Widget& x : wid_) paint_widget(x);
        cv_.end(dc, ps.rcPaint);
    }
    EndPaint(h_, &ps);
}

void MainWindow::paint_widget(const Widget& w) {
    if (w.kind == Kind::Text) {
        if (screen_ == Screen::Empty && w.id == kTxtNote) cv_.text(w.label, w.r, Font::Body, pal_.bad, Align::Center, true);
        return;
    }
    const bool hot = w.enabled && hover_ == w.id && drag_ == Drag::None, pressed = down_ == w.id && hot;
    const u32 ink = w.enabled ? pal_.text : pal_.off;
    const float dim = w.enabled ? 1.0f : 0.45f;
    switch (w.kind) {
    case Kind::Drop: {
        cv_.fill(w.r, hot ? pal_.track : pal_.surface, 18);
        cv_.stroke(w.r, hot ? pal_.accent : pal_.muted, 18, 1.5f, true);
        const float y = w.r.y + w.r.h / 2 - (empty_error_.empty() ? 82.0f : 110.0f);
        cv_.text(kIcoVideo, {w.r.x, y, w.r.w, 56}, Font::IconBig, pal_.accent, Align::Center);
        cv_.text(w.label, {w.r.x, y + 68, w.r.w, 32}, Font::Title, pal_.text, Align::Center);
        cv_.text(tr(L"o pulsa para elegirlo  ·  MP4, MOV y M4V", L"or click to choose one  ·  MP4, MOV and M4V"), {w.r.x, y + 104, w.r.w, 22}, Font::Body, pal_.muted, Align::Center);
        break;
    }
    case Kind::Button: case Kind::Icon: {
        if (w.kind == Kind::Button || hot) {
            cv_.fill(w.r, pressed ? pal_.line : hot ? pal_.track : pal_.surface, 7);
            if (w.kind == Kind::Button) cv_.stroke(w.r, pal_.line, 7);
        }
        if (w.kind == Kind::Icon) { cv_.text(w.icon, w.r, Font::Icon, w.enabled ? pal_.text : pal_.contrast ? pal_.off : pal_.line, Align::Center); break; }
        Rect t = w.r;
        if (w.id == kMarkIn || w.id == kMarkOut) {  // la misma manija que mueve en la línea de tiempo
            const Rect a = {w.r.x + 12, w.r.y + 6, 12, w.r.h - 12};
            cv_.fill(a, w.enabled ? pal_.accent : pal_.off, 3);
            cv_.text(w.icon, a, Font::Small, pal_.on_accent, Align::Center);
            t = {w.r.x + 32, w.r.y, w.r.w - 40, w.r.h};
        } else if (w.icon) { cv_.text(w.icon, {w.r.x + 10, w.r.y, 20, w.r.h}, Font::Icon, ink, Align::Center); t = {w.r.x + 34, w.r.y, w.r.w - 44, w.r.h}; }
        cv_.text(w.label, t, Font::Body, ink, w.icon ? Align::Left : Align::Center);
        break;
    }
    case Kind::Primary: {
        const u32 back = w.enabled ? pal_.accent : pal_.track, fore = w.enabled ? pal_.on_accent : pal_.off;
        cv_.fill(w.r, back, 9);
        if (pal_.contrast && !w.enabled) cv_.stroke(w.r, pal_.off, 9);
        if (hot) cv_.fill(w.r, pressed ? 0x000000 : 0xFFFFFF, 9, 0.14f);
        if (w.icon) {
            const float tw = cv_.measure(w.label, Font::Strong), x = w.r.x + (w.r.w - tw - 26) / 2;
            cv_.text(w.icon, {x, w.r.y, 18, w.r.h}, Font::Icon, fore, Align::Center);
            cv_.text(w.label, {x + 26, w.r.y, tw + 4, w.r.h}, Font::Strong, fore);
        } else {
            cv_.text(w.label, w.r, Font::Strong, fore, Align::Center);
        }
        break;
    }
    case Kind::Check: case Kind::Option: {
        const float rad = w.kind == Kind::Option ? 8.0f : 4.0f;
        const Rect b = {w.r.x + 2, w.r.y + 6, 16, 16};
        cv_.fill(b, w.checked && w.enabled ? pal_.accent : hot ? pal_.track : pal_.surface, rad, w.enabled ? 1 : dim);
        cv_.stroke(b, w.checked && w.enabled ? pal_.accent : pal_.muted, rad);
        if (w.checked) {
            if (w.kind == Kind::Option) cv_.fill(b.inset(5), w.enabled ? pal_.on_accent : pal_.muted, 3);
            else cv_.text(kIcoOk, b, Font::IconSmall, w.enabled ? pal_.on_accent : pal_.muted, Align::Center);
        }
        cv_.text(w.label, {w.r.x + 26, w.r.y, w.r.w - 24, w.r.h}, Font::Body, ink);
        break;
    }
    case Kind::Handle:
        cv_.fill(w.r, w.enabled ? pal_.accent : pal_.off, 4);
        if (hot) cv_.fill(w.r, 0xFFFFFF, 4, 0.18f);
        if (pal_.contrast) cv_.stroke(w.r, pal_.back, 4, 2);
        if (w.id != kIn && w.id != kOut) cv_.text(w.label, w.r, Font::Small, pal_.on_accent, Align::Center);  // a 6 px el signo no entra
        if (w.id == kMove) for (int i = -1; i < 2; i++) cv_.fill({w.r.x + w.r.w / 2 + float(i) * 4 - 0.5f, w.r.y + 2, 1, w.r.h - 4}, pal_.on_accent);
        break;
    case Kind::Slider: {
        const float cy = w.r.y + 32, x0 = w.r.x + kKnob, len = w.r.w - 2 * kKnob;
        const auto at = [&](double v) { return x0 + float((v - w.lo) / (w.hi - w.lo)) * len; };
        const bool lim = w.id == kGain && w.checked, held = hot || (drag_ == Drag::Slider && focus_ == w.id);
        const float a = at(w.lo < 0 ? 0 : w.lo), b = at(w.num);
        cv_.text(w.label, {w.r.x, w.r.y, w.r.w, 18}, Font::Small, w.enabled ? pal_.muted : pal_.off);
        cv_.text(w.value, {w.r.x, w.r.y, w.r.w, 18}, Font::Small, ink, Align::Right);
        if (lim) {  // con texto, no solo con color
            const float tx = w.r.x + cv_.measure(w.label, Font::Small) + 5, tw = cv_.measure(L"LIM", Font::Small) + 6;
            cv_.stroke({tx, w.r.y + 2, tw, 14}, pal_.warn, 3);
            cv_.text(L"LIM", {tx, w.r.y, tw, 18}, Font::Small, pal_.warn, Align::Center);
        }
        cv_.fill({w.r.x, cy - 2, w.r.w, 4}, pal_.track, 2);
        if (pal_.contrast) cv_.stroke({w.r.x, cy - 2, w.r.w, 4}, pal_.line, 2);
        if (w.enabled) cv_.fill({min_of(a, b), cy - 2, fabsf(b - a), 4}, lim ? pal_.warn : w.checked ? pal_.off : pal_.accent, 0);
        if (w.lo < 0) cv_.fill({a - 0.5f, cy - 7, 1, 14}, pal_.muted);
        cv_.fill({b - kKnob, cy - kKnob, 2 * kKnob, 2 * kKnob}, w.enabled ? pal_.accent : pal_.off, kKnob);
        if (!held) cv_.fill({b - 4, cy - 4, 8, 8}, pal_.back, 4);
        break;
    }
    case Kind::Text: break;
    }
    if (focus_ring_ && focus_ == w.id && GetFocus() == h_) {
        const Rect r = w.r.inset(-3);
        cv_.stroke(r, pal_.text, 9, 2);
    }
}

void MainWindow::paint_notes(const Rect& r) {
    if (!done_text_.empty()) {
        const bool ok = !done_path_.empty();
        cv_.fill(r, pal_.surface, 9);
        cv_.stroke(r, ok ? pal_.accent : pal_.bad, 9);
        cv_.text(ok ? kIcoOk : kIcoWarn, {r.x + 12, r.y, 22, r.h}, Font::Icon, ok ? pal_.accent : pal_.bad, Align::Center);
        const Widget* f = find(kFolder);
        cv_.text(done_text_, {r.x + 44, r.y, (f ? f->r.x - 12 : r.r() - 12) - r.x - 44, r.h}, Font::Strong, pal_.text);
        return;
    }
    float y = r.y;
    for (const Note& n : notes_) {
        if (y + 19 > r.b() + 2) break;
        const u32 c = n.bad ? pal_.bad : pal_.warn;
        cv_.text(n.bad ? kIcoWarn : kIcoInfo, {r.x, y, 18, 19}, Font::IconSmall, c, Align::Center);
        cv_.text(n.text, {r.x + 24, y, r.w - 24, 19}, y == r.y ? Font::Body : Font::Small, n.bad ? pal_.bad : pal_.text);
        y += 20;
    }
}

std::wstring MainWindow::progress_text() const {
    const LONG p = job_->permille;
    if (p >= 1000 && !job_->sound) return tr(L"Comprobando el archivo…", L"Checking the file…");
    return (job_->sound ? tr(L"Procesando el sonido… ", L"Processing the sound… ") : tr(L"Copiando… ", L"Copying… ")) + format_number(u64(p / 10)) + L" %";
}

void MainWindow::paint_edit(float w, float) {
    if (const Widget* t = find(kTxtFile)) cv_.text(t->label, t->r, Font::Strong, pal_.text);
    if (const Widget* t = find(kTxtInfo)) cv_.text(t->label, t->r, Font::Small, pal_.muted);

    cv_.fill(preview_, 0x000000, 0);
    if (pal_.contrast) cv_.stroke(preview_, pal_.line, 0);
    const PlayerState ps = player_.state();
    if (const Widget* t = find(kTxtPreview)) cv_.text(t->label, t->r, Font::Body, 0xFFFFFF, Align::Center, true);
    else if (ps != PlayerState::Ready) cv_.text(tr(L"Cargando la vista previa…", L"Loading preview…"), preview_, Font::Body, 0xBBBBBB, Align::Center);

    const float ty = preview_.b() + 8, cx = w / 2;
    cv_.text(clock(sec(pos_)), {cx - 200, ty, 124, 32}, Font::Strong, pal_.text, Align::Right);
    cv_.text(clock(sec(mov().end_ticks())), {cx + 76, ty, 124, 32}, Font::Body, pal_.muted);
    paint_timeline();

    for (int i = 0; i < 4; i++) {
        const Widget* t = find(kTxtIn + i);
        if (!t) continue;
        cv_.text(t->name.substr(0, t->name.find(L':')), {t->r.x, t->r.y, t->r.w, 18}, Font::Small, pal_.muted);
        cv_.text(t->label, {t->r.x, t->r.y + 19, t->r.w, 22}, Font::Strong, pal_.text);
    }
    paint_notes(notes_rect_);
    if (job_) {
        const Rect bar = {w - kMargin - 110 - 12 - 220, data_.y + 25, 220, 8};
        const float p = float(job_->permille) / 1000;
        cv_.text(progress_text(), {bar.x, data_.y + 2, bar.w, 18}, Font::Small, pal_.text);
        cv_.fill(bar, pal_.track, 4);
        cv_.stroke(bar, pal_.line, 4);
        cv_.fill({bar.x, bar.y, max_of(8.0f, bar.w * p), bar.h}, pal_.accent, 4);
    }
}

void MainWindow::paint_join(float w, float) {
    if (const Widget* t = find(kTxtTitle)) cv_.text(t->label, t->r, Font::Title, pal_.text);
    if (const Widget* t = find(kTxtInfo)) cv_.text(t->label, t->r, Font::Small, pal_.muted);
    for (const Widget& r : wid_) {
        if (r.id < kRows || (r.id - kRows) % 4) continue;
        cv_.fill(r.r, pal_.surface, 9);
        cv_.stroke(r.r, r.checked ? pal_.bad : pal_.line, 9);
        cv_.text(format_number(u64((r.id - kRows) / 4 + 1)), {r.r.x + 8, r.r.y, 32, r.r.h}, Font::Strong, pal_.accent, Align::Center);
        cv_.text(r.label, {r.r.x + 48, r.r.y + 6, r.r.w - 190, 20}, Font::Strong, pal_.text);
        if (r.checked) cv_.text(kIcoWarn, {r.r.x + 48, r.r.y + 27, 16, 17}, Font::IconSmall, pal_.bad);
        const float in = r.checked ? 20.0f : 0.0f;
        cv_.text(r.value, {r.r.x + 48 + in, r.r.y + 27, r.r.w - 190 - in, 17}, Font::Small, r.checked ? pal_.bad : pal_.muted);
    }
    if (const Widget* t = find(kTxtMore)) cv_.text(t->label, t->r, Font::Small, pal_.muted);
    paint_notes(notes_rect_);
    if (job_) {
        const Rect bar = {kMargin, data_.y + 25, w - 2 * kMargin - 130, 8};
        const float p = float(job_->permille) / 1000;
        cv_.text(progress_text(), {bar.x, data_.y + 2, bar.w, 18}, Font::Small, pal_.text);
        cv_.fill(bar, pal_.track, 4);
        cv_.fill({bar.x, bar.y, max_of(8.0f, bar.w * p), bar.h}, pal_.accent, 4);
    }
}

void MainWindow::paint_keys() {
    if (const Widget* t = find(kTxtTitle)) cv_.text(t->label, t->r, Font::Title, pal_.text);
    if (const Widget* t = find(kTxtInfo)) cv_.text(t->label, t->r, Font::Small, pal_.muted);
    for (const Widget& w : wid_) {
        if (w.id >= kKeyTitle) {
            cv_.text(w.label, {w.r.x, w.r.y + 8, w.r.w, 22}, Font::Strong, pal_.accent);
            cv_.fill({w.r.x, w.r.b() - 3, w.r.w, 1}, pal_.line);
        }
        if (w.id < kKeyRow || w.id >= kKeyTitle) continue;
        float x = w.r.x;
        const float y = w.r.y + (w.r.h - 20) / 2;
        for (size_t at = 0; at < w.value.size();) {
            const size_t end = min_of(w.value.find(L' ', at), w.value.size());
            const std::wstring k = w.value.substr(at, end - at);
            at = end + 1;
            if (k == L"&" || k == L"/") {
                cv_.text(k == L"&" ? L"+" : L"/", {x, y, 14, 20}, Font::Small, pal_.muted, Align::Center);
                x += 14;
                continue;
            }
            const Rect r = {x, y, max_of(24.0f, cv_.measure(k, Font::Small) + 14), 20};
            cv_.fill(r, pal_.surface, 5);
            cv_.stroke(r, pal_.muted, 5);
            cv_.text(k, r, Font::Small, pal_.text, Align::Center);
            x += r.w;
        }
        cv_.text(w.label, {w.r.x + 164, w.r.y, w.r.w - 164, w.r.h}, Font::Body, pal_.text);
    }
}

void MainWindow::paint_timeline() {
    const Movie& m = mov();
    const double ts = m.v().timescale;
    const auto clip = [&](double a, double b, float top = 0, float bottom = 0) {
        const float x0 = max_of(tl_.x, min_of(x_of(a), tl_.r())), x1 = max_of(tl_.x, min_of(x_of(b), tl_.r()));
        return Rect{x0, tl_.y + top, x1 - x0, tl_.h - top - bottom};
    };

    // Regla
    static const double steps[] = {0.1, 0.2, 0.5, 1, 2, 5, 10, 15, 30, 60, 120, 300, 600, 900, 1800, 3600, 7200, 18000, 36000};
    const double per_dip = (v1_ - v0_) / ts / tl_.w;
    double step = steps[sizeof steps / sizeof *steps - 1];
    for (const double s : steps) if (s / per_dip >= 74) { step = s; break; }
    for (double k = ceil(v0_ / ts / step); k * step <= v1_ / ts && k - ceil(v0_ / ts / step) < 400; k++) {
        const float x = x_of(k * step * ts);
        cv_.fill({x, tl_.y - 5, 1, 5}, pal_.muted);
        if (x + 60 < tl_.r() + 14) cv_.text(clock(k * step, step < 1 ? 1 : 0), {x + 4, tl_.y - 18, 70, 15}, Font::Small, pal_.muted);
    }

    // Pista, parte que queda y parte que se va
    cv_.fill(tl_, pal_.track, 5);
    const double a = double(m.begin_ticks()), b = double(m.end_ticks()), in = double(marks_.in), out = double(marks_.out);
    if (marks_.remove) {
        cv_.fill(clip(a, in), pal_.select, 0);
        cv_.fill(clip(out, b), pal_.select, 0);
        const Rect gone = clip(in, out);
        const std::wstring t = tr(L"se quita", L"removed");
        if (gone.w > cv_.measure(t, Font::Small) + 16) cv_.text(t, {gone.x, gone.y + 6, gone.w, gone.h - 14}, Font::Small, pal_.muted, Align::Center);
    } else {
        cv_.fill(clip(in, out), pal_.select, 0);
    }

    // Lo que se agrega (o se oculta) entre el inicio real y el pedido
    if (plan_err_ == Err::Ok && !plan_.segs.empty()) {
        const SegInfo& s = marks_.remove ? plan_.segs.back() : plan_.segs[0];
        const bool hidden = s.key_in < s.real_in - 0.0005;
        const double from = (hidden ? s.key_in : s.real_in) * ts, to = (hidden ? s.real_in : s.want_in) * ts;
        if (to - from > 1) {
            const Rect r = clip(from, to);
            cv_.fill(r, pal_.surface, 0);
            cv_.hatch(r, hidden ? pal_.muted : pal_.accent);
            cv_.stroke(r, hidden ? pal_.muted : pal_.accent, 0);
            const std::wstring t = hidden ? tr(L"oculto", L"hidden") : tr(L"se agrega", L"added");
            const float tw = cv_.measure(t, Font::Small) + 10;
            if (r.w > tw + 6) {
                const Rect tag = {r.x + (r.w - tw) / 2, r.y + 9, tw, 18};
                cv_.fill(tag, pal_.surface, 4);
                cv_.text(t, tag, Font::Small, pal_.text, Align::Center);
            }
        }
    }

    // Fotogramas clave; si quedan demasiado juntos, solo los que se distinguen
    float last = -100;
    for (auto it = std::lower_bound(keys_.begin(), keys_.end(), i64(v0_)); it != keys_.end() && double(*it) <= v1_; ++it) {
        const float x = x_of(double(*it));
        if (x - last < 4) continue;
        // En alto contraste la selección usa el color de resalte: sobre ella va su color de texto.
        const bool over = pal_.contrast && ((*it >= marks_.in && *it < marks_.out) != marks_.remove);
        cv_.fill({x, tl_.b() - 9, 1, 9}, over ? pal_.on_accent : pal_.text, 0, pal_.contrast ? 1 : 0.75f);
        last = x;
    }
    if (pal_.contrast) cv_.stroke(tl_, pal_.line, 5);

    const float px = x_of(double(pos_));
    if (px >= tl_.x - 1 && px <= tl_.r() + 1) {
        if (pal_.contrast) cv_.fill({px - 2, tl_.y - 4, 4, tl_.h + 8}, pal_.back);
        cv_.fill({px - 1, tl_.y - 4, 2, tl_.h + 8}, pal_.text);
        cv_.triangle(px, tl_.y - 8, 6, pal_.text);
    }

    // Al apuntar a «Empezar aquí» o «Terminar aquí» se ve dónde quedaría la manija.
    const auto marks = [](int id) { return id == kMarkIn || id == kMarkOut; };
    const Widget* aim = find(marks(hover_) ? hover_ : focus_ring_ && marks(focus_) ? focus_ : 0);
    if (aim && !aim->enabled) aim = nullptr;
    const bool start = aim && aim->id == kMarkIn;
    const i64 to = aim ? mark_at(aim->id) : 0;
    if (aim && double(to) >= v0_ && double(to) <= v1_) {
        const float x = x_of(double(to));
        const Rect r = {start ? x - 6 : x, tl_.y - 3, 6, tl_.h + 6};
        cv_.fill(r, pal_.surface, 4);
        cv_.stroke(r, pal_.accent, 4, 2);
    }

    const float below = tl_.b() + 5;
    if (scroll_.w > 0) {
        const float len = float((v1_ - v0_) / (b - a)) * scroll_.w, at = float((v0_ - a) / (b - a)) * scroll_.w;
        cv_.fill({scroll_.x, scroll_.y + 2, scroll_.w, 4}, pal_.track, 2);
        cv_.fill({scroll_.x + at, scroll_.y + 1, max_of(len, 12.0f), 6}, pal_.muted, 3);
    } else {
        std::wstring k = keys_ok_ || !keys_.empty() ? tr(L"Las marcas bajas son fotogramas clave  ·  Ctrl + rueda acerca", L"Low ticks are keyframes  ·  Ctrl + wheel zooms")
                                                          : tr(L"Todos los fotogramas son clave  ·  Ctrl + rueda acerca", L"Every frame is a keyframe  ·  Ctrl + wheel zooms");
        if (aim) k = (start ? tr(L"Lo marcado empezará en el fotograma que ves: ", L"The marked part will start at the frame you see: ")
                            : tr(L"Lo marcado terminará en el fotograma que ves: ", L"The marked part will end at the frame you see: ")) + clock(sec(to));
        else if (const int on = is_sound(hover_) ? hover_ : is_sound(focus_) ? focus_ : 0) {
            if (on == kVolume) k = tr(L"Solo cambia lo que escuchas, nunca el archivo  ·  Doble clic restablece", L"Only changes what you hear, never the file  ·  Double-click resets");
            else if (on == kApply) k = tr(L"Guarda el corte con el volumen de Entrada: recodifica solo el sonido; el video queda intacto", L"Saves the cut at the Input volume: re-encodes only the sound; the video stays untouched");
            else if (cfg_.apply) k = tr(L"Cambia lo que escuchas y también el sonido del archivo que guardes  ·  Doble clic restablece", L"Changes what you hear and also the sound of the file you save  ·  Double-click resets");
            else k = tr(L"Solo cambia lo que escuchas; la opción de abajo lo aplica también al guardar  ·  Doble clic restablece", L"Only changes what you hear; the option below also applies it when saving  ·  Double-click resets");
        }
        else if (find(kMove)) k += tr(L"  ·  Arrastra la barra de arriba para mover lo marcado", L"  ·  Drag the bar on top to move the marked part");
        cv_.text(k, {tl_.x, below, tl_.w, 14}, Font::Small, aim ? pal_.text : pal_.muted);
    }
}

}  // namespace lc
