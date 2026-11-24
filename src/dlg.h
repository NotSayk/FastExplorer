#pragma once
// Cadre de dialogue commun et contrôles thémés « Mystical Blue » (docs/redesign-mystical-blue.md § 13-14).
//
// Deux niveaux :
//  1. Contrôles thémés (Dlg_Button, Dlg_Check, Dlg_Edit…), utilisables dans n'importe quelle fenêtre :
//     la procédure du parent appelle Dlg_ThemeMessage en tête (fonds, textes, dessin des boutons et
//     des cadres de champ). Les boutons et cases restent de vrais BUTTON (dessinés par NM_CUSTOMDRAW) :
//     clavier, BM_GETCHECK, groupes de radios et accessibilité inchangés.
//  2. Dlg : fenêtre de dialogue modale thémée (barre de titre native assombrie, fond `window`, pied
//     de 54 px séparé par un filet, boutons alignés à droite), Échap = annuler, Entrée = défaut,
//     Tab entre contrôles (IsDialogMessage), changement de ppp à chaud.
//  + Dlg_Ask : remplaçant de TaskDialog / MessageBox.
//
// Utilisable depuis un thread autre que celui de l'interface (le dialogue a sa propre boucle).

#include "win.h"

#include "glyphs.h"
#include "theme.h"

#include <functional>
#include <string>
#include <vector>

// ───────────────────────────── Contrôles ─────────────────────────────

enum class DlgBtn {
    Primary,    // fond accent, texte blanc
    Secondary,  // fond blanc 4 %, bordure blanc 12 %
    Danger,     // fond danger
    Link,       // lien de commande (TaskDialog) : « titre\nnote », pleine largeur, sur deux lignes
};

// Hauteur 30, rayon 5, police Ui. shield : bouclier d'élévation devant le texte.
HWND Dlg_Button(HWND parent, int id, const std::wstring& text, DlgBtn style = DlgBtn::Secondary, bool shield = false);
void Dlg_SetButtonStyle(HWND button, DlgBtn style);
// Largeur naturelle d'un bouton (texte + marges), en pixels.
int Dlg_ButtonWidth(HWND button);
// Case à cocher / bouton radio (carré 13 px rayon 3). group : premier radio d'un groupe.
HWND Dlg_Check(HWND parent, int id, const std::wstring& text, bool checked = false);
HWND Dlg_Radio(HWND parent, int id, const std::wstring& text, bool checked = false, bool group = false);
// Libellé (STATIC, SS_NOPREFIX ajouté). Couleur par défaut : textDim.
HWND Dlg_Label(HWND parent, int id, const std::wstring& text, COLORREF color, ThemeFont font = ThemeFont::Ui,
               DWORD style = SS_LEFT);
// Champ texte : fond `field`, bordure `border` (accent au focus), texte `textHi`, invite `cue`.
// style : styles ES_* en plus (ES_MULTILINE | ES_READONLY… pour une zone de texte).
HWND Dlg_Edit(HWND parent, int id, const std::wstring& text, const std::wstring& cue = {}, DWORD style = ES_AUTOHSCROLL,
              ThemeFont font = ThemeFont::Ui);
// Liste déroulante (CBS_DROPDOWNLIST) sombre.
HWND Dlg_Combo(HWND parent, int id);
// ListView de dialogue (Theme_ApplyListView, fond `view`) dans un cadre `border`.
HWND Dlg_List(HWND parent, int id, DWORD style, DWORD exStyle);
// Barre de progression de 4 px : accentHi, `warn` en pause. fraction < 0 : piste seule.
HWND Dlg_Progress(HWND parent, int id);
void Dlg_SetProgress(HWND bar, double fraction, bool paused = false);

// Couleur du texte d'un libellé / d'une case.
void Dlg_SetColor(HWND ctl, COLORREF color);
// Fond sur lequel le contrôle est posé (par défaut `window`).
void Dlg_SetBackground(HWND ctl, COLORREF bg);
// Bordure forcée d'un champ ou d'une liste (CLR_INVALID : normale, accent au focus).
void Dlg_SetFieldEdge(HWND ctl, COLORREF edge);

// Place un contrôle (pixels, coordonnées du parent). Pour un champ ou une liste, r est le cadre
// extérieur dessiné par le parent ; le contrôle est inséré dedans. Une liste déroulante est centrée.
void Dlg_Place(HWND ctl, int x, int y, int w, int h);
// Renvoie la police du thème à chaque contrôle thémé de `parent` (après un changement de ppp).
void Dlg_RefreshFonts(HWND parent);

// À appeler en tête de la procédure du parent : true = message traité, `result` à renvoyer.
// Gère WM_CTLCOLOR*, NM_CUSTOMDRAW des boutons / cases. Ne peint pas le fond (voir Dlg_PaintFrames).
bool Dlg_ThemeMessage(HWND parent, UINT msg, WPARAM wp, LPARAM lp, LRESULT& result);
// Dessine les cadres des champs et des listes de `parent` (dans son WM_PAINT, après le fond).
void Dlg_PaintFrames(HWND parent, HDC dc);

// ── Dessin (pour les fenêtres qui se peignent elles-mêmes) ──
void Dlg_PaintBar(HDC dc, const RECT& r, double fraction, bool paused, COLORREF track);
void Dlg_PaintCheckBox(HDC dc, const RECT& box, bool checked, bool radio, bool enabled, bool hot);
// Contour en pointillés (rectangle arrondi).
void Dlg_FrameDashed(HDC dc, const RECT& r, int radiusPx, COLORREF color);
// Pastille d'icône carrée (rayon 8) : fond `bg`, glyphe `fg` au centre.
void Dlg_PaintBadge(HDC dc, const RECT& r, Glyph g, COLORREF bg, COLORREF fg);

// ───────────────────────────── Cadre de dialogue ─────────────────────────────

class Dlg {
public:
    // Toutes facultatives. Les positions sont en pixels (utiliser S()).
    std::function<void(Dlg&)> onInit;                           // créer les contrôles (fenêtre encore cachée)
    std::function<void(Dlg&, const RECT& body)> onLayout;       // placer les contrôles dans Body()
    std::function<bool(Dlg&, int id, int code, HWND ctl)> onCommand;  // true : traité
    std::function<bool(Dlg&, NMHDR*, LRESULT&)> onNotify;       // true : traité
    std::function<bool(Dlg&, UINT, WPARAM, LPARAM, LRESULT&)> onMessage;  // tout autre message
    std::function<void(Dlg&, HDC, const RECT& client)> onPaint;  // dessin en plus du fond et des cadres

    int cancelId = IDCANCEL;  // renvoyé par Échap et la croix
    HWND initialFocus = nullptr;  // focus à l'ouverture (sinon le bouton par défaut) ; un champ est tout sélectionné
    bool resizable = false;
    int minWidth96 = 0, minHeight96 = 0;

    // Modal : fenêtre centrée sur `owner` (désactivé pendant ce temps). Renvoie le code de End,
    // ou 0 si la fenêtre n'a pas pu être créée. Taille du client à 96 ppp (hors barre de titre).
    int Run(HWND owner, const std::wstring& title, int clientWidth96, int clientHeight96);
    void End(int code);

    HWND Hwnd() const { return hwnd_; }
    UINT Dpi() const { return dpi_; }
    int S(int v96) const { return MulDiv(v96, (int)dpi_, 96); }
    HFONT Font(ThemeFont f) const { return Theme_Font(f, dpi_); }

    // Pied : boutons alignés à droite dans l'ordre d'ajout. isDefault : bouton d'Entrée et focus initial.
    HWND FooterButton(int id, const std::wstring& text, DlgBtn style = DlgBtn::Secondary, bool isDefault = false,
                      bool shield = false);
    // Texte de résumé à gauche du pied (textDim, points de suspension).
    HWND FooterText(int id);
    void SetDefault(int id) { defId_ = id; }
    void NoFooter() { footer_ = false; }
    // Zone des contrôles (client moins le pied, marges de 16 px) ; zone libre à gauche des boutons du pied.
    RECT Body() const;
    RECT FooterLeft() const;
    int FooterHeight() const { return footer_ ? S(54) : 0; }
    // Redimensionne le client (pixels) en gardant le centre.
    void SetClientSize(int w, int h);

    Dlg() = default;
    Dlg(const Dlg&) = delete;
    Dlg& operator=(const Dlg&) = delete;

private:
    static LRESULT CALLBACK Proc(HWND, UINT, WPARAM, LPARAM);
    LRESULT Handle(UINT, WPARAM, LPARAM);
    void LayoutAll();

    HWND hwnd_ = nullptr, owner_ = nullptr, footerText_ = nullptr;
    UINT dpi_ = 96;
    int defId_ = 0, code_ = 0, footerRight_ = 0;
    bool done_ = false, footer_ = true;
    std::vector<HWND> footerBtns_;
};

// ───────────────────────────── Question (TaskDialog / MessageBox) ─────────────────────────────

enum class DlgIcon { None, Info, Warning, Danger };

struct DlgAskButton {
    int id = IDOK;
    std::wstring label;  // DlgBtn::Link : « titre\nnote » (note facultative)
    DlgBtn style = DlgBtn::Secondary;
    bool shield = false;  // élévation administrateur
};

struct DlgAskOption {
    int id = 0;
    std::wstring label;
    bool checked = false;  // cases : entrée et sortie
};

struct DlgAsk {
    std::wstring title;        // titre de la fenêtre
    std::wstring instruction;  // instruction principale (Title, textHi)
    std::wstring text;         // texte (textMid), \n respectés
    DlgIcon icon = DlgIcon::Info;
    std::vector<DlgAskButton> buttons;  // liens de commande dans le corps, les autres dans le pied
    int defaultId = 0;                  // 0 : le premier bouton
    int cancelId = IDCANCEL;            // renvoyé par Échap et la croix
    std::vector<DlgAskOption> radios;   // boutons radio (un seul groupe)
    int radio = 0;                      // radio choisi : entrée (0 : le premier) et sortie
    std::vector<DlgAskOption> checks;   // cases (« ne plus demander »…) : checked en sortie
    int width96 = 460;
};

// Modal. Renvoie l'id du bouton pressé (ou cancelId), 0 si la fenêtre n'a pas pu être créée.
// spec.radio et spec.checks[i].checked reçoivent les choix.
int Dlg_Ask(HWND owner, DlgAsk& spec);
