#include "term.h"

#include "glyphs.h"
#include "theme.h"

#include <commctrl.h>
#include <richedit.h>

#include <algorithm>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace {

constexpr UINT WM_TERM_OUTPUT = WM_APP + 1;
constexpr wchar_t kMarkOpen = 1, kMarkClose = 2;  // « commande finie, dossier courant » envoyé par le script
constexpr size_t kMaxOutput = 400000;               // caractères gardés dans la sortie

// Ce que le thread de lecture partage avec l'interface (survit à la fenêtre si besoin).
struct Shared {
    std::mutex lock;
    std::wstring text;
    bool ended = false;
};

struct Terminal {
    HWND wnd = nullptr, out = nullptr, prompt = nullptr, input = nullptr;
    HFONT font = nullptr;  // police Code du thème (en cache, jamais détruite ici)
    HANDLE job = nullptr, process = nullptr, stdinW = nullptr;
    std::shared_ptr<Shared> shared;
    std::wstring pending;   // sortie reçue en partie (marqueur coupé)
    std::wstring location;  // dossier courant de PowerShell
    std::wstring wantDir;   // dossier de l'explorateur, à rejoindre dès que possible
    int busy = 0;           // commandes envoyées dont on attend la fin
    int silent = 0;         // dont l'écho est caché (Set-Location automatiques)
    std::vector<std::wstring> history;
    size_t histAt = 0;
    bool shown = false;
    AnsiParser ansi;  // couleurs de la sortie (séquences coupées entre deux lectures comprises)
} g;

// Mesures (px à 96 ppp) : en-tête, marge, ligne de saisie.
constexpr int kHeaderH = 30, kPad = 8, kInputH = 30;

int Px(int v) { return MulDiv(v, g.wnd ? (int)GetDpiForWindow(g.wnd) : 96, 96); }
// « Blanc x % » posé sur le fond du terminal (textHi tient lieu de blanc : aucune couleur en dur).
COLORREF White(int pct) { return Theme_Blend(Theme().textHi, Theme().code, pct * 255 / 100); }
COLORREF InputFill() { return White(3); }

// Cadre de la ligne de saisie (coordonnées du volet).
RECT InputFrame() {
    RECT rc;
    GetClientRect(g.wnd, &rc);
    return {Px(kPad), rc.bottom - Px(kPad) - Px(kInputH), rc.right - Px(kPad), rc.bottom - Px(kPad)};
}

std::string Utf8(const std::wstring& w) {
    if (w.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s((size_t)n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), s.data(), n, nullptr, nullptr);
    return s;
}

bool FileSystemDir(const std::wstring& d) {
    return (d.size() >= 3 && d[1] == L':' && d[2] == L'\\') || (d.size() > 2 && d[0] == L'\\' && d[1] == L'\\' && d[2] != L'?');
}

// Morceau de sortie en couleurs d'écran. bg : CLR_INVALID = fond du terminal.
struct Colored {
    std::wstring text;
    COLORREF fg;
    COLORREF bg = CLR_INVALID;
    bool bold = false, underline = false;
};

// Couleur xterm : 0–15 du thème, 16–231 cube 6×6×6, 232–255 gris (formules standard), sinon 24 bits.
COLORREF Xterm(int c) {
    if (c & kAnsiRgb) return RGB((c >> 16) & 0xFF, (c >> 8) & 0xFF, c & 0xFF);
    if (c < 16) return Theme().ansi[c];
    if (c < 232) {
        c -= 16;
        auto level = [](int v) { return (BYTE)(v ? 55 + v * 40 : 0); };
        return RGB(level(c / 36), level(c / 6 % 6), level(c % 6));
    }
    const BYTE v = (BYTE)(8 + (c - 232) * 10);
    return RGB(v, v, v);
}

Colored ToScreen(const AnsiRun& r) {
    const ThemeColors& t = Theme();
    const AnsiStyle& s = r.style;
    const int fgi = s.bold && s.fg >= 0 && s.fg < 8 ? s.fg + 8 : s.fg;  // gras : couleur vive, comme les terminaux
    COLORREF fg = fgi < 0 ? (s.bold ? t.textHi : t.text) : Xterm(fgi);
    COLORREF bg = s.bg < 0 ? CLR_INVALID : Xterm(s.bg);
    if (s.inverse) {
        const COLORREF b = bg == CLR_INVALID ? t.code : bg;
        bg = fg;
        fg = b;
    }
    if (s.dim) fg = Theme_Blend(fg, bg == CLR_INVALID ? t.code : bg, 150);
    return {r.text, fg, bg, s.bold, s.underline};
}

LONG OutLength() {  // en positions du RichEdit (fin de paragraphe = 1)
    GETTEXTLENGTHEX gl{GTL_NUMCHARS | GTL_PRECISE, 1200};
    return (LONG)SendMessageW(g.out, EM_GETTEXTLENGTHEX, (WPARAM)&gl, 0);
}

void AppendRuns(const std::vector<Colored>& runs) {
    std::vector<std::pair<std::wstring, const Colored*>> parts;
    size_t total = 0;
    for (const Colored& r : runs) {
        std::wstring t;  // paragraphes du RichEdit : \r
        t.reserve(r.text.size());
        for (wchar_t c : r.text) {
            if (c == L'\n') t += L'\r';
            else if (c == L'\t' || c >= 32) t += c;
        }
        if (t.empty()) continue;
        total += t.size();
        parts.emplace_back(std::move(t), &r);
    }
    if (parts.empty()) return;
    SendMessageW(g.out, WM_SETREDRAW, FALSE, 0);
    LONG len = OutLength();
    if ((size_t)len + total > kMaxOutput) {  // trop long : on retire le début
        SendMessageW(g.out, EM_SETSEL, 0, (LPARAM)(kMaxOutput / 3));
        SendMessageW(g.out, EM_REPLACESEL, FALSE, (LPARAM)L"");
        len = OutLength();
    }
    for (const auto& [text, r] : parts) {
        SendMessageW(g.out, EM_SETSEL, len, len);
        CHARFORMAT2W cf{};
        cf.cbSize = sizeof cf;
        cf.dwMask = CFM_COLOR | CFM_BACKCOLOR | CFM_BOLD | CFM_UNDERLINE;
        cf.crTextColor = r->fg;
        cf.crBackColor = r->bg == CLR_INVALID ? 0 : r->bg;
        cf.dwEffects = (r->bold ? CFE_BOLD : 0) | (r->underline ? CFE_UNDERLINE : 0) |
                       (r->bg == CLR_INVALID ? CFE_AUTOBACKCOLOR : 0);
        SendMessageW(g.out, EM_SETCHARFORMAT, SCF_SELECTION, (LPARAM)&cf);
        SendMessageW(g.out, EM_REPLACESEL, FALSE, (LPARAM)text.c_str());
        len += (LONG)text.size();
    }
    SendMessageW(g.out, WM_SETREDRAW, TRUE, 0);
    SendMessageW(g.out, WM_VSCROLL, SB_BOTTOM, 0);
    InvalidateRect(g.out, nullptr, FALSE);
}

void Append(const std::wstring& raw) { AppendRuns({{raw, Theme().text}}); }

void SetPrompt() {
    const std::wstring p = L"PS " + g.location + L">";
    wchar_t cur[1024] = {};
    GetWindowTextW(g.prompt, cur, 1024);
    if (p == cur) return;
    SetWindowTextW(g.prompt, p.c_str());
    SendMessageW(g.wnd, WM_SIZE, 0, 0);
    InvalidateRect(g.prompt, nullptr, FALSE);
}

// Invite dessinée en deux couleurs : « PS » et « > » en accent, le chemin en `visited`.
void DrawPrompt(const DRAWITEMSTRUCT& di) {
    const ThemeColors& t = Theme();
    HDC dc = di.hDC;
    const RECT r = di.rcItem;
    Theme_Fill(dc, r, InputFill());
    HGDIOBJ old = SelectObject(dc, g.font ? g.font : GetStockObject(DEFAULT_GUI_FONT));
    SetBkMode(dc, TRANSPARENT);
    SIZE hs{}, ts{};
    GetTextExtentPoint32W(dc, L"PS ", 3, &hs);
    GetTextExtentPoint32W(dc, L">", 1, &ts);
    const UINT fl = DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX;
    RECT h = r;
    SetTextColor(dc, t.accentHi);
    DrawTextW(dc, L"PS ", 3, &h, fl);
    std::wstring path = g.location;
    RECT p{r.left + hs.cx, r.top, std::max<LONG>(r.left + hs.cx, r.right - ts.cx), r.bottom};
    RECT used = p;  // largeur réelle du chemin, une fois abrégé
    DrawTextW(dc, path.data(), (int)path.size(), &used, fl | DT_PATH_ELLIPSIS | DT_CALCRECT);
    SetTextColor(dc, t.visited);
    DrawTextW(dc, path.data(), (int)path.size(), &p, fl | DT_PATH_ELLIPSIS);
    RECT e{std::min(used.right, p.right), r.top, r.right, r.bottom};
    SetTextColor(dc, t.accentHi);
    DrawTextW(dc, L">", 1, &e, fl);
    SelectObject(dc, old);
}

// En-tête (glyphe, titre, rappel) puis cadre arrondi de la saisie.
void Paint(HDC dc) {
    const ThemeColors& t = Theme();
    const UINT dpi = GetDpiForWindow(g.wnd);
    RECT rc;
    GetClientRect(g.wnd, &rc);
    Theme_Fill(dc, rc, t.code);
    Theme_Fill(dc, RECT{0, 0, rc.right, 1}, t.border);  // séparation d'avec la liste
    const int hh = Px(kHeaderH);
    Theme_Fill(dc, RECT{0, hh - 1, rc.right, hh}, t.border);
    const RECT gl{Px(kPad + 2), 0, Px(kPad + 2) + Px(16), hh};
    Glyph_Draw(dc, Glyph::Terminal, gl, t.accentText, Px(16));
    RECT tx{gl.right + Px(8), 0, rc.right - Px(kPad), hh};
    HFONT bold = Theme_Font(ThemeFont::UiBold, dpi), smallFont = Theme_Font(ThemeFont::Small, dpi);
    const wchar_t* title = L"Terminal";
    Theme_Text(dc, title, -1, tx, t.textDim, bold, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    HGDIOBJ old = SelectObject(dc, bold);
    SIZE ts{};
    GetTextExtentPoint32W(dc, title, (int)wcslen(title), &ts);
    SelectObject(dc, old);
    tx.left += ts.cx + Px(10);
    Theme_Text(dc, L"PowerShell · suit le dossier affiché", -1, tx, t.textFaint, smallFont,
               DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    Theme_FillRound(dc, InputFrame(), Px(ThemeMetrics::kRadiusRow), InputFill(), White(8));
}

void Send(const std::wstring& line, bool echo) {
    if (!g.stdinW) return;
    if (echo) {  // comme l'invite : « PS » et « > » en accent, le chemin en `visited`
        const ThemeColors& t = Theme();
        AppendRuns({{L"PS ", t.accentHi}, {g.location, t.visited}, {L"> ", t.accentHi}, {line + L"\n", t.textHi}});
    }
    else ++g.silent;
    const std::string s = Utf8(line) + "\n";
    DWORD w = 0;
    WriteFile(g.stdinW, s.data(), (DWORD)s.size(), &w, nullptr);
    ++g.busy;
}

// Rejoint le dossier de l'explorateur si PowerShell est libre.
void FollowDir() {
    if (g.busy || !g.stdinW || g.wantDir.empty() || !FileSystemDir(g.wantDir)) return;
    if (_wcsicmp(g.wantDir.c_str(), g.location.c_str()) == 0) return;
    Send(Term_CdCommand(g.wantDir), false);
}

// Script lancé par -EncodedCommand : lit une ligne, l'exécute (point : variables et fonctions gardées, erreurs
// comprises dans la sortie), écrit 0x01 dossier 0x02.
const wchar_t kScript[] =
    L"$ProgressPreference='SilentlyContinue'\n"
    L"$u=New-Object Text.UTF8Encoding $false\n"
    L"[Console]::InputEncoding=$u;[Console]::OutputEncoding=$u;$OutputEncoding=$u\n"
    L"$__in=[Console]::In\n"
    L"function __fe_done{[Console]::Out.Write([string][char]1+(Get-Location).ProviderPath+[char]2);[Console]::Out.Flush()}\n"
    L"__fe_done\n"
    L"while(($__l=$__in.ReadLine()) -ne $null){\n"
    L" try{. ([scriptblock]::Create($__l)) 2>&1|Out-String -Stream -Width 200|ForEach-Object{[Console]::Out.WriteLine($_)}}\n"
    L" catch{[Console]::Out.WriteLine(($_|Out-String).TrimEnd())}\n"
    L" __fe_done\n"
    L"}\n";

void Stop() {
    if (g.job) {
        TerminateJobObject(g.job, 1);
        CloseHandle(g.job);
        g.job = nullptr;
    }
    if (g.process) CloseHandle(g.process), g.process = nullptr;
    if (g.stdinW) CloseHandle(g.stdinW), g.stdinW = nullptr;
    if (g.shared) {
        std::lock_guard<std::mutex> l(g.shared->lock);
        g.shared->ended = true;  // le thread de lecture se termine avec le tuyau ; ses restes sont ignorés
    }
    g.shared.reset();
    g.busy = g.silent = 0;
    g.pending.clear();
    g.ansi = {};  // nouveau PowerShell : couleurs par défaut
}

bool Start(const std::wstring& dir) {
    Stop();
    SECURITY_ATTRIBUTES sa{sizeof sa, nullptr, TRUE};
    HANDLE inR = nullptr, inW = nullptr, outR = nullptr, outW = nullptr;
    if (!CreatePipe(&inR, &inW, &sa, 0)) return false;
    if (!CreatePipe(&outR, &outW, &sa, 0)) {
        CloseHandle(inR), CloseHandle(inW);
        return false;
    }
    SetHandleInformation(inW, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(outR, HANDLE_FLAG_INHERIT, 0);
    wchar_t sys[MAX_PATH];
    GetSystemDirectoryW(sys, MAX_PATH);
    std::wstring cmd = L"\"" + std::wstring(sys) +
                       L"\\WindowsPowerShell\\v1.0\\powershell.exe\" -NoLogo -NoProfile -NonInteractive -OutputFormat Text -ExecutionPolicy Bypass "
                       L"-EncodedCommand " +
                       Term_Base64(kScript);
    STARTUPINFOW si{sizeof si};
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    si.hStdInput = inR;
    si.hStdOutput = outW;
    si.hStdError = outW;
    PROCESS_INFORMATION pi{};
    std::wstring cwd = FileSystemDir(dir) ? dir : L"";
    if (cwd.empty()) {
        wchar_t prof[MAX_PATH] = {};
        if (GetEnvironmentVariableW(L"USERPROFILE", prof, MAX_PATH)) cwd = prof;
    }
    const BOOL ok = CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW | CREATE_SUSPENDED,
                                   nullptr, cwd.empty() ? nullptr : cwd.c_str(), &si, &pi);
    CloseHandle(inR);
    CloseHandle(outW);
    if (!ok) {
        CloseHandle(inW), CloseHandle(outR);
        Append(L"PowerShell n'a pas pu démarrer (erreur " + std::to_wstring(GetLastError()) + L").\n");
        return false;
    }
    // Tâche : fermer le terminal arrête aussi ce que PowerShell a lancé.
    g.job = CreateJobObjectW(nullptr, nullptr);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION li{};
    li.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (g.job) {
        SetInformationJobObject(g.job, JobObjectExtendedLimitInformation, &li, sizeof li);
        AssignProcessToJobObject(g.job, pi.hProcess);
    }
    ResumeThread(pi.hThread);
    CloseHandle(pi.hThread);
    g.process = pi.hProcess;
    g.stdinW = inW;
    g.location = cwd;
    g.busy = 1;  // jusqu'au premier marqueur : le script démarre
    g.silent = 1;
    g.shared = std::make_shared<Shared>();
    std::shared_ptr<Shared> sh = g.shared;
    HWND wnd = g.wnd;
    std::thread([sh, outR, wnd] {
        std::string carry;  // octets d'un caractère UTF-8 coupé
        char buf[8192];
        DWORD got = 0;
        while (ReadFile(outR, buf, sizeof buf, &got, nullptr) && got) {
            carry.append(buf, got);
            size_t keep = 0;  // fin incomplète : gardée pour la lecture suivante
            for (size_t i = carry.size(); i > 0 && carry.size() - i < 4; --i) {
                const unsigned char c = (unsigned char)carry[i - 1];
                if ((c & 0xC0) == 0x80) continue;
                const size_t need = c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : c >= 0xC0 ? 2 : 1;
                if (carry.size() - (i - 1) < need) keep = carry.size() - (i - 1);
                break;
            }
            const int n = (int)(carry.size() - keep);
            std::wstring w;
            if (n > 0) {
                w.resize((size_t)MultiByteToWideChar(CP_UTF8, 0, carry.data(), n, nullptr, 0));
                MultiByteToWideChar(CP_UTF8, 0, carry.data(), n, w.data(), (int)w.size());
            }
            carry.erase(0, (size_t)n);
            {
                std::lock_guard<std::mutex> l(sh->lock);
                if (sh->ended) break;
                sh->text += w;
            }
            PostMessageW(wnd, WM_TERM_OUTPUT, 0, 0);
        }
        CloseHandle(outR);
        {
            std::lock_guard<std::mutex> l(sh->lock);
            if (sh->ended) return;
            sh->ended = true;
        }
        PostMessageW(wnd, WM_TERM_OUTPUT, 1, 0);
    }).detach();
    SetPrompt();
    return true;
}

void OnOutput() {
    if (!g.shared) return;
    std::wstring t;
    bool ended = false;
    {
        std::lock_guard<std::mutex> l(g.shared->lock);
        t.swap(g.shared->text);
        ended = g.shared->ended;
    }
    g.pending += t;
    std::wstring show;
    for (;;) {
        const size_t a = g.pending.find(kMarkOpen);
        if (a == std::wstring::npos) {
            show += g.pending;
            g.pending.clear();
            break;
        }
        const size_t b = g.pending.find(kMarkClose, a);
        if (b == std::wstring::npos) {  // marqueur pas encore complet
            show += g.pending.substr(0, a);
            g.pending.erase(0, a);
            break;
        }
        show += g.pending.substr(0, a);
        g.location = g.pending.substr(a + 1, b - a - 1);
        g.pending.erase(0, b + 1);
        if (g.busy) --g.busy;
        if (g.silent) --g.silent;
    }
    std::vector<Colored> runs;
    for (const AnsiRun& r : g.ansi.Feed(show)) runs.push_back(ToScreen(r));
    AppendRuns(runs);
    SetPrompt();
    if (ended) {
        Append(L"\n[PowerShell s'est arrêté. Entrée : le relancer]\n");
        Stop();
        return;
    }
    FollowDir();
}

void Submit() {
    const int n = GetWindowTextLengthW(g.input);
    std::wstring line((size_t)n, L'\0');
    GetWindowTextW(g.input, line.data(), n + 1);
    SetWindowTextW(g.input, L"");
    if (!g.stdinW) {  // arrêté : on relance
        Start(g.wantDir.empty() ? g.location : g.wantDir);
        if (line.empty()) return;
    }
    std::wstring trimmed = line;
    while (!trimmed.empty() && iswspace(trimmed.back())) trimmed.pop_back();
    while (!trimmed.empty() && iswspace(trimmed.front())) trimmed.erase(0, 1);
    if (!trimmed.empty() && (g.history.empty() || g.history.back() != trimmed)) g.history.push_back(trimmed);
    g.histAt = g.history.size();
    if (_wcsicmp(trimmed.c_str(), L"cls") == 0 || _wcsicmp(trimmed.c_str(), L"clear") == 0) {
        SetWindowTextW(g.out, L"");
        return;
    }
    if (_wcsicmp(trimmed.c_str(), L"exit") == 0) {
        Term_Show(false, L"");
        SetFocus(GetParent(g.wnd));
        return;
    }
    Send(line, true);
}

LRESULT CALLBACK InputProc(HWND h, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR) {
    if (msg == WM_KEYDOWN) {
        const bool ctrl = GetKeyState(VK_CONTROL) < 0;
        switch (wp) {
            case VK_RETURN: Submit(); return 0;
            case VK_ESCAPE: SetWindowTextW(h, L""); return 0;
            case VK_UP:
            case VK_DOWN: {
                if (g.history.empty()) return 0;
                if (wp == VK_UP && g.histAt > 0) --g.histAt;
                if (wp == VK_DOWN && g.histAt < g.history.size()) ++g.histAt;
                const std::wstring t = g.histAt < g.history.size() ? g.history[g.histAt] : L"";
                SetWindowTextW(h, t.c_str());
                SendMessageW(h, EM_SETSEL, t.size(), t.size());
                return 0;
            }
            case 'C': {
                DWORD s = 0, e = 0;
                SendMessageW(h, EM_GETSEL, (WPARAM)&s, (LPARAM)&e);
                if (ctrl && s == e && g.busy && g.stdinW) {  // Ctrl+C sans sélection : arrête la commande
                    Append(L"^C\n[Commande arrêtée]\n");
                    const std::wstring at = g.location;
                    Start(at);
                    return 0;
                }
                break;
            }
            case 'L':
                if (ctrl) {
                    SetWindowTextW(g.out, L"");
                    return 0;
                }
                break;
        }
    }
    if (msg == WM_CHAR && (wp == L'\r' || wp == 27 || wp == 12 /* Ctrl+L */)) return 0;
    return DefSubclassProc(h, msg, wp, lp);
}

LRESULT CALLBACK TermProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_SIZE: {
            RECT rc;
            GetClientRect(h, &rc);
            HDC dc = GetDC(h);
            HGDIOBJ old = SelectObject(dc, g.font ? g.font : GetStockObject(DEFAULT_GUI_FONT));
            TEXTMETRICW tm{};
            GetTextMetricsW(dc, &tm);
            SIZE ps{}, loc{};
            GetTextExtentPoint32W(dc, L"PS >", 4, &ps);
            GetTextExtentPoint32W(dc, g.location.c_str(), (int)g.location.size(), &loc);
            SelectObject(dc, old);
            ReleaseDC(h, dc);
            const RECT f = InputFrame();
            const int inner = Px(10), fw = f.right - f.left;
            const int promptW = std::min<int>(ps.cx + loc.cx + Px(8), fw * 2 / 5);
            const int lineH = std::min<int>(tm.tmHeight + Px(2), f.bottom - f.top - 2);
            const int ly = f.top + (f.bottom - f.top - lineH) / 2;
            const int top = Px(kHeaderH) + Px(4);
            MoveWindow(g.out, Px(kPad), top, std::max(0, (int)rc.right - 2 * Px(kPad)), std::max(0, (int)f.top - Px(6) - top),
                       TRUE);
            MoveWindow(g.prompt, f.left + inner, ly, promptW, lineH, TRUE);
            MoveWindow(g.input, f.left + inner + promptW, ly, std::max(0, fw - 2 * inner - promptW), lineH, TRUE);
            InvalidateRect(h, nullptr, TRUE);
            return 0;
        }
        case WM_ERASEBKGND: Paint((HDC)wp); return 1;
        case WM_DRAWITEM:
            if (((DRAWITEMSTRUCT*)lp)->hwndItem == g.prompt) {
                DrawPrompt(*(DRAWITEMSTRUCT*)lp);
                return TRUE;
            }
            break;
        case WM_CTLCOLORSTATIC:  // sortie (lecture seule)
            SetBkColor((HDC)wp, Theme().code);
            SetTextColor((HDC)wp, Theme().text);
            return (LRESULT)Theme_Brush(Theme().code);
        case WM_CTLCOLOREDIT:  // saisie, dans son cadre
            SetBkColor((HDC)wp, InputFill());
            SetTextColor((HDC)wp, Theme().text);
            return (LRESULT)Theme_Brush(InputFill());
        case WM_TERM_OUTPUT: OnOutput(); return 0;
        case WM_SETFOCUS: SetFocus(g.input); return 0;
        case WM_LBUTTONDOWN: SetFocus(g.input); return 0;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

}  // namespace

std::wstring Term_CdCommand(const std::wstring& dir) {
    std::wstring q;
    for (wchar_t c : dir) {
        q += c;
        if (c == L'\'' || c == L'‘' || c == L'’') q += c;  // PowerShell : guillemet simple doublé
    }
    return L"Set-Location -LiteralPath '" + q + L"'";
}

std::wstring Term_Base64(const std::wstring& utf16) {
    static const char* k = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::vector<unsigned char> b;
    b.reserve(utf16.size() * 2);
    for (wchar_t c : utf16) {
        b.push_back((unsigned char)(c & 0xFF));
        b.push_back((unsigned char)((c >> 8) & 0xFF));
    }
    std::wstring out;
    out.reserve((b.size() + 2) / 3 * 4);
    for (size_t i = 0; i < b.size(); i += 3) {
        const unsigned v = (unsigned)b[i] << 16 | (i + 1 < b.size() ? (unsigned)b[i + 1] << 8 : 0) |
                           (i + 2 < b.size() ? (unsigned)b[i + 2] : 0);
        out += (wchar_t)k[(v >> 18) & 63];
        out += (wchar_t)k[(v >> 12) & 63];
        out += i + 1 < b.size() ? (wchar_t)k[(v >> 6) & 63] : L'=';
        out += i + 2 < b.size() ? (wchar_t)k[v & 63] : L'=';
    }
    return out;
}

namespace {

// ESC [ params m : paramètres séparés par ';' (ou ':', sous-paramètres), vide = 0.
void ApplySgr(AnsiStyle& s, const std::wstring& params) {
    std::vector<int> p;
    int v = 0;
    bool any = false;
    for (wchar_t c : params) {
        if (c >= L'0' && c <= L'9') {
            v = std::min(v * 10 + (c - L'0'), 1 << 24);
            any = true;
        } else if (c == L';' || c == L':') {
            p.push_back(any ? v : 0);
            v = 0;
            any = false;
        } else {
            return;  // ESC [ ? … m et autres variantes privées : ignorées
        }
    }
    p.push_back(any ? v : 0);
    for (size_t i = 0; i < p.size(); ++i) {
        const int n = p[i];
        // 38 / 48 : 5;index ou 2;r;g;b
        auto extended = [&](int& target) {
            if (i + 2 < p.size() && p[i + 1] == 5) {
                target = std::clamp(p[i + 2], 0, 255);
                i += 2;
            } else if (i + 4 < p.size() && p[i + 1] == 2) {
                target = kAnsiRgb | (std::clamp(p[i + 2], 0, 255) << 16) | (std::clamp(p[i + 3], 0, 255) << 8) |
                         std::clamp(p[i + 4], 0, 255);
                i += 4;
            } else {
                i = p.size();  // forme inconnue : le reste de la séquence n'est pas fiable
            }
        };
        if (n == 0) s = {};
        else if (n == 1) s.bold = true;
        else if (n == 2) s.dim = true;
        else if (n == 22) s.bold = s.dim = false;
        else if (n == 4) s.underline = true;
        else if (n == 24) s.underline = false;
        else if (n == 7) s.inverse = true;
        else if (n == 27) s.inverse = false;
        else if (n >= 30 && n <= 37) s.fg = n - 30;
        else if (n == 38) extended(s.fg);
        else if (n == 39) s.fg = -1;
        else if (n >= 40 && n <= 47) s.bg = n - 40;
        else if (n == 48) extended(s.bg);
        else if (n == 49) s.bg = -1;
        else if (n >= 90 && n <= 97) s.fg = 8 + n - 90;
        else if (n >= 100 && n <= 107) s.bg = 8 + n - 100;
    }
}

constexpr size_t kMaxCarry = 4096;  // séquence jamais terminée : abandonnée au-delà

}  // namespace

std::vector<AnsiRun> AnsiParser::Feed(const std::wstring& in) {
    std::wstring s;
    s.reserve(carry.size() + in.size());
    s += carry;
    s += in;
    carry.clear();
    std::vector<AnsiRun> runs;
    auto put = [&](wchar_t c) {
        if (runs.empty() || !(runs.back().style == style)) runs.push_back({{}, style});
        runs.back().text += c;
    };
    const size_t n = s.size();
    size_t i = 0;
    while (i < n) {
        const wchar_t c = s[i];
        if (c != 0x1B) {
            put(c);
            ++i;
            continue;
        }
        if (i + 1 >= n) break;  // ESC seul en fin de morceau
        const wchar_t k = s[i + 1];
        if (k == L'[') {  // CSI : paramètres 0x30–0x3F, intermédiaires 0x20–0x2F, final 0x40–0x7E
            size_t j = i + 2;
            while (j < n && s[j] >= 0x20 && s[j] <= 0x3F) ++j;
            if (j >= n) break;
            if (s[j] < 0x40 || s[j] > 0x7E) {  // mal formée : on la laisse tomber, le caractère reste
                i = j;
                continue;
            }
            if (s[j] == L'm') ApplySgr(style, s.substr(i + 2, j - i - 2));
            i = j + 1;
        } else if (k == L']') {  // OSC (titre de fenêtre, liens…) : jusqu'à BEL ou ESC '\'
            size_t j = i + 2;
            while (j < n && s[j] != 7 && !(s[j] == 0x1B && j + 1 < n && s[j + 1] == L'\\')) ++j;
            if (j >= n || (s[j] == 0x1B && j + 1 >= n)) break;
            i = j + (s[j] == 7 ? 1 : 2);
        } else if (k == L'(' || k == L')' || k == L'#' || k == L'%') {  // jeu de caractères : un octet de plus
            if (i + 2 >= n) break;
            i += 3;
        } else {
            i += 2;  // échappement court (ESC 7, ESC =…)
        }
    }
    if (i < n) {
        carry = s.substr(i);
        if (carry.size() > kMaxCarry) carry.clear();
    }
    return runs;
}

HWND Term_Create(HWND parent, int id) {
    HINSTANCE inst = GetModuleHandleW(nullptr);
    WNDCLASSEXW wc{sizeof wc};
    wc.lpfnWndProc = TermProc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursorW(nullptr, IDC_IBEAM);
    wc.lpszClassName = L"FastExplorerTerminal";
    RegisterClassExW(&wc);
    g.wnd = CreateWindowExW(0, wc.lpszClassName, L"Terminal", WS_CHILD | WS_CLIPCHILDREN, 0, 0, 0, 0, parent,
                            (HMENU)(INT_PTR)id, inst, nullptr);
    // Sortie : RichEdit, pour les couleurs ANSI (AppendRuns).
    LoadLibraryW(L"Msftedit.dll");
    g.out = CreateWindowExW(0, MSFTEDIT_CLASS, L"",
                            WS_CHILD | WS_VISIBLE | WS_VSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL | ES_NOHIDESEL,
                            0, 0, 0, 0, g.wnd, nullptr, inst, nullptr);
    SendMessageW(g.out, EM_EXLIMITTEXT, 0, 16 << 20);
    SendMessageW(g.out, EM_SETTARGETDEVICE, 0, 0);  // retour à la ligne à la largeur du volet
    SendMessageW(g.out, EM_SETBKGNDCOLOR, 0, (LPARAM)Theme().code);
    SendMessageW(g.out, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELPARAM(4, 4));
    Theme_ApplyControl(g.out);  // barres de défilement sombres
    // Invite dessinée par le volet (WM_DRAWITEM) : deux couleurs.
    g.prompt = CreateWindowExW(0, WC_STATICW, L"PS>", WS_CHILD | WS_VISIBLE | SS_OWNERDRAW, 0, 0, 0, 0, g.wnd, nullptr, inst,
                               nullptr);
    g.input = CreateWindowExW(0, WC_EDITW, L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL, 0, 0, 0, 0, g.wnd,
                              nullptr, inst, nullptr);
    SendMessageW(g.input, EM_SETCUEBANNER, TRUE,
                 (LPARAM)L"Commande PowerShell (Entrée) ; ↑ ↓ : historique ; Ctrl+C : arrêter ; exit : fermer");
    Theme_ApplyControl(g.input, ThemeCtl::Edit);
    SetWindowSubclass(g.input, InputProc, 1, 0);
    return g.wnd;
}

// La police vient du thème (Code, au ppp du volet) : la hauteur demandée ne sert plus.
void Term_SetFont(int heightPx) {
    (void)heightPx;
    HFONT f = Theme_Font(ThemeFont::Code, g.wnd ? GetDpiForWindow(g.wnd) : 96);
    for (HWND w : {g.out, g.prompt, g.input}) SendMessageW(w, WM_SETFONT, (WPARAM)f, TRUE);
    g.font = f;
    if (g.wnd) SendMessageW(g.wnd, WM_SIZE, 0, 0);
}

void Term_Show(bool on, const std::wstring& dir) {
    if (!g.wnd) return;
    g.shown = on;
    if (on) {
        if (!dir.empty()) g.wantDir = dir;
        if (!g.stdinW) {
            if (GetWindowTextLengthW(g.out) == 0)
                Append(L"PowerShell — suit le dossier affiché. Pas de programmes plein écran ici : « Ouvrir dans le Terminal » pour ceux-là.\n");
            Start(g.wantDir);
        } else {
            FollowDir();
        }
    }
    ShowWindow(g.wnd, on ? SW_SHOW : SW_HIDE);
}

bool Term_Shown() { return g.shown; }

void Term_SetDir(const std::wstring& dir) {
    g.wantDir = dir;
    if (g.shown) FollowDir();
}

void Term_Focus() {
    if (g.input) SetFocus(g.input);
}

bool Term_Owns(HWND h) { return h && g.wnd && (h == g.wnd || IsChild(g.wnd, h)); }

void Term_Shutdown() { Stop(); }
