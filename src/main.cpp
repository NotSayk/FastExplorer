// FastExplorer — point d'entrée.
//
//   FastExplorer.exe [dossier]
//   FastExplorer.exe --bench <dossier> [--seq|--par]   (mesures, sortie console)
//   FastExplorer.exe --glyphs <planche.png> | --appicon <app.ico>   (icônes, voir glyphs.h)
//   FastExplorer.exe --fonts   (polices du thème réellement choisies par GDI, sortie console)
//
// Architecture :
//   nt.*       accès à ntdll (NtQueryDirectoryFile)
//   paths.*    manipulation de chemins (pure, testée)
//   listing.*  lecture d'un dossier, clés de tri, tri (sans UI, testé)
//   jobs.*     tâches de fond avec annulation et interruption d'E/S
//   shellmenu.* menus contextuels et verbes du Shell, raccourcis .lnk
//   icons.*    icônes propres aux fichiers (exe, lnk…), thread dédié
//   watch.*    surveillance du dossier affiché
//   fileops.*  opérations sur les fichiers, presse-papiers
//   fastcopy.* copie rapide (CopyFileExW en parallèle), le Shell en secours
//   dragdrop.* glisser-déposer (source et cible OLE)
//   navpane.*  volet de navigation : Accès rapide, arborescence de Ce PC
//   pins.*     épingles propres à FastExplorer
//   crumbs.*   fil d'Ariane de la barre d'adresse
//   foldersize.* taille des dossiers en arrière-plan
//   index.*    recherche instantanée : service (table des fichiers NTFS + journal USN) et client
//   sessions.* onglets rouverts au démarrage, sessions nommées, signets
//   ui.*       fenêtre, ListView virtuelle, raccourcis

#include "win.h"

#include "glyphs.h"
#include "index.h"
#include "listing.h"
#include "nt.h"
#include "paths.h"
#include "theme.h"
#include "ui.h"
#include "util.h"

#include <objbase.h>
#include <ole2.h>
#include <shellapi.h>

#include <algorithm>
#include <cstdio>
#include <string>

namespace {

void Out(const std::wstring& s) {
    HANDLE h = GetStdHandle(STD_OUTPUT_HANDLE);
    if (!h || h == INVALID_HANDLE_VALUE) {
        if (AttachConsole(ATTACH_PARENT_PROCESS)) h = GetStdHandle(STD_OUTPUT_HANDLE);
    }
    if (!h || h == INVALID_HANDLE_VALUE) return;
    const int n = WideCharToMultiByte(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0, nullptr, nullptr);
    std::string u(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, s.c_str(), (int)s.size(), u.data(), n, nullptr, nullptr);
    DWORD w;
    WriteFile(h, u.data(), (DWORD)u.size(), &w, nullptr);
}

int RunBench(const std::wstring& path) {
    constexpr int kRuns = 7;
    double bEnum = 1e30, bKeys = 1e30, bSort = 1e30, bTotal = 1e30;
    size_t count = 0, dirs = 0, files = 0;
    for (int r = 0; r < kRuns; ++r) {
        DirData d;
        d.path = path;
        const double t0 = NowMs();
        Enumerate(d);
        if (d.error) { Out(L"Erreur : " + ErrorText(d.error) + L"\n"); return 1; }
        const double t1 = NowMs();
        auto order = SortOrder(d, COL_NAME, true);
        const double t2 = NowMs();
        bEnum = std::min(bEnum, d.enumMs);
        bKeys = std::min(bKeys, d.keyMs);
        bSort = std::min(bSort, t2 - t1);
        bTotal = std::min(bTotal, t2 - t0);
        count = d.entries.size();
        dirs = d.nDirs;
        files = d.nFiles;
    }
    wchar_t s[512];
    swprintf_s(s, L"%s\n  %zu entrées (%zu dossiers, %zu fichiers) — meilleur de %d\n"
                  L"  lecture %.3f ms | clés %.3f ms | tri %.3f ms | total %.3f ms\n",
               path.empty() ? L"Ce PC" : path.c_str(), count, dirs, files, kRuns, bEnum, bKeys, bSort, bTotal);
    Out(s);
    return 0;
}

// Pour chaque police du thème (96 ppp) : famille, graisse et largeur moyenne que GDI a vraiment
// retenues (une famille absente est remplacée sans erreur), plus le gras du terminal.
int RunFonts() {
    const double t0 = NowMs();
    const wchar_t* face = Theme_FontFace();  // charge les polices embarquées
    wchar_t s[256];
    swprintf_s(s, L"Famille : %s (chargement %.2f ms)\n", face, NowMs() - t0);
    Out(s);
    HDC dc = CreateCompatibleDC(nullptr);
    auto probe = [&](const wchar_t* label, HFONT f) {
        HGDIOBJ old = SelectObject(dc, f);
        wchar_t got[LF_FACESIZE] = {};
        GetTextFaceW(dc, LF_FACESIZE, got);
        TEXTMETRICW tm{};
        GetTextMetricsW(dc, &tm);
        SelectObject(dc, old);
        swprintf_s(s, L"  %-8s %-26s poids %ld  largeur %ld  hauteur %ld\n", label, got, tm.tmWeight, tm.tmAveCharWidth,
                   tm.tmHeight);
        Out(s);
    };
    const wchar_t* names[] = {L"Ui", L"UiBold", L"Small", L"Caps", L"Title", L"Large", L"Code"};
    for (int i = 0; i <= (int)ThemeFont::Code; ++i) probe(names[i], Theme_Font((ThemeFont)i, 96));
    LOGFONTW lf{};  // gras du terminal : Code en FW_BOLD, comme le RichEdit
    GetObjectW(Theme_Font(ThemeFont::Code, 96), sizeof lf, &lf);
    lf.lfWeight = FW_BOLD;
    HFONT bold = CreateFontIndirectW(&lf);
    probe(L"Code+gras", bold);
    DeleteObject(bold);
    DeleteDC(dc);
    return 0;
}

}  // namespace

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int show) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    if (!LoadNt()) {
        MessageBoxW(nullptr, L"ntdll introuvable.", L"FastExplorer", MB_ICONERROR);
        return 1;
    }

    // __wargv (CRT) plutôt que CommandLineToArgvW : évite de charger shell32 dès le lancement.
    const int argc = __argc;
    wchar_t** argv = __wargv;
    // Service de la recherche instantanée, et son installation (process élevé, lancé par l'application).
    if (argc >= 2 && _wcsicmp(argv[1], L"--service") == 0) return IndexService_Run();
    if (argc >= 3 && _wcsicmp(argv[1], L"--install-index") == 0) {
        CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        return IndexService_Install(argv[2]);
    }
    if (argc >= 2 && _wcsicmp(argv[1], L"--uninstall-index") == 0) {
        CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        return IndexService_Uninstall();
    }
    if (argc >= 4 && _wcsicmp(argv[1], L"--set-label") == 0) {  // nom de volume (process élevé, lancé par l'application)
        std::wstring root = argv[2];
        if (root.size() != 2 || root[1] != L':') return ERROR_INVALID_PARAMETER;
        root += L'\\';
        return SetVolumeLabelW(root.c_str(), argv[3]) ? 0 : (int)GetLastError();
    }
    // Planche de test des glyphes et génération de res\app.ico.
    if (argc >= 3 && _wcsicmp(argv[1], L"--glyphs") == 0) return Glyph_RenderSheet(argv[2]);
    if (argc >= 3 && _wcsicmp(argv[1], L"--appicon") == 0) return Glyph_WriteAppIcon(argv[2]);
    if (argc >= 2 && _wcsicmp(argv[1], L"--fonts") == 0) return RunFonts();
    std::wstring start;
    if (argc < 2 || _wcsicmp(argv[1], L"--bench") != 0) Theme_PreloadFonts();  // fenêtre à venir
    if (argc >= 3 && _wcsicmp(argv[1], L"--bench") == 0) {
        if (argc >= 4 && _wcsicmp(argv[3], L"--seq") == 0) SetParallel(Parallel::Never);
        if (argc >= 4 && _wcsicmp(argv[3], L"--par") == 0) SetParallel(Parallel::Always);
        CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
        return RunBench(NormalizePath(argv[2], L""));
    }
    RECT at{};
    bool haveAt = false;  // « --at x,y,l,h » : nouvelle fenêtre placée près de celle qui l'ouvre (Ctrl+N)
    if (argc >= 4 && _wcsicmp(argv[2], L"--at") == 0)
        haveAt = swscanf_s(argv[3], L"%ld,%ld,%ld,%ld", &at.left, &at.top, &at.right, &at.bottom) == 4;
    if (argc >= 2) {
        wchar_t cwd[MAX_PATH];
        const DWORD n = GetCurrentDirectoryW(MAX_PATH, cwd);
        start = NormalizePath(argv[1], (n && n < MAX_PATH) ? std::wstring(cwd) : L"");
    } else {
        wchar_t prof[MAX_PATH];
        const DWORD n = GetEnvironmentVariableW(L"USERPROFILE", prof, MAX_PATH);
        start = (n && n < MAX_PATH) ? std::wstring(prof) : L"";
    }

    // OLE (et pas seulement COM) : presse-papiers des verbes Copier/Couper du
    // menu Shell, et plus tard glisser-déposer.
    OleInitialize(nullptr);
    int rc = 1;
    if (Ui_Create(inst, show, start, haveAt ? &at : nullptr, argc < 2)) rc = Ui_Run();
    OleUninitialize();
    return rc;
}
