// Thème « Mystical Blue » : voir theme.h.

#include "theme.h"

#include <algorithm>
#include <dwmapi.h>
#include <objidl.h>  // IStream, requis par gdiplus.h avec WIN32_LEAN_AND_MEAN
#include <commctrl.h>
#include <uxtheme.h>
#include <cwchar>
#include <iterator>
#include <unordered_map>
#include <vector>

namespace Gdiplus {
using std::max;
using std::min;
}  // namespace Gdiplus
#include <gdiplus.h>

#pragma comment(lib, "dwmapi.lib")
#pragma comment(lib, "gdiplus.lib")
#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "uxtheme.lib")

namespace {

constexpr COLORREF Hex(unsigned v) { return RGB((v >> 16) & 0xFF, (v >> 8) & 0xFF, v & 0xFF); }
constexpr COLORREF kWhite = RGB(255, 255, 255);

ThemeColors Build() {
    ThemeColors t{};
    t.titlebar = Hex(0x1E1F25);
    t.window = Hex(0x25272F);
    t.toolbar = Hex(0x22242B);
    t.nav = Hex(0x202128);
    t.view = Hex(0x1C1C23);
    t.pane = Hex(0x1E1F26);
    t.field = Hex(0x16171D);
    t.code = Hex(0x121318);
    t.popup = Hex(0x262B34);
    t.tooltip = Hex(0x252630);
    t.statusbar = Hex(0x1E1F25);

    t.accent = Hex(0x3E6FD9);
    t.accentHi = Hex(0x6A97FF);
    t.accentText = Hex(0x9AB8FF);
    t.selection = Hex(0x474F71);

    t.hover = Theme_Blend(kWhite, t.view, 10);
    t.hoverStrong = Theme_Blend(kWhite, t.window, 16);
    t.selFill = Theme_Blend(Hex(0x6084D2), t.view, 66);
    t.selEdge = Theme_Blend(t.accentHi, t.view, 115);
    t.selFillInactive = Theme_Blend(Hex(0x6084D2), t.view, 36);
    t.navSel = Theme_Blend(Hex(0x6084D2), t.nav, 46);

    t.border = Theme_Blend(kWhite, t.window, 20);
    t.borderStrong = Theme_Blend(kWhite, t.window, 36);
    t.outline = Hex(0x000000);

    t.textHi = Hex(0xFCFCFC);
    t.text = Hex(0xDCDCDC);
    t.textMid = Hex(0xA1A4B3);
    t.textDim = Hex(0x888A9A);
    t.textFaint = Hex(0x6F718B);
    t.textDisabled = Hex(0x4B4E5C);

    t.danger = Hex(0xDA4453);
    t.ok = Hex(0x27AE60);
    t.warn = Hex(0xE6A15A);
    t.visited = Hex(0x9AA0D0);

    t.synComment = Hex(0x6F718B);
    t.synKeyword = Hex(0x6A97FF);
    t.synString = Hex(0x8FCB9F);
    t.synPreproc = Hex(0xC792EA);
    t.synType = Hex(0x9AA0D0);
    t.synNumber = Hex(0xE6A15A);

    t.capMin = Hex(0x3A3F4E);
    t.capMax = Hex(0x4A5370);
    t.capClose = Hex(0x3E6FD9);
    t.capCloseHover = Hex(0xDA4453);

    t.popupBorder = Theme_Blend(kWhite, t.popup, 26);
    t.popupSep = Theme_Blend(kWhite, t.popup, 18);
    t.popupHot = Theme_Blend(t.accentHi, t.popup, 61);
    t.tooltipBorder = Theme_Blend(kWhite, t.tooltip, 26);
    t.btnFill = Theme_Blend(kWhite, t.window, 10);
    t.btnFillHover = Theme_Blend(kWhite, t.window, 20);
    t.btnEdge = Theme_Blend(kWhite, t.window, 31);
    t.accentHover = Theme_Blend(t.accentHi, t.accent, 60);
    t.accentPressed = Theme_Blend(t.titlebar, t.accent, 50);
    t.dangerHover = Theme_Blend(kWhite, t.danger, 30);
    t.focusRing = t.accentHi;
    t.infoBg = Theme_Blend(t.accent, t.window, 31);
    t.dangerBg = Theme_Blend(t.danger, t.window, 36);
    t.warnBg = Theme_Blend(t.warn, t.window, 36);
    t.meterTrack = Theme_Blend(kWhite, t.view, 20);
    t.meterFill = Hex(0x6084D2);
    // noir, rouge, vert, jaune, bleu, magenta, cyan, blanc ; puis les mêmes en vif
    const COLORREF ansi[16] = {Hex(0x31333D), t.danger,       t.ok,         t.warn,       t.meterFill,  Hex(0x9B59B6),
                               Hex(0x1ABC9C), t.textMid,      t.textFaint,  Hex(0xF0707C), Hex(0x6CD98F), Hex(0xFDBC4B),
                               t.accentHi,    t.synPreproc,   Hex(0x5FE0C8), t.textHi};
    std::copy(std::begin(ansi), std::end(ansi), std::begin(t.ansi));
    return t;
}

// ── Polices ──

int CALLBACK FaceExists(const LOGFONTW*, const TEXTMETRICW*, DWORD, LPARAM found) {
    *(bool*)found = true;
    return 0;
}

bool HasFace(const wchar_t* face) {
    LOGFONTW lf{};
    lf.lfCharSet = DEFAULT_CHARSET;
    wcsncpy_s(lf.lfFaceName, face, _TRUNCATE);
    bool found = false;
    HDC dc = GetDC(nullptr);
    EnumFontFamiliesExW(dc, &lf, FaceExists, (LPARAM)&found, 0);
    ReleaseDC(nullptr, dc);
    return found;
}

// JetBrains Mono embarquée dans l'exécutable (res\app.rc) : Regular, Medium, SemiBold, Bold.
// Bold : le gras du terminal (ANSI) et du RichEdit, sans quoi GDI le simule en élargissant chaque
// caractère d'un pixel (colonnes décalées).
constexpr int kFontRes[] = {101, 102, 103, 104};

// Charge les polices embarquées pour ce seul processus. Vrai si toutes les graisses sont là.
// Une police en mémoire n'est pas énumérée (EnumFontFamiliesEx) : HasFace ne la voit pas.
bool LoadEmbeddedFonts() {
    HMODULE mod = GetModuleHandleW(nullptr);
    for (int id : kFontRes) {
        HRSRC r = FindResourceW(mod, MAKEINTRESOURCEW(id), MAKEINTRESOURCEW(10) /*RT_RCDATA*/);
        HGLOBAL g = r ? LoadResource(mod, r) : nullptr;
        void* data = g ? LockResource(g) : nullptr;
        const DWORD size = r ? SizeofResource(mod, r) : 0;
        DWORD count = 0;
        if (!data || !size || !AddFontMemResourceEx(data, size, nullptr, &count) || !count) return false;
    }
    return true;
}

// Familles GDI par graisse. GDI regroupe les fichiers par nom de famille « legacy » : Medium et
// SemiBold forment leurs propres familles ; demander « JetBrains Mono » en 600 donnerait un gras
// simulé, plus large (la chasse fixe ne tient plus).
struct Faces {
    const wchar_t* regular;
    const wchar_t* medium;    // nullptr : regular
    const wchar_t* semibold;  // nullptr : regular (GDI choisit ou simule le gras)
};

const Faces& FontFaces() {
    static const Faces f = [] {
        if (LoadEmbeddedFonts()) return Faces{L"JetBrains Mono", L"JetBrains Mono Medium", L"JetBrains Mono SemiBold"};
        // Exécutable sans ressources (tests) : polices installées.
        for (const wchar_t* face : {L"JetBrains Mono", L"JetBrainsMono Nerd Font Mono", L"Cascadia Mono", L"Consolas"})
            if (HasFace(face)) {
                if (wcscmp(face, L"JetBrains Mono") == 0)
                    return Faces{face, HasFace(L"JetBrains Mono Medium") ? L"JetBrains Mono Medium" : nullptr,
                                 HasFace(L"JetBrains Mono SemiBold") ? L"JetBrains Mono SemiBold" : nullptr};
                return Faces{face, nullptr, nullptr};
            }
        return Faces{L"Consolas", nullptr, nullptr};
    }();
    return f;
}

const wchar_t* FaceFor(int weight) {
    const Faces& f = FontFaces();
    if (weight >= FW_SEMIBOLD && f.semibold) return f.semibold;
    if (weight >= FW_MEDIUM && weight < FW_SEMIBOLD && f.medium) return f.medium;
    return f.regular;
}

struct FontSpec {
    float px;
    int weight;
};

FontSpec SpecOf(ThemeFont f) {
    switch (f) {
        case ThemeFont::Ui: return {12.f, FW_NORMAL};
        case ThemeFont::UiBold: return {12.f, FW_SEMIBOLD};
        case ThemeFont::Small: return {11.f, FW_NORMAL};
        case ThemeFont::Caps: return {10.5f, FW_NORMAL};
        case ThemeFont::Title: return {14.f, FW_MEDIUM};
        case ThemeFont::Large: return {15.f, FW_NORMAL};
        case ThemeFont::Code: return {11.f, FW_NORMAL};
    }
    return {12.f, FW_NORMAL};
}

// Les caches sont partagés entre threads (dialogue ouvert depuis le thread d'une copie).
SRWLOCK g_cacheLock = SRWLOCK_INIT;
std::unordered_map<uint64_t, HFONT> g_fonts;
std::unordered_map<COLORREF, HBRUSH> g_brushes;
std::unordered_map<uint64_t, HPEN> g_pens;

// ── GDI+ ──

ULONG_PTR g_gdipToken = 0;

void EnsureGdiplus() {
    if (g_gdipToken) return;
    Gdiplus::GdiplusStartupInput in;
    Gdiplus::GdiplusStartup(&g_gdipToken, &in, nullptr);
}

Gdiplus::Color ToColor(COLORREF c, BYTE a = 255) { return Gdiplus::Color(a, GetRValue(c), GetGValue(c), GetBValue(c)); }

void RoundPath(Gdiplus::GraphicsPath& p, float x, float y, float w, float h, float r) {
    r = std::min(r, std::min(w, h) / 2.f);
    if (r <= 0.5f) {
        p.AddRectangle(Gdiplus::RectF(x, y, w, h));
        return;
    }
    const float d = r * 2.f;
    p.AddArc(x, y, d, d, 180, 90);
    p.AddArc(x + w - d, y, d, d, 270, 90);
    p.AddArc(x + w - d, y + h - d, d, d, 0, 90);
    p.AddArc(x, y + h - d, d, d, 90, 90);
    p.CloseFigure();
}

// ── Mode sombre (uxtheme, exports par ordinal, Windows 10 1903+) ──

enum class PreferredAppMode { Default, AllowDark, ForceDark, ForceLight, Max };
using FnSetPreferredAppMode = PreferredAppMode(WINAPI*)(PreferredAppMode);
using FnAllowDarkModeForWindow = bool(WINAPI*)(HWND, bool);
using FnFlushMenuThemes = void(WINAPI*)();
using FnRefreshPolicy = void(WINAPI*)();

FnAllowDarkModeForWindow g_allowDarkForWindow = nullptr;

}  // namespace

COLORREF Theme_Blend(COLORREF fg, COLORREF bg, int a) {
    auto mix = [a](int f, int b) { return (f * a + b * (255 - a) + 127) / 255; };
    return RGB(mix(GetRValue(fg), GetRValue(bg)), mix(GetGValue(fg), GetGValue(bg)), mix(GetBValue(fg), GetBValue(bg)));
}

const ThemeColors& Theme() {
    static const ThemeColors t = Build();
    return t;
}

const wchar_t* Theme_FontFace() { return FontFaces().regular; }

void Theme_PreloadFonts() {
    // FontFaces() est une statique locale : un appel concurrent attend la fin de celui-ci.
    TrySubmitThreadpoolCallback([](PTP_CALLBACK_INSTANCE, void*) { FontFaces(); }, nullptr, nullptr);
}

HFONT Theme_Font(ThemeFont f, UINT dpi) {
    AcquireSRWLockExclusive(&g_cacheLock);
    struct Unlock {
        ~Unlock() { ReleaseSRWLockExclusive(&g_cacheLock); }
    } unlock;
    const uint64_t key = ((uint64_t)dpi << 8) | (uint64_t)f;
    if (auto it = g_fonts.find(key); it != g_fonts.end()) return it->second;
    const FontSpec s = SpecOf(f);
    LOGFONTW lf{};
    lf.lfHeight = -(LONG)(s.px * (float)dpi / 96.f + 0.5f);
    lf.lfWeight = s.weight;
    lf.lfCharSet = DEFAULT_CHARSET;
    lf.lfQuality = CLEARTYPE_QUALITY;
    wcsncpy_s(lf.lfFaceName, FaceFor(s.weight), _TRUNCATE);
    HFONT h = CreateFontIndirectW(&lf);
    g_fonts[key] = h;
    return h;
}

HBRUSH Theme_Brush(COLORREF c) {
    AcquireSRWLockExclusive(&g_cacheLock);
    struct Unlock {
        ~Unlock() { ReleaseSRWLockExclusive(&g_cacheLock); }
    } unlock;
    if (auto it = g_brushes.find(c); it != g_brushes.end()) return it->second;
    return g_brushes[c] = CreateSolidBrush(c);
}

HPEN Theme_Pen(COLORREF c, int width) {
    AcquireSRWLockExclusive(&g_cacheLock);
    struct Unlock {
        ~Unlock() { ReleaseSRWLockExclusive(&g_cacheLock); }
    } unlock;
    const uint64_t key = ((uint64_t)width << 32) | c;
    if (auto it = g_pens.find(key); it != g_pens.end()) return it->second;
    return g_pens[key] = CreatePen(PS_SOLID, width, c);
}

bool Theme_HighContrast() {
    HIGHCONTRASTW hc{sizeof hc};
    return SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof hc, &hc, 0) && (hc.dwFlags & HCF_HIGHCONTRASTON);
}

void Theme_InitProcess() {
    if (Theme_HighContrast()) return;
    HMODULE ux = LoadLibraryExW(L"uxtheme.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!ux) return;
    auto setMode = (FnSetPreferredAppMode)(void*)GetProcAddress(ux, MAKEINTRESOURCEA(135));
    auto flush = (FnFlushMenuThemes)(void*)GetProcAddress(ux, MAKEINTRESOURCEA(136));
    auto refresh = (FnRefreshPolicy)(void*)GetProcAddress(ux, MAKEINTRESOURCEA(104));
    g_allowDarkForWindow = (FnAllowDarkModeForWindow)(void*)GetProcAddress(ux, MAKEINTRESOURCEA(133));
    if (setMode) setMode(PreferredAppMode::ForceDark);
    if (refresh) refresh();
    if (flush) flush();
}

void Theme_ApplyWindow(HWND hwnd, bool acrylic) {
    if (g_allowDarkForWindow) g_allowDarkForWindow(hwnd, true);
    const BOOL dark = TRUE;
    DwmSetWindowAttribute(hwnd, 20 /*DWMWA_USE_IMMERSIVE_DARK_MODE*/, &dark, sizeof dark);
    const int corner = 2;  // DWMWCP_ROUND
    DwmSetWindowAttribute(hwnd, 33 /*DWMWA_WINDOW_CORNER_PREFERENCE*/, &corner, sizeof corner);
    const COLORREF border = Theme().outline;
    DwmSetWindowAttribute(hwnd, 34 /*DWMWA_BORDER_COLOR*/, &border, sizeof border);
    const COLORREF caption = Theme().titlebar;
    DwmSetWindowAttribute(hwnd, 35 /*DWMWA_CAPTION_COLOR*/, &caption, sizeof caption);
    if (acrylic) {
        const int backdrop = 3;  // DWMSBT_TRANSIENTWINDOW (Acrylic)
        DwmSetWindowAttribute(hwnd, 38 /*DWMWA_SYSTEMBACKDROP_TYPE*/, &backdrop, sizeof backdrop);
    }
}

void Theme_ApplyControl(HWND ctl, ThemeCtl kind) {
    if (!ctl) return;
    if (g_allowDarkForWindow) g_allowDarkForWindow(ctl, true);
    switch (kind) {
        case ThemeCtl::Explorer: SetWindowTheme(ctl, L"DarkMode_Explorer", nullptr); break;
        case ThemeCtl::Edit: SetWindowTheme(ctl, L"DarkMode_CFD", nullptr); break;
        case ThemeCtl::ComboBox: SetWindowTheme(ctl, L"DarkMode_CFD", nullptr); break;
        case ThemeCtl::Button: SetWindowTheme(ctl, L"DarkMode_Explorer", nullptr); break;
    }
}

// Traits verticaux entre colonnes d'une ListView en vue Détails : tracés par le contrôle lui-même,
// même sans thème, et impossibles à désactiver. La liste est peinte dans un tampon (WM_PRINTCLIENT),
// puis chaque trait est recouvert par la colonne de pixels juste à sa gauche (fond, survol ou
// sélection, quelle que soit la couleur), et le tout copié à l'écran : aucun scintillement.
// Le fondu natif du survol (animation en tampon ARGB, où le dessin GDI perd son alpha) n'est
// pas joué : WM_PRINTCLIENT peint l'état final, le survol change d'un coup, net.
namespace {
LRESULT CALLBACK CoverLinesProc(HWND lv, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR) {
    if (msg == WM_NCDESTROY) RemoveWindowSubclass(lv, CoverLinesProc, 1);
    if (msg == WM_NOTIFY)  // en-tête de colonnes : même dessin que la liste principale
        if (auto* h = (NMHDR*)lp; h->code == NM_CUSTOMDRAW && h->hwndFrom == ListView_GetHeader(lv))
            return Theme_HeaderCustomDraw((NMCUSTOMDRAW*)lp, ListView_GetBkColor(lv));
    if (msg == WM_ERASEBKGND) return 1;  // tout est peint dans WM_PAINT
    if (msg != WM_PAINT) return DefSubclassProc(lv, msg, wp, lp);
    BufferedPaintStopAllAnimations(lv);  // fondu du survol en cours : on peint l'état final
    PAINTSTRUCT ps;
    HDC dc = BeginPaint(lv, &ps);
    RECT rc;
    GetClientRect(lv, &rc);
    const int w = rc.right, h = rc.bottom;
    if (w > 0 && h > 0 && !IsRectEmpty(&ps.rcPaint)) {
        HDC mem = CreateCompatibleDC(dc);
        HBITMAP bmp = CreateCompatibleBitmap(dc, w, h);
        HGDIOBJ old = SelectObject(mem, bmp);
        // Seule la zone à repeindre (élargie de 4 px : la copie des traits lit la colonne voisine).
        IntersectClipRect(mem, ps.rcPaint.left - 4, ps.rcPaint.top, ps.rcPaint.right + 4, ps.rcPaint.bottom);
        const COLORREF bk = (COLORREF)SendMessageW(lv, LVM_GETBKCOLOR, 0, 0);
        Theme_Fill(mem, rc, bk);
        DefSubclassProc(lv, WM_PRINTCLIENT, (WPARAM)mem, PRF_CLIENT);
        // Fenêtres enfants (en-tête de colonnes, saisie du renommage) : la liste n'a pas
        // WS_CLIPCHILDREN, la copie finale les écraserait.
        for (HWND ch = GetWindow(lv, GW_CHILD); ch; ch = GetWindow(ch, GW_HWNDNEXT)) {
            if (!IsWindowVisible(ch)) continue;
            RECT cr;
            GetWindowRect(ch, &cr);
            MapWindowPoints(HWND_DESKTOP, lv, (POINT*)&cr, 2);
            ExcludeClipRect(dc, cr.left, cr.top, cr.right, cr.bottom);
        }
        HWND hdr = ListView_GetHeader(lv);
        if (hdr && SendMessageW(lv, LVM_GETVIEW, 0, 0) == LV_VIEW_DETAILS) {
            RECT hr;
            GetWindowRect(hdr, &hr);
            MapWindowPoints(HWND_DESKTOP, lv, (POINT*)&hr, 2);
            const int top = IsWindowVisible(hdr) ? std::max(0L, hr.bottom) : 0;
            for (int i = 0, n = Header_GetItemCount(hdr); i < n; ++i) {
                RECT ir;
                if (!Header_GetItemRect(hdr, i, &ir)) continue;
                const int x = ir.right + hr.left;
                if (x < 3 || x > w || h <= top) continue;
                StretchBlt(mem, x - 2, top, 3, h - top, mem, x - 3, top, 1, h - top, SRCCOPY);
            }
        }
        BitBlt(dc, ps.rcPaint.left, ps.rcPaint.top, ps.rcPaint.right - ps.rcPaint.left,
               ps.rcPaint.bottom - ps.rcPaint.top, mem, ps.rcPaint.left, ps.rcPaint.top, SRCCOPY);
        SelectObject(mem, old);
        DeleteObject(bmp);
        DeleteDC(mem);
    }
    EndPaint(lv, &ps);
    return 0;
}
}  // namespace

// ── En-tête de colonnes (SysHeader32) : dessiné par nous ──
// Le bouton ▾ (HDF_SPLITBUTTON) reste celui de l'en-tête : on ne fait que le dessiner, ses clics
// passent par LVN_COLUMNDROPDOWN comme avant.
namespace {
void DrawChevron(HDC dc, int cx, int cy, bool up, COLORREF c, int dpi) {
    const int w = std::max(3, MulDiv(4, dpi, 96)), h = std::max(2, MulDiv(2, dpi, 96));
    POINT p[3] = {{cx - w, up ? cy + h : cy - h}, {cx, up ? cy - h : cy + h}, {cx + w, up ? cy + h : cy - h}};
    HGDIOBJ old = SelectObject(dc, Theme_Pen(c, std::max(1, MulDiv(1, dpi, 96))));
    Polyline(dc, p, 3);
    SelectObject(dc, old);
}
}  // namespace

LRESULT Theme_HeaderCustomDraw(NMCUSTOMDRAW* cd, COLORREF bk) {
    HWND hdr = cd->hdr.hwndFrom;
    HDC dc = cd->hdc;
    const ThemeColors& t = Theme();
    const int dpi = (int)GetDpiForWindow(hdr);
    auto S = [dpi](int v) { return MulDiv(v, dpi, 96); };
    switch (cd->dwDrawStage) {
        case CDDS_PREPAINT: {
            RECT r;
            GetClientRect(hdr, &r);
            Theme_Fill(dc, r, bk);
            return CDRF_NOTIFYITEMDRAW | CDRF_NOTIFYPOSTPAINT;
        }
        case CDDS_ITEMPREPAINT: {
            const int i = (int)cd->dwItemSpec;
            RECT r = cd->rc;
            const bool hot = (cd->uItemState & CDIS_HOT) != 0;
            Theme_Fill(dc, r, hot ? t.hover : bk);
            wchar_t text[260] = {};
            HDITEMW hi{};
            hi.mask = HDI_TEXT | HDI_FORMAT;
            hi.pszText = text;
            hi.cchTextMax = _countof(text);
            Header_GetItem(hdr, i, &hi);
            const bool up = (hi.fmt & HDF_SORTUP) != 0, down = (hi.fmt & HDF_SORTDOWN) != 0;
            RECT tr{r.left + S(8), r.top, r.right - S(8), r.bottom - S(1)};
            RECT dd{};
            if ((hi.fmt & HDF_SPLITBUTTON) && Header_GetItemDropDownRect(hdr, i, &dd)) {
                tr.right = std::min(tr.right, dd.left);
                if (hot) DrawChevron(dc, (dd.left + dd.right) / 2, (r.top + r.bottom) / 2, false, t.textDim, dpi);
            }
            if (up || down) {
                DrawChevron(dc, tr.right - S(4), (r.top + r.bottom) / 2, up, t.accentText, dpi);
                tr.right -= S(14);
            }
            const UINT align = (hi.fmt & HDF_RIGHT) ? DT_RIGHT : (hi.fmt & HDF_CENTER) ? DT_CENTER : DT_LEFT;
            if (tr.right > tr.left)
                Theme_Text(dc, text, -1, tr, up || down ? t.accentText : t.textDim, Theme_Font(ThemeFont::Small, (UINT)dpi),
                           DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | align);
            const RECT sep{r.right - 1, r.top + S(7), r.right, r.bottom - S(7)};  // séparateur discret
            Theme_Fill(dc, sep, t.border);
            return CDRF_SKIPDEFAULT;
        }
        case CDDS_POSTPAINT: {
            RECT rc;
            GetClientRect(hdr, &rc);
            LONG right = rc.left;  // au-delà de la dernière colonne : le fond, pas celui du thème
            for (int i = 0, n = Header_GetItemCount(hdr); i < n; ++i) {
                RECT ir;
                if (Header_GetItemRect(hdr, i, &ir)) right = std::max(right, ir.right);
            }
            if (right < rc.right) Theme_Fill(dc, {right, rc.top, rc.right, rc.bottom}, bk);
            Theme_Fill(dc, {rc.left, rc.bottom - std::max(1, S(1)), rc.right, rc.bottom}, t.border);
            return CDRF_DODEFAULT;
        }
    }
    return CDRF_DODEFAULT;
}

void Theme_ApplyListView(HWND lv, COLORREF bk, bool coverLines) {
    if (!lv) return;
    // Liste en « Explorer » sombre (barres de défilement sombres), en-tête en « ItemsView ».
    // Les traits verticaux que la liste trace entre les colonnes sont recouverts au dessin (ui.cpp).
    if (g_allowDarkForWindow) g_allowDarkForWindow(lv, true);
    SetWindowTheme(lv, L"DarkMode_Explorer", nullptr);
    if (HWND hdr = (HWND)SendMessageW(lv, 0x101F /*LVM_GETHEADER*/, 0, 0)) {
        if (g_allowDarkForWindow) g_allowDarkForWindow(hdr, true);
        SetWindowTheme(hdr, L"DarkMode_ItemsView", nullptr);
    }
    if (coverLines) SetWindowSubclass(lv, CoverLinesProc, 1, 0);
    SendMessageW(lv, 0x1001 /*LVM_SETBKCOLOR*/, 0, (LPARAM)bk);
    SendMessageW(lv, 0x1026 /*LVM_SETTEXTBKCOLOR*/, 0, (LPARAM)bk);
    SendMessageW(lv, 0x1024 /*LVM_SETTEXTCOLOR*/, 0, (LPARAM)Theme().text);
}

void Theme_ApplyTreeView(HWND tv, COLORREF bk) {
    if (!tv) return;
    Theme_ApplyControl(tv);
    SendMessageW(tv, 0x111D /*TVM_SETBKCOLOR*/, 0, (LPARAM)bk);
    SendMessageW(tv, 0x111E /*TVM_SETTEXTCOLOR*/, 0, (LPARAM)Theme().text);
    SendMessageW(tv, 0x1128 /*TVM_SETLINECOLOR*/, 0, (LPARAM)Theme().border);
}

void Theme_FillRound(HDC dc, const RECT& r, int radius, COLORREF fill, COLORREF border) {
    EnsureGdiplus();
    Gdiplus::Graphics g(dc);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
    Gdiplus::GraphicsPath p;
    const bool edge = border != CLR_INVALID;
    const float inset = edge ? 0.5f : 0.f;
    RoundPath(p, (float)r.left + inset, (float)r.top + inset, (float)(r.right - r.left) - 2 * inset,
              (float)(r.bottom - r.top) - 2 * inset, (float)radius);
    Gdiplus::SolidBrush b(ToColor(fill));
    g.FillPath(&b, &p);
    if (edge) {
        Gdiplus::Pen pen(ToColor(border), 1.f);
        g.DrawPath(&pen, &p);
    }
}

void Theme_FrameRound(HDC dc, const RECT& r, int radius, COLORREF border, int width) {
    EnsureGdiplus();
    Gdiplus::Graphics g(dc);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
    Gdiplus::GraphicsPath p;
    const float in = (float)width / 2.f;
    RoundPath(p, (float)r.left + in, (float)r.top + in, (float)(r.right - r.left) - 2 * in,
              (float)(r.bottom - r.top) - 2 * in, (float)radius);
    Gdiplus::Pen pen(ToColor(border), (float)width);
    g.DrawPath(&pen, &p);
}

void Theme_Fill(HDC dc, const RECT& r, COLORREF c) { FillRect(dc, &r, Theme_Brush(c)); }

void Theme_Text(HDC dc, const wchar_t* s, int len, RECT r, COLORREF c, HFONT f, UINT flags) {
    HGDIOBJ old = SelectObject(dc, f);
    const int mode = SetBkMode(dc, TRANSPARENT);
    const COLORREF oc = SetTextColor(dc, c);
    DrawTextW(dc, s, len, &r, flags | DT_NOPREFIX);
    SetTextColor(dc, oc);
    SetBkMode(dc, mode);
    SelectObject(dc, old);
}
