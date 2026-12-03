#pragma once
// Accessibilité (MSAA, relayée vers UI Automation par Windows) des contrôles dessinés à la main :
// barre d'onglets, menus. Le contrôle est un conteneur d'éléments simples (enfants 1..n) ; il répond à
// WM_GETOBJECT (OBJID_CLIENT) par Acc_OnGetObject et décrit ses éléments par une AccSource.
//
// L'objet COM rendu ne garde que la fenêtre et une fonction de recherche : chaque appel redemande la
// source, donc rien ne pend si le contrôle disparaît (l'objet répond alors « déconnecté »).

#include "win.h"

#include <string>

struct AccElement {
    std::wstring name;
    std::wstring shortcut;  // raccourci clavier (accKeyboardShortcut)
    std::wstring action;    // action par défaut (« Activer »…), vide : aucune
    long role = 0;          // ROLE_SYSTEM_*
    long state = 0;         // STATE_SYSTEM_*
    RECT screen{};          // position à l'écran (vide : hors champ)
};

class AccSource {
public:
    virtual ~AccSource() = default;
    virtual long Role() const = 0;                    // rôle du conteneur
    virtual std::wstring Name() const { return {}; }  // vide : celui de la fenêtre
    virtual long Count() const = 0;
    virtual bool Element(long i, AccElement& out) const = 0;  // i de 0 à Count()-1
    virtual long Focused() const { return -1; }
    virtual long Selected() const { return -1; }
    // Action par défaut de l'élément i. Appelée depuis un appel COM : poster, ne pas agir sur place.
    virtual bool DoDefault(long) { return false; }
    // Sélection de l'élément i (accSelect, SelectionItem.Select d'UIA). Même règle que DoDefault.
    virtual bool Select(long) { return false; }
};

using AccLookup = AccSource* (*)(HWND);

// Réponse à WM_GETOBJECT ; 0 si lp n'est pas OBJID_CLIENT (traitement par défaut).
LRESULT Acc_OnGetObject(HWND wnd, WPARAM wp, LPARAM lp, AccLookup lookup);
// Événement sur l'élément i (0..n-1) ou, si i < 0, sur le conteneur.
void Acc_Notify(DWORD event, HWND wnd, long i = -1);
