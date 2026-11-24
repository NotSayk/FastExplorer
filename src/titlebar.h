#pragma once
// Haut de la fenêtre « Mystical Blue » : barre d'onglets dessinée (dans la barre de titre)
// et prototype de translucidité Acrylic.
//
// La barre d'onglets répond aux messages d'un WC_TABCONTROL dont la fenêtre principale se sert
// (TCM_INSERTITEMW, TCM_SETITEMW, TCM_DELETEALLITEMS, TCM_GETITEMCOUNT, TCM_SETCURSEL,
// TCM_GETCURSEL, TCM_HITTEST, TCM_HIGHLIGHTITEM) et envoie à son parent, par WM_NOTIFY :
//   - TCN_SELCHANGE : clic sur un onglet (sélection déjà changée) ;
//   - NM_RCLICK     : clic droit sur un onglet ;
//   - TSN_CLOSE / TSN_NEW / TSN_OVERFLOW (NMTABSTRIP) : bouton ×, bouton +, liste des onglets
//     masqués (trop d'onglets pour la largeur).
// Le vide de la barre renvoie HTTRANSPARENT : la fenêtre principale en fait la barre de titre
// (déplacement, double-clic, menu système).

#include "win.h"

#include <commctrl.h>

constexpr UINT TSN_CLOSE = (UINT)(TCN_FIRST - 20);
constexpr UINT TSN_NEW = (UINT)(TCN_FIRST - 21);
constexpr UINT TSN_OVERFLOW = (UINT)(TCN_FIRST - 22);

struct NMTABSTRIP {
    NMHDR hdr;
    int item;   // onglet (TSN_CLOSE), sinon -1
    POINT pt;   // coin bas-gauche du bouton, en coordonnées écran (TSN_OVERFLOW)
};

HWND TabStrip_Create(HWND parent, UINT id);

// ── Translucidité (prototype, désactivé par défaut) ──
// HKCU\Software\FastExplorer\Acrylic (DWORD) ≠ 0 : fond Acrylic de DWM sous la barre de titre.
// Lu une fois au démarrage.
bool Chrome_Acrylic();
// Alpha opacité des surfaces « titlebar » quand l'Acrylic est actif (le reste reste opaque).
constexpr BYTE kChromeAcrylicAlpha = 0xB0;
// Tampon BGRA 32 bits (haut en bas) peint en GDI : les pixels de la couleur `key` reçoivent
// l'alpha `alpha` (prémultiplié), tous les autres deviennent opaques. À appeler juste avant
// la copie à l'écran, sur une surface où le cadre DWM est étendu.
void Chrome_KeyAlpha(void* bits, int width, int height, COLORREF key, BYTE alpha);
