// gfx.h - moteur de dessin lisse, ecran 800x480 (ESP32-P4).
//
// L'interface travaille en coordonnees "logiques" 400 x 240 : chaque unite
// logique fait exactement 2 x 2 pixels physiques (meme echelle en largeur et
// en hauteur : aucune deformation). Le dessin, lui, est fait directement a la
// resolution physique 800 x 480 : traits, cercles et textes (polices Inter a
// double resolution) sont lisses au pixel physique, rien n'est agrandi apres coup.
//
// Pour ce qui profite de la pleine resolution (waterfall, spectre, carte,
// image FAX), les fonctions *_p travaillent directement en pixels physiques.
//
// Ce fichier ne depend ni d'Arduino ni de l'ecran : le meme code tourne dans
// le simulateur PC (outils/simulateur).
#pragma once
#include <stdint.h>
#include "polices.h"

namespace gfx {

const int L = 400;              // largeur logique
const int H = 240;              // hauteur logique
const int S = 2;                // pixels physiques par unite logique
const int PL = L * S;           // 800 : largeur physique
const int PH = H * S;           // 480 : hauteur physique

extern uint16_t *fb;            // tampon courant : PL*PH pixels RGB565 (paysage)

void init(uint16_t *tampon);

constexpr uint16_t rgb(uint8_t r, uint8_t g, uint8_t b)
{
    return (uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
}
uint16_t melange(uint16_t c0, uint16_t c1, uint8_t t);   // t=0 -> c0, 255 -> c1

// Zone de decoupe, en coordonnees logiques (tout dessin hors de cette zone est ignore)
void decoupe(int x0, int y0, int x1, int y1);              // x1/y1 exclus
void sans_decoupe();
void decoupe_lire(int *x0, int *y0, int *x1, int *y1);     // zone de decoupe en cours (logique)

// Primitives de base (coordonnees logiques)
void pixel(int x, int y, uint16_t c, uint8_t a = 255);     // une unite logique = 2x2 pixels
void pixel_ajout(int x, int y, uint16_t c, uint8_t a);     // lumiere additive
void rect(int x, int y, int l, int h, uint16_t c, uint8_t a = 255);
void degrade_v(int x, int y, int l, int h, uint16_t c0, uint16_t c1, uint8_t a = 255);
void degrade_h(int x, int y, int l, int h, uint16_t c0, uint16_t c1, uint8_t a = 255);
void rect_arrondi(int x, int y, int l, int h, int r, uint16_t c, uint8_t a = 255);
void rect_arrondi_degrade(int x, int y, int l, int h, int r, uint16_t c0, uint16_t c1, uint8_t a = 255);
void contour_arrondi(int x, int y, int l, int h, int r, float ep, uint16_t c, uint8_t a = 255);

// Formes lissees (coordonnees logiques en virgule flottante : 0,5 = un pixel physique)
void disque(float cx, float cy, float r, uint16_t c, uint8_t a = 255);
void anneau(float cx, float cy, float r, float ep, uint16_t c, uint8_t a = 255);
void arc(float cx, float cy, float r, float ep, float ang0, float ang1, uint16_t c, uint8_t a = 255);
void trait(float x0, float y0, float x1, float y1, float ep, uint16_t c, uint8_t a = 255);
void trait_pointille(float x0, float y0, float x1, float y1, float ep, float tiret, float trou,
                     uint16_t c, uint8_t a = 255);
void triangle(float x0, float y0, float x1, float y1, float x2, float y2, uint16_t c, uint8_t a = 255);
void halo(float cx, float cy, float r, uint16_t c, uint8_t intensite);   // lumiere additive

// Texte lisse (UTF-8). y = haut de la ligne (logique). Alignement : 0 gauche, 1 centre, 2 droite.
// Les largeurs et hauteurs rendues sont logiques ; le dessin utilise la police double resolution.
enum { GAUCHE = 0, CENTRE = 1, DROITE = 2 };
int texte(int x, int y, const char *s, const PoliceAA &p, uint16_t c, uint8_t a = 255, int align = GAUCHE);
int largeur_texte(const char *s, const PoliceAA &p);
int hauteur(const PoliceAA &p);

// Copie rapide d'un tampon complet (fond pre-calcule, PL*PH pixels)
void copier(const uint16_t *source);

// ---- pleine resolution (pixels physiques, 0..PL-1 / 0..PH-1), avec la decoupe en cours ----
void pixel_p(int x, int y, uint16_t c, uint8_t a = 255);
void rect_p(int x, int y, int l, int h, uint16_t c, uint8_t a = 255);
void ligne_p(int x, int y, const uint16_t *src, int n);     // copie n pixels a partir de (x, y)
void trait_p(float x0, float y0, float x1, float y1, float ep, uint16_t c, uint8_t a = 255);

}  // namespace gfx
