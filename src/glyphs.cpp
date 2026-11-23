// Icônes monochromes : voir glyphs.h.
// ÉBAUCHE : seul un carré arrondi est dessiné ; le jeu complet est à faire (bloc D7 / agent « glyphes »).

#include "glyphs.h"

#include "theme.h"

#include <algorithm>

void Glyph_Draw(HDC dc, Glyph g, const RECT& r, COLORREF color, int sizePx, float strokePx) {
    if (g == Glyph::None) return;
    const int w = r.right - r.left, h = r.bottom - r.top;
    const int s = sizePx > 0 ? sizePx : std::min(w, h);
    RECT box{r.left + (w - s) / 2, r.top + (h - s) / 2, 0, 0};
    box.right = box.left + s;
    box.bottom = box.top + s;
    InflateRect(&box, -s / 6, -s / 6);
    (void)strokePx;
    Theme_FrameRound(dc, box, std::max(1, s / 8), color, std::max(1, s / 14));
}
