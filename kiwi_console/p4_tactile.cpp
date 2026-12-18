// =====================================================================
// p4_tactile.cpp - voir p4_tactile.h
// =====================================================================
#include <Arduino.h>
#include "p4_tactile.h"
#include "p4_carte.h"
#include <math.h>

namespace tac {

static i2c_master_dev_handle_t s_dev = nullptr;
static uint8_t s_adr = 0;
static bool s_ok = false;
static uint32_t s_err = 0;
static int s_xmax = 480, s_ymax = 800;            // configuration lue dans le GT911
static Etalon s_e = { 0, 0, 0, 0, 0, 0 };
static const uint32_t MAGIE = 0x50345434;          // "P4T4"
// dernier etat (le GT911 ne publie pas a chaque interrogation)
static int s_n = 0, s_x[2], s_y[2];
static uint32_t s_t_frais = 0;

bool pret() { return s_ok; }
uint32_t erreurs() { return s_err; }
uint8_t adresse() { return s_adr; }

static bool lire_reg(uint16_t reg, uint8_t *d, size_t n)
{
    uint8_t r[2] = { (uint8_t)(reg >> 8), (uint8_t)reg };
    return i2c_master_transmit_receive(s_dev, r, 2, d, n, 30) == ESP_OK;
}

static bool ecrire_reg(uint16_t reg, uint8_t v)
{
    uint8_t b[3] = { (uint8_t)(reg >> 8), (uint8_t)reg, v };
    return i2c_master_transmit(s_dev, b, 3, 30) == ESP_OK;
}

bool valide(const Etalon &e)
{
    return e.magie == MAGIE && (e.echange == 0 || e.echange == 1) && isfinite(e.ax) && isfinite(e.ay) && isfinite(e.bx) && isfinite(e.by)
           && fabsf(e.ax) >= 0.1f && fabsf(e.ax) <= 5 && fabsf(e.ay) >= 0.1f && fabsf(e.ay) <= 5 && fabsf(e.bx) < 10000 && fabsf(e.by) < 10000;
}

void appliquer(const Etalon &e) { if (valide(e)) s_e = e; }

// sans etalonnage : la dalle est montee comme l'ecran natif portrait (480 x 800) ;
// l'image paysage est tournee de 270 degres : paysage (x, y) = (brut_y, 479 - brut_x)
static void etalon_par_defaut()
{
    s_e.magie = MAGIE;
    if (s_xmax > s_ymax) {                            // GT911 deja regle en paysage
        s_e.echange = 0;
        s_e.ax = 800.0f / s_xmax; s_e.bx = 0;
        s_e.ay = 480.0f / s_ymax; s_e.by = 0;
    } else {
        s_e.echange = 1;
        s_e.ax = 800.0f / s_ymax; s_e.bx = 0;         // x paysage <- y brut
        s_e.ay = -480.0f / s_xmax; s_e.by = 479;      // y paysage <- x brut, inverse
    }
}

bool init(i2c_master_bus_handle_t bus)
{
    if (!bus) return false;
    for (uint8_t a : { (uint8_t)p4::GT911_ADR1, (uint8_t)p4::GT911_ADR2 }) {
        i2c_device_config_t c = {};
        c.dev_addr_length = I2C_ADDR_BIT_LEN_7;
        c.device_address = a;
        c.scl_speed_hz = 100000;
        i2c_master_dev_handle_t d = nullptr;
        if (i2c_master_bus_add_device(bus, &c, &d) != ESP_OK) continue;
        s_dev = d;
        uint8_t id[4] = {};
        if (lire_reg(0x8140, id, 4) && id[0] == '9' && id[1] == '1' && id[2] == '1') {
            s_adr = a;
            uint8_t cfg[4] = {};
            if (lire_reg(0x8048, cfg, 4)) {
                int xm = cfg[0] | cfg[1] << 8, ym = cfg[2] | cfg[3] << 8;
                if (xm >= 100 && xm <= 4095 && ym >= 100 && ym <= 4095) { s_xmax = xm; s_ymax = ym; }
            }
            Serial.printf("[TACTILE] GT911 \"%.4s\" a l'adresse 0x%02X, plage %d x %d\n", (char *)id, a, s_xmax, s_ymax);
            etalon_par_defaut();
            s_ok = true;
            return true;
        }
        i2c_master_bus_rm_device(d);
        s_dev = nullptr;
    }
    Serial.println("[TACTILE] GT911 introuvable (0x5D et 0x14)");
    return false;
}

// lit le GT911 ; false si rien de nouveau (on garde l'etat precedent)
static bool interroger()
{
    uint8_t st = 0;
    if (!lire_reg(0x814E, &st, 1)) { s_err++; s_n = 0; return true; }
    uint32_t t = millis();
    if (!(st & 0x80)) {                               // pas de nouvelle mesure
        if (s_n && t - s_t_frais > 220) { s_n = 0; return true; }   // plus de nouvelles : doigt leve
        return false;
    }
    s_t_frais = t;
    int n = st & 0x0F;
    uint8_t p[16] = {};
    bool lu = n >= 1 && n <= 5 ? lire_reg(0x814F, p, n >= 2 ? 16 : 8) : true;
    if (!ecrire_reg(0x814E, 0) || !lu) { s_err++; s_n = 0; return true; }
    if (n > 2) n = 2;                                 // l'interface n'utilise que deux doigts
    for (int k = 0; k < n; k++) {
        int x = p[k * 8 + 1] | p[k * 8 + 2] << 8, y = p[k * 8 + 3] | p[k * 8 + 4] << 8;
        if (x > 4095 || y > 4095) { s_err++; s_n = 0; return true; }
        s_x[k] = x; s_y[k] = y;
    }
    s_n = n;
    return true;
}

static void vers_ecran(int bx, int by, int *x, int *y)
{
    float u = s_e.echange ? by : bx, v = s_e.echange ? bx : by;
    int px = (int)lroundf(s_e.ax * u + s_e.bx), py = (int)lroundf(s_e.ay * v + s_e.by);
    *x = px < 0 ? 0 : (px > 799 ? 799 : px);
    *y = py < 0 ? 0 : (py > 479 ? 479 : py);
}

int lire(int *x, int *y, int *x2, int *y2)
{
    if (!s_ok) return 0;
    interroger();
    if (s_n >= 1) vers_ecran(s_x[0], s_y[0], x, y);
    if (s_n >= 2) vers_ecran(s_x[1], s_y[1], x2, y2);
    return s_n;
}

int lire_brut(int *x, int *y)
{
    if (!s_ok) return 0;
    interroger();
    if (s_n >= 1) { *x = s_x[0]; *y = s_y[0]; }
    return s_n;
}

// moindres carres sur un axe : cible = a * mesure + b
static bool droite(const int *m, const int *c, int n, float *a, float *b)
{
    double su = 0, sv = 0, suu = 0, suv = 0;
    for (int i = 0; i < n; i++) { su += m[i]; sv += c[i]; suu += (double)m[i] * m[i]; suv += (double)m[i] * c[i]; }
    double d = n * suu - su * su;
    if (d < 1e4) return false;                        // mesures toutes au meme endroit
    *a = (float)((n * suv - su * sv) / d);
    *b = (float)((sv - *a * su) / n);
    return true;
}

bool calculer(const int *bx, const int *by, const int *cx, const int *cy, int n, Etalon *e)
{
    float meilleur = 1e30f;
    bool trouve = false;
    for (int ech = 0; ech < 2; ech++) {
        Etalon t = { MAGIE, ech, 0, 0, 0, 0 };
        if (!droite(ech ? by : bx, cx, n, &t.ax, &t.bx) || !droite(ech ? bx : by, cy, n, &t.ay, &t.by) || !valide(t)) continue;
        float err = 0;
        bool bon = true;
        for (int i = 0; i < n; i++) {
            float u = ech ? by[i] : bx[i], v = ech ? bx[i] : by[i];
            float dx = t.ax * u + t.bx - cx[i], dy = t.ay * v + t.by - cy[i];
            if (dx * dx + dy * dy > 40 * 40) bon = false;   // plus de 40 pixels d'ecart : mauvais appui
            err += dx * dx + dy * dy;
        }
        if (bon && err < meilleur) { meilleur = err; *e = t; trouve = true; }
    }
    return trouve;
}

}  // namespace tac
