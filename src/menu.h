#pragma once
// Menus popup maison et info-bulles thémées (style « Mystical Blue », docs/redesign-mystical-blue.md § 7-8).

#include "win.h"

// Remplaçant direct de TrackPopupMenuEx : lit `menu` (texte avec « \t » pour le raccourci, coches,
// puces radio, grisés, séparateurs, sous-menus, élément par défaut en gras ; bitmaps ignorés) et
// l'affiche dans une fenêtre à nous, avec la même sémantique :
//   TPM_RETURNCMD → renvoie l'identifiant choisi (0 si annulé) ; sinon WM_COMMAND posté à `owner`
//   et la fonction renvoie TRUE.
//   TPM_RIGHTBUTTON, TPM_LEFT/CENTER/RIGHTALIGN, TPM_TOP/VCENTER/BOTTOMALIGN, TPM_VERTICAL /
//   TPM_HORIZONTAL avec le rectangle d'exclusion `excl`, TPM_NONOTIFY (sinon WM_ENTERMENULOOP,
//   WM_INITMENU, WM_INITMENUPOPUP, WM_MENUSELECT, WM_UNINITMENUPOPUP, WM_EXITMENULOOP sont envoyés).
// Repli sur le menu natif : contraste élevé, lecteur d'écran actif, éléments MFT_OWNERDRAW.
// Sinon le menu s'expose en MSAA / UI Automation (MENUPOPUP de MENUITEM : nom, raccourci, coche,
// grisé, sous-menu, focus sur la ligne active) pour les autres clients : Accès vocal, loupe,
// lecteurs d'écran qui ne s'annoncent pas, outils d'automatisation.
// Un appel pendant qu'un de nos menus est ouvert renvoie 0.
UINT Menu_Track(HMENU menu, UINT flags, int x, int y, HWND owner, const TPMPARAMS* excl = nullptr);

// Vrai pendant qu'un de nos menus est affiché.
bool Menu_Active();

// Donne le style du thème à une info-bulle (tooltips_class32) : fond `tooltip`, bordure blanc 10 %,
// coins arrondis, police Small, raccourci (après une tabulation ou entre parenthèses) atténué.
// Sans effet si `tooltip` est nul ou en contraste élevé. Peut être appelée plusieurs fois.
void Tip_Apply(HWND tooltip);
