# Crédits et licences des composants

Le code de ce projet est sous licence **MIT** (voir [LICENSE](LICENSE)), © 2026 Edunts5962.
Les composants suivants, repris de tiers, **gardent leur propre licence** :

| Composant | Où | Auteur | Licence |
|---|---|---|---|
| ft8_lib (décodeur FT8) | `kiwi_console/src/ft8/` | Kārlis Goba — https://github.com/kgoba/ft8_lib | MIT ([texte](licences/ft8_lib-MIT.txt)) |
| Décodeur HE-AAC Helix (webradios AAC) | `kiwi_console/src/helix_aac/` | RealNetworks, Inc. (projet Helix DNA) | RealNetworks Public Source License (RPSL), voir l'en-tête de chaque fichier |
| minimp3 (webradios et FM en MP3) | `kiwi_console/minimp3.h` | lieff — https://github.com/lieff/minimp3 | CC0 1.0 (domaine public) |
| Pilote d'écran ST7701 | `kiwi_console/src/lcd/` | Espressif Systems | Apache 2.0 ([texte](licences/Apache-2.0.txt)) |
| Police Inter (convertie en bitmaps) | `kiwi_console/polices*.cpp` | Rasmus Andersson | SIL Open Font License 1.1 ([texte](licences/Inter-OFL.txt)) |
| Carte du monde terre / mer | `kiwi_console/carte_monde.h` | global-land-mask (MIT), d'après les données GLOBE de la NOAA | MIT / domaine public |
| Aérodromes | `kiwi_console/aero_liste.h`, `carte_sd/kiwi/aero.txt` | OurAirports — https://ourairports.com | Domaine public |
| GPT_KiwiHostedGuard_R16 | `bibliotheque/` | écrite pour ce projet | MIT (licence du dépôt) |

Le dossier `licences/` contient les textes complets. Les fichiers Helix gardent leur en-tête de licence d'origine ;
ils ne sont pas compatibles avec la GPL, c'est pourquoi le projet est sous licence MIT.

## Services utilisés par la carte

La carte se connecte à des services publics, qu'il faut utiliser avec respect :

- **KiwiSDR** (projet de John Seamons) et les listes publiques des récepteurs (kiwisdr.com, rx.linkfanel.net) ;
- **OpenWebRX** et l'annuaire receiverbook.de (VHF / UHF) ;
- **FM-DX Webserver** et la liste servers.fmdx.org ;
- l'annuaire de webradios Radio Browser (radio-browser.info) ;
- les indices de propagation de la NOAA SWPC (flux solaire, Kp) ;
- la géolocalisation approximative par l'adresse IP (ip-api.com) et la recherche de villes (Open-Meteo), pour trier les récepteurs par distance.

Merci à tous les propriétaires de récepteurs qui les partagent librement.

## Remerciements

Ce projet reprend la version ESP32-S3 [Esp32-KiwiSDR-client](https://github.com/Edunts5962/Esp32-KiwiSDR-client).
Merci aux utilisateurs de la version S3 pour leurs retours et leurs essais.
