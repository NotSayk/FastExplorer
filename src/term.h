#pragma once
#include "win.h"

#include <string>
#include <vector>

// Terminal intégré (Ctrl+ù) : un volet en bas de la fenêtre, relié à un PowerShell sans
// console visible (tuyaux). Il suit le dossier affiché (Set-Location quand il est libre).
// Une commande à la fois, sortie texte seulement : pas de programmes plein écran (vim, less…).

HWND Term_Create(HWND parent, int id);
void Term_SetFont(int heightPx);
// Affiche (démarre PowerShell dans dir au premier affichage) ou masque le volet.
void Term_Show(bool on, const std::wstring& dir);
bool Term_Shown();
// Dossier affiché par l'explorateur : le terminal y va s'il ne travaille pas (sinon après la commande).
void Term_SetDir(const std::wstring& dir);
void Term_Focus();
bool Term_Owns(HWND h);  // h est le volet ou l'un de ses contrôles
void Term_Shutdown();

// ── Séquences ANSI de la sortie ──
// SGR (ESC [ … m) : couleurs, gras, atténué, souligné, inversé. Les autres séquences (CSI, OSC,
// échappements courts) sont retirées du texte. Couleur : -1 = défaut, 0..255 = palette xterm
// (0–15 : Theme().ansi), kAnsiRgb | 0xRRGGBB = 24 bits.
constexpr int kAnsiRgb = 0x1000000;
struct AnsiStyle {
    int fg = -1, bg = -1;
    bool bold = false, dim = false, underline = false, inverse = false;
    bool operator==(const AnsiStyle&) const = default;
};
struct AnsiRun {
    std::wstring text;
    AnsiStyle style;
};
struct AnsiParser {
    AnsiStyle style;     // style courant
    std::wstring carry;  // séquence coupée en fin de morceau, complétée par le suivant
    // Texte de `in` découpé en suites de même style (sans les séquences).
    std::vector<AnsiRun> Feed(const std::wstring& in);
};

// Pour les tests : commande « Set-Location » d'un dossier ('' doublés), base64 d'un texte UTF-16.
std::wstring Term_CdCommand(const std::wstring& dir);
std::wstring Term_Base64(const std::wstring& utf16);
