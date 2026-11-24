#include "hashes.h"

#include "dlg.h"

#include <bcrypt.h>
#include <commctrl.h>

#include <algorithm>
#include <memory>
#include <mutex>
#include <thread>

#pragma comment(lib, "bcrypt.lib")

namespace {

constexpr const wchar_t* kAlgos[3] = {BCRYPT_MD5_ALGORITHM, BCRYPT_SHA1_ALGORITHM, BCRYPT_SHA256_ALGORITHM};

std::wstring Hex(const unsigned char* p, size_t n) {
    static const wchar_t* k = L"0123456789abcdef";
    std::wstring s;
    s.reserve(n * 2);
    for (size_t i = 0; i < n; ++i) {
        s += k[p[i] >> 4];
        s += k[p[i] & 15];
    }
    return s;
}

// Les trois empreintes calculées ensemble.
struct Hasher {
    BCRYPT_ALG_HANDLE alg[3] = {};
    BCRYPT_HASH_HANDLE hash[3] = {};
    bool ok = true;
    Hasher() {
        for (int i = 0; i < 3; ++i) {
            ok = ok && BCRYPT_SUCCESS(BCryptOpenAlgorithmProvider(&alg[i], kAlgos[i], nullptr, 0)) &&
                 BCRYPT_SUCCESS(BCryptCreateHash(alg[i], &hash[i], nullptr, 0, nullptr, 0, 0));
        }
    }
    ~Hasher() {
        for (int i = 0; i < 3; ++i) {
            if (hash[i]) BCryptDestroyHash(hash[i]);
            if (alg[i]) BCryptCloseAlgorithmProvider(alg[i], 0);
        }
    }
    void Add(const void* p, ULONG n) {
        for (auto h : hash) BCryptHashData(h, (PUCHAR)p, n, 0);
    }
    void Finish(FileHashes& out) {
        std::wstring* dst[3] = {&out.md5, &out.sha1, &out.sha256};
        for (int i = 0; i < 3; ++i) {
            unsigned char buf[64];
            const ULONG len = i == 0 ? 16 : i == 1 ? 20 : 32;
            if (BCRYPT_SUCCESS(BCryptFinishHash(hash[i], buf, len, 0))) *dst[i] = Hex(buf, len);
        }
    }
};

// ───────────────────────────── Fenêtre ─────────────────────────────

constexpr UINT WM_HASH_PROGRESS = WM_APP + 1;
enum { ID_OUT = 101, ID_CMP, ID_CMPRES, ID_COPY, ID_COPYALL, ID_CLOSE, ID_PROG };

struct Work {
    std::vector<std::wstring> paths;
    std::mutex lock;
    std::vector<FileHashes> done;  // dans l'ordre de paths
    uint64_t bytes = 0, total = 0;
    std::atomic<bool> cancel{false};
};

struct Dialog {
    HWND wnd = nullptr, out = nullptr, cmp = nullptr, cmpRes = nullptr, prog = nullptr, bar = nullptr, cmpLabel = nullptr;
    std::shared_ptr<Work> work;
    size_t shownCount = (size_t)-1;
};
Dialog* g_dlg = nullptr;

std::wstring Leaf(const std::wstring& p) {
    const size_t s = p.find_last_of(L"\\/");
    return s == std::wstring::npos ? p : p.substr(s + 1);
}

std::wstring ErrorText(DWORD e) {
    wchar_t* msg = nullptr;
    FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, e, 0,
                   (LPWSTR)&msg, 0, nullptr);
    std::wstring s = msg ? msg : L"erreur " + std::to_wstring(e);
    if (msg) LocalFree(msg);
    while (!s.empty() && (s.back() == L'\n' || s.back() == L'\r' || s.back() == L'.')) s.pop_back();
    return s;
}

void SetClipboard(HWND h, const std::wstring& text) {
    if (!OpenClipboard(h)) return;
    EmptyClipboard();
    const size_t cb = (text.size() + 1) * sizeof(wchar_t);
    if (HGLOBAL g = GlobalAlloc(GMEM_MOVEABLE, cb)) {
        memcpy(GlobalLock(g), text.c_str(), cb);
        GlobalUnlock(g);
        if (!SetClipboardData(CF_UNICODETEXT, g)) GlobalFree(g);
    }
    CloseClipboard();
}

std::wstring Report(Dialog& d, bool sha256Only) {
    std::lock_guard<std::mutex> l(d.work->lock);
    std::wstring s;
    for (size_t i = 0; i < d.work->done.size(); ++i) {
        const FileHashes& h = d.work->done[i];
        const std::wstring name = Leaf(d.work->paths[i]);
        if (sha256Only) {
            if (!h.error) s += h.sha256 + (d.work->paths.size() > 1 ? L"  " + name : L"") + L"\r\n";
            continue;
        }
        s += name + L"\r\n";
        if (h.error) s += L"  " + ErrorText(h.error) + L"\r\n\r\n";
        else s += L"  MD5     " + h.md5 + L"\r\n  SHA-1   " + h.sha1 + L"\r\n  SHA-256 " + h.sha256 + L"\r\n\r\n";
    }
    if (sha256Only && d.work->paths.size() == 1)
        while (!s.empty() && (s.back() == L'\n' || s.back() == L'\r')) s.pop_back();
    return s;
}

void Compare(Dialog& d) {
    wchar_t buf[512] = {};
    GetWindowTextW(d.cmp, buf, 512);
    const std::wstring want = Hash_Normalize(buf);
    if (want.empty()) {
        SetWindowTextW(d.cmpRes, L"");
        Dlg_SetFieldEdge(d.cmp, CLR_INVALID);
        return;
    }
    std::wstring res = L"✗ Aucune empreinte ne correspond";
    std::lock_guard<std::mutex> l(d.work->lock);
    for (size_t i = 0; i < d.work->done.size(); ++i) {
        const FileHashes& h = d.work->done[i];
        const std::pair<const wchar_t*, const std::wstring*> all[] = {{L"MD5", &h.md5}, {L"SHA-1", &h.sha1}, {L"SHA-256", &h.sha256}};
        for (const auto& [name, v] : all)
            if (!v->empty() && *v == want) res = std::wstring(L"✓ Identique : ") + name + L" de « " + Leaf(d.work->paths[i]) + L" »";
    }
    if (d.work->done.size() < d.work->paths.size() && res[0] == L'✗') res = L"Calcul en cours…";
    SetWindowTextW(d.cmpRes, res.c_str());
    const ThemeColors& t = Theme();
    const COLORREF c = res[0] == L'✓' ? t.ok : res[0] == L'✗' ? t.danger : CLR_INVALID;
    Dlg_SetColor(d.cmpRes, c == CLR_INVALID ? t.textDim : c);
    Dlg_SetFieldEdge(d.cmp, c);
}

void Refresh(Dialog& d) {
    size_t n;
    uint64_t bytes, total;
    {
        std::lock_guard<std::mutex> l(d.work->lock);
        n = d.work->done.size();
        bytes = d.work->bytes;
        total = d.work->total;
    }
    if (n != d.shownCount) {
        d.shownCount = n;
        SetWindowTextW(d.out, Report(d, false).c_str());
        Compare(d);
    }
    const bool finished = n >= d.work->paths.size();
    std::wstring p = finished ? L"Terminé"
                              : L"Calcul… " + std::to_wstring(total ? (int)(bytes * 100 / total) : 0) + L" % (" +
                                    std::to_wstring(n + 1) + L"/" + std::to_wstring(d.work->paths.size()) + L")";
    SetWindowTextW(d.prog, p.c_str());
    Dlg_SetProgress(d.bar, finished ? 1.0 : total ? (double)bytes / (double)total : 0.0);
}

}  // namespace

FileHashes Hash_Bytes(const void* data, size_t len) {
    FileHashes out;
    Hasher h;
    if (!h.ok) {
        out.error = ERROR_NOT_SUPPORTED;
        return out;
    }
    h.Add(data, (ULONG)len);
    h.Finish(out);
    return out;
}

FileHashes Hash_File(const std::wstring& path, const std::atomic<bool>* cancel, const std::function<void(uint64_t)>& progress) {
    FileHashes out;
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                           OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (f == INVALID_HANDLE_VALUE) {
        out.error = GetLastError();
        return out;
    }
    Hasher h;
    if (!h.ok) {
        CloseHandle(f);
        out.error = ERROR_NOT_SUPPORTED;
        return out;
    }
    std::vector<unsigned char> buf(1 << 20);
    uint64_t read = 0;
    DWORD got = 0;
    for (;;) {
        if (cancel && cancel->load()) {
            out.error = ERROR_CANCELLED;
            break;
        }
        if (!ReadFile(f, buf.data(), (DWORD)buf.size(), &got, nullptr)) {
            out.error = GetLastError();
            break;
        }
        if (!got) break;
        h.Add(buf.data(), got);
        read += got;
        if (progress) progress(read);
    }
    CloseHandle(f);
    if (!out.error) h.Finish(out);
    return out;
}

std::wstring Hash_Normalize(const std::wstring& s) {
    std::wstring o;
    for (wchar_t c : s) {
        if (iswspace(c) || c == L'-' || c == L':') continue;
        o += (wchar_t)towlower(c);
    }
    return o;
}

void Hash_Show(HWND owner, HFONT font, std::vector<std::wstring> paths) {
    (void)font;  // police du thème
    if (g_dlg || paths.empty()) return;
    Dialog d;
    d.work = std::make_shared<Work>();
    d.work->paths = std::move(paths);
    for (const auto& p : d.work->paths) {
        WIN32_FILE_ATTRIBUTE_DATA a{};
        if (GetFileAttributesExW(p.c_str(), GetFileExInfoStandard, &a))
            d.work->total += (uint64_t)a.nFileSizeHigh << 32 | a.nFileSizeLow;
    }
    g_dlg = &d;
    const ThemeColors& t = Theme();
    Dlg dlg;
    dlg.resizable = true;
    dlg.minWidth96 = 640;
    dlg.minHeight96 = 320;
    dlg.onInit = [&](Dlg& w) {
        d.wnd = w.Hwnd();
        // Empreintes en police Code, dans un champ en lecture seule (sélectionnable).
        d.out = Dlg_Edit(d.wnd, ID_OUT, L"", L"",
                         WS_VSCROLL | WS_HSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL | ES_AUTOHSCROLL, ThemeFont::Code);
        d.cmpLabel = Dlg_Label(d.wnd, 0, L"Comparer avec :", t.textDim, ThemeFont::Ui, SS_LEFT | SS_CENTERIMAGE);
        d.cmp = Dlg_Edit(d.wnd, ID_CMP, L"", L"Collez l'empreinte publiée (MD5, SHA-1 ou SHA-256)", ES_AUTOHSCROLL,
                         ThemeFont::Code);
        d.cmpRes = Dlg_Label(d.wnd, ID_CMPRES, L"", t.textDim, ThemeFont::Ui, SS_LEFT | SS_CENTERIMAGE | SS_ENDELLIPSIS);
        d.bar = Dlg_Progress(d.wnd, 0);
        d.prog = Dlg_Label(d.wnd, ID_PROG, L"", t.textDim, ThemeFont::Small, SS_LEFT | SS_CENTERIMAGE | SS_ENDELLIPSIS);
        w.FooterButton(ID_COPY, L"Copier SHA-256");
        w.FooterButton(ID_COPYALL, L"Copier tout");
        w.FooterButton(ID_CLOSE, L"Fermer", DlgBtn::Primary, true);
        w.initialFocus = d.cmp;
    };
    dlg.onLayout = [&](Dlg& w, const RECT& b) {
        const int line = w.S(30), labelW = w.S(130);
        const int cmpY = b.bottom - line;
        Dlg_Place(d.out, b.left, b.top, b.right - b.left, std::max(0, cmpY - w.S(12) - (int)b.top));
        Dlg_Place(d.cmpLabel, b.left, cmpY, labelW, line);
        const int cmpW = std::min(w.S(420), std::max(w.S(160), (int)(b.right - b.left) - labelW - w.S(220)));
        Dlg_Place(d.cmp, b.left + labelW, cmpY, cmpW, line);
        const int resX = b.left + labelW + cmpW + w.S(12);
        Dlg_Place(d.cmpRes, resX, cmpY, std::max(0, (int)b.right - resX), line);
        const RECT f = w.FooterLeft();
        const int barW = std::min(w.S(140), std::max(0, (int)(f.right - f.left) / 2));
        Dlg_Place(d.bar, f.left, (f.top + f.bottom) / 2 - w.S(2), barW, w.S(4));
        Dlg_Place(d.prog, f.left + barW + w.S(10), f.top, std::max(0, (int)(f.right - f.left) - barW - w.S(10)),
                  f.bottom - f.top);
    };
    dlg.onCommand = [&](Dlg& w, int id, int code, HWND) {
        if (id == ID_CMP && code == EN_CHANGE) Compare(d);
        else if (id == ID_COPY) SetClipboard(w.Hwnd(), Report(d, true));
        else if (id == ID_COPYALL) SetClipboard(w.Hwnd(), Report(d, false));
        else if (id == ID_CLOSE || id == IDCANCEL) w.End(IDCANCEL);
        else return false;
        return true;
    };
    dlg.onMessage = [&](Dlg&, UINT msg, WPARAM, LPARAM, LRESULT& res) {
        if (msg != WM_HASH_PROGRESS) return false;
        Refresh(d);
        res = 0;
        return true;
    };
    // Le calcul démarre à la création de la fenêtre (elle reçoit la progression).
    auto start = dlg.onInit;
    dlg.onInit = [&, start](Dlg& w) {
        start(w);
        std::shared_ptr<Work> work = d.work;
        HWND wnd = d.wnd;
        std::thread([work, wnd] {
            uint64_t before = 0;
            ULONGLONG lastPost = 0;
            for (const auto& p : work->paths) {
                FileHashes h = Hash_File(p, &work->cancel, [&](uint64_t n) {
                    {
                        std::lock_guard<std::mutex> l(work->lock);
                        work->bytes = before + n;
                    }
                    if (GetTickCount64() - lastPost > 150) {
                        lastPost = GetTickCount64();
                        PostMessageW(wnd, WM_HASH_PROGRESS, 0, 0);
                    }
                });
                if (work->cancel) return;
                WIN32_FILE_ATTRIBUTE_DATA a{};
                if (GetFileAttributesExW(p.c_str(), GetFileExInfoStandard, &a)) before += (uint64_t)a.nFileSizeHigh << 32 | a.nFileSizeLow;
                {
                    std::lock_guard<std::mutex> l(work->lock);
                    work->done.push_back(std::move(h));
                    work->bytes = before;
                }
                PostMessageW(wnd, WM_HASH_PROGRESS, 0, 0);
            }
        }).detach();
        Refresh(d);
    };
    dlg.Run(owner, L"Empreintes des fichiers", 820, 460);
    d.work->cancel = true;  // le thread s'arrête au prochain bloc lu
    g_dlg = nullptr;
}
