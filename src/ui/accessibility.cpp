// UI Automation para los controles dibujados. uiautomationcore.dll se carga solo cuando
// un lector de pantalla u otra herramienta pregunta por la ventana.
#include <initguid.h>
#include "widgets.h"
#include "../core/format.h"
#include <uiautomation.h>

namespace lc {

namespace {

struct Api {
    LRESULT(WINAPI* ret)(HWND, WPARAM, LPARAM, IRawElementProviderSimple*);
    HRESULT(WINAPI* host)(HWND, IRawElementProviderSimple**);
    HRESULT(WINAPI* event)(IRawElementProviderSimple*, EVENTID);
    HRESULT(WINAPI* prop)(IRawElementProviderSimple*, PROPERTYID, VARIANT, VARIANT);
    HRESULT(WINAPI* notify)(IRawElementProviderSimple*, int, int, BSTR, BSTR);
    BOOL(WINAPI* listening)();
    HRESULT(WINAPI* structure)(IRawElementProviderSimple*, StructureChangeType, int*, int);
    bool ready = false;
};
Api g;

bool load() {
    if (g.ready) return true;
    const HMODULE m = LoadLibraryExW(L"uiautomationcore.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!m) return false;
    const auto get = [&](const char* n, auto& f) { f = reinterpret_cast<std::remove_reference_t<decltype(f)>>(reinterpret_cast<void*>(GetProcAddress(m, n))); };
    get("UiaReturnRawElementProvider", g.ret);
    get("UiaHostProviderFromHwnd", g.host);
    get("UiaRaiseAutomationEvent", g.event);
    get("UiaRaiseAutomationPropertyChangedEvent", g.prop);
    get("UiaRaiseNotificationEvent", g.notify);
    get("UiaClientsAreListening", g.listening);
    get("UiaRaiseStructureChangedEvent", g.structure);
    g.ready = g.ret && g.host && g.event && g.prop && g.listening;
    return g.ready;
}

BSTR text(const std::wstring& s) { return SysAllocStringLen(s.data(), UINT(s.size())); }

// Ventana viva; los proveedores que sobrevivan a ella responden "no disponible".
UiaHost* g_host = nullptr;
HWND g_hwnd = nullptr;

struct Provider final : IRawElementProviderSimple, IRawElementProviderFragment, IRawElementProviderFragmentRoot,
                        IInvokeProvider, IToggleProvider, IRangeValueProvider, ISelectionItemProvider {
    LONG refs = 1;
    int id;  // 0 = raíz
    explicit Provider(int i) : id(i) {}

    static int index_of(int id) {
        const auto& w = g_host->widgets();
        for (size_t i = 0; i < w.size(); i++)
            if (w[i].id == id) return int(i);
        return -1;
    }
    const Widget* get() const {
        const int i = g_host && id ? index_of(id) : -1;
        return i < 0 ? nullptr : &g_host->widgets()[size_t(i)];
    }

    ULONG STDMETHODCALLTYPE AddRef() override { return ULONG(InterlockedIncrement(&refs)); }
    ULONG STDMETHODCALLTYPE Release() override {
        const LONG n = InterlockedDecrement(&refs);
        if (!n) delete this;
        return ULONG(n);
    }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override {
        if (iid == IID_IUnknown || iid == IID_IRawElementProviderSimple) *out = static_cast<IRawElementProviderSimple*>(this);
        else if (iid == IID_IRawElementProviderFragment) *out = static_cast<IRawElementProviderFragment*>(this);
        else if (iid == IID_IRawElementProviderFragmentRoot && !id) *out = static_cast<IRawElementProviderFragmentRoot*>(this);
        else if (iid == IID_IInvokeProvider) *out = static_cast<IInvokeProvider*>(this);
        else if (iid == IID_IToggleProvider) *out = static_cast<IToggleProvider*>(this);
        else if (iid == IID_IRangeValueProvider) *out = static_cast<IRangeValueProvider*>(this);
        else if (iid == IID_ISelectionItemProvider) *out = static_cast<ISelectionItemProvider*>(this);
        else { *out = nullptr; return E_NOINTERFACE; }
        AddRef();
        return S_OK;
    }

    // IRawElementProviderSimple
    HRESULT STDMETHODCALLTYPE get_ProviderOptions(ProviderOptions* o) override {
        *o = ProviderOptions(ProviderOptions_ServerSideProvider | ProviderOptions_UseComThreading);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetPatternProvider(PATTERNID p, IUnknown** out) override {
        *out = nullptr;
        const Widget* w = get();
        if (!w) return S_OK;
        const bool button = w->kind == Kind::Button || w->kind == Kind::Primary || w->kind == Kind::Icon || w->kind == Kind::Drop;
        if (p == UIA_InvokePatternId && button) *out = static_cast<IInvokeProvider*>(this);
        else if (p == UIA_TogglePatternId && w->kind == Kind::Check) *out = static_cast<IToggleProvider*>(this);
        else if (p == UIA_RangeValuePatternId && (w->kind == Kind::Handle || w->kind == Kind::Slider)) *out = static_cast<IRangeValueProvider*>(this);
        else if (p == UIA_SelectionItemPatternId && w->kind == Kind::Option) *out = static_cast<ISelectionItemProvider*>(this);
        if (*out) AddRef();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetPropertyValue(PROPERTYID p, VARIANT* v) override {
        VariantInit(v);
        const auto flag = [&](bool b) { v->vt = VT_BOOL; v->boolVal = b ? VARIANT_TRUE : VARIANT_FALSE; };
        const auto str = [&](const std::wstring& s) { v->vt = VT_BSTR; v->bstrVal = text(s); };
        if (p == UIA_FrameworkIdPropertyId) { str(L"LightCut"); return S_OK; }
        if (!id) return S_OK;
        const Widget* w = get();
        if (!w) return UIA_E_ELEMENTNOTAVAILABLE;
        switch (p) {
        case UIA_NamePropertyId: str(w->kind == Kind::Handle || w->kind == Kind::Slider ? w->title() + L", " + w->value : w->title()); break;
        case UIA_ControlTypePropertyId:
            v->vt = VT_I4;
            v->lVal = w->kind == Kind::Text ? UIA_TextControlTypeId : w->kind == Kind::Check ? UIA_CheckBoxControlTypeId
                    : w->kind == Kind::Option ? UIA_RadioButtonControlTypeId : w->kind == Kind::Handle || w->kind == Kind::Slider ? UIA_SliderControlTypeId : UIA_ButtonControlTypeId;
            break;
        case UIA_AutomationIdPropertyId: str(format_number(u64(id))); break;
        case UIA_IsEnabledPropertyId: flag(w->enabled); break;
        case UIA_IsKeyboardFocusablePropertyId: flag(w->focusable()); break;
        case UIA_HasKeyboardFocusPropertyId: flag(g_host->focused() == id && GetFocus() == g_hwnd); break;
        case UIA_IsControlElementPropertyId: case UIA_IsContentElementPropertyId: flag(true); break;
        }
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE get_HostRawElementProvider(IRawElementProviderSimple** out) override {
        *out = nullptr;
        return id || !g_hwnd ? S_OK : g.host(g_hwnd, out);
    }

    // IRawElementProviderFragment
    HRESULT STDMETHODCALLTYPE Navigate(NavigateDirection d, IRawElementProviderFragment** out) override {
        *out = nullptr;
        if (!g_host) return UIA_E_ELEMENTNOTAVAILABLE;
        const auto& w = g_host->widgets();
        const auto give = [&](int i) { if (i >= 0 && i < int(w.size())) *out = new Provider(w[size_t(i)].id); };
        if (!id) {
            if (d == NavigateDirection_FirstChild) give(0);
            else if (d == NavigateDirection_LastChild) give(int(w.size()) - 1);
            return S_OK;
        }
        const int i = index_of(id);
        if (i < 0) return UIA_E_ELEMENTNOTAVAILABLE;
        if (d == NavigateDirection_Parent) *out = new Provider(0);
        else if (d == NavigateDirection_NextSibling) give(i + 1);
        else if (d == NavigateDirection_PreviousSibling) give(i - 1);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetRuntimeId(SAFEARRAY** out) override {
        *out = nullptr;
        if (!id) return S_OK;
        SAFEARRAY* a = SafeArrayCreateVector(VT_I4, 0, 2);
        if (!a) return E_OUTOFMEMORY;
        LONG k = 0;
        int v[2] = {UiaAppendRuntimeId, id};
        SafeArrayPutElement(a, &k, &v[0]);
        k = 1;
        SafeArrayPutElement(a, &k, &v[1]);
        *out = a;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE get_BoundingRectangle(UiaRect* r) override {
        *r = {0, 0, 0, 0};
        const Widget* w = get();
        if (!w) return S_OK;
        const float s = g_host->dip_scale();
        POINT p = {LONG(w->r.x * s), LONG(w->r.y * s)};
        ClientToScreen(g_hwnd, &p);
        *r = {double(p.x), double(p.y), double(w->r.w * s), double(w->r.h * s)};
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetEmbeddedFragmentRoots(SAFEARRAY** out) override { *out = nullptr; return S_OK; }
    HRESULT STDMETHODCALLTYPE SetFocus() override {
        if (g_host && id) g_host->uia_focus(id);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE get_FragmentRoot(IRawElementProviderFragmentRoot** out) override { *out = new Provider(0); return S_OK; }

    // IRawElementProviderFragmentRoot
    HRESULT STDMETHODCALLTYPE ElementProviderFromPoint(double x, double y, IRawElementProviderFragment** out) override {
        *out = nullptr;
        if (!g_host) return S_OK;
        POINT p = {LONG(x), LONG(y)};
        ScreenToClient(g_hwnd, &p);
        const float s = g_host->dip_scale();
        const auto& w = g_host->widgets();
        for (size_t i = w.size(); i-- > 0;)
            if (w[i].r.has(float(p.x) / s, float(p.y) / s)) { *out = new Provider(w[i].id); break; }
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetFocus(IRawElementProviderFragment** out) override {
        *out = g_host && g_host->focused() ? new Provider(g_host->focused()) : nullptr;
        return S_OK;
    }
    static HWND GetFocus() { return ::GetFocus(); }

    // Patrones
    HRESULT STDMETHODCALLTYPE Invoke() override {
        const Widget* w = get();
        if (!w) return UIA_E_ELEMENTNOTAVAILABLE;
        if (!w->enabled) return UIA_E_ELEMENTNOTENABLED;
        g_host->uia_invoke(id);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE Toggle() override { return Invoke(); }
    HRESULT STDMETHODCALLTYPE get_ToggleState(ToggleState* t) override {
        const Widget* w = get();
        *t = w && w->checked ? ToggleState_On : ToggleState_Off;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE Select() override { return Invoke(); }
    HRESULT STDMETHODCALLTYPE AddToSelection() override { return Invoke(); }
    HRESULT STDMETHODCALLTYPE RemoveFromSelection() override { return UIA_E_INVALIDOPERATION; }
    HRESULT STDMETHODCALLTYPE get_IsSelected(WINBOOL* b) override {
        const Widget* w = get();
        *b = w && w->checked;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE get_SelectionContainer(IRawElementProviderSimple** out) override { *out = nullptr; return S_OK; }
    HRESULT STDMETHODCALLTYPE SetValue(double v) override {
        const Widget* w = get();
        if (!w) return UIA_E_ELEMENTNOTAVAILABLE;
        if (!w->enabled) return UIA_E_ELEMENTNOTENABLED;
        if (!(v >= w->lo && v <= w->hi)) return E_INVALIDARG;
        g_host->uia_set(id, v);
        return S_OK;
    }
    double field(double Widget::*f) const { const Widget* w = get(); return w ? w->*f : 0; }
    HRESULT STDMETHODCALLTYPE get_Value(double* v) override { *v = field(&Widget::num); return S_OK; }
    HRESULT STDMETHODCALLTYPE get_IsReadOnly(WINBOOL* b) override { const Widget* w = get(); *b = !w || !w->enabled; return S_OK; }
    HRESULT STDMETHODCALLTYPE get_Maximum(double* v) override { *v = field(&Widget::hi); return S_OK; }
    HRESULT STDMETHODCALLTYPE get_Minimum(double* v) override { *v = field(&Widget::lo); return S_OK; }
    HRESULT STDMETHODCALLTYPE get_LargeChange(double* v) override { *v = field(&Widget::large_step); return S_OK; }
    HRESULT STDMETHODCALLTYPE get_SmallChange(double* v) override { *v = field(&Widget::small_step); return S_OK; }
    virtual ~Provider() = default;
};

bool listening() { return g.ready && g.listening(); }

}  // namespace

LRESULT uia_get_object(HWND h, WPARAM wp, LPARAM lp, UiaHost* host) {
    if (LONG(lp) != UiaRootObjectId || !load()) return DefWindowProcW(h, WM_GETOBJECT, wp, lp);
    g_host = host;
    g_hwnd = h;
    Provider* p = new Provider(0);
    const LRESULT r = g.ret(h, wp, lp, p);
    p->Release();
    return r;
}

void uia_detach(HWND h) {
    if (g.ready) g.ret(h, 0, 0, nullptr);
    g_host = nullptr;
    g_hwnd = nullptr;
}

void uia_focus_changed(HWND h, UiaHost*, int id) {
    if (!listening() || !g_host || !id || ::GetFocus() != h) return;  // no interrumpir a otra ventana
    Provider* p = new Provider(id);
    g.event(p, UIA_AutomationFocusChangedEventId);
    p->Release();
}

void uia_value_changed(HWND, UiaHost*, int id) {
    if (!listening() || !g_host) return;
    Provider* p = new Provider(id);
    VARIANT a, b;
    VariantInit(&a);
    b.vt = VT_R8;
    p->get_Value(&b.dblVal);
    g.prop(p, UIA_RangeValueValuePropertyId, a, b);
    VARIANT n;
    p->GetPropertyValue(UIA_NamePropertyId, &n);
    g.prop(p, UIA_NamePropertyId, a, n);
    VariantClear(&n);
    p->Release();
}

void uia_state_changed(HWND, UiaHost*, int id) {
    if (!listening() || !g_host) return;
    Provider* p = new Provider(id);
    const Widget* w = p->get();
    if (w && w->kind == Kind::Check) {
        VARIANT a, b;
        VariantInit(&a);
        b.vt = VT_I4;
        b.lVal = w->checked ? ToggleState_On : ToggleState_Off;
        g.prop(p, UIA_ToggleToggleStatePropertyId, a, b);
    } else if (w && w->checked) {
        g.event(p, UIA_SelectionItem_ElementSelectedEventId);
    }
    p->Release();
}

void uia_structure_changed(HWND, UiaHost*) {
    if (!listening() || !g_host || !g.structure) return;
    Provider* p = new Provider(0);
    g.structure(p, StructureChangeType_ChildrenInvalidated, nullptr, 0);
    p->Release();
}

void uia_announce(HWND, UiaHost*, const std::wstring& s) {
    if (!listening() || !g_host || !g.notify || s.empty()) return;
    Provider* p = new Provider(0);
    const BSTR t = text(s), act = SysAllocString(L"LightCut");
    g.notify(p, 2 /* ActionCompleted */, 3 /* MostRecent */, t, act);
    SysFreeString(t);
    SysFreeString(act);
    p->Release();
}

}  // namespace lc
