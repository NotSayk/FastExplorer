# Redesign « Mystical Blue » : todo list complète

Référence visuelle : thème KDE *Mystical Blue* (juxtopposed), palette `JuxTheme.colors`.
Maquette : https://claude.ai/artifact/Qqad2ptKWgLDCUpYmaeSYQ (6 écrans).

**Contrainte n° 1 inchangée : la vitesse.** Tout le dessin se fait en GDI/GDI+ ou Direct2D sur le
thread de l'interface, sans E/S, avec des brosses et polices créées une fois et mises en cache.
Chaque étape se mesure (démarrage, défilement de 20 000 lignes) ; une étape qui ralentit est revue.

---

## 0. Fondations (à faire en premier, tout le reste en dépend)

- [ ] **`theme.h/.cpp`** : tous les jetons au même endroit (couleurs, rayons, espacements, alphas),
      brosses / stylos / polices en cache, recréés au changement de DPI. Plus aucun `RGB()` en dur dans
      le code (aujourd'hui : `ui.cpp` 1499, 1513, 1549-1551).
- [ ] **Police JetBrains Mono embarquée** dans les ressources (licence OFL) via `AddFontMemResourceEx` ;
      repli Cascadia Mono → Consolas. Remplacer les `Segoe UI` codés en dur (`ui.cpp` 6352,
      `columns.cpp` 316, `sessions.cpp` 272) et `lfMessageFont` (`ui.cpp` 6575).
      Option : police proportionnelle pour les noms de fichiers (densité).
- [ ] **Mode sombre de l'application** : `SetPreferredAppMode(AllowDark/ForceDark)` (uxtheme, ordinal 135)
      + `AllowDarkModeForWindow` + `SetWindowTheme(…, L"DarkMode_Explorer")` sur ListView, TreeView,
      barres de défilement, en-têtes, `DarkMode_CFD` sur les Edit. Gratuit et couvre les menus du Shell.
- [ ] **DWM** : `DWMWA_USE_IMMERSIVE_DARK_MODE`, `DWMWA_SYSTEMBACKDROP_TYPE = DWMSBT_TRANSIENTWINDOW`
      (Acrylic = le flou du thème), `DWMWA_WINDOW_CORNER_PREFERENCE = ROUND`, `DWMWA_BORDER_COLOR` noir.
      Repli opaque si la transparence Windows est désactivée ou en Windows 10.
- [ ] **Stratégie de translucidité** : le fond Acrylic ne traverse que les zones peintes en alpha.
      Décider : fenêtre `WS_EX_NOREDIRECTIONBITMAP`/DComp, ou `DwmExtendFrameIntoClientArea(-1)` + peinture
      en BGRA premultiplié (Direct2D) des zones translucides. Prototyper et mesurer avant de généraliser.
- [ ] **Jeu d'icônes monochromes** (style *Yet Another Monochrome Icon Set*) : ~40 icônes trait 1,6 px
      (dossier, fichier, code, image, lecteur, réseau, corbeille, nav, commandes…) en SVG → police
      d'icônes ou bitmaps pré-rendus par DPI. Décider si on garde les icônes du Shell pour les fichiers
      (recommandé : Shell pour les types inconnus, nos icônes pour dossiers et types courants).
- [ ] **Contraste élevé** : si `SPI_GETHIGHCONTRAST`, revenir aux couleurs système.
- [ ] **Réglage « Thème »** : Mystical Blue / Système (au moins pour déboguer et comparer).

## 1. Fenêtre et barre de titre (écran 01)

- [ ] Barre de titre personnalisée (`WM_NCCALCSIZE`, `WM_NCHITTEST` : déplacement, double-clic,
      Snap Layouts sur « agrandir » via `HTMAXBUTTON`).
- [ ] Onglets **dans** la barre de titre (aujourd'hui sous elle) : remplacer `WC_TABCONTROL` par une
      barre dessinée : onglet actif = surface fenêtre + liseré d'accent 2 px en haut, inactifs en texte
      atténué, séparateurs fins, bouton ×, bouton +, débordement.
- [ ] Glisser-déposer d'onglets : rendu de l'onglet en cours de déplacement.
- [ ] Boutons réduire / agrandir / fermer : trois barrettes plates (#3A3F4E, #4A5370, #3E6FD9),
      survol de fermer en #DA4453.
- [ ] Icône de l'application (exe, barre des tâches) dans le style : dossier + éclair, cobalt.
- [ ] Menu système (`ID_SYS_INDEX` « Recherche instantanée… ») : vérifier son rendu sombre.

## 2. Barre de navigation

- [ ] Remplacer les `BUTTON` texte « ← → ↑ ↻ » (`ui.cpp` 6708-6711) par des boutons icône dessinés
      (28 px, rayon 5, survol blanc 6 %, désactivé #4B4E5C).
- [ ] Historique au clic droit sur Précédent / Suivant : menu thémé (voir § 7).
- [ ] **Fil d'Ariane** (`crumbs.cpp`, fenêtre `FastExplorerCrumbs`, `WS_EX_CLIENTEDGE` à retirer) :
      champ sombre rayon 6, icône du lecteur, segments avec survol, chevrons fins, segment courant en
      gras, « « » de débordement, surbrillance de segment pendant un glisser-déposer, rappel « F4 ».
- [ ] Mode saisie de la barre d'adresse (`g_addr`, `WS_EX_CLIENTEDGE`) : champ sombre, bordure accent +
      halo de focus 3 px.
- [ ] Liste d'autocomplétion `SHAutoComplete` : la rendre sombre (thème) ou la remplacer par notre liste.
- [ ] Liste F4 des chemins récents : notre menu thémé.
- [ ] **Zone de recherche** (`g_searchBox`) : icône loupe, texte d'invite, pastille « Ctrl F »,
      bouton × pour effacer, état « recherche en cours » (fine barre d'accent animée).

## 3. Barre de commandes (`ToolbarWindow32`, `ui.cpp` 5824)

- [ ] Passer en custom draw (`NM_CUSTOMDRAW`) ou en barre maison : icône + texte, survol, appuyé,
      grisé, flèche ▾ fine pour les menus.
- [ ] « Nouveau » en bouton principal (fond accent).
- [ ] Icônes : couper, copier, coller, renommer, supprimer, trier, afficher, « ··· ».
- [ ] Pastille Git (`CMD_GIT`) : branche + nombre de fichiers modifiés, bordure accent.
- [ ] Bascules à droite : volet d'aperçu, double panneau, terminal (état actif = fond accent 10 %).
- [ ] Info-bulles de la barre (`TBSTYLE_TOOLTIPS`) : thémées (§ 8).

## 4. Volet de navigation (`navpane.cpp`, `WC_TREEVIEW`)

- [ ] Fond translucide plus sombre que la liste, sans bordure 3D.
- [ ] Custom draw du TreeView : lignes 28 px, rayon 5, icônes monochromes, survol, sélection =
      fond accent 18 % + barre d'accent 2 px à gauche, flèches de dépliage fines.
- [ ] Titres de section en petites capitales (« RACCOURCIS », « CE PC », « AUTRES »).
- [ ] Lecteurs : barre d'espace 4 px sous le nom (accent, rouge au-delà de 90 %) + « x Go libres sur y ».
- [ ] Cibles de dépôt pendant un glisser-déposer.
- [ ] Menu contextuel des épingles (`navpane.cpp` 539) : thémé.
- [ ] Barre de défilement sombre fine.

## 5. Liste des fichiers (`WC_LISTVIEW` virtuelle)

- [ ] **Vue Détails** : fond, lignes 28 px (compact : 22 px), survol, sélection (fond accent 26 % +
      contour 1 px accent 45 %), sélection sans focus, éléments coupés atténués, rectangle de focus
      supprimé (le contour suffit).
- [ ] **En-tête de colonnes** (`SysHeader32`) : custom draw, texte atténué 11 px, colonne triée en
      accent avec flèche, bouton ▾ de filtre (`HDF_SPLITBUTTON`), séparateurs de redimensionnement discrets,
      repère « ✓ » de colonne filtrée.
- [ ] **En-têtes de groupe** (`DrawGroupHeader`, `ui.cpp` 1468) : libellé accent + compteur + filet
      accent 18 %, état replié.
- [ ] **Ce PC** (`ui.cpp` 1513-1551) : barres d'espace des lecteurs aux couleurs du thème.
- [ ] Couleurs de texte par état : dossiers, fichiers, éléments masqués (atténués), système, chiffrés /
      compressés (couleur dédiée ou icône), indicateur Git « M / ?? / D » (orange / vert / rouge).
- [ ] Colonne « Disponibilité » (cloud) : icônes monochromes.
- [ ] **Vues Icônes** (petites, grandes, très grandes), **Liste**, **Mosaïques**, **Contenu** :
      tuile rayon 7, sélection identique, vignettes avec bordure fine 1 px et coins arrondis.
- [ ] **Accueil** : sections Accès rapide (cartes) et Récents (liste) dans le style.
- [ ] **Galerie** : en-têtes de mois, mosaïque de vignettes.
- [ ] Renommage en place (Edit de `LVN_BEGINLABELEDIT`) : champ sombre, bordure accent.
- [ ] Rectangle de sélection à la souris (marquee) : fond accent 15 %, bordure accent.
- [ ] Image de glisser (drag image) et indicateur de dépôt sur un dossier.
- [ ] États vides : dossier vide, aucun résultat de recherche, erreur d'accès (`ErrorText`, `ui.cpp`
      2418), réseau injoignable : texte centré + icône, plus de texte brut gris.
- [ ] Barre de défilement sombre ; défilement fluide inchangé.
- [ ] Filtre instantané actif : bandeau ou pastille « filtre : xxx ×».

## 6. Volets d'aperçu et de détails (`panes.cpp`)

- [ ] Fond, en-tête du fichier (pastille icône 40 px + nom + « type · taille · lignes »).
- [ ] Aperçu de code (`MSFTEDIT_CLASS`) : fond #101116, numéros de ligne, coloration `syntax.cpp`
      recalée sur la palette (commentaires #6F718B, mots-clés #6A97FF, chaînes #8FCB9F, préprocesseur
      #C792EA, types #9AA0D0), police JetBrains Mono.
- [ ] Aperçu texte (`g_text`, Edit) : mêmes couleurs.
- [ ] Liste des propriétés (`g_props`, ListView) : grille clé / valeur, clés atténuées.
- [ ] Hôte d'aperçu du Shell (`FastExplorerPreviewHost`) : fond sombre autour, bordure arrondie ;
      certains gestionnaires (PDF, Office) restent clairs : prévoir un cadre qui l'assume.
- [ ] Éditeur de propriété en place (`g_editor`, `panes.cpp` 697) : champ sombre.
- [ ] Séparateur redimensionnable entre liste et volet : 1 px, survol accent.

## 7. Menus (tous les `CreatePopupMenu` / `TrackPopupMenu`)

Choisir : menus propriétaires (`MF_OWNERDRAW`, fond via `MENUINFO`, coins via sous-classement) ou
fenêtre popup maison. Recommandé : **popup maison** (flou Acrylic, rayon 8, contour noir 1 px, ligne
30 px, raccourcis alignés à droite, coches / puces accent, en-têtes de section, sous-menus).

- [ ] Menu de colonnes (`ui.cpp` 1837).
- [ ] Trier ▾ (`ui.cpp` 2642), Afficher ▾ (`ui.cpp` 2788), « ··· », Nouveau ▾.
- [ ] Menu d'onglet (`ShowTabMenu`, `ui.cpp` 4704).
- [ ] Menus `ui.cpp` 4805, 4889, 4933, 5206 (+ sous-menu 5196).
- [ ] Menus des chevrons du fil d'Ariane (`crumbs.cpp` 228, 236, 285) dont « (aucun sous-dossier) ».
- [ ] Menu Git (branches).
- [ ] Historique Précédent / Suivant.
- [ ] Filtres de colonne (cases à cocher + compteurs + « Effacer le filtre »).
- [ ] **Menu contextuel du Shell** (`shellmenu.cpp`) : c'est le menu de Windows, non repeignable ;
      il devient sombre via `SetPreferredAppMode`. Nos entrées ajoutées (`shellmenu.cpp` 480, 517, 547)
      suivent le même rendu.

## 8. Info-bulles

- [ ] Toutes les info-bulles (`tooltips_class32` de la barre de commandes, des onglets, des en-têtes,
      de la liste) : fond #252630, bordure blanc 10 %, rayon 5, raccourci en atténué, délai identique.

## 9. Barre d'état (`msctls_statusbar32`, `ui.cpp` 6780)

- [ ] Remplacer par une barre dessinée : nombre d'éléments, sélection (texte clair), temps de lecture
      et de tri (très atténué), boutons Détails / Icônes, curseur de zoom (comme Dolphin).
- [ ] Supprimer la poignée de redimensionnement (`SBARS_SIZEGRIP`).
- [ ] Messages d'erreur / d'information : couleur sémantique + effacement automatique.

## 10. Double panneau

- [ ] En-têtes de panneau (`g_paneHdr`, STATIC) : panneau actif = fond accent 14 % + liseré 2 px,
      inactif atténué ; chemin + nombre d'éléments.
- [ ] Panneau inactif légèrement estompé.
- [ ] Séparateur central.

## 11. Terminal intégré (`term.cpp`)

- [ ] Fond #101116 translucide, sortie (`g.out`, Edit) en JetBrains Mono, couleurs ANSI de base
      mappées sur la palette.
- [ ] Invite (`g.prompt`, STATIC « PS> ») en accent, chemin en #9AA0D0.
- [ ] Champ de saisie (`g.input`) dans un cadre arrondi, curseur bloc accent.
- [ ] En-tête du volet : titre, shell, raccourci, boutons.

## 12. Palette de commandes et raccourcis (`palette.cpp`)

- [ ] **Palette** (`FastExplorerPalette`, `WS_BORDER`, EDIT + LISTBOX) : façon rofi : fenêtre Acrylic
      85 %, contour noir + bordure intérieure blanc 20 %, invite « > » accent, lignes 44 px avec icône,
      libellé, catégorie en italique atténuée, raccourci en pastille, correspondance surlignée en
      accent, sections « Commandes » / « Dossiers », pied d'aide.
- [ ] LISTBOX → liste propriétaire (`LBS_OWNERDRAWFIXED`) ou dessin maison.
- [ ] **Raccourcis clavier** (`FastExplorerKeys`) : dialogue thémé, ListView sombre, saisie de
      raccourci en pastille, conflits en rouge.

## 13. Dialogues

Base commune à créer : **cadre de dialogue maison** (barre de titre 38 px, bouton fermer en barrette,
pied avec boutons, champs, cases à cocher, boutons radio, listes), réutilisé partout.

- [ ] **File d'attente des copies** (`copyqueue.cpp`) : cartes par opération, barre de progression 4 px,
      débit, temps restant, état pause (orange), en attente (pointillés), état vide.
- [ ] **Renommage multiple** (`BatchProc`, `ui.cpp` 6208) : champs, options, aperçu avant → après,
      conflits en rouge, résumé.
- [ ] **Empreintes** (`hashes.cpp`) : valeurs en mono, bouton copier, comparaison (vert / rouge).
- [ ] **Choisir les colonnes** (`columns.cpp`) : champ de filtre, liste à cases, boutons.
- [ ] **Session : nom** (`sessions.cpp` AskProc) : petit dialogue de saisie.
- [ ] **TaskDialogs** à remplacer par notre dialogue (les TaskDialog ne se thèment pas en sombre) :
      - « Copier sans les propriétés ? » (`fileops.cpp` 475)
      - « Qui utilise ce fichier ? » (`ui.cpp` 6052)
      - « Raccourci » (`ui.cpp` 6107)
      - « Trouver n'importe quel fichier en un instant ? » (`ui.cpp` 6566)
- [ ] **MessageBox** à remplacer :
      - confirmation de suppression (`fileops.cpp` 929) : variante danger pour « définitivement »
      - changement d'extension au renommage (`ui.cpp` 3897)
      - « ntdll introuvable » (`main.cpp` 91) : peut rester natif (avant toute UI).
- [ ] Dialogues du Shell qu'on ne contrôle pas (Propriétés, conflits `IFileOperation`, « Ouvrir avec ») :
      ils suivent le mode sombre de Windows ; vérifier, ne rien forcer.

## 14. Contrôles communs (utilisés par tous les dialogues)

- [ ] Bouton : principal / secondaire / danger / désactivé / focus clavier (halo accent).
- [ ] Champ texte : fond #14151B, bordure blanc 8 %, focus accent + halo, texte d'invite.
- [ ] Case à cocher, bouton radio, interrupteur.
- [ ] Barre de progression.
- [ ] ListView / TreeView de dialogue (mêmes règles que § 4-5).
- [ ] Barre de défilement fine sombre (thème `DarkMode_Explorer` ou maison).
- [ ] Pastille de raccourci clavier (`kbd`).

## 15. Animations (sobres, désactivables, respectent `SPI_GETCLIENTAREAANIMATION`)

- [ ] Apparition des menus et de la palette (fondu 80 ms).
- [ ] Survol des lignes et boutons (sans animation : instantané, pour rester rapide).
- [x] Zoom des icônes au survol (+12 %, 140 ms, `Theme_HoverAnim`) : boutons de navigation et de
      commandes, onglets (icône, ×, +, liste), volet de navigation, liste de fichiers (icône du Shell
      redessinée agrandie à `CDDS_ITEMPOSTPAINT`, ~6 px au plus pour les grandes icônes). Coupé en
      contraste élevé ou sans animations Windows. **À vérifier sous Windows** (écrit sans compilateur).
- [ ] Barre d'activité fine pendant une lecture de dossier longue / une recherche.

## 16. Vérifications finales

- [ ] DPI 100 / 125 / 150 / 200 % et changement d'écran à chaud (règle existante : une seule recomposition).
- [ ] Windows 10 (pas d'Acrylic, pas de coins arrondis) : rendu opaque correct.
- [ ] Transparence Windows désactivée, mode économie d'énergie.
- [ ] Contraste élevé.
- [ ] Accessibilité : contraste ≥ 4,5:1 pour tout texte, navigation clavier, lecteurs d'écran (les
      contrôles maison exposent UIA / MSAA).
- [ ] Performance : temps de démarrage et défilement mesurés avant / après chaque bloc (`--bench`).
- [ ] Captures avant / après dans le README.

---

## Ordre proposé (blocs)

| Bloc | Contenu | Pourquoi d'abord |
|---|---|---|
| D1 | § 0 fondations (jetons, police, mode sombre, DWM, prototype Acrylic) | tout en dépend ; le mode sombre de Windows donne déjà 50 % du résultat |
| D2 | § 5 liste + § 4 volet de navigation + § 9 barre d'état | ce qu'on voit 95 % du temps |
| D3 | § 1 barre de titre et onglets + § 2 navigation + § 3 barre de commandes | le haut de la fenêtre |
| D4 | § 7 menus + § 8 info-bulles | un seul composant, réutilisé partout |
| D5 | § 14 contrôles + § 13 dialogues | base commune, puis chaque dialogue |
| D6 | § 12 palette + § 6 aperçu + § 10 double panneau + § 11 terminal | volets secondaires |
| D7 | § 0 icônes monochromes + § 15 animations + § 16 vérifications | finitions |
