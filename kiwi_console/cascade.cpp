// cascade.cpp - waterfall : reduction, contraste auto, palettes
#include "cascade.h"
#include "gfx.h"
#include "plateforme.h"
#include <stdlib.h>
#include <string.h>
#include <algorithm>

namespace wf {

static uint16_t *s_img = nullptr;             // H rangees de L pixels
static volatile int s_tete = 0;               // rangee la plus recente
static PS_TAB(float, s_spec, [L]);
// waterfall lisible (rendu proche de la S3) : a fort zoom, 1024 points sur 800 pixels montrent le bruit
// grain par grain (poussiere de points). Couleur calculee sur un niveau lisse : 3 points voisins (1/4, 1/2, 1/4)
// puis moyenne avec les lignes precedentes (~3 lignes). Une porteuse (trait continu) reste nette ; le bruit
// devient un fond regulier. Le spectre et le calage fin gardent les valeurs non lissees en largeur.
static PS_TAB(float, s_lis, [L]);
static float s_plancher = -120;
static volatile uint32_t s_n = 0;
static int s_pal = 0;
static float s_plage = 50;                     // dynamique de la palette (dB)
static PS_TAB(uint16_t, s_couleurs, [4][256]);

static uint16_t interp(const uint8_t (*pts)[4], int np, int v)
{
    for (int i = 1; i < np; i++) {
        if (v <= pts[i][0]) {
            int a = pts[i - 1][0], b = pts[i][0];
            int t = b > a ? (v - a) * 255 / (b - a) : 0;
            uint8_t r = pts[i - 1][1] + ((pts[i][1] - pts[i - 1][1]) * t) / 255;
            uint8_t g = pts[i - 1][2] + ((pts[i][2] - pts[i - 1][2]) * t) / 255;
            uint8_t bb = pts[i - 1][3] + ((pts[i][3] - pts[i - 1][3]) * t) / 255;
            return gfx::rgb(r, g, bb);
        }
    }
    return gfx::rgb(pts[np - 1][1], pts[np - 1][2], pts[np - 1][3]);
}

static void faire_palettes()
{
    // niveau, r, g, b
    static const uint8_t KIWI[][4] = { {0, 6, 10, 32}, {60, 20, 40, 130}, {120, 14, 150, 230},
                                       {185, 250, 204, 21}, {255, 239, 68, 68} };
    static const uint8_t VERT[][4] = { {0, 2, 12, 6}, {90, 22, 101, 52}, {170, 74, 222, 128}, {255, 236, 252, 203} };
    static const uint8_t GRIS[][4] = { {0, 0, 0, 0}, {128, 107, 114, 128}, {255, 255, 255, 255} };
    static const uint8_t AMBRE[][4] = { {0, 20, 8, 0}, {90, 154, 52, 18}, {180, 245, 158, 11}, {255, 254, 243, 199} };
    for (int v = 0; v < 256; v++) {
        s_couleurs[0][v] = interp(KIWI, 5, v);
        s_couleurs[1][v] = interp(VERT, 4, v);
        s_couleurs[2][v] = interp(GRIS, 3, v);
        s_couleurs[3][v] = interp(AMBRE, 4, v);
    }
}

void init()
{
    faire_palettes();
    // 512 Ko : en PSRAM (la memoire interne reste au WiFi et au TLS)
    if (!s_img) s_img = (uint16_t *)plat_malloc_ps(L * H * sizeof(uint16_t));
    effacer();
}

void effacer()
{
    if (s_img)
        for (int i = 0; i < L * H; i++) s_img[i] = s_couleurs[s_pal][0];
    for (int i = 0; i < L; i++) { s_spec[i] = -130; s_lis[i] = -130; }
}

void palette(int p)
{
    if (p < 0 || p > 3 || p == s_pal) return;
    s_pal = p;
    effacer();                                // les anciennes lignes gardent leurs couleurs sinon
}

void contraste(int plage_db) { if (plage_db >= 20 && plage_db <= 100) s_plage = (float)plage_db; }
uint16_t couleur(int p, int v) { return s_couleurs[p & 3][v & 255]; }
uint32_t compteur() { return s_n; }
float plancher_db() { return s_plancher; }
const float *spectre() { return s_spec; }

const uint16_t *rangee(int age)
{
    int r = s_tete - age;
    while (r < 0) r += H;
    return s_img + (r % H) * L;
}

void ligne(const uint8_t *bins, int n)
{
    if (!s_img || n < 2) return;
    // P4 : tableaux hors de la pile de la tache reseau (800 points). Une seule tache appelle ligne().
    static PS_TAB(float, db, [L]); static PS_TAB(float, tri, [L]);
    for (int x = 0; x < L; x++) {
        // n (1024) points vers L (800) : plus haut point de chaque colonne (au moins un point par colonne)
        int a = x * n / L, b = (x + 1) * n / L;
        if (b <= a) b = a + 1;
        if (b > n) b = n;
        int m = 0;
        for (int i = a; i < b; i++) if (bins[i] > m) m = bins[i];
        db[x] = (float)m - 255.0f - 13.0f;     // dBm (etalonnage habituel du Kiwi)
    }
    // plancher de bruit : 25e centile de la ligne, lisse dans le temps
    memcpy(tri, db, sizeof tri);
    std::nth_element(tri, tri + L / 4, tri + L);
    float p = tri[L / 4];
    s_plancher = s_n == 0 ? p : s_plancher + (p - s_plancher) * 0.1f;

    int t = (s_tete + 1) % H;
    uint16_t *row = s_img + t * L;
    float bas = s_plancher - 4, plage = s_plage;    // contraste reglable (etait 60 dB fixe)
    for (int x = 0; x < L; x++) {
        float h = 0.5f * db[x] + 0.25f * db[x > 0 ? x - 1 : x] + 0.25f * db[x < L - 1 ? x + 1 : x];
        if (h < db[x] - 3) h = db[x] - 3;              // une raie fine ne perd jamais plus de 3 dB
        s_lis[x] = (s_n == 0 || s_lis[x] < -129) ? h : s_lis[x] * 0.45f + h * 0.55f;
        int v = (int)((s_lis[x] - bas) * 255.0f / plage);
        row[x] = s_couleurs[s_pal][v < 0 ? 0 : (v > 255 ? 255 : v)];
        s_spec[x] = (s_n == 0 || s_spec[x] < -129) ? db[x] : s_spec[x] * 0.5f + db[x] * 0.5f;   // zone neuve (apres decalage) : valeur directe
    }
    s_tete = t;
    s_n = s_n + 1;
}

void decaler(int px)
{
    if (!s_img || px == 0) return;
    if (px >= L || px <= -L) { effacer(); return; }
    uint16_t fond = s_couleurs[s_pal][0];
    for (int r = 0; r < H; r++) {
        uint16_t *row = s_img + r * L;
        if (px > 0) {
            memmove(row + px, row, (L - px) * sizeof(uint16_t));
            for (int x = 0; x < px; x++) row[x] = fond;
        } else {
            int q = -px;
            memmove(row, row + q, (L - q) * sizeof(uint16_t));
            for (int x = L - q; x < L; x++) row[x] = fond;
        }
    }
    static PS_TAB(float, sp, [L]);                       // P4 : hors de la pile (appele par l'interface)
    for (int x = 0; x < L; x++) {
        int s = x - px;
        sp[x] = (s >= 0 && s < L) ? s_spec[s] : -130;
    }
    memcpy(s_spec, sp, sizeof sp);
    for (int x = 0; x < L; x++) {
        int s = x - px;
        sp[x] = (s >= 0 && s < L) ? s_lis[s] : -130;
    }
    memcpy(s_lis, sp, sizeof sp);
}

}  // namespace wf
