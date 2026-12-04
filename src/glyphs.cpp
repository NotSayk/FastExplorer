// Icônes monochromes : voir glyphs.h.
//
// Chaque glyphe est décrit sur une grille 24×24 par une petite chaîne de type SVG (sous-ensemble :
// M L H V C A Z, absolues ou relatives), plus trois primitives à nous :
//   O cx cy r          cercle au trait
//   D cx cy r          disque plein (petits points : « ··· », bouton radio…)
//   R x y l h r        rectangle arrondi au trait
// La chaîne est analysée UNE fois, au premier dessin, en deux GraphicsPath (trait, plein) gardés en
// cache ; chaque appel ne fait plus qu'appliquer une matrice d'échelle et tracer.

#include "glyphs.h"

#include <objidl.h>  // IStream, requis par gdiplus.h avec WIN32_LEAN_AND_MEAN

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <mutex>
#include <string>
#include <vector>

namespace Gdiplus {
using std::max;
using std::min;
}  // namespace Gdiplus
#include <gdiplus.h>

#pragma comment(lib, "gdiplus.lib")

namespace {

using namespace Gdiplus;

constexpr float kPi = 3.14159265358979f;

// Description d'un glyphe : nom (planche de test) et chemin.
struct GlyphDef {
    const wchar_t* name;
    const char* path;
};

// Morceaux communs.
#define FILE_BODY "M6 3h8l4 4v14H6z M14 3v4h4 "
#define TRASH "M4 7h16 M10 11v6 M14 11v6 M6 7l1 13h10l1-13 M9 7V4h6v3"

// Dans l'ordre exact de l'enum Glyph.
constexpr GlyphDef kDefs[] = {
    {L"None", ""},
    // ── Navigation ──
    {L"Back", "M15 18l-6-6 6-6"},
    {L"Forward", "M9 18l6-6-6-6"},
    {L"Up", "M12 19V5 M5 12l7-7 7 7"},
    {L"Refresh", "M20 12A8 8 0 1 1 19.25 8.62 M20 4v5h-5"},
    {L"ChevronRight", "M10 7l5 5-5 5"},
    {L"ChevronDown", "M6 9l6 6 6-6"},
    {L"ChevronLeft", "M14 7l-5 5 5 5"},
    {L"Close", "M6 6l12 12 M18 6L6 18"},
    {L"Plus", "M12 5v14 M5 12h14"},
    {L"Search", "O11 11 7 M20 20l-3.5-3.5"},
    {L"More", "D5 12 1.6 D12 12 1.6 D19 12 1.6"},
    // ── Fichiers et lieux ──
    {L"Folder", "M3 6.5A1.5 1.5 0 0 1 4.5 5H9l2 2h8.5A1.5 1.5 0 0 1 21 8.5v9a1.5 1.5 0 0 1-1.5 1.5h-15A1.5 1.5 0 0 1 3 17.5z"},
    {L"FolderOpen", "M4.5 19A1.5 1.5 0 0 1 3 17.5v-11A1.5 1.5 0 0 1 4.5 5H9l2 2h6.5A1.5 1.5 0 0 1 19 8.5V10 "
                    "M4.5 19L7 11h14.5l-2.65 7a1.5 1.5 0 0 1-1.4 1z"},
    {L"File", FILE_BODY},
    {L"FileCode", FILE_BODY "M10.5 12l-2 2.5 2 2.5 M13.5 12l2 2.5-2 2.5"},
    {L"FileHeader", FILE_BODY "M9.5 12v5 M14.5 12v5 M9.5 14.5h5"},
    {L"FileText", FILE_BODY "M9 13h6 M9 17h6"},
    {L"Image", "R3 5 18 14 1.5 O9 10 1.5 M21 16l-5-5-8 8"},
    {L"Home", "M4 11l8-7 8 7v9h-5v-6H9v6H4z"},
    {L"Gallery", "R3 8 15 12 1.5 M7 4.5h12.5A1.5 1.5 0 0 1 21 6v10 M3 17.5l4-4 6.5 6.5 M12 16l2.5-2.5 3.5 3.5"},
    {L"Desktop", "R3 4 18 12 1.5 M8 20h8 M12 16v4"},
    {L"Download", "M12 4v11 M7 10l5 5 5-5 M5 20h14"},
    {L"Documents", "M9 3h6l4 4v11H9z M15 3v4h4 M6 6.5V21h9.5 M11.5 11h4 M11.5 14h4"},
    {L"Music", "M9 18V5l11-2v13 O6.5 18 2.5 O17.5 16 2.5 M9 9l11-2"},
    {L"Video", "R3 6 13 12 2 M16 10.5l5-3v9l-5-3"},
    {L"Bookmark", "M7 4h10v16l-5-4-5 4z"},
    {L"Drive", "M3 13h18v5.5a1.5 1.5 0 0 1-1.5 1.5h-15A1.5 1.5 0 0 1 3 18.5z M3 13l3-8h12l3 8 D7 16.5 1.1"},
    {L"DriveUsb", "R7 9 10 12 2 M9 9V3h6v6 D10.75 6 0.9 D13.25 6 0.9"},
    {L"Network", "R9 3 6 5 1 R3 16 6 5 1 R15 16 6 5 1 M12 8v4 M6 16v-4h12v4"},
    {L"Trash", TRASH},
    {L"Linux", "M12 3C9.8 3 8.5 4.8 8.5 7.2c0 1.6-.6 2.7-1.6 4.1C5.7 13 5 14.7 5 16.5 "
               "M12 3c2.2 0 3.5 1.8 3.5 4.2 0 1.6.6 2.7 1.6 4.1 1.2 1.7 1.9 3.4 1.9 5.2 "
               "M3.5 19.5l2.5-3 3 3.5z M20.5 19.5l-2.5-3-3 3.5z M9 20h6 "
               "D10.5 7 0.85 D13.5 7 0.85 M10.75 9.5L12 10.6l1.25-1.1"},
    {L"Phone", "R6 2.5 12 19 2.5 M10.5 18.5h3"},
    {L"Cloud", "M7.5 19A4.5 4.5 0 0 1 6.6 10.1A5.5 5.5 0 0 1 17.2 9A5 5 0 0 1 17 19z"},
    {L"Archive", "R3 4 18 4 1 M5 8v10.5A1.5 1.5 0 0 0 6.5 20h11a1.5 1.5 0 0 0 1.5-1.5V8 M10 12h4"},
    // ── Commandes ──
    {L"Cut", "O6 18 2.5 O18 18 2.5 M8 16L19 4 M16 16L5 4"},
    {L"Copy", "R8 8 12 12 1.5 M16 8V5.5A1.5 1.5 0 0 0 14.5 4h-9A1.5 1.5 0 0 0 4 5.5v9A1.5 1.5 0 0 0 5.5 16H8"},
    {L"Paste", "R5 5 14 16 1.5 M9 5V3h6v2 M9 11h6 M9 15h4"},
    {L"Rename", "M4 20h4L19 9l-4-4L4 16z M13 7l4 4"},
    {L"Delete", TRASH},
    {L"Sort", "M7 4v16 M3 16l4 4 4-4 M17 20V4 M13 8l4-4 4 4"},
    {L"ViewGrid", "R4 4 7 7 1 R13 4 7 7 1 R4 13 7 7 1 R13 13 7 7 1"},
    {L"ViewList", "M9 6h11 M9 12h11 M9 18h11 D4.5 6 1.2 D4.5 12 1.2 D4.5 18 1.2"},
    {L"ViewDetails", "R3 4 18 16 1.5 M3 9h18 M3 14.5h18 M9 9v11"},
    {L"Branch", "O6 6 2 O6 18 2 O18 8 2 M6 8v8 M18 10c0 4-6 3-10 6.5"},
    {L"PreviewPane", "R3 4 18 16 1.5 M15 4v16"},
    {L"DualPane", "R3 4 18 16 1.5 M12 4v16"},
    {L"Terminal", "R3 4 18 16 2 M7 9l3 3-3 3 M12 15h5"},
    {L"Check", "M5 12l5 5 9-10"},
    {L"Radio", "O12 12 8 D12 12 3.5"},
    {L"Filter", "M4 5h16l-6 7.5V18l-4 2v-7.5z"},
    {L"Pin", "M9 4h6 M10 4v5.5L7 13.5h10L14 9.5V4 M12 13.5V20"},
    {L"Settings", "G O12 12 3"},  // G : roue dentée calculée (voir Gear)
    {L"Hash", "M5 9h15 M4 15h15 M10 4L8 20 M16 4l-2 16"},
    {L"Queue", "M4 6h14 M4 11h14 M4 16h7 M15 14v6l5-3z"},
    {L"Warning", "M12 4L2.8 19.5h18.4z M12 10v4.5 D12 17.1 1.05"},
    {L"Info", "O12 12 9 M12 11v5.5 D12 7.9 1.1"},
    {L"Lightning", "M13 3L5 13.5h6L10 21l8-10.5h-6z"},
    {L"Power", "M12 3v8 M7.05 8.05A7 7 0 1 0 16.95 8.05"},  // arc ouvert en haut, trait vertical
};
static_assert(sizeof(kDefs) / sizeof(kDefs[0]) == (size_t)Glyph::Count_, "kDefs doit suivre l'enum Glyph");

// ── Analyse d'une description en GraphicsPath ──

class PathParser {
public:
    PathParser(const char* s, GraphicsPath& stroke, GraphicsPath& fill) : s_(s), stroke_(stroke), fill_(fill) {}

    void Run() {
        char cmd = 0;
        for (;;) {
            Skip();
            if (!*s_) break;
            if (IsCmd(*s_)) cmd = *s_++;
            else if (!cmd) break;  // nombre orphelin : on arrête là
            Exec(cmd);
            // Après M, les couples suivants sont des L implicites.
            if (cmd == 'M') cmd = 'L';
            else if (cmd == 'm') cmd = 'l';
        }
    }

private:
    static bool IsCmd(char c) { return std::strchr("MmLlHhVvCcAaZzODRG", c) != nullptr; }

    void Skip() {
        while (*s_ == ' ' || *s_ == ',') ++s_;
    }

    float Num() {
        Skip();
        char* end = nullptr;
        const float v = std::strtof(s_, &end);
        if (end == s_) {  // syntaxe incorrecte : on consomme un caractère pour ne pas boucler
            if (*s_) ++s_;
            return 0.f;
        }
        s_ = end;
        return v;
    }

    void LineTo(float x, float y) {
        stroke_.AddLine(cx_, cy_, x, y);
        cx_ = x;
        cy_ = y;
    }

    void Exec(char c) {
        const bool rel = c >= 'a' && c <= 'z';
        const float ox = rel ? cx_ : 0.f, oy = rel ? cy_ : 0.f;
        switch (c) {
            case 'M': case 'm': {
                const float x = ox + Num(), y = oy + Num();
                stroke_.StartFigure();
                cx_ = sx_ = x;
                cy_ = sy_ = y;
                break;
            }
            case 'L': case 'l': {
                const float x = ox + Num(), y = oy + Num();
                LineTo(x, y);
                break;
            }
            case 'H': case 'h': LineTo(ox + Num(), cy_); break;
            case 'V': case 'v': LineTo(cx_, oy + Num()); break;
            case 'C': case 'c': {
                const float x1 = ox + Num(), y1 = oy + Num(), x2 = ox + Num(), y2 = oy + Num();
                const float x = ox + Num(), y = oy + Num();
                stroke_.AddBezier(cx_, cy_, x1, y1, x2, y2, x, y);
                cx_ = x;
                cy_ = y;
                break;
            }
            case 'A': case 'a': {
                const float rx = Num(), ry = Num();
                Num();  // rotation de l'axe : jamais utilisée ici
                const bool large = Num() != 0.f, sweep = Num() != 0.f;
                const float x = ox + Num(), y = oy + Num();
                Arc(rx, ry, large, sweep, x, y);
                break;
            }
            case 'Z': case 'z':
                stroke_.CloseFigure();
                cx_ = sx_;
                cy_ = sy_;
                break;
            case 'O': {
                const float x = Num(), y = Num(), r = Num();
                stroke_.StartFigure();
                stroke_.AddEllipse(x - r, y - r, 2 * r, 2 * r);
                break;
            }
            case 'D': {
                const float x = Num(), y = Num(), r = Num();
                fill_.StartFigure();
                fill_.AddEllipse(x - r, y - r, 2 * r, 2 * r);
                break;
            }
            case 'R': {
                const float x = Num(), y = Num(), w = Num(), h = Num(), r = Num();
                RoundRect(x, y, w, h, r);
                break;
            }
            case 'G': Gear(); break;
            default: break;
        }
    }

    // Arc elliptique SVG (sans rotation) converti en centre + angles (SVG 1.1, annexe F.6.5).
    void Arc(float rx, float ry, bool large, bool sweep, float x, float y) {
        const float x1 = cx_, y1 = cy_;
        if ((x1 == x && y1 == y) || rx <= 0.f || ry <= 0.f) {
            LineTo(x, y);
            return;
        }
        const float dx = (x1 - x) / 2, dy = (y1 - y) / 2;
        const float lambda = dx * dx / (rx * rx) + dy * dy / (ry * ry);
        if (lambda > 1.f) {
            rx *= std::sqrt(lambda);
            ry *= std::sqrt(lambda);
        }
        const float num = rx * rx * ry * ry - rx * rx * dy * dy - ry * ry * dx * dx;
        const float den = rx * rx * dy * dy + ry * ry * dx * dx;
        float coef = std::sqrt(std::max(0.f, num / den));
        if (large == sweep) coef = -coef;
        const float ccx = coef * rx * dy / ry + (x1 + x) / 2;
        const float ccy = -coef * ry * dx / rx + (y1 + y) / 2;
        const float a1 = std::atan2((y1 - ccy) / ry, (x1 - ccx) / rx);
        const float a2 = std::atan2((y - ccy) / ry, (x - ccx) / rx);
        float da = a2 - a1;
        if (sweep && da < 0) da += 2 * kPi;
        if (!sweep && da > 0) da -= 2 * kPi;
        stroke_.AddArc(ccx - rx, ccy - ry, 2 * rx, 2 * ry, a1 * 180.f / kPi, da * 180.f / kPi);
        cx_ = x;
        cy_ = y;
    }

    void RoundRect(float x, float y, float w, float h, float r) {
        stroke_.StartFigure();
        r = std::min(r, std::min(w, h) / 2);
        if (r <= 0.f) {
            stroke_.AddRectangle(RectF(x, y, w, h));
            return;
        }
        const float d = 2 * r;
        stroke_.AddArc(x, y, d, d, 180, 90);
        stroke_.AddArc(x + w - d, y, d, d, 270, 90);
        stroke_.AddArc(x + w - d, y + h - d, d, d, 0, 90);
        stroke_.AddArc(x, y + h - d, d, d, 90, 90);
        stroke_.CloseFigure();
    }

    // Roue dentée : 8 dents trapézoïdales autour de (12,12).
    void Gear() {
        constexpr int kTeeth = 8;
        constexpr float rOut = 9.f, rIn = 6.6f;
        const float step = 2 * kPi / kTeeth;
        std::vector<PointF> pts;
        for (int i = 0; i < kTeeth; ++i) {
            const float a = i * step;
            const float spans[4][2] = {{-0.30f, rIn}, {-0.17f, rOut}, {0.17f, rOut}, {0.30f, rIn}};
            for (const auto& sp : spans)
                pts.emplace_back(12 + sp[1] * std::cos(a + sp[0] * step),
                                 12 + sp[1] * std::sin(a + sp[0] * step));
        }
        stroke_.StartFigure();
        stroke_.AddLines(pts.data(), (INT)pts.size());
        stroke_.CloseFigure();
    }

    const char* s_;
    GraphicsPath& stroke_;
    GraphicsPath& fill_;
    float cx_ = 0, cy_ = 0, sx_ = 0, sy_ = 0;
};

// ── GDI+ et cache ──

ULONG_PTR g_token = 0;
std::once_flag g_once;

struct Cached {
    GraphicsPath* stroke = nullptr;
    GraphicsPath* fill = nullptr;  // nullptr si le glyphe n'a pas de partie pleine
};
Cached g_cache[(size_t)Glyph::Count_];

// Démarre GDI+ (compteur de références : indépendant de celui de theme.cpp) et construit tous les
// chemins. Ils vivent jusqu'à la fin du process : jamais détruits, car GDI+ n'est jamais arrêté et
// un destructeur statique tournerait après lui sinon. Aucune ressource GDI n'est en jeu.
void Init() {
    std::call_once(g_once, [] {
        GdiplusStartupInput in;
        GdiplusStartup(&g_token, &in, nullptr);
        for (size_t i = 1; i < (size_t)Glyph::Count_; ++i) {
            auto* stroke = new GraphicsPath();
            auto* fill = new GraphicsPath();
            PathParser(kDefs[i].path, *stroke, *fill).Run();
            g_cache[i].stroke = stroke;
            if (fill->GetPointCount() > 0) g_cache[i].fill = fill;
            else delete fill;
        }
    });
}

Color ToColor(COLORREF c, BYTE a = 255) { return Color(a, GetRValue(c), GetGValue(c), GetBValue(c)); }

// Trace le glyphe dans un carré de `size` px dont le coin est (x, y).
void DrawOn(Graphics& gr, Glyph g, float x, float y, float size, const Color& color, float strokePx) {
    if (g <= Glyph::None || g >= Glyph::Count_ || size <= 0) return;
    Init();
    const Cached& c = g_cache[(size_t)g];
    const float k = size / 24.f;
    if (strokePx <= 0) strokePx = std::max(1.f, 1.6f * k);
    gr.SetSmoothingMode(SmoothingModeAntiAlias);
    gr.SetPixelOffsetMode(PixelOffsetModeHalf);
    Matrix old;
    gr.GetTransform(&old);
    gr.TranslateTransform(x, y);
    gr.ScaleTransform(k, k);
    Pen pen(color, strokePx / k);  // largeur en unités de la grille : la matrice la ramène en pixels
    pen.SetLineCap(LineCapRound, LineCapRound, DashCapRound);
    pen.SetLineJoin(LineJoinRound);
    if (c.stroke) gr.DrawPath(&pen, c.stroke);
    if (c.fill) {
        SolidBrush b(color);
        gr.FillPath(&b, c.fill);
    }
    gr.SetTransform(&old);
}

// ── Fichiers de test et icône ──

bool EncoderClsid(const wchar_t* mime, CLSID* out) {
    UINT n = 0, bytes = 0;
    GetImageEncodersSize(&n, &bytes);
    if (!bytes) return false;
    std::vector<BYTE> buf(bytes);
    auto* enc = (ImageCodecInfo*)buf.data();
    if (GetImageEncoders(n, bytes, enc) != Ok) return false;
    for (UINT i = 0; i < n; ++i)
        if (wcscmp(enc[i].MimeType, mime) == 0) {
            *out = enc[i].Clsid;
            return true;
        }
    return false;
}

bool SavePng(Bitmap& bmp, const wchar_t* file) {
    CLSID png;
    return EncoderClsid(L"image/png", &png) && bmp.Save(file, &png, nullptr) == Ok;
}

// Icône de l'application : dossier au trait et éclair plein, cobalt clair.
void DrawAppIcon(Graphics& gr, float size) {
    const Color cobalt(255, 0x6A, 0x97, 0xFF);
    // Trait un peu plus fort que les glyphes : l'icône doit tenir à 16 px sur n'importe quel fond.
    const float stroke = std::max(1.3f, 1.9f * size / 24.f);
    DrawOn(gr, Glyph::Folder, 0, 0, size, cobalt, stroke);
    // Éclair réduit, posé dans le corps du dossier.
    static GraphicsPath* bolt = [] {
        auto* p = new GraphicsPath();
        const PointF pts[] = {{13.4f, 8.6f}, {8.6f, 14.4f}, {11.8f, 14.4f}, {10.9f, 18.6f}, {15.6f, 12.6f}, {12.4f, 12.6f}};
        p->AddPolygon(pts, 6);
        return p;
    }();
    const float k = size / 24.f;
    Matrix old;
    gr.GetTransform(&old);
    gr.ScaleTransform(k, k);
    SolidBrush b(cobalt);
    gr.FillPath(&b, bolt);
    Pen pen(cobalt, std::max(0.6f, 0.8f * k) / k);
    pen.SetLineJoin(LineJoinRound);
    gr.DrawPath(&pen, bolt);
    gr.SetTransform(&old);
}

// Rendu d'une image de l'icône en DIB 32 bits (format ICO : BITMAPINFOHEADER, lignes de bas en
// haut, puis masque ET à 1 bit, nul puisque l'alpha suffit).
std::vector<BYTE> IconDib(int s) {
    Bitmap bmp(s, s, PixelFormat32bppARGB);
    {
        Graphics gr(&bmp);
        gr.Clear(Color(0, 0, 0, 0));
        DrawAppIcon(gr, (float)s);
    }
    BitmapData bd{};
    Rect all(0, 0, s, s);
    bmp.LockBits(&all, ImageLockModeRead, PixelFormat32bppARGB, &bd);
    const int maskStride = ((s + 31) / 32) * 4;
    std::vector<BYTE> out(sizeof(BITMAPINFOHEADER) + (size_t)s * s * 4 + (size_t)maskStride * s, 0);
    auto* bih = (BITMAPINFOHEADER*)out.data();
    bih->biSize = sizeof(BITMAPINFOHEADER);
    bih->biWidth = s;
    bih->biHeight = 2 * s;  // couleur + masque
    bih->biPlanes = 1;
    bih->biBitCount = 32;
    bih->biCompression = BI_RGB;
    BYTE* px = out.data() + sizeof(BITMAPINFOHEADER);
    for (int y = 0; y < s; ++y)
        memcpy(px + (size_t)(s - 1 - y) * s * 4, (BYTE*)bd.Scan0 + (size_t)y * bd.Stride, (size_t)s * 4);
    bmp.UnlockBits(&bd);
    return out;
}

std::vector<BYTE> IconPng(int s) {
    std::vector<BYTE> out;
    Bitmap bmp(s, s, PixelFormat32bppARGB);
    {
        Graphics gr(&bmp);
        gr.Clear(Color(0, 0, 0, 0));
        DrawAppIcon(gr, (float)s);
    }
    CLSID png;
    IStream* st = nullptr;
    if (!EncoderClsid(L"image/png", &png) || FAILED(CreateStreamOnHGlobal(nullptr, TRUE, &st))) return out;
    if (bmp.Save(st, &png, nullptr) == Ok) {
        STATSTG stat{};
        st->Stat(&stat, STATFLAG_NONAME);
        out.resize((size_t)stat.cbSize.QuadPart);
        LARGE_INTEGER zero{};
        st->Seek(zero, STREAM_SEEK_SET, nullptr);
        ULONG got = 0;
        st->Read(out.data(), (ULONG)out.size(), &got);
        out.resize(got);
    }
    st->Release();
    return out;
}

}  // namespace

void Glyph_Draw(HDC dc, Glyph g, const RECT& r, COLORREF color, int sizePx, float strokePx, float zoom) {
    if (g <= Glyph::None || g >= Glyph::Count_) return;
    const int w = r.right - r.left, h = r.bottom - r.top;
    const int s = sizePx > 0 ? sizePx : std::min(w, h);
    if (s <= 0) return;
    Init();
    Graphics gr(dc);
    // Au repos, coin sur un pixel entier (net) ; zoomé, agrandi autour du même centre.
    const float z = (float)s * std::max(zoom, 0.f), grow = (z - (float)s) / 2.f;
    if (strokePx > 0) strokePx *= std::max(zoom, 0.f);
    DrawOn(gr, g, (float)(r.left + (w - s) / 2) - grow, (float)(r.top + (h - s) / 2) - grow, z, ToColor(color), strokePx);
}

const wchar_t* Glyph_Name(Glyph g) {
    return g >= Glyph::None && g < Glyph::Count_ ? kDefs[(size_t)g].name : L"";
}

int Glyph_RenderSheet(const wchar_t* pngFile) {
    Init();
    constexpr int kSizes[] = {14, 16, 20, 32, 48};
    constexpr int kCols = 6, kCellW = 190, kCellH = 86, kPad = 16;
    constexpr int n = (int)Glyph::Count_ - 1;
    const int rows = (n + kCols - 1) / kCols;
    Bitmap bmp(kPad * 2 + kCols * kCellW, kPad * 2 + rows * kCellH, PixelFormat32bppARGB);
    {
        Graphics gr(&bmp);
        gr.Clear(Color(255, 0x1C, 0x1C, 0x23));
        gr.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);
        const Color fg(255, 0xDC, 0xDC, 0xDC);
        FontFamily fam(L"Segoe UI");
        Font font(&fam, 11.f, FontStyleRegular, UnitPixel);
        SolidBrush label(Color(255, 0x88, 0x8A, 0x9A));
        for (int i = 0; i < n; ++i) {
            const int cx = kPad + (i % kCols) * kCellW, cy = kPad + (i / kCols) * kCellH;
            int x = cx;
            for (int s : kSizes) {
                // Positions entières : comme dans l'interface, où les rectangles sont en pixels.
                DrawOn(gr, (Glyph)(i + 1), (float)x, (float)(cy + 48 - s), (float)s, fg, 0);
                x += s + 6;
            }
            gr.ResetTransform();
            gr.DrawString(kDefs[i + 1].name, -1, &font, PointF((float)cx, (float)(cy + 54)), &label);
        }
    }
    return SavePng(bmp, pngFile) ? 0 : 1;
}

int Glyph_WriteAppIcon(const wchar_t* icoFile) {
    Init();
    constexpr int kSizes[] = {16, 20, 24, 32, 48, 64, 256};
    constexpr int n = (int)(sizeof(kSizes) / sizeof(kSizes[0]));
    std::vector<std::vector<BYTE>> imgs;
    for (int s : kSizes) imgs.push_back(s >= 256 ? IconPng(s) : IconDib(s));  // PNG pour 256, DIB sinon
    std::vector<BYTE> out(6 + 16 * n);
    auto put16 = [&](size_t at, unsigned v) { out[at] = (BYTE)v; out[at + 1] = (BYTE)(v >> 8); };
    auto put32 = [&](size_t at, unsigned v) { put16(at, v & 0xFFFF); put16(at + 2, v >> 16); };
    put16(2, 1);  // type : icône
    put16(4, n);
    for (int i = 0; i < n; ++i) {
        if (imgs[i].empty()) return 1;
        const size_t e = 6 + 16 * (size_t)i;
        out[e] = (BYTE)(kSizes[i] >= 256 ? 0 : kSizes[i]);
        out[e + 1] = out[e];
        put16(e + 4, 1);   // plans
        put16(e + 6, 32);  // bits par pixel
        put32(e + 8, (unsigned)imgs[i].size());
        put32(e + 12, (unsigned)out.size());
        out.insert(out.end(), imgs[i].begin(), imgs[i].end());
    }
    HANDLE f = CreateFileW(icoFile, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return 1;
    DWORD w = 0;
    const BOOL ok = WriteFile(f, out.data(), (DWORD)out.size(), &w, nullptr);
    CloseHandle(f);
    return ok && w == out.size() ? 0 : 1;
}
