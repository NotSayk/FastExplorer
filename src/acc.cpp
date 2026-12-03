// Accessibilité des contrôles maison : voir acc.h.

#include "acc.h"

#include <ole2.h>
#include <oleacc.h>

#pragma comment(lib, "oleacc.lib")

namespace {

// Enfant visé par un VARIANT : CHILDID_SELF (0), 1..n, ou -1 si invalide.
long ChildOf(const VARIANT& v, long count) {
    if (v.vt != VT_I4) return -1;
    if (v.lVal == CHILDID_SELF) return 0;
    return v.lVal >= 1 && v.lVal <= count ? v.lVal : -1;
}

BSTR Bstr(const std::wstring& s) { return s.empty() ? nullptr : SysAllocStringLen(s.data(), (UINT)s.size()); }

class AccObject final : public IAccessible {
public:
    AccObject(HWND wnd, AccLookup lookup, IAccessible* std) : wnd_(wnd), lookup_(lookup), std_(std) {}

    // ── IUnknown ──
    STDMETHODIMP QueryInterface(REFIID iid, void** out) override {
        if (!out) return E_POINTER;
        if (iid == IID_IUnknown || iid == IID_IDispatch || iid == IID_IAccessible) {
            *out = static_cast<IAccessible*>(this);
            AddRef();
            return S_OK;
        }
        *out = nullptr;
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return (ULONG)InterlockedIncrement(&refs_); }
    STDMETHODIMP_(ULONG) Release() override {
        const LONG n = InterlockedDecrement(&refs_);
        if (!n) delete this;
        return (ULONG)n;
    }

    // ── IDispatch : non pris en charge (les clients passent par IAccessible) ──
    STDMETHODIMP GetTypeInfoCount(UINT* n) override {
        if (n) *n = 0;
        return S_OK;
    }
    STDMETHODIMP GetTypeInfo(UINT, LCID, ITypeInfo**) override { return E_NOTIMPL; }
    STDMETHODIMP GetIDsOfNames(REFIID, LPOLESTR*, UINT, LCID, DISPID*) override { return E_NOTIMPL; }
    STDMETHODIMP Invoke(DISPID, REFIID, LCID, WORD, DISPPARAMS*, VARIANT*, EXCEPINFO*, UINT*) override {
        return E_NOTIMPL;
    }

    // ── IAccessible ──
    STDMETHODIMP get_accParent(IDispatch** out) override { return std_->get_accParent(out); }

    STDMETHODIMP get_accChildCount(long* out) override {
        AccSource* s = Src();
        if (!out) return E_POINTER;
        if (!s) return RPC_E_DISCONNECTED;
        *out = s->Count();
        return S_OK;
    }

    STDMETHODIMP get_accChild(VARIANT child, IDispatch** out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        AccSource* s = Src();
        if (!s) return RPC_E_DISCONNECTED;
        return ChildOf(child, s->Count()) > 0 ? S_FALSE : E_INVALIDARG;  // éléments simples
    }

    STDMETHODIMP get_accName(VARIANT child, BSTR* out) override {
        return Text(child, out, [](const AccSource& s, long i, std::wstring& t) {
            if (i == 0) {
                t = s.Name();
                return !t.empty();
            }
            AccElement e;
            if (!s.Element(i - 1, e)) return false;
            t = e.name;
            return true;
        }, true);
    }

    STDMETHODIMP get_accValue(VARIANT, BSTR* out) override {
        if (out) *out = nullptr;
        return DISP_E_MEMBERNOTFOUND;
    }
    STDMETHODIMP get_accDescription(VARIANT, BSTR* out) override {
        if (out) *out = nullptr;
        return DISP_E_MEMBERNOTFOUND;
    }
    STDMETHODIMP get_accHelp(VARIANT, BSTR* out) override {
        if (out) *out = nullptr;
        return DISP_E_MEMBERNOTFOUND;
    }
    STDMETHODIMP get_accHelpTopic(BSTR* file, VARIANT, long* topic) override {
        if (file) *file = nullptr;
        if (topic) *topic = 0;
        return DISP_E_MEMBERNOTFOUND;
    }

    STDMETHODIMP get_accRole(VARIANT child, VARIANT* out) override {
        if (!out) return E_POINTER;
        VariantInit(out);
        AccSource* s = Src();
        if (!s) return RPC_E_DISCONNECTED;
        const long i = ChildOf(child, s->Count());
        if (i < 0) return E_INVALIDARG;
        AccElement e;
        if (i > 0 && !s->Element(i - 1, e)) return E_INVALIDARG;
        out->vt = VT_I4;
        out->lVal = i == 0 ? s->Role() : e.role;
        return S_OK;
    }

    STDMETHODIMP get_accState(VARIANT child, VARIANT* out) override {
        if (!out) return E_POINTER;
        VariantInit(out);
        AccSource* s = Src();
        if (!s) return RPC_E_DISCONNECTED;
        const long i = ChildOf(child, s->Count());
        if (i < 0) return E_INVALIDARG;
        if (i == 0) return std_->get_accState(child, out);  // visible, focus… : ceux de la fenêtre
        AccElement e;
        if (!s->Element(i - 1, e)) return E_INVALIDARG;
        out->vt = VT_I4;
        out->lVal = e.state;
        return S_OK;
    }

    STDMETHODIMP get_accKeyboardShortcut(VARIANT child, BSTR* out) override {
        return Text(child, out, [](const AccSource& s, long i, std::wstring& t) {
            AccElement e;
            if (i == 0 || !s.Element(i - 1, e)) return false;
            t = e.shortcut;
            return !t.empty();
        }, false);
    }

    STDMETHODIMP get_accDefaultAction(VARIANT child, BSTR* out) override {
        return Text(child, out, [](const AccSource& s, long i, std::wstring& t) {
            AccElement e;
            if (i == 0 || !s.Element(i - 1, e)) return false;
            t = e.action;
            return !t.empty();
        }, false);
    }

    STDMETHODIMP get_accFocus(VARIANT* out) override {
        if (!out) return E_POINTER;
        VariantInit(out);
        AccSource* s = Src();
        if (!s) return RPC_E_DISCONNECTED;
        const long f = s->Focused();
        if (f >= 0 && f < s->Count()) {
            out->vt = VT_I4;
            out->lVal = f + 1;
            return S_OK;
        }
        return std_->get_accFocus(out);
    }

    STDMETHODIMP get_accSelection(VARIANT* out) override {
        if (!out) return E_POINTER;
        VariantInit(out);
        AccSource* s = Src();
        if (!s) return RPC_E_DISCONNECTED;
        const long sel = s->Selected();
        if (sel < 0 || sel >= s->Count()) return S_FALSE;
        out->vt = VT_I4;
        out->lVal = sel + 1;
        return S_OK;
    }

    STDMETHODIMP accSelect(long flags, VARIANT child) override {
        AccSource* s = Src();
        if (!s) return RPC_E_DISCONNECTED;
        const long i = ChildOf(child, s->Count());
        if (i < 0) return E_INVALIDARG;
        if (i == 0 || !(flags & (SELFLAG_TAKESELECTION | SELFLAG_TAKEFOCUS))) return DISP_E_MEMBERNOTFOUND;
        return s->Select(i - 1) ? S_OK : DISP_E_MEMBERNOTFOUND;
    }

    STDMETHODIMP accLocation(long* x, long* y, long* w, long* h, VARIANT child) override {
        if (!x || !y || !w || !h) return E_POINTER;
        *x = *y = *w = *h = 0;
        AccSource* s = Src();
        if (!s) return RPC_E_DISCONNECTED;
        const long i = ChildOf(child, s->Count());
        if (i < 0) return E_INVALIDARG;
        if (i == 0) return std_->accLocation(x, y, w, h, child);
        AccElement e;
        if (!s->Element(i - 1, e)) return E_INVALIDARG;
        *x = e.screen.left;
        *y = e.screen.top;
        *w = e.screen.right - e.screen.left;
        *h = e.screen.bottom - e.screen.top;
        return S_OK;
    }

    STDMETHODIMP accNavigate(long dir, VARIANT start, VARIANT* out) override {
        if (!out) return E_POINTER;
        VariantInit(out);
        AccSource* s = Src();
        if (!s) return RPC_E_DISCONNECTED;
        const long n = s->Count();
        const long i = ChildOf(start, n);
        if (i < 0) return E_INVALIDARG;
        long to = 0;
        switch (dir) {
            case NAVDIR_FIRSTCHILD: to = i == 0 && n > 0 ? 1 : 0; break;
            case NAVDIR_LASTCHILD: to = i == 0 && n > 0 ? n : 0; break;
            case NAVDIR_NEXT: case NAVDIR_DOWN: case NAVDIR_RIGHT:
                if (i == 0) return std_->accNavigate(dir, start, out);
                to = i < n ? i + 1 : 0;
                break;
            case NAVDIR_PREVIOUS: case NAVDIR_UP: case NAVDIR_LEFT:
                if (i == 0) return std_->accNavigate(dir, start, out);
                to = i > 1 ? i - 1 : 0;
                break;
            default: return E_INVALIDARG;
        }
        if (!to) return S_FALSE;
        out->vt = VT_I4;
        out->lVal = to;
        return S_OK;
    }

    STDMETHODIMP accHitTest(long x, long y, VARIANT* out) override {
        if (!out) return E_POINTER;
        VariantInit(out);
        AccSource* s = Src();
        if (!s) return RPC_E_DISCONNECTED;
        const POINT p{x, y};
        RECT wr;
        if (!GetWindowRect(wnd_, &wr) || !PtInRect(&wr, p)) return S_FALSE;
        for (long i = 0, n = s->Count(); i < n; ++i) {
            AccElement e;
            if (s->Element(i, e) && PtInRect(&e.screen, p)) {
                out->vt = VT_I4;
                out->lVal = i + 1;
                return S_OK;
            }
        }
        out->vt = VT_I4;
        out->lVal = CHILDID_SELF;
        return S_OK;
    }

    STDMETHODIMP accDoDefaultAction(VARIANT child) override {
        AccSource* s = Src();
        if (!s) return RPC_E_DISCONNECTED;
        const long i = ChildOf(child, s->Count());
        if (i <= 0) return i < 0 ? E_INVALIDARG : DISP_E_MEMBERNOTFOUND;
        return s->DoDefault(i - 1) ? S_OK : DISP_E_MEMBERNOTFOUND;
    }

    STDMETHODIMP put_accName(VARIANT, BSTR) override { return E_NOTIMPL; }
    STDMETHODIMP put_accValue(VARIANT, BSTR) override { return E_NOTIMPL; }

private:
    ~AccObject() { std_->Release(); }

    AccSource* Src() const { return IsWindow(wnd_) ? lookup_(wnd_) : nullptr; }

    // Texte d'un élément (ou du conteneur) ; `selfStd` : repli sur l'objet standard pour le conteneur.
    template <class F>
    HRESULT Text(VARIANT child, BSTR* out, F get, bool selfStd) {
        if (!out) return E_POINTER;
        *out = nullptr;
        AccSource* s = Src();
        if (!s) return RPC_E_DISCONNECTED;
        const long i = ChildOf(child, s->Count());
        if (i < 0) return E_INVALIDARG;
        std::wstring t;
        if (get(*s, i, t)) {
            *out = Bstr(t);
            return S_OK;
        }
        if (i == 0 && selfStd) return std_->get_accName(child, out);
        return i == 0 ? DISP_E_MEMBERNOTFOUND : S_FALSE;
    }

    LONG refs_ = 1;
    HWND wnd_;
    AccLookup lookup_;
    IAccessible* std_;  // objet standard de la fenêtre : parent, état, position du conteneur
};

}  // namespace

LRESULT Acc_OnGetObject(HWND wnd, WPARAM wp, LPARAM lp, AccLookup lookup) {
    if ((LONG)lp != OBJID_CLIENT || !lookup || !lookup(wnd)) return 0;
    IAccessible* std = nullptr;
    if (FAILED(CreateStdAccessibleObject(wnd, OBJID_CLIENT, IID_IAccessible, (void**)&std)) || !std) return 0;
    auto* obj = new AccObject(wnd, lookup, std);
    const LRESULT r = LresultFromObject(IID_IAccessible, wp, static_cast<IAccessible*>(obj));
    obj->Release();  // LresultFromObject garde sa propre référence
    return r;
}

void Acc_Notify(DWORD event, HWND wnd, long i) {
    if (wnd) NotifyWinEvent(event, wnd, OBJID_CLIENT, i < 0 ? CHILDID_SELF : i + 1);
}
