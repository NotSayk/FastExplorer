// Menus popup maison et info-bulles : voir menu.h.
//
// Le menu lit le HMENU de l'appelant et l'affiche dans des fenêtres WS_POPUP à nous (une par niveau).
// La boucle modale est locale : la souris est capturée par la fenêtre racine, le clavier reste sur la
// fenêtre qui a le focus et ses messages sont interceptés avant d'être distribués (comme le menu natif).

#include "menu.h"

#include "acc.h"
#include "glyphs.h"
#include "theme.h"

#include <commctrl.h>
#include <dwmapi.h>
#include <oleacc.h>
#include <windowsx.h>

#include <algorithm>
#include <cwctype>
#include <string>
#include <vector>

#pragma comment(lib, "dwmapi.lib")

namespace {

constexpr wchar_t kClass[] = L"FastExplorerMenu";
constexpr UINT_PTR kTimerOpen = 1;    // ouverture d'un sous-menu au survol
constexpr UINT_PTR kTimerClose = 2;   // fermeture d'un sous-menu quand la souris l'a quitté
constexpr UINT_PTR kTimerScroll = 3;  // défilement continu sur une flèche
constexpr UINT_PTR kTimerWatch = 4;   // l'application a perdu le premier plan
constexpr UINT kHoverDelay = 250;
constexpr UINT kScrollDelay = 40;
constexpr UINT kWatchDelay = 100;
constexpr UINT kMsgAccDo = WM_USER + 0x50;  // action par défaut d'un client d'accessibilité (wp = ligne)

struct Item {
    std::wstring label;  // avec les « & » (traités par DrawText)
    std::wstring accel;  // partie après la tabulation
    std::wstring name;   // libellé sans « & » (accessibilité)
    UINT id = 0;
    HMENU sub = nullptr;
    bool sep = false, disabled = false, checked = false, radio = false, isDefault = false;
    wchar_t mnemonic = 0;  // en minuscule
    int y = 0, h = 0;      // position dans le contenu, avant défilement
    bool Selectable() const { return !sep && !disabled; }
};

struct Level {
    HMENU menu = nullptr;
    HWND wnd = nullptr;
    std::vector<Item> items;
    int hot = -1;
    int w = 0, h = 0;      // taille de la fenêtre
    int contentH = 0;      // hauteur de toutes les lignes
    int scroll = 0;        // décalage de défilement (px)
    bool scrollable = false;
    bool anyCheck = false, anySub = false;
    int accelW = 0;        // largeur de la colonne des raccourcis
    int parentItem = -1;   // ligne du niveau parent qui a ouvert celui-ci
    int scrollDir = 0;     // défilement continu en cours (-1, 0, 1)
};

struct State {
    HWND owner = nullptr;
    HWND ownerRoot = nullptr;
    HWND foreground = nullptr;
    UINT flags = 0;
    UINT dpi = 96;
    RECT excl{};
    bool hasExcl = false;
    std::vector<Level> levels;
    bool done = false, closing = false;
    UINT result = 0;
    bool showPrefix = false;
    bool mouseUsed = false;         // la souris a survolé une ligne depuis l'ouverture
    bool buttonDownInMenu = false;  // un bouton a été enfoncé dans le menu
    POINT lastMouse{LONG_MIN, LONG_MIN};
    MSG repost{};                   // clic hors du menu à rendre à la fenêtre visée
    bool hasRepost = false;
    bool notify = true;
    int S(int v) const { return MulDiv(v, (int)dpi, 96); }
};

State* g_state = nullptr;
bool g_registered = false;
std::vector<HWND> g_pool;  // fenêtres des niveaux, réutilisées d'un menu à l'autre
HDC g_measureDc = nullptr;
int g_dwmRound = -1;  // -1 : inconnu ; 1 : coins arrondis de DWM disponibles (Windows 11)

// ── Métriques (96 ppp) ──
constexpr int kPad = 5;
constexpr int kSepH = 13;
constexpr int kSepMargin = 6;
constexpr int kCheckCol = 28;
constexpr int kTextPad = 10;
constexpr int kAccelGap = 28;
constexpr int kChevW = 20;
constexpr int kMinW = 150;
constexpr int kArrowH = 18;

bool UseDwmRound(HWND w) {
    if (g_dwmRound < 0) {
        const int corner = 2;  // DWMWCP_ROUND
        g_dwmRound = SUCCEEDED(DwmSetWindowAttribute(w, 33 /*DWMWA_WINDOW_CORNER_PREFERENCE*/, &corner, sizeof corner));
    }
    return g_dwmRound == 1;
}

HDC MeasureDc() {
    if (!g_measureDc) g_measureDc = CreateCompatibleDC(nullptr);
    return g_measureDc;
}

int TextWidth(const std::wstring& s, HFONT f, bool prefix) {
    if (s.empty()) return 0;
    HDC dc = MeasureDc();
    HGDIOBJ old = SelectObject(dc, f);
    RECT r{0, 0, 0, 0};
    DrawTextW(dc, s.c_str(), (int)s.size(), &r, DT_CALCRECT | DT_SINGLELINE | (prefix ? 0 : DT_NOPREFIX));
    SelectObject(dc, old);
    return r.right - r.left;
}

void DrawLabel(HDC dc, const std::wstring& s, RECT r, COLORREF c, HFONT f, UINT flags) {
    HGDIOBJ old = SelectObject(dc, f);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, c);
    DrawTextW(dc, s.c_str(), (int)s.size(), &r, flags);
    SelectObject(dc, old);
}

// Lit les éléments de `menu`. Faux si un élément est dessiné par le propriétaire (repli natif).
bool ReadItems(HMENU menu, std::vector<Item>& out) {
    const int n = GetMenuItemCount(menu);
    for (int i = 0; i < n; ++i) {
        MENUITEMINFOW mii{sizeof mii};
        mii.fMask = MIIM_FTYPE | MIIM_STATE | MIIM_ID | MIIM_SUBMENU | MIIM_STRING;
        if (!GetMenuItemInfoW(menu, (UINT)i, TRUE, &mii)) continue;
        if (mii.fType & MFT_OWNERDRAW) return false;
        Item it;
        it.sep = (mii.fType & MFT_SEPARATOR) != 0;
        if (!it.sep) {
            std::wstring text;
            if (mii.cch) {  // premier appel : longueur seule ; second : le texte
                std::wstring buf((size_t)mii.cch + 1, L'\0');
                MENUITEMINFOW t{sizeof t};
                t.fMask = MIIM_STRING;
                t.dwTypeData = buf.data();
                t.cch = (UINT)buf.size();
                if (GetMenuItemInfoW(menu, (UINT)i, TRUE, &t)) text.assign(buf.c_str());
            }
            if (text.empty() && !mii.hSubMenu) continue;  // bitmap seul : ignoré
            const size_t tab = text.find(L'\t');
            it.label = text.substr(0, tab);
            if (tab != std::wstring::npos) it.accel = text.substr(tab + 1);
            for (size_t k = 0; k < it.label.size(); ++k) {
                if (it.label[k] == L'&' && k + 1 < it.label.size()) {
                    ++k;
                    if (it.label[k] != L'&' && !it.mnemonic) it.mnemonic = (wchar_t)towlower(it.label[k]);
                }
                it.name += it.label[k];
            }
            it.id = mii.wID;
            it.sub = mii.hSubMenu;
            it.disabled = (mii.fState & MFS_DISABLED) != 0;
            it.checked = (mii.fState & MFS_CHECKED) != 0;
            it.radio = (mii.fType & MFT_RADIOCHECK) != 0;
            it.isDefault = (mii.fState & MFS_DEFAULT) != 0;
        }
        out.push_back(std::move(it));
    }
    return true;
}

RECT WorkArea(POINT p) {
    MONITORINFO mi{sizeof mi};
    GetMonitorInfoW(MonitorFromPoint(p, MONITOR_DEFAULTTONEAREST), &mi);
    return mi.rcWork;
}

// Calcule la taille du niveau (largeur selon les textes, hauteur bornée par l'écran).
void Layout(State& s, Level& L, const RECT& work) {
    HFONT ui = Theme_Font(ThemeFont::Ui, s.dpi), bold = Theme_Font(ThemeFont::UiBold, s.dpi);
    int labelW = 0, y = 0;
    L.accelW = 0;
    for (Item& it : L.items) {
        it.y = y;
        it.h = it.sep ? s.S(kSepH) : s.S(ThemeMetrics::kMenuItemHeight);
        y += it.h;
        if (it.sep) continue;
        labelW = std::max(labelW, TextWidth(it.label, it.isDefault ? bold : ui, true));
        L.accelW = std::max(L.accelW, TextWidth(it.accel, ui, false));
        L.anyCheck |= it.checked;
        L.anySub |= it.sub != nullptr;
    }
    L.contentH = y;
    const int left = s.S(kPad) + (L.anyCheck ? s.S(kCheckCol) : s.S(kTextPad));
    const int right = (L.anySub ? s.S(kChevW) : s.S(kTextPad)) + s.S(kPad);
    int w = left + labelW + (L.accelW ? s.S(kAccelGap) + L.accelW : 0) + right;
    w = std::min(std::max(w, s.S(kMinW)), (int)(work.right - work.left));
    int h = L.contentH + 2 * s.S(kPad);
    const int maxH = work.bottom - work.top;
    L.scrollable = h > maxH;
    if (L.scrollable) h = maxH;
    L.w = w;
    L.h = h;
}

int ContentTop(const State& s, const Level& L) { return s.S(kPad) + (L.scrollable ? s.S(kArrowH) : 0); }
int ViewH(const State& s, const Level& L) {
    return L.h - 2 * s.S(kPad) - (L.scrollable ? 2 * s.S(kArrowH) : 0);
}

void ClampScroll(const State& s, Level& L) {
    L.scroll = std::clamp(L.scroll, 0, std::max(0, L.contentH - ViewH(s, L)));
}

// Ligne sous le point client `p` : indice, -1 (aucune), -2 (flèche haut), -3 (flèche bas).
int ItemAt(const State& s, const Level& L, POINT p) {
    if (p.x < 0 || p.y < 0 || p.x >= L.w || p.y >= L.h) return -1;
    if (L.scrollable) {
        if (p.y < s.S(kPad) + s.S(kArrowH)) return -2;
        if (p.y >= L.h - s.S(kPad) - s.S(kArrowH)) return -3;
    }
    const int y = p.y - ContentTop(s, L) + L.scroll;
    for (size_t i = 0; i < L.items.size(); ++i)
        if (y >= L.items[i].y && y < L.items[i].y + L.items[i].h) return (int)i;
    return -1;
}

void Paint(const State& s, const Level& L, HDC target) {
    const ThemeColors& t = Theme();
    HDC dc = CreateCompatibleDC(target);
    HBITMAP bmp = CreateCompatibleBitmap(target, L.w, L.h);
    HGDIOBJ oldBmp = SelectObject(dc, bmp);
    RECT rc{0, 0, L.w, L.h};
    Theme_Fill(dc, rc, t.popup);
    if (g_dwmRound == 1) {
        // DWM trace le contour extérieur (noir) et arrondit : la bordure claire est juste dedans.
        RECT b = rc;
        InflateRect(&b, -1, -1);
        Theme_FrameRound(dc, b, s.S(ThemeMetrics::kRadiusMenu) - 1, t.popupBorder);
    } else {
        FrameRect(dc, &rc, Theme_Brush(t.outline));
        RECT b = rc;
        InflateRect(&b, -1, -1);
        FrameRect(dc, &b, Theme_Brush(t.popupBorder));
    }

    const int pad = s.S(kPad), top = ContentTop(s, L), viewH = ViewH(s, L);
    HFONT ui = Theme_Font(ThemeFont::Ui, s.dpi), bold = Theme_Font(ThemeFont::UiBold, s.dpi);
    const int textLeft = pad + (L.anyCheck ? s.S(kCheckCol) : s.S(kTextPad));
    const int rightEnd = L.w - pad - (L.anySub ? s.S(kChevW) : s.S(kTextPad));
    const UINT prefix = s.showPrefix ? 0 : DT_HIDEPREFIX;

    const int saved = SaveDC(dc);
    IntersectClipRect(dc, pad, top, L.w - pad, top + viewH);
    for (size_t i = 0; i < L.items.size(); ++i) {
        const Item& it = L.items[i];
        const int y = top + it.y - L.scroll;
        if (y + it.h <= top || y >= top + viewH) continue;
        RECT r{pad, y, L.w - pad, y + it.h};
        if (it.sep) {
            const int m = s.S(kSepMargin);
            RECT line{pad + m, y + m, L.w - pad - m, y + m + 1};
            Theme_Fill(dc, line, t.popupSep);
            continue;
        }
        const bool hot = (int)i == L.hot && !it.disabled;
        if (hot) Theme_FillRound(dc, r, s.S(ThemeMetrics::kRadiusRow), t.popupHot);
        const COLORREF color = it.disabled ? t.textDisabled : hot ? t.textHi : t.text;
        if (it.checked) {
            RECT c{pad, r.top, pad + s.S(kCheckCol), r.bottom};
            const COLORREF mark = it.disabled ? t.textDisabled : t.accentHi;
            if (it.radio) {
                const int d = s.S(6), cx = (c.left + c.right) / 2, cy = (c.top + c.bottom) / 2;
                RECT dot{cx - d / 2, cy - d / 2, cx - d / 2 + d, cy - d / 2 + d};
                Theme_FillRound(dc, dot, d, mark);
            } else {
                Glyph_Draw(dc, Glyph::Check, c, mark, s.S(14));
            }
        }
        RECT tr{textLeft, r.top, rightEnd - (L.accelW ? L.accelW + s.S(kAccelGap) : 0), r.bottom};
        DrawLabel(dc, it.label, tr, color, it.isDefault ? bold : ui,
                  DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | prefix);
        if (!it.accel.empty()) {
            RECT ar{textLeft, r.top, rightEnd, r.bottom};
            DrawLabel(dc, it.accel, ar, it.disabled ? t.textDisabled : hot ? t.accentText : t.textFaint, ui,
                      DT_SINGLELINE | DT_VCENTER | DT_RIGHT | DT_NOPREFIX);
        }
        if (it.sub) {
            RECT cr{L.w - pad - s.S(kChevW), r.top, L.w - pad, r.bottom};
            Glyph_Draw(dc, Glyph::ChevronRight, cr, it.disabled ? t.textDisabled : hot ? t.textHi : t.textDim, s.S(12));
        }
    }
    RestoreDC(dc, saved);

    if (L.scrollable) {  // flèches de défilement : petits triangles
        auto arrow = [&](int cy, bool up, bool enabled) {
            const int a = s.S(4), cx = L.w / 2;
            POINT p[3] = {{cx - a, up ? cy + a / 2 : cy - a / 2}, {cx + a, up ? cy + a / 2 : cy - a / 2},
                          {cx, up ? cy - a / 2 : cy + a / 2}};
            const COLORREF c = enabled ? t.textDim : t.textDisabled;
            HGDIOBJ ob = SelectObject(dc, Theme_Brush(c)), op = SelectObject(dc, Theme_Pen(c));
            Polygon(dc, p, 3);
            SelectObject(dc, ob);
            SelectObject(dc, op);
        };
        arrow(pad + s.S(kArrowH) / 2, true, L.scroll > 0);
        arrow(L.h - pad - s.S(kArrowH) / 2, false, L.scroll < L.contentH - viewH);
    }

    BitBlt(target, 0, 0, L.w, L.h, dc, 0, 0, SRCCOPY);
    SelectObject(dc, oldBmp);
    DeleteObject(bmp);
    DeleteDC(dc);
}

void Invalidate(const Level& L) {
    if (L.wnd) InvalidateRect(L.wnd, nullptr, FALSE);
}

void EnsureVisible(const State& s, Level& L, int i) {
    if (!L.scrollable || i < 0) return;
    const Item& it = L.items[(size_t)i];
    const int viewH = ViewH(s, L);
    if (it.y < L.scroll) L.scroll = it.y;
    else if (it.y + it.h > L.scroll + viewH) L.scroll = it.y + it.h - viewH;
    ClampScroll(s, L);
}

void SetHot(State& s, int li, int i) {
    Level& L = s.levels[(size_t)li];
    if (L.hot == i) return;
    L.hot = i;
    EnsureVisible(s, L, i);
    Invalidate(L);
    if (i < 0) return;
    const Item& it = L.items[(size_t)i];
    if (s.notify) {
        UINT f = MF_HILITE | (it.sub ? MF_POPUP : 0) | (it.disabled ? MF_GRAYED : 0) | (it.checked ? MF_CHECKED : 0);
        SendMessageW(s.owner, WM_MENUSELECT, MAKEWPARAM(it.sub ? (UINT)i : it.id, f), (LPARAM)L.menu);
    }
    Acc_Notify(EVENT_OBJECT_FOCUS, L.wnd, i);  // la ligne active (voir MenuAcc)
}

int NextSelectable(const Level& L, int from, int dir) {
    const int n = (int)L.items.size();
    if (!n) return -1;
    int i = from;
    for (int k = 0; k < n; ++k) {
        i = i < 0 ? (dir > 0 ? 0 : n - 1) : (i + dir + n) % n;
        if (L.items[(size_t)i].Selectable()) return i;
    }
    return -1;
}

void DestroyLevel(State& s, Level& L) {
    if (!L.wnd) return;
    NotifyWinEvent(EVENT_SYSTEM_MENUPOPUPEND, L.wnd, OBJID_CLIENT, CHILDID_SELF);
    for (UINT_PTR t : {kTimerOpen, kTimerClose, kTimerScroll, kTimerWatch}) KillTimer(L.wnd, t);
    ShowWindow(L.wnd, SW_HIDE);  // gardée pour la prochaine ouverture (voir ShowLevel)
    L.wnd = nullptr;
    if (s.notify) SendMessageW(s.owner, WM_UNINITMENUPOPUP, (WPARAM)L.menu, 0);
}

// Ferme les niveaux à partir de `li` (inclus).
void CloseFrom(State& s, int li) {
    while ((int)s.levels.size() > std::max(li, 1)) {
        DestroyLevel(s, s.levels.back());
        s.levels.pop_back();
    }
}

// Crée et affiche la fenêtre du niveau `li`, déjà mesuré, en (x, y).
void ShowLevel(State& s, int li, int x, int y) {
    Level& L = s.levels[(size_t)li];
    // Une fenêtre par profondeur, créée une fois puis réutilisée : la création et la destruction
    // d'une fenêtre DWM coûtent plusieurs millisecondes chacune.
    if (g_pool.size() <= (size_t)li) g_pool.resize((size_t)li + 1);
    HWND& wnd = g_pool[(size_t)li];
    if (wnd && !IsWindow(wnd)) wnd = nullptr;  // détruite avec son ancien propriétaire
    if (!wnd) {
        wnd = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE, kClass, L"", WS_POPUP, x, y, L.w, L.h,
                              s.ownerRoot, nullptr, GetModuleHandleW(nullptr), nullptr);
        if (!wnd) return;
        SetWindowLongPtrW(wnd, GWLP_USERDATA, (LONG_PTR)li);
        Theme_ApplyWindow(wnd, true);
        UseDwmRound(wnd);
    } else if ((HWND)GetWindowLongPtrW(wnd, GWLP_HWNDPARENT) != s.ownerRoot) {
        SetWindowLongPtrW(wnd, GWLP_HWNDPARENT, (LONG_PTR)s.ownerRoot);
    }
    L.wnd = wnd;
    InvalidateRect(wnd, nullptr, FALSE);
    SetWindowPos(wnd, HWND_TOPMOST, x, y, L.w, L.h, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    UpdateWindow(wnd);
    NotifyWinEvent(EVENT_SYSTEM_MENUPOPUPSTART, L.wnd, OBJID_CLIENT, CHILDID_SELF);
}

// Ouvre le sous-menu de la ligne `i` du niveau `li`.
void OpenSub(State& s, int li, int i, bool keyboard) {
    Level& P = s.levels[(size_t)li];
    const Item& it = P.items[(size_t)i];
    if (!it.sub || it.disabled) return;
    if ((int)s.levels.size() > li + 1) {
        if (s.levels[(size_t)li + 1].parentItem == i) {
            if (keyboard) SetHot(s, li + 1, NextSelectable(s.levels[(size_t)li + 1], -1, 1));
            return;
        }
        CloseFrom(s, li + 1);
    }
    KillTimer(P.wnd, kTimerOpen);
    if (s.notify) SendMessageW(s.owner, WM_INITMENUPOPUP, (WPARAM)it.sub, MAKELPARAM(i, FALSE));
    Level L;
    L.menu = it.sub;
    L.parentItem = i;
    ReadItems(it.sub, L.items);
    if (L.items.empty()) return;
    RECT pr;
    GetWindowRect(P.wnd, &pr);
    const int itemTop = pr.top + ContentTop(s, P) + it.y - P.scroll;
    const RECT work = WorkArea(POINT{pr.right, itemTop});
    Layout(s, L, work);
    const int overlap = s.S(2);
    int x = pr.right - overlap;
    if (x + L.w > work.right) x = pr.left - L.w + overlap;
    x = std::clamp(x, (int)work.left, std::max((int)work.left, (int)work.right - L.w));
    int y = itemTop - s.S(kPad);
    if (y + L.h > work.bottom) y = work.bottom - L.h;
    y = std::max(y, (int)work.top);
    s.levels.push_back(std::move(L));
    const int ni = (int)s.levels.size() - 1;
    ShowLevel(s, ni, x, y);
    if (keyboard) SetHot(s, ni, NextSelectable(s.levels[(size_t)ni], -1, 1));
}

void Choose(State& s, UINT id) {
    s.result = id;
    s.done = true;
}

// Active la ligne `i` du niveau `li` (clic, Entrée, accélérateur).
void Activate(State& s, int li, int i, bool keyboard) {
    const Item& it = s.levels[(size_t)li].items[(size_t)i];
    if (!it.Selectable()) return;
    if (it.sub) OpenSub(s, li, i, keyboard);
    else Choose(s, it.id);
}

void Scroll(State& s, Level& L, int dy) {
    const int old = L.scroll;
    L.scroll += dy;
    ClampScroll(s, L);
    if (L.scroll != old) Invalidate(L);
}

int LevelAt(const State& s, POINT p) {
    for (int i = (int)s.levels.size() - 1; i >= 0; --i) {
        RECT r;
        if (s.levels[(size_t)i].wnd && GetWindowRect(s.levels[(size_t)i].wnd, &r) && PtInRect(&r, p)) return i;
    }
    return -1;
}

POINT ToClient(const Level& L, POINT p) {
    ScreenToClient(L.wnd, &p);
    return p;
}

void OnMouseMove(State& s, POINT p) {
    if (p.x == s.lastMouse.x && p.y == s.lastMouse.y) return;  // WM_MOUSEMOVE parasite
    s.lastMouse = p;
    const int li = LevelAt(s, p);
    const int deepest = (int)s.levels.size() - 1;
    if (li < 0) {
        Level& D = s.levels[(size_t)deepest];
        D.scrollDir = 0;
        if (D.hot >= 0 && !D.items[(size_t)D.hot].sub) SetHot(s, deepest, -1);
        return;
    }
    Level& L = s.levels[(size_t)li];
    const int i = ItemAt(s, L, ToClient(L, p));
    if (i == -2 || i == -3) {
        L.scrollDir = i == -2 ? -1 : 1;
        SetTimer(L.wnd, kTimerScroll, kScrollDelay, nullptr);
        return;
    }
    L.scrollDir = 0;
    KillTimer(L.wnd, kTimerScroll);
    if (li < deepest) {
        // De retour dans un parent : ailleurs que sur la ligne du sous-menu, on le fermera bientôt.
        const bool onParent = i == s.levels[(size_t)li + 1].parentItem;
        if (onParent) KillTimer(L.wnd, kTimerClose);
        else SetTimer(L.wnd, kTimerClose, kHoverDelay, nullptr);
        if (!onParent && i >= 0 && L.items[(size_t)i].Selectable()) {
            s.mouseUsed = true;
            SetHot(s, li, i);
            if (L.items[(size_t)i].sub) SetTimer(L.wnd, kTimerOpen, kHoverDelay, nullptr);
        }
        return;
    }
    if (li > 0) KillTimer(s.levels[(size_t)li - 1].wnd, kTimerClose);
    if (i >= 0 && L.items[(size_t)i].Selectable()) {
        s.mouseUsed = true;
        SetHot(s, li, i);
        if (L.items[(size_t)i].sub) SetTimer(L.wnd, kTimerOpen, kHoverDelay, nullptr);
        else KillTimer(L.wnd, kTimerOpen);
    } else {
        KillTimer(L.wnd, kTimerOpen);
        SetHot(s, li, -1);
    }
}

void OnTimer(State& s, HWND wnd, UINT_PTR id) {
    int li = -1;
    for (size_t k = 0; k < s.levels.size(); ++k)
        if (s.levels[k].wnd == wnd) li = (int)k;
    if (li < 0) return;
    Level& L = s.levels[(size_t)li];
    switch (id) {
        case kTimerOpen:
            KillTimer(wnd, id);
            if (L.hot >= 0 && L.items[(size_t)L.hot].sub) OpenSub(s, li, L.hot, false);
            break;
        case kTimerClose: {
            KillTimer(wnd, id);
            if ((int)s.levels.size() <= li + 1) break;
            POINT p;
            GetCursorPos(&p);
            const int i = ItemAt(s, L, ToClient(L, p));
            if (i == s.levels[(size_t)li + 1].parentItem) break;
            CloseFrom(s, li + 1);
            if (i >= 0 && L.items[(size_t)i].sub && L.items[(size_t)i].Selectable()) OpenSub(s, li, i, false);
            break;
        }
        case kTimerScroll:
            if (!L.scrollDir) KillTimer(wnd, id);
            else Scroll(s, L, L.scrollDir * s.S(ThemeMetrics::kMenuItemHeight) / 3);
            break;
        case kTimerWatch:
            if (GetForegroundWindow() != s.foreground) s.done = true;
            break;
    }
}

bool IsButtonDown(UINT m) {
    return m == WM_LBUTTONDOWN || m == WM_RBUTTONDOWN || m == WM_MBUTTONDOWN || m == WM_XBUTTONDOWN ||
           m == WM_LBUTTONDBLCLK || m == WM_RBUTTONDBLCLK || m == WM_MBUTTONDBLCLK || m == WM_XBUTTONDBLCLK;
}

// Message souris de la boucle (client ou non client) ; `p` en coordonnées écran.
void OnMouse(State& s, const MSG& m, POINT p) {
    UINT msg = m.message;
    if (msg >= WM_NCMOUSEMOVE && msg <= WM_NCXBUTTONDBLCLK) msg = msg - WM_NCMOUSEMOVE + WM_MOUSEMOVE;
    if (msg == WM_MOUSEMOVE) {
        OnMouseMove(s, p);
        return;
    }
    const int li = LevelAt(s, p);
    if (msg == WM_MOUSEWHEEL) {  // pas de défilement de la fenêtre sous le menu
        if (li >= 0 && s.levels[(size_t)li].scrollable)
            Scroll(s, s.levels[(size_t)li], -GET_WHEEL_DELTA_WPARAM(m.wParam) / WHEEL_DELTA * 3 *
                                                  s.S(ThemeMetrics::kMenuItemHeight));
        return;
    }
    if (msg == WM_MOUSEHWHEEL) return;
    if (IsButtonDown(msg)) {
        if (li < 0) {
            // Clic hors du menu : on ferme, et le clic est rendu à la fenêtre visée (voir Menu_Track).
            s.done = true;
            if (msg == WM_LBUTTONDOWN || msg == WM_RBUTTONDOWN || msg == WM_MBUTTONDOWN) {
                s.repost = m;
                s.repost.message = msg;
                s.repost.pt = p;
                s.hasRepost = true;
            }
            return;
        }
        s.buttonDownInMenu = true;
        Level& L = s.levels[(size_t)li];
        const int i = ItemAt(s, L, ToClient(L, p));
        if (i >= 0 && L.items[(size_t)i].sub) {
            SetHot(s, li, i);
            OpenSub(s, li, i, false);
        }
        return;
    }
    const bool up = msg == WM_LBUTTONUP || (msg == WM_RBUTTONUP && (s.flags & TPM_RIGHTBUTTON));
    if (!up || li < 0) return;
    Level& L = s.levels[(size_t)li];
    const int i = ItemAt(s, L, ToClient(L, p));
    if (i >= 0 && L.items[(size_t)i].Selectable() && (s.buttonDownInMenu || s.mouseUsed)) Activate(s, li, i, false);
    s.buttonDownInMenu = false;
}

void OnKey(State& s, WPARAM vk) {
    const int li = (int)s.levels.size() - 1;
    Level& L = s.levels[(size_t)li];
    switch (vk) {
        case VK_UP: SetHot(s, li, NextSelectable(L, L.hot, -1)); break;
        case VK_DOWN: SetHot(s, li, NextSelectable(L, L.hot, 1)); break;
        case VK_HOME: SetHot(s, li, NextSelectable(L, -1, 1)); break;
        case VK_END: SetHot(s, li, NextSelectable(L, -1, -1)); break;
        case VK_PRIOR:
        case VK_NEXT: {
            const int rows = std::max(1, ViewH(s, L) / s.S(ThemeMetrics::kMenuItemHeight));
            int h = L.hot;
            for (int k = 0; k < rows; ++k) {
                const int n = NextSelectable(L, h, vk == VK_NEXT ? 1 : -1);
                if (n < 0 || (vk == VK_NEXT ? n < h : n > h && h >= 0)) break;  // pas de bouclage
                h = n;
            }
            SetHot(s, li, h);
            break;
        }
        case VK_RIGHT:
            if (L.hot >= 0 && L.items[(size_t)L.hot].sub) OpenSub(s, li, L.hot, true);
            break;
        case VK_LEFT:
            if (li > 0) CloseFrom(s, li);
            break;
        case VK_RETURN:
            if (L.hot >= 0) Activate(s, li, L.hot, true);
            break;
        case VK_ESCAPE:
            if (li > 0) CloseFrom(s, li);
            else s.done = true;
            break;
        case VK_MENU:
            if (!s.showPrefix) {
                s.showPrefix = true;
                for (const Level& v : s.levels) Invalidate(v);
            }
            break;
    }
}

void OnChar(State& s, wchar_t c) {
    const int li = (int)s.levels.size() - 1;
    Level& L = s.levels[(size_t)li];
    c = (wchar_t)towlower(c);
    int first = -1, count = 0, after = -1;
    for (size_t i = 0; i < L.items.size(); ++i) {
        if (L.items[i].mnemonic != c || !L.items[i].Selectable()) continue;
        if (first < 0) first = (int)i;
        if (after < 0 && (int)i > L.hot) after = (int)i;
        ++count;
    }
    if (!count) return;
    if (count == 1) {
        SetHot(s, li, first);
        Activate(s, li, first, true);
    } else {
        SetHot(s, li, after >= 0 ? after : first);  // plusieurs : on passe de l'une à l'autre
    }
}

// ── Accessibilité : un niveau est un MENUPOPUP dont les lignes sont des MENUITEM ──
// Une seule source pour tous les niveaux : la recherche (appelée au début de chaque appel COM, sur le
// thread de l'interface) y range le niveau visé.
class MenuAcc final : public AccSource {
public:
    int li = -1;
    const Level* Lv() const {
        const State* s = g_state;
        return s && li >= 0 && li < (int)s->levels.size() ? &s->levels[(size_t)li] : nullptr;
    }
    long Role() const override { return ROLE_SYSTEM_MENUPOPUP; }
    std::wstring Name() const override {  // sous-menu : le nom de la ligne qui l'a ouvert
        const Level* L = Lv();
        if (!L || li == 0 || L->parentItem < 0) return {};
        return g_state->levels[(size_t)li - 1].items[(size_t)L->parentItem].name;
    }
    long Count() const override {
        const Level* L = Lv();
        return L ? (long)L->items.size() : 0;
    }
    long Focused() const override {
        const Level* L = Lv();
        return L ? L->hot : -1;
    }
    bool Element(long i, AccElement& e) const override {
        const Level* L = Lv();
        if (!L || i < 0 || i >= (long)L->items.size()) return false;
        const State& s = *g_state;
        const Item& it = L->items[(size_t)i];
        RECT wr;
        GetWindowRect(L->wnd, &wr);
        const int top = ContentTop(s, *L), y = top + it.y - L->scroll;
        if (y + it.h <= top || y >= top + ViewH(s, *L)) {
            e.state = STATE_SYSTEM_INVISIBLE | STATE_SYSTEM_OFFSCREEN;  // défilée hors du menu
        } else {
            e.screen = {wr.left + s.S(kPad), wr.top + y, wr.right - s.S(kPad), wr.top + y + it.h};
        }
        if (it.sep) {
            e.role = ROLE_SYSTEM_SEPARATOR;
            return true;
        }
        e.role = ROLE_SYSTEM_MENUITEM;
        e.name = it.name;
        // Raccourci de l'application s'il y en a un, sinon la lettre soulignée (comme le menu natif).
        e.shortcut = !it.accel.empty() ? it.accel : it.mnemonic ? std::wstring(1, (wchar_t)towupper(it.mnemonic)) : L"";
        e.action = it.disabled ? L"" : it.sub ? L"Ouvrir" : L"Exécuter";
        e.state |= STATE_SYSTEM_FOCUSABLE;
        if (i == L->hot && !it.disabled) e.state |= STATE_SYSTEM_FOCUSED | STATE_SYSTEM_HOTTRACKED;
        if (it.disabled) e.state |= STATE_SYSTEM_UNAVAILABLE;
        if (it.checked) e.state |= STATE_SYSTEM_CHECKED;
        if (it.sub) {
            const bool open = li + 1 < (int)s.levels.size() && s.levels[(size_t)li + 1].parentItem == (int)i;
            e.state |= STATE_SYSTEM_HASPOPUP | (open ? STATE_SYSTEM_EXPANDED : STATE_SYSTEM_COLLAPSED);
        }
        if (it.isDefault) e.state |= STATE_SYSTEM_DEFAULT;
        return true;
    }
    bool DoDefault(long i) override {
        const Level* L = Lv();
        return L && i >= 0 && i < (long)L->items.size() && L->items[(size_t)i].Selectable() &&
               PostMessageW(L->wnd, kMsgAccDo, (WPARAM)i, 0);
    }
};

MenuAcc g_menuAcc;

AccSource* MenuLookup(HWND w) {
    const State* s = g_state;
    if (!s) return nullptr;
    for (size_t k = 0; k < s->levels.size(); ++k)
        if (s->levels[k].wnd == w) {
            g_menuAcc.li = (int)k;
            return &g_menuAcc;
        }
    return nullptr;
}

LRESULT CALLBACK MenuProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    State* s = g_state;
    const int li = (int)GetWindowLongPtrW(h, GWLP_USERDATA);
    switch (msg) {
        case WM_GETOBJECT:
            if (const LRESULT r = Acc_OnGetObject(h, wp, lp, MenuLookup)) return r;
            break;
        case kMsgAccDo:
            if (s && li >= 0 && li < (int)s->levels.size() && s->levels[(size_t)li].wnd == h &&
                wp < s->levels[(size_t)li].items.size()) {
                CloseFrom(*s, li + 1);  // le niveau visé devient le plus profond, comme au clavier
                SetHot(*s, li, (int)wp);
                Activate(*s, li, (int)wp, true);
            }
            return 0;
        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC dc = BeginPaint(h, &ps);
            if (s && li >= 0 && li < (int)s->levels.size() && s->levels[(size_t)li].wnd == h)
                Paint(*s, s->levels[(size_t)li], dc);
            EndPaint(h, &ps);
            return 0;
        }
        case WM_ERASEBKGND: return 1;
        case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
        case WM_CAPTURECHANGED:
            if (s && !s->closing) s->done = true;
            return 0;
        case WM_CANCELMODE:
            if (s) s->done = true;
            return 0;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

bool EnsureClass() {
    if (g_registered) return true;
    WNDCLASSEXW wc{sizeof wc};
    wc.style = CS_DROPSHADOW | CS_SAVEBITS;
    wc.lpfnWndProc = MenuProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = kClass;
    g_registered = RegisterClassExW(&wc) != 0 || GetLastError() == ERROR_CLASS_ALREADY_EXISTS;
    return g_registered;
}

bool ScreenReaderOn() {
    BOOL on = FALSE;
    return SystemParametersInfoW(SPI_GETSCREENREADER, 0, &on, 0) && on;
}

bool OurWindow(const State& s, HWND w) {
    for (const Level& L : s.levels)
        if (L.wnd == w) return true;
    return false;
}

// Rend le clic qui a fermé le menu à la fenêtre visée, si elle est à nous (sinon le système l'a déjà).
void Repost(const State& s) {
    const POINT p = s.repost.pt;
    if (s.hasExcl && PtInRect(&s.excl, p)) return;  // clic sur le bouton qui a ouvert le menu : il le referme
    HWND w = WindowFromPoint(p);
    if (!w || GetWindowThreadProcessId(w, nullptr) != GetCurrentThreadId()) return;
    const LRESULT hit = SendMessageW(w, WM_NCHITTEST, 0, MAKELPARAM(p.x, p.y));
    if (hit == HTCLIENT) {
        POINT c = p;
        ScreenToClient(w, &c);
        WPARAM keys = 0;
        if (GetKeyState(VK_CONTROL) < 0) keys |= MK_CONTROL;
        if (GetKeyState(VK_SHIFT) < 0) keys |= MK_SHIFT;
        keys |= s.repost.message == WM_LBUTTONDOWN ? MK_LBUTTON : s.repost.message == WM_RBUTTONDOWN ? MK_RBUTTON : MK_MBUTTON;
        PostMessageW(w, s.repost.message, keys, MAKELPARAM(c.x, c.y));
    } else if (hit != HTNOWHERE && hit != HTERROR && hit != HTTRANSPARENT) {
        PostMessageW(w, s.repost.message - WM_MOUSEMOVE + WM_NCMOUSEMOVE, (WPARAM)hit, MAKELPARAM(p.x, p.y));
    }
}

// ── Info-bulles ──

constexpr UINT_PTR kTipSubclass = 0x4D54;  // « MT »
int g_tipRound = -1;

UINT TipDpi(HWND tt) {
    HWND o = GetWindow(tt, GW_OWNER);
    return GetDpiForWindow(o ? o : tt);
}

bool IsShortcut(const std::wstring& s) {
    if (s.empty() || s.size() > 24) return false;
    if (s.find(L'+') != std::wstring::npos) return true;
    if (s[0] == L'F' && s.size() <= 3 && s.size() >= 2 && iswdigit(s[1])) return true;
    for (const wchar_t* k : {L"Suppr", L"Entrée", L"Échap", L"Tab", L"Espace", L"Retour arrière", L"Origine", L"Fin"})
        if (s == k) return true;
    return false;
}

bool PaintTip(HWND h, HDC target) {
    wchar_t buf[2048];
    const int n = (int)DefSubclassProc(h, WM_GETTEXT, _countof(buf), (LPARAM)buf);
    if (n <= 0) return false;  // texte inconnu : rendu par défaut (sombre via le thème)
    std::wstring text(buf, (size_t)n);
    const LONG_PTR style = GetWindowLongPtrW(h, GWL_STYLE);
    const bool noPrefix = (style & TTS_NOPREFIX) != 0;
    if (!noPrefix) {  // comme le contrôle : le texte s'arrête à la tabulation
        const size_t tab = text.find(L'\t');
        if (tab != std::wstring::npos) text.resize(tab);
    }
    const ThemeColors& t = Theme();
    RECT rc;
    GetClientRect(h, &rc);
    HDC dc = CreateCompatibleDC(target);
    HBITMAP bmp = CreateCompatibleBitmap(target, rc.right, rc.bottom);
    HGDIOBJ oldBmp = SelectObject(dc, bmp);
    Theme_Fill(dc, rc, t.tooltip);
    if (g_tipRound != 1) FrameRect(dc, &rc, Theme_Brush(t.tooltipBorder));  // sinon DWM trace la bordure

    RECT tr;
    GetWindowRect(h, &tr);
    SendMessageW(h, TTM_ADJUSTRECT, FALSE, (LPARAM)&tr);
    MapWindowPoints(nullptr, h, (POINT*)&tr, 2);
    if (tr.right <= tr.left || tr.bottom <= tr.top) tr = rc;
    HFONT f = (HFONT)SendMessageW(h, WM_GETFONT, 0, 0);
    if (!f) f = Theme_Font(ThemeFont::Small, TipDpi(h));
    const int maxW = (int)SendMessageW(h, TTM_GETMAXTIPWIDTH, 0, 0);
    const bool multi = maxW > 0 || text.find(L'\n') != std::wstring::npos;
    const UINT prefix = noPrefix ? DT_NOPREFIX : DT_HIDEPREFIX;

    std::wstring main = text, shortcut;
    bool right = false;
    if (!multi) {
        if (const size_t tab = text.find(L'\t'); tab != std::wstring::npos) {
            main = text.substr(0, tab);
            shortcut = text.substr(tab + 1);
            right = true;
        } else if (text.size() > 3 && text.back() == L')') {
            const size_t open = text.rfind(L'(');
            if (open != std::wstring::npos && open > 0 && IsShortcut(text.substr(open + 1, text.size() - open - 2))) {
                main = text.substr(0, open);
                shortcut = text.substr(open);
            }
        }
    }
    if (multi) {
        DrawLabel(dc, text, tr, t.text, f, DT_LEFT | DT_TOP | DT_WORDBREAK | DT_EXPANDTABS | DT_NOCLIP | prefix);
    } else {
        DrawLabel(dc, main, tr, t.text, f, DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_NOCLIP | prefix);
        if (!shortcut.empty()) {
            RECT sr = tr;
            if (!right) sr.left += TextWidth(main, f, !noPrefix);
            DrawLabel(dc, shortcut, sr, t.textFaint, f,
                      (right ? DT_RIGHT : DT_LEFT) | DT_SINGLELINE | DT_VCENTER | DT_NOCLIP | DT_NOPREFIX);
        }
    }
    BitBlt(target, 0, 0, rc.right, rc.bottom, dc, 0, 0, SRCCOPY);
    SelectObject(dc, oldBmp);
    DeleteObject(bmp);
    DeleteDC(dc);
    return true;
}

LRESULT CALLBACK TipProc(HWND h, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR id, DWORD_PTR) {
    switch (msg) {
        case WM_SETFONT:  // le contrôle propriétaire impose sa police : on garde la nôtre
            return DefSubclassProc(h, msg, (WPARAM)Theme_Font(ThemeFont::Small, TipDpi(h)), lp);
        case WM_ERASEBKGND: return 1;
        case WM_PRINTCLIENT:
            if (PaintTip(h, (HDC)wp)) return 0;
            break;
        case WM_PAINT: {
            wchar_t probe[2];
            if (DefSubclassProc(h, WM_GETTEXT, _countof(probe), (LPARAM)probe) <= 0) break;
            PAINTSTRUCT ps;
            HDC dc = BeginPaint(h, &ps);
            PaintTip(h, dc);
            EndPaint(h, &ps);
            return 0;
        }
        case WM_NCDESTROY: RemoveWindowSubclass(h, TipProc, id); break;
    }
    return DefSubclassProc(h, msg, wp, lp);
}

}  // namespace

bool Menu_Active() { return g_state != nullptr; }

UINT Menu_Track(HMENU menu, UINT flags, int x, int y, HWND owner, const TPMPARAMS* excl) {
    if (!menu) return 0;
    if (g_state) return 0;  // déjà dans un de nos menus
    auto native = [&] { return (UINT)TrackPopupMenuEx(menu, flags, x, y, owner, const_cast<TPMPARAMS*>(excl)); };
    if (Theme_HighContrast() || ScreenReaderOn() || !EnsureClass()) return native();

    State s;
    s.owner = owner;
    s.ownerRoot = owner ? GetAncestor(owner, GA_ROOT) : nullptr;
    s.foreground = GetForegroundWindow();
    s.flags = flags;
    s.dpi = owner ? GetDpiForWindow(owner) : GetDpiForSystem();
    if (!s.dpi) s.dpi = 96;
    s.notify = !(flags & TPM_NONOTIFY) && owner;
    if (excl && excl->cbSize >= sizeof(TPMPARAMS)) {
        s.excl = excl->rcExclude;
        s.hasExcl = !IsRectEmpty(&s.excl);
    }
    BOOL cues = FALSE;
    SystemParametersInfoW(SPI_GETKEYBOARDCUES, 0, &cues, 0);
    s.showPrefix = cues || GetKeyState(VK_MENU) < 0;

    if (s.notify) {
        SendMessageW(owner, WM_ENTERMENULOOP, TRUE, 0);
        SendMessageW(owner, WM_INITMENU, (WPARAM)menu, 0);
        SendMessageW(owner, WM_INITMENUPOPUP, (WPARAM)menu, MAKELPARAM(0, FALSE));
    }
    Level root;
    root.menu = menu;
    if (!ReadItems(menu, root.items)) {
        if (s.notify) {
            SendMessageW(owner, WM_UNINITMENUPOPUP, (WPARAM)menu, 0);
            SendMessageW(owner, WM_EXITMENULOOP, TRUE, 0);
        }
        return native();
    }
    if (root.items.empty()) {
        if (s.notify) SendMessageW(owner, WM_EXITMENULOOP, TRUE, 0);
        return 0;
    }

    // ── Position ──
    const RECT work = WorkArea(POINT{x, y});
    Layout(s, root, work);
    const int w = root.w, h = root.h;
    const UINT hal = flags & (TPM_CENTERALIGN | TPM_RIGHTALIGN), val = flags & (TPM_VCENTERALIGN | TPM_BOTTOMALIGN);
    int left = hal == TPM_RIGHTALIGN ? x - w : hal == TPM_CENTERALIGN ? x - w / 2 : x;
    int top = val == TPM_BOTTOMALIGN ? y - h : val == TPM_VCENTERALIGN ? y - h / 2 : y;
    if (left + w > work.right && hal != TPM_CENTERALIGN) left = x - w;  // retourné, comme le menu natif
    if (left < work.left && hal == TPM_RIGHTALIGN) left = x;
    if (top + h > work.bottom && val != TPM_VCENTERALIGN) top = y - h;
    if (top < work.top && val == TPM_BOTTOMALIGN) top = y;
    auto clampX = [&](int v) { return std::clamp(v, (int)work.left, std::max((int)work.left, (int)work.right - w)); };
    auto clampY = [&](int v) { return std::clamp(v, (int)work.top, std::max((int)work.top, (int)work.bottom - h)); };
    left = clampX(left);
    top = clampY(top);
    if (s.hasExcl) {
        RECT mr{left, top, left + w, top + h}, inter;
        if (IntersectRect(&inter, &mr, &s.excl)) {
            if (flags & TPM_VERTICAL) {
                top = s.excl.bottom + h <= work.bottom ? s.excl.bottom : s.excl.top - h;
                top = clampY(top);
            } else {
                left = s.excl.right + w <= work.right ? s.excl.right : s.excl.left - w;
                left = clampX(left);
            }
        }
    }

    g_state = &s;
    s.levels.push_back(std::move(root));
    ShowLevel(s, 0, left, top);
    HWND rootWnd = s.levels[0].wnd;
    if (!rootWnd) {
        g_state = nullptr;
        if (s.notify) SendMessageW(owner, WM_EXITMENULOOP, TRUE, 0);
        return native();
    }
    SetCapture(rootWnd);
    SetTimer(rootWnd, kTimerWatch, kWatchDelay, nullptr);
    GetCursorPos(&s.lastMouse);  // pas de survol tant que la souris n'a pas bougé

    // ── Boucle modale ──
    MSG m;
    while (!s.done) {
        const BOOL got = GetMessageW(&m, nullptr, 0, 0);
        if (got <= 0) {
            if (got == 0) PostQuitMessage((int)m.wParam);
            break;
        }
        const UINT msg = m.message;
        if ((msg >= WM_MOUSEFIRST && msg <= WM_MOUSELAST) || (msg >= WM_NCMOUSEMOVE && msg <= WM_NCXBUTTONDBLCLK)) {
            POINT p{GET_X_LPARAM(m.lParam), GET_Y_LPARAM(m.lParam)};
            const bool screen = msg == WM_MOUSEWHEEL || msg == WM_MOUSEHWHEEL || msg <= WM_NCXBUTTONDBLCLK;
            if (!screen) ClientToScreen(m.hwnd, &p);
            OnMouse(s, m, p);
            continue;
        }
        if (msg == WM_KEYDOWN || msg == WM_SYSKEYDOWN) {
            switch (m.wParam) {
                case VK_UP: case VK_DOWN: case VK_LEFT: case VK_RIGHT: case VK_HOME: case VK_END:
                case VK_PRIOR: case VK_NEXT: case VK_RETURN: case VK_ESCAPE: case VK_MENU:
                    OnKey(s, m.wParam);
                    break;
                default: TranslateMessage(&m); break;  // produit WM_CHAR pour les accélérateurs
            }
            continue;
        }
        if (msg == WM_CHAR || msg == WM_SYSCHAR) {
            if (m.wParam >= L' ') OnChar(s, (wchar_t)m.wParam);
            continue;
        }
        if (msg == WM_KEYUP || msg == WM_SYSKEYUP || msg == WM_DEADCHAR || msg == WM_SYSDEADCHAR) continue;
        if (msg == WM_TIMER && OurWindow(s, m.hwnd)) {
            OnTimer(s, m.hwnd, m.wParam);
            continue;
        }
        DispatchMessageW(&m);
    }

    // ── Fermeture ──
    s.closing = true;
    if (GetCapture() == rootWnd) ReleaseCapture();
    KillTimer(rootWnd, kTimerWatch);
    CloseFrom(s, 1);
    DestroyLevel(s, s.levels[0]);
    s.levels.clear();
    g_state = nullptr;
    if (s.notify) {
        SendMessageW(owner, WM_MENUSELECT, MAKEWPARAM(0, 0xFFFF), 0);
        SendMessageW(owner, WM_EXITMENULOOP, TRUE, 0);
    }
    if (s.hasRepost && !s.result) Repost(s);
    if (flags & TPM_RETURNCMD) return s.result;
    if (s.result && owner) PostMessageW(owner, WM_COMMAND, MAKEWPARAM(s.result, 0), 0);
    return TRUE;
}

void Tip_Apply(HWND tt) {
    if (!tt || Theme_HighContrast()) return;
    if (!SetWindowSubclass(tt, TipProc, kTipSubclass, 0)) return;
    Theme_ApplyControl(tt);  // rendu par défaut (texte inconnu) sombre lui aussi
    const int corner = 3;    // DWMWCP_ROUNDSMALL
    const bool round = SUCCEEDED(DwmSetWindowAttribute(tt, 33 /*DWMWA_WINDOW_CORNER_PREFERENCE*/, &corner, sizeof corner));
    if (g_tipRound < 0) g_tipRound = round;
    if (round) {
        const COLORREF border = Theme().tooltipBorder;
        DwmSetWindowAttribute(tt, 34 /*DWMWA_BORDER_COLOR*/, &border, sizeof border);
    }
    const UINT dpi = TipDpi(tt);
    SendMessageW(tt, WM_SETFONT, 0, FALSE);  // remplacé par notre police dans TipProc
    RECT margin{MulDiv(7, (int)dpi, 96), MulDiv(3, (int)dpi, 96), MulDiv(7, (int)dpi, 96), MulDiv(3, (int)dpi, 96)};
    SendMessageW(tt, TTM_SETMARGIN, 0, (LPARAM)&margin);
}
