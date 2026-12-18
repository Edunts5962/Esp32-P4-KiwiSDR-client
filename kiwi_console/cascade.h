// cascade.h - waterfall (cascade) et spectrum du KiwiSDR, prets a afficher
// Chaque ligne recue (1024 points de 0 a 255) est reduite a la largeur de
// l'ecran, mise en couleur avec un contraste automatique, et rangee dans un
// anneau de lignes RGB565.
// P4 : pleine resolution de l'ecran 800x480 : 800 points par ligne (au lieu de 320),
// une ligne recue = une ligne de pixels physiques.
#pragma once
#include <stdint.h>

namespace wf {

const int L = 800;           // largeur affichee, en pixels physiques (gfx::PL)
const int H = 320;           // lignes gardees (l'ecran en montre moins)

void init();
void ligne(const uint8_t *bins, int n);    // une ligne du KiwiSDR (tache reseau)
void decaler(int px);                      // accord : l'image glisse de px pixels physiques (px > 0 vers la droite)
void effacer();
void palette(int p);                       // 0..3
void contraste(int plage_db);              // dynamique de la palette (35 fort .. 70 doux), defaut 50
uint16_t couleur(int p, int v);            // palette p, niveau 0..255 (apercus)

// lecture pour l'affichage
const uint16_t *rangee(int age);           // age 0 = ligne la plus recente
const float *spectre();                    // L valeurs en dB (lissees)
float plancher_db();                       // niveau de bruit estime
uint32_t compteur();                       // lignes recues depuis le debut

}  // namespace wf
