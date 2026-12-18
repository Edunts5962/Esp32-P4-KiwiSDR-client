# Journal des versions

## v0.18.1-P4r18 — 18/12/2026 — première version publique (bêta de test)

Portage complet du client KiwiSDR autonome de l'ESP32-S3 (v0.18.1) vers la carte GUITION JC4880P443C_I_W (ESP32-P4).

**Carte et affichage**
- Interface entièrement redessinée pour l'écran 800 x 480, dessinée à la résolution réelle.
- Rotation et envoi de l'image par l'accélérateur 2D (PPA), envoi seulement des zones modifiées.
- Les deux cœurs sont utilisés (son et réseau sur l'un, écran et décodeurs sur l'autre), mémoire de travail en PSRAM.
- Wi-Fi par le coprocesseur ESP32-C6 (ESP-Hosted), avec garde de mémoire DMA.

**Ergonomie**
- Menus latéraux (général à gauche, contextuel à droite), menu en tuiles.
- Barre de séparation spectre / waterfall réglable au doigt, 6 vues du spectre, contraste automatique.
- Accord à l'oreille (la ligne suit le doigt), volume au doigt sur le bord droit.
- Écran FM redessiné, favoris rapides SDR / FM / Web.
- Recherche de récepteurs avec clavier à l'écran, adresse tapée à la main.

**Réception**
- Son non compressé par défaut, rééchantillonnage de qualité, réserve audio réglable.
- Réception Direct / Smart RX / IQ Expert, DSP audio local, AM automatique.
- Stations AM sûres (liste vérifiée pour l'hiver 2026-27), Quoi écouter.
- FT8 plus rapide et plus sensible, recalage automatique du temps.

**Outils**
- Copies d'écran JPEG (bouton photo, page web, galerie et archive ZIP).
- Écran Mémoire (DMA) et moniteur de diagnostic.

## Avant : version ESP32-S3

L'historique de la version S3 est dans le dépôt [Esp32-KiwiSDR-client](https://github.com/Edunts5962/Esp32-KiwiSDR-client).
