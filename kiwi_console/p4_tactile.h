// =====================================================================
// p4_tactile.h - dalle tactile capacitive GT911 (bus I2C partage avec le codec)
// Lecture par interrogation (RST et INT ne sont pas pilotes, configuration
// du GT911 jamais ecrite). Coordonnees rendues en pixels paysage 800 x 480.
// =====================================================================
#pragma once
#include <stdint.h>
#include "driver/i2c_master.h"

namespace tac {
struct Etalon { uint32_t magie; int32_t echange; float ax, bx, ay, by; };   // x = ax * brut + bx (brut x/y echanges si echange)
bool init(i2c_master_bus_handle_t bus);
bool pret();
// nombre de doigts (0, 1 ou 2) ; positions en pixels paysage (0..799, 0..479)
int lire(int *x, int *y, int *x2, int *y2);
// lecture brute (repere du GT911), pour l'etalonnage
int lire_brut(int *x, int *y);
// etalonnage a partir de 5 cibles (4 coins + centre) : choisit aussi l'echange des axes
bool calculer(const int *bx, const int *by, const int *cx, const int *cy, int n, Etalon *e);
void appliquer(const Etalon &e);
bool valide(const Etalon &e);
uint32_t erreurs();
uint8_t adresse();
}
