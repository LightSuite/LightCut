// Lienzo: figuras suavizadas sobre el mapa de bits de DirectWrite, y texto encima.
#pragma once
#include <windows.h>
#include <dwrite_1.h>
#include <string>
#include "../core/bytes.h"

namespace lc {

struct Rect {
    float x = 0, y = 0, w = 0, h = 0;
    float r() const { return x + w; }
    float b() const { return y + h; }
    bool has(float px, float py) const { return px >= x && py >= y && px < r() && py < b(); }
    Rect inset(float d) const { return {x + d, y + d, w - 2 * d, h - 2 * d}; }
};

enum class Font : u8 { Small, Body, Strong, Title, Icon, IconSmall, IconBig, Count };
enum class Align : u8 { Left, Center, Right };

class Canvas {
public:
    ~Canvas() { release(); }
    bool init();
    void release();
    bool begin(HDC dc, int w, int h, float scale);  // tamaño en píxeles; el resto en DIP
    void clip(const RECT& area) { clip_ = area; }  // en píxeles; lo de afuera no se dibuja
    void end(HDC dc, const RECT& area);

    void clear(u32 color);
    void fill(const Rect& r, u32 color, float radius = 0, float alpha = 1);
    void stroke(const Rect& r, u32 color, float radius, float width = 1, bool dashed = false);
    void hatch(const Rect& r, u32 color, float alpha = 1);
    void triangle(float x, float y, float size, u32 color);  // punta hacia abajo
    // Devuelve la altura ocupada. Con wrap parte en líneas; sin él recorta con puntos.
    float text(const std::wstring& s, const Rect& r, Font f, u32 color, Align a = Align::Left, bool wrap = false);
    float measure(const std::wstring& s, Font f, float max_w = 100000, float* height = nullptr);
    float scale() const { return scale_; }

private:
    IDWriteTextLayout* layout(const std::wstring& s, Font f, float w, float h, Align a, bool wrap);
    IDWriteTextFormat* format(Font f);
    template <class F> void shade(const Rect& r, u32 color, float alpha, F cover, const RECT& inner, bool full);
    IDWriteFactory* dw_ = nullptr;
    IDWriteGdiInterop* interop_ = nullptr;
    IDWriteRenderingParams* params_ = nullptr;
    IDWriteBitmapRenderTarget* target_ = nullptr;
    IDWriteTextFormat* formats_[size_t(Font::Count)] = {};
    const wchar_t *ui_ = L"Segoe UI", *icons_ = L"Segoe MDL2 Assets";
    u32* bits_ = nullptr;
    int stride_ = 0, w_ = 0, h_ = 0, cap_w_ = 0, cap_h_ = 0;
    float scale_ = 1;
    RECT clip_ = {};
};

}  // namespace lc
