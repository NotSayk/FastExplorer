// Cadre de dialogue commun et contrôles thémés : voir dlg.h.

#include "dlg.h"

#include <commctrl.h>

#include <algorithm>

namespace {

// ───────────────────────────── Informations par contrôle ─────────────────────────────

enum class Kind { Button, Check, Radio, Label, Field, Combo, List, Bar };

struct CtlInfo {
    Kind kind = Kind::Label;
    DlgBtn btn = DlgBtn::Secondary;
    bool shield = false;
    ThemeFont font = ThemeFont::Ui;
    COLORREF color = CLR_INVALID;  // texte (CLR_INVALID : couleur par défaut du type)
    COLORREF bg = CLR_INVALID;     // fond du parent sous le contrôle (CLR_INVALID : window)
    COLORREF edge = CLR_INVALID;   // bordure forcée d'un champ / d'une liste
    RECT frame{};                  // cadre extérieur (coordonnées du parent)
    bool hasFrame = false;
    double frac = -1;  // barre de progression
    bool paused = false;
};

constexpr UINT_PTR kSubId = 0xD15;

LRESULT CALLBACK SubProc(HWND h, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR ref);

CtlInfo* Info(HWND h) {
    DWORD_PTR ref = 0;
    return h && GetWindowSubclass(h, SubProc, kSubId, &ref) ? (CtlInfo*)ref : nullptr;
}

COLORREF Bg(const CtlInfo* i) { return i && i->bg != CLR_INVALID ? i->bg : Theme().window; }

int Px(HWND h, int v) { return MulDiv(v, (int)GetDpiForWindow(h), 96); }

int FontHeight(HFONT f) {
    HDC dc = GetDC(nullptr);
    HGDIOBJ old = SelectObject(dc, f);
    TEXTMETRICW tm{};
    GetTextMetricsW(dc, &tm);
    SelectObject(dc, old);
    ReleaseDC(nullptr, dc);
    return tm.tmHeight;
}

int TextWidth(HFONT f, const std::wstring& s) {
    HDC dc = GetDC(nullptr);
    HGDIOBJ old = SelectObject(dc, f);
    SIZE sz{};
    GetTextExtentPoint32W(dc, s.c_str(), (int)s.size(), &sz);
    SelectObject(dc, old);
    ReleaseDC(nullptr, dc);
    return sz.cx;
}

std::wstring TextOf(HWND h) {
    std::wstring t(GetWindowTextLengthW(h) + 1, L'\0');
    t.resize(GetWindowTextW(h, t.data(), (int)t.size()));
    return t;
}

LRESULT CALLBACK SubProc(HWND h, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR ref) {
    auto* info = (CtlInfo*)ref;
    switch (msg) {
        case WM_SETFOCUS:
        case WM_KILLFOCUS:
            // Bordure accent au focus : le cadre est peint par le parent.
            if (info->hasFrame) InvalidateRect(GetParent(h), &info->frame, FALSE);
            break;
        case WM_ERASEBKGND:
            if (info->kind == Kind::Bar) return 1;
            break;
        case WM_PAINT:
        case WM_PRINTCLIENT:
            if (info->kind == Kind::Bar) {
                PAINTSTRUCT ps{};
                HDC dc = msg == WM_PAINT ? BeginPaint(h, &ps) : (HDC)wp;
                RECT rc;
                GetClientRect(h, &rc);
                Theme_Fill(dc, rc, Bg(info));
                Dlg_PaintBar(dc, rc, info->frac, info->paused, Theme().border);
                if (msg == WM_PAINT) EndPaint(h, &ps);
                return 0;
            }
            break;
        case WM_NCDESTROY:
            RemoveWindowSubclass(h, SubProc, kSubId);
            delete info;
            break;
    }
    return DefSubclassProc(h, msg, wp, lp);
}

HWND Make(HWND parent, const wchar_t* cls, const std::wstring& text, DWORD style, int id, Kind kind, ThemeFont font,
          DWORD ex = 0) {
    HWND h = CreateWindowExW(ex, cls, text.c_str(), WS_CHILD | WS_VISIBLE | style, 0, 0, 0, 0, parent,
                             (HMENU)(INT_PTR)id, GetModuleHandleW(nullptr), nullptr);
    if (!h) return nullptr;
    auto* info = new CtlInfo;
    info->kind = kind;
    info->font = font;
    SetWindowSubclass(h, SubProc, kSubId, (DWORD_PTR)info);
    SendMessageW(h, WM_SETFONT, (WPARAM)Theme_Font(font, GetDpiForWindow(parent)), FALSE);
    return h;
}

// ───────────────────────────── Dessin des boutons ─────────────────────────────

bool FocusVisible(HWND h, UINT state) {
    return (state & CDIS_FOCUS) && !(SendMessageW(h, WM_QUERYUISTATE, 0, 0) & UISF_HIDEFOCUS);
}

// Lien de commande : hauteur du titre et de la note (repliée sur plusieurs lignes) pour une largeur de bouton.
int LinkTextHeight(const std::wstring& text, int buttonW, bool shield, UINT dpi, int* noteH = nullptr) {
    auto S = [dpi](int v) { return MulDiv(v, (int)dpi, 96); };
    const size_t nl = text.find(L'\n');
    const int h1 = FontHeight(Theme_Font(ThemeFont::UiBold, dpi));
    if (noteH) *noteH = 0;
    if (nl == std::wstring::npos) return h1;
    const std::wstring note = text.substr(nl + 1);
    const int left = S(12) + S(16) + S(10) + (shield ? S(16) + S(8) : 0);
    RECT r{0, 0, std::max(S(40), buttonW - left - S(12)), 0};
    HDC dc = GetDC(nullptr);
    HGDIOBJ old = SelectObject(dc, Theme_Font(ThemeFont::Small, dpi));
    DrawTextW(dc, note.c_str(), (int)note.size(), &r, DT_CALCRECT | DT_WORDBREAK | DT_EDITCONTROL | DT_NOPREFIX);
    SelectObject(dc, old);
    ReleaseDC(nullptr, dc);
    if (noteH) *noteH = r.bottom - r.top;
    return h1 + S(3) + (r.bottom - r.top);
}

void PaintPush(HWND h, const CtlInfo& info, const NMCUSTOMDRAW& cd) {
    const ThemeColors& t = Theme();
    HDC dc = cd.hdc;
    const RECT rc = cd.rc;
    const int dpi = (int)GetDpiForWindow(h);
    auto S = [dpi](int v) { return MulDiv(v, dpi, 96); };
    Theme_Fill(dc, rc, Bg(&info));
    const bool dis = (cd.uItemState & CDIS_DISABLED) || !IsWindowEnabled(h);
    const bool down = (cd.uItemState & CDIS_SELECTED) != 0, hot = (cd.uItemState & CDIS_HOT) != 0;
    COLORREF fill = t.btnFill, edge = CLR_INVALID, fg = t.text;
    if (dis) {
        fill = t.btnFill;
        fg = t.textDisabled;
    } else {
        switch (info.btn) {
            case DlgBtn::Primary:
                fill = down ? t.accentPressed : hot ? t.accentHover : t.accent;
                fg = t.textHi;
                break;
            case DlgBtn::Danger:
                fill = down ? t.accentPressed : hot ? t.dangerHover : t.danger;
                fg = t.textHi;
                break;
            case DlgBtn::Secondary:
                fill = hot || down ? t.btnFillHover : t.btnFill;
                edge = t.btnEdge;
                fg = t.text;
                break;
            case DlgBtn::Link:
                fill = hot || down ? t.btnFillHover : t.btnFill;
                edge = hot ? t.accent : t.btnEdge;
                fg = t.textHi;
                break;
        }
    }
    const int radius = S(info.btn == DlgBtn::Link ? ThemeMetrics::kRadiusTile : ThemeMetrics::kRadiusRow);
    Theme_FillRound(dc, rc, radius, fill, edge);
    if (FocusVisible(h, cd.uItemState)) Theme_FrameRound(dc, rc, radius, t.focusRing, std::max(1, S(2)));

    const std::wstring text = TextOf(h);
    HFONT font = Theme_Font(info.font, (UINT)dpi);
    HICON shield = nullptr;
    const int iconSz = S(16);
    if (info.shield) {
        // Résolu à l'exécution : LoadIconWithScaleDown n'existe que dans comctl32 v6 (absent des tests).
        using Fn = HRESULT(WINAPI*)(HINSTANCE, PCWSTR, int, int, HICON*);
        HMODULE cc = GetModuleHandleW(L"comctl32.dll");
        if (auto fn = cc ? (Fn)(void*)GetProcAddress(cc, "LoadIconWithScaleDown") : nullptr)
            fn(nullptr, IDI_SHIELD, iconSz, iconSz, &shield);
    }
    if (info.btn == DlgBtn::Link) {
        // Lien de commande : chevron, titre en demi-gras, note atténuée dessous.
        const size_t nl = text.find(L'\n');
        const std::wstring title = text.substr(0, nl), note = nl == std::wstring::npos ? L"" : text.substr(nl + 1);
        int x = rc.left + S(12);
        RECT g{x, rc.top, x + S(16), rc.bottom};
        Glyph_Draw(dc, Glyph::ChevronRight, g, dis ? t.textDisabled : t.accentText, S(16));
        x += S(16) + S(10);
        if (shield) {
            DrawIconEx(dc, x, rc.top + (rc.bottom - rc.top - iconSz) / 2, shield, iconSz, iconSz, 0, nullptr, DI_NORMAL);
            x += iconSz + S(8);
        }
        HFONT bold = Theme_Font(ThemeFont::UiBold, (UINT)dpi), smallFont = Theme_Font(ThemeFont::Small, (UINT)dpi);
        int noteH = 0;
        const int total = LinkTextHeight(text, rc.right - rc.left, info.shield, (UINT)dpi, &noteH);
        const int h1 = FontHeight(bold);
        const int y = rc.top + (rc.bottom - rc.top - total) / 2;
        Theme_Text(dc, title.c_str(), (int)title.size(), RECT{x, y, rc.right - S(12), y + h1}, fg, bold,
                   DT_SINGLELINE | DT_END_ELLIPSIS);
        if (!note.empty())
            Theme_Text(dc, note.c_str(), (int)note.size(), RECT{x, y + total - noteH, rc.right - S(12), y + total},
                       dis ? t.textDisabled : t.textDim, smallFont, DT_WORDBREAK | DT_EDITCONTROL);
    } else {
        RECT tr = rc;
        if (shield) {
            const int w = TextWidth(font, text) + iconSz + S(6);
            const int x = rc.left + (rc.right - rc.left - w) / 2;
            DrawIconEx(dc, x, rc.top + (rc.bottom - rc.top - iconSz) / 2, shield, iconSz, iconSz, 0, nullptr, DI_NORMAL);
            tr.left = x + iconSz + S(6);
            Theme_Text(dc, text.c_str(), (int)text.size(), tr, fg, font, DT_SINGLELINE | DT_VCENTER | DT_LEFT);
        } else {
            Theme_Text(dc, text.c_str(), (int)text.size(), tr, fg, font, DT_SINGLELINE | DT_VCENTER | DT_CENTER | DT_END_ELLIPSIS);
        }
    }
    if (shield) DestroyIcon(shield);
}

void PaintCheck(HWND h, const CtlInfo& info, const NMCUSTOMDRAW& cd) {
    const ThemeColors& t = Theme();
    HDC dc = cd.hdc;
    const RECT rc = cd.rc;
    const int dpi = (int)GetDpiForWindow(h);
    auto S = [dpi](int v) { return MulDiv(v, dpi, 96); };
    Theme_Fill(dc, rc, Bg(&info));
    const bool dis = (cd.uItemState & CDIS_DISABLED) || !IsWindowEnabled(h);
    const bool checked = SendMessageW(h, BM_GETCHECK, 0, 0) == BST_CHECKED;
    const int sz = S(13);
    RECT box{rc.left + S(1), rc.top + (rc.bottom - rc.top - sz) / 2, 0, 0};
    box.right = box.left + sz;
    box.bottom = box.top + sz;
    Dlg_PaintCheckBox(dc, box, checked, info.kind == Kind::Radio, !dis, (cd.uItemState & CDIS_HOT) != 0);
    if (FocusVisible(h, cd.uItemState)) {
        RECT f = box;
        InflateRect(&f, S(3), S(3));
        Theme_FrameRound(dc, f, info.kind == Kind::Radio ? (f.right - f.left) / 2 : S(5), t.focusRing, std::max(1, S(2)) / 2 + 1);
    }
    const std::wstring text = TextOf(h);
    const COLORREF fg = dis ? t.textDisabled : info.color != CLR_INVALID ? info.color : t.text;
    Theme_Text(dc, text.c_str(), (int)text.size(), RECT{box.right + S(8), rc.top, rc.right, rc.bottom}, fg,
               Theme_Font(info.font, (UINT)dpi), DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
}

BOOL CALLBACK RefreshFontProc(HWND h, LPARAM lp) {
    HWND parent = (HWND)lp;
    if (GetParent(h) != parent) return TRUE;
    if (CtlInfo* i = Info(h)) SendMessageW(h, WM_SETFONT, (WPARAM)Theme_Font(i->font, GetDpiForWindow(parent)), TRUE);
    return TRUE;
}

struct PaintCtx {
    HWND parent;
    HDC dc;
};

BOOL CALLBACK PaintFrameProc(HWND h, LPARAM lp) {
    auto* c = (PaintCtx*)lp;
    if (GetParent(h) != c->parent || !IsWindowVisible(h)) return TRUE;
    CtlInfo* i = Info(h);
    if (!i || !i->hasFrame) return TRUE;
    const ThemeColors& t = Theme();
    const COLORREF edge = i->edge != CLR_INVALID ? i->edge : GetFocus() == h ? t.accent : t.border;
    const COLORREF fill = i->kind == Kind::List ? t.view : t.field;
    Theme_FillRound(c->dc, i->frame, Px(h, ThemeMetrics::kRadiusField), fill, edge);
    return TRUE;
}

}  // namespace

// ───────────────────────────── Contrôles ─────────────────────────────

HWND Dlg_Button(HWND parent, int id, const std::wstring& text, DlgBtn style, bool shield) {
    HWND h = Make(parent, WC_BUTTONW, text, WS_TABSTOP | WS_GROUP | BS_PUSHBUTTON, id, Kind::Button, ThemeFont::Ui);
    if (CtlInfo* i = Info(h)) {
        i->btn = style;
        i->shield = shield;
    }
    return h;
}

void Dlg_SetButtonStyle(HWND button, DlgBtn style) {
    if (CtlInfo* i = Info(button); i && i->btn != style) {
        i->btn = style;
        InvalidateRect(button, nullptr, FALSE);
    }
}

int Dlg_ButtonWidth(HWND button) {
    CtlInfo* i = Info(button);
    const UINT dpi = GetDpiForWindow(button);
    auto S = [dpi](int v) { return MulDiv(v, (int)dpi, 96); };
    const int w = TextWidth(Theme_Font(i ? i->font : ThemeFont::Ui, dpi), TextOf(button)) + S(32) +
                  (i && i->shield ? S(22) : 0);
    return std::max(S(88), w);
}

HWND Dlg_Check(HWND parent, int id, const std::wstring& text, bool checked) {
    HWND h = Make(parent, WC_BUTTONW, text, WS_TABSTOP | BS_AUTOCHECKBOX, id, Kind::Check, ThemeFont::Ui);
    if (h && checked) SendMessageW(h, BM_SETCHECK, BST_CHECKED, 0);
    return h;
}

HWND Dlg_Radio(HWND parent, int id, const std::wstring& text, bool checked, bool group) {
    HWND h = Make(parent, WC_BUTTONW, text, BS_AUTORADIOBUTTON | (group ? WS_GROUP | WS_TABSTOP : 0), id, Kind::Radio,
                  ThemeFont::Ui);
    if (h && checked) SendMessageW(h, BM_SETCHECK, BST_CHECKED, 0);
    return h;
}

HWND Dlg_Label(HWND parent, int id, const std::wstring& text, COLORREF color, ThemeFont font, DWORD style) {
    HWND h = Make(parent, WC_STATICW, text, style | SS_NOPREFIX, id, Kind::Label, font);
    if (CtlInfo* i = Info(h)) i->color = color;
    return h;
}

HWND Dlg_Edit(HWND parent, int id, const std::wstring& text, const std::wstring& cue, DWORD style, ThemeFont font) {
    HWND h = Make(parent, WC_EDITW, text, WS_TABSTOP | style, id, Kind::Field, font);
    if (!h) return nullptr;
    Theme_ApplyControl(h, (style & ES_MULTILINE) ? ThemeCtl::Explorer : ThemeCtl::Edit);
    if (!cue.empty()) SendMessageW(h, EM_SETCUEBANNER, TRUE, (LPARAM)cue.c_str());
    return h;
}

HWND Dlg_Combo(HWND parent, int id) {
    HWND h = Make(parent, WC_COMBOBOXW, L"", WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWNLIST, id, Kind::Combo, ThemeFont::Ui);
    Theme_ApplyControl(h, ThemeCtl::ComboBox);
    return h;
}

HWND Dlg_List(HWND parent, int id, DWORD style, DWORD exStyle) {
    HWND h = Make(parent, WC_LISTVIEWW, L"", WS_TABSTOP | style, id, Kind::List, ThemeFont::Ui);
    if (!h) return nullptr;
    ListView_SetExtendedListViewStyle(h, exStyle);
    Theme_ApplyListView(h, Theme().view);
    return h;
}

HWND Dlg_Progress(HWND parent, int id) { return Make(parent, WC_STATICW, L"", SS_LEFT, id, Kind::Bar, ThemeFont::Ui); }

void Dlg_SetProgress(HWND bar, double fraction, bool paused) {
    CtlInfo* i = Info(bar);
    if (!i || (i->frac == fraction && i->paused == paused)) return;
    i->frac = fraction;
    i->paused = paused;
    InvalidateRect(bar, nullptr, FALSE);
}

void Dlg_SetColor(HWND ctl, COLORREF color) {
    if (CtlInfo* i = Info(ctl); i && i->color != color) {
        i->color = color;
        InvalidateRect(ctl, nullptr, TRUE);
    }
}

void Dlg_SetBackground(HWND ctl, COLORREF bg) {
    if (CtlInfo* i = Info(ctl)) {
        i->bg = bg;
        InvalidateRect(ctl, nullptr, TRUE);
    }
}

void Dlg_SetFieldEdge(HWND ctl, COLORREF edge) {
    CtlInfo* i = Info(ctl);
    if (!i || i->edge == edge) return;
    i->edge = edge;
    if (i->hasFrame) InvalidateRect(GetParent(ctl), &i->frame, FALSE);
}

void Dlg_Place(HWND ctl, int x, int y, int w, int h) {
    CtlInfo* i = Info(ctl);
    if (!i) {
        MoveWindow(ctl, x, y, w, h, TRUE);
        return;
    }
    HWND parent = GetParent(ctl);
    if (i->hasFrame) InvalidateRect(parent, &i->frame, FALSE);
    switch (i->kind) {
        case Kind::Field: {
            i->frame = {x, y, x + w, y + h};
            i->hasFrame = true;
            if (GetWindowLongW(ctl, GWL_STYLE) & ES_MULTILINE) {
                MoveWindow(ctl, x + Px(ctl, 8), y + Px(ctl, 6), std::max(0, w - Px(ctl, 10)), std::max(0, h - Px(ctl, 8)), TRUE);
            } else {
                const int fh = FontHeight(Theme_Font(i->font, GetDpiForWindow(ctl))) + 2;
                MoveWindow(ctl, x + Px(ctl, 10), y + (h - fh) / 2, std::max(0, w - Px(ctl, 20)), fh, TRUE);
            }
            break;
        }
        case Kind::List: {
            i->frame = {x, y, x + w, y + h};
            i->hasFrame = true;
            const int in = Px(ctl, 2);
            MoveWindow(ctl, x + in, y + in, std::max(0, w - 2 * in), std::max(0, h - 2 * in), TRUE);
            break;
        }
        case Kind::Combo: {
            const int drop = Px(ctl, 240);
            MoveWindow(ctl, x, y, w, drop, FALSE);
            RECT r;
            GetWindowRect(ctl, &r);
            MoveWindow(ctl, x, y + (h - (r.bottom - r.top)) / 2, w, drop, TRUE);
            break;
        }
        default: MoveWindow(ctl, x, y, w, h, TRUE); break;
    }
    if (i->hasFrame) InvalidateRect(parent, &i->frame, FALSE);
}

void Dlg_RefreshFonts(HWND parent) { EnumChildWindows(parent, RefreshFontProc, (LPARAM)parent); }

bool Dlg_ThemeMessage(HWND, UINT msg, WPARAM wp, LPARAM lp, LRESULT& result) {
    const ThemeColors& t = Theme();
    switch (msg) {
        case WM_CTLCOLORSTATIC: {
            HDC dc = (HDC)wp;
            CtlInfo* i = Info((HWND)lp);
            if (i && i->kind == Kind::Field) {  // champ en lecture seule
                SetTextColor(dc, t.textHi);
                SetBkColor(dc, t.field);
                result = (LRESULT)Theme_Brush(t.field);
                return true;
            }
            const COLORREF bg = Bg(i);
            SetTextColor(dc, i && i->color != CLR_INVALID ? i->color : t.textDim);
            SetBkColor(dc, bg);
            result = (LRESULT)Theme_Brush(bg);
            return true;
        }
        case WM_CTLCOLOREDIT:
        case WM_CTLCOLORLISTBOX:
            SetTextColor((HDC)wp, t.textHi);
            SetBkColor((HDC)wp, t.field);
            result = (LRESULT)Theme_Brush(t.field);
            return true;
        case WM_CTLCOLORBTN:
            result = (LRESULT)Theme_Brush(Bg(Info((HWND)lp)));
            return true;
        case WM_NOTIFY: {
            auto* n = (NMHDR*)lp;
            if (n->code != NM_CUSTOMDRAW) return false;
            CtlInfo* i = Info(n->hwndFrom);
            if (!i || (i->kind != Kind::Button && i->kind != Kind::Check && i->kind != Kind::Radio)) return false;
            auto* cd = (NMCUSTOMDRAW*)lp;
            if (cd->dwDrawStage == CDDS_PREPAINT) {
                if (i->kind == Kind::Button) PaintPush(n->hwndFrom, *i, *cd);
                else PaintCheck(n->hwndFrom, *i, *cd);
                result = CDRF_SKIPDEFAULT;
            } else {
                result = CDRF_DODEFAULT;
            }
            return true;
        }
    }
    return false;
}

void Dlg_PaintFrames(HWND parent, HDC dc) {
    PaintCtx c{parent, dc};
    EnumChildWindows(parent, PaintFrameProc, (LPARAM)&c);
}

// ───────────────────────────── Dessin ─────────────────────────────

void Dlg_PaintBar(HDC dc, const RECT& r, double fraction, bool paused, COLORREF track) {
    const int h = r.bottom - r.top, w = r.right - r.left;
    if (h <= 0 || w <= 0) return;
    Theme_FillRound(dc, r, h / 2, track);
    if (fraction <= 0) return;
    RECT f = r;
    f.right = r.left + std::max(h, (int)(std::min(fraction, 1.0) * w + 0.5));
    Theme_FillRound(dc, f, h / 2, paused ? Theme().warn : Theme().accentHi);
}

void Dlg_PaintCheckBox(HDC dc, const RECT& box, bool checked, bool radio, bool enabled, bool hot) {
    const ThemeColors& t = Theme();
    const int sz = box.right - box.left;
    const int radius = radio ? sz / 2 : std::max(2, sz * 3 / 13);
    if (checked) {
        Theme_FillRound(dc, box, radius, enabled ? t.accent : t.textDisabled);
        if (radio) {
            RECT dot = box;
            const int in = sz * 4 / 13 + 1;
            InflateRect(&dot, -in, -in);
            Theme_FillRound(dc, dot, (dot.right - dot.left) / 2, t.textHi);
        } else {
            Glyph_Draw(dc, Glyph::Check, box, t.textHi, sz);
        }
    } else {
        Theme_FillRound(dc, box, radius, t.field, !enabled ? t.textDisabled : hot ? t.textDim : t.textFaint);
    }
}

void Dlg_FrameDashed(HDC dc, const RECT& r, int radiusPx, COLORREF color) {
    LOGBRUSH lb{BS_SOLID, color, 0};
    const DWORD dash[2] = {3, 3};
    HPEN pen = ExtCreatePen(PS_COSMETIC | PS_USERSTYLE, 1, &lb, 2, dash);
    HGDIOBJ op = SelectObject(dc, pen), ob = SelectObject(dc, GetStockObject(NULL_BRUSH));
    RoundRect(dc, r.left, r.top, r.right, r.bottom, 2 * radiusPx, 2 * radiusPx);
    SelectObject(dc, ob);
    SelectObject(dc, op);
    DeleteObject(pen);
}

void Dlg_PaintBadge(HDC dc, const RECT& r, Glyph g, COLORREF bg, COLORREF fg) {
    const int w = r.right - r.left;
    Theme_FillRound(dc, r, std::max(2, w / 5), bg);
    Glyph_Draw(dc, g, r, fg, w / 2);
}

// ───────────────────────────── Cadre de dialogue ─────────────────────────────

namespace {

constexpr const wchar_t* kClass = L"FastExplorerDialog";
constexpr DWORD kExStyle = WS_EX_DLGMODALFRAME | WS_EX_CONTROLPARENT;

DWORD FrameStyle(bool resizable) {
    return WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_CLIPCHILDREN | (resizable ? WS_THICKFRAME : 0);
}

bool IsDroppedCombo(HWND h) {
    wchar_t cls[32] = {};
    return h && GetClassNameW(h, cls, 32) && _wcsicmp(cls, WC_COMBOBOXW) == 0 && SendMessageW(h, CB_GETDROPPEDSTATE, 0, 0);
}

}  // namespace

int Dlg::Run(HWND owner, const std::wstring& title, int clientWidth96, int clientHeight96) {
    HINSTANCE inst = GetModuleHandleW(nullptr);
    WNDCLASSEXW wc{sizeof wc};
    if (!GetClassInfoExW(inst, kClass, &wc)) {
        wc.lpfnWndProc = Proc;
        wc.hInstance = inst;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = kClass;
        RegisterClassExW(&wc);
    }
    owner_ = owner;
    dpi_ = owner ? GetDpiForWindow(owner) : GetDpiForSystem();
    if (!dpi_) dpi_ = 96;
    const DWORD style = FrameStyle(resizable);
    RECT r{0, 0, S(clientWidth96), S(clientHeight96)};
    AdjustWindowRectExForDpi(&r, style, FALSE, kExStyle, dpi_);
    const int w = r.right - r.left, h = r.bottom - r.top;
    RECT o{};
    MONITORINFO mi{sizeof mi};
    GetMonitorInfoW(owner ? MonitorFromWindow(owner, MONITOR_DEFAULTTONEAREST) : MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY),
                    &mi);
    if (!owner || !GetWindowRect(owner, &o)) o = mi.rcWork;
    const RECT& wa = mi.rcWork;
    const int x = std::clamp((int)(o.left + o.right - w) / 2, (int)wa.left, std::max((int)wa.left, (int)wa.right - w));
    const int y = std::clamp((int)(o.top + o.bottom - h) / 2, (int)wa.top, std::max((int)wa.top, (int)wa.bottom - h));
    CreateWindowExW(kExStyle, kClass, title.c_str(), style, x, y, w, h, owner, nullptr, inst, this);
    if (!hwnd_) return 0;
    dpi_ = GetDpiForWindow(hwnd_);
    Theme_ApplyWindow(hwnd_);
    if (onInit) onInit(*this);
    LayoutAll();

    const bool ownerWasEnabled = owner && IsWindowEnabled(owner);
    if (ownerWasEnabled) EnableWindow(owner, FALSE);
    ShowWindow(hwnd_, SW_SHOW);
    SetForegroundWindow(hwnd_);
    SendMessageW(hwnd_, WM_CHANGEUISTATE, MAKEWPARAM(UIS_INITIALIZE, 0), 0);
    HWND focus = initialFocus ? initialFocus : defId_ ? GetDlgItem(hwnd_, defId_) : nullptr;
    if (!focus || !IsWindowEnabled(focus)) focus = GetNextDlgTabItem(hwnd_, nullptr, FALSE);
    if (focus) {
        SetFocus(focus);
        wchar_t cls[16] = {};
        if (GetClassNameW(focus, cls, 16) && _wcsicmp(cls, WC_EDITW) == 0) SendMessageW(focus, EM_SETSEL, 0, -1);
    }

    MSG m{};
    bool quit = false;
    while (!done_) {
        const BOOL got = GetMessageW(&m, nullptr, 0, 0);
        if (got <= 0) {
            quit = got == 0;
            break;
        }
        // Échap : annuler, même depuis une zone de texte multiligne (sauf liste déroulante ouverte).
        if (m.message == WM_KEYDOWN && m.wParam == VK_ESCAPE && (m.hwnd == hwnd_ || IsChild(hwnd_, m.hwnd)) &&
            !IsDroppedCombo(GetFocus())) {
            SendMessageW(hwnd_, WM_COMMAND, MAKEWPARAM(IDCANCEL, BN_CLICKED), 0);
            continue;
        }
        if (IsDialogMessageW(hwnd_, &m)) continue;
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    if (ownerWasEnabled) EnableWindow(owner, TRUE);  // avant la destruction : l'activation revient au propriétaire
    DestroyWindow(hwnd_);
    hwnd_ = nullptr;
    if (quit) PostQuitMessage((int)m.wParam);
    return done_ ? code_ : 0;
}

void Dlg::End(int code) {
    code_ = code;
    done_ = true;
    PostMessageW(hwnd_, WM_NULL, 0, 0);  // réveille la boucle
}

HWND Dlg::FooterButton(int id, const std::wstring& text, DlgBtn style, bool isDefault, bool shield) {
    HWND b = Dlg_Button(hwnd_, id, text, style, shield);
    footerBtns_.push_back(b);
    if (isDefault) defId_ = id;
    return b;
}

HWND Dlg::FooterText(int id) {
    footerText_ = Dlg_Label(hwnd_, id, L"", Theme().textDim, ThemeFont::Ui, SS_LEFT | SS_ENDELLIPSIS | SS_CENTERIMAGE);
    return footerText_;
}

RECT Dlg::Body() const {
    RECT rc{};
    GetClientRect(hwnd_, &rc);
    return {S(16), S(16), rc.right - S(16), rc.bottom - FooterHeight() - S(16)};
}

RECT Dlg::FooterLeft() const {
    RECT rc{};
    GetClientRect(hwnd_, &rc);
    // Sous le filet du pied.
    return {S(16), rc.bottom - FooterHeight() + std::max(1, S(1)) + 1, std::max((int)S(16), footerRight_ - S(12)), rc.bottom};
}

void Dlg::SetClientSize(int w, int h) {
    const DWORD style = (DWORD)GetWindowLongW(hwnd_, GWL_STYLE);
    RECT r{0, 0, w, h};
    AdjustWindowRectExForDpi(&r, style, FALSE, kExStyle, dpi_);
    const int ww = r.right - r.left, wh = r.bottom - r.top;
    RECT cur;
    GetWindowRect(hwnd_, &cur);
    MONITORINFO mi{sizeof mi};
    GetMonitorInfoW(MonitorFromWindow(hwnd_, MONITOR_DEFAULTTONEAREST), &mi);
    const RECT& wa = mi.rcWork;
    const int x = std::clamp((int)(cur.left + cur.right - ww) / 2, (int)wa.left, std::max((int)wa.left, (int)wa.right - ww));
    const int y = std::clamp((int)(cur.top + cur.bottom - wh) / 2, (int)wa.top, std::max((int)wa.top, (int)wa.bottom - wh));
    SetWindowPos(hwnd_, nullptr, x, y, ww, wh, SWP_NOZORDER | SWP_NOACTIVATE);
}

void Dlg::LayoutAll() {
    if (!hwnd_) return;
    RECT rc;
    GetClientRect(hwnd_, &rc);
    footerRight_ = rc.right - S(16);
    if (footer_) {
        const int fy = rc.bottom - FooterHeight(), bh = S(30);
        int x = rc.right - S(16);
        for (auto it = footerBtns_.rbegin(); it != footerBtns_.rend(); ++it) {
            const int w = Dlg_ButtonWidth(*it);
            x -= w;
            MoveWindow(*it, x, fy + (FooterHeight() - bh) / 2, w, bh, TRUE);
            x -= S(8);
        }
        footerRight_ = x + S(8);
        if (footerText_) {
            const RECT fl = FooterLeft();
            MoveWindow(footerText_, fl.left, fl.top, std::max(0, (int)(fl.right - fl.left)), fl.bottom - fl.top, TRUE);
        }
    }
    if (onLayout) onLayout(*this, Body());
    InvalidateRect(hwnd_, nullptr, FALSE);
}

LRESULT CALLBACK Dlg::Proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_NCCREATE) {
        auto* d = (Dlg*)((CREATESTRUCTW*)lp)->lpCreateParams;
        d->hwnd_ = h;
        SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR)d);
    }
    auto* d = (Dlg*)GetWindowLongPtrW(h, GWLP_USERDATA);
    if (!d || msg == WM_NCDESTROY) {
        if (msg == WM_NCDESTROY) SetWindowLongPtrW(h, GWLP_USERDATA, 0);
        return DefWindowProcW(h, msg, wp, lp);
    }
    return d->Handle(msg, wp, lp);
}

LRESULT Dlg::Handle(UINT msg, WPARAM wp, LPARAM lp) {
    LRESULT res = 0;
    if (Dlg_ThemeMessage(hwnd_, msg, wp, lp, res)) return res;
    if (onMessage && onMessage(*this, msg, wp, lp, res)) return res;
    switch (msg) {
        case WM_ERASEBKGND: return 1;
        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC dc = BeginPaint(hwnd_, &ps);
            RECT rc;
            GetClientRect(hwnd_, &rc);
            HDC mem = CreateCompatibleDC(dc);
            HBITMAP bmp = CreateCompatibleBitmap(dc, std::max(1, (int)rc.right), std::max(1, (int)rc.bottom));
            HGDIOBJ old = SelectObject(mem, bmp);
            const ThemeColors& t = Theme();
            Theme_Fill(mem, rc, t.window);
            if (footer_) {
                const RECT line{0, rc.bottom - FooterHeight(), rc.right, rc.bottom - FooterHeight() + std::max(1, S(1))};
                Theme_Fill(mem, line, t.border);
            }
            Dlg_PaintFrames(hwnd_, mem);
            if (onPaint) onPaint(*this, mem, rc);
            BitBlt(dc, ps.rcPaint.left, ps.rcPaint.top, ps.rcPaint.right - ps.rcPaint.left, ps.rcPaint.bottom - ps.rcPaint.top,
                   mem, ps.rcPaint.left, ps.rcPaint.top, SRCCOPY);
            SelectObject(mem, old);
            DeleteObject(bmp);
            DeleteDC(mem);
            EndPaint(hwnd_, &ps);
            return 0;
        }
        case WM_SIZE: LayoutAll(); return 0;
        case WM_GETMINMAXINFO:
            if (minWidth96 || minHeight96) {
                RECT r{0, 0, S(minWidth96), S(minHeight96)};
                AdjustWindowRectExForDpi(&r, (DWORD)GetWindowLongW(hwnd_, GWL_STYLE), FALSE, kExStyle, dpi_);
                ((MINMAXINFO*)lp)->ptMinTrackSize = {r.right - r.left, r.bottom - r.top};
                return 0;
            }
            break;
        case WM_DPICHANGED: {
            dpi_ = HIWORD(wp);
            Dlg_RefreshFonts(hwnd_);
            const RECT* r = (const RECT*)lp;
            SetWindowPos(hwnd_, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
            LayoutAll();
            return 0;
        }
        case DM_GETDEFID: return defId_ ? MAKELRESULT(defId_, DC_HASDEFID) : 0;
        case WM_COMMAND:
            if (onCommand && onCommand(*this, LOWORD(wp), HIWORD(wp), (HWND)lp)) return 0;
            if (LOWORD(wp) == IDCANCEL) End(cancelId);
            return 0;
        case WM_NOTIFY:
            if (onNotify && onNotify(*this, (NMHDR*)lp, res)) return res;
            break;
        case WM_CLOSE: SendMessageW(hwnd_, WM_COMMAND, MAKEWPARAM(IDCANCEL, BN_CLICKED), 0); return 0;
    }
    return DefWindowProcW(hwnd_, msg, wp, lp);
}

// ───────────────────────────── Question ─────────────────────────────

int Dlg_Ask(HWND owner, DlgAsk& spec) {
    Dlg d;
    d.cancelId = spec.cancelId;
    const int def = spec.defaultId ? spec.defaultId : spec.buttons.empty() ? 0 : spec.buttons.front().id;
    bool footer = false;
    for (const auto& b : spec.buttons) footer = footer || b.style != DlgBtn::Link;
    if (!footer) d.NoFooter();

    std::vector<HWND> links, radios, checks;
    RECT badge{}, instr{}, text{};
    constexpr UINT kText = DT_WORDBREAK | DT_EDITCONTROL | DT_EXPANDTABS;

    // Mise en page : renvoie la hauteur du client ; place les contrôles si place.
    auto compute = [&](Dlg& d, bool place) {
        RECT rc;
        GetClientRect(d.Hwnd(), &rc);
        const int pad = d.S(20);
        int x0 = pad;
        badge = {};
        if (spec.icon != DlgIcon::None) {
            badge = {pad, pad, pad + d.S(40), pad + d.S(40)};
            x0 = badge.right + d.S(16);
        }
        const int right = rc.right - pad;
        HDC dc = GetDC(d.Hwnd());
        auto measure = [&](const std::wstring& s, ThemeFont f, int top) {
            RECT r{x0, top, right, top};
            HGDIOBJ old = SelectObject(dc, d.Font(f));
            DrawTextW(dc, s.c_str(), (int)s.size(), &r, kText | DT_CALCRECT | DT_NOPREFIX);
            SelectObject(dc, old);
            r.right = right;
            return r;
        };
        int y = pad + (spec.icon != DlgIcon::None ? d.S(2) : 0);
        instr = text = {};
        if (!spec.instruction.empty()) {
            instr = measure(spec.instruction, ThemeFont::Title, y);
            y = instr.bottom + d.S(8);
        }
        if (!spec.text.empty()) {
            text = measure(spec.text, ThemeFont::Ui, y);
            y = text.bottom;
        }
        ReleaseDC(d.Hwnd(), dc);
        if (spec.icon != DlgIcon::None) y = std::max(y, (int)badge.bottom);
        size_t li = 0;
        for (const auto& b : spec.buttons) {
            if (b.style != DlgBtn::Link) continue;
            y += li ? d.S(8) : d.S(16);
            const int h = std::max(d.S(40), LinkTextHeight(b.label, right - x0, b.shield, d.Dpi()) + d.S(24));
            if (place && li < links.size()) Dlg_Place(links[li], x0, y, right - x0, h);
            y += h;
            ++li;
        }
        if (!radios.empty()) y += d.S(12);
        for (HWND r : radios) {
            if (place) Dlg_Place(r, x0, y, right - x0, d.S(26));
            y += d.S(26);
        }
        if (!checks.empty()) y += d.S(10);
        for (HWND c : checks) {
            if (place) Dlg_Place(c, x0, y, right - x0, d.S(26));
            y += d.S(26);
        }
        return y + pad + d.FooterHeight();
    };

    d.onInit = [&](Dlg& d) {
        for (const auto& b : spec.buttons)
            if (b.style == DlgBtn::Link) links.push_back(Dlg_Button(d.Hwnd(), b.id, b.label, DlgBtn::Link, b.shield));
        const int firstRadio = spec.radios.empty() ? 0 : spec.radios.front().id;
        for (size_t i = 0; i < spec.radios.size(); ++i)
            radios.push_back(Dlg_Radio(d.Hwnd(), spec.radios[i].id, spec.radios[i].label,
                                       spec.radios[i].id == (spec.radio ? spec.radio : firstRadio), i == 0));
        for (size_t i = 0; i < spec.checks.size(); ++i) {
            HWND c = Dlg_Check(d.Hwnd(), spec.checks[i].id, spec.checks[i].label, spec.checks[i].checked);
            if (i == 0) SetWindowLongW(c, GWL_STYLE, GetWindowLongW(c, GWL_STYLE) | WS_GROUP);
            checks.push_back(c);
        }
        for (const auto& b : spec.buttons)
            if (b.style != DlgBtn::Link) d.FooterButton(b.id, b.label, b.style, b.id == def, b.shield);
        d.SetDefault(def);
        RECT rc;
        GetClientRect(d.Hwnd(), &rc);
        d.SetClientSize(rc.right, compute(d, false));
    };
    d.onLayout = [&](Dlg& d, const RECT&) { compute(d, true); };
    d.onPaint = [&](Dlg& d, HDC dc, const RECT&) {
        const ThemeColors& t = Theme();
        switch (spec.icon) {
            case DlgIcon::Info: Dlg_PaintBadge(dc, badge, Glyph::Info, t.infoBg, t.accentText); break;
            case DlgIcon::Warning: Dlg_PaintBadge(dc, badge, Glyph::Warning, t.warnBg, t.warn); break;
            case DlgIcon::Danger: Dlg_PaintBadge(dc, badge, Glyph::Delete, t.dangerBg, t.danger); break;
            case DlgIcon::None: break;
        }
        if (!spec.instruction.empty())
            Theme_Text(dc, spec.instruction.c_str(), (int)spec.instruction.size(), instr, t.textHi, d.Font(ThemeFont::Title), kText);
        if (!spec.text.empty())
            Theme_Text(dc, spec.text.c_str(), (int)spec.text.size(), text, t.textMid, d.Font(ThemeFont::Ui), kText);
    };
    auto collect = [&] {
        for (size_t i = 0; i < radios.size(); ++i)
            if (SendMessageW(radios[i], BM_GETCHECK, 0, 0) == BST_CHECKED) spec.radio = spec.radios[i].id;
        for (size_t i = 0; i < checks.size(); ++i) spec.checks[i].checked = SendMessageW(checks[i], BM_GETCHECK, 0, 0) == BST_CHECKED;
    };
    d.onCommand = [&](Dlg& d, int id, int, HWND) {
        const bool isButton =
            std::any_of(spec.buttons.begin(), spec.buttons.end(), [id](const DlgAskButton& b) { return b.id == id; });
        if (!isButton && id != IDCANCEL) return false;
        collect();
        d.End(isButton ? id : spec.cancelId);
        return true;
    };
    return d.Run(owner, spec.title, spec.width96, 200);
}
