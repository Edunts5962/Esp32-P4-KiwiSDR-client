# Esp32-P4-KiwiSDR-client

**Client KiwiSDR autonome sur ESP32-P4, avec écran tactile 800 x 480 : écoutez les récepteurs SDR du monde entier sans ordinateur.**

> [!WARNING]
> **Version bêta de test.** Ce logiciel a été testé sur la carte, mais des bugs peuvent subsister.
> Il est fourni tel quel, sans aucune garantie : l'auteur ne pourra être tenu responsable des dysfonctionnements
> ou dommages liés à son utilisation. Vos retours sont les bienvenus pour l'améliorer.

![Radio ondes courtes](images/photos/01_radio_ondes_courtes.jpg)

## Vidéos

- **Vidéo de présentation de la version ESP32-P4 :** LIEN_YOUTUBE_A_COMPLETER
- Vidéo de la version précédente, sur ESP32-S3 : https://youtu.be/r_ivUljTay0
- Chaîne YouTube de l'auteur : https://www.youtube.com/@TheEdunts

## Un successeur de la version ESP32-S3

Ce projet prend la suite de [Esp32-KiwiSDR-client](https://github.com/Edunts5962/Esp32-KiwiSDR-client), la version
pour carte ESP32-S3. Sur ESP32-P4, on retrouve le même esprit, en mieux :

- processeur ESP32-P4 : deux cœurs RISC-V à 400 MHz, utilisés tous les deux ;
- 32 Mo de PSRAM et accélérateur 2D (PPA) pour l'affichage ;
- grand écran MIPI-DSI de 800 x 480, plus lisible, rendu plus fin ;
- tactile capacitif plus précis, deux doigts (pincement) ;
- Wi-Fi 6 par le coprocesseur ESP32-C6 ;
- affichage plus fluide et décodage FT8 plus rapide.

## Ce que fait la carte

**Réception**
- **KiwiSDR** (0 à 30 MHz, ondes courtes, GO, PO) : liste publique de tous les récepteurs, triée par distance, avec
  recherche par nom, ville ou pays sur un clavier à l'écran, ou adresse tapée à la main.
- **OpenWebRX** (VHF / UHF), **FM-DX Webserver** (FM avec RDS) et **webradios** (MP3 et AAC).
- Modes AM, SAM, LSB, USB, CW, FM ; bande passante, AGC, réduction de bruit, anti-parasites.
- Réception **Direct**, **Smart RX** (réglages AM automatiques) ou **IQ Expert** (démodulation AM synchrone par la carte).
- DSP audio local : Arrêt, Auto, Voix, Musique, DX.
- **Stations AM sûres** : une liste de stations qui émettent presque tout le temps, avec recherche du meilleur récepteur.
- **Quoi écouter** : ce qui est ouvert maintenant selon l'heure, la saison et la propagation.
- Scan (bande, favoris, FM) avec squelch, canaux VHF (aviation, marine, radioamateurs, PMR446).

**Affichage et commande au doigt**
- Spectre et waterfall réglables au doigt (barre de séparation, 6 vues du spectre, zoom, contraste automatique).
- Accord « à l'oreille » : la ligne d'accord suit le doigt, plus fine quand le doigt ralentit.
- Volume au doigt sur le bord droit de l'écran, menus latéraux (général à gauche, contextuel à droite).
- Favoris rapides (SDR, FM, Web), repères de bande, carte du monde des récepteurs, mode nuit.

**Décodeurs** : CW (morse), RTTY, FAX météo et **FT8** (avec la carte des stations entendues).

**Autres fonctions**
- Enregistrement WAV et copies d'écran JPEG sur la carte microSD.
- **Page web complète** : tout se pilote aussi depuis un téléphone ou un PC du réseau, et les copies d'écran se
  téléchargent depuis l'onglet Captures.
- Écran Mémoire (DMA) pour le diagnostic.

## Photos de la carte

| | |
|---|---|
| ![Menu général](images/photos/02_menu_general.jpg) | ![Favoris rapides](images/photos/03_favoris_rapides.jpg) |
| ![Radio FM](images/photos/04_radio_fm.jpg) | ![Carte FT8](images/photos/05_carte_ft8.jpg) |
| ![Menu en tuiles](images/photos/06_menu_tuiles.jpg) | ![CW](images/photos/07_cw_waterfall.jpg) |

D'autres copies d'écran sont dans [images/captures](images/captures).

## Matériel

Carte **GUITION JC4880P443C_I_W** (ESP32-P4 + ESP32-C6, écran tactile 800 x 480, 32 Mo de PSRAM, 16 Mo de flash),
un câble USB-C et, si vous le souhaitez, une carte microSD. Détails : [docs/MATERIEL.md](docs/MATERIEL.md).

## Installation rapide

Deux façons de faire :

1. **Sans compiler** : flasher les fichiers prêts du dossier [firmware](firmware) avec esptool
   (voir [firmware/LISEZMOI.md](firmware/LISEZMOI.md)).
2. **Avec l'Arduino IDE** : cœur **esp32 3.3.10** (pas plus récent), bibliothèque fournie dans
   [bibliotheque](bibliotheque), réglages précis de l'IDE. Tout est expliqué pas à pas dans
   [docs/INSTALLATION.md](docs/INSTALLATION.md).

Au premier démarrage, sans réseau enregistré, la carte ouvre le point d'accès Wi-Fi **KiwiSDR-P4**
(mot de passe `kiwisdr123`) : ouvrez http://192.168.4.1/ pour lui donner le Wi-Fi de la maison.

> [!IMPORTANT]
> - N'utilisez **pas** le cœur esp32 3.3.12 ou plus récent : la carte redémarre en boucle.
> - Ne reflashez **pas** le coprocesseur Wi-Fi ESP32-C6 : il fonctionne tel qu'il est livré.
> - Le portail web n'a pas de mot de passe : gardez-le sur le réseau de la maison, ne l'ouvrez jamais vers Internet.

## Documentation

- [Installation pas à pas (Arduino IDE)](docs/INSTALLATION.md)
- [Flasher le firmware sans compiler](firmware/LISEZMOI.md)
- [Matériel](docs/MATERIEL.md)
- [Problèmes connus et dépannage](docs/DEPANNAGE.md)
- [Journal des versions](CHANGELOG.md)
- [Crédits et licences des composants](CREDITS.md)

## Contenu du dépôt

```
kiwi_console/      le croquis Arduino (ouvrir kiwi_console.ino)
bibliotheque/      la bibliothèque à installer (garde ESP-Hosted)
firmware/          le programme déjà compilé, prêt à flasher
carte_sd/          fichiers facultatifs à copier sur la carte microSD
outils/            simulateur PC, bancs d'essai, traducteur PC (facultatifs)
images/            photos de la carte et copies d'écran
docs/              installation, matériel, dépannage
```

## Traduction

Une version anglaise de l'interface de la carte et de la page web, avec un choix de langue dans les réglages,
est prévue dans une prochaine version.

## Licence

Code sous licence **MIT** : voir [LICENSE](LICENSE). Si vous réutilisez ce projet, merci de citer ce dépôt
d'origine (voir [NOTICE](NOTICE)). Les composants de tiers gardent leur propre licence : voir [CREDITS.md](CREDITS.md).

KiwiSDR est un projet de John Seamons (ZL/KF6VO). Ce client n'est pas un produit officiel KiwiSDR.
Merci aux propriétaires des récepteurs qui les partagent librement : utilisez-les avec respect.
