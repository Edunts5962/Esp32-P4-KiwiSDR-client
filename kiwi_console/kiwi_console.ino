// =====================================================================
// kiwi_console.ino - client KiwiSDR autonome (version : KIWI_VERSION dans reglages.h)
// Carte : GUITION JC4880P443C_I_W
//   ESP32-P4 + ESP32-C6 (Wi-Fi par ESP-Hosted SDIO), ecran MIPI-DSI ST7701S
//   480 x 800 affiche en paysage 800 x 480, tactile GT911, codec ES8311,
//   microSD (SDMMC emplacement 0, 10 MHz).
// Fonctions : celles de la version ESP32-S3 (ES3C28P) v0.18.1, ecrans
// recalcules pour 800 x 480 (repere logique 400 x 240, tout dessine a la
// resolution physique), plus les copies d'ecran JPEG (p4_capture).
//
// Architecture (deux coeurs) :
//   - coeur 0 : "audio" (I2S 48 kHz, prio 6), "reseau" (Wi-Fi, WebSocket SND + W/F,
//               portail web port 80), taches de telechargement a la demande ;
//   - coeur 1 : loop() lit le tactile et dessine l'image suivante ; "ecran"
//               (rotation PPA + DMA vers la dalle) ; "moteur" (decodeurs, WAV) ;
//               "ft8" ; "capture" (encodeur JPEG materiel) ; "galerie" (port 8080).
//
// Regles de la carte (a ne pas changer sans accord) : coeur Arduino esp32 3.3.10
// (puce postv3), bibliotheque GPT_KiwiHostedGuard_R16, pas de reflash du C6, seuils
// DMA 24576 / 16384 octets, pas d'effacement NVS, pas de formatage SD automatique.
// Broches du C6 (18, 19, 14-17, reset 54) reservees a ESP-Hosted.
//
// Fichiers propres a la carte P4 :
//   p4_carte.h         broches et constantes
//   p4_ecran.*         ST7701S MIPI-DSI, rotation PPA (secours processeur)
//   p4_tactile.*       GT911 (interrogation I2C, etalonnage 5 points)
//   p4_capture.*       copies d'ecran JPEG, galerie web, archive ZIP (zip_flux.h)
//   src/lcd/           pilote ST7701 (Espressif, Apache 2.0)
// Les autres fichiers viennent de la version ESP32-S3 (voir README.md).
//
// Reglages Arduino IDE : voir CONFIG_ARDUINO_IDE.txt (carte ESP32P4 Dev Module,
// puce postv3, PSRAM activee, Flash 16 Mo QIO 80 MHz, partitions.csv du croquis).
// =====================================================================

#include <Arduino.h>
// Ordre important : FS.h doit etre inclus AVANT TFT_eSPI. Si SMOOTH_FONT est actif
// dans User_Setup.h, TFT_eSPI definit FS_NO_GLOBALS et WebServer ne compile plus.
#include <FS.h>
#include <SD_MMC.h>
#include <WiFi.h>
#include <WebServer.h>
#include <HTTPClient.h>
#include <WiFiClientSecure.h>
#include <Preferences.h>
#include "nvs.h"
#include "ws_client.h"
#include <time.h>
#include "esp_heap_caps.h"
#include "esp_memory_utils.h"
#include "esp_timer.h"
#include "mbedtls/platform.h"
#include "driver/i2c_master.h"
#include "driver/i2s_std.h"
#include "p4_carte.h"
#include "p4_ecran.h"
#include "p4_tactile.h"
#include "p4_capture.h"
#include <GPT_KiwiHostedGuard_R16.h>
#if __has_include("WiFiSecrets.h")
#include "WiFiSecrets.h"                 // facultatif : reseau par defaut (jamais affiche)
#endif
#include "gfx.h"
#include "interface.h"
#include "kiwi.h"
#include "audio.h"
#include "cascade.h"
#include "serveurs.h"
#include "stations.h"
#include "fm.h"
#include "fmliste.h"
#include "owrxliste.h"
#include "vhf.h"
#include "geo.h"
#include "quoi.h"
#include "decodeurs.h"
#include "ft8.h"
#include "webradio.h"
#include "moteur.h"
#include "reglages.h"
#include "portail.h"
#include "plateforme.h"

// ---------------- Broches : p4_carte.h --------------------------------------
#define PA_PIN         p4::PA          // ampli du haut-parleur
#define ES8311_ADR     p4::ES8311_ADR
static bool dma_ok();
// fin d'une tache lancee par lancer_ps() (ps != NULL : pile en PSRAM, creee "WithCaps")
static void fin_tache(void *ps) { if (ps) vTaskDeleteWithCaps(NULL); else vTaskDelete(NULL); }
static void diag_p4();
static void trace_dma(const char *etape);
#define CH             240             // trames I2S par passage (5 ms a 48 kHz)

#define AP_NOM         "KiwiSDR-P4"
#define AP_MDP         "kiwisdr123"


// =========================================================================
// Plateforme (voir plateforme.h)
// =========================================================================
static bool s_sd_ok = false;
static Preferences s_prefs;

// ---- moniteur serie : chaque ligne commence par le temps ecoule depuis le demarrage ("  83.4 s") ----
// le journal ne doit jamais bloquer la carte. Avec le port USB natif de l'ESP32-S3 ("USB CDC On Boot"),
// quand la carte est branchee a un PC qui ne lit pas le port (moniteur serie ferme), le pilote attendait jusqu'a
// 2 s par caractere ; on envoyait caractere par caractere : une ligne pouvait bloquer la tache reseau (son,
// waterfall) de longues secondes, et le demarrage attendait l'ouverture du moniteur (53 s constatees).
// Maintenant : chaque morceau de texte part d'un seul bloc, un verrou evite que deux taches melangent leurs lignes,
// et l'attente du pilote est limitee (voir setup). Si personne ne lit, les lignes sont perdues, la radio continue.
class JournalSerie : public Print {
    bool debut = true;
    SemaphoreHandle_t verrou = nullptr;
    char tampon[256];
    size_t n = 0;
    void vider() { if (n) { Serial.write((const uint8_t *)tampon, n); n = 0; } }
    void mettre(char c) { if (n == sizeof tampon) vider(); tampon[n++] = c; }
public:
    void init() { if (!verrou) verrou = xSemaphoreCreateMutex(); }
    size_t write(uint8_t c) override { return write(&c, 1); }
    size_t write(const uint8_t *b, size_t l) override
    {
        if (verrou && xSemaphoreTake(verrou, pdMS_TO_TICKS(50)) != pdTRUE) return l;   // une autre tache ecrit : ligne perdue
        for (size_t i = 0; i < l; i++) {
            char c = (char)b[i];
            if (debut && c != '\n' && c != '\r') {
                char p[16];
                int k = snprintf(p, sizeof p, "%7.1f s ", millis() / 1000.0);
                for (int j = 0; j < k; j++) mettre(p[j]);
                debut = false;
            }
            mettre(c);
            if (c == '\n') debut = true;
        }
        vider();
        if (verrou) xSemaphoreGive(verrou);
        return l;
    }
};
static JournalSerie LOG;

// pourquoi la carte a (re)demarre
static char s_raison[48] = "";
static bool s_plantage = false;                 // le demarrage precedent s'est termine par une panne du programme
static void lire_raison()
{
    const char *t = "inconnue";
    switch (esp_reset_reason()) {
    case ESP_RST_POWERON: t = "mise sous tension"; break;
    case ESP_RST_EXT: t = "bouton RESET"; break;
    case ESP_RST_SW: t = "redémarrage demandé"; break;
    case ESP_RST_PANIC: t = "plantage du programme"; s_plantage = true; break;
    case ESP_RST_INT_WDT: t = "chien de garde (interruptions)"; s_plantage = true; break;
    case ESP_RST_TASK_WDT: t = "chien de garde (tâche bloquée)"; s_plantage = true; break;
    case ESP_RST_WDT: t = "chien de garde"; s_plantage = true; break;
    case ESP_RST_BROWNOUT: t = "alimentation trop faible"; break;
    case ESP_RST_DEEPSLEEP: t = "réveil"; break;
    case ESP_RST_USB: t = "port USB (moniteur série ou téléversement)"; break;
    case ESP_RST_JTAG: t = "JTAG"; break;
    default: break;
    }
    snprintf(s_raison, sizeof s_raison, "%s", t);
}
const char *plat_raison_demarrage() { return s_raison; }

// =========================================================================
// "boite noire". Chaque tache note son etape et l'heure ; la zone n'est pas effacee au
// redemarrage (__NOINIT_ATTR : memoire interne, gardee sauf coupure de courant). Apres un plantage ou un
// chien de garde, setup() affiche ce que faisait chaque tache juste avant.
// =========================================================================
enum { BN_LOOP = 0, BN_ECRAN, BN_RESEAU, BN_AUDIO, BN_MOTEUR, BN_FT8, BN_MONITEUR, BN_NB };
static const char *const BN_NOMS[BN_NB] = { "interface (loop, coeur 1)", "ecran (PPA + DMA, coeur 1)", "reseau (coeur 0)",
                                            "audio (coeur 0)", "moteur (coeur 1)", "ft8 (coeur 1)", "moniteur (coeur 1)" };
static const char *const BN_ETAPES[BN_NB][9] = {
    { "-", "tactile", "dessin de l'image", "attente de l'ecran", "envoi direct", "", "", "", "" },
    { "-", "attente d'une image", "rotation PPA et envoi DSI", "", "", "", "", "", "" },
    { "-", "WiFi", "connexions", "reception WebSocket", "protocole (tic, envoi)", "FM-DX", "taches et listes", "page web", "pause" },
    { "-", "preparation du son", "envoi I2S au codec", "", "", "", "", "", "" },
    { "-", "decodeurs / enregistrement", "pause", "", "", "", "", "", "" },
    { "-", "pause", "decodage", "", "", "", "", "", "" },
    { "-", "mesure", "pause", "", "", "", "", "", "" },
};
static const uint32_t BN_MAGIE = 0x4B42E004;
struct BoiteNoire {
    uint32_t magie;
    uint32_t t_mesure;                 // derniere mesure du moniteur (millis)
    uint32_t t[BN_NB];                 // heure de la derniere etape de chaque tache
    uint8_t etape[BN_NB];
    uint8_t ecran;                     // ecran affiche (ui::numero_ecran)
    int8_t cpu[2];
    char tache[2][16];
    uint32_t ram_libre;
    uint32_t son, wf;                  // totaux de paquets de son et de trames de waterfall
};
__NOINIT_ATTR static BoiteNoire s_bn;
static bool s_bn_ok = false;           // remise a zero faite (setup) : on peut ecrire
static inline void bn(int t, uint8_t e)
{
    if (!s_bn_ok) return;
    s_bn.etape[t] = e;
    s_bn.t[t] = millis();
}
static void bn_rapport()
{
    if (s_bn.magie == BN_MAGIE && s_plantage) {
        uint32_t ref = s_bn.t_mesure;
        for (int i = 0; i < BN_NB; i++) if (s_bn.t[i] > ref && s_bn.t[i] < 0x7FFFFFFF) ref = s_bn.t[i];
        LOG.printf("[KIWI] Boite noire : la carte s'est arretee vers %.1f s apres son demarrage precedent, ecran %s\n",
                   ref / 1000.0, ui::nom_ecran(s_bn.ecran));
        int pire = -1;
        uint32_t pire_age = 0;
        for (int i = 0; i < BN_NB; i++) {
            uint8_t e = s_bn.etape[i] < 9 ? s_bn.etape[i] : 0;
            if (!e) { LOG.printf("[KIWI]   %-26s : pas lancee\n", BN_NOMS[i]); continue; }
            uint32_t age = ref >= s_bn.t[i] ? ref - s_bn.t[i] : 0;
            LOG.printf("[KIWI]   %-26s : %s, depuis %.1f s\n", BN_NOMS[i], BN_ETAPES[i][e], age / 1000.0);
            bool longue = (i == BN_FT8 && e == 2) || (i == BN_MOTEUR && e == 2) || (i == BN_LOOP && e == 3);   // attentes normales
            if (!longue && age > pire_age) { pire_age = age; pire = i; }
        }
        if (pire >= 0 && pire_age > 2000)
            LOG.printf("[KIWI]   -> tache arretee la premiere : %s (%s)\n", BN_NOMS[pire], BN_ETAPES[pire][s_bn.etape[pire] < 9 ? s_bn.etape[pire] : 0]);
        LOG.printf("[KIWI]   derniere mesure : coeur 0 %d %% (%.15s), coeur 1 %d %% (%.15s), memoire interne libre %u o, son %u paquets, waterfall %u trames\n",
                   s_bn.cpu[0], s_bn.tache[0], s_bn.cpu[1], s_bn.tache[1], (unsigned)s_bn.ram_libre, (unsigned)s_bn.son, (unsigned)s_bn.wf);
    }
    memset(&s_bn, 0, sizeof s_bn);
    s_bn.magie = BN_MAGIE;
    s_bn_ok = true;
}
static volatile bool s_etalonner = false;

uint32_t plat_ms() { return millis(); }
void plat_journal(const char *canal, const char *nom, const char *valeur)
{
    LOG.printf("[KIWI] %s %s=%.60s\n", canal, nom, valeur ? valeur : "");
}
void plat_luminosite(int pct) { ecr::luminosite(pct); }
bool plat_sd() { return s_sd_ok; }
void plat_etalonner() { s_etalonner = true; }

bool plat_nvs_lire(const char *cle, void *buf, size_t n)
{
    if (s_prefs.getBytesLength(cle) != n) return false;
    return s_prefs.getBytes(cle, buf, n) == n;
}

// memoire des reglages (NVS, 20 Ko) : la S3 s'est remplie sans le dire (le recepteur choisi
// n'etait plus retenu). Ici : (1) rien n'est ecrit si le contenu enregistre est deja le meme (moins d'usure, moins de
// pages consommees) ; (2) le resultat de putBytes est verifie : un refus est compte, part dans le journal avec le nom
// de la cle et s'affiche a l'ecran ; (3) une taille 0 efface la cle (putBytes n'ecrit rien pour 0 octet : l'ancienne
// liste revenait au demarrage). La comparaison lit l'ancien contenu dans un tampon PSRAM (rien en memoire DMA).
// Appelee seulement depuis des taches a pile interne (loop, reseau) : l'ecriture en flash coupe le cache.
static volatile uint32_t s_nvs_echecs = 0;
static void ps_tas_pret();
uint32_t plat_nvs_echecs() { return s_nvs_echecs; }
void plat_nvs_effacer(const char *cle) { if (s_prefs.isKey(cle)) s_prefs.remove(cle); }
bool plat_nvs_ecrire(const char *cle, const void *buf, size_t n)
{
    if (!n) { plat_nvs_effacer(cle); return true; }
    if (s_prefs.isKey(cle) && s_prefs.getBytesLength(cle) == n) {
        ps_tas_pret();
        uint8_t *a = (uint8_t *)heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);   // PSRAM seulement : sinon on ecrit sans comparer
        if (a) {
            bool pareil = s_prefs.getBytes(cle, a, n) == n && !memcmp(a, buf, n);
            heap_caps_free(a);
            if (pareil) return true;
        }
    }
    if (s_prefs.putBytes(cle, buf, n) == n) return true;
    s_nvs_echecs++;
    LOG.printf("[KIWI] Memoire des reglages pleine : cle \"%s\" (%u o) non enregistree\n", cle, (unsigned)n);
    return false;
}
bool plat_nvs_bilan(uint32_t *utilisees, uint32_t *disponibles, uint32_t *total)
{
    nvs_stats_t st;
    if (nvs_get_stats(NULL, &st) != ESP_OK) return false;
    if (utilisees) *utilisees = st.used_entries;
    if (disponibles) *disponibles = st.available_entries;
    if (total) *total = st.total_entries;
    return true;
}
// au demarrage, la place vraiment disponible (available_entries : la NVS garde toujours une
// page de 126 places pour se reorganiser, free_entries la compte quand meme). S'il reste moins d'une page, l'ancienne
// copie de configuration de la pile Wi-Fi (espace "nvs.net80211") est effacee si elle existe : ouverte d'abord en
// lecture pour ne pas la creer. Sur la P4 le Wi-Fi est sur le C6 (ESP-Hosted, le coeur Arduino force deja
// nvs_enable = false) : cet espace n'existe normalement pas ici. Le reseau de la carte (espace "kiwi") est conserve.
static void nvs_bilan()
{
    uint32_t u = 0, d = 0, t = 0;
    if (!plat_nvs_bilan(&u, &d, &t) || !t) { LOG.println("[KIWI] Memoire des reglages : bilan impossible"); return; }
    LOG.printf("[KIWI] Memoire des reglages : %u %% occupee, %u places disponibles sur %u\n", (unsigned)(u * 100 / t), (unsigned)d, (unsigned)t);
    if (d >= 126) return;
    nvs_handle_t h;
    if (nvs_open("nvs.net80211", NVS_READONLY, &h) != ESP_OK) { LOG.println("[KIWI] Memoire des reglages presque pleine (pas de copie Wi-Fi a effacer)"); return; }
    nvs_close(h);
    if (nvs_open("nvs.net80211", NVS_READWRITE, &h) == ESP_OK) {
        bool ok = nvs_erase_all(h) == ESP_OK && nvs_commit(h) == ESP_OK;
        nvs_close(h);
        plat_nvs_bilan(&u, &d, &t);
        LOG.printf("[KIWI] Ancienne copie Wi-Fi (nvs.net80211) effacee : %s ; %u places disponibles\n", ok ? "oui" : "NON", (unsigned)d);
    }
}
size_t plat_nvs_taille(const char *cle) { return s_prefs.isKey(cle) ? s_prefs.getBytesLength(cle) : 0; }

void plat_ampli(bool actif_bas) { digitalWrite(PA_PIN, actif_bas ? LOW : HIGH); }

uint64_t plat_epoch_ms()
{
    struct timeval tv;
    gettimeofday(&tv, nullptr);
    return tv.tv_sec > 1700000000 ? (uint64_t)tv.tv_sec * 1000 + tv.tv_usec / 1000 : 0;
}

uint32_t plat_epoch()
{
    time_t t = time(nullptr);
    return t > 1700000000 ? (uint32_t)t : 0;       // avant la mise a l'heure par le reseau : inconnue
}

void plat_horodatage(char *s, size_t n)
{
    time_t t = time(nullptr);
    struct tm tm;
    localtime_r(&t, &tm);
    if (tm.tm_year + 1900 >= 2024) strftime(s, n, "%Y%m%d-%H%M%S", &tm);
    else snprintf(s, n, "boot%lu", (unsigned long)(millis() / 1000));
}

// ---- fichiers (utilises seulement par la tache moteur) ----
static fs::File s_fichier;

bool plat_fichier_ouvrir(const char *chemin)
{
    if (!s_sd_ok) return false;
    if (!SD_MMC.exists("/kiwi")) SD_MMC.mkdir("/kiwi");
    s_fichier = SD_MMC.open(chemin, FILE_WRITE);
    return (bool)s_fichier;
}

bool plat_fichier_ecrire(const void *d, size_t n)
{
    if (!s_fichier) return false;
    return s_fichier.write((const uint8_t *)d, n) == n;
}

bool plat_fichier_ecrire_a(size_t pos, const void *d, size_t n)
{
    if (!s_fichier) return false;
    size_t fin = s_fichier.position();
    if (!s_fichier.seek(pos)) return false;
    bool ok = s_fichier.write((const uint8_t *)d, n) == n;
    s_fichier.seek(fin);
    return ok;
}

void plat_fichier_fermer()
{
    if (s_fichier) s_fichier.close();
}

// mbedTLS (connexions https) : tout va en PSRAM (petits blocs compris : sinon, les blocs de moins de
// 2 Ko resteraient en memoire interne, plusieurs Ko par connexion pris sur la reserve DMA du Wi-Fi).
// Le chiffrement ne fait pas de DMA : la PSRAM (avec le cache L2 du P4) lui suffit. Secours : memoire interne.
static void *tls_calloc(size_t n, size_t t)
{
    void *p = heap_caps_calloc(n, t, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!p) p = heap_caps_calloc(n, t, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    return p;
}
static void tls_free(void *p) { heap_caps_free(p); }

void plat_free_ps(void *p) { heap_caps_free(p); }   // PSRAM ou memoire interne : heap_caps_free sait

// Les grands tableaux PS_TAB sont reserves par les constructeurs globaux, AVANT initArduino() qui ajoute la
// PSRAM au tas (psramAddToHeap) : sans precaution, ils tomberaient en memoire interne (journal de la carte :
// « Tableaux de travail en PSRAM : NON »). On ajoute la PSRAM au tas des le premier besoin ; l'appel suivant
// d'initArduino est refuse proprement par le tas (zone deja enregistree), sans autre effet.
static uint32_t s_dessin_us = 0, s_dessin_max = 0;   // temps de dessin (moyenne glissante, maximum)
static int s_ps_tot = -1;                 // -1 : pas essaye ; 0 : echec ; 1 : PSRAM ajoutee en avance ; 2 : deja la
static volatile uint32_t s_ps_repli = 0, s_ps_repli_taille = 0;   // allocations PSRAM refusees (prises en interne)
static TaskHandle_t s_h_reseau = nullptr, s_h_audio = nullptr, s_h_loop = nullptr;   // piles internes surveillees
static void ps_tas_pret()
{
    if (s_ps_tot >= 0) return;
    if (heap_caps_get_total_size(MALLOC_CAP_SPIRAM) > 0) { s_ps_tot = 2; return; }
    s_ps_tot = (psramFound() && psramAddToHeap()) ? 1 : 0;
}

void *plat_malloc_ps(size_t n)
{
    ps_tas_pret();
    void *p = heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (p) return p;
    // plus de repli silencieux. La PSRAM a refuse : le bloc est pris en memoire interne (sinon l'appelant
    // planterait), mais c'est compte et affiche dans la ligne [P4] (« PSRAM refusee »).
    s_ps_repli++;
    s_ps_repli_taille = (uint32_t)n;
    return malloc(n);
}

char *plat_texte_lire(const char *chemin, size_t max)
{
    if (!s_sd_ok) return nullptr;
    fs::File f = SD_MMC.open(chemin, FILE_READ);
    if (!f) return nullptr;
    size_t n = f.size();
    if (n > max) n = max;
    char *t = (char *)malloc(n + 1);
    if (t) {
        size_t l = f.read((uint8_t *)t, n);
        t[l] = 0;
    }
    f.close();
    return t;
}

bool plat_texte_ecrire(const char *chemin, const char *d, size_t n)
{
    if (!s_sd_ok) return false;
    if (!SD_MMC.exists("/kiwi")) SD_MMC.mkdir("/kiwi");
    fs::File f = SD_MMC.open(chemin, FILE_WRITE);
    if (!f) return false;
    bool ok = f.write((const uint8_t *)d, n) == n;
    f.close();
    return ok;
}

bool plat_texte_ajouter(const char *chemin, const char *d, size_t n)
{
    if (!s_sd_ok) return false;
    if (!SD_MMC.exists("/kiwi")) SD_MMC.mkdir("/kiwi");
    fs::File f = SD_MMC.open(chemin, FILE_APPEND);
    if (!f) return false;
    bool ok = f.write((const uint8_t *)d, n) == n;
    f.close();
    return ok;
}

// =========================================================================
// Codec ES8311 (I2C) : esclave, MCLK = 256 x 48 kHz, I2S 16 bits
// (sequence validee sur la carte dans les projets precedents)
// =========================================================================
static i2c_master_bus_handle_t s_bus = NULL;
static i2c_master_dev_handle_t s_codec = NULL;

static bool es_ecrire(uint8_t reg, uint8_t val)
{
    if (!s_codec) return false;
    uint8_t b[2] = { reg, val };
    return i2c_master_transmit(s_codec, b, 2, 50) == ESP_OK;
}

static int es_lire(uint8_t reg)
{
    uint8_t v = 0;
    if (i2c_master_transmit_receive(s_codec, &reg, 1, &v, 1, 50) != ESP_OK) return -1;
    return v;
}

void plat_volume(int pct)
{
    // registre 0x32 : 0xBF = 0 dB, pas de 0,5 dB ; 0 = muet
    uint8_t v = pct <= 0 ? 0 : (uint8_t)(0x90 + (pct > 100 ? 100 : pct) * (0xD0 - 0x90) / 100);
    es_ecrire(0x32, v);
}

static bool init_codec()
{
    i2c_device_config_t cfg = {};
    cfg.dev_addr_length = I2C_ADDR_BIT_LEN_7;
    cfg.device_address = ES8311_ADR;
    cfg.scl_speed_hz = 100000;
    if (i2c_master_bus_add_device(s_bus, &cfg, &s_codec) != ESP_OK) return false;
    int id1 = es_lire(0xFD), id2 = es_lire(0xFE);
    LOG.printf("[KIWI] ES8311 identifiant %02X %02X\n", id1, id2);
    if (id1 < 0) return false;
    es_ecrire(0x00, 0x1F); delay(20); es_ecrire(0x00, 0x00);
    es_ecrire(0x45, 0x00);
    es_ecrire(0x01, 0x30); es_ecrire(0x02, 0x00); es_ecrire(0x03, 0x10);
    es_ecrire(0x16, 0x24); es_ecrire(0x04, 0x10); es_ecrire(0x05, 0x00);
    es_ecrire(0x0B, 0x00); es_ecrire(0x0C, 0x00); es_ecrire(0x10, 0x1F); es_ecrire(0x11, 0x7F);
    es_ecrire(0x00, 0x80);
    es_ecrire(0x01, 0x3F);
    es_ecrire(0x02, 0x00); es_ecrire(0x05, 0x00);
    es_ecrire(0x03, 0x10); es_ecrire(0x04, 0x10);
    es_ecrire(0x07, 0x00); es_ecrire(0x08, 0xFF); es_ecrire(0x06, 0x03);
    es_ecrire(0x09, 0x0C); es_ecrire(0x0A, 0x0C);
    es_ecrire(0x13, 0x10);
    es_ecrire(0x1B, 0x0A); es_ecrire(0x1C, 0x6A);
    es_ecrire(0x17, 0xBF);
    es_ecrire(0x0E, 0x02);
    es_ecrire(0x12, 0x00);
    es_ecrire(0x0D, 0x01);
    es_ecrire(0x15, 0x40);
    es_ecrire(0x37, 0x08);
    es_ecrire(0x45, 0x00);
    plat_volume(cfg::R.volume);
    return true;
}

// =========================================================================
// I2S (coeur 0, haute priorite) : 48 kHz stereo, alimente par aud::
// =========================================================================
static i2s_chan_handle_t s_tx = NULL;

static bool init_i2s()
{
    i2s_chan_config_t cc = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
    cc.dma_desc_num = 6;
    cc.dma_frame_num = CH;
    cc.auto_clear = true;
    if (i2s_new_channel(&cc, &s_tx, NULL) != ESP_OK) return false;
    i2s_std_config_t sc = {};
    sc.clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(aud::FS_SORTIE);   // MCLK = 256 x 48 kHz
    sc.slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO);
    sc.gpio_cfg.mclk = (gpio_num_t)p4::I2S_MCLK;
    sc.gpio_cfg.bclk = (gpio_num_t)p4::I2S_BCLK;
    sc.gpio_cfg.ws = (gpio_num_t)p4::I2S_WS;
    sc.gpio_cfg.dout = (gpio_num_t)p4::I2S_DOUT;
    sc.gpio_cfg.din = I2S_GPIO_UNUSED;
    if (i2s_channel_init_std_mode(s_tx, &sc) != ESP_OK) return false;
    i2s_channel_enable(s_tx);
    return true;
}

static void tache_audio(void *)
{
    static PS_TAB(int16_t, sortie, [2 * CH]);
    for (;;) {
        bn(BN_AUDIO, 1);                               // boite noire
        aud::lire_sortie(sortie, CH);
        size_t n = 0;
        bn(BN_AUDIO, 2);
        i2s_channel_write(s_tx, sortie, sizeof sortie, &n, portMAX_DELAY);
    }
}

// =========================================================================
// WiFi : station si un reseau est enregistre, sinon point d'acces
// =========================================================================
static volatile int s_wifi = WIFI_AUCUN;
static char s_wifi_nom[40] = "";
static char s_wifi_ip[20] = "0.0.0.0";
static WebServer s_web(80);

int plat_wifi_etat() { return s_wifi; }
const char *plat_wifi_nom() { return s_wifi_nom; }
const char *plat_wifi_ip() { return s_wifi_ip; }
const char *plat_wifi_mdp() { return AP_MDP; }
int plat_wifi_rssi() { return s_wifi == WIFI_OK ? WiFi.RSSI() : 0; }

void plat_wifi_oublier()
{
    s_prefs.remove("ssid");
    s_prefs.remove("pass");
    delay(800);
    ESP.restart();
}

void plat_wifi_enregistrer(const char *ssid, const char *pass)
{
    s_prefs.putString("ssid", ssid);
    s_prefs.putString("pass", pass);
    delay(500);
    ESP.restart();
}

static void point_acces()
{
    WiFi.disconnect(true);
    WiFi.mode(WIFI_AP_STA);
    WiFi.softAP(AP_NOM, AP_MDP);
    snprintf(s_wifi_nom, sizeof s_wifi_nom, "%s", AP_NOM);
    snprintf(s_wifi_ip, sizeof s_wifi_ip, "%s", WiFi.softAPIP().toString().c_str());
    s_wifi = WIFI_POINT_ACCES;
    LOG.printf("[KIWI] Point d'acces %s (mot de passe %s) - portail http://%s/\n", AP_NOM, AP_MDP, s_wifi_ip);
}

// tests a la demande (drapeaux leves par l'interface ou la page web, traites par la tache reseau)
static volatile bool s_test_wifi = false, s_test_liaison = false;
bool plat_test_wifi()
{
    if (s_wifi != WIFI_OK) return false;
    s_test_wifi = true;
    return true;
}
bool plat_test_liaison()
{
    if (kw::etat() != kw::ACTIF || kw::protocole() != cfg::KIWI) return false;
    s_test_liaison = true;
    return true;
}

// raisons des coupures WiFi (evenements de la pile WiFi, notes ici et ecrites par la tache reseau)
static volatile uint8_t s_wifi_raison = 0;
static volatile int8_t s_wifi_raison_rssi = 0;
static volatile uint32_t s_wifi_evts = 0;        // coupures annoncees par la pile WiFi
static volatile uint32_t s_wifi_ip_perdue = 0;   // adresse IP perdue (bail DHCP)
static volatile uint32_t s_wifi_coupures = 0;    // pertes du WiFi en cours d'utilisation (moniteur)
static void wifi_evenement(arduino_event_id_t ev, arduino_event_info_t info)
{
    if (ev == ARDUINO_EVENT_WIFI_STA_DISCONNECTED) {
        s_wifi_raison = info.wifi_sta_disconnected.reason;
        s_wifi_raison_rssi = info.wifi_sta_disconnected.rssi;
        s_wifi_evts = s_wifi_evts + 1;
    } else if (ev == ARDUINO_EVENT_WIFI_STA_LOST_IP) {
        s_wifi_ip_perdue = s_wifi_ip_perdue + 1;
    }
}
static const char *raison_wifi(uint8_t r)
{
    switch (r) {
    case 1: return "non precisee";
    case 2: return "authentification expiree";
    case 3: return "la box a deconnecte la carte";
    case 4: return "inactivite (la box a oublie la carte)";
    case 5: return "box pleine (trop d'appareils)";
    case 6: case 7: return "trame refusee par la box (carte non reconnue)";
    case 8: return "deconnexion demandee par la carte";
    case 15: return "echange de cles trop long (mot de passe ?)";
    case 16: return "renouvellement de cle trop long";
    case 23: return "authentification 802.1X refusee";
    case 34: return "trop de pertes de paquets";
    case 200: return "plus de balise de la box (signal perdu ou canal change)";
    case 201: return "box introuvable (eteinte, hors de portee, ou 5 GHz seulement)";
    case 202: return "authentification refusee (mot de passe ?)";
    case 203: return "association refusee";
    case 204: return "echange de cles trop long";
    case 205: return "echec de connexion";
    default: return "autre";
    }
}

static void wifi_suivre()
{
    static uint32_t t0 = 0, t_essai = 0, t_sans_client = 0, evts_vus = 0, ip_vues = 0;
    static bool demarre = false, deja = false, enregistre = false;
    static uint32_t t_test = 0;                       // debut du test "WiFi coupe 30 s" (0 : pas de test)
    if (!demarre) {
        demarre = true;
        String ssid = s_prefs.getString("ssid", ""), pass = s_prefs.getString("pass", "");
#if defined(KIWI_WIFI_SSID) && defined(KIWI_WIFI_PASSWORD)
        if (!ssid.length() && KIWI_WIFI_SSID[0]) { ssid = KIWI_WIFI_SSID; pass = KIWI_WIFI_PASSWORD; }   // WiFiSecrets.h (jamais affiche)
#endif
        enregistre = ssid.length() > 0;
        // on dit si un reseau est enregistre (jamais son nom ni le mot de passe)
        LOG.printf("[KIWI] WiFi : reseau enregistre : %s\n", enregistre ? "oui" : "non");
        WiFi.onEvent(wifi_evenement, ARDUINO_EVENT_WIFI_STA_DISCONNECTED);
        WiFi.onEvent(wifi_evenement, ARDUINO_EVENT_WIFI_STA_LOST_IP);
        if (!enregistre) { point_acces(); t_sans_client = millis(); return; }
        WiFi.mode(WIFI_STA);
        WiFi.setSleep(false);                         // latence plus faible pour le son
        WiFi.setHostname("kiwi-p4");
        WiFi.setAutoReconnect(true);
        WiFi.begin(ssid.c_str(), pass.c_str());
        snprintf(s_wifi_nom, sizeof s_wifi_nom, "%s", ssid.c_str());
        s_wifi = WIFI_CONNEXION;
        t0 = millis();
        return;
    }
    // raison de chaque coupure dans le moniteur serie (au plus une ligne toutes les 5 s)
    {
        static uint32_t t_log = 0;
        uint32_t e = s_wifi_evts;
        if (e != evts_vus && (millis() - t_log > 5000 || !t_log)) {
            t_log = millis() ? millis() : 1;
            uint8_t r = s_wifi_raison;
            LOG.printf("[KIWI] WiFi : coupure (raison %u : %s, signal %d dBm)%s\n", (unsigned)r, raison_wifi(r),
                       (int)s_wifi_raison_rssi, e - evts_vus > 1 ? " (plusieurs)" : "");
            evts_vus = e;
        }
        uint32_t ip = s_wifi_ip_perdue;
        if (ip != ip_vues) { ip_vues = ip; LOG.println("[KIWI] WiFi : adresse IP perdue (la box n'a pas renouvele le bail)"); }
    }
    if (s_wifi == WIFI_POINT_ACCES) {
        // point d'acces de secours avec un reseau enregistre (box absente au demarrage, coupure de
        // courant...) : si personne ne s'y connecte pendant 3 minutes, on redemarre pour reessayer la box.
        // Jamais si quelqu'un est connecte au point d'acces (reglage du WiFi en cours).
        if (enregistre) {
            if (WiFi.softAPgetStationNum() > 0) t_sans_client = millis();
            else if (millis() - t_sans_client > 180000) {
                LOG.println("[KIWI] WiFi : point d'acces sans visiteur depuis 3 min, redemarrage pour reessayer la box");
                delay(300);
                ESP.restart();
            }
        }
        return;
    }
    // test "WiFi coupe 30 s" : deconnexion volontaire (la pile ne se reconnecte pas seule apres
    // une deconnexion demandee), puis plus aucun essai pendant 30 s ; ensuite la reconnexion normale reprend
    if (s_test_wifi) {
        s_test_wifi = false;
        if (s_wifi == WIFI_OK && deja && !t_test) {
            t_test = millis() ? millis() : 1;
            LOG.println("[KIWI] Test : WiFi coupe pendant 30 s (bouton du moniteur)");
            WiFi.disconnect(false);
        }
    }
    if (t_test && millis() - t_test >= 30000) {
        t_test = 0;
        t_essai = millis() - 20001;                   // essai tout de suite
        LOG.println("[KIWI] Test : fin des 30 s, reconnexion automatique");
    }
    if (WiFi.status() == WL_CONNECTED) {
        if (s_wifi != WIFI_OK) {
            s_wifi = WIFI_OK;
            snprintf(s_wifi_ip, sizeof s_wifi_ip, "%s", WiFi.localIP().toString().c_str());
            if (!deja) configTzTime("CET-1CEST,M3.5.0,M10.5.0/3", "pool.ntp.org", "time.google.com");
            if (deja) LOG.printf("[KIWI] WiFi reconnecte apres %.0f s, portail http://%s/\n", (millis() - t0) / 1000.0, s_wifi_ip);
            else LOG.printf("[KIWI] WiFi connecte, portail http://%s/\n", s_wifi_ip);
            trace_dma("connexion a la box");
            deja = true;
        }
    } else {
        if (s_wifi == WIFI_OK) {
            s_wifi = WIFI_CONNEXION;
            t0 = t_essai = millis();
            s_wifi_coupures = s_wifi_coupures + 1;
            LOG.println("[KIWI] WiFi perdu en cours d'utilisation : reconnexion automatique (pas de point d'acces)");
        }
        if (deja) {
            // la carte a deja ete connectee depuis le demarrage : on reessaie la box sans fin
            // (la pile WiFi reessaie deja seule pour la plupart des raisons ; ceci couvre les autres)
            if (!t_test && millis() - t_essai > 20000) {   // pas pendant le test
                t_essai = millis();
                LOG.printf("[KIWI] WiFi : nouvel essai (sans WiFi depuis %.0f s)\n", (millis() - t0) / 1000.0);
                WiFi.reconnect();
            }
        } else if (millis() - t0 > 20000) {
            point_acces();                            // reseau introuvable au demarrage : point d'acces de secours
            t_sans_client = millis();
        }
    }
}

// =========================================================================
// Liste publique (tache a la demande)
// =========================================================================
static volatile bool s_liste_demande = false, s_liste_cours = false;

void plat_liste_telecharger() { s_liste_demande = true; }
bool plat_liste_en_cours() { return s_liste_cours || s_liste_demande; }

// "flux" qui decoupe ce que HTTPClient recoit en lignes pour srv::ligne_liste
class Lignes : public Stream {
public:
    size_t write(uint8_t c) override
    {
        if (c == '\n' || n >= sizeof buf - 1) {
            buf[n] = 0;
            srv::ligne_liste(buf);
            n = 0;
            lignes++;
            if (lignes % 64 == 0) vTaskDelay(1);       // laisse respirer le coeur 0 (chien de garde)
        } else if (c != '\r') {
            buf[n++] = (char)c;
        }
        return 1;
    }
    size_t write(const uint8_t *b, size_t l) override
    {
        for (size_t i = 0; i < l; i++) write(b[i]);
        return l;
    }
    int available() override { return 0; }
    int read() override { return -1; }
    int peek() override { return -1; }
    void flush() override { if (n) { buf[n] = 0; srv::ligne_liste(buf); n = 0; } }
    char buf[768];
    size_t n = 0;
    uint32_t lignes = 0;
};

// copie de la derniere liste reussie sur la carte SD : servira si les sites ne repondent plus
static const char *COPIE_LISTE = "/kiwi/liste_kiwisdr.txt", *COPIE_TMP = "/kiwi/liste_kiwisdr.tmp", *COPIE_DATE = "/kiwi/liste_kiwisdr.date";

// raison : ce qui n'a pas marche (pour l'ecran)
static bool telecharger(const char *url, char *raison, size_t nr)
{
    // objets sur le tas, pas sur la pile de la tache (le client TLS est gros)
    static HTTPClient http;
    static WiFiClient c;
    static WiFiClientSecure cs;
    static Lignes l;
    bool tls = !strncmp(url, "https", 5);
    if (tls) cs.setInsecure();
    l.n = 0;
    l.lignes = 0;
    const char *h = strstr(url, "://");
    char site[48];
    snprintf(site, sizeof site, "%s", h ? h + 3 : url);
    char *bs = strchr(site, '/');
    if (bs) *bs = 0;
    LOG.printf("[KIWI] Liste : telechargement de %s (pile libre %u)\n", url, (unsigned)uxTaskGetStackHighWaterMark(NULL));
    http.useHTTP10(true);                             // pas de decoupage "chunked"
    http.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);
    http.setTimeout(15000);
    http.setUserAgent("P4-KiwiClient/" KIWI_VERSION);
    if (!(tls ? http.begin(cs, url) : http.begin(c, url))) { snprintf(raison, nr, "%s : adresse non comprise", site); return false; }
    int code = http.GET();
    LOG.printf("[KIWI] Liste %s : HTTP %d\n", url, code);
    if (code != 200) {
        http.end();
        if (code < 0) snprintf(raison, nr, "%s : pas de réponse", site);
        else snprintf(raison, nr, "%s : HTTP %d", site, code);
        return false;
    }
    // copie brute sur la carte SD pendant la reception
    fs::File copie;
    if (s_sd_ok) { if (!SD_MMC.exists("/kiwi")) SD_MMC.mkdir("/kiwi"); copie = SD_MMC.open(COPIE_TMP, FILE_WRITE); }
    srv::debut_liste();
    // lecture avec limites de temps : un site peut garder la connexion ouverte sans plus rien envoyer
    WiFiClient *st = http.getStreamPtr();
    int taille = http.getSize();
    static PS_TAB(uint8_t, b, [1024]);
    size_t total = 0;
    uint32_t t0 = millis(), dernier = t0;
    bool coupe = false;
    while (st) {
        int a = st->available();
        if (a > 0) {
            int k = st->read(b, a < (int)sizeof b ? a : (int)sizeof b);
            if (k > 0) {
                l.write(b, (size_t)k);
                if (copie) copie.write(b, (size_t)k);
                total += (size_t)k;
                dernier = millis();
            }
            continue;
        }
        if (!st->connected() || (taille > 0 && (int)total >= taille)) break;   // fin normale
        if (millis() - dernier > 15000 || millis() - t0 > 120000) { coupe = true; break; }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    l.flush();
    http.end();
    bool ok = l.lignes > 10;
    srv::fin_liste(ok);
    int n = srv::nb_publics();
    LOG.printf("[KIWI] Liste : %u octets en %u ms%s, %u lignes, %d recepteurs\n", (unsigned)total, (unsigned)(millis() - t0),
               coupe ? " (attente trop longue : arretee)" : "", (unsigned)l.lignes, n);
    ok = ok && n > 0;
    if (copie) {
        copie.close();
        if (ok && !coupe) {                               // liste complete : elle remplace l'ancienne copie
            SD_MMC.remove(COPIE_LISTE);
            SD_MMC.rename(COPIE_TMP, COPIE_LISTE);
            fs::File d = SD_MMC.open(COPIE_DATE, FILE_WRITE);
            if (d) { d.printf("%lu\n", (unsigned long)plat_epoch()); d.close(); }
        } else SD_MMC.remove(COPIE_TMP);
    }
    if (!ok) snprintf(raison, nr, "%s : %s", site, coupe ? "n'envoie plus rien" : (total ? "liste illisible" : "réponse vide"));
    else if (coupe) srv::noter_etat("Liste incomplète (site trop lent)");
    return ok;
}

// la copie de la carte SD, si les deux sites ne repondent pas
static bool charger_copie_sd()
{
    if (!s_sd_ok || !SD_MMC.exists(COPIE_LISTE)) return false;
    fs::File f = SD_MMC.open(COPIE_LISTE, FILE_READ);
    if (!f) return false;
    static Lignes l;
    l.n = 0;
    l.lignes = 0;
    srv::debut_liste();
    static PS_TAB(uint8_t, b, [1024]);
    int k;
    while ((k = f.read(b, sizeof b)) > 0) l.write(b, (size_t)k);
    f.close();
    l.flush();
    srv::fin_liste(l.lignes > 10);
    uint32_t quand = 0;
    fs::File d = SD_MMC.open(COPIE_DATE, FILE_READ);
    if (d) { char t[16] = ""; d.readBytesUntil('\n', t, sizeof t - 1); quand = strtoul(t, nullptr, 10); d.close(); }
    LOG.printf("[KIWI] Liste : copie de la carte SD chargee, %d recepteurs\n", srv::nb_publics());
    return srv::nb_publics() > 0;
}

// ---- liste des serveurs FM-DX (JSON) ----
class FluxFM : public Stream {
public:
    size_t total = 0;
    size_t write(uint8_t c) override { char ch = (char)c; fml::octets(&ch, 1); total++; return 1; }
    size_t write(const uint8_t *b, size_t n) override { fml::octets((const char *)b, n); total += n; return n; }
    int available() override { return 0; }
    int read() override { return -1; }
    int peek() override { return -1; }
    void flush() override { }
};
static void tache_ft8(void *);
static void charge_coeurs(int *c0, int *c1);
static volatile bool s_fml_demande = false, s_fml_cours = false;
static volatile uint32_t s_fml_relance = 0;        // echec : heure du nouvel essai prevu
static int s_fml_essais = 0;
static bool s_fml_incomplete = false;
// heure de depart de chaque telechargement : au-dela d'une minute, il ne bloque plus les autres
static uint32_t s_t_geo = 0, s_t_statut = 0, s_t_vhf = 0, s_t_fml = 0, s_t_liste = 0;
static bool occupe(bool cours, uint32_t t0) { return cours && millis() - t0 < 60000; }
void plat_fm_liste_telecharger() { s_fml_demande = true; }
bool plat_fm_liste_en_cours() { return s_fml_cours || s_fml_demande; }

// ---- liste des recepteurs OpenWebRX VHF/UHF (page carte de ReceiverBook) ----
class FluxVHF : public Stream {
public:
    size_t total = 0;
    size_t write(uint8_t c) override { char ch = (char)c; owl::octets(&ch, 1); total++; return 1; }
    size_t write(const uint8_t *b, size_t n) override { owl::octets((const char *)b, n); total += n; return n; }
    int available() override { return 0; }
    int read() override { return -1; }
    int peek() override { return -1; }
    void flush() override { }
};
static volatile bool s_vhf_demande = false, s_vhf_cours = false;
void plat_vhf_liste_telecharger() { s_vhf_demande = true; }
bool plat_vhf_liste_en_cours() { return s_vhf_cours || s_vhf_demande; }

static void tache_vhf_liste(void *ps)
{
    static HTTPClient http;
    static WiFiClientSecure cs;
    static FluxVHF f;
    cs.setInsecure();
    http.useHTTP10(true);
    http.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);
    http.setTimeout(20000);
    http.setUserAgent("P4-KiwiClient/0.9");
    owl::debut_liste();
    int pages = 0;
    char raison[48] = "site injoignable";
    const char *URL[2] = { owl::URL_VHF, owl::URL_UHF };
    for (int b = 0; b < 2; b++) {
        f.total = 0;
        owl::debut_page((uint8_t)(b + 1));
        if (!http.begin(cs, URL[b])) continue;
        int code = http.GET();
        LOG.printf("[KIWI] Liste %s : HTTP %d\n", b ? "UHF" : "VHF", code);
        if (code == 200) {
            http.writeToStream(&f);
            if (f.total > 1000) pages++;
        } else if (code > 0) {
            snprintf(raison, sizeof raison, "le site répond HTTP %d", code);
        }
        http.end();
        LOG.printf("[KIWI] Liste %s : %u octets, %d recepteurs\n", b ? "UHF" : "VHF", (unsigned)f.total, owl::nb());
    }
    owl::fin_liste(pages > 0, raison);
    LOG.printf("[KIWI] Liste VHF/UHF : %s\n", owl::etat_liste());
    s_vhf_cours = false;
    fin_tache(ps);
}

// =========================================================================
// Webradios : recherche dans l'annuaire radio-browser.info et lecture des flux (HTTP ou HTTPS, ICY)
// Client HTTP fait main : les vieux serveurs Shoutcast repondent "ICY 200 OK", que HTTPClient refuse.
// =========================================================================
class FluxWR : public Stream {
public:
    size_t total = 0;
    size_t write(uint8_t c) override { char ch = (char)c; wr::resultats_octets(&ch, 1); total++; return 1; }
    size_t write(const uint8_t *b, size_t n) override { wr::resultats_octets((const char *)b, n); total += n; if (total % 8192 < n) vTaskDelay(1); return n; }
    int available() override { return 0; }
    int read() override { return -1; }
    int peek() override { return -1; }
    void flush() override { }
};

static bool wr_couper_url(const char *url, bool *tls, char *hote, size_t nh, uint16_t *port, char *chemin, size_t nc)
{
    const char *p = url;
    *tls = false;
    if (!strncmp(p, "https://", 8)) { *tls = true; p += 8; }
    else if (!strncmp(p, "http://", 7)) p += 7;
    else return false;
    const char *f = p;
    while (*f && *f != '/' && *f != ':' && *f != '?') f++;
    size_t l = (size_t)(f - p);
    if (!l || l >= nh) return false;
    memcpy(hote, p, l);
    hote[l] = 0;
    *port = *tls ? 443 : 80;
    if (*f == ':') { *port = (uint16_t)atoi(f + 1); while (*f && *f != '/' && *f != '?') f++; }
    snprintf(chemin, nc, "%s%s", *f == '?' ? "/" : "", *f ? f : "/");
    return true;
}

// lit une ligne d'en-tete (sans \r\n) ; faux si rien dans le delai
static bool wr_ligne(Client &c, char *l, size_t n, uint32_t delai)
{
    size_t k = 0;
    uint32_t t0 = millis();
    while (millis() - t0 < delai) {
        int ch = c.read();
        if (ch < 0) { if (!c.connected()) return k > 0; vTaskDelay(2); continue; }
        if (ch == '\n') { l[k] = 0; if (k && l[k - 1] == '\r') l[k - 1] = 0; return true; }
        if (k < n - 1) l[k++] = (char)ch;
    }
    return false;
}

static void wr_lire(const char *url0, uint32_t gen)
{
    static WiFiClient c;
    static WiFiClientSecure cs;
    static uint8_t *buf = nullptr;
    if (!buf) buf = (uint8_t *)plat_malloc_ps(4096);   // PSRAM (la memoire interne reste au Wi-Fi)
    if (!buf) { wr::flux_fin("Mémoire insuffisante"); return; }
    cs.setInsecure();
    static PS_TAB(char, url, [300]);              // PSRAM
    snprintf(url, sizeof url, "%s", url0);
    for (int saut = 0; saut < 6 && wr::continuer(gen); saut++) {
        bool tls;
        char hote[96], chemin[256];
        uint16_t port;
        if (!wr_couper_url(url, &tls, hote, sizeof hote, &port, chemin, sizeof chemin)) { wr::flux_fin("Adresse non comprise"); return; }
        Client &cl = tls ? (Client &)cs : (Client &)c;
        LOG.printf("[KIWI] Webradio : %s://%s:%u%s\n", tls ? "https" : "http", hote, port, chemin);
        bool ok = tls ? cs.connect(hote, port, 8000) : c.connect(hote, port, 8000);
        if (!ok) { wr::flux_fin("Station injoignable"); return; }
        char req[512];
        int n = snprintf(req, sizeof req, "GET %s HTTP/1.0\r\nHost: %s\r\nUser-Agent: P4-Kiwi/%s\r\nIcy-MetaData: 1\r\nAccept: */*\r\nConnection: close\r\n\r\n", chemin, hote, KIWI_VERSION);
        cl.write((const uint8_t *)req, n);
        char l[300], type[64] = "", nom[64] = "", loc[300] = "";
        int code = 0, metaint = 0;
        if (wr_ligne(cl, l, sizeof l, 8000)) {
            const char *e = strchr(l, ' ');
            if (e) code = atoi(e + 1);                  // "HTTP/1.1 200 OK" ou "ICY 200 OK"
        }
        while (code && wr_ligne(cl, l, sizeof l, 5000) && l[0]) {
            char *dp = strchr(l, ':');
            if (!dp) continue;
            *dp = 0;
            const char *v = dp + 1;
            while (*v == ' ') v++;
            if (!strcasecmp(l, "content-type")) snprintf(type, sizeof type, "%s", v);
            else if (!strcasecmp(l, "icy-metaint")) metaint = atoi(v);
            else if (!strcasecmp(l, "icy-name")) snprintf(nom, sizeof nom, "%s", v);
            else if (!strcasecmp(l, "location")) snprintf(loc, sizeof loc, "%s", v);
        }
        for (char *q = type; *q; q++) *q = (char)tolower((unsigned char)*q);
        LOG.printf("[KIWI] Webradio : HTTP %d, %s, metaint %d\n", code, type, metaint);
        if (code >= 300 && code < 400 && loc[0]) {      // redirection
            cl.stop();
            if (loc[0] == '/') { char u[300]; snprintf(u, sizeof u, "%s://%s:%u%s", tls ? "https" : "http", hote, port, loc); snprintf(url, sizeof url, "%s", u); }
            else snprintf(url, sizeof url, "%s", loc);
            continue;
        }
        if (code != 200) {
            cl.stop();
            char m[48];
            snprintf(m, sizeof m, code ? "La station répond HTTP %d" : "Pas de réponse", code);
            wr::flux_fin(m);
            return;
        }
        // liste de lecture (.m3u, .pls) : on prend la premiere adresse
        if (strstr(type, "mpegurl") || strstr(type, "scpls") || strstr(type, "text/")) {
            char corps[2048];
            size_t k = 0;
            uint32_t t0 = millis();
            while (k < sizeof corps - 1 && millis() - t0 < 5000) {
                int ch = cl.read();
                if (ch < 0) { if (!cl.connected()) break; vTaskDelay(2); continue; }
                corps[k++] = (char)ch;
            }
            corps[k] = 0;
            cl.stop();
            if (strstr(corps, "#EXT-X-")) { wr::flux_fin("Flux HLS : pas lu par la carte"); return; }
            char *h = strstr(corps, "http");
            if (!h) { wr::flux_fin("Liste de lecture vide"); return; }
            char *f = h;
            while (*f && *f != '\r' && *f != '\n') f++;
            *f = 0;
            snprintf(url, sizeof url, "%s", h);
            continue;
        }
        wr::flux_debut(type, metaint, nom);
        uint32_t dernier = millis();
        while (wr::continuer(gen)) {
            int a = cl.available();
            if (a > 0) {
                int k = cl.read(buf, a < 4096 ? a : 4096);
                if (k > 0) { wr::flux_octets(buf, (size_t)k); dernier = millis(); continue; }
            }
            if (!cl.connected() || millis() - dernier > 10000) break;
            vTaskDelay(pdMS_TO_TICKS(5));
        }
        cl.stop();
        if (wr::continuer(gen)) wr::flux_fin(nullptr);   // coupure du serveur : on reconnecte
        return;
    }
    if (wr::continuer(gen)) wr::flux_fin("Trop de redirections");
}

static void tache_webradio(void *)
{
    static HTTPClient http;
    static WiFiClientSecure cs;
    static FluxWR f;
    static PS_TAB(char, url, [300]);              // PSRAM
    uint32_t echecs = 0, gen_prec = 0;
    for (;;) {
        if (s_wifi != WIFI_OK || !dma_ok()) { vTaskDelay(pdMS_TO_TICKS(500)); continue; }   // P4 : reserve DMA du Wi-Fi
        if (wr::requete(url, sizeof url)) {
            cs.setInsecure();
            http.useHTTP10(true);
            http.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);
            http.setTimeout(15000);
            http.setUserAgent("P4-Kiwi/" KIWI_VERSION);
            wr::resultats_debut();
            f.total = 0;
            bool ok = false;
            if (http.begin(cs, url)) {
                int code = http.GET();
                LOG.printf("[KIWI] Annuaire webradios : HTTP %d\n", code);
                if (code == 200) { http.writeToStream(&f); ok = true; }
                http.end();
            }
            wr::resultats_fin(ok);
            LOG.printf("[KIWI] Annuaire webradios : %u octets, %d stations\n", (unsigned)f.total, wr::nb_resultats());
            continue;
        }
        uint32_t gen;
        if (wr::a_ouvrir(url, sizeof url, &gen)) {
            if (gen != gen_prec) { echecs = 0; gen_prec = gen; }
            uint32_t t0 = millis();
            wr_lire(url, gen);
            if (millis() - t0 < 15000 && wr::etat() == wr::CONNEXION && ++echecs >= 3) wr::flux_fin("La station coupe sans cesse");
            else if (wr::etat() == wr::CONNEXION) vTaskDelay(pdMS_TO_TICKS(1000));   // avant de reconnecter
            continue;
        }
        vTaskDelay(pdMS_TO_TICKS(100));
    }
}

// ---- position de la carte : par l'adresse Internet (ip-api.com) ou par un nom de ville (open-meteo.com) ----
static PS_TAB(char, s_geo_url, [256]);          // PSRAM
static volatile bool s_geo_cours = false;
static void tache_geo(void *ps)
{
    HTTPClient http;
    WiFiClientSecure cs;
    WiFiClient c;
    cs.setInsecure();
    http.useHTTP10(true);
    http.setTimeout(10000);
    http.setUserAgent("P4-KiwiClient/0.11");
    bool tls = !strncmp(s_geo_url, "https", 5);
    int code = -1;
    static PS_TAB(char, t, [2048]);
    t[0] = 0;
    if (tls ? http.begin(cs, s_geo_url) : http.begin(c, s_geo_url)) {
        code = http.GET();
        if (code == 200) {
            WiFiClient *flux = http.getStreamPtr();
            size_t l = 0;
            uint32_t t0 = millis();
            while (l < sizeof t - 1 && millis() - t0 < 10000 && (http.connected() || flux->available())) {
                int k = flux->read((uint8_t *)t + l, sizeof t - 1 - l);
                if (k > 0) l += k; else delay(10);
                int total = http.getSize();
                if (total > 0 && l >= (size_t)total) break;
            }
            t[l] = 0;
        }
        http.end();
    }
    geo::reponse(code, t);
    char e[96];
    geo::etiquette(e, sizeof e);
    LOG.printf("[KIWI] Position : HTTP %d -> %s %s\n", code, e, geo::etat());
    s_geo_cours = false;
    fin_tache(ps);
}

// ---- propagation du jour : flux solaire et indice Kp (NOAA), toutes les 3 heures ----
static volatile bool s_sol_cours = false;
static bool telecharger_texte(const char *url, char *t, size_t n)
{
    HTTPClient http;
    WiFiClientSecure cs;
    cs.setInsecure();
    http.useHTTP10(true);
    http.setTimeout(10000);
    http.setUserAgent("P4-KiwiClient/0.13");
    t[0] = 0;
    int code = -1;
    if (http.begin(cs, url)) {
        code = http.GET();
        if (code == 200) {
            WiFiClient *flux = http.getStreamPtr();
            size_t l = 0;
            uint32_t t0 = millis();
            while (l < n - 1 && millis() - t0 < 10000 && (http.connected() || flux->available())) {
                int k = flux->read((uint8_t *)t + l, n - 1 - l);
                if (k > 0) l += k; else delay(10);
                int total = http.getSize();
                if (total > 0 && l >= (size_t)total) break;
            }
            t[l] = 0;
        }
        http.end();
    }
    LOG.printf("[KIWI] %s : HTTP %d, %u octets\n", url, code, (unsigned)strlen(t));
    return code == 200;
}

static volatile uint8_t s_noaa = 0;              // 0 active, 2 coupee par l'utilisateur, 3 coupee apres un redemarrage en pleine lecture
int plat_noaa() { return s_noaa; }
void plat_noaa_regler(bool active)
{
    s_noaa = active ? 0 : 2;
    s_prefs.putUChar("noaa", s_noaa);
}

static volatile int s_noaa_nvs = -1;            // valeur a ecrire en NVS par la tache reseau
static void tache_solaire(void *ps)
{
    // "noaa" = 1 (lecture en cours) est ecrit par la tache reseau avant le lancement
    LOG.printf("[KIWI] Propagation NOAA : lecture (interne libre %u Ko)\n", (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024));
    static char *jf = nullptr, *jk = nullptr;
    if (!jf) jf = (char *)heap_caps_malloc(512, MALLOC_CAP_SPIRAM);
    if (!jk) jk = (char *)heap_caps_malloc(12000, MALLOC_CAP_SPIRAM);
    if (jf && jk) {
        telecharger_texte(quoi::URL_FLUX, jf, 512);
        telecharger_texte(quoi::URL_KP, jk, 12000);
        quoi::solaire_reponse(jf, jk, millis());
        float f, k;
        quoi::solaire(&f, &k);
        LOG.printf("[KIWI] Propagation : flux %.0f, Kp %.1f (-1 = inconnu)\n", f, k);
    } else quoi::solaire_reponse("", "", millis());
    LOG.printf("[KIWI] Propagation NOAA : fini, pile restante %u octets\n", (unsigned)uxTaskGetStackHighWaterMark(NULL));
    s_noaa_nvs = s_noaa == 2 ? 2 : 0;              // ecrit par la tache reseau
    s_sol_cours = false;
    fin_tache(ps);
}

// ---- status.json d'un recepteur OpenWebRX (plage de chaque bande), une fois par connexion ----
static char s_statut_url[160];
static volatile bool s_statut_cours = false;
static void tache_statut(void *ps)
{
    HTTPClient http;
    WiFiClientSecure cs;
    WiFiClient c;
    cs.setInsecure();
    http.useHTTP10(true);                             // pas de decoupage "chunked"
    http.setTimeout(10000);
    http.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);
    bool tls = !strncmp(s_statut_url, "https", 5);
    int n = -1;
    if (tls ? http.begin(cs, s_statut_url) : http.begin(c, s_statut_url)) {
        int code = http.GET();
        if (code == 200) {
            const size_t CAP = 48 * 1024;
            char *t = (char *)plat_malloc_ps(CAP);
            if (t) {
                WiFiClient *flux = http.getStreamPtr();
                size_t l = 0;
                uint32_t t0 = millis();
                while (l < CAP - 1 && millis() - t0 < 10000 && (http.connected() || flux->available())) {
                    int k = flux->read((uint8_t *)t + l, CAP - 1 - l);
                    if (k > 0) l += k; else delay(10);
                    int total = http.getSize();
                    if (total > 0 && l >= (size_t)total) break;
                }
                t[l] = 0;
                n = kw::statut_json(t);
                free(t);
            }
        }
        LOG.printf("[KIWI] status.json : HTTP %d, %d bandes\n", code, n);
        http.end();
    }
    s_statut_cours = false;
    fin_tache(ps);
}

static void tache_fm_liste(void *ps)
{
    static HTTPClient http;
    static WiFiClientSecure cs;
    static FluxFM f;
    cs.setInsecure();
    f.total = 0;
    http.useHTTP10(true);
    http.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);
    http.setTimeout(15000);
    http.setUserAgent("P4-KiwiClient/0.7");
    bool ok = false;
    char raison[48] = "connexion impossible";
    if (http.begin(cs, fml::URL_LISTE)) {
        int code = http.GET();
        char e[64] = "";
        if (code < 0) cs.lastError(e, sizeof e);
        LOG.printf("[KIWI] Liste FM : HTTP %d %s %s (memoire interne %u o)\n", code, code < 0 ? http.errorToString(code).c_str() : "",
                      e, (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
        if (code == 200) {
            fml::debut_liste();
            // lecture avec limites de temps : le site peut garder la connexion ouverte sans plus rien envoyer
            WiFiClient *st = http.getStreamPtr();
            int taille = http.getSize();                           // -1 si le site ne l'annonce pas
            static PS_TAB(uint8_t, b, [1024]);
            uint32_t t0 = millis(), dernier = t0;
            bool coupe = false;
            while (st) {
                int a = st->available();
                if (a > 0) {
                    int k = st->read(b, a < (int)sizeof b ? a : (int)sizeof b);
                    if (k > 0) { f.write(b, (size_t)k); dernier = millis(); }
                    if (f.total % 16384 < (size_t)k) vTaskDelay(1);
                    continue;
                }
                if (!st->connected() || (taille > 0 && (int)f.total >= taille)) break;   // fin normale
                if (millis() - dernier > 15000 || millis() - t0 > 90000) { coupe = true; break; }
                vTaskDelay(pdMS_TO_TICKS(10));
            }
            LOG.printf("[KIWI] Liste FM : %u octets en %u ms%s\n", (unsigned)f.total, (unsigned)(millis() - t0), coupe ? " (attente trop longue : arretee)" : "");
            ok = f.total > 1000;
            if (!ok) snprintf(raison, sizeof raison, coupe ? "le site n'envoie plus rien" : "réponse vide");
            if (ok && coupe) s_fml_incomplete = true;
        } else if (code > 0) {
            snprintf(raison, sizeof raison, "le site répond HTTP %d", code);
        } else {
            snprintf(raison, sizeof raison, "connexion chiffrée impossible, mémoire %u Ko",
                     (unsigned)(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) / 1024));
        }
        http.end();
    }
    if (ok) {
        fml::fin_liste(true);
        if (s_fml_incomplete) fml::noter_incomplete();
        s_fml_incomplete = false;
        s_fml_essais = 0;
        s_fml_relance = 0;
    }
    else { fml::echec(raison); s_fml_relance = millis() ? millis() : 1; }   // nouvel essai automatique dans 20 s
    LOG.printf("[KIWI] Liste FM : %u octets, %s\n", (unsigned)f.total, fml::etat_liste());
    s_fml_cours = false;
    fin_tache(ps);
}

static volatile uint32_t s_liste_relance = 0;     // echec : nouvel essai prevu
static int s_liste_essais = 0;
static void tache_liste(void *ps)
{
    // liste vide (demarrage) : la copie de la carte SD tout de suite, le temps du telechargement
    static bool copie_vue = false;
    if (!copie_vue && srv::nb_publics() == 0) {
        copie_vue = true;
        if (charger_copie_sd()) srv::noter_etat("Copie de la carte SD, mise à jour…");
    }
    static char r1[96], r2[96];
    r1[0] = r2[0] = 0;
    bool ok = telecharger(cfg::R.url_liste, r1, sizeof r1);
    if (!ok && strcmp(cfg::R.url_liste, "http://kiwisdr.com/public/")) ok = telecharger("http://kiwisdr.com/public/", r2, sizeof r2);   // le secours
    if (ok) { s_liste_essais = 0; s_liste_relance = 0; }
    else {
        bool copie = srv::nb_publics() == 0 && charger_copie_sd();
        char m[200];
        snprintf(m, sizeof m, "%s%s%s%s", copie ? "Copie de la carte SD (sites injoignables) · " : (srv::nb_publics() ? "Ancienne liste gardée · " : ""),
                 r1, r2[0] ? " ; " : "", r2);
        srv::noter_etat(m);
        LOG.printf("[KIWI] Liste : echec (%s)\n", m);
        s_liste_relance = millis() ? millis() : 1;   // nouvel essai automatique dans 30 s
    }
    s_liste_cours = false;
    fin_tache(ps);
}

// =========================================================================
// Reseau : deux WebSocket vers le KiwiSDR, portail web
// =========================================================================
static WsClient s_ws[2];
static uint32_t s_gen_vue = 0xFFFFFFFF;
static bool s_voulu = false;
static char s_hote[64];
static uint16_t s_port = 8073;
static bool s_chiffre = false;
static char s_chemin[2][64];
static int s_nb_canaux = 2;                     // KiwiSDR : SND + W/F ; OpenWebRX : une seule WebSocket
static char s_origine[96];
static uint32_t s_t_essai[2] = { 0, 0 };
static const char *NOM_CANAL[2] = { "SND", "W/F" };
static uint32_t s_t_ouv_snd = 0;                // ouverture du canal son (surveillance de la liaison)
static uint32_t s_t_muet = 0;                   // test "liaison morte" : debut (0 : pas de test)
static volatile uint32_t s_relances = 0;        // reconnexions pour liaison morte (moniteur)

// P4 : le Wi-Fi passe par le C6 (ESP-Hosted SDIO) et a besoin de memoire interne DMA. Une connexion
// (TLS surtout) n'est ouverte que s'il reste au moins 24576 octets DMA libres dont un bloc de 16384.
// Ces seuils ne doivent pas etre abaisses.
static uint32_t s_dma_refus = 0;
// tache de telechargement avec sa pile en PSRAM (elle n'ecrit jamais en flash : liste, statut, listes FM
// et VHF) ; secours en memoire interne. geo et solaire gardent une pile interne (ils ecrivent en NVS).
// geo et solaire aussi (leur NVS est ecrite par la tache reseau). Le secours en memoire interne n'est
// pris que s'il reste la pile + 8 Ko au-dessus de la reserve DMA ; renvoie false si la tache n'a pas pu naitre
// (l'appelant remet son drapeau "en cours" a zero : plus de fonction bloquee jusqu'au redemarrage).
static uint32_t s_taches_ratees = 0;
static bool lancer_ps(TaskFunction_t f, const char *nom, uint32_t pile)
{
    if (xTaskCreatePinnedToCoreWithCaps(f, nom, pile, (void *)1, 1, NULL, 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) == pdPASS) return true;
    size_t libre = heap_caps_get_free_size(MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    if (libre >= p4::DMA_LIBRE_MIN + pile + 8192 && xTaskCreatePinnedToCore(f, nom, pile, NULL, 1, NULL, 1) == pdPASS) {
        LOG.printf("[P4] tache %s : pile PSRAM refusee, pile interne (DMA %u o)\n", nom, (unsigned)libre);
        return true;
    }
    s_taches_ratees++;
    LOG.printf("[P4] tache %s non creee (PSRAM et reserve DMA insuffisantes, DMA %u o) : nouvel essai plus tard\n", nom, (unsigned)libre);
    return false;
}
static bool dma_ok()                                 // meme seuil, sans message (lancement des telechargements)
{
    return heap_caps_get_free_size(MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL) >= p4::DMA_LIBRE_MIN &&
           heap_caps_get_largest_free_block(MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL) >= p4::DMA_BLOC_MIN;
}
static bool dma_admission(const char *quoi)
{
    size_t libre = heap_caps_get_free_size(MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    size_t bloc = heap_caps_get_largest_free_block(MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    if (libre >= p4::DMA_LIBRE_MIN && bloc >= p4::DMA_BLOC_MIN) return true;
    s_dma_refus++;
    LOG.printf("[KIWI] %s reporte : memoire DMA %u o (bloc %u o), il faut %u o (bloc %u o)\n", quoi,
               (unsigned)libre, (unsigned)bloc, p4::DMA_LIBRE_MIN, p4::DMA_BLOC_MIN);
    return false;
}

static void connexions()
{
    uint32_t g = kw::generation();
    if (g != s_gen_vue) {
        s_gen_vue = g;
        for (int c = 0; c < 2; c++) s_ws[c].fermer();
        uint32_t horo;
        s_voulu = kw::cible(s_hote, sizeof s_hote, &s_port, &horo, &s_chiffre);
        if (s_voulu) {
            s_nb_canaux = kw::chemins(s_chemin[0], s_chemin[1], sizeof s_chemin[0]);
            (void)horo;
            if (s_port == (s_chiffre ? 443 : 80)) snprintf(s_origine, sizeof s_origine, "http%s://%s", s_chiffre ? "s" : "", s_hote);
            else snprintf(s_origine, sizeof s_origine, "http%s://%s:%u", s_chiffre ? "s" : "", s_hote, s_port);
            s_t_essai[0] = s_t_essai[1] = millis() - 10000;    // essai immediat
            LOG.printf("[KIWI] Connexion a %s:%u%s (%s)\n", s_hote, s_port, s_chemin[0],
                          kw::protocole() == cfg::OWRX ? "OpenWebRX" : "KiwiSDR");
        }
    }
    if (!s_voulu || s_wifi != WIFI_OK) return;
    for (int c = 0; c < s_nb_canaux; c++) {
        if (s_ws[c].ouvert() || millis() - s_t_essai[c] < 5000) continue;
        // le waterfall n'est essaye qu'une fois le son ouvert : un recepteur injoignable ne
        // coute qu'une attente par essai (au lieu de deux), et pas de reserve DMA prise pour rien
        if (c == 1 && !s_ws[0].ouvert()) continue;
        s_t_essai[c] = millis();
        if (!dma_admission(NOM_CANAL[c])) continue;     // P4 : reserve DMA du Wi-Fi d'abord (nouvel essai dans 5 s)
        if (s_ws[c].connecter(s_hote, s_port, s_chemin[c], s_origine, s_chiffre ? 1 : 0)) {
            LOG.printf("[KIWI] WebSocket %s ouvert\n", NOM_CANAL[c]);
            if (c == 0) s_t_ouv_snd = millis() ? millis() : 1;
            kw::ouvert(c);
        } else {
            LOG.printf("[KIWI] WebSocket %s : %s\n", NOM_CANAL[c], s_ws[c].erreur());
            // redirection HTTP (relais proxy.kiwisdr.com) : on suit l'adresse indiquee
            if (s_ws[c].redirection()[0] && kw::rediriger(s_ws[c].redirection())) {
                LOG.printf("[KIWI] Redirection vers %s\n", s_ws[c].redirection());
                return;
            }
            kw::echec_ouverture(c, s_ws[c].erreur());
        }
    }
}

// liaison morte. Le KiwiSDR envoie environ 6 paquets de son par seconde, sans arret (le squelch du
// serveur est coupe). Si plus rien n'arrive pendant 8 s alors que la session est active et que le WiFi est la,
// la liaison est morte sans avoir ete fermee (WiFi, box ou relais proxy.kiwisdr.com en panne) : la carte attendait
// indefiniment. Nouvelle session au meme recepteur (frequence et mode renvoyes a l'ouverture). Une fois toutes
// les 20 s au plus. KiwiSDR seulement (OpenWebRX garde son fonctionnement).
static void surveiller_liaison()
{
    static uint32_t t_relance = 0, ouv_vue = 0, wf_ouv = 0, wf_prec = 0, t_wf = 0;
    uint32_t son, t_son, wfr, ms = millis();
    kw::diag_flux(&son, &t_son, &wfr);
    if (wfr != wf_prec) { wf_prec = wfr; t_wf = ms; }             // derniere trame de waterfall recue
    if (s_t_ouv_snd != ouv_vue) { ouv_vue = s_t_ouv_snd; wf_ouv = wfr; }   // nouvelle session : on recompte
    if (kw::etat() != kw::ACTIF || kw::protocole() != cfg::KIWI || s_wifi != WIFI_OK || !s_ws[0].ouvert()) return;
    if (t_relance && ms - t_relance < 20000) return;
    const char *raison = nullptr;
    uint32_t ref = t_son;
    if (s_t_ouv_snd && (int32_t)(s_t_ouv_snd - ref) > 0) ref = s_t_ouv_snd;   // paquet d'une session precedente
    if (ref && ms - ref >= 8000) raison = "aucun son depuis 8 s";
    // waterfall : seulement s'il a deja marche pendant cette session (certains recepteurs n'en donnent pas a
    // tous les auditeurs) et que plus rien n'arrive depuis 15 s alors que son canal est ouvert
    else if (s_ws[1].ouvert() && !kw::sans_cascade() && wfr != wf_ouv && ms - t_wf >= 15000) raison = "waterfall arrete depuis 15 s";
    if (!raison) return;
    t_relance = ms;
    if (s_t_muet) { s_t_muet = 0; LOG.println("[KIWI] Test : liaison morte detectee, fin du test"); }
    s_relances = s_relances + 1;
    LOG.printf("[KIWI] Liaison : %s (son : dernier paquet il y a %.1f s ; waterfall : derniere trame il y a %.1f s) -> reconnexion n%u au meme recepteur\n",
               raison, ref ? (ms - ref) / 1000.0 : -1.0, (ms - t_wf) / 1000.0, (unsigned)s_relances);
    kw::relancer(raison);
}

static void recevoir()
{
    // test "liaison morte" : les messages du recepteur sont lus mais jetes (comme s'ils n'arrivaient
    // plus) ; la surveillance doit relancer la session au bout de 8 s. Fin de securite au bout de 20 s.
    if (s_test_liaison) {
        s_test_liaison = false;
        if (!s_t_muet && kw::etat() == kw::ACTIF) {
            s_t_muet = millis() ? millis() : 1;
            LOG.println("[KIWI] Test : liaison morte simulee (le recepteur est ignore jusqu'a la reconnexion)");
        }
    }
    if (s_t_muet && millis() - s_t_muet > 20000) { s_t_muet = 0; LOG.println("[KIWI] Test : liaison morte non detectee en 20 s"); }
    for (int c = 0; c < 2; c++) {
        if (!s_ws[c].ouvert()) continue;
        for (int k = 0; k < 16; k++) {             // au plus 16 messages par tour
            const uint8_t *d;
            size_t n;
            int r = s_ws[c].lire(&d, &n);
            if (r == 1) {
                if (s_t_muet) continue;               // test en cours, message jete
                kw::recu(c, d, n);
            } else {
                if (r < 0) {
                    LOG.printf("[KIWI] WebSocket %s ferme : %s\n", NOM_CANAL[c], s_ws[c].erreur());
                    kw::ferme(c);
                    s_t_essai[c] = millis();          // nouvel essai dans 5 s
                }
                break;
            }
        }
    }
}

// ---- FM-DX : deux WebSocket (texte + son MP3), souvent chiffres (https) ----
static WsClient s_wsfm[2];
static uint32_t s_fm_gen_vue = 0xFFFFFFFF;
static bool s_fm_voulu = false, s_fm_tls = false;
static char s_fm_hote[96], s_fm_base[64], s_fm_chemin[2][80], s_fm_origine[128];
static uint16_t s_fm_port = 443;
static uint32_t s_fm_essai[2] = { 0, 0 };
static const char *NOM_FM[2] = { "FM texte", "FM son" };

static void fm_connexions()
{
    uint32_t g = fm::generation();
    if (g != s_fm_gen_vue) {
        s_fm_gen_vue = g;
        for (int c = 0; c < 2; c++) s_wsfm[c].fermer();
        s_fm_voulu = fm::cible(s_fm_hote, sizeof s_fm_hote, &s_fm_port, &s_fm_tls, s_fm_base, sizeof s_fm_base);
        if (s_fm_voulu) {
            snprintf(s_fm_chemin[0], sizeof s_fm_chemin[0], "%stext", s_fm_base);
            snprintf(s_fm_chemin[1], sizeof s_fm_chemin[1], "%saudio", s_fm_base);
            if (s_fm_port == (s_fm_tls ? 443 : 80)) snprintf(s_fm_origine, sizeof s_fm_origine, "http%s://%s", s_fm_tls ? "s" : "", s_fm_hote);
            else snprintf(s_fm_origine, sizeof s_fm_origine, "http%s://%s:%u", s_fm_tls ? "s" : "", s_fm_hote, s_fm_port);
            s_fm_essai[0] = s_fm_essai[1] = millis() - 10000;
            LOG.printf("[KIWI] FM : connexion a %s (port %u%s)\n", s_fm_hote, s_fm_port, s_fm_tls ? ", chiffre" : "");
        }
    }
    if (!s_fm_voulu || s_wifi != WIFI_OK) return;
    // une seule ouverture par tour (texte d'abord, puis le son) : une poignee de main chiffree a la fois
    for (int c = 0; c < 2; c++) {
        if (s_wsfm[c].ouvert()) continue;
        if (millis() - s_fm_essai[c] < 5000) return;
        s_fm_essai[c] = millis();
        if (!dma_admission(NOM_FM[c])) return;          // P4 : reserve DMA du Wi-Fi d'abord
        if (s_wsfm[c].connecter(s_fm_hote, s_fm_port, s_fm_chemin[c], s_fm_origine, s_fm_tls ? 1 : 0)) {
            LOG.printf("[KIWI] WebSocket %s ouvert (memoire interne libre %u o)\n", NOM_FM[c],
                          (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
            fm::ouvert(c);
        } else {
            LOG.printf("[KIWI] WebSocket %s : %s\n", NOM_FM[c], s_wsfm[c].erreur());
        }
        return;
    }
}

static void fm_recevoir()
{
    for (int c = 0; c < 2; c++) {
        if (!s_wsfm[c].ouvert()) continue;
        for (int k = 0; k < 16; k++) {
            const uint8_t *d;
            size_t n;
            int r = s_wsfm[c].lire(&d, &n);
            if (r == 1) {
                fm::recu(c, d, n);
            } else {
                if (r < 0) {
                    LOG.printf("[KIWI] WebSocket %s ferme : %s\n", NOM_FM[c], s_wsfm[c].erreur());
                    fm::ferme(c);
                    s_fm_essai[c] = millis();
                }
                break;
            }
        }
    }
}

static void tache_reseau(void *)
{
    bool web = false;
    char msg[192];
    for (;;) {
        bn(BN_RESEAU, 1);                              // boite noire
        wifi_suivre();
        if (!web && (s_wifi == WIFI_OK || s_wifi == WIFI_POINT_ACCES)) {
            portail_init(s_web);
            cap::web(s_web);                          // copies d'ecran : routes /api/p4/capture... + galerie (port 8080)
            s_web.begin();
            web = true;
        }
        bn(BN_RESEAU, 2);
        connexions();
        bn(BN_RESEAU, 3);
        recevoir();
        bn(BN_RESEAU, 4);
        kw::tic(millis());
        surveiller_liaison();
        for (int c = 0; c < 2; c++)
            while (kw::sortant(c, msg, sizeof msg))
                if (s_ws[c].ouvert()) s_ws[c].envoyer_texte(msg);
        bn(BN_RESEAU, 5);
        fm_connexions();
        fm_recevoir();
        static uint32_t t_wf = 0;
        if (kw::etat() == kw::ACTIF && millis() - t_wf > 10000) {   // diagnostic du waterfall
            t_wf = millis();
            uint32_t tr, ta, au;
            uint8_t d8[8];
            kw::diag_cascade(&tr, &ta, &au, d8);
            LOG.printf("[KIWI] W/F : %u trames en 10 s (taille %u o), %u autres messages binaires [%02X %02X %02X %02X], lignes affichees %u\n",
                          (unsigned)tr, (unsigned)ta, (unsigned)au, d8[0], d8[1], d8[2], d8[3], (unsigned)wf::compteur());
        }
        static uint32_t t_fm = 0;
        if (fm::actif() && millis() - t_fm > 5000) {    // diagnostic du son FM
            t_fm = millis();
            fm::Info fi;
            fm::info(&fi);
            LOG.printf("[KIWI] FM son : %d Hz, %d kbit/s, %u trames, decodage %d %% du temps, reserve %d ms, coupures %u\n",
                          fi.son_hz, fi.kbps, (unsigned)fi.trames, fi.charge, aud::reserve_ms(), (unsigned)aud::coupures());
        }
        static uint32_t t_mem = 0;
        if (millis() - t_mem > 30000) {                // diagnostic memoire toutes les 30 s
            t_mem = millis();
            int c0, c1;
            charge_coeurs(&c0, &c1);
            LOG.printf("[KIWI] Memoire interne libre %u o (plus grand bloc %u), PSRAM libre %u Ko, charge coeur 0 : %d %%, coeur 1 : %d %%\n",
                          (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
                          (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
                          (unsigned)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024), c0, c1);
        }
        fm::tic(millis());
        for (int c = 0; c < 2; c++)
            while (fm::sortant(c, msg, sizeof msg))
                if (s_wsfm[c].ouvert()) s_wsfm[c].envoyer_texte(msg);
        bn(BN_RESEAU, 6);
        // FT8 et webradio : leur tache n'est creee qu'au premier usage (memoire interne gardee pour le HTTPS)
        static bool ft8_lance = false, wr_lance = false;
        if (!ft8_lance && f8::actif()) {
            ft8_lance = true;
            // pile en PSRAM : le decodage ne touche ni a la flash ni au WiFi
            // les tableaux de la FFT ne sont plus sur la pile (src/ft8/monitor.c) ; 24 Ko laissent une large marge
            // coeur 1 (le coeur 0 est pris par le son, le reseau et l'envoi a l'ecran ; le chien de garde
            // ne surveille que le coeur 0), priorite 0 : le decodage prend le temps libre, sans jamais ralentir le reste
            // priorite 1 (egale a la boucle d'affichage) au lieu de 0 : le decodage n'attend plus la fin du dessin
            if (xTaskCreatePinnedToCoreWithCaps(tache_ft8, "ft8", 24576, NULL, 1, NULL, 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS)
                xTaskCreatePinnedToCore(tache_ft8, "ft8", 16384, NULL, 1, NULL, 1);   // secours : memoire interne, 16 Ko suffisent
            LOG.println("[KIWI] FT8 : tache de decodage creee");
        }
        if (!wr_lance && (wr::actif() || wr::recherche_en_cours())) {
            wr_lance = true;
            // pile en PSRAM si possible : la memoire interne reste aux connexions chiffrees (listes, FM-DX)
            if (xTaskCreatePinnedToCoreWithCaps(tache_webradio, "webradio", 16384, NULL, 3, NULL, 0, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS)
                xTaskCreatePinnedToCore(tache_webradio, "webradio", 16384, NULL, 3, NULL, 0);   // TLS, decodage MP3/AAC
            LOG.println("[KIWI] Webradio : tache creee");
        }
        if (s_liste_relance && !s_liste_demande && !s_liste_cours && millis() - s_liste_relance > 30000) {
            s_liste_relance = 0;
            if (++s_liste_essais <= 3) { s_liste_demande = true; LOG.printf("[KIWI] Liste KiwiSDR : nouvel essai %d/3\n", s_liste_essais); }
        }
        if (s_fml_relance && !s_fml_demande && millis() - s_fml_relance > 20000) {
            s_fml_relance = 0;
            if (++s_fml_essais <= 3) { s_fml_demande = true; LOG.printf("[KIWI] Liste FM : nouvel essai %d/3\n", s_fml_essais); }
        }
        if (!s_geo_cours && !s_statut_cours && !s_vhf_cours && !s_fml_cours && s_wifi == WIFI_OK && dma_ok() && geo::a_demander(s_geo_url, sizeof s_geo_url)) {
            s_geo_cours = true;
            s_t_geo = millis();
            if (!lancer_ps(tache_geo, "geo", 16384)) s_geo_cours = false;   // pile en PSRAM
        }
        if (!s_geo_cours && !s_statut_cours && !s_vhf_cours && !s_fml_cours && s_wifi == WIFI_OK && dma_ok() && kw::statut_a_demander(s_statut_url, sizeof s_statut_url)) {
            s_statut_cours = true;
            s_t_statut = millis();
            if (!lancer_ps(tache_statut, "statut", 16384)) s_statut_cours = false;   // pile en PSRAM (pas d'ecriture flash)
        }
        if (!s_sol_cours && !s_geo_cours && !s_statut_cours && !s_vhf_cours && !s_fml_cours && !s_liste_cours && s_wifi == WIFI_OK && dma_ok() && s_noaa == 0 && millis() > 90000 && quoi::solaire_a_demander(millis())) {
            s_sol_cours = true;
            s_prefs.putUChar("noaa", 1);                // lecture en cours (voir setup) : ecrit ici, pile interne
            if (!lancer_ps(tache_solaire, "solaire", 32768)) { s_sol_cours = false; s_prefs.putUChar("noaa", 0); }   // pile en PSRAM
        }
        if (s_vhf_demande && !s_vhf_cours && !occupe(s_fml_cours, s_t_fml) && !occupe(s_statut_cours, s_t_statut) && !occupe(s_geo_cours, s_t_geo) &&
            !occupe(s_liste_cours, s_t_liste) && s_wifi == WIFI_OK && dma_ok()) {
            s_vhf_demande = false;
            s_vhf_cours = true;
            s_t_vhf = millis();
            if (!lancer_ps(tache_vhf_liste, "vhfliste", 16384)) s_vhf_cours = false;   // pile en PSRAM (pas d'ecriture flash)
        }
        // une seule connexion chiffree a la fois (memoire), mais un telechargement bloque ne bloque plus les autres
        if (s_fml_demande && !s_fml_cours && !occupe(s_vhf_cours, s_t_vhf) && !occupe(s_geo_cours, s_t_geo) && !occupe(s_statut_cours, s_t_statut) &&
            !occupe(s_liste_cours, s_t_liste) && s_wifi == WIFI_OK && dma_ok()) {
            s_fml_demande = false;
            s_fml_cours = true;
            s_t_fml = millis();
            LOG.printf("[KIWI] Liste FM : telechargement (memoire interne libre %u o, plus grand bloc %u)\n",
                       (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
                       (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
            if (!lancer_ps(tache_fm_liste, "fmliste", 16384)) s_fml_cours = false;   // pile en PSRAM (pas d'ecriture flash)
        }
        bn(BN_RESEAU, 7);
        if (web) s_web.handleClient();
        bn(BN_RESEAU, 6);
        // un telechargement demande mais retenu par la reserve DMA est signale (avant : attente muette,
        // ecran bloque sur "Chargement de la liste")
        if ((s_liste_demande || s_fml_demande || s_vhf_demande) && s_wifi == WIFI_OK && !dma_ok()) {
            static uint32_t t_dma_log = 0;
            if (!t_dma_log || millis() - t_dma_log > 10000) { t_dma_log = millis() | 1; s_dma_refus++; dma_admission("Telechargement de liste"); }
        }
        if (s_liste_demande && !s_liste_cours && s_wifi == WIFI_OK && dma_ok()) {
            s_liste_demande = false;
            s_liste_cours = true;
            s_t_liste = millis();
            if (!lancer_ps(tache_liste, "liste", 16384)) s_liste_cours = false;   // pile en PSRAM (pas d'ecriture flash)
        }
        bn(BN_RESEAU, 8);
        // ecritures NVS des taches a pile en PSRAM (la flash ne s'ecrit que depuis une pile interne)
        geo::nvs_tic();
        if (s_noaa_nvs >= 0) { s_prefs.putUChar("noaa", (uint8_t)s_noaa_nvs); s_noaa_nvs = -1; }
        vTaskDelay(1);
    }
}

// FT8 : le decodage d'une periode (1 a 3 s de calcul) tourne a part, quand le coeur 0 n'a rien d'autre a faire
static void tache_ft8(void *)
{
    uint32_t version = f8::version();
    for (;;) {
        bn(BN_FT8, 2);                                 // boite noire
        f8::tache_un_tour();
        bn(BN_FT8, 1);
        if (f8::version() != version) {                // une periode decodee : diagnostic
            version = f8::version();
            f8::Mesures m = f8::mesures();
            LOG.printf("[KIWI] FT8 : %d message(s) en %u ms (analyse %u, recherche %u, decodage %u ms, %d candidats), DT median %+.1f s, recalage %d ms, periodes sautees %u, pile restante %u octets\n",
                          f8::derniers(), (unsigned)f8::duree_ms(), (unsigned)m.analyse_ms, (unsigned)m.recherche_ms, (unsigned)m.decodage_ms,
                          m.candidats, m.dt10_median / 10.0f, f8::decalage_ms(), (unsigned)m.sautees, (unsigned)uxTaskGetStackHighWaterMark(NULL));
        }
        vTaskDelay(pdMS_TO_TICKS(100));
    }
}

// charge de chaque coeur depuis la derniere mesure (temps passe hors des taches de repos IDLE0 / IDLE1)
static void charge_coeurs(int *c0, int *c1)
{
    static uint32_t idle_prec[2] = { 0, 0 };
    static uint64_t t_prec = 0;
    *c0 = *c1 = -1;
    UBaseType_t n = uxTaskGetNumberOfTasks() + 4;
    TaskStatus_t *t = (TaskStatus_t *)malloc(n * sizeof(TaskStatus_t));
    if (!t) return;
    n = uxTaskGetSystemState(t, n, NULL);
    uint64_t maintenant = esp_timer_get_time();
    uint32_t idle[2] = { 0, 0 };
    for (UBaseType_t i = 0; i < n; i++)
        for (int c = 0; c < 2; c++)
            if (t[i].xHandle == xTaskGetIdleTaskHandleForCore(c)) idle[c] = t[i].ulRunTimeCounter;
    free(t);
    if (t_prec) {
        double duree = (double)(maintenant - t_prec);
        if (duree > 0) {
            int c[2];
            for (int k = 0; k < 2; k++) {
                double libre = (double)(uint32_t)(idle[k] - idle_prec[k]) / duree;
                c[k] = (int)lround(100.0 * (1.0 - (libre > 1 ? 1 : libre)));
            }
            *c0 = c[0];
            *c1 = c[1];
        }
    }
    idle_prec[0] = idle[0];
    idle_prec[1] = idle[1];
    t_prec = maintenant;
}


// =========================================================================
// tache "moniteur" : une mesure par seconde, independante de
// l'ecran et du reseau. Charge de chaque coeur (temps hors des taches de repos IDLE), tache la plus gourmande
// de chaque coeur, memoire, pile la plus basse parmi nos taches. Une ligne dans le moniteur serie toutes
// les 10 s. uxTaskGetSystemState ne dure que quelques dizaines de microsecondes (une trentaine de taches).
// =========================================================================
static PlatMoniteur s_mon[2];
static volatile int s_mon_i = -1;
bool plat_moniteur(PlatMoniteur *m)
{
    int i = s_mon_i;
    if (i < 0) return false;
    *m = s_mon[i];
    return true;
}

static bool notre_tache(const char *n)
{
    static const char *const N[] = { "loopTask", "reseau", "ecran", "audio", "moteur", "ft8", "webradio", "geo", "statut",
                                     "solaire", "vhfliste", "fmliste", "liste", "moniteur", "capture", "galerie" };
    for (const char *x : N) if (!strncmp(n, x, 16)) return true;   // 16 : longueur maxi d'un nom de tache
    return false;
}

static void tache_moniteur(void *)
{
    const int NMAX = 48;
    // tableau des taches en PSRAM (2,3 Ko de memoire interne gardes pour le WiFi et le HTTPS)
    TaskStatus_t *st = (TaskStatus_t *)heap_caps_malloc(NMAX * sizeof(TaskStatus_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!st) st = (TaskStatus_t *)malloc(NMAX * sizeof(TaskStatus_t));
    if (!st) { LOG.println("[KIWI] Moniteur : pas de memoire, arret"); vTaskDelete(NULL); return; }
    static TaskHandle_t h_prec[NMAX];
    static uint32_t rt_prec[NMAX];
    static int n_prec = 0;
    uint64_t t_prec = 0;
    uint32_t t_journal = 0, son10 = 0, wf10 = 0, lig10 = 0, t10 = 0;
    TickType_t reveil = xTaskGetTickCount();
    for (;;) {
        bn(BN_MONITEUR, 1);
        UBaseType_t n = uxTaskGetSystemState(st, NMAX, NULL);
        uint64_t maintenant = esp_timer_get_time();
        PlatMoniteur m;
        memset(&m, 0, sizeof m);
        m.cpu[0] = m.cpu[1] = -1;
        m.pile_min = 0xFFFFFFFF;
        if (n && t_prec) {
            double duree = (double)(maintenant - t_prec);
            uint32_t idle[2] = { 0, 0 }, top[2] = { 0, 0 };
            int itop[2] = { -1, -1 };
            for (UBaseType_t i = 0; i < n; i++) {
                uint32_t d = 0;
                for (int k = 0; k < n_prec; k++)
                    if (h_prec[k] == st[i].xHandle) { d = st[i].ulRunTimeCounter - rt_prec[k]; break; }
                int c = (int)st[i].xCoreID;
                bool est_idle = false;
                for (int k = 0; k < 2; k++)
                    if (st[i].xHandle == xTaskGetIdleTaskHandleForCore(k)) { idle[k] = d; est_idle = true; }
                if (!est_idle && (c == 0 || c == 1) && d > top[c]) { top[c] = d; itop[c] = (int)i; }
                if (notre_tache(st[i].pcTaskName) && st[i].usStackHighWaterMark < m.pile_min) {
                    m.pile_min = st[i].usStackHighWaterMark;
                    snprintf(m.pile_nom, sizeof m.pile_nom, "%.15s", st[i].pcTaskName);
                }
            }
            if (duree > 0)
                for (int k = 0; k < 2; k++) {
                    double libre = idle[k] / duree;
                    m.cpu[k] = (int)lround(100.0 * (1.0 - (libre > 1 ? 1 : libre)));
                    if (itop[k] >= 0) {
                        snprintf(m.tache[k], sizeof m.tache[k], "%.15s", st[itop[k]].pcTaskName);
                        double p = top[k] / duree;
                        m.tache_pct[k] = (int)lround(100.0 * (p > 1 ? 1 : p));
                    }
                }
        }
        if (m.pile_min == 0xFFFFFFFF) { m.pile_min = 0; m.pile_nom[0] = 0; }
        n_prec = (int)n;
        for (UBaseType_t i = 0; i < n; i++) { h_prec[i] = st[i].xHandle; rt_prec[i] = st[i].ulRunTimeCounter; }
        t_prec = maintenant;
        m.ram_libre = heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
        m.ram_bloc = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
        m.psram_libre = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
        m.ram_min = heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
        m.wifi_coupures = s_wifi_coupures;
        m.relances = s_relances;
        m.t_ms = millis();
        static uint32_t numero = 0;
        m.numero = ++numero;
        int j = s_mon_i < 0 ? 0 : (s_mon_i ^ 1);
        s_mon[j] = m;
        s_mon_i = j;
        // boite noire : la derniere mesure
        uint32_t son, t_son, wfr;
        kw::diag_flux(&son, &t_son, &wfr);
        if (s_bn_ok) {
            s_bn.t_mesure = m.t_ms;
            s_bn.cpu[0] = (int8_t)m.cpu[0];
            s_bn.cpu[1] = (int8_t)m.cpu[1];
            memcpy(s_bn.tache, m.tache, sizeof s_bn.tache);
            s_bn.ram_libre = m.ram_libre;
            s_bn.son = son;
            s_bn.wf = wfr;
        }
        // moniteur serie : une ligne toutes les 10 s
        uint32_t lig = wf::compteur();
        if (!t_journal) { t_journal = m.t_ms; son10 = son; wf10 = wfr; lig10 = lig; t10 = m.t_ms; }
        else if (m.t_ms - t_journal >= 10000) {
            float d = (m.t_ms - t10) / 1000.0f;
            uint32_t age = t_son ? m.t_ms - t_son : 0;
            LOG.printf("[KIWI] Moniteur : coeur 0 %d %% (%s %d %%), coeur 1 %d %% (%s %d %%), %.0f images/s, interne %u o (bloc %u), PSRAM %u Ko, "
                       "pile mini %s %u o, interne mini %u o, WiFi %d dBm (coupures %u) | reconnexions %u | son %.1f paquets/s, dernier il y a %u ms, reserve %d ms, coupures %u%s | waterfall %.1f trames/s, %.1f lignes/s\n",
                       m.cpu[0], m.tache[0], m.tache_pct[0], m.cpu[1], m.tache[1], m.tache_pct[1], ui::images_par_seconde(),
                       (unsigned)m.ram_libre, (unsigned)m.ram_bloc, (unsigned)(m.psram_libre / 1024), m.pile_nom, (unsigned)m.pile_min,
                       (unsigned)m.ram_min, plat_wifi_rssi(), (unsigned)m.wifi_coupures, (unsigned)m.relances, (son - son10) / d, (unsigned)age, aud::reserve_ms(), (unsigned)aud::coupures(),
                       aud::silence() ? ", squelch ferme" : "", (wfr - wf10) / d, (lig - lig10) / d);
            t_journal = m.t_ms; son10 = son; wf10 = wfr; lig10 = lig; t10 = m.t_ms;
            {   // bilan du son sur 10 s (pour trouver hachures, pulsations, pompage)
                static uint32_t mod0 = 0;
                aud::Bilan b;
                aud::bilan(&b);
                uint32_t mo = kw::mod_envoyes();
                LOG.printf("[SON] %s, debit %.0f Hz | reserve %d..%d ms, coupures %u, sauts %u | squelch ferme %u fois | correction %.2f..%.2f %% | "
                           "limiteur %.1f dB, niveleur +%.1f dB | demodulation changee %u fois | S %.0f dBm\n",
                           kw::son_compresse() ? (kw::son_compresse_secours() ? "compresse (DMA basse)" : "compresse") : "brut",
                           aud::debit(), b.res_min_ms, b.res_max_ms, (unsigned)b.coupures, (unsigned)b.sauts, (unsigned)b.silences,
                           (b.corr_min - 1) * 100, (b.corr_max - 1) * 100, b.lim_min_db, b.niv_db, (unsigned)(mo - mod0), kw::rssi_dbm());
                mod0 = mo;
            }
            diag_p4();                                 // P4 : DMA, ecran, tactile, copies, ESP-Hosted
        }
        bn(BN_MONITEUR, 2);
        vTaskDelayUntil(&reveil, pdMS_TO_TICKS(1000));
    }
}

static void tache_moteur(void *)
{
    for (;;) {
        bn(BN_MOTEUR, 1);                              // boite noire
        uint32_t attente = mot::etape(millis());
        bn(BN_MOTEUR, 2);
        vTaskDelay(pdMS_TO_TICKS(attente ? attente : 1));
    }
}

// =========================================================================
// Ecran : deux images paysage 800 x 480 en PSRAM. loop() dessine l'une pendant que la tache "ecran"
// (coeur 1) fait tourner l'autre par le PPA et l'envoie a la dalle (DMA). Le coeur 0 reste au
// Wi-Fi, au reseau et au son.
// =========================================================================
static uint16_t *s_tampon[2] = { nullptr, nullptr };
static bool s_double = false;
static int s_courant = 0;
static volatile int s_a_envoyer = 0;
static SemaphoreHandle_t s_sem_pret, s_sem_libre;
static bool s_ecran_ok = false;

static void envoyer(const uint16_t *img)
{
    if (s_ecran_ok) ecr::presenter(img);
}

static void tache_ecran(void *)
{
    for (;;) {
        bn(BN_ECRAN, 1);                               // boite noire
        xSemaphoreTake(s_sem_pret, portMAX_DELAY);
        bn(BN_ECRAN, 2);
        envoyer(s_tampon[s_a_envoyer]);
        xSemaphoreGive(s_sem_libre);
    }
}

static bool init_tampons()
{
    s_tampon[0] = ecr::allouer_image();
    s_tampon[1] = ecr::allouer_image();
    if (s_tampon[0] && s_tampon[1]) { s_double = true; return true; }
    LOG.println("[KIWI] PSRAM insuffisante : un seul tampon d'image");
    if (s_tampon[1]) { heap_caps_free(s_tampon[1]); s_tampon[1] = nullptr; }
    return s_tampon[0] != nullptr;
}

// =========================================================================
// Bus I2C partage (tactile GT911 + codec ES8311) et tactile
// =========================================================================
static bool s_tactile_ok = false;
static const char *CLE_TACTILE = "tact_p4";

static bool init_bus()
{
    i2c_master_bus_config_t cfg = {};
    cfg.i2c_port = I2C_NUM_0;
    cfg.sda_io_num = (gpio_num_t)p4::I2C_SDA;
    cfg.scl_io_num = (gpio_num_t)p4::I2C_SCL;
    cfg.clk_source = I2C_CLK_SRC_DEFAULT;
    cfg.glitch_ignore_cnt = 7;
    cfg.flags.enable_internal_pullup = true;
    return i2c_new_master_bus(&cfg, &s_bus) == ESP_OK;
}

// un appui complet (poser, tenir, relever) : mediane des mesures brutes du GT911
static bool lire_appui_brut(int *rx, int *ry)
{
    static int xs[64], ys[64];
    int x, y;
    uint32_t t0 = millis();
    while (tac::lire_brut(&x, &y) > 0) { if (millis() - t0 > 10000) return false; delay(15); }   // doigt encore pose
    t0 = millis();
    while (tac::lire_brut(&x, &y) <= 0) { if (millis() - t0 > 30000) return false; delay(15); }
    int n = 0;
    t0 = millis();
    while (tac::lire_brut(&x, &y) > 0 && millis() - t0 < 5000) {
        xs[n % 64] = x; ys[n % 64] = y; n++;
        delay(15);
    }
    if (n > 64) n = 64;
    if (n < 3) return false;
    qsort(xs, n, sizeof(int), [](const void *a, const void *b) { return *(int *)a - *(int *)b; });
    qsort(ys, n, sizeof(int), [](const void *a, const void *b) { return *(int *)a - *(int *)b; });
    *rx = xs[n / 2];
    *ry = ys[n / 2];
    return true;
}

// etalonnage : 5 cibles (4 coins + centre), en pixels physiques 800 x 480 ; le calcul choisit
// aussi l'orientation de la dalle (axes echanges ou non)
static void etalonner()
{
    bool prise = s_double && s_sem_libre;
    if (prise) xSemaphoreTake(s_sem_libre, portMAX_DELAY);       // l'ecran est a nous
    // cibles en coordonnees logiques (400 x 240) ; x2 pour les pixels physiques
    const int lx[5] = { 30, 370, 370, 30, 200 }, ly[5] = { 30, 30, 210, 210, 120 };
    int bx[5], by[5], cx[5], cy[5];
    for (int i = 0; i < 5; i++) { cx[i] = lx[i] * gfx::S; cy[i] = ly[i] * gfx::S; }
    for (int essai = 0;; essai++) {
        bool ok = true;
        for (int i = 0; i < 5 && ok; i++) {
            gfx::fb = s_tampon[0];
            gfx::rect(0, 0, gfx::L, gfx::H, gfx::rgb(11, 18, 32));
            gfx::texte(gfx::L / 2, 92, "Étalonnage de l'écran", POLICE_16, gfx::rgb(230, 237, 247), 255, gfx::CENTRE);
            gfx::texte(gfx::L / 2, 116, essai ? "Appui imprécis : on recommence" : "Touche le centre de la croix",
                       POLICE_13, gfx::rgb(143, 163, 191), 255, gfx::CENTRE);
            char t[24];
            snprintf(t, sizeof t, "%d / 5", i + 1);
            gfx::texte(gfx::L / 2, 140, t, POLICE_13, gfx::rgb(143, 163, 191), 255, gfx::CENTRE);
            gfx::halo(lx[i], ly[i], 18, gfx::rgb(245, 158, 11), 160);
            gfx::trait(lx[i] - 12, ly[i], lx[i] + 12, ly[i], 2, gfx::rgb(245, 158, 11));
            gfx::trait(lx[i], ly[i] - 12, lx[i], ly[i] + 12, 2, gfx::rgb(245, 158, 11));
            envoyer(s_tampon[0]);
            ok = lire_appui_brut(&bx[i], &by[i]);
        }
        tac::Etalon e;
        if (ok && tac::calculer(bx, by, cx, cy, 5, &e)) {
            tac::appliquer(e);
            s_prefs.putBytes(CLE_TACTILE, &e, sizeof e);
            LOG.printf("[KIWI] Tactile etalonne (axes %s)\n", e.echange ? "echanges" : "directs");
            break;
        }
        if ((!ok && essai >= 2) || essai >= 4) { LOG.println("[KIWI] Etalonnage abandonne : reglage par defaut garde (Reglages > Etalonner pour recommencer)"); break; }
    }
    if (prise) xSemaphoreGive(s_sem_libre);
}

static bool charger_etalon()
{
    tac::Etalon e;
    if (s_prefs.getBytesLength(CLE_TACTILE) != sizeof e) return false;
    if (s_prefs.getBytes(CLE_TACTILE, &e, sizeof e) != sizeof e || !tac::valide(e)) return false;
    tac::appliquer(e);
    return true;
}

// =========================================================================
// Carte SD : emplacement 0 du SDMMC (broches IO MUX 43/44/39-42), alimentee par le LDO canal 4,
// a 10 MHz. L'emplacement 1 est celui du C6 (ESP-Hosted) : SD_MMC.end() ne libere que l'emplacement 0.
// Jamais de formatage automatique : seulement par le bouton "Formater" (confirmation) des reglages.
// =========================================================================
static char s_sd_etat[48] = "pas encore lue";

const char *plat_sd_etat() { return s_sd_etat; }

static void sd_resume()
{
    uint64_t total = SD_MMC.totalBytes(), utilise = SD_MMC.usedBytes();
    snprintf(s_sd_etat, sizeof s_sd_etat, "%.1f Go libres sur %.1f Go",
             (total - utilise) / 1e9, total / 1e9);
    for (char *p = s_sd_etat; *p; p++) if (*p == '.') *p = ',';
}

static bool sd_brancher(bool un_bit, bool formater)
{
    if (!SD_MMC.setPins(p4::SD_CLK, p4::SD_CMD, p4::SD_D0, p4::SD_D1, p4::SD_D2, p4::SD_D3)) return false;
    SD_MMC.setPowerChannel(p4::SD_LDO_CANAL);
    return SD_MMC.begin("/sdcard", un_bit, formater, p4::SD_KHZ);
}

static void init_sd()
{
    s_sd_ok = false;
    // essais : 4 bits, puis 1 bit (cartes capricieuses) ; toujours a 10 MHz
    bool ok = sd_brancher(false, false);
    if (!ok) { SD_MMC.end(); ok = sd_brancher(true, false); }
    if (!ok) {
        SD_MMC.end();
        snprintf(s_sd_etat, sizeof s_sd_etat, "absente, mal insérée ou pas en FAT32");
        LOG.println("[KIWI] Carte SD absente ou illisible : inserer la carte, en FAT32 (32 Go max conseille, l'exFAT n'est pas lu), puis Reglages > Carte SD > Relire");
        return;
    }
    s_sd_ok = true;
    if (!SD_MMC.exists("/kiwi")) SD_MMC.mkdir("/kiwi");
    sd_resume();
    LOG.printf("[KIWI] Carte SD : %s (%u kHz)\n", s_sd_etat, (unsigned)p4::SD_KHZ);
}

// nouvelle lecture de la carte (carte inseree apres le demarrage).
// Ne fait RIEN si la carte est deja lue : on ne demonte jamais une carte dont une autre tache peut se servir.
bool plat_sd_relire()
{
    if (s_sd_ok) return true;
    if (mot::enregistre()) return false;
    SD_MMC.end();
    init_sd();
    return s_sd_ok;
}

// demande par l'utilisateur (Reglages > Carte SD > Formater, avec confirmation) : jamais automatique
bool plat_sd_formater()
{
    int ses, nb;
    bool occ;
    cap::etat(&ses, &nb, &occ);
    if (occ || mot::enregistre()) return false;        // une ecriture est en cours
    plat_fichier_fermer();
    SD_MMC.end();
    s_sd_ok = false;
    snprintf(s_sd_etat, sizeof s_sd_etat, "formatage…");
    // format_if_mount_failed : la bibliotheque formate (FAT32) une carte qu'elle ne sait pas lire
    bool ok = sd_brancher(true, true);
    if (!ok) { SD_MMC.end(); snprintf(s_sd_etat, sizeof s_sd_etat, "échec du formatage"); return false; }
    s_sd_ok = true;
    if (!SD_MMC.exists("/kiwi")) SD_MMC.mkdir("/kiwi");
    sd_resume();
    LOG.printf("[KIWI] Carte SD formatee : %s\n", s_sd_etat);
    return true;
}

// Pas de bouton rotatif sur la carte P4 (l'interface cache les textes qui en parlent)
bool plat_molette(int *crans, bool *appui)
{
    *crans = 0;
    *appui = false;
    return false;
}

// ---- copies d'ecran JPEG (p4_capture) ----
void plat_capture_demander(const char *origine) { cap::demander(origine); }
void plat_capture_cadre(const uint16_t *image) { cap::cadre(image); }
void plat_capture_session() { cap::nouvelle_session(); }
bool plat_capture_bouton() { return cap::bouton(); }
void plat_capture_etat(int *session, int *nombre, bool *occupee) { cap::etat(session, nombre, occupee); }
// P4 : la radio ne se connecte pas toute seule au demarrage (Wi-Fi par le C6 d'abord stabilise) ;
// l'utilisateur choisit le recepteur (dernier recepteur propose dans la liste)
bool plat_radio_auto() { return false; }

// ---- ligne de diagnostic propre a la carte P4 (moniteur serie, toutes les 10 s) ----
// temoin : cree comme les grands tableaux statiques (avant setup) ; en PSRAM s'ils le sont aussi
static PS_TAB(uint8_t, s_temoin_ps, [16]);
// allocations memoire refusees (compteur seulement : rien d'autre n'est permis dans ce rappel)
static volatile uint32_t s_alloc_echecs = 0, s_alloc_taille = 0, s_alloc_caps = 0;
static void alloc_echec(size_t taille, uint32_t caps, const char *)
{
    s_alloc_echecs = s_alloc_echecs + 1;
    s_alloc_taille = (uint32_t)taille;
    s_alloc_caps = caps;
}

// ecran Memoire (interface.cpp)
void plat_memoire(PlatMemoire *m)
{
    const uint32_t D = MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL, I = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
    m->dma_libre = heap_caps_get_free_size(D); m->dma_bloc = heap_caps_get_largest_free_block(D); m->dma_min = heap_caps_get_minimum_free_size(D);
    m->int_libre = heap_caps_get_free_size(I); m->int_bloc = heap_caps_get_largest_free_block(I); m->int_min = heap_caps_get_minimum_free_size(I);
    m->ps_libre = heap_caps_get_free_size(MALLOC_CAP_SPIRAM); m->ps_bloc = heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM);
    m->seuil_libre = p4::DMA_LIBRE_MIN; m->seuil_bloc = p4::DMA_BLOC_MIN;
    m->refus = s_dma_refus;
    m->alloc_echecs = s_alloc_echecs; m->alloc_taille = s_alloc_taille; m->alloc_caps = s_alloc_caps;
    KiwiHostedGuardStats g = kiwi_hosted_guard_stats();
    m->rx_psram = g.rx_psram_first; m->rx_secours = g.rx_psram_rescue; m->rx_echecs = g.rx_fail;
    m->tableaux_psram = esp_ptr_external_ram(&s_temoin_ps[0]);
}
void plat_memoire_raz() { s_dma_refus = 0; s_alloc_echecs = 0; s_alloc_taille = 0; s_alloc_caps = 0; }

static void diag_p4()
{
    KiwiHostedGuardStats g = kiwi_hosted_guard_stats();
    LOG.printf("[P4] dessin %u us (max %u) | DMA libre %u o (bloc %u, plus bas %u, refus %u) | allocations ratees %u (derniere %u o, caps 0x%X) | ecran PPA %u / CPU %u, rotation %u us, envoi %u us, echecs %u%s%s | "
               "tactile 0x%02X erreurs %u | copies %u (echecs %u) | Hosted horloge %u kHz (%d), rx PSRAM %u/%u, echecs %u\n",
               (unsigned)s_dessin_us, (unsigned)s_dessin_max,
               (unsigned)heap_caps_get_free_size(MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL),
               (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL),
               (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL), (unsigned)s_dma_refus,
               (unsigned)s_alloc_echecs, (unsigned)s_alloc_taille, (unsigned)s_alloc_caps,
               (unsigned)ecr::images_ppa(), (unsigned)ecr::images_cpu(), (unsigned)ecr::us_rotation(), (unsigned)ecr::us_transfert(),
               (unsigned)ecr::echecs(), ecr::panne()[0] ? " PANNE " : "", ecr::panne(),
               tac::adresse(), (unsigned)tac::erreurs(), (unsigned)cap::total(), (unsigned)cap::echecs(),
               (unsigned)g.clock_khz, (int)g.clock_result, (unsigned)g.rx_psram_first, (unsigned)g.rx_psram_rescue, (unsigned)g.rx_fail);
    {   // envoi a l'ecran depuis la derniere ligne : images identiques sautees, partielles, entieres
        static uint32_t p_s = 0, p_p = 0, p_c = 0, p_l = 0;
        uint32_t sa, pa, co, li;
        ecr::bilan_envoi(&sa, &pa, &co, &li);
        uint32_t n = (sa - p_s) + (pa - p_p) + (co - p_c);
        LOG.printf("[P4] ecran : %u images, %u identiques (non envoyees), %u partielles, %u entieres, %u %% des lignes envoyees\n",
                   (unsigned)n, (unsigned)(sa - p_s), (unsigned)(pa - p_p), (unsigned)(co - p_c),
                   n ? (unsigned)((uint64_t)(li - p_l) * 100 / ((uint64_t)n * 480)) : 0u);
        p_s = sa; p_p = pa; p_c = co; p_l = li;
    }
    s_dessin_max = 0;                                 // maximum sur la periode suivante
    // reserve des piles en memoire interne (octets jamais utilises depuis le demarrage), taches
    // ratees, allocations PSRAM refusees : de quoi reduire ces piles plus tard sans risque
    LOG.printf("[P4] piles internes libres : reseau %u/16384, son %u/4096, boucle %u/12288 | taches non creees %u | PSRAM refusee %u (dernier %u o)\n",
               s_h_reseau ? (unsigned)uxTaskGetStackHighWaterMark(s_h_reseau) : 0u,
               s_h_audio ? (unsigned)uxTaskGetStackHighWaterMark(s_h_audio) : 0u,
               s_h_loop ? (unsigned)uxTaskGetStackHighWaterMark(s_h_loop) : 0u,
               (unsigned)s_taches_ratees, (unsigned)s_ps_repli, (unsigned)s_ps_repli_taille);
}

// memoire DMA interne apres chaque etape du demarrage (trouver ce qui la consomme)
static void trace_dma(const char *etape)
{
    static size_t avant = 0;
    size_t l = heap_caps_get_free_size(MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    LOG.printf("[P4] DMA apres %-22s : %6u o libres (bloc %6u)%s%d\n", etape, (unsigned)l,
               (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL),
               avant ? ", ecart " : "", avant ? (int)l - (int)avant : 0);
    avant = l;
}

// ---- commandes du moniteur serie (une lettre) ----
static void commandes_serie()
{
    while (Serial.available()) {
        int c = Serial.read();
        if (c == 'c' || c == 'C') { cap::demander("serie"); LOG.println("[KIWI] Copie d'ecran demandee"); }
        else if (c == 's' || c == 'S') { cap::nouvelle_session(); LOG.println("[KIWI] Nouvelle session de copies d'ecran"); }
        else if (c == 'd' || c == 'D') diag_p4();
        else if (c == 'h' || c == '?') LOG.println("[KIWI] Commandes : c = copie d'ecran, s = nouvelle session, d = diagnostic P4");
    }
}

// P4 : pile de loop() (dessin 800 x 480, etalonnage) ; la S3 tournait avec 8 Ko.
// placee ici, juste avant setup(), et NON plus en tete du fichier : la macro definit une fonction, et
// l'Arduino IDE insere ses prototypes automatiques devant la PREMIERE fonction du croquis. En tete, ils se
// retrouvaient avant les #include (WiFi.h, plateforme.h) : erreurs "arduino_event_id_t" et "PlatMoniteur".
SET_LOOP_TASK_STACK_SIZE(12 * 1024);   // 12 Ko : 4 Ko de memoire DMA rendus au Wi-Fi

void setup()
{
    // port USB natif : tampon d'envoi de 2 Ko et attente limitee a 2 ms par essai (au plus ~40 ms par
    // ligne si le PC ne lit pas, au lieu de 2 s par caractere). Port serie classique (UART) : inchange.
#if ARDUINO_USB_CDC_ON_BOOT && ARDUINO_USB_MODE
    Serial.setTxBufferSize(2048);
#endif
    Serial.begin(115200);
#if ARDUINO_USB_CDC_ON_BOOT
    Serial.setTxTimeoutMs(2);
#endif
    LOG.init();
    delay(200);
    lire_raison();
    LOG.printf("\n[KIWI] Client KiwiSDR %s (ESP32-P4, GUITION JC4880P443C_I_W)\n", KIWI_VERSION);
    LOG.printf("[KIWI] Demarrage : %s\n", s_raison);
    bn_rapport();                                     // ce que faisait chaque tache avant un plantage
    // malloc() ordinaire en PSRAM d'abord, quelle que soit la taille (et pas seulement a partir
    // de 4 Ko). Les paquets lwIP, les sockets, les tampons des clients Wi-Fi/HTTP et les petits blocs vont ainsi en PSRAM
    // au lieu de grignoter la memoire DMA interne dont ESP-Hosted a besoin. Les pilotes qui font du DMA (SDIO, ecran,
    // JPEG, I2S, SD) demandent leur memoire explicitement (heap_caps) et ne sont pas concernes. Secours : memoire interne.
    heap_caps_malloc_extmem_enable(0);
    heap_caps_register_failed_alloc_callback(alloc_echec);
    mbedtls_platform_set_calloc_free(tls_calloc, tls_free);   // avant toute connexion chiffree
    LOG.printf("[P4] Tableaux de travail en PSRAM : %s (PSRAM au tas : %s)\n", esp_ptr_external_ram(&s_temoin_ps[0]) ? "oui" : "NON (memoire interne)",
               s_ps_tot == 1 ? "avant les constructeurs" : (s_ps_tot == 2 ? "deja faite" : "echec"));

    pinMode(PA_PIN, OUTPUT);
    digitalWrite(PA_PIN, LOW);                        // haut-parleur muet pendant le demarrage
    s_prefs.begin("kiwi", false);
    nvs_bilan();                                      // place restante dans la memoire des reglages
    // Propagation du jour (NOAA) : "noaa" = 1 pendant la lecture. S'il vaut encore 1 ici, la carte a redemarre
    // en pleine lecture : on la coupe (3) au lieu de recommencer a chaque demarrage. 2 : coupee par l'utilisateur.
    {
        uint8_t g = s_prefs.getUChar("noaa", 0);
        if (g == 1) { g = 3; s_prefs.putUChar("noaa", 3); LOG.println("[KIWI] Propagation NOAA : la carte a redemarre pendant la lecture -> lecture coupee (page web, Reglages, pour la remettre)"); }
        s_noaa = g;
    }
    cfg::charger();
    geo::init();

    // 1) Wi-Fi par le C6 EN PREMIER : ESP-Hosted prend sa memoire DMA interne avant l'ecran, la SD et le son
    //    (lecon des essais sur la carte). La garde ESP-Hosted est installee avant la premiere initialisation du Wi-Fi.
    delay(1500);                                      // laisse le C6 demarrer
    LOG.printf("[P4] Garde ESP-Hosted R%d : %d\n", GPT_KIWI_HOSTED_GUARD_VERSION, kiwi_hosted_guard_probe());
    trace_dma("demarrage");
    // la pile Wi-Fi ne recopie pas sa configuration dans la NVS (avant le premier WiFi.mode).
    // Avec ESP-Hosted, le coeur Arduino 3.3.10 le force deja (nvs_enable = false) : c'est dit ici pour le portage.
    WiFi.persistent(false);
    wifi_suivre();                                    // premier appel : STA (reseau enregistre) ou point d'acces
    trace_dma("Wi-Fi (ESP-Hosted)");
    {
        KiwiHostedGuardStats g = kiwi_hosted_guard_stats();
        LOG.printf("[P4] Hosted : PSRAM %u, ligne de cache %u, horloge SDIO %u kHz (resultat %d), DMA libre %u o (bloc %u)\n",
                   (unsigned)g.psram_ready, (unsigned)g.cache_line, (unsigned)g.clock_khz, (int)g.clock_result,
                   (unsigned)heap_caps_get_free_size(MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL),
                   (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL));
    }

    // 2) ecran : en panne, la radio continue (portail web, son)
    s_ecran_ok = ecr::init();
    trace_dma("ecran DSI + PPA");
    if (!s_ecran_ok) LOG.printf("[KIWI] Ecran indisponible : %s (le portail web et le son restent actifs)\n", ecr::panne());
    if (!init_tampons()) {
        LOG.println("[KIWI] Memoire PSRAM insuffisante pour l'image : arret");
        for (;;) delay(1000);
    }
    plat_luminosite(cfg::R.luminosite);
    gfx::init(s_tampon[0]);
    trace_dma("images PSRAM");

    // 3) bus I2C partage, tactile (etalonnage au premier demarrage)
    if (init_bus()) {
        s_tactile_ok = tac::init(s_bus);
        if (!s_tactile_ok) LOG.println("[KIWI] Tactile GT911 introuvable");
        else if (!charger_etalon() && s_ecran_ok) etalonner();
    } else {
        LOG.println("[KIWI] Bus I2C en echec (tactile et codec)");
    }

    trace_dma("I2C + tactile");
    // 4) carte SD puis copies d'ecran
    init_sd();
    trace_dma("carte SD");
    if (!cap::init()) LOG.printf("[KIWI] Copies d'ecran indisponibles : %s\n", cap::derniere_raison());
    trace_dma("copies d'ecran");

    aud::init();
    wf::init();
    srv::init();
    { int n = sta::charger(); LOG.printf("[KIWI] Stations : %d (%s)\n", n, sta::source()); }
    owl::charger_sd();
    vhf::init();
    LOG.printf("[KIWI] Canaux VHF : %d (%s)\n", vhf::nb(), vhf::source());
    dec::init();
    f8::init();
    wr::init();
    kw::init();
    fm::init();
    mot::init();
    trace_dma("modules radio");

    // 5) son : I2S puis codec (MCLK doit tourner avant le codec)
    if (init_i2s()) {
        xTaskCreatePinnedToCore(tache_audio, "audio", 4096, NULL, 6, &s_h_audio, 0);
        delay(30);
        if (!s_bus || !init_codec()) LOG.println("[KIWI] Codec ES8311 absent");
    } else {
        LOG.println("[KIWI] I2S en echec");
    }
    plat_ampli(cfg::R.ampli_bas);
    trace_dma("son I2S + codec");

    ui::init();
    trace_dma("interface");

    // coeur 0 : reseau (TLS, portail) ; coeur 1 : moteur, moniteur, ecran, interface
    xTaskCreatePinnedToCore(tache_reseau, "reseau", 16384, NULL, 3, &s_h_reseau, 0);
    trace_dma("tache reseau");
    // piles en PSRAM pour les taches qui n'ecrivent jamais en flash (moteur : decodeurs + SD ; ecran :
    // PPA + DMA) : 14 Ko de memoire interne DMA rendus au Wi-Fi. Secours en memoire interne.
    if (xTaskCreatePinnedToCoreWithCaps(tache_moteur, "moteur", 8192, NULL, 1, NULL, 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS)
        xTaskCreatePinnedToCore(tache_moteur, "moteur", 8192, NULL, 1, NULL, 1);
    if (xTaskCreatePinnedToCoreWithCaps(tache_moniteur, "moniteur", 6144, NULL, 2, NULL, 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS)
        xTaskCreatePinnedToCore(tache_moniteur, "moniteur", 6144, NULL, 2, NULL, 1);
    if (s_double) {
        s_sem_pret = xSemaphoreCreateBinary();
        s_sem_libre = xSemaphoreCreateBinary();
        xSemaphoreGive(s_sem_libre);
        if (xTaskCreatePinnedToCoreWithCaps(tache_ecran, "ecran", 6144, NULL, 2, NULL, 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS)
            xTaskCreatePinnedToCore(tache_ecran, "ecran", 6144, NULL, 2, NULL, 1);
    }
    trace_dma("autres taches");
    LOG.printf("[KIWI] Pret - PSRAM libre %u Ko, interne %u Ko, DMA %u o\n",
                  (unsigned)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024),
                  (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024),
                  (unsigned)heap_caps_get_free_size(MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL));
    LOG.println("[KIWI] Moniteur serie : c = copie d'ecran, s = nouvelle session, d = diagnostic P4");
}

void loop()
{
    if (!s_h_loop) s_h_loop = xTaskGetCurrentTaskHandle();   // pile de la boucle surveillee
    // 15 images par seconde (10 pendant le FT8), comme la version S3 : le dessin 800 x 480 et la rotation PPA
    // tiennent largement dans ce temps et laissent le coeur 1 aux decodeurs.
    {
        static uint32_t t_img = 0;
        uint32_t periode = f8::en_decodage() ? 200 : (f8::actif() ? 100 : 66);   // 5 images/s pendant un decodage FT8
        uint32_t ecoule = millis() - t_img;
        if (ecoule < periode) vTaskDelay(pdMS_TO_TICKS(periode - ecoule));
        t_img = millis();
    }
    commandes_serie();
    if (s_etalonner) {
        s_etalonner = false;
        if (s_tactile_ok && s_ecran_ok) etalonner();
    }
    bn(BN_LOOP, 1);                                   // boite noire
    int x = 0, y = 0;
    int x2 = 0, y2 = 0;
    int doigts = s_tactile_ok ? tac::lire(&x, &y, &x2, &y2) : 0;
    // le tactile rend des pixels physiques (800 x 480) ; l'interface travaille en logique (400 x 240)
    x /= gfx::S; y /= gfx::S; x2 /= gfx::S; y2 /= gfx::S;
    ui::second_doigt(doigts == 2, x2, y2);              // avant toucher() : pincement a deux doigts
    ui::toucher(doigts >= 1, x, y);

    gfx::fb = s_tampon[s_courant];
    bn(BN_LOOP, 2);
    if (s_bn_ok) s_bn.ecran = (uint8_t)ui::numero_ecran();
    {
        uint32_t t0 = micros();
        ui::image(millis());
        uint32_t d = micros() - t0;                   // temps de dessin d'une image (moniteur, ligne [P4])
        s_dessin_us = (s_dessin_us * 7 + d) / 8;
        if (d > s_dessin_max) s_dessin_max = d;
    }

    if (s_double) {
        bn(BN_LOOP, 3);
        xSemaphoreTake(s_sem_libre, portMAX_DELAY);
        s_a_envoyer = s_courant;
        xSemaphoreGive(s_sem_pret);
        s_courant ^= 1;
    } else {
        bn(BN_LOOP, 4);
        envoyer(s_tampon[0]);
    }
}
