// =====================================================================
// p4_ecran.h - ecran MIPI-DSI ST7701S de la carte ESP32-P4
// L'interface dessine en paysage 800 x 480 (RGB565, PSRAM). La dalle est
// portrait 480 x 800 : chaque image est tournee de 270 degres par le PPA
// (accelerateur 2D du P4, ~8 ms), ou par le processeur si le PPA echoue,
// puis copiee par le DMA 2D dans la memoire de balayage du pilote.
// =====================================================================
#pragma once
#include <stdint.h>

namespace ecr {
bool init();                                  // false : l'ecran ne marche pas (la radio continue)
bool pret();
uint16_t *allouer_image();                 // tampon paysage 800 x 480 aligne (le PPA le lit sans copie)
// envoie une image paysage 800 x 480 ; bloque jusqu'a la fin du transfert (au plus 1 s)
bool presenter(const uint16_t *img);
void luminosite(int pct);                     // 5..100 ; l'eclairage s'allume apres la 1re image
// diagnostic
bool ppa_actif();
uint32_t images_ppa();
uint32_t images_cpu();
uint32_t echecs();
uint32_t us_rotation();                       // derniere image
uint32_t us_transfert();
const char *panne();                          // "" si tout va bien
// images sautees (identiques), envoyees en partie, entieres ; lignes paysage envoyees (cumuls)
void bilan_envoi(uint32_t *sautees, uint32_t *partielles, uint32_t *completes, uint32_t *lignes);
}
