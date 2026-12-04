#pragma once
// Alimentation de l'ordinateur : veille, redémarrage, arrêt (bouton de la barre de titre).
// Aucune confirmation ici : c'est à l'appelant de la demander.

#include "win.h"

enum class PowerAction { Sleep, Restart, Shutdown };

// 0 : demandé à Windows (l'arrêt et le redémarrage se font ensuite, les applications sont
// prévenues par WM_QUERYENDSESSION comme depuis le menu Démarrer) ; sinon code d'erreur Win32.
DWORD Power_Do(PowerAction a, HWND owner);
