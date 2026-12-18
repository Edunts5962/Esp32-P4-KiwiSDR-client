# Matériel

## La carte

**GUITION JC4880P443C_I_W** (référence sur l'étiquette : JC4880P443C_I_W_Y).

| Élément | Détail |
|---|---|
| Processeur | ESP32-P4 (révision de puce « postv3 »), 2 cœurs RISC-V 400 MHz |
| Mémoire | 32 Mo de PSRAM, 16 Mo de flash |
| Wi-Fi | coprocesseur ESP32-C6 (Wi-Fi 6, BLE 5), relié en SDIO par ESP-Hosted |
| Écran | 480 x 800 MIPI-DSI (ST7701S), utilisé en paysage 800 x 480 |
| Tactile | capacitif GT911 (I2C), deux doigts |
| Son | codec ES8311 et petit haut-parleur intégré |
| Stockage | lecteur de carte microSD |
| Alimentation et programmation | USB-C |

## Ce qu'il faut en plus

- **Un câble USB-C de données** (pas seulement de charge), pour flasher et pour alimenter la carte.
- **Une carte microSD** (facultative), formatée en **FAT32** : elle sert aux enregistrements WAV, aux copies d'écran
  et à la liste mondiale des aérodromes (`carte_sd/kiwi/aero.txt`, à copier dans le dossier `kiwi` de la carte).
- **Une box ou un point d'accès Wi-Fi** avec accès à Internet.

Aucune antenne ni aucun récepteur radio n'est nécessaire : la carte écoute des récepteurs KiwiSDR, OpenWebRX et
FM-DX partagés sur Internet.

## À ne pas faire

- **Ne pas reflasher l'ESP32-C6.** Le programme fonctionne avec le firmware Wi-Fi livré sur la carte.
- Les broches du C6 (18, 19, 14 à 17, reset 54) sont réservées à ESP-Hosted : ne rien y brancher.
