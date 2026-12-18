// =====================================================================
// p4_ecran.cpp - voir p4_ecran.h
// Choix de stabilite (repris des essais sur la carte) :
//   - un seul tampon de balayage (num_fbs = 1) gere par le pilote ;
//   - on attend la fin de chaque copie (on_color_trans_done) avant d'en
//     lancer une autre : jamais deux transferts en cours ;
//   - le PPA n'est utilise qu'apres un controle au demarrage (image test
//     comparee pixel par pixel avec la rotation faite par le processeur) ;
//     une erreur du PPA en marche bascule definitivement sur le processeur ;
//   - eclairage eteint tant que la premiere image n'est pas a l'ecran ;
//   - une copie qui n'aboutit pas en 1 s arrete l'ecran (eclairage coupe)
//     au lieu de redemarrer la carte : la radio et le portail continuent.
// =====================================================================
#include <Arduino.h>
#include "p4_ecran.h"
#include "p4_carte.h"
#include "esp_lcd_mipi_dsi.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_ldo_regulator.h"
#include "esp_heap_caps.h"
#include "esp_cache.h"
#include "esp_private/esp_cache_private.h"   // esp_cache_get_alignment (IDF 5.5)
#include "driver/ppa.h"
#include "freertos/semphr.h"
#include "src/lcd/esp_lcd_st7701.h"
#include <string.h>

namespace ecr {

static esp_lcd_panel_handle_t s_dalle = nullptr;
static esp_lcd_panel_io_handle_t s_io = nullptr;
static esp_lcd_dsi_bus_handle_t s_bus = nullptr;
static esp_ldo_channel_handle_t s_ldo = nullptr;
static ppa_client_handle_t s_ppa = nullptr;
static SemaphoreHandle_t s_copie = nullptr;
static uint16_t *s_natif = nullptr;           // image tournee (portrait), alignee pour le cache et le DMA
static uint16_t *s_source = nullptr;          // copie alignee de l'image paysage pour le PPA
static size_t s_octets = 0, s_align = 0;
static bool s_actif = false, s_ppa_ok = false, s_allume = false, s_pwm = false;
static int s_lum = 85;
static uint32_t s_n_ppa = 0, s_n_cpu = 0, s_echecs = 0, s_us_rot = 0, s_us_tx = 0;
static const char *s_panne = "";
// envoi partiel. L'image est decoupee en bandes de 16 lignes ; chaque bande a une empreinte (deux sommes de
// controle 32 bits). Seule la plage de bandes qui a change est tournee et copiee ; rien si l'image est identique.
// Une image complete part quand meme toutes les 2 s (securite) et apres toute erreur.
static const int BANDE = 16, NB_BANDES = p4::ECRAN_H / BANDE;
static uint32_t s_emp_a[NB_BANDES], s_emp_b[NB_BANDES];
static bool s_emp_ok = false;                    // empreintes = image deja a l'ecran
static bool s_ppa_bande = false;                 // le PPA sait tourner une bande (controle au demarrage)
static uint32_t s_t_complet = 0;
static uint32_t s_n_saute = 0, s_n_partiel = 0, s_n_complet = 0, s_lignes = 0;

bool pret() { return s_actif; }

uint16_t *allouer_image()
{
    size_t al = 0;
    if (esp_cache_get_alignment(MALLOC_CAP_SPIRAM | MALLOC_CAP_DMA, &al) != ESP_OK || !al) al = 64;
    size_t n = ((size_t)p4::ECRAN_L * p4::ECRAN_H * 2 + al - 1) / al * al;
    uint16_t *p = (uint16_t *)heap_caps_aligned_alloc(al, n, MALLOC_CAP_SPIRAM | MALLOC_CAP_DMA);
    if (p) memset(p, 0, n);
    return p;
}
bool ppa_actif() { return s_ppa_ok; }
uint32_t images_ppa() { return s_n_ppa; }
uint32_t images_cpu() { return s_n_cpu; }
uint32_t echecs() { return s_echecs; }
uint32_t us_rotation() { return s_us_rot; }
uint32_t us_transfert() { return s_us_tx; }
const char *panne() { return s_panne; }

static bool IRAM_ATTR copie_finie(esp_lcd_panel_handle_t, esp_lcd_dpi_panel_event_data_t *, void *ctx)
{
    BaseType_t reveil = pdFALSE;
    xSemaphoreGiveFromISR((SemaphoreHandle_t)ctx, &reveil);
    return reveil == pdTRUE;
}

static bool ok(esp_err_t e, const char *quoi)
{
    if (e != ESP_OK) Serial.printf("[ECRAN] %s : %s\n", quoi, esp_err_to_name(e));
    return e == ESP_OK;
}

// paysage (x, y) -> portrait (479 - y, x) : meme sens que la rotation 270 degres du PPA
static void tourner_cpu(const uint16_t *src, uint16_t *dst)
{
    const int L = p4::ECRAN_L, H = p4::ECRAN_H;
    for (int by = 0; by < H; by += 16)                 // par carres de 16 : moins de defauts de cache PSRAM
        for (int bx = 0; bx < L; bx += 16)
            for (int y = by; y < by + 16 && y < H; y++) {
                const uint16_t *s = src + y * L;
                uint16_t *d = dst + (H - 1 - y);
                for (int x = bx; x < bx + 16 && x < L; x++) d[x * H] = s[x];
            }
}

static esp_err_t tourner_ppa(const uint16_t *src)
{
    esp_err_t e = esp_cache_msync((void *)src, s_octets, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
    if (e != ESP_OK) return e;
    ppa_srm_oper_config_t c = {};
    c.in.buffer = src;
    c.in.pic_w = c.in.block_w = p4::ECRAN_L;
    c.in.pic_h = c.in.block_h = p4::ECRAN_H;
    c.in.srm_cm = PPA_SRM_COLOR_MODE_RGB565;
    c.out.buffer = s_natif;
    c.out.buffer_size = s_octets;
    c.out.pic_w = p4::NATIF_L;
    c.out.pic_h = p4::NATIF_H;
    c.out.srm_cm = PPA_SRM_COLOR_MODE_RGB565;
    c.rotation_angle = PPA_SRM_ROTATION_ANGLE_270;
    c.scale_x = c.scale_y = 1.0f;
    c.mode = PPA_TRANS_MODE_BLOCKING;
    e = ppa_do_scale_rotate_mirror(s_ppa, &c);
    if (e != ESP_OK) return e;
    return esp_cache_msync(s_natif, s_octets, ESP_CACHE_MSYNC_FLAG_DIR_M2C);
}

// bande [y0, y1) de l'image paysage, tournee dans s_natif SANS trou (largeur y1 - y0, hauteur 800) :
// c'est exactement le rectangle (480 - y1, 0) - (480 - y0, 800) de la dalle.
static void bande_cpu(const uint16_t *src, int y0, int y1)
{
    const int L = p4::ECRAN_L, bh = y1 - y0;
    for (int bx = 0; bx < L; bx += 16)
        for (int y = y0; y < y1; y++) {
            const uint16_t *s = src + y * L;
            uint16_t *d = s_natif + (y1 - 1 - y);
            for (int x = bx; x < bx + 16 && x < L; x++) d[x * bh] = s[x];
        }
}

static esp_err_t bande_ppa(const uint16_t *src, int y0, int y1, bool sync_src)
{
    esp_err_t e = ESP_OK;
    if (sync_src) e = esp_cache_msync((void *)src, s_octets, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
    if (e != ESP_OK) return e;
    const int bh = y1 - y0;
    ppa_srm_oper_config_t c = {};
    c.in.buffer = src;
    c.in.pic_w = p4::ECRAN_L;
    c.in.pic_h = p4::ECRAN_H;
    c.in.block_w = p4::ECRAN_L;
    c.in.block_h = bh;
    c.in.block_offset_x = 0;
    c.in.block_offset_y = y0;
    c.in.srm_cm = PPA_SRM_COLOR_MODE_RGB565;
    c.out.buffer = s_natif;
    c.out.buffer_size = s_octets;
    c.out.pic_w = bh;
    c.out.pic_h = p4::NATIF_H;
    c.out.block_offset_x = 0;
    c.out.block_offset_y = 0;
    c.out.srm_cm = PPA_SRM_COLOR_MODE_RGB565;
    c.rotation_angle = PPA_SRM_ROTATION_ANGLE_270;
    c.scale_x = c.scale_y = 1.0f;
    c.mode = PPA_TRANS_MODE_BLOCKING;
    e = ppa_do_scale_rotate_mirror(s_ppa, &c);
    if (e != ESP_OK) return e;
    size_t n = (size_t)bh * p4::NATIF_H * 2;
    n = (n + s_align - 1) / s_align * s_align;
    return esp_cache_msync(s_natif, n, ESP_CACHE_MSYNC_FLAG_DIR_M2C);
}

// empreintes des bandes ; renvoie la plage [b0, b1) des bandes changees (b0 == b1 : rien)
static void empreintes(const uint16_t *img, int *b0, int *b1)
{
    int prem = NB_BANDES, dern = -1;
    const uint32_t *w = (const uint32_t *)img;
    const int MOTS = p4::ECRAN_L * BANDE / 2;
    for (int b = 0; b < NB_BANDES; b++) {
        uint32_t ha = 2166136261u, hb = 0x9E3779B9u;
        const uint32_t *p = w + b * MOTS;
        for (int i = 0; i < MOTS; i++) {
            uint32_t v = p[i];
            ha = (ha ^ v) * 16777619u;
            hb = (hb + v) * 2654435761u + (hb >> 15);
        }
        if (!s_emp_ok || ha != s_emp_a[b] || hb != s_emp_b[b]) {
            if (b < prem) prem = b;
            dern = b;
        }
        s_emp_a[b] = ha; s_emp_b[b] = hb;
    }
    if (dern < 0) { *b0 = *b1 = 0; return; }
    *b0 = prem; *b1 = dern + 1;
}

// image test non symetrique : le PPA doit donner exactement la meme chose que le processeur
static void controler_ppa()
{
    s_ppa_ok = false;
    if (!s_ppa) return;
    const int L = p4::ECRAN_L, H = p4::ECRAN_H;
    for (int y = 0; y < H; y++)
        for (int x = 0; x < L; x++) s_source[y * L + x] = (uint16_t)((x * 173u) ^ (y * 313u) ^ (x * y));
    memset(s_natif, 0, s_octets);
    uint32_t t = micros();
    esp_err_t e = tourner_ppa(s_source);
    uint32_t us = micros() - t;
    if (e != ESP_OK) { ok(e, "controle du PPA"); return; }
    uint32_t faux = 0;
    for (int y = 0; y < H; y++)
        for (int x = 0; x < L; x++)
            if (s_natif[x * H + (H - 1 - y)] != s_source[y * L + x]) faux++;
    s_ppa_ok = faux == 0;
    Serial.printf("[ECRAN] controle du PPA : %u pixels differents sur %u, %u us -> %s\n",
                  (unsigned)faux, (unsigned)(L * H), (unsigned)us, s_ppa_ok ? "PPA utilise" : "rotation par le processeur");
    // meme controle pour une bande (lignes 96 a 160) : sinon les bandes sont tournees par le processeur
    s_ppa_bande = false;
    if (!s_ppa_ok) return;
    const int y0 = 96, y1 = 160, bh = y1 - y0;
    memset(s_natif, 0, s_octets);
    e = bande_ppa(s_source, y0, y1, true);
    if (e != ESP_OK) { Serial.printf("[ECRAN] bande par le PPA refusee (%s) : bandes par le processeur\n", esp_err_to_name(e)); return; }
    faux = 0;
    for (int y = y0; y < y1; y++)
        for (int x = 0; x < L; x++)
            if (s_natif[x * bh + (y1 - 1 - y)] != s_source[y * L + x]) faux++;
    s_ppa_bande = faux == 0;
    Serial.printf("[ECRAN] controle d'une bande par le PPA : %u pixels differents -> %s\n", (unsigned)faux,
                  s_ppa_bande ? "bandes par le PPA" : "bandes par le processeur");
}

static void arreter(const char *pourquoi)
{
    s_panne = pourquoi;
    s_echecs++;
    s_actif = false;
    if (s_pwm) { ledcDetach(p4::LCD_BL); s_pwm = false; }
    pinMode(p4::LCD_BL, OUTPUT);
    digitalWrite(p4::LCD_BL, LOW);
    Serial.printf("[ECRAN] ARRET (%s) : eclairage coupe ; la radio et le portail continuent, un RESET relance l'ecran\n", pourquoi);
}

bool init()
{
    pinMode(p4::LCD_BL, OUTPUT);
    digitalWrite(p4::LCD_BL, LOW);                       // noir tant qu'aucune image n'est prete
    const uint32_t caps = MALLOC_CAP_SPIRAM | MALLOC_CAP_DMA;
    if (!ok(esp_cache_get_alignment(caps, &s_align), "alignement du cache") || !s_align) return false;
    size_t brut = (size_t)p4::ECRAN_L * p4::ECRAN_H * 2;
    s_octets = (brut + s_align - 1) / s_align * s_align;
    s_natif = (uint16_t *)heap_caps_aligned_alloc(s_align, s_octets, caps);
    s_source = (uint16_t *)heap_caps_aligned_alloc(s_align, s_octets, caps);
    s_copie = xSemaphoreCreateBinary();
    if (!s_natif || !s_source || !s_copie) { Serial.println("[ECRAN] memoire PSRAM insuffisante"); return false; }
    memset(s_natif, 0, s_octets);

    esp_ldo_channel_config_t ldo = {};
    ldo.chan_id = p4::DSI_LDO_CANAL;
    ldo.voltage_mv = p4::DSI_LDO_MV;
    if (!ok(esp_ldo_acquire_channel(&ldo, &s_ldo), "LDO du PHY MIPI 2,5 V")) return false;
    esp_lcd_dsi_bus_config_t bc = ST7701_PANEL_BUS_DSI_2CH_CONFIG();
    if (!ok(esp_lcd_new_dsi_bus(&bc, &s_bus), "bus DSI")) return false;
    esp_lcd_dbi_io_config_t dc = ST7701_PANEL_IO_DBI_CONFIG();
    if (!ok(esp_lcd_new_panel_io_dbi(s_bus, &dc, &s_io), "commandes DBI")) return false;
    esp_lcd_dpi_panel_config_t dpi = ST7701_480_360_PANEL_60HZ_DPI_CONFIG(LCD_COLOR_PIXEL_FORMAT_RGB565);
    dpi.num_fbs = 1;
    st7701_vendor_config_t vendeur = {};
    vendeur.mipi_config.dsi_bus = s_bus;
    vendeur.mipi_config.dpi_config = &dpi;
    vendeur.flags.use_mipi_interface = 1;
    esp_lcd_panel_dev_config_t pc = {};
    pc.reset_gpio_num = p4::LCD_RST;
    pc.rgb_ele_order = LCD_RGB_ELEMENT_ORDER_RGB;
    pc.bits_per_pixel = 16;
    pc.vendor_config = &vendeur;
    if (!ok(esp_lcd_new_panel_st7701(s_io, &pc, &s_dalle), "creation ST7701")) return false;
    if (!ok(esp_lcd_panel_reset(s_dalle), "reset de la dalle")) return false;
    if (!ok(esp_lcd_panel_init(s_dalle), "init de la dalle")) return false;
    esp_lcd_dpi_panel_event_callbacks_t cb = {};
    cb.on_color_trans_done = copie_finie;
    if (!ok(esp_lcd_dpi_panel_register_event_callbacks(s_dalle, &cb, s_copie), "fin de copie DMA")) return false;
    ppa_client_config_t pcfg = {};
    pcfg.oper_type = PPA_OPERATION_SRM;
    if (!ok(ppa_register_client(&pcfg, &s_ppa), "client PPA")) s_ppa = nullptr;
    controler_ppa();
    s_actif = true;
    Serial.printf("[ECRAN] ST7701S MIPI-DSI 2 voies, 480 x 800 affiche en 800 x 480, PPA %s\n", s_ppa_ok ? "oui" : "non");
    return true;
}

static void eclairer()
{
    if (!s_pwm) {
        if (!ledcAttach(p4::LCD_BL, 5000, 8)) {             // pas de MLI : plein eclairage
            pinMode(p4::LCD_BL, OUTPUT);
            digitalWrite(p4::LCD_BL, HIGH);
            return;
        }
        s_pwm = true;
    }
    ledcWrite(p4::LCD_BL, s_lum * 255 / 100);
}

void luminosite(int pct)
{
    s_lum = pct < 5 ? 5 : (pct > 100 ? 100 : pct);
    if (s_actif && s_allume) eclairer();
}

static bool copier(int x0, int x1)                     // colonnes [x0, x1) de la dalle (portrait), s_natif tasse
{
    xSemaphoreTake(s_copie, 0);                          // pas de signal ancien
    uint32_t t1 = micros();
    esp_err_t e = esp_lcd_panel_draw_bitmap(s_dalle, x0, 0, x1, p4::NATIF_H, s_natif);
    bool fini = e == ESP_OK && xSemaphoreTake(s_copie, pdMS_TO_TICKS(1000)) == pdTRUE;
    s_us_tx = micros() - t1;
    if (!fini) { arreter(e == ESP_OK ? "copie DMA sans fin" : "copie DMA refusee"); return false; }
    return true;
}

static bool presenter_complet(const uint16_t *img)
{
    uint32_t t0 = micros();
    bool fait = false;
    if (s_ppa_ok) {
        // le PPA lit par DMA : image alignee sur le cache (sinon copie alignee)
        const uint16_t *src = img;
        if ((uintptr_t)img % s_align) { memcpy(s_source, img, (size_t)p4::ECRAN_L * p4::ECRAN_H * 2); src = s_source; }
        esp_err_t e = tourner_ppa(src);
        if (e == ESP_OK) { fait = true; s_n_ppa++; }
        else {
            s_ppa_ok = false; s_ppa_bande = false;
            Serial.printf("[ECRAN] erreur du PPA (%s) : rotation par le processeur jusqu'au prochain demarrage\n", esp_err_to_name(e));
        }
    }
    if (!fait) {
        tourner_cpu(img, s_natif);
        if (esp_cache_msync(s_natif, s_octets, ESP_CACHE_MSYNC_FLAG_DIR_C2M) != ESP_OK) { arreter("synchronisation du cache"); return false; }
        s_n_cpu++;
    }
    s_us_rot = micros() - t0;
    return copier(0, p4::NATIF_L);
}

bool presenter(const uint16_t *img)
{
    if (!s_actif || !img) return false;
    int b0 = 0, b1 = NB_BANDES;
    empreintes(img, &b0, &b1);
    uint32_t t = millis();
    bool complet = !s_emp_ok || !s_allume || t - s_t_complet > 2000 || (b1 - b0) * BANDE > p4::ECRAN_H * 3 / 4;
    if (!complet && b0 == b1) { s_n_saute++; return true; }      // rien n'a change : rien a envoyer
    bool ok_envoi;
    if (complet) {
        ok_envoi = presenter_complet(img);
        if (ok_envoi) { s_t_complet = t; s_n_complet++; s_lignes += p4::ECRAN_H; }
    } else {
        const int y0 = b0 * BANDE, y1 = b1 * BANDE;
        uint32_t t0 = micros();
        bool fait = false;
        if (s_ppa_bande && (uintptr_t)img % s_align == 0) {
            esp_err_t e = bande_ppa(img, y0, y1, true);
            if (e == ESP_OK) { fait = true; s_n_ppa++; }
            else {
                s_ppa_bande = false;
                Serial.printf("[ECRAN] erreur du PPA sur une bande (%s) : bandes par le processeur\n", esp_err_to_name(e));
            }
        }
        if (!fait) {
            bande_cpu(img, y0, y1);
            size_t n = (size_t)(y1 - y0) * p4::NATIF_H * 2;
            n = (n + s_align - 1) / s_align * s_align;
            if (esp_cache_msync(s_natif, n, ESP_CACHE_MSYNC_FLAG_DIR_C2M) != ESP_OK) { arreter("synchronisation du cache"); return false; }
            s_n_cpu++;
        }
        s_us_rot = micros() - t0;
        ok_envoi = copier(p4::ECRAN_H - y1, p4::ECRAN_H - y0);
        if (ok_envoi) { s_n_partiel++; s_lignes += y1 - y0; }
    }
    s_emp_ok = ok_envoi;                                 // erreur : la prochaine image repart entiere
    if (!ok_envoi) return false;
    if (!s_allume) { s_allume = true; eclairer(); }
    return true;
}

void bilan_envoi(uint32_t *sautees, uint32_t *partielles, uint32_t *completes, uint32_t *lignes)
{
    *sautees = s_n_saute; *partielles = s_n_partiel; *completes = s_n_complet; *lignes = s_lignes;
}

}  // namespace ecr
