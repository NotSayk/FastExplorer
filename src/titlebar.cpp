// Barre d'onglets dessinée et translucidité : voir titlebar.h.

#include "titlebar.h"

#include "acc.h"
#include "glyphs.h"
#include "theme.h"

#include <oleacc.h>
#include <windowsx.h>

#include <algorithm>
#include <string>
#include <vector>

namespace {

enum class Kind { None, Tab, Close, Plus, Overflow };

// Action par défaut demandée par un client d'accessibilité (wp = élément) : postée, exécutée ici.
constexpr UINT kMsgAccDo = WM_USER + 0x50;

struct Part {
    Kind kind = Kind::None;
    int item = -1;
    bool operator==(const Part&) const = default;
};

struct Strip {
    HWND wnd = nullptr;
    HFONT font = nullptr;  // WM_SETFONT (inutilisée : police du thème)
    std::vector<std::wstring> items;
    int cur = -1;
    int dropHi = -1;   // onglet survolé pendant un glisser-déposer
    int first = 0;     // premier onglet visible (débordement)
    Part hot, pressed;
    bool tracking = false;
    // Disposition (recalculée à chaque changement)
    int tabW = 0, shown = 0;
    RECT plus{}, overflow{};
    bool hasOverflow = false;
    // Tampon de dessin (recréé si la taille change)
    HDC mem = nullptr;
    HBITMAP bmp = nullptr;
    HGDIOBJ oldBmp = nullptr;
    void* bits = nullptr;
    int bw = 0, bh = 0;
};

Strip g;

UINT Dpi() { return g.wnd ? GetDpiForWindow(g.wnd) : 96; }
int Px(int v) { return MulDiv(v, (int)Dpi(), 96); }

// Place les onglets : largeur 200 px, réduite jusqu'à 110 px ; au-delà, défilement
// pour garder l'onglet actif visible et bouton « ⌄ » listant tous les onglets.
void LayoutStrip() {
    RECT rc;
    GetClientRect(g.wnd, &rc);
    const int n = (int)g.items.size();
    const int btn = Px(30);
    const int avail = std::max(0, (int)rc.right - btn - Px(4));
    const int maxW = Px(200), minW = Px(110);
    g.hasOverflow = false;
    g.first = std::clamp(g.first, 0, std::max(0, n - 1));
    if (n == 0) {
        g.tabW = maxW;
        g.shown = 0;
    } else if (n * minW <= avail) {
        g.tabW = std::clamp(avail / n, minW, maxW);
        g.shown = n;
        g.first = 0;
    } else {
        g.hasOverflow = true;
        const int room = std::max(0, avail - btn);
        g.tabW = minW;
        g.shown = std::max(1, room / minW);
        if (g.cur >= 0) {
            if (g.cur < g.first) g.first = g.cur;
            if (g.cur >= g.first + g.shown) g.first = g.cur - g.shown + 1;
        }
        g.first = std::clamp(g.first, 0, std::max(0, n - g.shown));
    }
    const int x = g.shown * g.tabW + Px(4);
    const int cy = rc.bottom / 2 + Px(1);
    g.plus = {x, cy - Px(13), x + Px(26), cy + Px(13)};
    if (g.hasOverflow) g.overflow = {g.plus.right + Px(2), g.plus.top, g.plus.right + Px(28), g.plus.bottom};
    else g.overflow = {};
}

RECT TabRect(int i) {
    RECT rc;
    GetClientRect(g.wnd, &rc);
    const int k = i - g.first;
    return {k * g.tabW, 0, (k + 1) * g.tabW, rc.bottom};
}

RECT CloseRect(int i) {
    const RECT t = TabRect(i);
    const int s = Px(18), cy = (t.top + t.bottom) / 2 + Px(1);
    return {t.right - Px(8) - s, cy - s / 2, t.right - Px(8), cy - s / 2 + s};
}

bool Visible(int i) { return i >= g.first && i < g.first + g.shown && i < (int)g.items.size(); }

Part HitAt(POINT pt) {
    if (PtInRect(&g.plus, pt)) return {Kind::Plus, -1};
    if (g.hasOverflow && PtInRect(&g.overflow, pt)) return {Kind::Overflow, -1};
    for (int i = g.first; Visible(i); ++i) {
        const RECT t = TabRect(i);
        if (!PtInRect(&t, pt)) continue;
        const RECT c = CloseRect(i);
        if (PtInRect(&c, pt) && (i == g.cur || g.hot.item == i)) return {Kind::Close, i};
        return {Kind::Tab, i};
    }
    return {};
}

void Notify(UINT code, int item = -1, POINT pt = {}) {
    NMTABSTRIP n{};
    n.hdr.hwndFrom = g.wnd;
    n.hdr.idFrom = (UINT_PTR)GetDlgCtrlID(g.wnd);
    n.hdr.code = code;
    n.item = item;
    n.pt = pt;
    SendMessageW(GetParent(g.wnd), WM_NOTIFY, n.hdr.idFrom, (LPARAM)&n);
}

void Invalidate() {
    if (g.wnd) InvalidateRect(g.wnd, nullptr, FALSE);
}

void EnsureBuffer(HDC target, int w, int h) {
    if (g.mem && g.bw == w && g.bh == h) return;
    if (g.mem) {
        SelectObject(g.mem, g.oldBmp);
        DeleteObject(g.bmp);
        DeleteDC(g.mem);
    }
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof bi.bmiHeader;
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;  // haut en bas
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    g.mem = CreateCompatibleDC(target);
    g.bmp = CreateDIBSection(target, &bi, DIB_RGB_COLORS, &g.bits, nullptr, 0);
    g.oldBmp = SelectObject(g.mem, g.bmp);
    g.bw = w;
    g.bh = h;
}

void PaintStrip(HDC target) {
    RECT rc;
    GetClientRect(g.wnd, &rc);
    const int w = std::max(1, (int)rc.right), h = std::max(1, (int)rc.bottom);
    EnsureBuffer(target, w, h);
    HDC dc = g.mem;
    const ThemeColors& t = Theme();
    const UINT dpi = Dpi();
    const COLORREF hoverBg = Theme_Blend(t.textHi, t.titlebar, 14);
    Theme_Fill(dc, rc, t.titlebar);
    // Filet du bas : interrompu sous l'onglet actif, qui se fond dans la barre de navigation.
    RECT line{0, h - 1, w, h};
    Theme_Fill(dc, line, t.border);
    HFONT font = Theme_Font(ThemeFont::Ui, dpi);
    const int r7 = Px(ThemeMetrics::kRadiusTile);
    for (int i = g.first; Visible(i); ++i) {
        RECT tr = TabRect(i);
        const bool active = i == g.cur;
        const bool hover = g.hot.item == i || g.dropHi == i;
        RECT body{tr.left + Px(2), tr.top + Px(6), tr.right - Px(2), tr.bottom};
        if (active) {
            // Coins supérieurs arrondis : on dessine plus bas et on coupe.
            const int saved = SaveDC(dc);
            IntersectClipRect(dc, body.left, body.top, body.right, body.bottom);
            RECT ext = body;
            ext.bottom += r7 + Px(2);
            Theme_FillRound(dc, ext, r7, t.window, t.border);
            RestoreDC(dc, saved);
            RECT under{body.left + 1, h - 1, body.right - 1, h};
            Theme_Fill(dc, under, t.window);
            RECT accent{body.left + Px(5), body.top, body.right - Px(5), body.top + Px(2)};
            Theme_FillRound(dc, accent, Px(1), t.accentHi);
        } else if (hover) {
            RECT hv{body.left, body.top, body.right, body.bottom - Px(4)};
            Theme_FillRound(dc, hv, Px(6), g.dropHi == i ? Theme_Blend(t.accent, t.titlebar, 70) : hoverBg);
        }
        // Séparateur fin entre deux onglets inactifs non survolés.
        const int next = i + 1;
        const bool sepOk = !active && !hover && next < g.first + g.shown && next < (int)g.items.size() &&
                           next != g.cur && g.hot.item != next && g.dropHi != next;
        if (sepOk) {
            RECT sep{tr.right - 1, body.top + Px(8), tr.right, body.bottom - Px(10)};
            Theme_Fill(dc, sep, t.border);
        }
        const int cy = (body.top + body.bottom) / 2;
        RECT icon{body.left + Px(10), cy - Px(7), body.left + Px(24), cy + Px(7)};
        Glyph_Draw(dc, Glyph::Folder, icon, active ? t.accentHi : t.textDim, Px(14));
        const bool showClose = active || hover;
        RECT text{icon.right + Px(8), body.top, (showClose ? CloseRect(i).left : body.right) - Px(6), body.bottom};
        Theme_Text(dc, g.items[i].c_str(), (int)g.items[i].size(), text, active ? t.textHi : (hover ? t.text : t.textDim),
                   font, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        if (showClose) {
            const RECT c = CloseRect(i);
            const bool ch = g.hot == Part{Kind::Close, i};
            if (ch) Theme_FillRound(dc, c, Px(4), g.pressed == g.hot ? t.borderStrong : t.hoverStrong);
            Glyph_Draw(dc, Glyph::Close, c, ch ? t.textHi : t.textDim, Px(10));
        }
    }
    auto button = [&](const RECT& r, Kind k, Glyph gl) {
        const bool on = g.hot.kind == k;
        if (on) Theme_FillRound(dc, r, Px(ThemeMetrics::kRadiusRow), g.pressed == g.hot ? t.borderStrong : hoverBg);
        Glyph_Draw(dc, gl, r, on ? t.textHi : t.textDim, Px(12));
    };
    button(g.plus, Kind::Plus, Glyph::Plus);
    if (g.hasOverflow) button(g.overflow, Kind::Overflow, Glyph::ChevronDown);
    if (Chrome_Acrylic()) Chrome_KeyAlpha(g.bits, w, h, t.titlebar, kChromeAcrylicAlpha);
    BitBlt(target, 0, 0, w, h, dc, 0, 0, SRCCOPY);
}

// ── Accessibilité : les onglets, puis « Nouvel onglet » et « Tous les onglets » ──
class StripAcc final : public AccSource {
public:
    long Role() const override { return ROLE_SYSTEM_PAGETABLIST; }
    long Count() const override { return (long)g.items.size() + 1 + (g.hasOverflow ? 1 : 0); }
    long Selected() const override { return g.cur; }
    bool Element(long i, AccElement& e) const override {
        const long n = (long)g.items.size();
        RECT r{};
        if (i < n) {
            e.name = g.items[(size_t)i];
            e.role = ROLE_SYSTEM_PAGETAB;
            e.action = L"Activer";
            e.state = STATE_SYSTEM_SELECTABLE | (i == g.cur ? STATE_SYSTEM_SELECTED : 0) |
                      (g.hot.item == i ? STATE_SYSTEM_HOTTRACKED : 0);
            if (Visible((int)i)) r = TabRect((int)i);
            else e.state |= STATE_SYSTEM_INVISIBLE | STATE_SYSTEM_OFFSCREEN;  // défilé hors de la barre
        } else if (i == n) {
            e.name = L"Nouvel onglet";
            e.shortcut = L"Ctrl+T";
            e.role = ROLE_SYSTEM_PUSHBUTTON;
            e.action = L"Appuyer";
            r = g.plus;
        } else if (i == n + 1 && g.hasOverflow) {
            e.name = L"Tous les onglets";
            e.role = ROLE_SYSTEM_BUTTONMENU;
            e.state = STATE_SYSTEM_HASPOPUP;
            e.action = L"Ouvrir";
            r = g.overflow;
        } else {
            return false;
        }
        if (!IsRectEmpty(&r)) MapWindowPoints(g.wnd, nullptr, (POINT*)&r, 2);
        e.screen = r;
        return true;
    }
    bool DoDefault(long i) override { return PostMessageW(g.wnd, kMsgAccDo, (WPARAM)i, 0) != FALSE; }
    bool Select(long i) override { return i < (long)g.items.size() && DoDefault(i); }  // onglets seulement
};

StripAcc g_acc;
AccSource* StripLookup(HWND w) { return w && w == g.wnd ? &g_acc : nullptr; }

// Change l'onglet actif comme un clic : annonce et TCN_SELCHANGE.
void SelectByUser(int i) {
    if (i == g.cur) return;
    g.cur = i;
    LayoutStrip();
    Invalidate();
    Acc_Notify(EVENT_OBJECT_SELECTION, g.wnd, g.cur);
    Notify(TCN_SELCHANGE);
}

void SetHot(Part p) {
    if (p == g.hot) return;
    g.hot = p;
    Invalidate();
}

LRESULT CALLBACK StripProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_NCHITTEST: {
            POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            ScreenToClient(hwnd, &pt);
            if (GetCapture() == hwnd) return HTCLIENT;
            // Vide et bande du haut (redimensionnement) : barre de titre de la fenêtre principale.
            if (pt.y < Px(6) || HitAt(pt).kind == Kind::None) return HTTRANSPARENT;
            return HTCLIENT;
        }
        case WM_SETFONT: g.font = (HFONT)wp; return 0;
        case WM_GETFONT: return (LRESULT)g.font;
        case WM_SIZE:
            LayoutStrip();
            Invalidate();
            return 0;
        case WM_ERASEBKGND: return 1;
        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC dc = BeginPaint(hwnd, &ps);
            PaintStrip(dc);
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_MOUSEMOVE: {
            if (!g.tracking) {
                TRACKMOUSEEVENT t{sizeof t, TME_LEAVE, hwnd, 0};
                g.tracking = TrackMouseEvent(&t) != FALSE;
            }
            const POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            Part p = HitAt(pt);
            if (p.kind == Kind::Tab && g.hot.item != p.item) {  // le × apparaît au survol : nouveau test
                g.hot = p;
                p = HitAt(pt);
            }
            SetHot(p);
            return 0;
        }
        case WM_MOUSELEAVE:
            g.tracking = false;
            SetHot({});
            return 0;
        case WM_LBUTTONDOWN: {
            const Part p = HitAt({GET_X_LPARAM(lp), GET_Y_LPARAM(lp)});
            g.pressed = p;
            if (p.kind == Kind::Tab && p.item != g.cur) {
                SelectByUser(p.item);
            } else if (p.kind == Kind::Overflow) {
                g.pressed = {};
                POINT pt{g.overflow.left, g.overflow.bottom};
                ClientToScreen(hwnd, &pt);
                Notify(TSN_OVERFLOW, -1, pt);
            } else {
                Invalidate();
            }
            return 0;
        }
        case WM_LBUTTONUP: {
            const Part was = g.pressed;
            g.pressed = {};
            const Part p = HitAt({GET_X_LPARAM(lp), GET_Y_LPARAM(lp)});
            Invalidate();
            if (was.kind == Kind::Close && p == was) Notify(TSN_CLOSE, was.item);
            else if (was.kind == Kind::Plus && p == was) Notify(TSN_NEW);
            return 0;
        }
        case WM_RBUTTONUP: {
            NMHDR n{hwnd, (UINT_PTR)GetDlgCtrlID(hwnd), (UINT)NM_RCLICK};
            SendMessageW(GetParent(hwnd), WM_NOTIFY, n.idFrom, (LPARAM)&n);
            return 0;
        }
        case WM_GETOBJECT:
            if (const LRESULT r = Acc_OnGetObject(hwnd, wp, lp, StripLookup)) return r;
            break;
        case kMsgAccDo: {
            const int n = (int)g.items.size(), i = (int)wp;
            if (i < n) {
                SelectByUser(i);
            } else if (i == n) {
                Notify(TSN_NEW);
            } else if (g.hasOverflow) {
                POINT pt{g.overflow.left, g.overflow.bottom};
                ClientToScreen(hwnd, &pt);
                Notify(TSN_OVERFLOW, -1, pt);
            }
            return 0;
        }
        // ── Interface d'un WC_TABCONTROL ──
        case TCM_DELETEALLITEMS:
            g.items.clear();
            g.cur = -1;
            g.hot = g.pressed = {};
            LayoutStrip();
            Invalidate();
            Acc_Notify(EVENT_OBJECT_REORDER, hwnd);
            return TRUE;
        case TCM_GETITEMCOUNT: return (LRESULT)g.items.size();
        case TCM_INSERTITEMW: {
            const auto* it = (const TCITEMW*)lp;
            const size_t at = std::min((size_t)wp, g.items.size());
            g.items.insert(g.items.begin() + (ptrdiff_t)at, it && (it->mask & TCIF_TEXT) && it->pszText ? it->pszText : L"");
            if (g.cur < 0) g.cur = 0;
            else if ((int)at <= g.cur && g.items.size() > 1) ++g.cur;
            LayoutStrip();
            Invalidate();
            Acc_Notify(EVENT_OBJECT_REORDER, hwnd);
            return (LRESULT)at;
        }
        case TCM_SETITEMW: {
            const auto* it = (const TCITEMW*)lp;
            if (wp >= g.items.size() || !it) return FALSE;
            if ((it->mask & TCIF_TEXT) && it->pszText && g.items[wp] != it->pszText) {
                g.items[wp] = it->pszText;
                Acc_Notify(EVENT_OBJECT_NAMECHANGE, hwnd, (long)wp);
            }
            Invalidate();
            return TRUE;
        }
        case TCM_GETCURSEL: return g.cur;
        case TCM_SETCURSEL: {
            const int prev = g.cur;
            if ((int)wp < 0 || wp >= g.items.size()) return -1;
            g.cur = (int)wp;
            LayoutStrip();
            Invalidate();
            if (prev != g.cur) Acc_Notify(EVENT_OBJECT_SELECTION, hwnd, g.cur);
            return prev;
        }
        case TCM_HITTEST: {
            auto* ht = (TCHITTESTINFO*)lp;
            if (!ht) return -1;
            const Part p = HitAt(ht->pt);
            const bool on = p.kind == Kind::Tab || p.kind == Kind::Close;
            ht->flags = on ? TCHT_ONITEM : TCHT_NOWHERE;
            return on ? p.item : -1;
        }
        case TCM_HIGHLIGHTITEM: {
            const int i = (int)wp;
            const bool on = LOWORD(lp) != 0;
            const int now = on ? i : (g.dropHi == i ? -1 : g.dropHi);
            if (now != g.dropHi) {
                g.dropHi = now;
                Invalidate();
            }
            return TRUE;
        }
        case WM_DESTROY:
            if (g.mem) {
                SelectObject(g.mem, g.oldBmp);
                DeleteObject(g.bmp);
                DeleteDC(g.mem);
                g.mem = nullptr;
                g.bw = g.bh = 0;
            }
            g.wnd = nullptr;
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

}  // namespace

HWND TabStrip_Create(HWND parent, UINT id) {
    static bool registered = false;
    if (!registered) {
        WNDCLASSEXW wc{sizeof wc};
        wc.lpfnWndProc = StripProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = L"FastExplorerTabs";
        registered = RegisterClassExW(&wc) != 0;
    }
    g.wnd = CreateWindowExW(0, L"FastExplorerTabs", L"Onglets", WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS, 0, 0, 0, 0,
                            parent, (HMENU)(INT_PTR)id, GetModuleHandleW(nullptr), nullptr);
    return g.wnd;
}

bool Chrome_Acrylic() {
    static const bool on = [] {
        DWORD v = 0, size = sizeof v;
        if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\FastExplorer", L"Acrylic", RRF_RT_REG_DWORD, nullptr, &v, &size) !=
            ERROR_SUCCESS)
            return false;
        return v != 0 && !Theme_HighContrast();
    }();
    return on;
}

void Chrome_KeyAlpha(void* bits, int width, int height, COLORREF key, BYTE alpha) {
    if (!bits || width <= 0 || height <= 0) return;
    // Pixels BGRA ; GDI laisse l'alpha à 0 : on le pose partout.
    const uint32_t k = (uint32_t)GetBValue(key) | ((uint32_t)GetGValue(key) << 8) | ((uint32_t)GetRValue(key) << 16);
    const uint32_t a = alpha;
    const uint32_t keyed = ((GetBValue(key) * a / 255) | ((GetGValue(key) * a / 255) << 8) |
                            ((GetRValue(key) * a / 255) << 16) | (a << 24));
    auto* p = (uint32_t*)bits;
    const size_t n = (size_t)width * (size_t)height;
    for (size_t i = 0; i < n; ++i) p[i] = (p[i] & 0xFFFFFF) == k ? keyed : (p[i] | 0xFF000000u);
}
