#include "canvas.h"
#include <math.h>

namespace lc {

namespace {

template <class T> void drop(T*& p) {
    if (p) p->Release();
    p = nullptr;
}

// Une IDWriteTextLayout con el mapa de bits.
struct Painter final : IDWriteTextRenderer {
    IDWriteBitmapRenderTarget* target;
    IDWriteRenderingParams* params;
    COLORREF color;
    float scale;
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, void** out) override { *out = nullptr; return E_NOINTERFACE; }
    ULONG STDMETHODCALLTYPE AddRef() override { return 1; }
    ULONG STDMETHODCALLTYPE Release() override { return 1; }
    HRESULT STDMETHODCALLTYPE IsPixelSnappingDisabled(void*, BOOL* b) override { *b = FALSE; return S_OK; }
    HRESULT STDMETHODCALLTYPE GetCurrentTransform(void*, DWRITE_MATRIX* m) override { *m = {1, 0, 0, 1, 0, 0}; return S_OK; }
    HRESULT STDMETHODCALLTYPE GetPixelsPerDip(void*, FLOAT* p) override { *p = scale; return S_OK; }
    HRESULT STDMETHODCALLTYPE DrawGlyphRun(void*, FLOAT x, FLOAT y, DWRITE_MEASURING_MODE mode, const DWRITE_GLYPH_RUN* run,
                                           const DWRITE_GLYPH_RUN_DESCRIPTION*, IUnknown*) override {
        return target->DrawGlyphRun(x, y, mode, run, params, color, nullptr);
    }
    HRESULT STDMETHODCALLTYPE DrawUnderline(void*, FLOAT, FLOAT, const DWRITE_UNDERLINE*, IUnknown*) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE DrawStrikethrough(void*, FLOAT, FLOAT, const DWRITE_STRIKETHROUGH*, IUnknown*) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE DrawInlineObject(void*, FLOAT x, FLOAT y, IDWriteInlineObject* o, BOOL s, BOOL r, IUnknown*) override {
        return o ? o->Draw(nullptr, this, x, y, s, r, nullptr) : S_OK;
    }
};

float clamp01(float v) { return v < 0 ? 0 : v > 1 ? 1 : v; }

// Distancia con signo al borde de un rectángulo redondeado.
float round_dist(float px, float py, const Rect& r, float rad) {
    const float qx = fabsf(px - (r.x + r.w / 2)) - r.w / 2 + rad, qy = fabsf(py - (r.y + r.h / 2)) - r.h / 2 + rad;
    const float ax = qx > 0 ? qx : 0, ay = qy > 0 ? qy : 0, in = qx > qy ? qx : qy;
    return sqrtf(ax * ax + ay * ay) + (in < 0 ? in : 0) - rad;
}

}  // namespace

bool Canvas::init() {
    const HMODULE m = LoadLibraryExW(L"dwrite.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    using Create = HRESULT(WINAPI*)(DWRITE_FACTORY_TYPE, REFIID, IUnknown**);
    const auto create = m ? reinterpret_cast<Create>(reinterpret_cast<void*>(GetProcAddress(m, "DWriteCreateFactory"))) : nullptr;
    if (!create || FAILED(create(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), reinterpret_cast<IUnknown**>(&dw_)))) return false;
    if (FAILED(dw_->GetGdiInterop(&interop_))) return false;
    dw_->CreateCustomRenderingParams(1.8f, 0.5f, 0, DWRITE_PIXEL_GEOMETRY_FLAT, DWRITE_RENDERING_MODE_DEFAULT, &params_);
    IDWriteFontCollection* fonts = nullptr;
    if (SUCCEEDED(dw_->GetSystemFontCollection(&fonts, FALSE))) {
        UINT32 i;
        BOOL ok = FALSE;
        if (SUCCEEDED(fonts->FindFamilyName(L"Segoe UI Variable Text", &i, &ok)) && ok) ui_ = L"Segoe UI Variable Text";
        if (SUCCEEDED(fonts->FindFamilyName(L"Segoe Fluent Icons", &i, &ok)) && ok) icons_ = L"Segoe Fluent Icons";
        fonts->Release();
    }
    return true;
}

void Canvas::release() {
    for (IDWriteTextFormat*& f : formats_) drop(f);
    drop(target_);
    drop(params_);
    drop(interop_);
    drop(dw_);
}

IDWriteTextFormat* Canvas::format(Font f) {
    IDWriteTextFormat*& t = formats_[size_t(f)];
    if (t) return t;
    struct Spec { float size; DWRITE_FONT_WEIGHT weight; bool icon; };
    static const Spec specs[] = {{12, DWRITE_FONT_WEIGHT_NORMAL, false}, {14, DWRITE_FONT_WEIGHT_NORMAL, false},
                                 {14, DWRITE_FONT_WEIGHT_SEMI_BOLD, false}, {22, DWRITE_FONT_WEIGHT_SEMI_BOLD, false},
                                 {16, DWRITE_FONT_WEIGHT_NORMAL, true}, {12, DWRITE_FONT_WEIGHT_NORMAL, true},
                                 {44, DWRITE_FONT_WEIGHT_NORMAL, true}};
    const Spec& s = specs[size_t(f)];
    if (FAILED(dw_->CreateTextFormat(s.icon ? icons_ : ui_, nullptr, s.weight, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, s.size, L"", &t)))
        return nullptr;
    t->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    return t;
}

bool Canvas::begin(HDC dc, int w, int h, float scale) {
    if (!interop_ || w < 1 || h < 1) return false;
    if (target_ && (w > cap_w_ || h > cap_h_ || w < cap_w_ / 2 || h < cap_h_ / 2)) drop(target_);
    if (!target_) {
        if (FAILED(interop_->CreateBitmapRenderTarget(dc, UINT32(w), UINT32(h), &target_))) return false;
        cap_w_ = w;
        cap_h_ = h;
        IDWriteBitmapRenderTarget1* t1 = nullptr;
        if (SUCCEEDED(target_->QueryInterface(__uuidof(IDWriteBitmapRenderTarget1), reinterpret_cast<void**>(&t1)))) {
            t1->SetTextAntialiasMode(DWRITE_TEXT_ANTIALIAS_MODE_GRAYSCALE);
            t1->Release();
        }
    }
    target_->SetPixelsPerDip(scale);
    DIBSECTION ds;
    const HGDIOBJ bmp = GetCurrentObject(target_->GetMemoryDC(), OBJ_BITMAP);
    if (GetObjectW(bmp, sizeof ds, &ds) != sizeof ds || ds.dsBm.bmBitsPixel != 32) return false;
    stride_ = ds.dsBm.bmWidth;
    bits_ = static_cast<u32*>(ds.dsBm.bmBits);
    // GDI no informa de forma fiable el sentido de las filas: se comprueba con un píxel.
    bits_[0] = 0;
    SetPixelV(target_->GetMemoryDC(), 0, 0, RGB(255, 255, 255));
    GdiFlush();
    if (!(bits_[0] & 0xFFFFFF)) { bits_ += ptrdiff_t(stride_) * (ds.dsBm.bmHeight - 1); stride_ = -stride_; }
    w_ = w;
    h_ = h;
    scale_ = scale;
    clip_ = {0, 0, w, h};
    return true;
}

void Canvas::end(HDC dc, const RECT& a) {
    BitBlt(dc, a.left, a.top, a.right - a.left, a.bottom - a.top, target_->GetMemoryDC(), a.left, a.top, SRCCOPY);
}

// `inner` es la zona donde la cobertura es constante (1 si `full`, 0 si no): no se calcula punto a punto.
template <class F> void Canvas::shade(const Rect& r, u32 color, float alpha, F cover, const RECT& inner, bool full) {
    const int x0 = int(max_of(float(clip_.left), floorf(r.x))), y0 = int(max_of(float(clip_.top), floorf(r.y)));
    const int x1 = int(min_of(float(clip_.right), ceilf(r.r()))), y1 = int(min_of(float(clip_.bottom), ceilf(r.b())));
    const int cr = int(color >> 16 & 255), cg = int(color >> 8 & 255), cb = int(color & 255);
    const auto put = [&](u32& p, int a) {
        if (a <= 0) return;
        if (a >= 256) { p = color; return; }
        const int r0 = int(p >> 16 & 255), g0 = int(p >> 8 & 255), b0 = int(p & 255);
        p = u32(r0 + (cr - r0) * a / 256) << 16 | u32(g0 + (cg - g0) * a / 256) << 8 | u32(b0 + (cb - b0) * a / 256);
    };
    const int i0 = max_of(x0, int(inner.left)), i1 = min_of(x1, int(inner.right)), solid = full ? int(alpha * 256 + 0.5f) : 0;
    for (int y = y0; y < y1; y++) {
        u32* row = bits_ + ptrdiff_t(stride_) * y;
        const bool in = i1 > i0 && y >= inner.top && y < inner.bottom;
        for (int x = x0; x < x1; x++) {
            if (in && x == i0) {
                if (solid) for (; x < i1; x++) put(row[x], solid);
                x = i1 - 1;
                continue;
            }
            put(row[x], int(cover(float(x) + 0.5f, float(y) + 0.5f) * alpha * 256 + 0.5f));
        }
    }
}

static RECT inside(const Rect& r, float d) {
    return {LONG(ceilf(r.x + d)), LONG(ceilf(r.y + d)), LONG(floorf(r.r() - d)), LONG(floorf(r.b() - d))};
}

static Rect scaled(const Rect& r, float s) { return {r.x * s, r.y * s, r.w * s, r.h * s}; }

void Canvas::clear(u32 color) {
    for (LONG y = clip_.top; y < clip_.bottom; y++) {
        u32* row = bits_ + ptrdiff_t(stride_) * y;
        for (LONG x = clip_.left; x < clip_.right; x++) row[x] = color;
    }
}

void Canvas::fill(const Rect& d, u32 color, float radius, float alpha) {
    const Rect r = scaled(d, scale_);
    const float rad = min_of(radius * scale_, min_of(r.w, r.h) / 2);
    if (r.w <= 0 || r.h <= 0) return;
    shade(r, color, alpha, [&](float x, float y) { return clamp01(0.5f - round_dist(x, y, r, rad)); }, inside(r, rad + 1), true);
}

void Canvas::stroke(const Rect& d, u32 color, float radius, float width, bool dashed) {
    const Rect r = scaled(d, scale_);
    const float rad = min_of(radius * scale_, min_of(r.w, r.h) / 2), wd = max_of(1.0f, roundf(width * scale_)), step = 6 * scale_;
    shade(r, color, 1, [&](float x, float y) {
        const float e = round_dist(x, y, r, rad);
        if (e < -wd - 1) return 0.0f;
        if (dashed) {
            const bool side = min_of(fabsf(x - r.x), fabsf(x - r.r())) < min_of(fabsf(y - r.y), fabsf(y - r.b()));
            if (int((side ? y : x) / step) & 1) return 0.0f;
        }
        return clamp01(0.5f - e) * clamp01(e + wd + 0.5f);
    }, inside(r, rad + wd + 1), false);
}

void Canvas::hatch(const Rect& d, u32 color, float alpha) {
    const Rect r = scaled(d, scale_);
    const float step = 7 * scale_;
    shade(r, color, alpha, [&](float x, float y) {
        if (x < r.x || x > r.r()) return 0.0f;
        const float k = fmodf(x + y, step) / step;
        return clamp01((0.22f - fabsf(k - 0.5f)) * step);
    }, RECT(), false);
}

void Canvas::triangle(float x, float y, float size, u32 color) {
    const float s = size * scale_, cx = x * scale_, top = y * scale_;
    shade({cx - s, top, 2 * s, s}, color, 1, [&](float px, float py) { return clamp01((s - (py - top)) - fabsf(px - cx) + 0.5f); }, RECT(), false);
}

IDWriteTextLayout* Canvas::layout(const std::wstring& s, Font f, float w, float h, Align a, bool wrap) {
    IDWriteTextFormat* t = format(f);
    IDWriteTextLayout* l = nullptr;
    if (!t || FAILED(dw_->CreateTextLayout(s.c_str(), UINT32(s.size()), t, max_of(w, 0.0f), max_of(h, 0.0f), &l))) return nullptr;
    l->SetTextAlignment(a == Align::Center ? DWRITE_TEXT_ALIGNMENT_CENTER : a == Align::Right ? DWRITE_TEXT_ALIGNMENT_TRAILING : DWRITE_TEXT_ALIGNMENT_LEADING);
    if (wrap) {
        l->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
    } else {
        l->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        IDWriteInlineObject* dots = nullptr;
        if (SUCCEEDED(dw_->CreateEllipsisTrimmingSign(t, &dots))) {
            const DWRITE_TRIMMING trim = {DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
            l->SetTrimming(&trim, dots);
            dots->Release();
        }
    }
    return l;
}

float Canvas::text(const std::wstring& s, const Rect& r, Font f, u32 color, Align a, bool wrap) {
    if (s.empty() || r.y * scale_ > float(clip_.bottom) || r.b() * scale_ < float(clip_.top) || r.x * scale_ > float(clip_.right) ||
        r.r() * scale_ < float(clip_.left))
        return 0;
    IDWriteTextLayout* l = layout(s, f, r.w, r.h, a, wrap);
    if (!l) return 0;
    Painter p;
    p.target = target_;
    p.params = params_;
    p.color = RGB(color >> 16 & 255, color >> 8 & 255, color & 255);
    p.scale = scale_;
    l->Draw(nullptr, &p, r.x, r.y);
    DWRITE_TEXT_METRICS m = {};
    l->GetMetrics(&m);
    l->Release();
    GdiFlush();
    return m.height;
}

float Canvas::measure(const std::wstring& s, Font f, float max_w, float* height) {
    IDWriteTextLayout* l = layout(s, f, max_w, 1000, Align::Left, max_w < 100000);
    if (!l) return 0;
    DWRITE_TEXT_METRICS m = {};
    l->GetMetrics(&m);
    l->Release();
    if (height) *height = m.height;
    return m.widthIncludingTrailingWhitespace;
}

}  // namespace lc
