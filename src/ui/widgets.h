// Descripción de cada control dibujado: la usan el dibujo, el ratón, el teclado y UI Automation.
#pragma once
#include <string>
#include <vector>
#include "canvas.h"

namespace lc {

enum class Kind : u8 { Text, Button, Primary, Icon, Check, Option, Drop, Handle, Slider };

struct Widget {
    int id = 0;
    Kind kind = Kind::Text;
    Rect r;
    std::wstring label;          // texto visible
    std::wstring name;           // nombre accesible; vacío = label
    std::wstring value;          // Handle y Slider: posición como texto
    double num = 0, lo = 0, hi = 0, small_step = 0, large_step = 0;
    const wchar_t* icon = nullptr;
    bool enabled = true, checked = false;
    bool focusable() const { return kind != Kind::Text && enabled; }
    const std::wstring& title() const { return name.empty() ? label : name; }
};

// Lo que la ventana ofrece a UI Automation. Todo se llama en el hilo de la ventana.
struct UiaHost {
    virtual const std::vector<Widget>& widgets() const = 0;
    virtual int focused() const = 0;
    virtual float dip_scale() const = 0;
    virtual void uia_invoke(int id) = 0;
    virtual void uia_set(int id, double value) = 0;
    virtual void uia_focus(int id) = 0;
protected:
    ~UiaHost() = default;
};

LRESULT uia_get_object(HWND h, WPARAM wp, LPARAM lp, UiaHost* host);
void uia_focus_changed(HWND h, UiaHost* host, int id);
void uia_value_changed(HWND h, UiaHost* host, int id);
void uia_state_changed(HWND h, UiaHost* host, int id);  // casillas y opciones
void uia_structure_changed(HWND h, UiaHost* host);
void uia_announce(HWND h, UiaHost* host, const std::wstring& text);
void uia_detach(HWND h);  // al destruir la ventana

}  // namespace lc
