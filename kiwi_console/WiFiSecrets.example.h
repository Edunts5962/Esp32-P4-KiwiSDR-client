// WiFiSecrets.example.h - MODELE (facultatif)
//
// Pour que la carte se connecte d'elle-meme a votre box au premier demarrage :
//   1. copiez ce fichier sous le nom WiFiSecrets.h, dans ce meme dossier ;
//   2. remplissez le nom du reseau et le mot de passe ;
//   3. recompilez.
// WiFiSecrets.h est ignore par git (.gitignore) : il ne sera jamais publie.
// Sans ce fichier, la carte ouvre son point d'acces « KiwiSDR-P4 » et le reseau se regle
// depuis la page http://192.168.4.1/ (Systeme > WiFi de la maison).
#pragma once

#define KIWI_WIFI_SSID     ""      // nom du reseau Wi-Fi (2,4 GHz)
#define KIWI_WIFI_PASSWORD ""      // mot de passe
