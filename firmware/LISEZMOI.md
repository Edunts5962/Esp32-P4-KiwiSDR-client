# Flasher le firmware sans compiler

Ce dossier contient le programme déjà compilé (version v0.18.1-P4r18, bêta) :

| Fichier | Adresse |
|---|---|
| `kiwi_console.ino.bootloader.bin` | `0x2000` |
| `kiwi_console.ino.partitions.bin` | `0x8000` |
| `boot_app0.bin` | `0xe000` |
| `kiwi_console.ino.bin` | `0x10000` |

## Avec esptool (Windows, macOS, Linux)

1. Installez Python 3, puis esptool : `pip install esptool` (version 5 ou plus récente).
2. Branchez la carte en USB-C et repérez son port (Windows : `COM5`… dans le Gestionnaire de périphériques ;
   Linux : `/dev/ttyACM0` ; macOS : `/dev/cu.usbmodem…`).
3. Dans ce dossier, lancez (remplacez `COM5` par votre port) :

```
esptool --chip esp32p4 --port COM5 -b 921600 write-flash 0x2000 kiwi_console.ino.bootloader.bin 0x8000 kiwi_console.ino.partitions.bin 0xe000 boot_app0.bin 0x10000 kiwi_console.ino.bin
```

Avec une version d'esptool plus ancienne (4.x), écrivez `esptool.py` et `write_flash` au lieu de `esptool` et `write-flash`.

Si la carte ne passe pas en mode téléchargement, maintenez le bouton **BOOT** (s'il y en a un sur votre carte), appuyez brièvement sur **RESET**, relâchez **BOOT**,
puis relancez la commande. Appuyez sur **RESET** à la fin.

## Bon à savoir

- Seules ces 4 zones sont écrites : vos réglages (NVS) et votre carte microSD sont conservés.
- Aucune image « merged » de 16 Mo n'est fournie, volontairement : elle réécrirait toute la flash, réglages compris.
- N'utilisez **pas** l'option d'effacement complet de la flash (`erase-flash`) : vous perdriez vos réglages et favoris.
- Ce firmware ne contient aucun identifiant Wi-Fi : au premier démarrage, la carte ouvre le point d'accès
  **KiwiSDR-P4** (mot de passe `kiwisdr123`), puis http://192.168.4.1/ > Système > WiFi de la maison.

## Empreintes SHA-256

```
f94c5d786a7a8fab06ac5d10e33bf37711a6697636dc037559ea19cc410a17f0  boot_app0.bin
020cf8f98a1737f0829a2b20c01e1648e2228f9b381abe4c9982f818dabd425a  kiwi_console.ino.bin
22c3bbdf150046433ab366629078d448aabda65c2ed63a46fea111d5c5dcbbf8  kiwi_console.ino.bootloader.bin
0be75c18e374306a6ae51c0403901d81b159a6cce2cd6ba47aa9caed820d239e  kiwi_console.ino.partitions.bin
```
