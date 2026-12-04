#include "navpane.h"

#include "menu.h"
#include "glyphs.h"
#include "theme.h"
#include "places.h"

#include "net.h"

#include "listing.h"
#include "paths.h"
#include "pins.h"

#include <propsys.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <shobjidl.h>
#include <uxtheme.h>
#include <windowsx.h>
#include <wrl/client.h>

#include <algorithm>
#include <cstring>
#include <memory>
#include <mutex>
#include <thread>
#include <unordered_map>

#pragma comment(lib, "propsys")
#pragma comment(lib, "uxtheme")
#pragma comment(lib, "shlwapi")

using Microsoft::WRL::ComPtr;

namespace {

// Préférences d'affichage (lues par les threads de lecture). Par défaut :
// comme l'Explorateur d'origine, sans les fichiers protégés du système.
std::mutex g_prefsMutex;
ViewPrefs g_prefs{true, false, true};

bool Visible(DWORD attr) {
    std::lock_guard lock(g_prefsMutex);
    return IsShown(attr, g_prefs);
}

// Un sous-dossier visible existe-t-il ? (lecteurs locaux seulement : ailleurs
// la flèche reste affichée et disparaît à l'ouverture si le dossier est vide)
bool HasSubfolder(const std::wstring& path) {
    if (path.size() < 3 || path[1] != L':') return true;
    const std::wstring root = path.substr(0, 3);
    if (GetDriveTypeW(root.c_str()) != DRIVE_FIXED) return true;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileExW(ToNtPath(Join(path, L"*")).c_str(), FindExInfoBasic, &fd, FindExSearchLimitToDirectories,
                                nullptr, FIND_FIRST_EX_LARGE_FETCH);
    if (h == INVALID_HANDLE_VALUE) return false;
    bool any = false;
    int n = 0;
    do {
        const wchar_t* c = fd.cFileName;
        const bool dots = c[0] == L'.' && (!c[1] || (c[1] == L'.' && !c[2]));
        if (!dots && (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && Visible(fd.dwFileAttributes)) {
            any = true;
            break;
        }
        if (++n > 4096) {  // dossier de fichiers énorme : inutile d'aller au bout
            any = true;
            break;
        }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return any;
}

// Sous-dossiers d'un contenu lu, dans l'ordre du nom (clés de tri de la liste).
std::vector<uint32_t> SortedDirs(const DirData& d) {
    std::vector<uint32_t> dirs;
    for (uint32_t i = 0; i < d.entries.size(); ++i)
        if (d.entries[i].isDir() && (d.isRoot() || Visible(d.entries[i].attr))) dirs.push_back(i);
    std::sort(dirs.begin(), dirs.end(), [&](uint32_t a, uint32_t b) {
        const Entry &x = d.entries[a], &y = d.entries[b];
        const int c = memcmp(d.keys.data() + x.keyOff, d.keys.data() + y.keyOff, std::min(x.keyLen, y.keyLen));
        return c ? c < 0 : x.keyLen < y.keyLen;
    });
    return dirs;
}

std::vector<NavFolder> FoldersOf(const DirData& d, bool probeChildren) {
    std::vector<NavFolder> out;
    for (uint32_t i : SortedDirs(d)) {
        const Entry& e = d.entries[i];
        NavFolder f;
        if (d.isRoot() && e.extra == kDriveDevice) {  // téléphone, appareil photo
            f.path = i < d.target.size() ? d.target[i] : std::wstring();
            f.text = d.name(e);
            f.icon = e.icon;
        } else if (d.isRoot()) {
            f.path = d.name(e);
            const DriveInfo di = i < d.drives.size() ? d.drives[i] : DriveInfo{};
            f.text = DriveDisplayName(f.path, e.extra, di);
            f.icon = e.icon;
            f.total = di.total;
            f.free = di.free;
        } else {
            f.text = d.name(e);
            f.path = Join(d.path, d.name(e));
            if (probeChildren) f.hasChildren = HasSubfolder(f.path);
        }
        out.push_back(std::move(f));
    }
    return out;
}

// ── État du volet (thread de l'interface) ──

enum class Kind { Quick, Pinned, Pc, Drive, Folder, Place };  // Place : Accueil, Corbeille (sans enfants)

struct Node {
    Kind kind;
    std::wstring path;
    HTREEITEM h = nullptr;
    bool loaded = false, loading = false, expandWhenLoaded = false;
    uint64_t total = 0, free = 0;  // lecteur : jauge d'espace sous le nom (0 = inconnu)
};

// Lecteur dont l'espace est connu : ligne double (nom, puis jauge et « x libres sur y »).
bool HasMeter(const NavFolder& f, Kind kind) { return kind == Kind::Drive && f.total > 0; }

HWND g_tree = nullptr, g_parent = nullptr;
UINT g_msg = 0;
NavHost g_host;
std::unordered_map<uintptr_t, Node> g_nodes;
uintptr_t g_nextId = 1;
HTREEITEM g_quick = nullptr, g_pc = nullptr, g_home = nullptr, g_bin = nullptr, g_net = nullptr, g_gallery = nullptr,
          g_linux = nullptr;
int g_folderIcon = 0;
bool g_syncing = false;  // sélection faite par le programme : pas de navigation
ULONGLONG g_pinnedAt = 0;
bool g_pinnedLoading = false, g_pinnedAgain = false;  // Again : relire dès la lecture en cours finie

struct Result {
    enum Type { Children, Pinned } type;
    uintptr_t id = 0;  // Children : nœud visé
    std::vector<NavFolder> folders;
    int rootIcon = -1;  // icône du nœud racine (Accès rapide, Ce PC)
    int homeIcon = -1, binIcon = -1, netIcon = -1;  // Pinned : icônes de l'Accueil, de la Corbeille, de Réseau
    int galleryIcon = -1, linuxIcon = -1;
    bool unpinFailed = false;
};
std::wstring g_unpinQueued;  // désépinglage demandé pendant une lecture
std::wstring g_expandTo;     // Ctrl+Maj+E : dossier à atteindre dans l'arborescence (lectures en cours)
Node* NodeOf(HTREEITEM h) {
    if (!h) return nullptr;
    TVITEMW it{};
    it.mask = TVIF_PARAM;
    it.hItem = h;
    if (!TreeView_GetItem(g_tree, &it)) return nullptr;
    auto f = g_nodes.find((uintptr_t)it.lParam);
    return f == g_nodes.end() ? nullptr : &f->second;
}

uintptr_t IdOf(HTREEITEM h) {
    TVITEMW it{};
    it.mask = TVIF_PARAM;
    it.hItem = h;
    return TreeView_GetItem(g_tree, &it) ? (uintptr_t)it.lParam : 0;
}

HTREEITEM Insert(HTREEITEM parent, HTREEITEM after, const NavFolder& f, Kind kind) {
    const uintptr_t id = g_nextId++;
    Node node{kind, f.path};
    node.total = f.total;
    node.free = f.free;
    g_nodes[id] = std::move(node);
    TVINSERTSTRUCTW is{};
    is.hParent = parent;
    is.hInsertAfter = after;
    is.itemex.mask = TVIF_TEXT | TVIF_IMAGE | TVIF_SELECTEDIMAGE | TVIF_PARAM | TVIF_CHILDREN | TVIF_INTEGRAL;
    is.itemex.pszText = (LPWSTR)f.text.c_str();
    is.itemex.iImage = is.itemex.iSelectedImage = f.icon >= 0 ? f.icon : g_folderIcon;
    is.itemex.lParam = (LPARAM)id;
    is.itemex.cChildren = (kind == Kind::Pinned) ? 0 : (f.hasChildren ? 1 : 0);
    is.itemex.iIntegral = HasMeter(f, kind) ? 2 : 1;
    HTREEITEM h = TreeView_InsertItem(g_tree, &is);
    if (h) g_nodes[id].h = h;
    else g_nodes.erase(id);
    return h;
}

void SetChildrenFlag(HTREEITEM h, bool has) {
    TVITEMW it{};
    it.mask = TVIF_CHILDREN;
    it.hItem = h;
    it.cChildren = has ? 1 : 0;
    TreeView_SetItem(g_tree, &it);
}

// Aligne les enfants de `parent` sur `want` (même ordre) sans toucher à ceux
// qui restent : leurs sous-arbres déjà ouverts sont conservés.
void SyncChildren(HTREEITEM parent, const std::vector<NavFolder>& want, Kind kind) {
    std::unordered_map<std::wstring, HTREEITEM> have;
    auto key = [](std::wstring p) {
        CharLowerBuffW(p.data(), (DWORD)p.size());
        return p;
    };
    std::unordered_map<std::wstring, const NavFolder*> wanted;
    for (const auto& f : want) wanted[key(f.path)] = &f;
    for (HTREEITEM c = TreeView_GetChild(g_tree, parent); c;) {
        HTREEITEM next = TreeView_GetNextSibling(g_tree, c);
        Node* n = NodeOf(c);
        if (!n || !wanted.count(key(n->path))) TreeView_DeleteItem(g_tree, c);
        else have[key(n->path)] = c;
        c = next;
    }
    HTREEITEM prev = TVI_FIRST;
    for (const auto& f : want) {
        auto it = have.find(key(f.path));
        if (it == have.end()) {
            if (HTREEITEM h = Insert(parent, prev, f, kind)) prev = h;
            continue;
        }
        // Libellé ou icône changés (lecteur renommé, média inséré…).
        wchar_t text[512] = {};
        TVITEMW cur{};
        cur.mask = TVIF_TEXT | TVIF_IMAGE;
        cur.hItem = it->second;
        cur.pszText = text;
        cur.cchTextMax = _countof(text);
        TreeView_GetItem(g_tree, &cur);
        const int icon = f.icon >= 0 ? f.icon : g_folderIcon;
        if (f.text != text || cur.iImage != icon) {
            TVITEMW up{};
            up.mask = TVIF_TEXT | TVIF_IMAGE | TVIF_SELECTEDIMAGE;
            up.hItem = it->second;
            up.pszText = (LPWSTR)f.text.c_str();
            up.iImage = up.iSelectedImage = icon;
            TreeView_SetItem(g_tree, &up);
        }
        if (Node* n = NodeOf(it->second); n && (n->total != f.total || n->free != f.free)) {  // espace du lecteur
            const bool had = n->total > 0;
            n->total = f.total;
            n->free = f.free;
            if (had != HasMeter(f, n->kind)) {
                TVITEMEXW ex{};
                ex.mask = TVIF_INTEGRAL;
                ex.hItem = it->second;
                ex.iIntegral = HasMeter(f, n->kind) ? 2 : 1;
                TreeView_SetItem(g_tree, (TVITEMW*)&ex);
            }
            RECT r;
            if (TreeView_GetItemRect(g_tree, it->second, &r, FALSE)) InvalidateRect(g_tree, &r, FALSE);
        }
        prev = it->second;
    }
}

void Post(Result* r) {
    if (!PostMessageW(g_parent, g_msg, 0, (LPARAM)r)) delete r;
}

void StartLoad(uintptr_t id) {
    Node& n = g_nodes[id];
    if (n.loading) return;
    n.loading = true;
    const bool pc = n.kind == Kind::Pc;
    std::thread([id, path = n.path, pc] {
        auto* r = new Result{Result::Children, id};
        const HRESULT co = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
        r->folders = NavPane_ReadChildren(path);
        if (pc) {
            PIDLIST_ABSOLUTE p = nullptr;
            if (SUCCEEDED(SHGetKnownFolderIDList(FOLDERID_ComputerFolder, 0, nullptr, &p))) {
                SHFILEINFOW sfi{};
                if (SHGetFileInfoW((LPCWSTR)p, 0, &sfi, sizeof sfi, SHGFI_PIDL | SHGFI_SYSICONINDEX | SHGFI_SMALLICON))
                    r->rootIcon = sfi.iIcon;
                CoTaskMemFree(p);
            }
        }
        if (SUCCEEDED(co)) CoUninitialize();
        Post(r);
    }).detach();
}

void SetIcon(HTREEITEM h, int icon) {
    if (!h || icon < 0) return;
    TVITEMW it{};
    it.mask = TVIF_IMAGE | TVIF_SELECTEDIMAGE;
    it.hItem = h;
    it.iImage = it.iSelectedImage = icon;
    TreeView_SetItem(g_tree, &it);
}

HTREEITEM FindByPath(const std::wstring& path) {
    HTREEITEM pinned = nullptr;
    for (const auto& [id, n] : g_nodes) {
        if (_wcsicmp(n.path.c_str(), path.c_str()) != 0 || n.kind == Kind::Quick) continue;
        if (n.kind == Kind::Pinned) pinned = n.h;
        else return n.h;  // de préférence dans Ce PC
    }
    return pinned;
}

// Nœud de l'arborescence de Ce PC (pas un épinglé) pour ce chemin.
HTREEITEM FindTreeNode(const std::wstring& path) {
    if (path.empty()) return g_pc;
    for (const auto& [id, n] : g_nodes)
        if ((n.kind == Kind::Drive || n.kind == Kind::Folder || n.kind == Kind::Place) &&
            _wcsicmp(n.path.c_str(), path.c_str()) == 0)
            return n.h;
    return nullptr;
}

void SelectSynced(HTREEITEM h) {
    g_syncing = true;
    TreeView_SelectItem(g_tree, h);
    g_syncing = false;
    TreeView_EnsureVisible(g_tree, h);
}

// Ouvre l'arborescence un niveau après l'autre jusqu'à g_expandTo ; chaque
// lecture de sous-dossiers se fait sur un thread et rappelle cette fonction.
void ExpandStep() {
    for (int guard = 0; guard < 128 && !g_expandTo.empty(); ++guard) {
        if (HTREEITEM h = FindTreeNode(g_expandTo)) {
            g_expandTo.clear();
            SelectSynced(h);
            return;
        }
        // Ancêtre le plus proche déjà présent.
        std::wstring p = g_expandTo, parent, leaf;
        HTREEITEM a = nullptr;
        while (!a) {
            if (!ParentOf(p, parent, leaf)) { a = g_pc; break; }
            p = parent;
            a = FindTreeNode(p);
        }
        Node* n = NodeOf(a);
        if (!n) { g_expandTo.clear(); return; }
        if (!n->loaded) {  // lecture, puis on reprend ici
            n->expandWhenLoaded = true;
            StartLoad(IdOf(a));
            return;
        }
        if (TreeView_GetItemState(g_tree, a, TVIS_EXPANDED) & TVIS_EXPANDED) {  // ouvert, mais l'enfant manque
            g_expandTo.clear();
            SelectSynced(a);
            return;
        }
        TreeView_Expand(g_tree, a, TVE_EXPAND);
        if (!(TreeView_GetItemState(g_tree, a, TVIS_EXPANDED) & TVIS_EXPANDED)) {  // rien à ouvrir
            g_expandTo.clear();
            SelectSynced(a);
            return;
        }
    }
}

}  // namespace

void NavPane_ExpandTo(const std::wstring& path) {
    if (!g_tree) return;
    g_expandTo = path;
    if (IsVirtualPath(path) && path != kNetPath) {  // Accueil, Corbeille : déjà à la racine du volet
        g_expandTo.clear();
        if (HTREEITEM h = FindByPath(path)) SelectSynced(h);
    } else {
        ExpandStep();
    }
    SetFocus(g_tree);
}

std::vector<NavFolder> NavPane_ReadChildren(const std::wstring& path) {
    DirData d;
    d.path = path;
    if (path == kNetPath) {  // serveurs connus
        Net_EnumServers(d);
        std::vector<NavFolder> out;
        for (uint32_t i : SortedDirs(d)) out.push_back({d.name(d.entries[i]), d.target[i], -1, true});
        return out;
    }
    const bool server = Net_IsServerPath(path);
    if (server) Net_EnumShares(d);
    else Enumerate(d);
    if (d.error) return {};
    return FoldersOf(d, !server);  // partages : pas de lecture de chacun
}

namespace {

const wchar_t kQuickAccess[] = L"shell:::{679f85cb-0220-4080-b29b-5540cc05aab6}";

int SmallIcon(const std::wstring& path) {
    SHFILEINFOW sfi{};
    return SHGetFileInfoW(path.c_str(), 0, &sfi, sizeof sfi, SHGFI_SYSICONINDEX | SHGFI_SMALLICON) ? sfi.iIcon : -1;
}

// Dossier local absent (clé USB retirée…) : pas affiché. Réseau : affiché sans
// vérification (un serveur injoignable bloquerait la lecture plusieurs secondes).
bool Present(const std::wstring& path) {
    if (path.size() >= 2 && path[0] == L'\\' && path[1] == L'\\') return true;
    return GetFileAttributesW(ToNtPath(path).c_str()) != INVALID_FILE_ATTRIBUTES;
}

NavFolder FromSaved(const SavedPin& p, NavPin pin) {
    NavFolder f;
    f.path = p.path;
    f.text = p.text;
    if (f.text.empty()) {
        std::wstring parent, leaf;
        f.text = ParentOf(p.path, parent, leaf) && !leaf.empty() ? leaf : p.path;
    }
    f.icon = SmallIcon(p.path);
    f.hasChildren = false;
    f.pin = pin;
    return f;
}

// Épingles de l'Accès rapide de Windows ; false s'il ne répond pas.
bool ReadShellPins(std::vector<NavFolder>& out) {
    ComPtr<IShellItem> qa;
    if (FAILED(SHCreateItemFromParsingName(kQuickAccess, nullptr, IID_PPV_ARGS(&qa)))) return false;
    ComPtr<IEnumShellItems> en;
    if (FAILED(qa->BindToHandler(nullptr, BHID_EnumItems, IID_PPV_ARGS(&en))) || !en) return false;
    PROPERTYKEY pinnedKey{};
    const bool havePinned = SUCCEEDED(PSGetPropertyKeyFromName(L"System.Home.IsPinned", &pinnedKey));
    for (ComPtr<IShellItem> it; en->Next(1, &it, nullptr) == S_OK; it.Reset()) {
        // Seulement les épinglés (l'Accès rapide contient aussi les dossiers fréquents).
        ComPtr<IShellItem2> it2;
        BOOL pinned = !havePinned;
        if (havePinned && SUCCEEDED(it.As(&it2)) && FAILED(it2->GetBool(pinnedKey, &pinned))) pinned = FALSE;
        if (!pinned) continue;
        PWSTR p = nullptr, n = nullptr;
        if (FAILED(it->GetDisplayName(SIGDN_FILESYSPATH, &p)) || !p) continue;  // emplacement virtuel : ignoré
        NavFolder f;
        f.path = p;
        CoTaskMemFree(p);
        if (SUCCEEDED(it->GetDisplayName(SIGDN_NORMALDISPLAY, &n)) && n) {
            f.text = n;
            CoTaskMemFree(n);
        } else {
            f.text = f.path;
        }
        f.icon = SmallIcon(f.path);
        f.hasChildren = false;
        f.pin = NavPin::Windows;
        out.push_back(std::move(f));
    }
    return true;
}

std::vector<NavFolder> DefaultFolders() {
    std::vector<NavFolder> out;
    for (const KNOWNFOLDERID* id : {&FOLDERID_Desktop, &FOLDERID_Downloads, &FOLDERID_Documents, &FOLDERID_Pictures,
                                    &FOLDERID_Music, &FOLDERID_Videos}) {
        PWSTR p = nullptr;
        if (SUCCEEDED(SHGetKnownFolderPath(*id, KF_FLAG_DONT_VERIFY, nullptr, &p)) && p) {
            SavedPin sp{p, {}};
            SHFILEINFOW sfi{};  // nom localisé (« Bureau »…)
            if (SHGetFileInfoW(p, 0, &sfi, sizeof sfi, SHGFI_DISPLAYNAME) && sfi.szDisplayName[0])
                sp.text = sfi.szDisplayName;
            if (Present(sp.path)) out.push_back(FromSaved(sp, NavPin::None));
        }
        CoTaskMemFree(p);
    }
    return out;
}

bool SamePath(const std::wstring& a, const std::wstring& b) {
    return CompareStringOrdinal(a.c_str(), (int)a.size(), b.c_str(), (int)b.size(), TRUE) == CSTR_EQUAL;
}

std::vector<NavFolder> g_shownPins;  // dernier contenu affiché (thread de l'interface)

}  // namespace

std::vector<NavFolder> NavPane_ReadPinned(bool useShell) {
    std::vector<NavFolder> out;
    if (useShell && ReadShellPins(out)) {
        std::vector<SavedPin> snap;
        for (const auto& f : out) snap.push_back({f.path, f.text});
        Pins_SaveSnapshot(snap);  // pour le jour où l'Accès rapide ne répondra plus
    } else {
        for (const auto& p : Pins_LoadSnapshot())
            if (Present(p.path)) out.push_back(FromSaved(p, NavPin::Windows));
    }
    for (const auto& p : Pins_LoadOwn()) {
        auto same = std::find_if(out.begin(), out.end(), [&](const NavFolder& f) { return SamePath(f.path, p.path); });
        if (same != out.end()) same->pin = NavPin::Own;  // épinglé des deux côtés : retirable chez nous
        else if (Present(p.path)) out.push_back(FromSaved(p, NavPin::Own));
    }
    if (out.empty()) out = DefaultFolders();
    return out;
}

std::vector<NavFolder> NavPane_ShownPins() { return g_shownPins.empty() ? NavPane_ReadPinned(false) : g_shownPins; }

NavPin NavPane_PinOf(const std::wstring& path) {
    for (const auto& f : g_shownPins)
        if (SamePath(f.path, path)) return f.pin;
    return Pins_IsOwn(path) ? NavPin::Own : NavPin::None;  // absent du disque, mais épinglé
}

bool NavPane_Pin(const std::wstring& path, bool pin) {
    const bool ok = pin ? Pins_AddOwn(path) : Pins_RemoveOwn(path);
    NavPane_RefreshPinned(true);
    return ok;
}
HWND NavPane_Create(HWND parent, UINT id, UINT msg, NavHost host) {
    g_parent = parent;
    g_msg = msg;
    g_host = std::move(host);
    g_tree = CreateWindowExW(0, WC_TREEVIEWW, L"",
                             WS_CHILD | WS_VISIBLE | WS_TABSTOP | TVS_HASBUTTONS | TVS_SHOWSELALWAYS |
                                 TVS_FULLROWSELECT | TVS_TRACKSELECT | TVS_NOHSCROLL,
                             0, 0, 0, 0, parent, (HMENU)(INT_PTR)id, GetModuleHandleW(nullptr), nullptr);
    if (!g_tree) return nullptr;
    Theme_ApplyTreeView(g_tree, Theme().nav);
    Tip_Apply(TreeView_GetToolTips(g_tree));
    const DWORD ex = TVS_EX_DOUBLEBUFFER | TVS_EX_FADEINOUTEXPANDOS | TVS_EX_AUTOHSCROLL;
    TreeView_SetExtendedStyle(g_tree, ex, ex);

    SHFILEINFOW sfi{};
    if (SHGetFileInfoW(L"folder", FILE_ATTRIBUTE_DIRECTORY, &sfi, sizeof sfi,
                       SHGFI_SYSICONINDEX | SHGFI_SMALLICON | SHGFI_USEFILEATTRIBUTES))
        g_folderIcon = sfi.iIcon;

    NavFolder home{L"Accueil", L"::home", -1, false};
    g_home = Insert(TVI_ROOT, TVI_LAST, home, Kind::Place);
    NavFolder gallery{L"Galerie", kGalleryPath, -1, false};
    g_gallery = Insert(TVI_ROOT, TVI_LAST, gallery, Kind::Place);
    NavFolder quick{L"Accès rapide", L"", -1, true};
    g_quick = Insert(TVI_ROOT, TVI_LAST, quick, Kind::Quick);
    if (Node* n = NodeOf(g_quick)) n->loaded = true;  // ses enfants viennent de NavPane_RefreshPinned
    NavFolder pc{L"Ce PC", L"", -1, true};
    g_pc = Insert(TVI_ROOT, TVI_LAST, pc, Kind::Pc);
    if (Node* n = NodeOf(g_pc)) n->expandWhenLoaded = true;  // ouvert d'emblée, comme l'Explorateur
    NavFolder net{L"Réseau", L"::net", -1, false};
    g_net = Insert(TVI_ROOT, TVI_LAST, net, Kind::Place);
    if (!Linux_Distributions().empty()) {  // WSL installé : ses distributions
        NavFolder linux{L"Linux", kLinuxPath, -1, false};
        g_linux = Insert(TVI_ROOT, TVI_LAST, linux, Kind::Place);
    }
    NavFolder bin{L"Corbeille", L"::bin", -1, false};
    g_bin = Insert(TVI_ROOT, TVI_LAST, bin, Kind::Place);
    StartLoad(IdOf(g_pc));
    NavPane_RefreshPinned(true);
    return g_tree;
}

void NavPane_SetImageList(HIMAGELIST il) {
    if (!g_tree) return;
    TreeView_SetImageList(g_tree, il, TVSIL_NORMAL);  // le volet ne la détruit pas
    // Lignes du thème (28 px × échelle). Appelé après WM_SETFONT, qui remet la hauteur par défaut.
    TreeView_SetItemHeight(g_tree, MulDiv(ThemeMetrics::kRowHeight, (int)GetDpiForWindow(g_tree), 96));
}

namespace {

// ── Dessin du volet (thème Mystical Blue) ──
// Chaque ligne est peinte par nous (CDRF_SKIPDEFAULT) : fond arrondi au survol, sélection
// accent + barre de 2 px à gauche, titres de section en capitales, jauge d'espace des lecteurs.
// Le TreeView garde la disposition et les clics (boutons de dépliage compris).

int Px(int v) { return MulDiv(v, (int)GetDpiForWindow(g_tree), 96); }

std::wstring SizeText(uint64_t bytes) {
    wchar_t b[64] = {};
    StrFormatByteSizeEx(bytes, SFBS_FLAGS_ROUND_TO_NEAREST_DISPLAYED_DIGIT, b, _countof(b));
    return b;
}

// Icône monochrome d'un nœud : lieux connus, dossiers usuels, lecteurs, dossiers.
Glyph GlyphOf(HTREEITEM h, const Node* n) {
    if (h == g_home) return Glyph::Home;
    if (h == g_gallery) return Glyph::Gallery;
    if (h == g_net) return Glyph::Network;
    if (h == g_linux) return Glyph::Linux;
    if (h == g_bin) return Glyph::Trash;
    if (!n) return Glyph::Folder;
    if (n->kind == Kind::Drive) return Glyph::Drive;
    // Dossiers usuels de l'utilisateur, résolus une fois (registre, sans accès disque).
    struct Known {
        std::wstring path;
        Glyph g;
    };
    static const std::vector<Known> known = [] {
        std::vector<Known> v;
        const std::pair<const KNOWNFOLDERID*, Glyph> ids[] = {
            {&FOLDERID_Desktop, Glyph::Desktop},   {&FOLDERID_Downloads, Glyph::Download},
            {&FOLDERID_Documents, Glyph::Documents}, {&FOLDERID_Pictures, Glyph::Image},
            {&FOLDERID_Music, Glyph::Music},       {&FOLDERID_Videos, Glyph::Video},
            {&FOLDERID_Profile, Glyph::Home}};
        for (const auto& [id, g] : ids) {
            PWSTR p = nullptr;
            if (SUCCEEDED(SHGetKnownFolderPath(*id, KF_FLAG_DONT_VERIFY, nullptr, &p)) && p) v.push_back({p, g});
            CoTaskMemFree(p);
        }
        return v;
    }();
    for (const Known& k : known)
        if (_wcsicmp(k.path.c_str(), n->path.c_str()) == 0) return k.g;
    return n->kind == Kind::Pinned ? Glyph::Bookmark : Glyph::Folder;
}

LRESULT TreeCustomDraw(NMTVCUSTOMDRAW* cd) {
    switch (cd->nmcd.dwDrawStage) {
        case CDDS_PREPAINT: return CDRF_NOTIFYITEMDRAW;
        case CDDS_ITEMPREPAINT: break;
        default: return CDRF_DODEFAULT;
    }
    const ThemeColors& t = Theme();
    const UINT dpi = GetDpiForWindow(g_tree);
    HDC dc = cd->nmcd.hdc;
    const auto h = (HTREEITEM)cd->nmcd.dwItemSpec;
    RECT row;
    if (!TreeView_GetItemRect(g_tree, h, &row, FALSE)) return CDRF_DODEFAULT;
    wchar_t text[512] = {};
    TVITEMW it{};
    it.mask = TVIF_TEXT | TVIF_IMAGE | TVIF_STATE | TVIF_CHILDREN | TVIF_PARAM;
    it.stateMask = TVIS_SELECTED | TVIS_EXPANDED | TVIS_DROPHILITED;
    it.hItem = h;
    it.pszText = text;
    it.cchTextMax = _countof(text);
    if (!TreeView_GetItem(g_tree, &it)) return CDRF_DODEFAULT;
    const auto f = g_nodes.find((uintptr_t)it.lParam);
    const Node* n = f == g_nodes.end() ? nullptr : &f->second;

    const bool sel = (it.state & TVIS_SELECTED) != 0, drop = (it.state & TVIS_DROPHILITED) != 0;
    const bool hot = (cd->nmcd.uItemState & CDIS_HOT) != 0;
    const bool section = n && !TreeView_GetParent(g_tree, h) && (n->kind == Kind::Quick || n->kind == Kind::Pc);
    const bool meter = n && n->kind == Kind::Drive && n->total > 0;
    const int line = Px(ThemeMetrics::kRowHeight);

    Theme_Fill(dc, row, t.nav);
    RECT pill{row.left + Px(6), row.top + Px(2), row.right - Px(6), row.bottom - Px(2)};
    const int radius = Px(ThemeMetrics::kRadiusRow);
    if (sel || drop) {
        Theme_FillRound(dc, pill, radius, t.navSel);
        const RECT bar{pill.left, pill.top + Px(5), pill.left + std::max(1, Px(2)), pill.bottom - Px(5)};
        Theme_Fill(dc, bar, t.accentHi);
    } else if (hot) {
        Theme_FillRound(dc, pill, radius, t.hover);
    }

    // Bouton de dépliage : là où le TreeView l'attend (il en garde les clics).
    RECT btn{};
    TVGETITEMPARTRECTINFO part{h, &btn, TVGIPR_BUTTON};
    if (it.cChildren && SendMessageW(g_tree, TVM_GETITEMPARTRECT, 0, (LPARAM)&part)) {
        btn.top = row.top;
        btn.bottom = row.top + line;
        Glyph_Draw(dc, (it.state & TVIS_EXPANDED) ? Glyph::ChevronDown : Glyph::ChevronRight, btn, t.textFaint, Px(10));
    }

    RECT tr{};
    TreeView_GetItemRect(g_tree, h, &tr, TRUE);  // zone du texte (après le retrait et l'icône)
    RECT first{tr.left, row.top, pill.right - Px(8), row.top + line};
    if (section) {  // titre de section : capitales atténuées, sans icône
        std::wstring caps = text;
        CharUpperBuffW(caps.data(), (DWORD)caps.size());
        first.left = std::max(pill.left + Px(10), (LONG)(btn.right ? btn.right + Px(2) : tr.left - Px(20)));
        Theme_Text(dc, caps.c_str(), (int)caps.size(), first, sel ? t.textHi : t.textDim, Theme_Font(ThemeFont::Caps, dpi),
                   DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
        return CDRF_SKIPDEFAULT;
    }
    {  // icône monochrome à la place de l'icône en couleur du Shell (même emplacement)
        int cx = Px(16), cy = cx;
        if (HIMAGELIST il = TreeView_GetImageList(g_tree, TVSIL_NORMAL)) ImageList_GetIconSize(il, &cx, &cy);
        const RECT ir{tr.left - cx - Px(3), row.top + (line - cy) / 2, tr.left - Px(3), row.top + (line - cy) / 2 + cy};
        const float zoom = Theme_HoverScale(Theme_HoverAnim(g_tree, (UINT_PTR)h, hot, row));
        Glyph_Draw(dc, GlyphOf(h, n), ir, sel ? t.accentText : t.textMid, Px(15), 0, zoom);
    }
    first.left = tr.left + Px(2);
    Theme_Text(dc, text, -1, first, sel ? t.textHi : t.text, Theme_Font(ThemeFont::Ui, dpi),
               DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
    if (meter) {  // seconde ligne : jauge 4 px puis « x libres sur y »
        const double used = 1.0 - (double)n->free / (double)n->total;
        const int bh = std::max(2, Px(4)), rad = Px(2);
        const RECT bar{first.left, row.top + line - Px(3), first.right, row.top + line - Px(3) + bh};
        if (bar.right - bar.left > Px(20)) {
            Theme_FillRound(dc, bar, rad, t.meterTrack);
            RECT fill = bar;
            fill.right = bar.left + (LONG)((bar.right - bar.left) * std::clamp(used, 0.0, 1.0) + 0.5);
            if (fill.right - fill.left >= 2 * rad) Theme_FillRound(dc, fill, rad, used >= 0.9 ? t.danger : t.meterFill);
        }
        const std::wstring info = SizeText(n->free) + L" libres sur " + SizeText(n->total);
        const RECT ir{first.left, bar.bottom + Px(2), first.right, row.bottom - Px(4)};
        Theme_Text(dc, info.c_str(), (int)info.size(), ir, t.textDim, Theme_Font(ThemeFont::Small, dpi),
                   DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
    }
    return CDRF_SKIPDEFAULT;
}

}  // namespace

namespace {
// Exécute le verbe « désépingler » de l'élément `path` de l'Accès rapide.
bool UnpinFromQuickAccess(const std::wstring& path) {
    ComPtr<IShellItem> qa;
    if (FAILED(SHCreateItemFromParsingName(kQuickAccess, nullptr, IID_PPV_ARGS(&qa)))) return false;
    ComPtr<IEnumShellItems> en;
    if (FAILED(qa->BindToHandler(nullptr, BHID_EnumItems, IID_PPV_ARGS(&en))) || !en) return false;
    for (ComPtr<IShellItem> it; en->Next(1, &it, nullptr) == S_OK; it.Reset()) {
        PWSTR p = nullptr;
        if (FAILED(it->GetDisplayName(SIGDN_FILESYSPATH, &p)) || !p) continue;
        const bool same = SamePath(p, path);
        CoTaskMemFree(p);
        if (!same) continue;
        ComPtr<IContextMenu> cm;
        if (FAILED(it->BindToHandler(nullptr, BHID_SFUIObject, IID_PPV_ARGS(&cm)))) return false;
        HMENU menu = CreatePopupMenu();
        if (!menu) return false;
        bool done = false;
        constexpr UINT first = 1, last = 0x7FFF;
        if (SUCCEEDED(cm->QueryContextMenu(menu, 0, first, last, CMF_NORMAL))) {
            // Le nom du verbe varie selon la version (unpinfromhome, unpinfromquickaccess…).
            const int count = GetMenuItemCount(menu);
            for (int i = 0; i < count && !done; ++i) {
                const UINT id = GetMenuItemID(menu, i);
                if (id == (UINT)-1 || id < first || id > last) continue;  // sous-menu, séparateur
                wchar_t verb[128] = {};
                if (FAILED(cm->GetCommandString(id - first, GCS_VERBW, nullptr, (LPSTR)verb, _countof(verb)))) continue;
                if (_wcsnicmp(verb, L"unpinfrom", 9) != 0) continue;
                CMINVOKECOMMANDINFO ci{sizeof ci};
                ci.lpVerb = MAKEINTRESOURCEA(id - first);
                ci.nShow = SW_SHOWNORMAL;
                ci.fMask = CMIC_MASK_FLAG_NO_UI;
                done = SUCCEEDED(cm->InvokeCommand(&ci));
                if (!done) break;
            }
        }
        DestroyMenu(menu);
        return done;
    }
    return false;
}

void StartPinnedRead(const std::wstring& unpinFirst) {
    g_pinnedLoading = true;
    g_pinnedAt = GetTickCount64();
    std::thread([unpinFirst] {
        auto* r = new Result{Result::Pinned};
        const HRESULT co = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
        if (!unpinFirst.empty()) r->unpinFailed = !UnpinFromQuickAccess(unpinFirst);
        r->folders = NavPane_ReadPinned();
        PIDLIST_ABSOLUTE p = nullptr;
        if (SUCCEEDED(SHParseDisplayName(kQuickAccess, nullptr, &p, 0, nullptr))) {
            SHFILEINFOW sfi{};
            if (SHGetFileInfoW((LPCWSTR)p, 0, &sfi, sizeof sfi, SHGFI_PIDL | SHGFI_SYSICONINDEX | SHGFI_SMALLICON))
                r->rootIcon = sfi.iIcon;
            CoTaskMemFree(p);
        }
        for (auto [icon, place] : {std::pair{&r->homeIcon, L"shell:::{f874310e-b6b7-47dc-bc84-b9e6b38f5903}"},
                                   std::pair{&r->binIcon, L"shell:::{645FF040-5081-101B-9F08-00AA002F954E}"},
                                   std::pair{&r->netIcon, L"shell:::{F02C1A0D-BE21-4350-88B0-7367FC96EF3C}"},
                                   std::pair{&r->galleryIcon, L"shell:::{E88865EA-0E1C-4E20-9AA6-EDCD0212C87C}"},
                                   std::pair{&r->linuxIcon, L"shell:::{B2B4A4D1-2754-4140-A2EB-9A76D9D7CDC6}"}}) {
            PIDLIST_ABSOLUTE q = nullptr;
            if (SUCCEEDED(SHParseDisplayName(place, nullptr, &q, 0, nullptr))) {
                SHFILEINFOW sfi{};
                if (SHGetFileInfoW((LPCWSTR)q, 0, &sfi, sizeof sfi, SHGFI_PIDL | SHGFI_SYSICONINDEX | SHGFI_SMALLICON))
                    *icon = sfi.iIcon;
                CoTaskMemFree(q);
            }
        }
        if (SUCCEEDED(co)) CoUninitialize();
        Post(r);
    }).detach();
}
}  // namespace

bool NavPane_PathAt(POINT screen, std::wstring& path) {
    if (!g_tree) return false;
    TVHITTESTINFO hit{};
    hit.pt = screen;
    ScreenToClient(g_tree, &hit.pt);
    HTREEITEM h = TreeView_HitTest(g_tree, &hit);
    Node* n = (hit.flags & TVHT_ONITEM) ? NodeOf(h) : nullptr;
    if (!n || n->kind == Kind::Quick) return false;
    path = n->path;
    return true;
}

void NavPane_RefreshPinned(bool force) {
    if (!g_tree) return;
    if (g_pinnedLoading) {
        g_pinnedAgain |= force;
        return;
    }
    if (!force && GetTickCount64() - g_pinnedAt < 2000) return;
    StartPinnedRead(L"");
}

void NavPane_UnpinWindows(const std::wstring& path) {
    if (!g_tree) return;
    if (g_pinnedLoading) {  // rare : la lecture en cours finit vite, on attend son résultat
        g_unpinQueued = path;
        return;
    }
    StartPinnedRead(path);
}

void NavPane_SetViewPrefs(const ViewPrefs& p) {
    {
        std::lock_guard lock(g_prefsMutex);
        if (g_prefs == p) return;
        g_prefs = p;
    }
    if (!g_tree) return;
    std::vector<uintptr_t> reload;  // dossiers ouverts : relus avec les nouvelles règles
    for (const auto& [id, n] : g_nodes)
        if ((n.kind == Kind::Folder || n.kind == Kind::Drive) && n.loaded && !n.loading) reload.push_back(id);
    for (uintptr_t id : reload) StartLoad(id);
}

std::wstring NavPane_DriveText(const std::wstring& root) {
    for (const auto& [id, n] : g_nodes) {
        if (n.kind != Kind::Drive || _wcsicmp(n.path.c_str(), root.c_str()) != 0) continue;
        wchar_t text[260] = {};
        TVITEMW it{};
        it.mask = TVIF_TEXT;
        it.hItem = n.h;
        it.pszText = text;
        it.cchTextMax = _countof(text);
        return TreeView_GetItem(g_tree, &it) ? std::wstring(text) : std::wstring();
    }
    return {};
}

void NavPane_RefreshDrives() {
    if (!g_pc) return;
    if (Node* n = NodeOf(g_pc)) {
        n->loading = false;
        StartLoad(IdOf(g_pc));
    }
}

void NavPane_OnResult(LPARAM lp) {
    std::unique_ptr<Result> r((Result*)lp);
    if (!g_tree) return;
    if (r->type == Result::Pinned) {
        g_pinnedLoading = false;
        g_shownPins = r->folders;
        if (r->unpinFailed && g_host.status) g_host.status(L"Impossible de désépingler ce dossier de l'Accès rapide.");
        if (!g_unpinQueued.empty()) {
            const std::wstring p = std::move(g_unpinQueued);
            g_unpinQueued.clear();
            g_pinnedAgain = false;
            StartPinnedRead(p);
        } else if (g_pinnedAgain) {
            g_pinnedAgain = false;
            NavPane_RefreshPinned(true);
        }
        const bool first = !TreeView_GetChild(g_tree, g_quick);
        SyncChildren(g_quick, r->folders, Kind::Pinned);
        SetIcon(g_quick, r->rootIcon);
        SetIcon(g_home, r->homeIcon);
        SetIcon(g_bin, r->binIcon);
        SetIcon(g_net, r->netIcon);
        SetIcon(g_gallery, r->galleryIcon);
        if (g_linux) SetIcon(g_linux, r->linuxIcon);
        SetChildrenFlag(g_quick, !r->folders.empty());
        if (first && !r->folders.empty()) TreeView_Expand(g_tree, g_quick, TVE_EXPAND);
        return;
    }
    auto f = g_nodes.find(r->id);
    if (f == g_nodes.end()) return;  // nœud supprimé entre-temps
    Node& n = f->second;
    n.loading = false;
    n.loaded = true;
    const HTREEITEM h = n.h;
    const bool expand = n.expandWhenLoaded;
    n.expandWhenLoaded = false;
    const Kind kind = n.kind == Kind::Pc ? Kind::Drive : Kind::Folder;
    SyncChildren(h, r->folders, kind);  // (peut invalider `n` : on ne s'en sert plus)
    if (h == g_pc) SetIcon(h, r->rootIcon);
    SetChildrenFlag(h, !r->folders.empty());
    if (expand && !r->folders.empty()) TreeView_Expand(g_tree, h, TVE_EXPAND);
    if (!g_expandTo.empty()) ExpandStep();
}

void NavPane_ShowPath(const std::wstring& path) {
    if (!g_tree) return;
    HTREEITEM h = path.empty() ? g_pc : FindByPath(path);
    if (!h && (Net_IsServerPath(path) || path == kNetPath)) h = g_net;
    if (h == TreeView_GetSelection(g_tree)) return;
    g_syncing = true;
    TreeView_SelectItem(g_tree, h);  // nullptr : plus rien de sélectionné
    g_syncing = false;
}

void NavPane_FolderListed(const DirData& d) {
    if (!g_tree) return;
    for (auto& [id, n] : g_nodes) {
        const bool match = d.isRoot() ? n.kind == Kind::Pc
                                      : (n.kind == Kind::Folder || n.kind == Kind::Drive) &&
                                            _wcsicmp(n.path.c_str(), d.path.c_str()) == 0;
        if (!match || !n.loaded || n.loading) continue;
        const HTREEITEM h = n.h;
        const Kind kind = d.isRoot() ? Kind::Drive : Kind::Folder;
        const std::vector<NavFolder> want = FoldersOf(d, false);  // pas de lecture disque ici
        SyncChildren(h, want, kind);
        SetChildrenFlag(h, !want.empty());
        return;  // g_nodes a pu changer : on s'arrête là
    }
}

bool NavPane_Notify(const NMHDR* hdr, LRESULT* result) {
    if (!g_tree || hdr->hwndFrom != g_tree) return false;
    switch (hdr->code) {
        case NM_CUSTOMDRAW: *result = TreeCustomDraw((NMTVCUSTOMDRAW*)hdr); return true;
        case TVN_ITEMEXPANDINGW: {
            const auto* nm = (const NMTREEVIEWW*)hdr;
            *result = FALSE;
            if (!(nm->action & TVE_EXPAND)) return true;
            Node* n = NodeOf(nm->itemNew.hItem);
            if (!n || n->loaded) return true;
            // Pas encore lu : on ouvrira quand la lecture (sur un thread) reviendra.
            n->expandWhenLoaded = true;
            StartLoad(IdOf(nm->itemNew.hItem));
            *result = TRUE;
            return true;
        }
        case TVN_SELCHANGEDW: {
            const auto* nm = (const NMTREEVIEWW*)hdr;
            *result = 0;
            if (g_syncing || (nm->action != TVC_BYMOUSE && nm->action != TVC_BYKEYBOARD)) return true;
            Node* n = NodeOf(nm->itemNew.hItem);
            if (n && n->kind != Kind::Quick && g_host.navigate) g_host.navigate(n->path);
            return true;
        }
        case TVN_DELETEITEMW: {
            const auto* nm = (const NMTREEVIEWW*)hdr;
            g_nodes.erase((uintptr_t)nm->itemOld.lParam);
            *result = 0;
            return true;
        }
    }
    return false;
}

void NavPane_ContextMenu(LPARAM lp) {
    if (!g_tree || !g_host.contextMenu) return;
    POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
    HTREEITEM h = nullptr;
    if (lp == -1) {  // clavier (Maj+F10, touche Menu) : l'élément sélectionné
        h = TreeView_GetSelection(g_tree);
        RECT r{};
        if (!h || !TreeView_GetItemRect(g_tree, h, &r, TRUE)) return;
        pt = {r.left, r.bottom};
        ClientToScreen(g_tree, &pt);
    } else {
        TVHITTESTINFO hit{};
        hit.pt = pt;
        ScreenToClient(g_tree, &hit.pt);
        h = TreeView_HitTest(g_tree, &hit);
        if (!(hit.flags & TVHT_ONITEM)) h = nullptr;
    }
    Node* n = NodeOf(h);
    if (!n || n->kind == Kind::Quick || n->kind == Kind::Place) return;
    const std::wstring path = n->path;
    TreeView_SelectDropTarget(g_tree, h);  // repère l'élément visé, comme l'Explorateur
    g_host.contextMenu(path, pt);
    if (g_tree) TreeView_SelectDropTarget(g_tree, nullptr);
}
