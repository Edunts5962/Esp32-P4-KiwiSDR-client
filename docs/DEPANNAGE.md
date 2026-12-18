# Problèmes connus et dépannage

Cette version est une **bêta de test** : elle a été essayée sur la carte, mais des bugs peuvent subsister.
Le moniteur série (115200 bauds) raconte presque tout : joignez-le à vos retours.

## Problèmes connus de la bêta

- **Mémoire DMA du Wi-Fi** : ESP-Hosted a besoin de mémoire interne « DMA ». Avant chaque connexion
  (récepteur, liste, webradio, téléchargement), la carte vérifie qu'il reste au moins 24 576 octets libres,
  dont un bloc de 16 384 octets. Sinon la connexion est refusée et un message l'indique. L'écran
  **Mémoire (DMA)** (Réglages > Mémoire DMA) montre l'état en direct.
- **IQ Expert** demande plus de débit : si la mémoire DMA baisse, si le son se coupe ou si le serveur n'envoie pas
  d'IQ, la carte repasse seule au son normal et réessaie 2 minutes plus tard.
- **Certains récepteurs** n'envoient pas de waterfall sur tous leurs canaux (message « Pas de waterfall sur le
  canal… ») : c'est un réglage du récepteur, le son marche quand même.
- **Heure** : l'heure affichée est en UTC (pas de fuseau horaire).
- **Pas de mise à jour par Wi-Fi** (OTA) : on reflashe par USB.
- **Interface en français** uniquement pour l'instant ; l'anglais est prévu dans une prochaine version.

## La carte redémarre en boucle

- Vérifiez la version du cœur ESP32 : **3.3.10** obligatoirement. La **3.3.12** provoque un redémarrage en boucle.
- Vérifiez **Chip Variant = postv3** et **PSRAM = Enabled**.
- Lisez le moniteur série : après un plantage, la carte affiche ce que faisait chaque tâche (« boîte noire »).

## Erreur de compilation

- `GPT_KiwiHostedGuard_R16.h: No such file` : la bibliothèque n'est pas installée (voir INSTALLATION.md, étape 3).
- `requires Arduino ESP32 core 3.3.10` : mauvaise version du cœur esp32.
- Erreurs de partitions ou « Sketch too big » : **Partition Scheme = Custom** et **Flash Size = 16MB**.

## Pas de Wi-Fi

- Au premier démarrage, connectez-vous au point d'accès **KiwiSDR-P4** (mot de passe `kiwisdr123`) puis
  http://192.168.4.1/ > Système > WiFi de la maison.
- Si la box disparaît, la carte se reconnecte toute seule. Si elle ne la retrouve jamais au démarrage, elle
  rouvre le point d'accès ; avec un réseau enregistré, elle redémarre pour réessayer au bout de 3 minutes.
- Pour changer de réseau : Menu > WiFi > **Oublier ce WiFi** (appui long).
- Ne reflashez pas l'ESP32-C6 : ce n'est jamais la solution ici.

## Pas de liste de récepteurs, ou pas de son

- Regardez l'écran **Mémoire (DMA)** : si la mémoire est sous les seuils, fermez la webradio ou la FM, puis réessayez.
- Le récepteur est peut-être plein (toutes les places prises) : essayez-en un autre, ou « Meilleur récepteur ».
- Son haché : augmentez la **Réserve audio** dans Réglages (600 à 800 ms).

## Le tactile est décalé

Réglages > **Étalonner l'écran**, puis touchez le centre des 5 croix.

## La carte microSD n'est pas lue

Formatez-la en **FAT32** sur un ordinateur, réinsérez-la, puis Réglages > Carte SD > **Relire**.

## Mémoire des réglages pleine

Le message « Mémoire pleine : réglage non enregistré » apparaît. Supprimez quelques favoris ou récepteurs ajoutés
à la main. L'occupation est visible dans l'écran Mémoire et dans la page web (Système).

## Signaler un bug

Ouvrez une « Issue » sur GitHub avec : la version (Réglages, en bas), ce que vous faisiez, le journal du moniteur
série et, si possible, une copie d'écran (bouton photo, ou onglet Captures de la page web).
