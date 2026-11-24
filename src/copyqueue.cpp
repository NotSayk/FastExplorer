#include "copyqueue.h"

#include "dlg.h"
#include "fileops.h"

#include <shlwapi.h>
#include <windowsx.h>

#include <algorithm>
#include <string>
#include <vector>

// Une carte par opération (fond `view`, rayon 7) : titre, destination, pourcentage, barre de
// progression, débit et temps restant. En pause : orange ; en attente : contour en pointillés.
// Un clic choisit la carte sur laquelle agissent les boutons du pied.

namespace {

enum { ID_PAUSE = 10, ID_NOW, ID_CANCEL };
constexpr UINT_PTR TIMER_REFRESH = 1;

HWND g_wnd, g_btnPause, g_btnNow, g_btnCancel;
std::vector<FileOpJob> g_jobs;  // ce qui est affiché, dans l'ordre des cartes
uint64_t g_selId = 0;           // carte choisie
int g_scroll = 0;               // défilement des cartes (pixels)

int S(int v) { return MulDiv(v, g_wnd ? (int)GetDpiForWindow(g_wnd) : 96, 96); }
UINT Dpi() { return g_wnd ? GetDpiForWindow(g_wnd) : 96; }
int FooterH() { return S(54); }
int CardH() { return S(92); }
int Gap() { return S(8); }
int Margin() { return S(12); }

std::wstring Size(uint64_t b) {
    wchar_t s[64];
    StrFormatByteSizeEx(b, SFBS_FLAGS_ROUND_TO_NEAREST_DISPLAYED_DIGIT, s, 64);
    return s;
}

std::wstring StateText(const FileOpJob& j) {
    if (!j.running) return j.paused ? L"Retenue" : L"En attente";
    if (j.shell) return L"En cours (fenêtre de Windows)";
    return j.paused ? L"En pause" : L"En cours";
}

// Avancement entre 0 et 1, ou -1 s'il n'est pas connu.
double Fraction(const FileOpJob& j) {
    if (!j.running || j.shell) return -1;
    if (j.bytesTotal) return (double)j.bytesDone / (double)j.bytesTotal;
    if (j.filesTotal) return (double)j.filesDone / (double)j.filesTotal;
    return -1;
}

std::wstring Remaining(uint64_t seconds) {
    if (seconds < 60) return std::to_wstring(std::max<uint64_t>(1, seconds)) + L" s restantes";
    if (seconds < 3600) return std::to_wstring((seconds + 30) / 60) + L" min restantes";
    return std::to_wstring(seconds / 3600) + L" h " + std::to_wstring(seconds % 3600 / 60) + L" min restantes";
}

// Ligne « tailles • débit • temps restant ».
std::wstring ProgressText(const FileOpJob& j) {
    if (!j.running) return j.paused ? L"Retenue : ne démarre pas tant qu'elle n'est pas reprise" : L"Attend son tour";
    if (j.shell) return L"Progression dans la fenêtre de Windows";
    if (!j.bytesTotal && !j.filesTotal) return L"Préparation…";
    std::wstring s;
    if (j.bytesTotal) {
        s = Size(j.bytesDone) + L" / " + Size(j.bytesTotal);
        const ULONGLONG ms = GetTickCount64() - j.start;
        if (ms > 1000 && !j.paused && j.bytesDone) {
            const uint64_t rate = j.bytesDone * 1000 / ms;
            s += L"  •  " + Size(rate) + L"/s";
            if (rate && j.bytesTotal > j.bytesDone) s += L"  •  " + Remaining((j.bytesTotal - j.bytesDone) / rate);
        }
    } else {
        s = std::to_wstring(j.filesDone) + L" / " + std::to_wstring(j.filesTotal) + L" éléments";
    }
    return s;
}

const FileOpJob* Selected() {
    for (const auto& j : g_jobs)
        if (j.id == g_selId) return &j;
    return nullptr;
}

void UpdateButtons() {
    const FileOpJob* j = Selected();
    EnableWindow(g_btnPause, j && !(j->running && j->shell));
    const wchar_t* pause = j && j->paused ? L"Reprendre" : L"Suspendre";
    wchar_t cur[32] = {};
    GetWindowTextW(g_btnPause, cur, 32);
    if (wcscmp(cur, pause) != 0) SetWindowTextW(g_btnPause, pause);
    EnableWindow(g_btnNow, j && !j->running);
    EnableWindow(g_btnCancel, j && !(j->running && j->shell));
}

RECT Body() {
    RECT rc;
    GetClientRect(g_wnd, &rc);
    rc.bottom = std::max(rc.top, rc.bottom - FooterH());
    return rc;
}

int ContentHeight() { return g_jobs.empty() ? 0 : (int)g_jobs.size() * (CardH() + Gap()) - Gap() + 2 * Margin(); }

void ClampScroll() {
    const RECT b = Body();
    g_scroll = std::clamp(g_scroll, 0, std::max(0, ContentHeight() - (int)(b.bottom - b.top)));
}

RECT CardRect(size_t i) {
    RECT rc;
    GetClientRect(g_wnd, &rc);
    const int top = Margin() + (int)i * (CardH() + Gap()) - g_scroll;
    return {Margin(), top, rc.right - Margin(), top + CardH()};
}

void EnsureVisible() {
    for (size_t i = 0; i < g_jobs.size(); ++i) {
        if (g_jobs[i].id != g_selId) continue;
        const RECT b = Body(), c = CardRect(i);
        if (c.top < b.top + Margin()) g_scroll -= b.top + Margin() - c.top;
        else if (c.bottom > b.bottom - Margin()) g_scroll += c.bottom - (b.bottom - Margin());
        ClampScroll();
    }
}

void Refresh() {
    g_jobs = FileOps_Jobs();
    if (!Selected()) g_selId = g_jobs.empty() ? 0 : g_jobs.front().id;
    ClampScroll();
    const RECT b = Body();
    InvalidateRect(g_wnd, &b, FALSE);
    UpdateButtons();
}

void Layout() {
    RECT rc;
    GetClientRect(g_wnd, &rc);
    const int bh = S(30), fy = rc.bottom - FooterH();
    int x = rc.right - S(16);
    for (HWND b : {g_btnCancel, g_btnNow, g_btnPause}) {
        const int w = Dlg_ButtonWidth(b);
        x -= w;
        MoveWindow(b, x, fy + (FooterH() - bh) / 2, w, bh, TRUE);
        x -= S(8);
    }
    ClampScroll();
    InvalidateRect(g_wnd, nullptr, FALSE);
}

void PaintCard(HDC dc, const FileOpJob& j, const RECT& r, bool selected) {
    const ThemeColors& t = Theme();
    const UINT dpi = Dpi();
    const bool pending = !j.running;
    const bool paused = j.paused;
    Theme_FillRound(dc, r, S(ThemeMetrics::kRadiusTile), t.view,
                    selected ? t.selEdge : pending ? CLR_INVALID : t.border);
    if (pending && !selected) Dlg_FrameDashed(dc, r, S(ThemeMetrics::kRadiusTile), t.borderStrong);

    const int px = S(14);
    RECT line{r.left + px, r.top + S(12), r.right - px, r.top + S(12) + S(18)};
    // Titre « Copie de 3 éléments » et destination « vers D:\Photos » sur deux lignes.
    std::wstring head = j.title, dest;
    if (const size_t v = j.title.rfind(L" vers "); v != std::wstring::npos) {
        head = j.title.substr(0, v);
        dest = j.title.substr(v + 1);
    }
    // À droite : pourcentage (accent), ou l'état (pause, attente).
    const double f = Fraction(j);
    std::wstring right;
    COLORREF rightColor = t.accentText;
    if (pending || paused || j.shell) {
        right = StateText(j);
        if (paused && f >= 0) right += L" · " + std::to_wstring((int)(f * 100)) + L" %";
        rightColor = paused ? t.warn : t.textFaint;
    } else if (f >= 0) {
        right = std::to_wstring((int)(f * 100)) + L" %";
    } else {
        right = StateText(j);
    }
    HFONT bold = Theme_Font(ThemeFont::UiBold, dpi), smallFont = Theme_Font(ThemeFont::Small, dpi);
    SIZE rs{};
    HGDIOBJ old = SelectObject(dc, bold);
    GetTextExtentPoint32W(dc, right.c_str(), (int)right.size(), &rs);
    SelectObject(dc, old);
    Theme_Text(dc, right.c_str(), (int)right.size(), line, rightColor, bold, DT_SINGLELINE | DT_VCENTER | DT_RIGHT);
    RECT tl = line;
    tl.right = std::max((int)tl.left, (int)(line.right - rs.cx - S(12)));
    Theme_Text(dc, head.c_str(), (int)head.size(), tl, pending ? t.textMid : t.textHi, bold,
               DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
    RECT dl{line.left, line.bottom + S(2), line.right, line.bottom + S(2) + S(16)};
    Theme_Text(dc, dest.c_str(), (int)dest.size(), dl, t.textFaint, smallFont, DT_SINGLELINE | DT_VCENTER | DT_PATH_ELLIPSIS);
    RECT bar{line.left, dl.bottom + S(8), line.right, dl.bottom + S(8) + S(4)};
    Dlg_PaintBar(dc, bar, f, paused, t.border);
    const std::wstring info = ProgressText(j);
    RECT il{line.left, bar.bottom + S(6), line.right, bar.bottom + S(6) + S(16)};
    Theme_Text(dc, info.c_str(), (int)info.size(), il, paused ? t.warn : t.textDim, smallFont,
               DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
}

void Paint(HWND h) {
    PAINTSTRUCT ps;
    HDC wdc = BeginPaint(h, &ps);
    RECT rc;
    GetClientRect(h, &rc);
    HDC dc = CreateCompatibleDC(wdc);
    HBITMAP bmp = CreateCompatibleBitmap(wdc, std::max(1, (int)rc.right), std::max(1, (int)rc.bottom));
    HGDIOBJ oldBmp = SelectObject(dc, bmp);
    const ThemeColors& t = Theme();
    Theme_Fill(dc, rc, t.window);
    const RECT body = Body();
    HRGN clip = CreateRectRgnIndirect(&body);
    SelectClipRgn(dc, clip);
    if (g_jobs.empty()) {
        // État vide, centré.
        const int g = S(40), cy = (body.top + body.bottom) / 2;
        RECT gr{(rc.right - g) / 2, cy - g - S(6), (rc.right + g) / 2, cy - S(6)};
        Glyph_Draw(dc, Glyph::Queue, gr, t.textFaint, g);
        const wchar_t* msg = L"Aucune copie en cours ni en attente.";
        Theme_Text(dc, msg, -1, RECT{body.left, cy + S(6), body.right, cy + S(30)}, t.textDim, Theme_Font(ThemeFont::Ui, Dpi()),
                   DT_SINGLELINE | DT_CENTER | DT_VCENTER);
    }
    for (size_t i = 0; i < g_jobs.size(); ++i) {
        const RECT c = CardRect(i);
        if (c.bottom < body.top || c.top > body.bottom) continue;
        PaintCard(dc, g_jobs[i], c, g_jobs[i].id == g_selId);
    }
    SelectClipRgn(dc, nullptr);
    DeleteObject(clip);
    Theme_Fill(dc, RECT{0, body.bottom, rc.right, body.bottom + std::max(1, S(1))}, t.border);
    BitBlt(wdc, ps.rcPaint.left, ps.rcPaint.top, ps.rcPaint.right - ps.rcPaint.left, ps.rcPaint.bottom - ps.rcPaint.top, dc,
           ps.rcPaint.left, ps.rcPaint.top, SRCCOPY);
    SelectObject(dc, oldBmp);
    DeleteObject(bmp);
    DeleteDC(dc);
    EndPaint(h, &ps);
}

void Select(size_t i) {
    if (i >= g_jobs.size()) return;
    g_selId = g_jobs[i].id;
    EnsureVisible();
    InvalidateRect(g_wnd, nullptr, FALSE);
    UpdateButtons();
}

size_t SelectedIndex() {
    for (size_t i = 0; i < g_jobs.size(); ++i)
        if (g_jobs[i].id == g_selId) return i;
    return 0;
}

LRESULT CALLBACK Proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    LRESULT themed = 0;
    if (Dlg_ThemeMessage(h, msg, wp, lp, themed)) return themed;
    switch (msg) {
        case WM_CREATE: {
            g_wnd = h;
            Theme_ApplyWindow(h);
            g_btnPause = Dlg_Button(h, ID_PAUSE, L"Suspendre");
            g_btnNow = Dlg_Button(h, ID_NOW, L"Démarrer maintenant");
            g_btnCancel = Dlg_Button(h, ID_CANCEL, L"Annuler", DlgBtn::Danger);
            Refresh();
            SetTimer(h, TIMER_REFRESH, 300, nullptr);
            return 0;
        }
        case WM_ERASEBKGND: return 1;
        case WM_PAINT: Paint(h); return 0;
        case WM_SIZE: Layout(); return 0;
        case WM_DPICHANGED: {
            const RECT* r = (const RECT*)lp;
            Dlg_RefreshFonts(h);
            SetWindowPos(h, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
            Layout();
            return 0;
        }
        case WM_TIMER: Refresh(); return 0;
        case WM_LBUTTONDOWN: {
            SetFocus(h);
            const POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            const RECT b = Body();
            if (!PtInRect(&b, pt)) return 0;
            for (size_t i = 0; i < g_jobs.size(); ++i) {
                const RECT c = CardRect(i);
                if (PtInRect(&c, pt)) Select(i);
            }
            return 0;
        }
        case WM_MOUSEWHEEL:
            g_scroll -= GET_WHEEL_DELTA_WPARAM(wp) * S(48) / WHEEL_DELTA;
            ClampScroll();
            InvalidateRect(h, nullptr, FALSE);
            return 0;
        case WM_COMMAND: {
            const FileOpJob* j = Selected();
            if (!j) return 0;
            switch (LOWORD(wp)) {
                case ID_PAUSE: FileOps_Pause(j->id, !j->paused); break;
                case ID_NOW: FileOps_StartNow(j->id); break;
                case ID_CANCEL: FileOps_CancelJob(j->id); break;
                default: return 0;
            }
            Refresh();
            return 0;
        }
        case WM_KEYDOWN:
            if (wp == VK_ESCAPE) DestroyWindow(h);
            else if (wp == VK_DOWN && !g_jobs.empty()) Select(std::min(g_jobs.size() - 1, SelectedIndex() + 1));
            else if (wp == VK_UP && !g_jobs.empty()) Select(SelectedIndex() ? SelectedIndex() - 1 : 0);
            else if (wp == VK_HOME) Select(0);
            else if (wp == VK_END && !g_jobs.empty()) Select(g_jobs.size() - 1);
            return 0;
        case WM_CLOSE: DestroyWindow(h); return 0;
        case WM_DESTROY:
            KillTimer(h, TIMER_REFRESH);
            g_wnd = nullptr;
            g_jobs.clear();
            g_selId = 0;
            g_scroll = 0;
            return 0;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

}  // namespace

bool CopyQueue_Visible() { return g_wnd && IsWindowVisible(g_wnd); }

void CopyQueue_Show(HWND owner, bool activate) {
    if (g_wnd) {
        if (activate) {
            ShowWindow(g_wnd, SW_SHOWNORMAL);
            SetForegroundWindow(g_wnd);
        } else if (!IsWindowVisible(g_wnd) || IsIconic(g_wnd)) {
            ShowWindow(g_wnd, SW_SHOWNOACTIVATE);
        }
        return;
    }
    HINSTANCE inst = (HINSTANCE)GetWindowLongPtrW(owner, GWLP_HINSTANCE);
    static bool registered = false;
    if (!registered) {
        WNDCLASSW wc{};
        wc.lpfnWndProc = Proc;
        wc.hInstance = inst;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.hIcon = (HICON)SendMessageW(owner, WM_GETICON, ICON_SMALL, 0);
        wc.lpszClassName = L"FastExplorerCopyQueue";
        registered = RegisterClassW(&wc) != 0;
    }
    // En bas à droite de la fenêtre principale, sur son écran.
    const int dpi = (int)GetDpiForWindow(owner);
    const int w = MulDiv(560, dpi, 96), hgt = MulDiv(380, dpi, 96);
    RECT o;
    GetWindowRect(owner, &o);
    MONITORINFO mi{sizeof mi};
    GetMonitorInfoW(MonitorFromWindow(owner, MONITOR_DEFAULTTONEAREST), &mi);
    const RECT& wa = mi.rcWork;
    int x = std::clamp((int)o.right - w - MulDiv(24, dpi, 96), (int)wa.left, std::max((int)wa.left, (int)wa.right - w));
    int y = std::clamp((int)o.bottom - hgt - MulDiv(48, dpi, 96), (int)wa.top, std::max((int)wa.top, (int)wa.bottom - hgt));
    CreateWindowExW(0, L"FastExplorerCopyQueue", L"File d'attente des copies",
                    WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_THICKFRAME | WS_MINIMIZEBOX | WS_CLIPCHILDREN, x, y, w, hgt,
                    owner, nullptr, inst, nullptr);
    if (g_wnd) {
        ShowWindow(g_wnd, activate ? SW_SHOWNORMAL : SW_SHOWNOACTIVATE);
        Layout();
    }
}
