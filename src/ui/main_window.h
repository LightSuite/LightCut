#pragma once
#include <memory>
#include "../platform/config.h"
#include "../platform/export_job.h"
#include "../platform/player.h"
#include "strings.h"
#include "theme.h"
#include "widgets.h"

namespace lc {

// Un video abierto. No se mueve en memoria: Movie apunta a src.
struct Doc {
    std::wstring path;
    FileSource src;
    Movie movie;
    std::wstring name() const;
};

struct Marks {
    i64 in = 0, out = 0;  // ticks; out es el final exclusivo
    bool remove = false;  // quitar lo marcado en vez de conservarlo
    bool operator==(const Marks& o) const { return in == o.in && out == o.out && remove == o.remove; }
};

// Exportación en su propio hilo. La ventana no toca plan ni docs hasta que termina.
struct Job final : Progress {
    HANDLE thread = nullptr;
    HWND notify = nullptr;
    Plan plan;
    std::vector<const FileSource*> sources;
    std::wstring dest;
    float gain = 1;  // distinto de 1: recodifica el sonido
    ExportResult result;
    volatile LONG cancel = 0, permille = 0;
    bool step(u64 done, u64 total) override;
    static DWORD WINAPI run(void* self);
};

class MainWindow final : public UiaHost {
public:
    bool create(HINSTANCE inst, const std::vector<std::wstring>& files);
    HWND handle() const { return h_; }

private:
    enum class Screen : u8 { Empty, Edit, Join, Keys };
    enum class Drag : u8 { None, In, Out, Move, Head, Scroll, Slider };
    struct Note { std::wstring text; bool bad; };

    static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l);
    static LRESULT CALLBACK video_proc(HWND h, UINT m, WPARAM w, LPARAM l);
    LRESULT handle(UINT m, WPARAM w, LPARAM l);

    // UiaHost
    const std::vector<Widget>& widgets() const override { return wid_; }
    int focused() const override { return focus_; }
    float dip_scale() const override { return s_; }
    void uia_invoke(int id) override;
    void uia_set(int id, double value) override;
    void uia_focus(int id) override { SetFocus(h_); set_focus(id, true); }

    // Archivos
    void open_files(std::vector<std::wstring> files);
    void open_dialog(bool add);
    std::wstring save_dialog();
    void show_empty(const std::wstring& error);
    void toggle_keys();          // abre la página de atajos o vuelve a la pantalla anterior
    void check_join();

    // Edición
    const Movie& mov() const { return doc_->movie; }
    double sec(i64 t) const { return mov().seconds(t); }
    void set_marks(const Marks& m, bool undoable = true, i64 length = 0);
    Marks moved(i64 t) const;    // lo marcado, empezando en t
    bool whole() const { return marks_.in <= mov().begin_ticks() && marks_.out >= mov().end_ticks(); }
    i64 restart_ticks() const { return marks_.remove ? mov().begin_ticks() : marks_.in; }
    i64 mark_at(int id) const;             // dónde pondrían la marca los botones de inicio y fin
    void go(i64 t, bool show = true);      // mover el cabezal y la vista previa
    void step_focus(int dir, bool key);
    void toggle_play();
    void arm_loop();                       // pedir aviso al final de lo marcado
    void loop_back();                      // volver al inicio de lo marcado y seguir
    void set_level(int id, double v);      // entrada (dB) o salida (%)
    void apply_levels();
    bool audible() const;
    bool resound() const { return screen_ == Screen::Edit && cfg_.apply && gain_ && audible(); }  // se guardará con otro volumen
    std::wstring gain_text() const;
    void replan();
    void drag_to(float x);
    void zoom(float x, double factor);
    void view(i64 a, i64 b);               // mostrar ese tramo en la línea de tiempo
    void pan(double ticks);
    void follow(i64 t);

    // Exportación
    void start_export(const std::wstring& dest);
    void finish_export();
    void show_result(bool folder);

    // Interfaz
    void refresh();              // recalcula controles y repinta todo
    void layout();
    void layout_edit(float w, float h);
    void layout_join(float w, float h);
    void layout_keys(float w, float h);
    float add_keys_button(float right, bool enabled);
    void place_video();
    void paint();
    void paint_edit(float w, float h);
    void paint_join(float w, float h);
    void paint_keys();
    void paint_timeline();
    void paint_notes(const Rect& r);
    std::wstring progress_text() const;
    void paint_widget(const Widget& w);
    void command(int id);
    bool key(WPARAM k);
    void menu(POINT screen);
    void set_focus(int id, bool visible);
    void next_focus(int dir);
    void screen_changed();       // avisa a UI Automation que los controles son otros
    int hit(float x, float y) const;
    const Widget* find(int id) const;
    Widget& add(int id, Kind k, const Rect& r, const std::wstring& label, const wchar_t* icon = nullptr);
    void apply_language();
    void invalidate(const Rect& r);
    float x_of(double t) const { return tl_.x + float((t - v0_) / (v1_ - v0_)) * tl_.w; }
    double t_of(float x) const { return v0_ + double((x - tl_.x) / tl_.w) * (v1_ - v0_); }
    std::wstring clock(double seconds, int dec = 2) const;

    HWND h_ = nullptr, video_ = nullptr;
    float s_ = 1;
    Canvas cv_;
    Palette pal_ = {};
    Config cfg_;
    Player player_;
    Screen screen_ = Screen::Empty, back_ = Screen::Empty;  // back_: a cuál volver desde los atajos
    int back_focus_ = 0;
    std::vector<Widget> wid_;
    int focus_ = 0, hover_ = 0, down_ = 0, pressed_ = 0;
    bool focus_ring_ = false;
    std::wstring empty_error_;

    std::unique_ptr<Doc> doc_;
    std::vector<i64> keys_;
    bool keys_ok_ = false;
    Marks marks_;
    i64 length_ = 0;             // duración pedida: al moverse, los fotogramas irregulares no la van cambiando
    std::vector<Marks> undo_;
    i64 pos_ = 0;
    bool loop_pending_ = false;  // esperando que termine la búsqueda para repetir
    bool resume_drag_ = false;   // al soltar la manija o el cabezal, seguir reproduciendo
    bool cut_preview_ = false;   // probando lo marcado: frenar al llegar al fin
    int gain_ = 0;               // dB de entrada; cada video empieza en 0
    bool muted_ = false;
    ULONGLONG limited_ = 0;      // hasta cuándo se muestra que el limitador actúa
    double v0_ = 0, v1_ = 1;
    Plan plan_;
    Err plan_err_ = Err::Ok;
    u64 plan_bytes_ = 0;
    std::vector<Note> notes_;
    Drag drag_ = Drag::None;
    Marks drag_start_;
    i64 drag_pos_ = 0;           // cabezal al empezar, por si se cancela
    bool drag_moved_ = false;    // la barra ya se movió: soltarla no es un clic
    float drag_off_ = 0;
    double drag_grab_ = 0;       // de dónde se tomó la barra, desde el inicio de lo marcado
    Rect preview_, tl_, tl_hit_, scroll_, data_, notes_rect_;

    std::vector<std::unique_ptr<Doc>> list_;
    std::vector<std::wstring> list_error_;
    int list_first_ = 0, list_rows_ = 1, wheel_ = 0;

    std::unique_ptr<Job> job_;
    std::wstring done_path_;
    std::wstring done_text_;
    bool closing_ = false;
};

}  // namespace lc
