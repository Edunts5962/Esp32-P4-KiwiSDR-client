// notes_version.h - notes de version, la plus recente en tete.
// Affichees sur la carte (Reglages > toucher la version) et dans la page web (/api/notes).
// Pour une nouvelle version : changer KIWI_VERSION (reglages.h) et ajouter une entree EN TETE de ce tableau.
// Textes : seulement des caracteres presents dans les polices de l'ecran (pas de guillemets « », pas de puces).
#pragma once

struct NoteVersion {
    const char *version;
    const char *date;
    const char *lignes;          // une ligne par point, separees par '\n'
};

static const NoteVersion NOTES_VERSION[] = {
    { "v0.18.1-P4r18", "18/12/2026",
      "Première version publique (bêta de test) pour la carte GUITION JC4880P443C_I_W (ESP32-P4).\n"
      "Écran 800 x 480 tactile, deux coeurs, PSRAM et accélérateur 2D (PPA) utilisés.\n"
      "KiwiSDR (ondes courtes), OpenWebRX (VHF/UHF), FM-DX Webserver et webradios.\n"
      "Spectre et waterfall réglables au doigt, accord à l'oreille, Smart RX et IQ Expert.\n"
      "Décodeurs CW, RTTY, FAX et FT8, carte du monde, Quoi écouter, stations AM sûres.\n"
      "Recherche de récepteurs avec clavier à l'écran, copies d'écran JPEG, page web complète.\n"
      "Version bêta : des bugs peuvent subsister." },
};
static const int NB_NOTES_VERSION = sizeof(NOTES_VERSION) / sizeof(NOTES_VERSION[0]);
