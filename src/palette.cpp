#include "palette.h"

#include "glyphs.h"
#include "theme.h"

#include <commctrl.h>
#include <windowsx.h>

#include <algorithm>

namespace {

constexpr wchar_t kKeysKey[] = L"Software\\FastExplorer\\Keys";

int Px(HWND h, int v) { return MulDiv(v, (int)GetDpiForWindow(h), 96); }

// « Blanc x % » posé sur un fond (textHi tient lieu de blanc : aucune couleur en dur).
COLORREF White(int pct, COLORREF bg) { return Theme_Blend(Theme().textHi, bg, pct * 255 / 100); }

// Position de `word` dans `text` (sans casse ni accents), -1 si absent ; *len : longueur trouvée.
int FindWord(const std::wstring& text, const std::wstring& word, int* len = nullptr) {
    int found = 0;
    const int at = FindNLSStringEx(LOCALE_NAME_USER_DEFAULT, FIND_FROMSTART | LINGUISTIC_IGNORECASE | LINGUISTIC_IGNOREDIACRITIC,
                                   text.c_str(), (int)text.size(), word.c_str(), (int)word.size(), &found, nullptr, nullptr, 0);
    if (len) *len = found;
    return at;
}

std::wstring KeyName(UINT vk) {
    switch (vk) {
        case VK_RETURN: return L"Entrée";
        case VK_DELETE: return L"Suppr";
        case VK_BACK: return L"Retour arrière";
        case VK_SPACE: return L"Espace";
        case VK_ESCAPE: return L"Échap";
        case VK_TAB: return L"Tab";
        case VK_LEFT: return L"←";
        case VK_RIGHT: return L"→";
        case VK_UP: return L"↑";
        case VK_DOWN: return L"↓";
        case VK_PRIOR: return L"Page préc.";
        case VK_NEXT: return L"Page suiv.";
        case VK_HOME: return L"Début";
        case VK_END: return L"Fin";
        case VK_INSERT: return L"Inser";
    }
    if (vk >= VK_F1 && vk <= VK_F24) return L"F" + std::to_wstring(vk - VK_F1 + 1);
    if ((vk >= '0' && vk <= '9') || (vk >= 'A' && vk <= 'Z')) return std::wstring(1, (wchar_t)vk);
    if (vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9) return L"Pavé " + std::to_wstring(vk - VK_NUMPAD0);
    // Autres touches : le caractère de la disposition du clavier (« ù », « ² »…).
    const UINT ch = MapVirtualKeyW(vk, MAPVK_VK_TO_CHAR) & 0xFFFF;
    if (ch > 32) return std::wstring(1, (wchar_t)towupper((wint_t)ch));
    wchar_t name[64] = {};
    const UINT sc = MapVirtualKeyW(vk, MAPVK_VK_TO_VSC);
    if (sc && GetKeyNameTextW((LONG)(sc << 16), name, 64) > 0) return name;
    return L"#" + std::to_wstring(vk);
}

int TextWidth(HDC dc, HFONT f, const std::wstring& t) {
    HGDIOBJ old = SelectObject(dc, f);
    SIZE sz{};
    GetTextExtentPoint32W(dc, t.c_str(), (int)t.size(), &sz);
    SelectObject(dc, old);
    return sz.cx;
}

// Pastille (raccourci, « Échap ») : contour arrondi 4 px, texte centré. Renvoie sa largeur.
// right : x = bord droit (alignée à droite) sinon x = bord gauche.
int Pill(HDC dc, HWND ref, int x, const RECT& row, const std::wstring& t, COLORREF fg, COLORREF edge, bool right) {
    HFONT f = Theme_Font(ThemeFont::Small, GetDpiForWindow(ref));
    const int w = TextWidth(dc, f, t) + Px(ref, 12), h = Px(ref, 20);
    const int y = row.top + (row.bottom - row.top - h) / 2;
    const RECT r{right ? x - w : x, y, right ? x : x + w, y + h};
    Theme_FrameRound(dc, r, Px(ref, 4), edge);
    Theme_Text(dc, t.c_str(), (int)t.size(), r, fg, f, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    return w;
}

// ───────────────────────────── Palette ─────────────────────────────

// Mesures (px à 96 ppp) de la maquette « rofi ».
constexpr int kPalW = 640, kPalPad = 10, kInputH = 44, kRowH = 44, kHeadH = 28, kFootH = 30, kVisibleRows = 9;

struct PalRow {
    int item = -1;               // index dans items ; -1 : titre de section
    const wchar_t* title = nullptr;
    int y = 0, h = 0;            // position dans la liste (avant défilement)
};

struct PaletteState {
    HWND wnd = nullptr, edit = nullptr;
    std::vector<PaletteItem> items;
    std::map<std::wstring, KeyChord> keys;
    std::vector<PalRow> rows;  // dans l'ordre affiché
    std::wstring query;
    int sel = -1;              // ligne active (index dans rows)
    int scroll = 0, total = 0; // défilement et hauteur totale de la liste (px)
    int results = 0;
    int chosen = -1;
    bool done = false;
    HFONT italic = nullptr;    // catégorie (créée ici, détruite à la fermeture)
};
PaletteState* g_pal = nullptr;

std::wstring KeysOf(const PaletteState& s, const PaletteItem& it) {
    if (auto k = s.keys.find(it.id); k != s.keys.end() && k->second) return Chord_Text(k->second);
    return it.keys;
}

constexpr wchar_t kSep[] = L" ▸ ";
constexpr wchar_t kGo[] = L"Aller ▸ ";

bool IsFolder(const PaletteItem& it) { return it.id.rfind(kGo, 0) == 0; }

// « Afficher ▸ Détails » : libellé « Détails », catégorie « Afficher ».
void Split(const std::wstring& id, std::wstring& label, std::wstring& cat) {
    const size_t at = id.rfind(kSep);
    if (at == std::wstring::npos) {
        label = id;
        cat.clear();
    } else {
        label = id.substr(at + wcslen(kSep));
        cat = id.substr(0, at);
    }
}

Glyph GlyphOf(const PaletteItem& it) {
    const std::wstring& id = it.id;
    auto starts = [&](const wchar_t* p) { return id.rfind(p, 0) == 0; };
    static const std::pair<const wchar_t*, Glyph> exact[] = {
        {L"Aller ▸ Précédent", Glyph::Back},       {L"Aller ▸ Suivant", Glyph::Forward},
        {L"Aller ▸ Dossier parent", Glyph::Up},    {L"Aller ▸ Accueil", Glyph::Home},
        {L"Aller ▸ Ce PC", Glyph::Drive},          {L"Aller ▸ Réseau", Glyph::Network},
        {L"Aller ▸ Corbeille", Glyph::Trash},      {L"Aller ▸ Galerie", Glyph::Gallery},
        {L"Aller ▸ Linux", Glyph::Linux},          {L"Aller ▸ Bureau", Glyph::Desktop},
        {L"Aller ▸ Téléchargements", Glyph::Download}, {L"Aller ▸ Documents", Glyph::Documents},
        {L"Aller ▸ Images", Glyph::Image},         {L"Actualiser", Glyph::Refresh},
        {L"Rechercher", Glyph::Search},            {L"Couper", Glyph::Cut},
        {L"Copier", Glyph::Copy},                  {L"Coller", Glyph::Paste},
        {L"Fermer l'onglet", Glyph::Close},        {L"Historique des adresses", Glyph::Queue},
        {L"Plein écran", Glyph::Desktop},          {L"Modifier l'adresse", Glyph::Rename},
    };
    for (const auto& [t, g] : exact)
        if (id == t) return g;
    if (starts(kGo)) return Glyph::Folder;
    if (starts(L"Renommer")) return Glyph::Rename;
    if (starts(L"Supprimer")) return Glyph::Delete;
    if (starts(L"Nouve")) return Glyph::Plus;  // Nouveau ▸, Nouvel onglet, Nouvelle fenêtre
    if (starts(L"Afficher ▸")) return Glyph::ViewDetails;
    if (starts(L"Trier par ▸")) return Glyph::Sort;
    if (starts(L"Regrouper par ▸")) return Glyph::ViewList;
    if (starts(L"Git ▸")) return Glyph::Branch;
    return Glyph::Lightning;
}

struct PalLayout {
    RECT input{}, list{}, foot{};
};

PalLayout PalAreas(HWND h) {
    RECT rc;
    GetClientRect(h, &rc);
    const int p = Px(h, kPalPad);
    PalLayout l;
    l.input = {p, p, rc.right - p, p + Px(h, kInputH)};
    l.foot = {p, rc.bottom - p - Px(h, kFootH), rc.right - p, rc.bottom - p};
    l.list = {p, l.input.bottom + Px(h, 4), rc.right - p, l.foot.top};
    return l;
}

void EnsureVisible(PaletteState& s) {
    if (s.sel < 0 || s.sel >= (int)s.rows.size()) return;
    const PalLayout l = PalAreas(s.wnd);
    const int viewH = l.list.bottom - l.list.top;
    const PalRow& r = s.rows[s.sel];
    int top = r.y;
    // Titre de section juste au-dessus : visible avec sa première ligne.
    if (s.sel > 0 && s.rows[s.sel - 1].item < 0) top = s.rows[s.sel - 1].y;
    if (top < s.scroll) s.scroll = top;
    if (r.y + r.h > s.scroll + viewH) s.scroll = r.y + r.h - viewH;
    s.scroll = std::clamp(s.scroll, 0, std::max(0, s.total - viewH));
}

void Filter(PaletteState& s) {
    wchar_t buf[256] = {};
    GetWindowTextW(s.edit, buf, 256);
    s.query = buf;
    std::vector<std::pair<int, size_t>> scored;
    for (size_t i = 0; i < s.items.size(); ++i)
        if (const int sc = Palette_Score(s.query, s.items[i].id); sc >= 0) scored.push_back({sc, i});
    std::stable_sort(scored.begin(), scored.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    // Deux sections (commandes, dossiers) quand les deux sont présentes ; celle du meilleur résultat d'abord.
    std::vector<size_t> cmds, dirs;
    for (const auto& x : scored) (IsFolder(s.items[x.second]) ? dirs : cmds).push_back(x.second);
    const bool sections = !cmds.empty() && !dirs.empty();
    const bool dirsFirst = sections && IsFolder(s.items[scored.front().second]);
    const int rowH = Px(s.wnd, kRowH), headH = Px(s.wnd, kHeadH);
    s.rows.clear();
    int y = 0;
    auto section = [&](const wchar_t* title, const std::vector<size_t>& v) {
        if (v.empty()) return;
        if (sections) {
            s.rows.push_back({-1, title, y, headH});
            y += headH;
        }
        for (size_t i : v) {
            s.rows.push_back({(int)i, nullptr, y, rowH});
            y += rowH;
        }
    };
    if (dirsFirst) section(L"DOSSIERS", dirs), section(L"COMMANDES", cmds);
    else section(L"COMMANDES", cmds), section(L"DOSSIERS", dirs);
    s.total = y;
    s.results = (int)scored.size();
    s.scroll = 0;
    // Première commande disponible active.
    s.sel = -1;
    for (int k = 0; k < (int)s.rows.size() && s.sel < 0; ++k)
        if (s.rows[k].item >= 0 && !s.items[s.rows[k].item].disabled) s.sel = k;
    if (s.sel < 0)
        for (int k = 0; k < (int)s.rows.size() && s.sel < 0; ++k)
            if (s.rows[k].item >= 0) s.sel = k;
    EnsureVisible(s);
    InvalidateRect(s.wnd, nullptr, FALSE);
}

// Déplace la ligne active de `step` lignes de résultats (les titres sont sautés).
void Move(PaletteState& s, int step) {
    std::vector<int> items;
    int at = -1;
    for (int k = 0; k < (int)s.rows.size(); ++k)
        if (s.rows[k].item >= 0) {
            if (k == s.sel) at = (int)items.size();
            items.push_back(k);
        }
    if (items.empty()) return;
    at = std::clamp(at < 0 ? 0 : at + step, 0, (int)items.size() - 1);
    s.sel = items[at];
    EnsureVisible(s);
    InvalidateRect(s.wnd, nullptr, FALSE);
}

void Choose(PaletteState& s) {
    if (s.sel < 0 || s.sel >= (int)s.rows.size()) return;
    const int i = s.rows[s.sel].item;
    if (i < 0 || s.items[i].disabled) return;
    s.chosen = i;
    s.done = true;
}

int RowAt(PaletteState& s, int y) {
    const PalLayout l = PalAreas(s.wnd);
    if (y < l.list.top || y >= l.list.bottom) return -1;
    const int ly = y - l.list.top + s.scroll;
    for (int k = 0; k < (int)s.rows.size(); ++k)
        if (ly >= s.rows[k].y && ly < s.rows[k].y + s.rows[k].h) return s.rows[k].item >= 0 ? k : -1;
    return -1;
}

// Texte avec les parties trouvées par la recherche en accent ; renvoie le x atteint.
int DrawMatched(HDC dc, const std::wstring& text, const std::wstring& query, int x, const RECT& clip, HFONT f,
                COLORREF fg, COLORREF hi) {
    std::vector<char> mark(text.size(), 0);
    for (size_t i = 0; i < query.size();) {
        while (i < query.size() && iswspace(query[i])) ++i;
        size_t j = i;
        while (j < query.size() && !iswspace(query[j])) ++j;
        if (j > i) {
            int len = 0;
            const int at = FindWord(text, query.substr(i, j - i), &len);
            for (int k = std::max(0, at); at >= 0 && k < at + len && k < (int)text.size(); ++k) mark[k] = 1;
        }
        i = j;
    }
    HGDIOBJ old = SelectObject(dc, f);
    SetBkMode(dc, TRANSPARENT);
    TEXTMETRICW tm{};
    GetTextMetricsW(dc, &tm);
    const int y = clip.top + (clip.bottom - clip.top - tm.tmHeight) / 2;
    for (size_t a = 0; a < text.size() && x < clip.right;) {
        size_t b = a;
        while (b < text.size() && mark[b] == mark[a]) ++b;
        SetTextColor(dc, mark[a] ? hi : fg);
        ExtTextOutW(dc, x, y, ETO_CLIPPED, &clip, text.c_str() + a, (UINT)(b - a), nullptr);
        SIZE sz{};
        GetTextExtentPoint32W(dc, text.c_str() + a, (int)(b - a), &sz);
        x += sz.cx;
        a = b;
    }
    SelectObject(dc, old);
    return x;
}

void PaintPalette(PaletteState& s, HDC dc) {
    const ThemeColors& t = Theme();
    HWND h = s.wnd;
    const UINT dpi = GetDpiForWindow(h);
    RECT rc;
    GetClientRect(h, &rc);
    Theme_Fill(dc, rc, t.popup);
    Theme_FrameRound(dc, rc, Px(h, ThemeMetrics::kRadiusWindow), White(20, t.popup), Px(h, 2));
    const PalLayout l = PalAreas(h);
    // Ligne de saisie : invite, pastille « Échap », filet.
    HFONT large = Theme_Font(ThemeFont::Large, dpi);
    RECT pr{l.input.left + Px(h, 10), l.input.top, l.input.left + Px(h, 30), l.input.bottom};
    Theme_Text(dc, L">", 1, pr, t.accentHi, large, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    Pill(dc, h, l.input.right - Px(h, 8), l.input, L"Échap", t.textDim, White(10, t.popup), true);
    Theme_Fill(dc, RECT{l.input.left, l.input.bottom - 1, l.input.right, l.input.bottom}, t.border);
    // Résultats.
    const int save = SaveDC(dc);
    IntersectClipRect(dc, l.list.left, l.list.top, l.list.right, l.list.bottom);
    HFONT ui = Theme_Font(ThemeFont::Ui, dpi), caps = Theme_Font(ThemeFont::Caps, dpi);
    const int viewH = l.list.bottom - l.list.top;
    const bool bar = s.total > viewH;
    const int right = l.list.right - (bar ? Px(h, 8) : 0);
    for (int k = 0; k < (int)s.rows.size(); ++k) {
        const PalRow& row = s.rows[k];
        const int y = l.list.top + row.y - s.scroll;
        if (y + row.h <= l.list.top || y >= l.list.bottom) continue;
        RECT r{l.list.left, y, right, y + row.h};
        if (row.item < 0) {
            RECT tr{r.left + Px(h, 12), r.top + Px(h, 6), r.right, r.bottom};
            Theme_Text(dc, row.title, -1, tr, t.textFaint, caps, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
            continue;
        }
        const PaletteItem& it = s.items[row.item];
        const bool active = k == s.sel;
        if (active) {
            Theme_FillRound(dc, r, Px(h, ThemeMetrics::kRadiusRow), White(6, t.popup));
            Theme_Fill(dc, RECT{r.left, r.top + Px(h, 10), r.left + Px(h, 2), r.bottom - Px(h, 10)}, t.accentHi);
        }
        const int pad = Px(h, 14);
        RECT gr{r.left + pad, r.top, r.left + pad + Px(h, 16), r.bottom};
        const COLORREF gc = it.disabled ? t.textDisabled : it.checked ? t.accentHi : active ? t.accentText : t.textMid;
        Glyph_Draw(dc, it.checked ? Glyph::Check : GlyphOf(it), gr, gc, Px(h, 16));
        // Raccourci à droite, puis le libellé dans la place restante.
        int textRight = r.right - Px(h, 10);
        const std::wstring keys = KeysOf(s, it);
        if (!keys.empty())
            textRight -= Pill(dc, h, textRight, r, keys, t.textDim, White(10, t.popup), true) + Px(h, 12);
        std::wstring label, cat;
        Split(it.id, label, cat);
        const RECT clip{gr.right + Px(h, 12), r.top, std::max<LONG>(gr.right + Px(h, 12), textRight), r.bottom};
        const COLORREF fg = it.disabled ? t.textDisabled : t.text;
        int x = DrawMatched(dc, label, s.query, clip.left, clip, ui, fg, it.disabled ? fg : t.accentHi);
        if (!cat.empty()) {
            const std::wstring c = L"(" + cat + L")";
            RECT cr{x + Px(h, 8), r.top, clip.right, r.bottom};
            if (cr.left < cr.right)
                Theme_Text(dc, c.c_str(), (int)c.size(), cr, it.disabled ? t.textDisabled : t.textDim, s.italic,
                           DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        }
    }
    if (s.rows.empty())
        Theme_Text(dc, L"Aucune commande ne correspond.", -1, l.list, t.textFaint, ui, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    if (bar) {  // indicateur de défilement
        const int th = std::max(Px(h, 24), viewH * viewH / s.total);
        const int ty = l.list.top + (viewH - th) * s.scroll / std::max(1, s.total - viewH);
        Theme_FillRound(dc, RECT{l.list.right - Px(h, 4), ty, l.list.right - Px(h, 1), ty + th}, Px(h, 2), t.borderStrong);
    }
    RestoreDC(dc, save);
    // Pied : aide et nombre de résultats.
    Theme_Fill(dc, RECT{l.foot.left, l.foot.top, l.foot.right, l.foot.top + 1}, t.border);
    HFONT small = Theme_Font(ThemeFont::Small, dpi);
    RECT fr{l.foot.left + Px(h, 10), l.foot.top, l.foot.right - Px(h, 10), l.foot.bottom};
    Theme_Text(dc, L"↑↓ naviguer · Entrée exécuter · Échap fermer", -1, fr, t.textFaint, small,
               DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    const std::wstring n = std::to_wstring(s.results) + (s.results > 1 ? L" résultats" : L" résultat");
    Theme_Text(dc, n.c_str(), (int)n.size(), fr, t.textFaint, small, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
}

LRESULT CALLBACK EditProc(HWND h, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR) {
    if (msg == WM_KEYDOWN && g_pal) {
        PaletteState& s = *g_pal;
        switch (wp) {
            case VK_DOWN: Move(s, 1); return 0;
            case VK_UP: Move(s, -1); return 0;
            case VK_NEXT: Move(s, 8); return 0;
            case VK_PRIOR: Move(s, -8); return 0;
            case VK_RETURN: Choose(s); return 0;
            case VK_ESCAPE: s.done = true; return 0;
        }
    }
    if (msg == WM_CHAR && (wp == VK_RETURN || wp == VK_ESCAPE)) return 0;  // pas de bip
    return DefSubclassProc(h, msg, wp, lp);
}

LRESULT CALLBACK PaletteProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    PaletteState* s = g_pal;
    switch (msg) {
        case WM_COMMAND:
            if (s && (HWND)lp == s->edit && HIWORD(wp) == EN_CHANGE) Filter(*s);
            return 0;
        case WM_ACTIVATE:
            if (LOWORD(wp) == WA_INACTIVE && s) s->done = true;  // clic ailleurs : fermée
            return 0;
        case WM_CTLCOLOREDIT:  // saisie sans bordure, sur le fond de la palette
            SetBkColor((HDC)wp, Theme().popup);
            SetTextColor((HDC)wp, Theme().text);
            return (LRESULT)Theme_Brush(Theme().popup);
        case WM_ERASEBKGND: return 1;
        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC dc = BeginPaint(h, &ps);
            if (s) {  // double tampon : pas de scintillement en tapant
                RECT rc;
                GetClientRect(h, &rc);
                HDC mem = CreateCompatibleDC(dc);
                HBITMAP bmp = CreateCompatibleBitmap(dc, rc.right, rc.bottom);
                HGDIOBJ old = SelectObject(mem, bmp);
                PaintPalette(*s, mem);
                BitBlt(dc, 0, 0, rc.right, rc.bottom, mem, 0, 0, SRCCOPY);
                SelectObject(mem, old);
                DeleteObject(bmp);
                DeleteDC(mem);
            }
            EndPaint(h, &ps);
            return 0;
        }
        case WM_MOUSEMOVE:
            if (s) {
                const int k = RowAt(*s, GET_Y_LPARAM(lp));
                if (k >= 0 && k != s->sel) {
                    s->sel = k;
                    InvalidateRect(h, nullptr, FALSE);
                }
            }
            return 0;
        case WM_LBUTTONDOWN:
        case WM_LBUTTONDBLCLK:
            if (s) {
                const int k = RowAt(*s, GET_Y_LPARAM(lp));
                if (k >= 0) {
                    s->sel = k;
                    InvalidateRect(h, nullptr, FALSE);
                    if (msg == WM_LBUTTONDBLCLK) Choose(*s);
                }
                SetFocus(s->edit);
            }
            return 0;
        case WM_MOUSEWHEEL:
            if (s) {
                const PalLayout l = PalAreas(h);
                const int viewH = l.list.bottom - l.list.top;
                s->scroll -= GET_WHEEL_DELTA_WPARAM(wp) * Px(h, kRowH) * 3 / WHEEL_DELTA;
                s->scroll = std::clamp(s->scroll, 0, std::max(0, s->total - viewH));
                InvalidateRect(h, nullptr, FALSE);
            }
            return 0;
        case WM_CLOSE:
            if (s) s->done = true;
            return 0;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

// ───────────────────────────── Raccourcis ─────────────────────────────

struct KeysState {
    HWND wnd = nullptr, filter = nullptr, list = nullptr, hot = nullptr, note = nullptr;
    const std::vector<PaletteItem>* items = nullptr;
    std::map<std::wstring, KeyChord>* keys = nullptr;
    std::vector<size_t> shown;
    std::map<std::wstring, int> uses;  // texte d'un raccourci effectif → nombre de commandes qui l'ont
    RECT filterFrame{}, listFrame{}, hotFrame{};
    bool done = false, changed = false, noteAlert = false;
};
KeysState* g_keys = nullptr;

enum { ID_FILTER = 101, ID_LIST, ID_HOT, ID_SET, ID_CLEAR, ID_CLOSE, ID_NOTE };

std::wstring UserKey(const KeysState& s, const PaletteItem& it) {
    const auto c = s.keys->find(it.id);
    return c != s.keys->end() ? Chord_Text(c->second) : L"";
}

void KeysFill(KeysState& s) {
    wchar_t buf[256] = {};
    GetWindowTextW(s.filter, buf, 256);
    const int keep = ListView_GetNextItem(s.list, -1, LVNI_SELECTED);
    const std::wstring keepId = keep >= 0 && keep < (int)s.shown.size() ? (*s.items)[s.shown[keep]].id : L"";
    // Conflits : un même raccourci effectif (le vôtre, sinon celui par défaut) pour plusieurs commandes.
    s.uses.clear();
    for (const auto& it : *s.items) {
        const std::wstring mine = UserKey(s, it), eff = mine.empty() ? it.keys : mine;
        if (!eff.empty()) ++s.uses[eff];
    }
    s.shown.clear();
    for (size_t i = 0; i < s.items->size(); ++i)
        if (Palette_Score(buf, (*s.items)[i].id) >= 0) s.shown.push_back(i);
    SendMessageW(s.list, WM_SETREDRAW, FALSE, 0);
    ListView_DeleteAllItems(s.list);
    for (size_t k = 0; k < s.shown.size(); ++k) {
        const PaletteItem& it = (*s.items)[s.shown[k]];
        LVITEMW li{LVIF_TEXT, (int)k};
        li.pszText = (LPWSTR)it.id.c_str();
        ListView_InsertItem(s.list, &li);
        // Colonnes 1 et 2 sans texte : les raccourcis sont dessinés en pastilles (NM_CUSTOMDRAW).
        if (it.id == keepId) ListView_SetItemState(s.list, (int)k, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
    }
    SendMessageW(s.list, WM_SETREDRAW, TRUE, 0);
}

int KeysCurrent(KeysState& s) {
    const int k = ListView_GetNextItem(s.list, -1, LVNI_SELECTED);
    return k >= 0 && k < (int)s.shown.size() ? (int)s.shown[k] : -1;
}

void Note(KeysState& s, const std::wstring& t, bool alert) {
    s.noteAlert = alert;
    SetWindowTextW(s.note, t.c_str());
}

void KeysSet(KeysState& s, bool clear) {
    const int i = KeysCurrent(s);
    if (i < 0) {
        Note(s, L"Choisissez d'abord une commande dans la liste.", false);
        return;
    }
    const std::wstring& id = (*s.items)[i].id;
    if (clear) {
        s.keys->erase(id);
        Note(s, L"Raccourci retiré : " + id, false);
    } else {
        const KeyChord c = (KeyChord)GetWindowLongPtrW(s.hot, GWLP_USERDATA);
        if (!(c & 0xFFFF)) {
            Note(s, L"Tapez d'abord la combinaison dans la zone « Nouveau raccourci ».", false);
            return;
        }
        std::wstring note = L"« " + Chord_Text(c) + L" » : " + id;
        bool alert = false;
        for (auto it = s.keys->begin(); it != s.keys->end();)  // une combinaison ne sert qu'une commande
            if (it->second == c && it->first != id) {
                note += L"  (retiré de « " + it->first + L" »)";
                alert = true;
                it = s.keys->erase(it);
            } else {
                ++it;
            }
        for (const auto& other : *s.items)  // raccourci par défaut d'une autre commande : il est remplacé
            if (other.id != id && !other.keys.empty() && other.keys == Chord_Text(c)) {
                note += L"  (remplace celui de « " + other.id + L" »)";
                alert = true;
                break;
            }
        (*s.keys)[id] = c;
        Note(s, note, alert);
    }
    s.changed = true;
    KeysFill(s);
}

// Zone « Nouveau raccourci » : capte la combinaison et l'affiche en pastille (GWLP_USERDATA : KeyChord).
LRESULT CALLBACK CaptureProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_GETDLGCODE: {
            const MSG* m = (const MSG*)lp;
            if (m && m->message == WM_KEYDOWN && m->wParam == VK_TAB) return 0;  // Tab : contrôle suivant
            return DLGC_WANTALLKEYS;
        }
        case WM_KEYDOWN:
        case WM_SYSKEYDOWN: {
            const UINT vk = (UINT)wp;
            const bool mods = GetKeyState(VK_CONTROL) < 0 || GetKeyState(VK_SHIFT) < 0 || GetKeyState(VK_MENU) < 0;
            KeyChord c = (KeyChord)GetWindowLongPtrW(h, GWLP_USERDATA);
            if (!mods && (vk == VK_BACK || vk == VK_DELETE || vk == VK_ESCAPE)) c = 0;  // effacer
            else if (const KeyChord k = Chord_FromKey(vk)) c = k;
            SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR)c);
            InvalidateRect(h, nullptr, FALSE);
            return 0;
        }
        case WM_CHAR:
        case WM_SYSCHAR: return 0;
        case WM_LBUTTONDOWN: SetFocus(h); return 0;
        case WM_SETFOCUS:
        case WM_KILLFOCUS: InvalidateRect(h, nullptr, FALSE); return 0;
        case WM_ERASEBKGND: return 1;
        case WM_PAINT: {
            const ThemeColors& t = Theme();
            PAINTSTRUCT ps;
            HDC dc = BeginPaint(h, &ps);
            RECT rc;
            GetClientRect(h, &rc);
            Theme_Fill(dc, rc, t.window);
            const bool focus = GetFocus() == h;
            Theme_FillRound(dc, rc, Px(h, ThemeMetrics::kRadiusField), t.field, focus ? t.accent : t.border);
            const KeyChord c = (KeyChord)GetWindowLongPtrW(h, GWLP_USERDATA);
            if (c & 0xFFFF) {
                Pill(dc, h, rc.left + Px(h, 6), rc, Chord_Text(c), t.text, White(14, t.field), false);
            } else {
                RECT tr{rc.left + Px(h, 8), rc.top, rc.right - Px(h, 6), rc.bottom};
                Theme_Text(dc, L"Tapez la combinaison…", -1, tr, t.textFaint, Theme_Font(ThemeFont::Ui, GetDpiForWindow(h)),
                           DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
            }
            EndPaint(h, &ps);
            return 0;
        }
    }
    return DefWindowProcW(h, msg, wp, lp);
}

// Boutons sobres : principal en accent, secondaires bordés de blanc 12 %.
void DrawButton(const DRAWITEMSTRUCT& di) {
    const ThemeColors& t = Theme();
    HWND h = di.hwndItem;
    Theme_Fill(di.hDC, di.rcItem, t.window);
    const bool primary = di.CtlID == ID_SET, pressed = di.itemState & ODS_SELECTED, focus = di.itemState & ODS_FOCUS;
    const int rad = Px(h, ThemeMetrics::kRadiusField);
    if (primary)
        Theme_FillRound(di.hDC, di.rcItem, rad, pressed ? t.accentHi : t.accent, focus ? t.accentText : CLR_INVALID);
    else
        Theme_FillRound(di.hDC, di.rcItem, rad, pressed ? t.hoverStrong : t.window, focus ? t.accentHi : White(12, t.window));
    wchar_t text[64] = {};
    GetWindowTextW(h, text, 64);
    Theme_Text(di.hDC, text, -1, di.rcItem, primary ? t.textHi : t.text, Theme_Font(ThemeFont::Ui, GetDpiForWindow(h)),
               DT_CENTER | DT_VCENTER | DT_SINGLELINE);
}

// Liste : commande en texte, raccourcis en pastilles (conflits en `danger`).
LRESULT KeysCustomDraw(KeysState& s, NMLVCUSTOMDRAW* cd) {
    switch (cd->nmcd.dwDrawStage) {
        case CDDS_PREPAINT: return CDRF_NOTIFYITEMDRAW;
        case CDDS_ITEMPREPAINT: cd->clrText = Theme().text; return CDRF_NOTIFYPOSTPAINT;
        case CDDS_ITEMPOSTPAINT: {
            const int k = (int)cd->nmcd.dwItemSpec;
            if (k < 0 || k >= (int)s.shown.size()) return CDRF_DODEFAULT;
            const ThemeColors& t = Theme();
            const PaletteItem& it = (*s.items)[s.shown[k]];
            const std::wstring mine = UserKey(s, it);
            for (int col = 1; col <= 2; ++col) {
                const std::wstring& txt = col == 1 ? it.keys : mine;
                if (txt.empty()) continue;
                RECT r{};
                ListView_GetSubItemRect(s.list, k, col, LVIR_BOUNDS, &r);
                // Celui par défaut est remplacé par le vôtre : atténué. Conflit : rouge.
                const bool effective = col == 2 || mine.empty();
                const auto u = s.uses.find(txt);
                const bool conflict = effective && u != s.uses.end() && u->second > 1;
                const COLORREF fg = conflict ? t.danger : col == 2 ? t.accentText : effective ? t.textDim : t.textDisabled;
                const COLORREF edge = conflict ? t.danger : White(10, t.view);
                const int save = SaveDC(cd->nmcd.hdc);
                IntersectClipRect(cd->nmcd.hdc, r.left, r.top, r.right, r.bottom);
                Pill(cd->nmcd.hdc, s.list, r.left + Px(s.list, 6), r, txt, fg, edge, false);
                RestoreDC(cd->nmcd.hdc, save);
            }
            return CDRF_DODEFAULT;
        }
    }
    return CDRF_DODEFAULT;
}

LRESULT CALLBACK KeysProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    KeysState* s = g_keys;
    switch (msg) {
        case WM_COMMAND:
            if (!s) return 0;
            if (LOWORD(wp) == ID_FILTER && HIWORD(wp) == EN_CHANGE) KeysFill(*s);
            if (LOWORD(wp) == ID_SET) KeysSet(*s, false);
            if (LOWORD(wp) == ID_CLEAR) KeysSet(*s, true);
            if (LOWORD(wp) == ID_CLOSE || LOWORD(wp) == IDCANCEL) s->done = true;
            if (LOWORD(wp) == ID_FILTER && (HIWORD(wp) == EN_SETFOCUS || HIWORD(wp) == EN_KILLFOCUS))
                InvalidateRect(h, &s->filterFrame, FALSE);  // contour du champ actif
            return 0;
        case WM_NOTIFY:
            if (s && ((NMHDR*)lp)->hwndFrom == s->list && ((NMHDR*)lp)->code == NM_CUSTOMDRAW)
                return KeysCustomDraw(*s, (NMLVCUSTOMDRAW*)lp);
            break;
        case WM_DRAWITEM: DrawButton(*(DRAWITEMSTRUCT*)lp); return TRUE;
        case WM_CTLCOLOREDIT:
            SetBkColor((HDC)wp, Theme().field);
            SetTextColor((HDC)wp, Theme().text);
            return (LRESULT)Theme_Brush(Theme().field);
        case WM_CTLCOLORSTATIC:
            SetBkColor((HDC)wp, Theme().window);
            SetTextColor((HDC)wp, s && (HWND)lp == s->note ? (s->noteAlert ? Theme().warn : Theme().textMid) : Theme().textDim);
            return (LRESULT)Theme_Brush(Theme().window);
        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC dc = BeginPaint(h, &ps);
            if (s) {
                const ThemeColors& t = Theme();
                const int rad = Px(h, ThemeMetrics::kRadiusField);
                Theme_FillRound(dc, s->filterFrame, rad, t.field, GetFocus() == s->filter ? t.accent : t.border);
                Theme_FrameRound(dc, s->listFrame, rad, t.border);
            }
            EndPaint(h, &ps);
            return 0;
        }
        case WM_CLOSE:
            if (s) s->done = true;
            return 0;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

void RegisterClassOnce(const wchar_t* name, WNDPROC proc, HBRUSH bg, UINT style = 0) {
    WNDCLASSEXW wc{sizeof wc};
    if (GetClassInfoExW(GetModuleHandleW(nullptr), name, &wc)) return;
    wc.style = style;
    wc.lpfnWndProc = proc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = bg;
    wc.lpszClassName = name;
    RegisterClassExW(&wc);
}

}  // namespace

KeyChord Chord_Make(UINT vk, bool ctrl, bool shift, bool alt) {
    if (!vk) return 0;
    return (vk & 0xFFFF) | (ctrl ? kChordCtrl : 0) | (shift ? kChordShift : 0) | (alt ? kChordAlt : 0);
}

KeyChord Chord_FromKey(UINT vk) {
    if (vk == VK_CONTROL || vk == VK_SHIFT || vk == VK_MENU || vk == VK_LWIN || vk == VK_RWIN) return 0;
    return Chord_Make(vk, GetKeyState(VK_CONTROL) < 0, GetKeyState(VK_SHIFT) < 0, GetKeyState(VK_MENU) < 0);
}

std::wstring Chord_Text(KeyChord c) {
    if (!(c & 0xFFFF)) return L"";
    std::wstring s;
    if (c & kChordCtrl) s += L"Ctrl+";
    if (c & kChordShift) s += L"Maj+";
    if (c & kChordAlt) s += L"Alt+";
    return s + KeyName(c & 0xFFFF);
}

std::map<std::wstring, KeyChord> Keys_Load() {
    std::map<std::wstring, KeyChord> out;
    HKEY k = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kKeysKey, 0, KEY_READ, &k) != ERROR_SUCCESS) return out;
    for (DWORD i = 0;; ++i) {
        wchar_t name[1024];
        DWORD n = 1024, type = 0, v = 0, cb = sizeof v;
        const LSTATUS r = RegEnumValueW(k, i, name, &n, nullptr, &type, (BYTE*)&v, &cb);
        if (r == ERROR_NO_MORE_ITEMS) break;
        if (r == ERROR_SUCCESS && type == REG_DWORD && (v & 0xFFFF)) out[name] = v;
    }
    RegCloseKey(k);
    return out;
}

void Keys_Save(const std::map<std::wstring, KeyChord>& keys) {
    RegDeleteTreeW(HKEY_CURRENT_USER, kKeysKey);
    if (keys.empty()) return;
    HKEY k = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kKeysKey, 0, nullptr, 0, KEY_WRITE, nullptr, &k, nullptr) != ERROR_SUCCESS) return;
    for (const auto& [id, c] : keys) {
        const DWORD v = c;
        RegSetValueExW(k, id.c_str(), 0, REG_DWORD, (const BYTE*)&v, sizeof v);
    }
    RegCloseKey(k);
}

int Palette_Score(const std::wstring& query, const std::wstring& text) {
    int score = 0;
    size_t i = 0;
    bool any = false;
    while (i < query.size()) {
        while (i < query.size() && iswspace(query[i])) ++i;
        size_t j = i;
        while (j < query.size() && !iswspace(query[j])) ++j;
        if (j > i) {
            any = true;
            const std::wstring w = query.substr(i, j - i);
            const int at = FindWord(text, w);
            if (at < 0) return -1;
            // Début d'un mot du texte : bien plus pertinent (« dét » → « Détails » avant « … détecté »).
            const bool start = at == 0 || !iswalnum(text[at - 1]);
            score += (start ? 0 : 1000) + at;
        }
        i = j;
    }
    return any ? score : 0;
}

// font : police de l'appelant, plus utilisée (polices du thème au ppp de la fenêtre).
void Palette_Show(HWND owner, const RECT& anchor, HFONT font, std::vector<PaletteItem> items,
                  const std::map<std::wstring, KeyChord>& keys) {
    (void)font;
    if (g_pal) return;
    RegisterClassOnce(L"FastExplorerPalette", PaletteProc, nullptr, CS_DBLCLKS);
    PaletteState s;
    s.items = std::move(items);
    s.keys = keys;
    g_pal = &s;
    const UINT dpi = GetDpiForWindow(owner);
    const int w = std::min<int>(Px(owner, kPalW), std::max<int>(Px(owner, 320), anchor.right - anchor.left - Px(owner, 20)));
    const int x = (anchor.left + anchor.right) / 2 - w / 2, y = anchor.top;
    const int h = 2 * Px(owner, kPalPad) + Px(owner, kInputH) + Px(owner, 4) + kVisibleRows * Px(owner, kRowH) +
                  Px(owner, kFootH);
    s.wnd = CreateWindowExW(WS_EX_TOOLWINDOW, L"FastExplorerPalette", L"Palette de commandes", WS_POPUP | WS_CLIPCHILDREN, x, y,
                            w, h, owner, nullptr, GetModuleHandleW(nullptr), nullptr);
    Theme_ApplyWindow(s.wnd, true);  // coins arrondis, contour, Acrylic
    // Police de catégorie : celle de l'interface, en italique.
    LOGFONTW lf{};
    GetObjectW(Theme_Font(ThemeFont::Ui, dpi), sizeof lf, &lf);
    lf.lfItalic = TRUE;
    s.italic = CreateFontIndirectW(&lf);
    // Saisie sans bordure, après l'invite « > », avant la pastille « Échap ».
    const PalLayout l = PalAreas(s.wnd);
    HFONT large = Theme_Font(ThemeFont::Large, dpi);
    TEXTMETRICW tm{};
    if (HDC dc = GetDC(s.wnd)) {
        HGDIOBJ old = SelectObject(dc, large);
        GetTextMetricsW(dc, &tm);
        SelectObject(dc, old);
        ReleaseDC(s.wnd, dc);
    }
    const int ex = l.input.left + Px(owner, 32), ew = l.input.right - Px(owner, 80) - ex;
    const int eh = tm.tmHeight + Px(owner, 2);
    s.edit = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL, ex,
                             l.input.top + (l.input.bottom - l.input.top - eh) / 2, std::max(0, ew), eh, s.wnd, nullptr,
                             nullptr, nullptr);
    Theme_ApplyControl(s.edit, ThemeCtl::Edit);
    SendMessageW(s.edit, WM_SETFONT, (WPARAM)large, TRUE);
    SendMessageW(s.edit, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, 0);
    SendMessageW(s.edit, EM_SETCUEBANNER, TRUE, (LPARAM)L"Tapez une commande");
    SetWindowSubclass(s.edit, EditProc, 1, 0);
    Filter(s);
    ShowWindow(s.wnd, SW_SHOW);
    SetForegroundWindow(s.wnd);
    SetFocus(s.edit);
    MSG m{};
    while (!s.done && GetMessageW(&m, nullptr, 0, 0)) {
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    if (m.message == WM_QUIT) PostQuitMessage((int)m.wParam);
    g_pal = nullptr;
    DestroyWindow(s.wnd);
    if (s.italic) DeleteObject(s.italic);
    SetForegroundWindow(owner);
    if (s.chosen >= 0 && s.items[s.chosen].run) s.items[s.chosen].run();
}

// font : police de l'appelant, plus utilisée (polices du thème au ppp de la fenêtre).
bool Keys_Edit(HWND owner, HFONT font, const std::vector<PaletteItem>& items, std::map<std::wstring, KeyChord>& keys) {
    (void)font;
    if (g_keys) return false;
    RegisterClassOnce(L"FastExplorerKeys", KeysProc, Theme_Brush(Theme().window));
    RegisterClassOnce(L"FastExplorerKeyCapture", CaptureProc, nullptr);
    KeysState s;
    s.items = &items;
    s.keys = &keys;
    g_keys = &s;
    RECT ow;
    GetWindowRect(owner, &ow);
    HMONITOR mon = MonitorFromWindow(owner, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{sizeof mi};
    GetMonitorInfoW(mon, &mi);
    const int w = std::min<int>(Px(owner, 760), mi.rcWork.right - mi.rcWork.left - Px(owner, 20));
    const int h = std::min<int>(Px(owner, 560), mi.rcWork.bottom - mi.rcWork.top - Px(owner, 20));
    int x = (ow.left + ow.right) / 2 - w / 2, y = (ow.top + ow.bottom) / 2 - h / 2;
    x = std::clamp<int>(x, mi.rcWork.left, mi.rcWork.right - w);
    y = std::clamp<int>(y, mi.rcWork.top, mi.rcWork.bottom - h);
    s.wnd = CreateWindowExW(WS_EX_DLGMODALFRAME, L"FastExplorerKeys", L"Raccourcis clavier",
                            WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_CLIPCHILDREN, x, y, w, h, owner, nullptr,
                            GetModuleHandleW(nullptr), nullptr);
    Theme_ApplyWindow(s.wnd);
    HFONT font2 = Theme_Font(ThemeFont::Ui, GetDpiForWindow(s.wnd));
    RECT rc;
    GetClientRect(s.wnd, &rc);
    const int m = Px(s.wnd, 12), lineH = Px(s.wnd, 30), btnW = Px(s.wnd, 110), in = Px(s.wnd, 8);
    const int cw = rc.right - 2 * m;
    auto make = [&](const wchar_t* cls, const wchar_t* text, DWORD style, int id, int px, int py, int pw, int ph, DWORD ex = 0) {
        HWND c = CreateWindowExW(ex, cls, text, WS_CHILD | WS_VISIBLE | style, px, py, pw, ph, s.wnd, (HMENU)(INT_PTR)id,
                                 GetModuleHandleW(nullptr), nullptr);
        SendMessageW(c, WM_SETFONT, (WPARAM)font2, TRUE);
        return c;
    };
    // Champ de filtre : cadre arrondi dessiné par la fenêtre, Edit sans bordure à l'intérieur.
    s.filterFrame = {m, m, m + cw, m + lineH};
    TEXTMETRICW tm{};
    if (HDC dc = GetDC(s.wnd)) {
        HGDIOBJ old = SelectObject(dc, font2);
        GetTextMetricsW(dc, &tm);
        SelectObject(dc, old);
        ReleaseDC(s.wnd, dc);
    }
    const int eh = tm.tmHeight + Px(s.wnd, 2);
    s.filter = make(L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL, ID_FILTER, m + in, m + (lineH - eh) / 2, cw - 2 * in, eh);
    Theme_ApplyControl(s.filter, ThemeCtl::Edit);
    SendMessageW(s.filter, EM_SETCUEBANNER, TRUE, (LPARAM)L"Filtrer les commandes");
    const int bottom = rc.bottom - m - lineH;  // ligne des boutons
    const int listH = bottom - 2 * lineH - 3 * m - (m + lineH);
    s.listFrame = {m, m + lineH + m, m + cw, m + lineH + m + listH};
    s.list = make(WC_LISTVIEWW, L"", WS_TABSTOP | LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS, ID_LIST, m + 1,
                  m + lineH + m + 1, cw - 2, listH - 2);
    ListView_SetExtendedListViewStyle(s.list, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
    Theme_ApplyListView(s.list, Theme().view);
    LVCOLUMNW col{LVCF_TEXT | LVCF_WIDTH};
    const wchar_t* titles[] = {L"Commande", L"Par défaut", L"Le vôtre"};
    const int widths[] = {cw * 56 / 100, cw * 20 / 100, cw * 20 / 100};
    for (int i = 0; i < 3; ++i) {
        col.pszText = (LPWSTR)titles[i];
        col.cx = widths[i];
        ListView_InsertColumn(s.list, i, &col);
    }
    const int rowY = m + lineH + m + listH + m;
    make(L"STATIC", L"Nouveau raccourci :", SS_CENTERIMAGE, 0, m, rowY, Px(s.wnd, 140), lineH);
    s.hot = make(L"FastExplorerKeyCapture", L"", WS_TABSTOP, ID_HOT, m + Px(s.wnd, 145), rowY, Px(s.wnd, 200), lineH);
    make(L"BUTTON", L"Attribuer", WS_TABSTOP | BS_OWNERDRAW, ID_SET, m + Px(s.wnd, 355), rowY, btnW, lineH);
    make(L"BUTTON", L"Retirer", WS_TABSTOP | BS_OWNERDRAW, ID_CLEAR, m + Px(s.wnd, 355) + btnW + m, rowY, btnW, lineH);
    s.note = make(L"STATIC", L"Choisissez une commande, tapez la combinaison puis « Attribuer ». Vos raccourcis passent avant ceux par défaut.",
                  SS_ENDELLIPSIS | SS_CENTERIMAGE, ID_NOTE, m, rowY + lineH + m, cw, lineH);
    make(L"BUTTON", L"Fermer", WS_TABSTOP | BS_OWNERDRAW, ID_CLOSE, rc.right - m - btnW, bottom, btnW, lineH);
    KeysFill(s);
    EnableWindow(owner, FALSE);
    ShowWindow(s.wnd, SW_SHOW);
    SetFocus(s.filter);
    MSG msg{};
    while (!s.done && GetMessageW(&msg, nullptr, 0, 0)) {
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_ESCAPE && msg.hwnd != s.hot) {
            s.done = true;
            continue;
        }
        if (IsDialogMessageW(s.wnd, &msg)) continue;
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    if (msg.message == WM_QUIT) PostQuitMessage((int)msg.wParam);
    EnableWindow(owner, TRUE);
    DestroyWindow(s.wnd);
    SetForegroundWindow(owner);
    g_keys = nullptr;
    if (s.changed) Keys_Save(keys);
    return s.changed;
}
