#pragma once
// Icônes monochromes au trait (style « Yet Another Monochrome Icon Set ») dessinées en GDI+,
// à n'importe quelle taille et couleur. Grille de référence 24×24, trait 1,6.

#include "win.h"

enum class Glyph {
    None,
    // Navigation
    Back, Forward, Up, Refresh, ChevronRight, ChevronDown, ChevronLeft, Close, Plus, Search, More,
    // Fichiers et lieux
    Folder, FolderOpen, File, FileCode, FileHeader, FileText, Image, Home, Gallery, Desktop, Download,
    Documents, Music, Video, Bookmark, Drive, DriveUsb, Network, Trash, Linux, Phone, Cloud, Archive,
    // Commandes
    Cut, Copy, Paste, Rename, Delete, Sort, ViewGrid, ViewList, ViewDetails, Branch, PreviewPane,
    DualPane, Terminal, Check, Radio, Filter, Pin, Settings, Hash, Queue, Warning, Info, Lightning,
    Count_
};

// Dessine le glyphe centré dans r, carré de `sizePx` (0 = min(largeur, hauteur)).
// strokePx : épaisseur du trait (0 = 1,6 × échelle de sizePx/24).
void Glyph_Draw(HDC dc, Glyph g, const RECT& r, COLORREF color, int sizePx = 0, float strokePx = 0);
