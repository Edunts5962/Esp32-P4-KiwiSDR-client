// plateforme.h - ce que le coeur du programme demande au materiel.
// Implemente par kiwi_console.ino (carte ESP32-P4 GUITION JC4880P443C_I_W) et par le simulateur PC
// (outils/simulateur/sim_main.cpp). Tout le reste (protocole KiwiSDR,
// audio, waterfall, decodeurs, ecrans) est identique sur les deux.
#pragma once
#include <stdint.h>
#include <stddef.h>

uint32_t plat_ms();
void *plat_malloc_ps(size_t n);
void plat_free_ps(void *p);              // libere ce que plat_malloc_ps a donne
void plat_journal(const char *canal, const char *nom, const char *valeur);   // moniteur serie
void plat_luminosite(int pct);            // retroeclairage 5..100 %
void plat_volume(int pct);                // volume du codec ES8311, 0 = muet
void plat_ampli(bool actif_bas);          // niveau de la broche d'ampli du haut-parleur
void plat_etalonner();                    // relance l'etalonnage du tactile

bool plat_nvs_lire(const char *cle, void *buf, size_t n);
// ecriture verifiee ; rien n'est ecrit si le contenu est deja le meme ; n = 0 efface la cle.
// false : non enregistre (memoire des reglages pleine) : compte, journal avec le nom de la cle, message a l'ecran.
bool plat_nvs_ecrire(const char *cle, const void *buf, size_t n);
void plat_nvs_effacer(const char *cle);
uint32_t plat_nvs_echecs();               // nombre d'ecritures refusees depuis le demarrage
// occupation de la partition NVS : places (32 o) utilisees, vraiment disponibles (hors page de reserve), total
bool plat_nvs_bilan(uint32_t *utilisees, uint32_t *disponibles, uint32_t *total);

// ---- reseau ----
enum { WIFI_AUCUN = 0, WIFI_CONNEXION, WIFI_OK, WIFI_POINT_ACCES };
int plat_wifi_etat();
const char *plat_wifi_nom();              // reseau (ou point d'acces) en cours
const char *plat_wifi_ip();               // adresse du portail web
const char *plat_wifi_mdp();              // mot de passe du point d'acces de la carte
int plat_wifi_rssi();                     // dBm, 0 si inconnu
void plat_wifi_oublier();                 // efface le WiFi enregistre, redemarre en point d'acces

// demande (non bloquante) de telechargement de la liste publique des KiwiSDR
void plat_liste_telecharger();
bool plat_liste_en_cours();
void plat_fm_liste_telecharger();         // liste des serveurs FM-DX (servers.fmdx.org)
bool plat_fm_liste_en_cours();
// bouton rotatif KY-040 (CLK IO2, DT IO14, SW IO21) : crans depuis le dernier appel, bouton appuye ;
// false si absent
bool plat_molette(int *crans, bool *appui);
void plat_vhf_liste_telecharger();        // recepteurs OpenWebRX VHF/UHF (receiverbook.de)
bool plat_vhf_liste_en_cours();

// ---- carte SD ----
bool plat_sd();
const char *plat_sd_etat();               // "29,7 Go libres" ou la raison de l'echec
bool plat_sd_relire();                    // nouvelle lecture (carte inseree apres le demarrage), bloquant
bool plat_sd_formater();                  // formate en FAT32 (carte illisible), bloquant
// enregistrement : ouvre / ajoute / ferme un fichier sur la SD
bool plat_fichier_ouvrir(const char *chemin);
bool plat_fichier_ecrire(const void *d, size_t n);
bool plat_fichier_ecrire_a(size_t pos, const void *d, size_t n);   // reecrit (entete WAV/BMP)
void plat_fichier_fermer();
// petits fichiers texte de la carte SD (independants du fichier ci-dessus)
char *plat_texte_lire(const char *chemin, size_t max);   // malloc (a liberer par free), nullptr si absent
bool plat_texte_ecrire(const char *chemin, const char *d, size_t n);
const char *plat_raison_demarrage();      // "mise sous tension", "plantage du programme"...
int plat_noaa();                          // lecture de la propagation (NOAA) : 0 active, 2 coupee, 3 coupee apres un redemarrage en pleine lecture
void plat_noaa_regler(bool active);
size_t plat_nvs_taille(const char *cle);  // taille de ce qui est enregistre sous cette cle (0 : rien)
bool plat_texte_ajouter(const char *chemin, const char *d, size_t n);   // ajoute a la fin du fichier (carte SD)
uint32_t plat_epoch();                    // heure UTC (secondes depuis 1970, heure reseau) ; 0 si inconnue
uint64_t plat_epoch_ms();                 // la meme en millisecondes (FT8) ; 0 si inconnue
void plat_horodatage(char *s, size_t n);  // "20261108-0612" (heure reseau) ou compteur

// ---- moniteur (diagnostic) ----
// Mesures prises une fois par seconde par une petite tache de la carte (independante de l'ecran et du reseau).
struct PlatMoniteur {
    uint32_t numero;          // augmente a chaque mesure (s'il ne bouge plus, la tache de mesure est bloquee)
    uint32_t t_ms;            // heure de la mesure (plat_ms)
    int cpu[2];               // charge de chaque coeur sur la derniere seconde, en % (-1 : inconnue)
    char tache[2][16];        // tache qui a le plus travaille sur chaque coeur
    int tache_pct[2];         // ... et sa part du coeur, en %
    uint32_t ram_libre;       // memoire interne libre (octets)
    uint32_t ram_bloc;        // plus grand bloc d'un seul tenant (octets)
    uint32_t psram_libre;     // PSRAM libre (octets)
    char pile_nom[16];        // tache la plus proche d'un debordement de pile
    uint32_t pile_min;        // ... ce qui lui reste (octets)
    uint32_t ram_min;         // memoire interne la plus basse depuis le demarrage
    uint32_t wifi_coupures;   // pertes du WiFi en cours d'utilisation
    uint32_t relances;        // reconnexions au KiwiSDR pour liaison morte
};
bool plat_moniteur(PlatMoniteur *m);   // copie la derniere mesure ; false si aucune
// tests a la demande (boutons du moniteur). Ne font que lever un drapeau : la tache reseau agit.
bool plat_test_wifi();       // coupe le WiFi 30 s, puis la reconnexion automatique normale ; false si pas connecte
bool plat_test_liaison();    // ignore tout ce qui vient du recepteur pendant 12 s (liaison morte) ; false si pas en ecoute

// ---- ESP32-P4 : copies d'ecran JPEG (carte SD, sessions, portail web) ----
// L'interface appelle plat_capture_cadre() a chaque image, juste avant de dessiner le bouton photo :
// si une copie est demandee, l'image (800 x 480, sans le bouton) est copiee pour l'encodeur JPEG.
void plat_capture_demander(const char *origine);   // bouton photo, portail web, moniteur serie
void plat_capture_cadre(const uint16_t *image);
void plat_capture_session();                       // les copies suivantes vont dans une nouvelle session
bool plat_capture_bouton();                        // le bouton photo est affiche
// etat : session en cours (0 : aucune), copies dans cette session, copie en cours d'encodage
void plat_capture_etat(int *session, int *nombre, bool *occupee);
bool plat_radio_auto();                             // connexion au dernier recepteur des le demarrage (P4 : non)

// grand tableau de travail en PSRAM au lieu de la memoire interne.
// Sur le P4, la memoire interne statique (.bss) est prise sur la meme reserve que la memoire DMA dont le Wi-Fi
// (ESP-Hosted SDIO) a besoin. Une reference sur tableau garde exactement l'usage d'avant (t[i], sizeof t,
// memcpy(t, ...)) : seule la place change. Le tableau est mis a zero comme une variable statique.
// Usage :  static PS_TAB(float, s_spec, [L]);      ou      static PS_TAB(char, t, [N][64]);
#include <string.h>
#include <type_traits>
template <typename A> static inline A &ps_ref()
{
    static_assert(std::is_trivially_default_constructible<typename std::remove_all_extents<A>::type>::value &&
                  std::is_trivially_destructible<typename std::remove_all_extents<A>::type>::value,
                  "PS_TAB : seulement pour des donnees simples");
    void *p = plat_malloc_ps(sizeof(A));
    memset(p, 0, sizeof(A));
    return *(A *)p;
}
#define PS_TAB(type, nom, dims) type (&nom) dims = ps_ref<type dims>()
// meme chose pour une structure seule (static PS_OBJ(Etat, mr); puis mr.x comme avant)
#define PS_OBJ(type, nom) type &nom = ps_ref<type>()

// ecran Memoire (diagnostic DMA)
struct PlatMemoire {
    uint32_t dma_libre, dma_bloc, dma_min;          // memoire interne capable de DMA (celle du Wi-Fi ESP-Hosted)
    uint32_t int_libre, int_bloc, int_min;          // toute la memoire interne
    uint32_t ps_libre, ps_bloc;                     // PSRAM
    uint32_t seuil_libre, seuil_bloc;               // admission des connexions (24576 / 16384, jamais abaissee)
    uint32_t refus;                                 // connexions ou telechargements reportes faute de memoire DMA
    uint32_t alloc_echecs, alloc_taille, alloc_caps;// allocations ratees, la derniere
    uint32_t rx_psram, rx_secours, rx_echecs;       // garde ESP-Hosted : tampons de reception SDIO
    bool tableaux_psram;                            // les grands tableaux sont bien en PSRAM
};
void plat_memoire(PlatMemoire *m);
void plat_memoire_raz();                            // remet a zero les compteurs (refus, allocations ratees)
