# Installation pas à pas avec l'Arduino IDE

> Pour flasher sans rien installer d'autre qu'esptool, voir plutôt [firmware/LISEZMOI.md](../firmware/LISEZMOI.md).

## 1. Arduino IDE

Installez l'**Arduino IDE 2.x** depuis https://www.arduino.cc/en/software

## 2. Le cœur ESP32, version 3.3.10 exactement

1. **Fichier > Préférences > URL de gestionnaire de cartes supplémentaires**, ajoutez :
   `https://espressif.github.io/arduino-esp32/package_esp32_index.json`
2. **Outils > Carte > Gestionnaire de carte**, cherchez **esp32 by Espressif Systems**.
3. Choisissez la version **3.3.10** dans la liste, puis **Installer**.

> [!CAUTION]
> Pas de version plus récente : avec la 3.3.12, la carte redémarre en boucle.
> Si l'IDE propose une mise à jour du paquet esp32, refusez-la.

## 3. La bibliothèque à installer : GPT_KiwiHostedGuard_R16

Elle est fournie dans [bibliotheque/GPT_KiwiHostedGuard_R16.zip](../bibliotheque/GPT_KiwiHostedGuard_R16.zip).
Elle protège la mémoire du Wi-Fi (ESP-Hosted) et règle l'horloge SDIO vers le coprocesseur ESP32-C6.

1. **Croquis > Inclure une bibliothèque > Ajouter la bibliothèque .ZIP...**
2. Choisissez `GPT_KiwiHostedGuard_R16.zip`, **tel quel** (ne pas le décompresser, ne pas le renommer).

Aucune autre bibliothèque n'est nécessaire : tout le reste est dans le croquis.

## 4. Ouvrir le croquis

Ouvrez `kiwi_console/kiwi_console.ino`. Le dossier doit garder le nom `kiwi_console`.

**Facultatif :** pour que la carte trouve votre box toute seule, copiez `WiFiSecrets.example.h` sous le nom
`WiFiSecrets.h` dans le même dossier et remplissez-le. Ce fichier n'est jamais publié (il est dans `.gitignore`).
Sans lui, vous réglerez le Wi-Fi depuis le téléphone au premier démarrage.

## 5. Réglages du menu Outils

| Réglage | Valeur |
|---|---|
| Carte | **ESP32P4 Dev Module** |
| Chip Variant | **postv3** |
| PSRAM | **Enabled** |
| Flash Size | **16MB (128Mb)** |
| Flash Mode / Freq | **QIO / 80MHz** |
| Partition Scheme | **Custom** (le fichier `partitions.csv` du croquis est utilisé) |
| USB Mode | **Hardware CDC and JTAG** |
| USB CDC On Boot | **Enabled** |
| USB MSC On Boot / USB DFU On Boot | **Disabled** |
| Upload Mode | Default |
| JTAG Adapter | Default |
| Upload Speed | **921600** |
| Core Debug Level | None |
| Erase All Flash Before Upload | **Disabled** (important : garde vos réglages) |

Le partitionnement du croquis (`partitions.csv`) : une application de 8 Mo, NVS de 20 Ko, le reste en FAT.
Il n'y a qu'une seule application : pas de mise à jour par Wi-Fi (OTA), on reflashe par USB.

Pour **arduino-cli**, le FQBN est dans `kiwi_console/sketch.yaml` :

```
esp32:esp32:esp32p4:ChipVariant=postv3,JTAGAdapter=default,PSRAM=enabled,USBMode=hwcdc,CDCOnBoot=cdc,MSCOnBoot=default,DFUOnBoot=default,UploadMode=default,PartitionScheme=custom,FlashMode=qio,FlashFreq=80,FlashSize=16M,UploadSpeed=921600,DebugLevel=none,EraseFlash=none
```

## 6. Compiler et téléverser

1. Branchez la carte en USB-C, choisissez son port dans **Outils > Port**.
2. Cliquez sur **Téléverser**. Compter quelques minutes la première fois.
3. Ouvrez le **moniteur série à 115200 bauds** pour suivre le démarrage.

## 7. Premier démarrage

1. **Étalonnage de l'écran** : touchez le centre des 5 croix (à refaire plus tard dans Réglages > Étalonner l'écran).
2. **Wi-Fi** : sans réseau enregistré, la carte ouvre le point d'accès **KiwiSDR-P4** (mot de passe `kiwisdr123`).
   Connectez-y votre téléphone, ouvrez http://192.168.4.1/ puis **Système > WiFi de la maison**.
   La carte redémarre et se connecte à votre box.
3. **Position** : la carte trouve votre ville par Internet pour trier les récepteurs par distance. Vous pouvez la
   corriger dans la page web (ville, latitude/longitude ou locator).
4. La radio ne démarre pas toute seule : choisissez un récepteur dans **Récepteurs** (ou sur la page web).
5. L'adresse de la page web est affichée dans **Menu > WiFi** : ouvrez-la depuis un téléphone ou un PC du même
   réseau pour tout piloter à distance.

## 8. Carte microSD (facultative)

Formatée en **FAT32**. Copiez le dossier `carte_sd/kiwi` du dépôt à la racine de la carte pour avoir la liste
mondiale des aérodromes. Les enregistrements WAV et les copies d'écran (`/kiwi/captures/`) y sont écrits.

## Notes importantes

- Cœur **esp32 3.3.10** uniquement, puce **postv3**, bibliothèque **GPT_KiwiHostedGuard_R16** installée telle quelle.
- Ne reflashez pas l'ESP32-C6, n'effacez pas toute la flash (vous perdriez réglages et favoris).
- Le portail web (port 80) et la galerie de captures (port 8080) n'ont pas de mot de passe :
  réseau de la maison uniquement.
- En cas de souci, voir [DEPANNAGE.md](DEPANNAGE.md).
