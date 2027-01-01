#include "narration.h"

#include <uiautomationclient.h>
#include <uiautomationcore.h>
#include <uiautomationcoreapi.h>

#include <algorithm>
#include <map>
#include <utility>

namespace {

struct Api {
    decltype(&UiaReturnRawElementProvider) answer;
    decltype(&UiaHostProviderFromHwnd) host;
    decltype(&UiaRaiseAutomationEvent) event;
    decltype(&UiaRaiseAutomationPropertyChangedEvent) property;
    decltype(&UiaRaiseStructureChangedEvent) structure;
    decltype(&UiaClientsAreListening) listening;
    bool ok = false;
};
bool g_asked;

const Api& Uia() {
    static const Api api = [] {
        Api a{};
        const HMODULE dll = LoadLibraryExW(L"uiautomationcore.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!dll) return a;
        auto get = [&](auto& f, const char* name) { return (f = (std::decay_t<decltype(f)>)(void*)GetProcAddress(dll, name)) != nullptr; };
        a.ok = get(a.answer, "UiaReturnRawElementProvider") && get(a.host, "UiaHostProviderFromHwnd") && get(a.event, "UiaRaiseAutomationEvent") &&
               get(a.property, "UiaRaiseAutomationPropertyChangedEvent") && get(a.structure, "UiaRaiseStructureChangedEvent") &&
               get(a.listening, "UiaClientsAreListening");
        return a;
    }();
    return api;
}

VARIANT Value(const std::wstring& s) {
    VARIANT v{};
    v.vt = VT_BSTR, v.bstrVal = SysAllocString(s.c_str());
    return v;
}
VARIANT Value(int n) {
    VARIANT v{};
    v.vt = VT_I4, v.lVal = n;
    return v;
}
VARIANT Value(bool on) {
    VARIANT v{};
    v.vt = VT_BOOL, v.boolVal = on ? VARIANT_TRUE : VARIANT_FALSE;
    return v;
}
VARIANT Value(double n) {
    VARIANT v{};
    v.vt = VT_R8, v.dblVal = n;
    return v;
}

// A number for each id, always the same.
int Number(const std::wstring& id) {
    static std::map<std::wstring, int> numbers;
    return numbers.try_emplace(id, (int)numbers.size() + 1).first->second;
}

// The window (empty id) or something inside it. It keeps nothing: everything is looked up when asked.
class Provider : public IRawElementProviderSimple, public IRawElementProviderFragment, public IRawElementProviderFragmentRoot, public IInvokeProvider,
                 public IToggleProvider, public ISelectionItemProvider, public IRangeValueProvider, public IScrollItemProvider {
public:
    Provider(HWND h, const narration::Source& s, std::wstring id = {}) : wnd_(h), source_(s), id_(std::move(id)) {}
    virtual ~Provider() = default;

    ULONG STDMETHODCALLTYPE AddRef() override { return InterlockedIncrement(&refs_); }
    ULONG STDMETHODCALLTYPE Release() override {
        const LONG left = InterlockedDecrement(&refs_);
        if (!left) delete this;
        return left;
    }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void** out) override {
        *out = nullptr;
        if (id == __uuidof(IUnknown) || id == __uuidof(IRawElementProviderSimple)) *out = static_cast<IRawElementProviderSimple*>(this);
        else if (id == __uuidof(IRawElementProviderFragment) && source_.all) *out = static_cast<IRawElementProviderFragment*>(this);
        else if (id == __uuidof(IRawElementProviderFragmentRoot) && source_.all && root()) *out = static_cast<IRawElementProviderFragmentRoot*>(this);
        else if (id == __uuidof(IInvokeProvider)) *out = static_cast<IInvokeProvider*>(this);
        else if (id == __uuidof(IToggleProvider)) *out = static_cast<IToggleProvider*>(this);
        else if (id == __uuidof(ISelectionItemProvider)) *out = static_cast<ISelectionItemProvider*>(this);
        else if (id == __uuidof(IRangeValueProvider)) *out = static_cast<IRangeValueProvider*>(this);
        else if (id == __uuidof(IScrollItemProvider)) *out = static_cast<IScrollItemProvider*>(this);
        else return E_NOINTERFACE;
        AddRef();
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE get_ProviderOptions(ProviderOptions* out) override {
        *out = (ProviderOptions)(ProviderOptions_ServerSideProvider | ProviderOptions_UseComThreading);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE get_HostRawElementProvider(IRawElementProviderSimple** out) override {
        *out = nullptr;
        return root() ? Uia().host(wnd_, out) : S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetPatternProvider(PATTERNID pattern, IUnknown** out) override {
        using narration::Role;
        *out = nullptr;
        bool has = false;
        if (root()) {
            has = pattern == UIA_InvokePatternId && source_.press;
        } else {
            const narration::Element* e = find();
            if (!e) return UIA_E_ELEMENTNOTAVAILABLE;
            has = (pattern == UIA_InvokePatternId && e->role == Role::Button) || (pattern == UIA_TogglePatternId && e->role == Role::Toggle) ||
                  (pattern == UIA_SelectionItemPatternId && e->role == Role::Option) || (pattern == UIA_RangeValuePatternId && e->role == Role::Slider) ||
                  (pattern == UIA_ScrollItemPatternId && e->hit >= 0);
        }
        if (!has) return S_OK;
        *out = pattern == UIA_InvokePatternId ? (IUnknown*)static_cast<IInvokeProvider*>(this) : pattern == UIA_TogglePatternId ? (IUnknown*)static_cast<IToggleProvider*>(this)
               : pattern == UIA_SelectionItemPatternId ? (IUnknown*)static_cast<ISelectionItemProvider*>(this)
               : pattern == UIA_RangeValuePatternId ? (IUnknown*)static_cast<IRangeValueProvider*>(this) : (IUnknown*)static_cast<IScrollItemProvider*>(this);
        AddRef();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetPropertyValue(PROPERTYID property, VARIANT* out) override {
        using narration::Role;
        *out = VARIANT{};
        if (root()) {
            if (property == UIA_NamePropertyId) *out = Value(source_.name(wnd_));
            else if (property == UIA_ControlTypePropertyId) *out = Value((int)(source_.press ? UIA_ButtonControlTypeId : UIA_WindowControlTypeId));
            return S_OK;
        }
        const narration::Element* e = find();
        if (!e) return UIA_E_ELEMENTNOTAVAILABLE;
        const bool control = e->hit >= 0;
        switch (property) {
            case UIA_NamePropertyId: *out = Value(e->name); break;
            case UIA_HelpTextPropertyId: if (!e->help.empty()) *out = Value(e->help); break;
            case UIA_AutomationIdPropertyId: *out = Value(e->id); break;
            case UIA_ControlTypePropertyId:
                *out = Value((int)(e->role == Role::Button ? UIA_ButtonControlTypeId : e->role == Role::Toggle ? UIA_ButtonControlTypeId : e->role == Role::Option ? UIA_RadioButtonControlTypeId
                                   : e->role == Role::Slider ? UIA_SliderControlTypeId : UIA_TextControlTypeId));
                break;
            case UIA_IsEnabledPropertyId: *out = Value(control || e->role == Role::Text); break;
            case UIA_IsKeyboardFocusablePropertyId: *out = Value(control); break;
            case UIA_HasKeyboardFocusPropertyId: *out = Value(control && source_.focused() == id_); break;
            case UIA_IsOffscreenPropertyId: *out = Value((bool)IsRectEmpty(&e->rect)); break;
            case UIA_IsControlElementPropertyId: case UIA_IsContentElementPropertyId: *out = Value(true); break;
        }
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE Navigate(NavigateDirection to, IRawElementProviderFragment** out) override {
        *out = nullptr;
        const auto& all = source_.all();
        const int count = (int)all.size();
        int at = -1;
        if (root()) {
            at = to == NavigateDirection_FirstChild ? 0 : to == NavigateDirection_LastChild ? count - 1 : -1;
        } else {
            if (to == NavigateDirection_Parent) return give(L"", out);
            for (int n = 0; n < count; n++)
                if (all[n].id == id_) at = to == NavigateDirection_NextSibling ? n + 1 : to == NavigateDirection_PreviousSibling ? n - 1 : -1;
        }
        return at >= 0 && at < count ? give(all[at].id, out) : S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetRuntimeId(SAFEARRAY** out) override {
        *out = nullptr;
        if (root()) return S_OK;  // the window gives its own
        int parts[] = { UiaAppendRuntimeId, Number(id_) };
        SAFEARRAY* array = SafeArrayCreateVector(VT_I4, 0, 2);
        if (!array) return E_OUTOFMEMORY;
        for (LONG n = 0; n < 2; n++) SafeArrayPutElement(array, &n, &parts[n]);
        *out = array;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE get_BoundingRectangle(UiaRect* out) override {
        *out = {};
        if (root()) return S_OK;
        const narration::Element* e = find();
        if (!e) return UIA_E_ELEMENTNOTAVAILABLE;
        RECT r = e->rect;
        if (IsRectEmpty(&r)) return S_OK;
        MapWindowPoints(wnd_, nullptr, (POINT*)&r, 2);
        *out = { (double)r.left, (double)r.top, (double)(r.right - r.left), (double)(r.bottom - r.top) };
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetEmbeddedFragmentRoots(SAFEARRAY** out) override { return *out = nullptr, S_OK; }
    HRESULT STDMETHODCALLTYPE SetFocus() override { return on([&](const narration::Element&) { source_.focus(id_); }); }
    HRESULT STDMETHODCALLTYPE get_FragmentRoot(IRawElementProviderFragmentRoot** out) override {
        *out = new Provider(wnd_, source_);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE ElementProviderFromPoint(double x, double y, IRawElementProviderFragment** out) override {
        *out = nullptr;
        POINT p{ (LONG)x, (LONG)y };
        ScreenToClient(wnd_, &p);
        const auto& all = source_.all();
        const auto at = std::find_if(all.begin(), all.end(), [&](const narration::Element& e) { return PtInRect(&e.rect, p); });
        return give(at == all.end() ? L"" : at->id, out);
    }
    HRESULT STDMETHODCALLTYPE GetFocus(IRawElementProviderFragment** out) override {
        *out = nullptr;
        const std::wstring id = source_.focused();
        return id.empty() ? S_OK : give(id, out);
    }

    HRESULT STDMETHODCALLTYPE Invoke() override {
        if (!root()) return act();
        source_.press(wnd_);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE Toggle() override { return act(); }
    HRESULT STDMETHODCALLTYPE get_ToggleState(ToggleState* out) override { return on([&](const narration::Element& e) { *out = e.on ? ToggleState_On : ToggleState_Off; }); }
    HRESULT STDMETHODCALLTYPE Select() override { return act(); }
    HRESULT STDMETHODCALLTYPE AddToSelection() override { return act(); }
    HRESULT STDMETHODCALLTYPE RemoveFromSelection() override { return UIA_E_INVALIDOPERATION; }
    HRESULT STDMETHODCALLTYPE get_IsSelected(WINBOOL* out) override { return on([&](const narration::Element& e) { *out = e.on; }); }
    HRESULT STDMETHODCALLTYPE get_SelectionContainer(IRawElementProviderSimple** out) override { return *out = nullptr, S_OK; }
    HRESULT STDMETHODCALLTYPE SetValue(double value) override {
        const narration::Element* e = find();
        if (!e) return UIA_E_ELEMENTNOTAVAILABLE;
        if (e->hit < 0) return UIA_E_ELEMENTNOTENABLED;
        if (value < e->low || value > e->high) return E_INVALIDARG;
        source_.set(id_, (int)value);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE get_Value(double* out) override { return on([&](const narration::Element& e) { *out = e.value; }); }
    HRESULT STDMETHODCALLTYPE get_IsReadOnly(WINBOOL* out) override { return on([&](const narration::Element& e) { *out = e.hit < 0; }); }
    HRESULT STDMETHODCALLTYPE get_Maximum(double* out) override { return on([&](const narration::Element& e) { *out = e.high; }); }
    HRESULT STDMETHODCALLTYPE get_Minimum(double* out) override { return on([&](const narration::Element& e) { *out = e.low; }); }
    HRESULT STDMETHODCALLTYPE get_LargeChange(double* out) override { return on([&](const narration::Element& e) { *out = e.step; }); }
    HRESULT STDMETHODCALLTYPE get_SmallChange(double* out) override { return on([&](const narration::Element& e) { *out = e.step; }); }
    HRESULT STDMETHODCALLTYPE ScrollIntoView() override { return on([&](const narration::Element&) { source_.reveal(id_); }); }

private:
    bool root() const { return id_.empty(); }
    const narration::Element* find() const {
        if (!source_.all) return nullptr;
        for (const auto& e : source_.all())
            if (e.id == id_) return &e;
        return nullptr;
    }
    template <class F> HRESULT on(F f) {
        const narration::Element* e = find();
        if (!e) return UIA_E_ELEMENTNOTAVAILABLE;
        f(*e);
        return S_OK;
    }
    HRESULT act() {
        const narration::Element* e = find();
        if (!e) return UIA_E_ELEMENTNOTAVAILABLE;
        if (e->hit < 0) return UIA_E_ELEMENTNOTENABLED;
        source_.act(id_);
        return S_OK;
    }
    HRESULT give(const std::wstring& id, IRawElementProviderFragment** out) {
        *out = new Provider(wnd_, source_, id);
        return S_OK;
    }

    LONG refs_ = 1;
    HWND wnd_;
    const narration::Source& source_;
    std::wstring id_;
};

}  // namespace

namespace narration {

LRESULT Answer(HWND h, WPARAM wp, LPARAM lp, const Source& source) {
    if ((LONG)lp != UiaRootObjectId || !Uia().ok) return DefWindowProcW(h, WM_GETOBJECT, wp, lp);
    g_asked = true;
    Provider* const root = new Provider(h, source);
    const LRESULT answer = Uia().answer(h, wp, lp, root);
    root->Release();
    return answer;
}

void Gone(HWND h) {
    if (g_asked) Uia().answer(h, 0, 0, nullptr);
}

bool Asked() { return g_asked && Uia().listening(); }

bool Reader() {
    BOOL on = FALSE;
    SystemParametersInfoW(SPI_GETSCREENREADER, 0, &on, 0);
    return on;
}

void Changed(HWND h, const Source& source, int page) {
    static int shown = -1;
    static std::wstring focus;
    static std::vector<Element> told;
    if (!Asked()) {
        shown = -1, focus.clear(), told.clear();
        return;
    }
    const std::vector<Element> now = source.all();  // copies: while telling, others may ask and make it redraw
    const std::vector<Element> before = std::exchange(told, now);
    const std::wstring at = source.focused(), was = std::exchange(focus, at);
    const bool other = std::exchange(shown, page) != page;
    auto raise = [&](const std::wstring& id, auto tell) {
        Provider* const p = new Provider(h, source, id);
        tell(p);
        p->Release();
    };
    auto property = [&](const std::wstring& id, PROPERTYID which, VARIANT from, VARIANT to) {
        raise(id, [&](Provider* p) { Uia().property(p, which, from, to); });
        VariantClear(&from), VariantClear(&to);
    };
    if (other || before.size() != now.size()) raise(L"", [](Provider* p) { Uia().structure(p, StructureChangeType_ChildrenInvalidated, nullptr, 0); });
    if (!other)
        for (const auto& e : now) {
            const auto old = std::find_if(before.begin(), before.end(), [&](const Element& o) { return o.id == e.id; });
            if (old == before.end()) continue;
            if (old->name != e.name) property(e.id, UIA_NamePropertyId, Value(old->name), Value(e.name));
            if (e.role == Role::Toggle && old->on != e.on) property(e.id, UIA_ToggleToggleStatePropertyId, Value((int)old->on), Value((int)e.on));
            if (e.role == Role::Slider && old->value != e.value) property(e.id, UIA_RangeValueValuePropertyId, Value((double)old->value), Value((double)e.value));
            if (e.role == Role::Option && !old->on && e.on) raise(e.id, [](Provider* p) { Uia().event(p, UIA_SelectionItem_ElementSelectedEventId); });
        }
    if ((other || at != was) && !at.empty()) raise(at, [](Provider* p) { Uia().event(p, UIA_AutomationFocusChangedEventId); });
}

}  // namespace narration
