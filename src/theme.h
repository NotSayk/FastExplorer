#pragma once
// Thème « Mystical Blue » : jetons de couleur, polices, brosses en cache, mode sombre de Windows.
// Maquette : docs/redesign-mystical-blue.md. Aucune couleur en dur ailleurs : tout passe par ici.
//
// Les surfaces sont données OPAQUES (déjà composées sur le fond de la fenêtre) pour le dessin GDI.
// Le flou Acrylic, s'il est actif, se superpose (voir Theme_ApplyWindow).

#include "win.h"

struct ThemeColors {
    // Surfaces
    COLORREF titlebar;      // barre de titre / onglets inactifs
    COLORREF window;        // fond de la fenêtre, onglet actif, barre de navigation
    COLORREF toolbar;       // barre de commandes
    COLORREF nav;           // volet de navigation
    COLORREF view;          // liste des fichiers
    COLORREF pane;          // volet d'aperçu
    COLORREF field;         // champs de saisie, barre d'adresse
    COLORREF code;          // aperçu de code, terminal
    COLORREF popup;         // menus, palette
    COLORREF tooltip;       // info-bulles
    COLORREF statusbar;     // barre d'état
    // Lignes
    COLORREF hover;         // survol d'une ligne (blanc 4 % sur view)
    COLORREF hoverStrong;   // survol d'un bouton (blanc 6–8 %)
    COLORREF selFill;       // sélection + focus (accent 26 % sur view)
    COLORREF selEdge;       // contour de la sélection (accent 45 %)
    COLORREF selFillInactive;  // sélection sans focus (accent 14 %)
    COLORREF navSel;        // sélection du volet de navigation (accent 18 %)
    // Bordures
    COLORREF border;        // blanc ~8 % composé
    COLORREF borderStrong;  // blanc ~14 %
    COLORREF outline;       // contour extérieur noir des popups
    // Accent
    COLORREF accent;        // #3E6FD9 : boutons principaux, focus
    COLORREF accentHi;      // #6A97FF : liserés, texte d'accent
    COLORREF accentText;    // #9AB8FF : texte sur fond accent léger
    COLORREF selection;     // #474F71 : sélection de texte (Edit)
    // Texte
    COLORREF textHi;        // #FCFCFC
    COLORREF text;          // #DCDCDC
    COLORREF textMid;       // #A1A4B3 : valeurs secondaires (tailles)
    COLORREF textDim;       // #888A9A : libellés, colonnes
    COLORREF textFaint;     // #6F718B : raccourcis, commentaires
    COLORREF textDisabled;  // #4B4E5C
    // Sémantique
    COLORREF danger;        // #DA4453
    COLORREF ok;            // #27AE60
    COLORREF warn;          // #E6A15A
    COLORREF visited;       // #9AA0D0 : en-têtes .h, chemins
    // Coloration syntaxique
    COLORREF synComment, synKeyword, synString, synPreproc, synType, synNumber;
    // Boutons de la barre de titre
    COLORREF capMin, capMax, capClose, capCloseHover;
    // Menus et info-bulles (bloc D4)
    COLORREF popupBorder;    // bordure intérieure des menus (blanc ~10 % sur popup)
    COLORREF popupSep;       // séparateur de menu (blanc ~7 % sur popup)
    COLORREF popupHot;       // ligne active d'un menu (accent ~24 % sur popup)
    COLORREF tooltipBorder;  // bordure des info-bulles (blanc ~10 % sur tooltip)
    // Dialogues et contrôles (bloc D5)
    COLORREF btnFill;       // bouton secondaire : blanc 4 % sur window
    COLORREF btnFillHover;  // bouton secondaire survolé : blanc 8 %
    COLORREF btnEdge;       // bordure du bouton secondaire : blanc 12 %
    COLORREF accentHover;   // bouton principal survolé
    COLORREF accentPressed; // bouton principal appuyé
    COLORREF dangerHover;   // bouton danger survolé
    COLORREF focusRing;     // halo de focus clavier
    COLORREF infoBg;        // pastille d'icône info : accent 12 % sur window
    COLORREF dangerBg;      // pastille d'icône danger : danger 14 %
    COLORREF warnBg;        // pastille d'icône avertissement : warn 14 %
    // Jauges d'espace des lecteurs (liste Ce PC, volet de navigation)
    COLORREF meterTrack;    // fond de la jauge (blanc ~8 % sur view)
    COLORREF meterFill;     // #6084D2 : occupation (danger au-delà de 90 %)
};

const ThemeColors& Theme();

// Mélange : alpha = part de `fg` (0..255).
COLORREF Theme_Blend(COLORREF fg, COLORREF bg, int alpha);

// Rayons et tailles, en pixels à 96 ppp (multiplier par l'échelle).
namespace ThemeMetrics {
constexpr int kRadiusWindow = 10;
constexpr int kRadiusMenu = 8;
constexpr int kRadiusTile = 7;
constexpr int kRadiusField = 6;
constexpr int kRadiusRow = 5;
constexpr int kRowHeight = 28;
constexpr int kRowHeightCompact = 22;
constexpr int kTitleBarHeight = 40;
constexpr int kNavBarHeight = 46;
constexpr int kCmdBarHeight = 40;
constexpr int kStatusHeight = 30;
constexpr int kMenuItemHeight = 30;
}  // namespace ThemeMetrics

enum class ThemeFont {
    Ui,        // 12 px : liste, menus, boutons
    UiBold,    // 12 px demi-gras : segment courant, titres de carte
    Small,     // 11 px : colonnes, barre d'état, propriétés
    Caps,      // 10,5 px : titres de section (texte à mettre en majuscules par l'appelant)
    Title,     // 14 px medium : titre de dialogue
    Large,     // 15 px : saisie de la palette
    Code,      // 11 px : aperçu de code, terminal
};

// Police en cache pour ce ppp (ne pas détruire). Famille : JetBrains Mono si installée,
// sinon Cascadia Mono, sinon Consolas.
HFONT Theme_Font(ThemeFont f, UINT dpi);
const wchar_t* Theme_FontFace();

// Brosse / stylo en cache (ne pas détruire).
HBRUSH Theme_Brush(COLORREF c);
HPEN Theme_Pen(COLORREF c, int width = 1);

// Contraste élevé actif : utiliser les couleurs système, pas les nôtres.
bool Theme_HighContrast();

// Une fois, avant toute fenêtre : mode sombre de l'application (menus du Shell, barres de défilement).
void Theme_InitProcess();

// Sur chaque fenêtre de premier niveau : barre de titre sombre, coins arrondis, bordure.
// acrylic : fond flou Acrylic de DWM (Windows 11), sans effet ailleurs.
void Theme_ApplyWindow(HWND hwnd, bool acrylic = false);

// Contrôles communs : thème sombre (barres de défilement, en-têtes, cases).
enum class ThemeCtl { Explorer, Edit, ComboBox, Button };
void Theme_ApplyControl(HWND ctl, ThemeCtl kind = ThemeCtl::Explorer);

// Couleurs de base d'une ListView / d'un TreeView (fond, texte) selon le thème.
// coverLines : la liste (vue Détails) trace un trait vertical entre les colonnes ; il est recouvert
// au dessin (sous-classement). false pour une liste qui s'en charge elle-même (liste principale).
void Theme_ApplyListView(HWND lv, COLORREF bk, bool coverLines = true);
void Theme_ApplyTreeView(HWND tv, COLORREF bk);

// ── Dessin anticrénelé (GDI+) ──
// Rectangle arrondi plein, avec bordure facultative (CLR_INVALID = sans).
void Theme_FillRound(HDC dc, const RECT& r, int radiusPx, COLORREF fill, COLORREF border = CLR_INVALID);
// Contour seul.
void Theme_FrameRound(HDC dc, const RECT& r, int radiusPx, COLORREF border, int widthPx = 1);
// Rectangle plein simple (GDI, rapide).
void Theme_Fill(HDC dc, const RECT& r, COLORREF c);
// Texte sur une ligne, couleur donnée, fond transparent. flags : DT_*.
void Theme_Text(HDC dc, const wchar_t* s, int len, RECT r, COLORREF c, HFONT f, UINT flags);

// ── Zoom des icônes au survol ──
namespace ThemeMetrics {
constexpr float kHoverZoom = 0.12f;  // agrandissement d'une icône survolée (16 px → ~18 px)
constexpr int kHoverMs = 140;        // durée de l'entrée comme de la sortie
}  // namespace ThemeMetrics

// Progression (0 → 1) de l'animation de survol de l'élément `key` de `hwnd` : 0 au repos, 1 survolé,
// entre les deux pendant une entrée ou une sortie (départ vif, arrivée douce). À appeler pendant le
// dessin de l'élément, avec son état de survol actuel ; tant que l'animation court, un minuteur du
// thread invalide `rc` (coordonnées client de hwnd) environ 60 fois par seconde, puis s'arrête.
// Thread de l'interface seulement (0 ailleurs). Toujours 0 en contraste élevé ou si Windows coupe
// les animations (SPI_GETCLIENTAREAANIMATION). Coût hors animation : un parcours de quelques éléments.
float Theme_HoverAnim(HWND hwnd, UINT_PTR key, bool hot, const RECT& rc);
// Échelle d'une icône pour la progression p : 1 → 1 + zoom.
inline float Theme_HoverScale(float p, float zoom = ThemeMetrics::kHoverZoom) { return 1.f + zoom * p; }
