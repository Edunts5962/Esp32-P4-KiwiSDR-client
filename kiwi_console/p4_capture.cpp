// =====================================================================
// p4_capture.cpp - voir p4_capture.h
// Gros transferts (images, archive ZIP) : petit serveur web a part sur le
// port 8080, dans sa propre tache (coeur 1, basse priorite). Le portail du
// port 80 tourne dans la tache reseau, qui fait aussi vivre la liaison
// KiwiSDR : un telechargement de plusieurs Mo y couperait le son.
// =====================================================================
#include <Arduino.h>
#include <SD_MMC.h>
#include <WiFi.h>
#include <WebServer.h>
#include "p4_capture.h"
#include "p4_carte.h"
#include "plateforme.h"
#include "interface.h"
#include "zip_flux.h"
#include "esp_heap_caps.h"
#include "freertos/semphr.h"
#include <time.h>
#if __has_include("driver/jpeg_encode.h")
#include "driver/jpeg_encode.h"
#define CAP_JPEG 1
#else
#define CAP_JPEG 0
#endif

namespace cap {

static const char *RACINE = "/kiwi/captures";
static const size_t BRUT = (size_t)p4::ECRAN_L * p4::ECRAN_H * 2;
static const size_t MAX_JPEG = 640 * 1024;
static const int MAX_FICHIERS = 999;                    // par session

static uint8_t *s_entree = nullptr, *s_sortie = nullptr;
static size_t s_cap_sortie = 0;
static uint8_t *s_dernier = nullptr;                    // derniere copie (PSRAM), pour /api/p4/screenshot.jpg
static size_t s_n_dernier = 0;
static SemaphoreHandle_t s_signal = nullptr, s_verrou = nullptr;
static volatile bool s_demande = false, s_occupe = false, s_bouton = true;
static volatile int s_session = 0, s_nombre = 0, s_ecran = 0;
static volatile uint32_t s_total = 0, s_echecs = 0;
static const char *s_raison = "";
static char s_dernier_nom[48] = "";
#if CAP_JPEG
static jpeg_encoder_handle_t s_jpeg = nullptr;
#endif

uint32_t total() { return s_total; }
uint32_t echecs() { return s_echecs; }
const char *derniere_raison() { return s_raison; }
bool bouton() { return s_bouton; }
void bouton_regler(bool oui) { s_bouton = oui; }

void etat(int *session, int *nombre, bool *occupee)
{
    *session = s_session;
    *nombre = s_nombre;
    *occupee = s_occupe || s_demande;
}

void demander(const char *origine)
{
    if (!s_signal) { s_raison = "encodeur JPEG absent"; return; }
    if (s_occupe || s_demande) return;                  // une copie a la fois
    s_demande = true;
    Serial.printf("[CAPTURE] demandee (%s)\n", origine ? origine : "?");
}

void nouvelle_session()
{
    s_session = 0;                                     // la prochaine copie ouvre un nouveau dossier
    s_nombre = 0;
}

// noms courts des ecrans (noms de fichiers : lettres A-Z seulement)
static const char *nom_fichier_ecran(int e)
{
    static const char *N[18] = { "RADIO", "MENU", "RECEPTEURS", "FREQUENCE", "DECODEURS", "REGLAGES", "FAVORIS", "WIFI",
                                 "FM", "FMLISTE", "CANAUX", "FMTROUVEES", "QUOI", "CARTE", "WEBRADIO", "MEMOIRE", "STATIONSAM",
                                 "NOTES" };   // + memoire, stations AM, notes de version
    return e >= 0 && e < 18 ? N[e] : "ECRAN";
}

void cadre(const uint16_t *image)
{
    if (!s_demande || s_occupe || !image || !s_entree) return;
    memcpy(s_entree, image, BRUT);                     // ~1 ms : l'interface continue aussitot
    s_ecran = ui::numero_ecran();
    s_demande = false;
    s_occupe = true;
    xSemaphoreGive(s_signal);
}

// ---- carte SD ----
static bool session_valide(const char *n)
{
    if (!n || strlen(n) != 5 || n[0] != 'S') return false;
    for (int i = 1; i < 5; i++) if (n[i] < '0' || n[i] > '9') return false;
    return true;
}

static bool fichier_valide(const char *n)
{
    size_t l = n ? strlen(n) : 0;
    if (l < 10 || l > 36 || strcmp(n + l - 4, ".jpg")) return false;
    for (int i = 0; i < 4; i++) if (n[i] < '0' || n[i] > '9') return false;
    if (n[4] != '_') return false;
    for (size_t i = 5; i < l - 4; i++) if (!((n[i] >= 'A' && n[i] <= 'Z') || (n[i] >= '0' && n[i] <= '9'))) return false;
    return true;
}

static int plus_grande_session()
{
    int m = 0;
    File d = SD_MMC.open(RACINE);
    if (!d || !d.isDirectory()) return 0;
    for (File f = d.openNextFile(); f; f = d.openNextFile()) {
        const char *n = f.name();
        const char *b = strrchr(n, '/');
        b = b ? b + 1 : n;
        if (f.isDirectory() && session_valide(b)) { int v = atoi(b + 1); if (v > m) m = v; }
    }
    return m;
}

static bool ouvrir_session()
{
    if (!SD_MMC.exists("/kiwi")) SD_MMC.mkdir("/kiwi");
    if (!SD_MMC.exists(RACINE) && !SD_MMC.mkdir(RACINE)) return false;
    int s = plus_grande_session() + 1;
    if (s > 9999) return false;
    char p[40];
    snprintf(p, sizeof p, "%s/S%04d", RACINE, s);
    if (!SD_MMC.mkdir(p)) return false;
    s_session = s;
    s_nombre = 0;
    Serial.printf("[CAPTURE] nouvelle session %s\n", p);
    return true;
}

static bool ecrire_sd(const uint8_t *d, size_t n, char *nom, size_t nn)
{
    if (!plat_sd()) { s_raison = "pas de carte SD (copie gardee en memoire)"; return false; }
    if (!s_session && !ouvrir_session()) { s_raison = "dossier de session impossible a creer"; return false; }
    if (s_nombre >= MAX_FICHIERS && !ouvrir_session()) { s_raison = "session pleine"; return false; }
    char chemin[80];
    snprintf(nom, nn, "S%04d/%04d_%s.jpg", s_session, s_nombre + 1, nom_fichier_ecran(s_ecran));
    snprintf(chemin, sizeof chemin, "%s/%s", RACINE, nom);
    File f = SD_MMC.open(chemin, FILE_WRITE);
    if (!f) { s_raison = "fichier impossible a creer"; return false; }
    size_t e = f.write(d, n);
    f.close();
    if (e != n) { s_raison = "ecriture incomplete sur la SD"; SD_MMC.remove(chemin); return false; }
    s_nombre = s_nombre + 1;
    return true;
}

// ---- tache de fond : encodage et ecriture ----
static void tache(void *)
{
    for (;;) {
        xSemaphoreTake(s_signal, portMAX_DELAY);
        uint32_t t0 = millis();
        uint32_t n = 0;
        bool ok = false;
#if CAP_JPEG
        // moteur JPEG cree pour chaque copie puis libere   : il ne garde pas de memoire
        // interne DMA entre deux copies (reserve du Wi-Fi). Copie refusee si la reserve est trop basse.
        esp_err_t e = ESP_FAIL;
        bool moteur = false;
        if (heap_caps_get_free_size(MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL) < p4::DMA_LIBRE_MIN) {
            s_raison = "memoire DMA trop basse (reserve du Wi-Fi)";
        } else {
            jpeg_encode_engine_cfg_t eng = {};
            eng.timeout_ms = 500;
            moteur = jpeg_new_encoder_engine(&eng, &s_jpeg) == ESP_OK;
            if (!moteur) { s_jpeg = nullptr; s_raison = "encodeur JPEG indisponible"; }
        }
        jpeg_encode_cfg_t c = {};
        c.src_type = JPEG_ENCODE_IN_FORMAT_RGB565;
        c.sub_sample = JPEG_DOWN_SAMPLING_YUV444;
        c.image_quality = 95;
        c.width = p4::ECRAN_L;
        c.height = p4::ECRAN_H;
        if (moteur) e = jpeg_encoder_process(s_jpeg, &c, s_entree, BRUT, s_sortie, s_cap_sortie, &n);
        if (moteur && (e != ESP_OK || n < 4)) {                      // image trop chargee pour le tampon : qualite reduite
            c.image_quality = 80;
            e = jpeg_encoder_process(s_jpeg, &c, s_entree, BRUT, s_sortie, s_cap_sortie, &n);
        }
        ok = e == ESP_OK && n >= 4 && n <= s_cap_sortie && s_sortie[0] == 0xFF && s_sortie[1] == 0xD8
             && s_sortie[n - 2] == 0xFF && s_sortie[n - 1] == 0xD9;
        if (moteur) { jpeg_del_encoder_engine(s_jpeg); s_jpeg = nullptr; }
        if (!ok && moteur) { s_raison = "encodage JPEG en echec"; Serial.printf("[CAPTURE] encodage JPEG en echec (%s)\n", esp_err_to_name(e)); }
#endif
        uint32_t t1 = millis();
        if (ok) {
            xSemaphoreTake(s_verrou, portMAX_DELAY);    // copie pour /api/p4/screenshot.jpg
            if (s_dernier) { memcpy(s_dernier, s_sortie, n); s_n_dernier = n; }
            xSemaphoreGive(s_verrou);
            char nom[48];
            if (ecrire_sd(s_sortie, n, nom, sizeof nom)) {
                snprintf(s_dernier_nom, sizeof s_dernier_nom, "%s", nom);
                s_total = s_total + 1;
                s_raison = "";
                Serial.printf("[CAPTURE] %s/%s : %u octets, JPEG %u ms, SD %u ms\n", RACINE, nom, (unsigned)n,
                              (unsigned)(t1 - t0), (unsigned)(millis() - t1));
            } else {
                s_echecs = s_echecs + 1;
                Serial.printf("[CAPTURE] JPEG %u octets garde en memoire, pas sur la SD : %s\n", (unsigned)n, s_raison);
            }
        } else s_echecs = s_echecs + 1;
        s_occupe = false;
    }
}

bool init()
{
#if CAP_JPEG
    jpeg_encode_memory_alloc_cfg_t ce = {}, cs = {};
    ce.buffer_direction = JPEG_ENC_ALLOC_INPUT_BUFFER;
    cs.buffer_direction = JPEG_ENC_ALLOC_OUTPUT_BUFFER;
    size_t ne = 0;
    s_entree = (uint8_t *)jpeg_alloc_encoder_mem(BRUT, &ce, &ne);
    s_sortie = (uint8_t *)jpeg_alloc_encoder_mem(MAX_JPEG, &cs, &s_cap_sortie);
    s_dernier = (uint8_t *)heap_caps_malloc(MAX_JPEG, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!s_entree || ne < BRUT || !s_sortie || s_cap_sortie < 64 * 1024 || !s_dernier) {
        Serial.println("[CAPTURE] memoire PSRAM insuffisante : copies d'ecran desactivees");
        return false;
    }
    s_signal = xSemaphoreCreateBinary();
    s_verrou = xSemaphoreCreateMutex();
    if (!s_signal || !s_verrou) return false;
    // pile en PSRAM (la tache n'ecrit jamais en flash), secours en memoire interne
    if (xTaskCreatePinnedToCoreWithCaps(tache, "capture", 6144, nullptr, 1, nullptr, 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS
        && xTaskCreatePinnedToCore(tache, "capture", 6144, nullptr, 1, nullptr, 1) != pdPASS) return false;
    Serial.println("[CAPTURE] pret : JPEG materiel 800 x 480, qualite 95, dossier /kiwi/captures");
    return true;
#else
    Serial.println("[CAPTURE] pas d'encodeur JPEG dans ce SDK");
    return false;
#endif
}

// =====================================================================
// Portail web
// =====================================================================
static WebServer *s_w80 = nullptr;
static WebServer s_g(8080);                            // galerie : gros transferts

static void cors(WebServer &w) { w.sendHeader("Access-Control-Allow-Origin", "*"); w.sendHeader("Cache-Control", "no-store"); }

static bool memoire_ok()
{
    // reserve DMA interne (Wi-Fi par le C6) : on ne lance pas un gros envoi si elle est deja basse
    return heap_caps_get_free_size(MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL) >= p4::DMA_LIBRE_MIN + 8192;
}

static void api_capture(WebServer &w)
{
    cors(w);
    if (!s_signal) { w.send(503, "text/plain", "Copies d'ecran indisponibles"); return; }
    if (s_occupe || s_demande) { w.send(409, "text/plain", "Copie en cours"); return; }
    demander("web");
    w.send(202, "text/plain", "Copie demandee");
}

static void api_etat(WebServer &w)
{
    cors(w);
    char b[320];
    snprintf(b, sizeof b, "{\"dispo\":%s,\"occupee\":%s,\"session\":%d,\"nombre\":%d,\"total\":%u,\"echecs\":%u,"
             "\"dernier\":\"%s\",\"raison\":\"%s\",\"sd\":%s,\"bouton\":%s,\"memoire\":%s}",
             s_signal ? "true" : "false", (s_occupe || s_demande) ? "true" : "false", (int)s_session, (int)s_nombre,
             (unsigned)s_total, (unsigned)s_echecs, s_dernier_nom, s_raison, plat_sd() ? "true" : "false",
             s_bouton ? "true" : "false", s_n_dernier ? "true" : "false");
    w.send(200, "application/json", b);
}

// sessions, la plus recente d'abord : [{"s":"S0003","n":12,"o":1834567},...]
static void api_liste(WebServer &w)
{
    cors(w);
    if (!plat_sd()) { w.send(503, "text/plain", "Pas de carte SD"); return; }
    static PS_TAB(int, num, [200]);
    static PS_TAB(uint32_t, nb, [200]); static PS_TAB(uint32_t, oc, [200]);
    int k = 0;
    File d = SD_MMC.open(RACINE);
    if (d && d.isDirectory())
        for (File f = d.openNextFile(); f && k < 200; f = d.openNextFile()) {
            const char *n = f.name();
            const char *b = strrchr(n, '/');
            b = b ? b + 1 : n;
            if (!f.isDirectory() || !session_valide(b)) continue;
            num[k] = atoi(b + 1); nb[k] = 0; oc[k] = 0;
            for (File g = f.openNextFile(); g; g = f.openNextFile())
                if (!g.isDirectory()) { nb[k]++; oc[k] += g.size(); }
            k++;
        }
    for (int i = 1; i < k; i++)                        // tri decroissant
        for (int j = i; j > 0 && num[j] > num[j - 1]; j--) {
            int t = num[j]; num[j] = num[j - 1]; num[j - 1] = t;
            uint32_t u = nb[j]; nb[j] = nb[j - 1]; nb[j - 1] = u;
            u = oc[j]; oc[j] = oc[j - 1]; oc[j - 1] = u;
        }
    String o = "[";
    for (int i = 0; i < k; i++) {
        char e[80];
        snprintf(e, sizeof e, "%s{\"s\":\"S%04d\",\"n\":%u,\"o\":%u}", i ? "," : "", num[i], (unsigned)nb[i], (unsigned)oc[i]);
        o += e;
    }
    o += "]";
    w.send(200, "application/json", o);
}

// fichiers d'une session (tries par nom), 60 par page : {"s":"S0003","total":75,"f":[{"f":"0001_RADIO.jpg","o":123456},...]}
static int lister_session(const char *ses, zipf::Entree *e, int max)
{
    char p[40];
    snprintf(p, sizeof p, "%s/%s", RACINE, ses);
    File d = SD_MMC.open(p);
    if (!d || !d.isDirectory()) return -1;
    int k = 0;
    for (File f = d.openNextFile(); f && k < max; f = d.openNextFile()) {
        const char *n = f.name();
        const char *b = strrchr(n, '/');
        b = b ? b + 1 : n;
        if (f.isDirectory() || !fichier_valide(b)) continue;
        snprintf(e[k].nom, sizeof e[k].nom, "%s/%s", ses, b);
        e[k].taille = f.size();
        e[k].crc = 0;
        e[k].decalage = 0;
        k++;
    }
    for (int i = 1; i < k; i++)
        for (int j = i; j > 0 && strcmp(e[j].nom, e[j - 1].nom) < 0; j--) { zipf::Entree t = e[j]; e[j] = e[j - 1]; e[j - 1] = t; }
    return k;
}

static zipf::Entree *s_ent = nullptr;                  // [MAX_FICHIERS] en PSRAM (une requete a la fois par serveur)
static SemaphoreHandle_t s_ent_verrou = nullptr;

static void api_page(WebServer &w)
{
    cors(w);
    String ses = w.arg("session");
    int off = w.arg("off").toInt();
    if (!session_valide(ses.c_str())) { w.send(400, "text/plain", "Session invalide"); return; }
    if (!plat_sd() || !s_ent) { w.send(503, "text/plain", "Pas de carte SD"); return; }
    xSemaphoreTake(s_ent_verrou, portMAX_DELAY);
    int n = lister_session(ses.c_str(), s_ent, MAX_FICHIERS);
    if (n < 0) { xSemaphoreGive(s_ent_verrou); w.send(404, "text/plain", "Session inconnue"); return; }
    if (off < 0) off = 0;
    String o = "{\"s\":\"" + ses + "\",\"total\":" + String(n) + ",\"f\":[";
    for (int i = off; i < n && i < off + 60; i++) {
        char e[96];
        snprintf(e, sizeof e, "%s{\"f\":\"%s\",\"o\":%u}", i > off ? "," : "", s_ent[i].nom + 6, (unsigned)s_ent[i].taille);
        o += e;
    }
    xSemaphoreGive(s_ent_verrou);
    o += "]}";
    w.send(200, "application/json", o);
}

static void api_session(WebServer &w)
{
    cors(w);
    nouvelle_session();
    w.send(200, "text/plain", "Nouvelle session : elle commence a la prochaine copie");
}

static void api_bouton(WebServer &w)
{
    cors(w);
    bool oui = w.arg("oui") != "0";
    s_bouton = oui;
    uint8_t v = oui ? 2 : 1;                           // 0 : jamais enregistre
    plat_nvs_ecrire("cap_bouton", &v, 1);
    w.send(200, "text/plain", oui ? "Bouton photo affiche" : "Bouton photo masque");
}

static void api_fichier(WebServer &w)
{
    String n = w.arg("name");
    int sl = n.indexOf('/');
    if (sl != 5 || !session_valide(n.substring(0, 5).c_str()) || !fichier_valide(n.c_str() + 6)) { w.send(400, "text/plain", "Nom invalide"); return; }
    if (!plat_sd()) { w.send(503, "text/plain", "Pas de carte SD"); return; }
    if (!memoire_ok()) { w.send(503, "text/plain", "Memoire DMA basse : reessaie dans un instant"); return; }
    File f = SD_MMC.open(String(RACINE) + "/" + n);
    if (!f) { w.send(404, "text/plain", "Introuvable"); return; }
    w.sendHeader("Access-Control-Allow-Origin", "*");
    w.sendHeader("Cache-Control", "max-age=3600");
    if (w.hasArg("dl")) w.sendHeader("Content-Disposition", "attachment; filename=\"" + n.substring(0, 5) + "_" + n.substring(6) + "\"");
    w.streamFile(f, "image/jpeg");
    f.close();
}

static void api_ecran_jpg(WebServer &w)
{
    if (!s_verrou || !s_n_dernier) { cors(w); w.send(404, "text/plain", "Aucune copie d'ecran depuis le demarrage"); return; }
    if (!memoire_ok()) { cors(w); w.send(503, "text/plain", "Memoire DMA basse : reessaie dans un instant"); return; }
    xSemaphoreTake(s_verrou, portMAX_DELAY);
    size_t n = s_n_dernier;
    uint8_t *c = (uint8_t *)heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (c) memcpy(c, s_dernier, n);
    xSemaphoreGive(s_verrou);
    if (!c) { w.send(503, "text/plain", "Memoire"); return; }
    cors(w);
    w.setContentLength(n);
    w.send(200, "image/jpeg", "");
    WiFiClient cl = w.client();
    for (size_t i = 0; i < n && cl.connected();) {
        size_t m = n - i > 4096 ? 4096 : n - i;
        size_t e = cl.write(c + i, m);
        if (!e) break;
        i += e;
    }
    free(c);
}

// archive ZIP d'une session (images stockees telles quelles)
static void api_zip(WebServer &w)
{
    String ses = w.arg("session");
    if (!session_valide(ses.c_str())) { w.send(400, "text/plain", "Session invalide"); return; }
    if (!plat_sd() || !s_ent) { w.send(503, "text/plain", "Pas de carte SD"); return; }
    if (!memoire_ok()) { w.send(503, "text/plain", "Memoire DMA basse : reessaie dans un instant"); return; }
    xSemaphoreTake(s_ent_verrou, portMAX_DELAY);
    int n = lister_session(ses.c_str(), s_ent, MAX_FICHIERS);
    if (n <= 0) { xSemaphoreGive(s_ent_verrou); w.send(404, "text/plain", "Session vide ou inconnue"); return; }
    uint8_t *tampon = (uint8_t *)heap_caps_malloc(8192, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!tampon) { xSemaphoreGive(s_ent_verrou); w.send(503, "text/plain", "Memoire"); return; }
    uint16_t h = 0, d = 0;
    time_t t = (time_t)plat_epoch();
    if (t) { struct tm tm; localtime_r(&t, &tm); zipf::dos(tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday, tm.tm_hour, tm.tm_min, tm.tm_sec, &h, &d); }
    else zipf::dos(1980, 1, 1, 0, 0, 0, &h, &d);
    uint32_t total = zipf::taille_totale(s_ent, n);
    w.sendHeader("Access-Control-Allow-Origin", "*");
    w.sendHeader("Content-Disposition", "attachment; filename=\"captures_" + ses + ".zip\"");
    w.setContentLength(total);
    w.send(200, "application/zip", "");
    WiFiClient cl = w.client();
    auto envoyer = [&](const uint8_t *p, size_t m) -> bool {
        while (m) {
            if (!cl.connected()) return false;
            size_t e = cl.write(p, m);
            if (!e) { delay(5); continue; }
            p += e; m -= e;
        }
        return true;
    };
    uint32_t pos = 0;
    bool ok = true;
    for (int i = 0; i < n && ok; i++) {
        s_ent[i].decalage = pos;
        size_t m = zipf::entete_local(tampon, s_ent[i], h, d);
        ok = envoyer(tampon, m); pos += m;
        File f = SD_MMC.open(String(RACINE) + "/" + s_ent[i].nom);
        uint32_t reste = s_ent[i].taille, crc = 0;
        while (ok && reste) {
            size_t q = f ? f.read(tampon, reste > 8192 ? 8192 : reste) : 0;
            if (!q) { memset(tampon, 0, 8192); q = reste > 8192 ? 8192 : reste; }   // fichier tronque : on garde la taille annoncee
            crc = zipf::crc32(crc, tampon, q);
            ok = envoyer(tampon, q);
            reste -= q; pos += q;
        }
        if (f) f.close();
        s_ent[i].crc = crc;
        m = zipf::descripteur(tampon, s_ent[i]);
        if (ok) ok = envoyer(tampon, m);
        pos += m;
    }
    uint32_t debut = pos;
    for (int i = 0; i < n && ok; i++) { size_t m = zipf::central(tampon, s_ent[i], h, d); ok = envoyer(tampon, m); pos += m; }
    if (ok) { size_t m = zipf::fin(tampon, n, pos - debut, debut); ok = envoyer(tampon, m); }
    free(tampon);
    xSemaphoreGive(s_ent_verrou);
    Serial.printf("[CAPTURE] archive %s : %d images, %u octets %s\n", ses.c_str(), n, (unsigned)total, ok ? "envoyes" : "(envoi interrompu)");
}

// le port 80 renvoie les gros transferts vers la galerie (port 8080)
static void vers_galerie(WebServer &w, const char *chemin)
{
    String u = "http://" + w.client().localIP().toString() + ":8080" + chemin;
    if (w.args()) {
        u += "?";
        for (int i = 0; i < w.args(); i++) { if (i) u += "&"; u += w.argName(i) + "=" + w.arg(i); }
    }
    w.sendHeader("Location", u);
    w.send(302, "text/plain", "");
}

static void routes(WebServer &w, bool galerie)
{
    WebServer *p = &w;
    w.on("/api/p4/capture", HTTP_POST, [p] { api_capture(*p); });
    w.on("/api/p4/capture/status", HTTP_GET, [p] { api_etat(*p); });
    w.on("/api/p4/capture/session", HTTP_POST, [p] { api_session(*p); });
    w.on("/api/p4/capture/bouton", HTTP_POST, [p] { api_bouton(*p); });
    w.on("/api/p4/capture/list", HTTP_GET, [p] { api_liste(*p); });
    w.on("/api/p4/capture/page", HTTP_GET, [p] { api_page(*p); });
    if (galerie) {
        w.on("/api/p4/capture/file", HTTP_GET, [p] { api_fichier(*p); });
        w.on("/api/p4/capture/zip", HTTP_GET, [p] { api_zip(*p); });
        w.on("/api/p4/screenshot.jpg", HTTP_GET, [p] { api_ecran_jpg(*p); });
        w.onNotFound([p] { cors(*p); p->send(404, "text/plain", "Galerie des copies d'ecran : voir le portail (port 80)"); });
    } else {
        w.on("/api/p4/capture/file", HTTP_GET, [p] { vers_galerie(*p, "/api/p4/capture/file"); });
        w.on("/api/p4/capture/zip", HTTP_GET, [p] { vers_galerie(*p, "/api/p4/capture/zip"); });
        w.on("/api/p4/screenshot.jpg", HTTP_GET, [p] { vers_galerie(*p, "/api/p4/screenshot.jpg"); });
    }
}

static void tache_galerie(void *)
{
    // attend le reseau (box ou point d'acces), puis sert les transferts
    while (plat_wifi_etat() != WIFI_OK && plat_wifi_etat() != WIFI_POINT_ACCES) vTaskDelay(pdMS_TO_TICKS(500));
    s_g.begin();
    Serial.printf("[CAPTURE] galerie : http://%s:8080/\n", plat_wifi_ip());
    for (;;) {
        s_g.handleClient();
        vTaskDelay(pdMS_TO_TICKS(5));
    }
}

void web(WebServer &s)
{
    s_w80 = &s;
    routes(s, false);
    static bool lance = false;
    if (lance) return;
    lance = true;
    uint8_t v = 0;
    if (plat_nvs_lire("cap_bouton", &v, 1) && v) s_bouton = v == 2;
    s_ent_verrou = xSemaphoreCreateMutex();
    s_ent = (zipf::Entree *)heap_caps_malloc(sizeof(zipf::Entree) * MAX_FICHIERS, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    routes(s_g, true);
    if (xTaskCreatePinnedToCoreWithCaps(tache_galerie, "galerie", 8192, nullptr, 1, nullptr, 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS)
        xTaskCreatePinnedToCore(tache_galerie, "galerie", 8192, nullptr, 1, nullptr, 1);
}

}  // namespace cap
