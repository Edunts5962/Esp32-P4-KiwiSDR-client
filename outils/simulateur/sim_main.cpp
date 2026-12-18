// sim_main.cpp - simulateur PC du client KiwiSDR (meme code que la carte pour
// le protocole, l'audio, le waterfall, les decodeurs et les ecrans).
//
// Il joue le role du recepteur KiwiSDR : il fabrique de vraies trames
// "MSG", "SND" (son compresse IMA-ADPCM) et "W/F" (waterfall), les donne au
// code de la carte, rejoue un scenario tactile et enregistre des captures.
//
//   g++ -std=c++17 -O2 -I../../firmware/kiwi_console sim_main.cpp \
//       ../../firmware/kiwi_console/{gfx,polices,interface,kiwi,fm,fmliste,owrxliste,vhf,geo,audio,cascade,serveurs,stations,decodeurs,moteur,reglages}.cpp -o sim
//   ./sim <dossier_images>
#include "gfx.h"
#include "interface.h"
#include "kiwi.h"
#include "audio.h"
#include "cascade.h"
#include "serveurs.h"
#include "decodeurs.h"
#include "moteur.h"
#include "reglages.h"
#include "plateforme.h"
#include "vhf.h"
#include "geo.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <vector>

static uint32_t g_ms = 0;
static std::map<std::string, std::vector<uint8_t>> g_nvs;
static int g_wifi = WIFI_OK;
static std::vector<uint8_t> g_fichier;
static std::string g_nom_fichier;

uint32_t plat_ms() { return g_ms; }
void plat_journal(const char *, const char *, const char *) {}
void plat_luminosite(int) {}
void plat_volume(int) {}
void plat_ampli(bool) {}
void plat_etalonner() {}
bool plat_nvs_lire(const char *k, void *b, size_t n)
{
    auto it = g_nvs.find(k);
    if (it == g_nvs.end() || it->second.size() != n) return false;
    memcpy(b, it->second.data(), n);
    return true;
}
// comme la carte : n = 0 efface ; g_nvs_plein simule une memoire des reglages pleine (ecriture refusee)
static bool g_nvs_plein = false;
static uint32_t g_nvs_echecs = 0, g_nvs_ecritures = 0;
void plat_nvs_effacer(const char *k) { g_nvs.erase(k); }
bool plat_nvs_ecrire(const char *k, const void *b, size_t n)
{
    if (!n) { g_nvs.erase(k); return true; }
    auto it = g_nvs.find(k);
    if (it != g_nvs.end() && it->second.size() == n && !memcmp(it->second.data(), b, n)) return true;
    if (g_nvs_plein) { g_nvs_echecs++; printf("[SIM] NVS pleine : %s refuse\n", k); return false; }
    g_nvs_ecritures++;
    g_nvs[k] = std::vector<uint8_t>((const uint8_t *)b, (const uint8_t *)b + n);
    return true;
}
uint32_t plat_nvs_echecs() { return g_nvs_echecs; }
bool plat_nvs_bilan(uint32_t *u, uint32_t *d, uint32_t *t)
{
    uint32_t o = 0;
    for (auto &e : g_nvs) o += 1 + (uint32_t)(e.second.size() + 31) / 32;
    *u = o; *t = 630; *d = o + 126 < 630 ? 630 - 126 - o : 0;
    return true;
}
size_t plat_nvs_taille(const char *k) { auto it = g_nvs.find(k); return it == g_nvs.end() ? 0 : it->second.size(); }
int plat_wifi_etat() { return g_wifi; }
const char *plat_wifi_nom() { return g_wifi == WIFI_POINT_ACCES ? "KiwiSDR-ES3C28P" : "Maison"; }
const char *plat_wifi_ip() { return g_wifi == WIFI_POINT_ACCES ? "192.168.4.1" : "192.168.1.50"; }
int plat_wifi_rssi() { return -58; }
const char *plat_wifi_mdp() { return "kiwisdr123"; }
void plat_wifi_oublier() {}
static bool g_liste = false;
void plat_liste_telecharger() { g_liste = true; }
bool plat_liste_en_cours() { return g_liste; }
bool plat_sd() { return true; }
const char *plat_sd_etat() { return "29,6 Go libres sur 31,9 Go"; }
bool plat_sd_formater() { return true; }
bool plat_sd_relire() { return true; }
// mesures factices du moniteur (la carte les prend dans FreeRTOS)
bool plat_moniteur(PlatMoniteur *m)
{
    *m = PlatMoniteur{};
    m->numero = plat_ms() / 1000;
    m->t_ms = plat_ms();
    m->cpu[0] = 97; m->cpu[1] = 88;
    snprintf(m->tache[0], sizeof m->tache[0], "ecran"); m->tache_pct[0] = 61;
    snprintf(m->tache[1], sizeof m->tache[1], "loopTask"); m->tache_pct[1] = 80;
    m->ram_libre = 79428; m->ram_bloc = 31732; m->psram_libre = 4935000;
    snprintf(m->pile_nom, sizeof m->pile_nom, "audio"); m->pile_min = 1520;
    m->ram_min = 46000; m->wifi_coupures = 1; m->relances = 2;
    return true;
}
bool plat_fichier_ouvrir(const char *c) { g_nom_fichier = c; g_fichier.clear(); return true; }
bool plat_fichier_ecrire(const void *d, size_t n) { g_fichier.insert(g_fichier.end(), (const uint8_t *)d, (const uint8_t *)d + n); return true; }
bool plat_fichier_ecrire_a(size_t p, const void *d, size_t n) { if (p + n > g_fichier.size()) return false; memcpy(&g_fichier[p], d, n); return true; }
void plat_fichier_fermer() { printf("[SIM] fichier %s : %zu octets\n", g_nom_fichier.c_str(), g_fichier.size()); }
static std::map<std::string, std::string> g_textes;      // petits fichiers de la "carte SD"
char *plat_texte_lire(const char *chemin, size_t max)
{
    auto it = g_textes.find(chemin);
    if (it == g_textes.end()) return nullptr;
    size_t n = it->second.size() < max ? it->second.size() : max;
    char *t = (char *)malloc(n + 1);
    memcpy(t, it->second.data(), n);
    t[n] = 0;
    return t;
}
bool plat_texte_ecrire(const char *chemin, const char *d, size_t n) { g_textes[chemin] = std::string(d, n); return true; }
bool plat_texte_ajouter(const char *chemin, const char *d, size_t n) { g_textes[chemin] += std::string(d, n); return true; }
void *plat_malloc_ps(size_t n) { return malloc(n); }
void plat_free_ps(void *p) { free(p); }
void plat_fm_liste_telecharger() {}
bool plat_fm_liste_en_cours() { return false; }
int g_mol_crans = 0; bool g_mol_appui = false;   // bouton rotatif simule
bool plat_molette(int *crans, bool *appui) { *crans = g_mol_crans; g_mol_crans = 0; *appui = g_mol_appui; return true; }
void plat_vhf_liste_telecharger() {}
bool plat_vhf_liste_en_cours() { return false; }
uint32_t g_epoch = 1794514320;   // 12 novembre 2026, 20:12 UTC
uint32_t plat_epoch() { return g_epoch; }
uint64_t plat_epoch_ms() { return g_epoch ? (uint64_t)g_epoch * 1000 + g_ms : 0; }   // avance avec le temps simule
const char *plat_raison_demarrage() { return "mise sous tension"; }
int plat_noaa() { return 0; }
void plat_noaa_regler(bool) {}
void plat_horodatage(char *s, size_t n) { snprintf(s, n, "20261108-0612"); }

// ------------------------------------------------------------- captures
static uint16_t fb[gfx::PL * gfx::PH];
static const char *g_dossier = ".";

static void ppm(const char *nom)
{
    char chemin[512];
    snprintf(chemin, sizeof chemin, "%s/%s.ppm", g_dossier, nom);
    FILE *f = fopen(chemin, "wb");
    if (!f) return;
    fprintf(f, "P6\n%d %d\n255\n", gfx::PL, gfx::PH);
    for (int i = 0; i < gfx::PL * gfx::PH; i++) {
        uint16_t c = fb[i];
        uint8_t r = (c >> 11) << 3, g = ((c >> 5) & 63) << 2, b = (c & 31) << 3;
        r |= r >> 5; g |= g >> 6; b |= b >> 5;
        fputc(r, f); fputc(g, f); fputc(b, f);
    }
    fclose(f);
}

// ------------------------------------------------------------- copies d'ecran (P4) : une image PPM par demande
static bool g_cap_dem = false;
static int g_cap_n = 0;
void plat_capture_demander(const char *) { g_cap_dem = true; }
void plat_capture_cadre(const uint16_t *)
{
    if (!g_cap_dem) return;
    g_cap_dem = false;
    char nom[32];
    snprintf(nom, sizeof nom, "capture_%02d", ++g_cap_n);
    ppm(nom);                                           // l'image telle qu'elle est a cet instant (sans le bouton photo)
}
void plat_capture_session() { g_cap_n = 0; }
bool plat_radio_auto() { return true; }
// tests a la demande (factices)
int g_tests_wifi = 0, g_tests_liaison = 0;
bool plat_test_wifi() { g_tests_wifi++; printf("[SIM] test WiFi demande\n"); return true; }
bool plat_test_liaison() { g_tests_liaison++; printf("[SIM] test liaison demande\n"); return true; }
bool plat_capture_bouton() { return true; }
void plat_capture_etat(int *s, int *n, bool *o) { *s = 1; *n = g_cap_n; *o = g_cap_dem; }

// ------------------------------------------------------------- faux KiwiSDR
static const int16_t PAS[89] = {
    7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45,
    50, 55, 60, 66, 73, 80, 88, 97, 107, 118, 130, 143, 157, 173, 190, 209, 230,
    253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658, 724, 796, 876, 963,
    1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327,
    3660, 4026, 4428, 4871, 5358, 5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487,
    12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767 };
static const int8_t AJ[16] = { -1, -1, -1, -1, 2, 4, 6, 8, -1, -1, -1, -1, 2, 4, 6, 8 };
struct Codeur { int idx = 0, prec = 0; };

static uint8_t coder(Codeur &e, int s)
{
    int pas = PAS[e.idx], d = s - e.prec;
    uint8_t c = 0;
    if (d < 0) { c = 8; d = -d; }
    int diff = pas >> 3;
    if (d >= pas) { c |= 4; d -= pas; diff += pas; }
    pas >>= 1;
    if (d >= pas) { c |= 2; d -= pas; diff += pas; }
    pas >>= 1;
    if (d >= pas) { c |= 1; diff += pas; }
    e.prec += (c & 8) ? -diff : diff;
    if (e.prec > 32767) e.prec = 32767;
    if (e.prec < -32768) e.prec = -32768;
    e.idx += AJ[c];
    if (e.idx < 0) e.idx = 0;
    if (e.idx > 88) e.idx = 88;
    return c;
}

static Codeur g_codeur;
static uint32_t g_seq = 0;
static bool g_restart = false;      // "SET reinit" recu -> prochain paquet marque RESTART (0x20)
double g_rms_sortie = 0;            // niveau du son joue pendant le dernier avancer() (essais)

static void msg_kiwi(int canal, const char *t)
{
    std::vector<uint8_t> m = { 'M', 'S', 'G', ' ' };
    m.insert(m.end(), t, t + strlen(t));
    kw::recu(canal, m.data(), m.size());
}

static void snd(const int16_t *s, int n, float rssi)
{
    std::vector<uint8_t> f = { 'S', 'N', 'D', (uint8_t)(0x10 | (g_restart ? 0x20 : 0)) };
    g_restart = false;
    for (int i = 0; i < 4; i++) f.push_back((g_seq >> (8 * i)) & 255);
    g_seq++;
    uint16_t sm = (uint16_t)((rssi + 127) * 10);
    f.push_back(sm >> 8);
    f.push_back(sm & 255);
    for (int i = 0; i + 1 < n; i += 2) {
        uint8_t a = coder(g_codeur, s[i]), b = coder(g_codeur, s[i + 1]);
        f.push_back(a | (b << 4));
    }
    kw::recu(kw::SND, f.data(), f.size());
}

static float bruit() { return (rand() / (float)RAND_MAX - 0.5f) * 2; }

float g_sim_niveau = 0;        // les signaux simules sont plus forts (+) ou plus faibles (-) : un recepteur mieux ou moins bien place
// le simulateur se comporte comme un KiwiSDR : il applique "SET zoom= cf=" avec ~300 ms de retard, et
// chaque ligne dit ou elle commence (x_bin, en points du zoom 14) et son zoom (drapeaux)
static int g_srv_zoom = 0; static float g_srv_cf = 15000;
static int g_att_zoom = -1; static float g_att_cf = 0; static uint32_t g_att_t = 0;
static void ligne_wf(int t)
{
    {   // la demande de la carte arrive au serveur, qui l'applique ~300 ms plus tard
        float dcf; int dz;
        kw::cascade_demandee(&dcf, &dz);
        bool neuve = g_att_zoom >= 0 ? (dz != g_att_zoom || fabsf(dcf - g_att_cf) > 1e-3f) : (dz != g_srv_zoom || fabsf(dcf - g_srv_cf) > 1e-3f);
        if (neuve) { g_att_zoom = dz; g_att_cf = dcf; g_att_t = g_ms + 300; }
    }
    if (g_att_zoom >= 0 && g_ms >= g_att_t) { g_srv_zoom = g_att_zoom; g_srv_cf = g_att_cf; g_att_zoom = -1; }
    float sp = 30000.0f / (1 << g_srv_zoom), cf = g_srv_cf;
    uint32_t xb = (uint32_t)((cf - sp / 2) / 30000.0 * 1024.0 * 16384.0 + 0.5), fz = (uint32_t)g_srv_zoom;
    std::vector<uint8_t> f = { 'W', '/', 'F', 0 };
    for (int i = 0; i < 4; i++) f.push_back((xb >> (8 * i)) & 255);
    for (int i = 0; i < 4; i++) f.push_back((fz >> (8 * i)) & 255);
    for (int i = 0; i < 4; i++) f.push_back(0);
    for (int k = 0; k < 1024; k++) {
        float fk = cf - sp / 2 + sp * k / 1024;
        float db = -118 + 4 * bruit();
        auto sig = [&](float f0, float larg, float niv) {
            float d = (fk - f0) / larg;
            if (d * d < 9) db = fmaxf(db, niv + g_sim_niveau - 6 * d * d);
        };
        sig(7074.0f + 1.0f, 1.2f, -85 + 3 * bruit());                 // FT8
        if ((t / 3) % 4) sig(7030.5f, 0.15f, -80);                      // CW
        sig(7093.0f, 1.4f, ((t / 6) % 5) ? -78 : -110);                 // phonie
        sig(7121.0f, 0.12f, -90); sig(7121.17f, 0.12f, -92);            // RTTY
        sig(7150.0f, 4.0f, -95 + 2 * bruit());
        sig(6070.4f, 0.03f, -72); sig(6070.4f, 3.5f, -95 + 2 * bruit());   // station AM decalee de +400 Hz (calage)
        if (t % 40 > 20) sig(7040.0f + (t % 40) * 0.05f, 0.4f, -100);
        int v = (int)(db + 255 + 13);
        f.push_back(v < 0 ? 0 : (v > 255 ? 255 : v));
    }
    kw::recu(kw::WF, f.data(), f.size());
    if (getenv("SIMWF") && t % 20 == 0) printf("[SIMWF] serveur z%d cf %.3f | affiche cf %.3f larg %.3f\n", g_srv_zoom, g_srv_cf, kw::cascade_centre_khz(), kw::cascade_largeur_khz());
}

// ---- morse et RTTY synthetiques
static std::vector<int16_t> morse(const char *txt, float fhz, float wpm, float fs, float snr)
{
    static const char *T[36] = { ".-", "-...", "-.-.", "-..", ".", "..-.", "--.", "....", "..", ".---", "-.-", ".-..", "--",
                                 "-.", "---", ".--.", "--.-", ".-.", "...", "-", "..-", "...-", ".--", "-..-", "-.--", "--..",
                                 "-----", ".----", "..---", "...--", "....-", ".....", "-....", "--...", "---..", "----." };
    std::vector<int16_t> o;
    float pt = 1.2f / wpm;
    double ph = 0;
    auto ton = [&](float d, bool on) {
        int n = (int)(d * fs);
        for (int i = 0; i < n; i++) {
            float v = on ? 0.5f * sinf((float)ph) : 0;
            ph += 2 * M_PI * fhz / fs;
            o.push_back((int16_t)((v + 0.5f * bruit() / snr) * 20000));
        }
    };
    ton(0.5f, false);
    for (const char *p = txt; *p; p++) {
        if (*p == ' ') { ton(pt * 4, false); continue; }
        int i = (*p >= 'A' && *p <= 'Z') ? *p - 'A' : (*p >= '0' && *p <= '9' ? 26 + *p - '0' : -1);
        if (i < 0) continue;
        for (const char *c = T[i]; *c; c++) { ton(*c == '.' ? pt : 3 * pt, true); ton(pt, false); }
        ton(pt * 2, false);
    }
    ton(0.6f, false);
    return o;
}

static std::vector<int16_t> rtty(const char *txt, float centre, float shift, float baud, float fs)
{
    static const char *LT = "\0E\nA SIU\rDRJNFCKTZLWHYPQOBG\0MXV";
    std::vector<int16_t> o;
    double ph = 0;
    float mark = centre - shift / 2, space = centre + shift / 2;
    auto bit = [&](bool m, float nb) {
        int n = (int)(nb * fs / baud);
        for (int i = 0; i < n; i++) {
            ph += 2 * M_PI * (m ? mark : space) / fs;
            o.push_back((int16_t)((0.5f * sinf((float)ph) + 0.05f * bruit()) * 20000));
        }
    };
    bit(true, 20);
    for (const char *p = txt; *p; p++) {
        int code = 4;
        for (int k = 0; k < 32; k++) if (LT[k] == *p && k) { code = k; break; }
        bit(false, 1);
        for (int b = 0; b < 5; b++) bit((code >> b) & 1, 1);
        bit(true, 1.5f);
    }
    bit(true, 10);
    return o;
}

// ------------------------------------------------------------- scenario
static void avancer(int ms_total, const std::vector<int16_t> *audio = nullptr, size_t *pos = nullptr)
{
    // une image toutes les 33 ms ; le faux Kiwi envoie le son (blocs de 1024) et le waterfall
    static int t_wf = 0;
    static int16_t sortie[2 * 240];
    double e2 = 0;
    long ne = 0;
    for (int t = 0; t < ms_total; t += 33) {
        g_ms += 33;
        // ~400 echantillons a 12 kHz toutes les 33 ms
        static int16_t bloc[400];
        for (int i = 0; i < 400; i++) {
            int16_t v = (int16_t)(800 * bruit());
            if (audio && pos && *pos < audio->size()) v = (*audio)[(*pos)++];
            bloc[i] = v;
        }
        snd(bloc, 400, -79);
        if ((g_ms / 120) % 2 == 0) ligne_wf(t_wf++);
        for (int k = 0; k < 6; k++) {                                      // 33 ms a 48 kHz
            aud::lire_sortie(sortie, 240);
            for (int i = 0; i < 240; i++) { e2 += (double)sortie[2 * i] * sortie[2 * i]; ne++; }
        }
        kw::tic(g_ms);
        char m[192];
        for (int c = 0; c < 2; c++) while (kw::sortant(c, m, sizeof m)) {
            printf("[%s] %s\n", c ? "W/F" : "SND", m);
            { int z; float cfz; if (c == 1 && sscanf(m, "SET zoom=%d cf=%f", &z, &cfz) == 2) { g_att_zoom = z; g_att_cf = cfz; g_att_t = g_ms + 300; } }
            if (c == 0 && !strcmp(m, "SET reinit")) { g_codeur = Codeur(); g_restart = true; }   // comme le KiwiSDR
        }
        for (int k = 0; k < 3; k++) mot::etape(g_ms);
    }
    g_rms_sortie = ne ? sqrt(e2 / ne) : 0;
}

static int g_anim = 0;
static void film(int images, int dx)
{
    // images pour l'animation : le waterfall defile, puis on glisse le doigt
    char nom[64];
    for (int i = 0; i < images; i++) {
        avancer(66);
        gfx::fb = fb;
        if (dx && i == images / 3) ui::toucher(true, 220, 160);
        if (dx && i > images / 3 && i < images / 3 + 20) ui::toucher(true, 220 - (i - images / 3) * dx / 20, 160);
        if (dx && i == images / 3 + 20) ui::toucher(false, 220 - dx, 160);
        ui::image(g_ms);
        snprintf(nom, sizeof nom, "anim_%04d", g_anim++);
        ppm(nom);
    }
}

static void image(const char *nom)
{
    gfx::fb = fb;
    ui::image(g_ms);
    if (nom) ppm(nom);
}

static void tap(int x, int y, int duree = 80)
{
    gfx::fb = fb;
    ui::toucher(true, x, y);
    for (int t = 0; t < duree; t += 33) { g_ms += 33; ui::toucher(true, x, y); ui::image(g_ms); }
    for (int k = 0; k < 2; k++) { g_ms += 33; ui::toucher(false, x, y); ui::image(g_ms); }
}

static void glisser(int x0, int y0, int x1, int y1)
{
    gfx::fb = fb;
    ui::toucher(true, x0, y0);
    for (int i = 1; i <= 10; i++) {
        g_ms += 33;
        ui::toucher(true, x0 + (x1 - x0) * i / 10, y0 + (y1 - y0) * i / 10);
        ui::image(g_ms);
    }
    for (int k = 0; k < 2; k++) { g_ms += 33; ui::toucher(false, x1, y1); ui::image(g_ms); }
}

// tuile du menu (3 x 3) : 0 Radio, 1 Radio FM, 2 Recepteurs, 3 Quoi ecouter, 4 Favoris, 5 Decodeurs,
// 6 Enregistrer, 7 Reglages, 8 WiFi
static void tuile(int k) { tap(6 + (k % 3) * 131 + 63, 31 + (k / 3) * 71 + 33); }

// le temps passe et l'ecran est redessine (ce qui avance aussi la mesure des bandes)
static void vivre(int ms) { for (int t = 0; t < ms; t += 33) { avancer(33); ui::image(g_ms); } }

static void liste_factice()
{
    // une entree au format de rx.linkfanel.net, une au format de kiwisdr.com/public
    srv::debut_liste();
    const char *js[] = {
        "var kiwisdr_com =", "[", "\t{",
        "\t\t\"name\":\"Récepteur Centre, boucle magnétique\",", "\t\t\"loc\":\"Bourges, France\",",
        "\t\t\"gps\":\"(47.00, 2.00)\",", "\t\t\"users\":\"3\",", "\t\t\"users_max\":\"8\",",
        "\t\t\"offline\":\"no\",", "\t\t\"url\":\"http://bretagne.example.net:8073\"", "\t},",
        "\t{", "\t\t\"name\":\"Twente &amp; co\",", "\t\t\"loc\":\"Enschede\",", "\t\t\"gps\":\"(52.24, 6.85)\",",
        "\t\t\"users\":\"7\",", "\t\t\"users_max\":\"8\",", "\t\t\"url\":\"http://twente.example.org:8073\"", "\t},",
        "\t{", "\t\t\"name\":\"Hors ligne\",", "\t\t\"offline\":\"yes\",", "\t\t\"url\":\"http://off.example:8073\"", "\t},",
        "\t{", "\t\t\"name\":\"Jura suisse\",", "\t\t\"loc\":\"Neuchâtel\",", "\t\t\"gps\":\"(46.99, 6.93)\",",
        "\t\t\"users\":\"5\",", "\t\t\"users_max\":\"8\",", "\t\t\"url\":\"http://jura.example.ch:8073\"", "\t},",
        "\t{", "\t\t\"name\":\"Cornouailles (plein)\",", "\t\t\"loc\":\"Truro\",", "\t\t\"gps\":\"(50.26, -5.05)\",",
        "\t\t\"users\":\"4\",", "\t\t\"users_max\":\"4\",", "\t\t\"url\":\"http://cornwall.example.uk:8073\"", "\t},",
        "\t{", "\t\t\"name\":\"Bavière\",", "\t\t\"loc\":\"Munich\",", "\t\t\"gps\":\"(48.14, 11.58)\",",
        "\t\t\"users\":\"2\",", "\t\t\"users_max\":\"8\",", "\t\t\"url\":\"http://bayern.example.de:8074\"", "\t},",
        "\t{", "\t\t\"name\":\"Nouvelle-Zélande\",", "\t\t\"loc\":\"Wellington\",", "\t\t\"gps\":\"(-41.29, 174.78)\",",
        "\t\t\"users\":\"1\",", "\t\t\"users_max\":\"4\",", "\t\t\"url\":\"http://nz.example.nz:8073\"", "\t},",
        "\t{", "\t\t\"name\":\"Virginie\",", "\t\t\"loc\":\"USA\",", "\t\t\"gps\":\"(37.5, -77.4)\",",
        "\t\t\"users\":\"0\",", "\t\t\"users_max\":\"4\",", "\t\t\"url\":\"https://virginia.example.com\"", "\t},",
        "]", ";",
        // format HTML
        "<div class='cl-entry'>", "<div class='cl-info'>", "<!-- name=Récepteur des Alpes -->",
        "<!-- loc=Grenoble -->", "<!-- gps=(45.19, 5.72) -->", "<!-- users=1 -->", "<!-- users_max=4 -->",
        "<!-- offline=no -->", "<a href='http://alpes.example.fr:8073' target='_blank'>http://alpes.example.fr:8073</a>",
        nullptr };
    for (int i = 0; js[i]; i++) srv::ligne_liste(js[i]);
    srv::fin_liste(true);
    g_liste = false;
}

int main(int argc, char **argv)
{
    if (argc > 1) g_dossier = argv[1];
    gfx::init(fb);
    cfg::charger();
    geo::init();
    aud::init();
    wf::init();
    srv::init();
    dec::init();
    kw::init();
    mot::init();
    vhf::init();
    // anciens formats enregistres (20 favoris avec cases vides, 12 recepteurs perso) : ils
    // doivent etre relus puis reecrits une fois au format court, sans perte
    {
        struct FavT { double f; uint8_t mode; uint8_t libre; uint16_t bp; uint16_t port; char hote[64]; char nom[48]; char mdp[24]; char chemin[48]; };
        std::vector<uint8_t> v(sizeof(FavT) * 20, 0);
        FavT *t = (FavT *)v.data();
        int cases[3] = { 0, 4, 11 };
        for (int k = 0; k < 3; k++) { t[cases[k]].f = 7074 + k; t[cases[k]].port = 8073; snprintf(t[cases[k]].hote, 64, "kiwi%d.example", k); snprintf(t[cases[k]].nom, 48, "Favori %d", k); }
        g_nvs["favoris2"] = v;
        struct PersoT { char nom[48]; char hote[64]; char mdp[24]; uint16_t port; };
        std::vector<uint8_t> w(sizeof(PersoT) * 12, 0);
        PersoT *p = (PersoT *)w.data();
        snprintf(p[0].hote, 64, "perso1.example"); p[0].port = 8073; snprintf(p[0].nom, 48, "Perso 1");
        snprintf(p[3].hote, 64, "perso2.example"); p[3].port = 8073; snprintf(p[3].nom, 48, "Perso 2");
        g_nvs["perso"] = w;
        g_nvs["moniteur"] = std::vector<uint8_t>(1, 1);
        printf("[SIM] avant : favoris2 %zu o (taille d'un favori %zu), perso %zu o\n", g_nvs["favoris2"].size(), sizeof(FavT), g_nvs["perso"].size());
    }
    srv::init();                                        // relit "perso" (conversion)
    ui::init();
    printf("[SIM] apres : favoris2 %zu o, perso %zu o, moniteur %s, favoris lus %d, perso lus %d\n",
           g_nvs.count("favoris2") ? g_nvs["favoris2"].size() : 0, g_nvs.count("perso") ? g_nvs["perso"].size() : 0,
           g_nvs.count("moniteur") ? "ENCORE LA" : "efface", ui::nb_favoris(), srv::nb_perso());

    // --- 1. ecran d'accueil sans recepteur
    image("01_sans_recepteur");

    // --- 2. liste publique (les deux formats)
    liste_factice();
    printf("[SIM] %d recepteurs dans la liste : %s\n", srv::nb_publics(), srv::etat_liste());
    for (int i = 0; i < srv::nb_publics(); i++) {
        const srv::Serveur *v[1000];
        int n = srv::filtrer(srv::PROCHES, v, 1000);
        if (i == 0) for (int k = 0; k < n; k++) printf("       %-40s %s:%u  %u km  %u/%u  region %u\n", v[k]->nom, v[k]->hote, v[k]->port, v[k]->km, v[k]->users, v[k]->umax, v[k]->region);
    }
    tap(200, 146);                                      // bouton "Recepteurs"
    image("02_recepteurs");

    // --- recherche dans les recepteurs (clavier minimal) puis adresse a la main
    {
        static const char *CL = "1234567890AZERTYUIOPQSDFGHJKLMWXCVBN.-:\b";
        auto touche = [&](char ch) {
            const char *q = strchr(CL, ch);
            if (!q) return;
            int k = (int)(q - CL), r = k / 10, c = k % 10;
            tap(2 + c * 396 / 10 + 19, 118 + r * 24 + 11);
        };
        ui::ouvrir_ecran(2);                            // E_RECEPTEURS
        for (int i = 0; i < 3; i++) image("02r_tmp");
        image("02r_recepteurs_loupe");
        tap(348, 13);
        image("02a_recherche_vide");
        touche('A'); touche('L');
        image("02b_recherche_al");
        tap(50, 214 + 11);                              // masquer le clavier
        image("02c_recherche_sans_clavier");
        tap(150, 13);                                   // champ : clavier
        for (int i = 0; i < 2; i++) touche('\b');
        for (const char *t = "KIWI.EXEMPLE.FR:8073"; *t; t++) touche(*t);
        image("02d_adresse_a_la_main");
        for (int i = 0; i < 25; i++) touche('\b');
        tap(15, 13);                                    // retour : la liste normale
        image("02e_retour_liste");
        ui::ouvrir_ecran(0);
    }

    // --- 3. connexion au premier de la liste (le plus proche)
    tap(150, 56 + 14);
    kw::tic(g_ms);
    printf("[SIM] etat : %s\n", kw::message());
    kw::ouvert(kw::SND);
    kw::ouvert(kw::WF);
    msg_kiwi(kw::SND, "version_maj=1 version_min=826");
    msg_kiwi(kw::SND, "bandwidth=30000000");
    msg_kiwi(kw::SND, "audio_rate=12000");
    msg_kiwi(kw::SND, "sample_rate=12001.135");
    msg_kiwi(kw::WF, "wf_setup");
    avancer(4000);
    printf("[SIM] etat : %s, reserve %d ms, coupures %u\n", kw::message(), aud::reserve_ms(), (unsigned)aud::coupures());
    msg_kiwi(kw::WF, "mkr=[{\"t\":4},{\"g\":1,\"f\":7093.000,\"lo\":0,\"hi\":0,\"o\":0,\"s\":0,\"fl\":3,\"b\":0,\"e\":2400,"
                     "\"c\":\"F\",\"l\":\"F\",\"t\":\"\",\"i\":\"Radioamateurs%20LSB\"},{\"g\":2,\"f\":7030.500,\"fl\":4,\"i\":\"Balise%20CW\"},"
                     "{\"g\":3,\"f\":7121.000,\"fl\":2,\"i\":\"DDK9%20RTTY%20m%C3%A9t%C3%A9o\"},{\"g\":4,\"f\":7150.000,\"fl\":0,\"i\":\"Radio%20Exemple\"},"
                     "{\"g\":5,\"f\":7074.000,\"fl\":2,\"i\":\"FT8\"}]");
    avancer(300);
    image("03_radio");
    film(70, 90);
    // les vues du spectre (bouton « Vue »), puis la loupe tactile (appui long)
    {
        static const char *N[6] = { "03v0_courbe", "03v1_ligne", "03v2_barres", "03v3_moy_max", "03v4_phosphore", "03v5_loupe_audio" };
        for (int v = 0; v < 6; v++) {
            vivre(1500);
            image(N[v]);
            tap(216, 227);
        }
        vivre(300);
        gfx::fb = fb;
        for (int t = 0; t < 1200; t += 33) { g_ms += 33; avancer(33); ui::toucher(true, 230, 80); ui::image(g_ms); }
        for (int t = 0; t < 400; t += 33) { g_ms += 33; avancer(33); ui::toucher(true, 236, 80); ui::image(g_ms); }
        image("03w_loupe_tactile");
        for (int k = 0; k < 2; k++) { g_ms += 33; ui::toucher(false, 236, 80); ui::image(g_ms); }
        vivre(300);
        image("03x_apres_loupe");
    }

    // --- 4. glisser sur le waterfall (accord), zoom
    glisser(200, 160, 120, 160);
    avancer(1500);
    image("04_radio_accord");
    printf("[SIM] frequence apres glisser : %.3f kHz\n", cfg::R.freq_khz);
    tap(372, 227);                                      // zoom +
    avancer(1500);
    image("05_radio_zoom");

    // --- 5. menus lateraux puis menu des tuiles
    glisser(100, 110, 100, 80);                         // barre centrale vers le haut
    vivre(200);
    image("03b_barre_haute");
    glisser(100, 80, 100, 110);
    vivre(200);
    tap(15, 13);
    vivre(300);
    image("05a_menu_general");
    tap(211, 15);                                       // photo depuis le menu ouvert
    vivre(300);
    image("05c_photo_menu_ouvert");
    tap(385, 13);
    vivre(300);
    image("05b_menu_contextuel");
    tap(300, 221);                                      // Spectre et waterfall >
    vivre(300);
    image("05d_options_spectre");
    tap(385, 13);
    vivre(100);
    ui::ouvrir_ecran(1);
    image("06_menu");

    // --- stations AM sures + AM auto
    ui::ouvrir_ecran(0); vivre(200);
    tap(15, 13); vivre(300);
    image("05e_menu_tuiles_am");
    tap(66, 136); vivre(300);                           // tuile "Stations AM"
    image("05f_stations_am");
    glisser(150, 180, 150, 90); vivre(600);
    image("05g_stations_am_bas");
    glisser(150, 90, 150, 200); vivre(600);
    tap(150, 66);                                       // 1re ligne : ecouter ici
    vivre(7000);                                        // calage sur la porteuse (+400 Hz)
    image("05h_station_am_ecoute");
    printf("[SIM] AM apres calage : %.3f kHz mode %d zoom %d\n", cfg::R.freq_khz, cfg::R.mode, cfg::R.zoom);
    printf("[SIM] AM : %.1f kHz mode %d bp %u\n", cfg::R.freq_khz, cfg::R.mode, (unsigned)cfg::R.bp[cfg::R.mode]);
    tap(385, 13); vivre(300); tap(300, 146); vivre(300); // Audio : panneau avec AM auto
    image("05i_panneau_am_auto");
    tap(385, 13); vivre(200); tap(300, 146); vivre(200); // referme
    // --- reception IQ Expert + DSP (le simulateur n'envoie pas d'IQ : retour automatique attendu)
    tap(385, 13); vivre(300);
    tap(300, 71); vivre(600);                            // Smart RX -> IQ Expert
    tap(300, 96); vivre(200);                            // DSP : Auto
    image("05j_menu_reception_iq");
    tap(385, 13); vivre(200);
    avancer(2000);
    tap(385, 13); vivre(300); tap(300, 146); vivre(300);
    image("05k_panneau_iq_demarrage");
    avancer(9000);
    image("05l_panneau_iq_retour_auto");
    tap(385, 13); vivre(200); tap(300, 146); vivre(200); // referme
    tap(385, 13); vivre(300);
    tap(300, 71); vivre(600); tap(300, 71); vivre(600);  // IQ -> Direct -> Smart RX
    for (int k = 0; k < 4; k++) { tap(300, 96); vivre(600); }   // DSP : Auto -> ... -> Arret
    tap(385, 13); vivre(200);

    // --- 6. frequence
    tuile(3);                                           // Quoi ecouter : estimation, puis mesure
    vivre(300);
    image("18_quoi_ecouter");
    tap(362, 40);                                       // Mesurer
    vivre(4000);
    image("19_quoi_mesure");
    for (int i = 0; i < 60 && kw::cascade_forcee(); i++) vivre(1000);
    vivre(3500);
    image("20_quoi_mesure_faite");
    tap(360, 12);                                       // bouton Frequence (clavier)
    tap(203 + 31, 32 + 19);                             // 1
    tap(203 + 65 + 31, 32 + 41 * 2 + 19);               // 8
    tap(203 + 31, 32 + 19);                             // 1
    tap(203 + 65 + 31, 32 + 41 * 3 + 19);               // 0
    tap(203 + 31, 32 + 41 * 3 + 19);                    // ,
    tap(203 + 65 * 2 + 31, 32 + 41 * 1 + 19);           // 6
    image("07_frequence");
    tap(299, 216);                                      // OK
    printf("[SIM] frequence saisie : %.3f kHz\n", cfg::R.freq_khz);

    // --- 7. decodeur CW : son morse a 700 Hz, 18 mots/min
    ui::ouvrir_ecran(1);                                // menu
    vivre(100);
    tuile(5);                                           // Decodeurs
    std::vector<int16_t> cw = morse("CQ CQ DE F4XYZ F4XYZ K", 700, 18, 12000, 6);
    size_t pos = 0;
    avancer(1200, &cw, &pos);
    dec::caler();
    pos = 0;
    avancer((int)(cw.size() / 12.0) + 3000, &cw, &pos);
    image("08_decodeur_cw");
    printf("[SIM] CW decode : \"%s\" (%s)\n", dec::texte(), dec::info1());

    // --- 8. RTTY 45,45 bauds, shift 170 Hz
    tap(38 + 56 + 26, 13);                              // onglet RTTY
    std::vector<int16_t> rt = rtty("RYRYRY CQ CQ DE DDK9 QSL ", 1500, 170, 45.45f, 12000);
    pos = 0;
    avancer(1500, &rt, &pos);
    dec::caler();
    pos = 0;
    avancer((int)(rt.size() / 12.0) + 1500, &rt, &pos);
    image("09_decodeur_rtty");
    printf("[SIM] RTTY decode : \"%s\" (tonalite %.0f Hz)\n", dec::texte(), dec::tonalite_hz());

    // --- 9. FAX : barres verticales
    tap(38 + 112 + 26, 13);
    std::vector<int16_t> fax;
    {
        double ph = 0;
        for (int l = 0; l < 120; l++)
            for (int i = 0; i < 6000; i++) {
                float x = i / 6000.0f;
                float g = (fmodf(x * 8 + l * 0.02f, 1.0f) < 0.5f) ? 1 : 0;
                if (l > 40 && l < 60 && x > 0.3f && x < 0.7f) g = 0.5f;
                ph += 2 * M_PI * (1500 + 800 * g) / 12000;
                fax.push_back((int16_t)(0.5 * sin(ph) * 20000));
            }
    }
    pos = 0;
    avancer((int)(fax.size() / 12.0), &fax, &pos);
    image("10_decodeur_fax");
    tap(330, 222);                                      // Sauver SD
    avancer(200);

    // --- 10. reglages, favoris, wifi
    tap(15, 13);                                        // retour (menu)
    tuile(7);                                           // Reglages
    image("11_reglages");
    tap(15, 13);
    tuile(8);                                           // WiFi
    image("12_wifi");
    tap(15, 13);
    tuile(0);                                           // Radio
    tap(385, 13); vivre(200);                           // menu contextuel
    tap(300, 196);                                      // Ajouter aux favoris
    tap(385, 13); vivre(200);
    image("13_radio_favori");
    tap(385, 13); vivre(300);                           // menu contextuel
    tap(300, 146); vivre(200);                          // Audio : ouvre le panneau
    tap(248, 50 + 4 + 33 + 13);             // AGC Moyen -> Rapide ?
    tap(86 + 2 * 104 + 30, 50 + 4 + 33 + 30 + 13);       // reduction de bruit Forte
    tap(80, 50 + 4 + 33 + 30 + 30 + 13);                // anti-sifflement
    glisser(200, 69, 150, 69);                          // volume
    image("17_audio");
    tap(385, 13); vivre(200); tap(300, 146);            // referme
    ui::ouvrir_ecran(1);
    vivre(100);
    tuile(4);                                           // Favoris
    image("14_favoris");

    // --- 10b. ecrans ajoutes pour le controle 800x480 (P4)
    ui::ouvrir_ecran(0); vivre(200);                    // Radio
    tap(180, 41);                                       // "BP ..." (ligne d'infos) : curseur de bande passante
    image("21_bande_passante");
    image("21a_bp_sans_bouton_photo");                  // bouton photo cache tant que la fenetre est ouverte
    tap(200, 300 / 2);                                  // referme (toucher le waterfall hors panneau)
    vivre(5500);
    tap(275, 227);                                      // bouton photo (barre du bas) : copie d'ecran
    image("21b_apres_photo");
    tap(330, 12);                                       // S-metre : graphique du signal
    vivre(3000);
    image("22_signal");
    tap(330, 12);
    ui::ouvrir_ecran(8); vivre(300);                    // Radio FM (E_FM)
    image("23_fm");
    tap(200, 103);                                      // Choisir un serveur
    image("24_fm_liste");
    tap(160, 13);                                       // onglet Webradios
    image("25_webradio");
    tap(15, 13);                                        // retour : Radio FM
    image("25b_retour");
    ui::ouvrir_ecran(1);                                // MENU
    vivre(100);
    tuile(2);                                           // Recepteurs
    tap(300, 228);                                      // Carte du monde
    vivre(300);
    image("26_carte");
    tap(15, 13);
    image("26b_retour");
    ui::ouvrir_ecran(5);                                // Reglages (E_REGLAGES)
    vivre(300);
    glisser(200, 200, 200, 40);
    glisser(200, 200, 200, 40);
    vivre(1500);
    image("27_reglages_bas");
    ui::commande("moniteur 1");                         // boutons de test visibles
    vivre(300);
    for (int k = 0; k < 4; k++) glisser(60, 200, 60, 40);
    vivre(1500);
    image("27b_reglages_moniteur_tests");
    ui::commande("testliaison");
    vivre(300);
    image("27c_test_liaison");
    ui::commande("moniteur 0");
    vivre(300);
    image("27d_reglages_version");
    tap(350, 218); vivre(300);                          // toucher la version -> notes de version
    image("27e_version_touchee");
    tap(15, 13); vivre(300);
    tap(15, 13);
    // ecrans atteints directement (numeros de interface.cpp)
    ui::ouvrir_ecran(13); vivre(300); image("28_carte");
    ui::ouvrir_ecran(10); vivre(300); image("29_canaux");
    ui::ouvrir_ecran(11); vivre(300); image("30_fm_trouvees");
    ui::ouvrir_ecran(15); vivre(4000); image("32_memoire");
    // ecran Notes de version, puis memoire des reglages pleine
    ui::ouvrir_ecran(17); vivre(300); image("33_notes");
    glisser(200, 200, 200, 60); vivre(300); image("33b_notes_bas");
    for (int k = 0; k < 6; k++) glisser(200, 200, 200, 40);
    vivre(1500); image("33c_notes_fin");
    ui::ouvrir_ecran(0); vivre(300);
    g_nvs_plein = true;
    tap(385, 13); vivre(200);                           // menu contextuel
    tap(300, 196);                                      // Ajouter aux favoris : refuse
    vivre(200);
    tap(385, 13); vivre(200);
    image("34_nvs_pleine");
    g_nvs_plein = false;
    printf("[SIM] NVS : %u ecritures, %u refus\n", g_nvs_ecritures, g_nvs_echecs);
    ui::ouvrir_ecran(0); vivre(300);
    tap(86, 227);                                       // scan vers le haut (barre du bas)
    vivre(800); image("31_scan");
    tap(200, 150);
    ui::ouvrir_ecran(0);

    // --- 11. recepteur plein
    tap(15, 13);
    tuile(0);
    msg_kiwi(kw::SND, "too_busy=4");
    avancer(300);
    image("15_occupe");
    printf("[SIM] etat : %s\n", kw::message());

    // --- 12. point d'acces
    g_wifi = WIFI_POINT_ACCES;
    kw::deconnecter();
    avancer(200);
    image("16_point_acces");
    printf("[SIM] fin\n");
    return 0;
}

// ecran Memoire (valeurs d'exemple)
void plat_memoire(PlatMemoire *m)
{
    static uint32_t t = 0; t++;
    m->dma_libre = 98304 + (t % 7) * 512; m->dma_bloc = 61440; m->dma_min = 71200;
    m->int_libre = 131072; m->int_bloc = 61440; m->int_min = 90112;
    m->ps_libre = 22300 * 1024; m->ps_bloc = 21000 * 1024;
    m->seuil_libre = 24576; m->seuil_bloc = 16384;
    m->refus = 0; m->alloc_echecs = 0; m->alloc_taille = 0; m->alloc_caps = 0;
    m->rx_psram = 15; m->rx_secours = 0; m->rx_echecs = 0; m->tableaux_psram = true;
}
void plat_memoire_raz() {}
