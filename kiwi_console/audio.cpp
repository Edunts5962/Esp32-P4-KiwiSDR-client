// audio.cpp - reserve, reechantillonnage 12 kHz -> 48 kHz, filtre doux
#include "audio.h"
#include "plateforme.h"
#include <stdlib.h>
#include <string.h>
#include <math.h>

namespace aud {

static const uint32_t N = 262144;              // ~5 s a 48 kHz (FM), ~20 s a 12 kHz ; en PSRAM
static const uint32_t MASQUE = N - 1;
static int16_t *s_anneau = nullptr;
static volatile uint32_t s_ecrit = 0;          // total ecrit (producteur)
static volatile uint32_t s_lu = 0;             // position entiere de lecture (consommateur)
static volatile float s_fs = 12000.0f;
static volatile int s_vise_ms = 350;
static volatile bool s_lecture = false;
static volatile bool s_raz = false;
static volatile uint32_t s_coupures = 0;
static volatile int s_crete = 0;
// reserve qui s'adapte : chaque coupure rapprochee l'agrandit, un long calme la reduit
static volatile int s_extra_ms = 0;
static uint32_t s_t_coupure = 0, s_t_calme = 0;
static const int EXTRA_MAX = 1000;          // au plus 1 s de plus : au-dela, un changement de frequence s'entendrait trop tard
// fondu (5 ms) : le son ne s'arrete et ne repart jamais d'un coup
static float s_fondu = 0;
static float s_dernier = 0;
static bool s_saut = false;                     // rattrapage demande (fait quand le son est descendu)

static double s_frac = 0;                      // phase fractionnaire (consommateur)
static float s_corr = 1.0f;
static float s_lp1 = 0, s_lp2 = 0;             // filtre passe-bas (images du reechantillonnage) : FM et secours
// interpolation par sinus cardinal fenetre (Blackman), 32 points, 128 phases + interpolation entre phases.
// Coupure a 0,45 x la cadence d'entree (5,4 kHz pour 12 kHz) : les aigus restent, les images a 12 kHz sont
// fortement attenuees. Avant : interpolation lineaire + 2 poles (~3,6 kHz a -3 dB : son etouffe, un peu de grain).
// Table calculee au demarrage, en PSRAM (16,5 Ko), jamais en RAM interne.
static const int FIR_PTS = 32, FIR_G = 15, FIR_PH = 128;    // points, points a gauche de l'echantillon courant
static float *s_fir = nullptr;                              // [FIR_PH + 1][FIR_PTS]
static void fir_init()
{
    if (s_fir) return;
    s_fir = (float *)plat_malloc_ps((FIR_PH + 1) * FIR_PTS * sizeof(float));
    if (!s_fir) return;
    const float PI = 3.14159265358979f, FC = 0.9f;          // 2 x 0,45
    for (int p = 0; p <= FIR_PH; p++) {
        float fr = (float)p / FIR_PH, somme = 0;
        float *h = s_fir + p * FIR_PTS;
        for (int k = 0; k < FIR_PTS; k++) {
            float t = (float)(k - FIR_G) - fr;              // distance a l'instant voulu, en echantillons d'entree
            float x = PI * FC * t;
            float sinc = fabsf(x) < 1e-6f ? 1.0f : sinf(x) / x;
            float u = t / 16.0f;                            // fenetre sur +-16 echantillons
            float w = fabsf(u) >= 1.0f ? 0.0f : 0.42f + 0.5f * cosf(PI * u) + 0.08f * cosf(2 * PI * u);
            h[k] = FC * sinc * w;
            somme += h[k];
        }
        if (somme > 1e-6f) for (int k = 0; k < FIR_PTS; k++) h[k] /= somme;   // gain 1 a frequence nulle
    }
}
// valeur du son a l'instant lu + fr (0 <= fr < 1)
static inline float fir_lire(uint32_t lu, float fr)
{
    float pf = fr * FIR_PH;
    int p = (int)pf;
    if (p >= FIR_PH) p = FIR_PH - 1;
    float b = pf - p;
    const float *h0 = s_fir + p * FIR_PTS, *h1 = h0 + FIR_PTS;
    uint32_t d = lu - FIR_G;
    float y0 = 0, y1 = 0;
    for (int k = 0; k < FIR_PTS; k++) {
        float v = s_anneau[(d + k) & MASQUE];
        y0 += h0[k] * v;
        y1 += h1[k] * v;
    }
    return y0 + (y1 - y0) * b;
}
static uint32_t s_fir_hist = 0;                 // echantillons deja lus depuis la remise a zero (historique a gauche)
static volatile bool s_limiteur = true;
static float s_env = 0;                         // enveloppe du limiteur
static const int RETARD = 96;                   // 2 ms a 48 kHz (limiteur anticipe)
static float s_retard[RETARD] = { 0 };
static int s_ret_i = 0;
static float s_lim_g = 1.0f;

void limiteur(bool oui) { s_limiteur = oui; }
static volatile bool s_niveleur = false;        // arrete par defaut (faisait remonter le souffle)
static float s_niv_g = 1.0f;
void niveleur(bool oui) { s_niveleur = oui; }
// bilan : ecrit par la tache I2S, lu et remis a zero par le journal
static volatile int b_res_min = 1 << 30, b_res_max = 0;
static volatile uint32_t b_sauts = 0, b_sil = 0, b_coup0 = 0;
static volatile float b_corr_min = 9, b_corr_max = 0, b_lim_min = 1;
void bilan(Bilan *b)
{
    b->res_min_ms = b_res_min == (1 << 30) ? -1 : b_res_min;
    b->res_max_ms = b_res_max;
    uint32_t c = s_coupures;
    b->coupures = c - b_coup0; b_coup0 = c;
    b->sauts = b_sauts; b->silences = b_sil;
    b->corr_min = b_corr_min > 8 ? 1 : b_corr_min; b->corr_max = b_corr_max < 0.5f ? 1 : b_corr_max;
    b->lim_min_db = b_lim_min > 0.0001f ? 20.0f * log10f(b_lim_min) : -80;
    b->niv_db = 20.0f * log10f(s_niv_g);
    b_res_min = 1 << 30; b_res_max = 0; b_sauts = 0; b_sil = 0; b_corr_min = 9; b_corr_max = 0; b_lim_min = 1;
}

static volatile int s_gain_niv = 0;
static const float GAINS[3] = { 1.0f, 2.0f, 4.0f };   // 0, +6, +12 dB
void gain_kiwi(int n) { s_gain_niv = n < 0 ? 0 : (n > 2 ? 2 : n); }
int gain_kiwi() { return s_gain_niv; }

void init()
{
    if (!s_anneau) s_anneau = (int16_t *)plat_malloc_ps(N * sizeof(int16_t));
    if (s_anneau) memset(s_anneau, 0, N * sizeof(int16_t));
    fir_init();
}

void vider() { s_raz = true; }
// mode accord (doigt qui glisse sur le waterfall). Tant que le doigt bouge (et 0,8 s apres), la reserve
// visee tombe a 150 ms et le son en retard est saute en fondu : on entend l'accord presque tout de suite, comme
// l'aiguille d'un vieux poste. Ensuite la reserve remonte doucement (lecture ralentie de 1 % au plus, inaudible
// sur la voix) jusqu'a la reserve normale, sans trou.
static volatile uint32_t s_t_accord = 0;
static bool s_remonte = false;
void accord() { uint32_t t = plat_ms(); s_t_accord = t ? t : 1; }
bool en_accord() { return s_t_accord && plat_ms() - s_t_accord < 800; }
void debit_entree(float hz) { if (hz > 4000 && hz < 50000) s_fs = hz; }
float debit() { return s_fs; }
void reserve_visee(int ms) { s_vise_ms = ms < 80 ? 80 : (ms > 2000 ? 2000 : ms); }
int reserve_auto_ms() { return s_extra_ms; }

static void coupure()
{
    uint32_t t = plat_ms();
    s_coupures = s_coupures + 1;
    // deux coupures a moins de 60 s : le reseau est irregulier, on garde plus d'avance
    if (s_t_coupure && t - s_t_coupure < 60000 && s_extra_ms < EXTRA_MAX) s_extra_ms = s_extra_ms + (s_extra_ms < 400 ? 200 : 100);
    s_t_coupure = t ? t : 1;
    s_t_calme = s_t_coupure;
}
bool en_lecture() { return s_lecture; }
uint32_t coupures() { return s_coupures; }
int niveau_crete() { return s_crete; }

int reserve_ms()
{
    uint32_t n = s_ecrit - s_lu;
    if (n > N) n = N;
    return (int)(n * 1000.0f / s_fs);
}

void pousser(const int16_t *s, int n)
{
    if (!s_anneau) return;
    uint32_t e = s_ecrit;
    for (int i = 0; i < n; i++) s_anneau[(e + i) & MASQUE] = s[i];
    s_ecrit = e + n;
}

uint32_t curseur_brut() { return s_ecrit; }

int lire_brut(uint32_t &c, int16_t *dst, int nmax)
{
    if (!s_anneau) return 0;
    uint32_t e = s_ecrit;
    if (e - c > N / 2) c = e - N / 4;          // lecteur trop en retard : on saute
    int n = (int)(e - c);
    if (n > nmax) n = nmax;
    for (int i = 0; i < n; i++) dst[i] = s_anneau[(c + i) & MASQUE];
    c += n;
    return n;
}

// ---- tonalite : deux filtres en plateau (graves 250 Hz, aigus 2,5 kHz), a la cadence de sortie ----
struct Biquad { float b0, b1, b2, a1, a2, z1, z2; };
static Biquad s_grave = { 1, 0, 0, 0, 0, 0, 0 }, s_aigu = { 1, 0, 0, 0, 0, 0, 0 };
static volatile bool s_ton = false;
static void plateau(Biquad &q, float f0, float gain_db, bool haut)
{
    float A = powf(10.0f, gain_db / 40.0f), w = 2 * 3.14159265f * f0 / FS_SORTIE;
    float c = cosf(w), s = sinf(w), al = s / 2 * 1.41421356f, r = 2 * sqrtf(A) * al;
    float b0, b1, b2, a0, a1, a2;
    if (!haut) {
        b0 = A * ((A + 1) - (A - 1) * c + r); b1 = 2 * A * ((A - 1) - (A + 1) * c); b2 = A * ((A + 1) - (A - 1) * c - r);
        a0 = (A + 1) + (A - 1) * c + r; a1 = -2 * ((A - 1) + (A + 1) * c); a2 = (A + 1) + (A - 1) * c - r;
    } else {
        b0 = A * ((A + 1) + (A - 1) * c + r); b1 = -2 * A * ((A - 1) + (A + 1) * c); b2 = A * ((A + 1) + (A - 1) * c - r);
        a0 = (A + 1) - (A - 1) * c + r; a1 = 2 * ((A - 1) - (A + 1) * c); a2 = (A + 1) - (A - 1) * c - r;
    }
    q.b0 = b0 / a0; q.b1 = b1 / a0; q.b2 = b2 / a0; q.a1 = a1 / a0; q.a2 = a2 / a0;
}
void tonalite(int g, int a)
{
    g = g < -8 ? -8 : (g > 8 ? 8 : g);
    a = a < -8 ? -8 : (a > 8 ? 8 : a);
    s_ton = false;
    plateau(s_grave, 250, (float)g, false);
    plateau(s_aigu, 2500, (float)a, true);
    s_ton = g != 0 || a != 0;
}
static inline float biquad(Biquad &q, float x)
{
    float y = q.b0 * x + q.z1;
    q.z1 = q.b1 * x - q.a1 * y + q.z2;
    q.z2 = q.b2 * x - q.a2 * y;
    return y;
}

// ---- DSP audio local (profils Voix / Musique / CW) : passe-haut + passe-bas du 2e ordre, a 48 kHz ----
// Changement de profil en fondu (~10 ms) : jamais de claquement.
static Biquad s_dsp_hp = { 1, 0, 0, 0, 0, 0, 0 }, s_dsp_lp = { 1, 0, 0, 0, 0, 0, 0 };
static volatile int s_dsp_voulu = 0;
static int s_dsp_cour = 0;
static float s_dsp_mel = 0;                       // 0 = son d'origine, 1 = son filtre
static void bq_regler(Biquad &q, int type, float f0, float Q)   // type 0 passe-bas, 1 passe-haut, 2 passe-bande
{
    float w = 2 * 3.14159265f * f0 / FS_SORTIE, c = cosf(w), al = sinf(w) / (2 * Q);
    float b0, b1, b2, a0 = 1 + al, a1 = -2 * c, a2 = 1 - al;
    if (type == 0) { b0 = (1 - c) / 2; b1 = 1 - c; b2 = (1 - c) / 2; }
    else if (type == 1) { b0 = (1 + c) / 2; b1 = -(1 + c); b2 = (1 + c) / 2; }
    else { b0 = al; b1 = 0; b2 = -al; }
    q.b0 = b0 / a0; q.b1 = b1 / a0; q.b2 = b2 / a0; q.a1 = a1 / a0; q.a2 = a2 / a0; q.z1 = q.z2 = 0;
}
static void dsp_appliquer(int f)
{
    switch (f) {
    case DSP_VOIX:    bq_regler(s_dsp_hp, 1, 220, 0.707f); bq_regler(s_dsp_lp, 0, 3000, 0.707f); break;   // parole : 220 - 3000 Hz
    case DSP_MUSIQUE: bq_regler(s_dsp_hp, 1, 50, 0.707f);  bq_regler(s_dsp_lp, 0, 5500, 0.707f); break;   // musique : graves gardes
    case DSP_CW:      bq_regler(s_dsp_hp, 2, NOTE_CW_HZ, 4.0f); bq_regler(s_dsp_lp, 0, 1200, 0.707f); break; // morse : autour de la note
    default: break;
    }
}
void filtre_local(int f) { s_dsp_voulu = f < 0 || f > DSP_CW ? 0 : f; }
int filtre_local() { return s_dsp_voulu; }
static inline float dsp_tick(float x)
{
    const float pas = 1.0f / (FS_SORTIE * 0.010f);
    if (s_dsp_cour != s_dsp_voulu) {                  // on revient au son d'origine, on change, on repart
        if (s_dsp_mel > pas) s_dsp_mel -= pas;
        else { s_dsp_mel = 0; s_dsp_cour = s_dsp_voulu; dsp_appliquer(s_dsp_cour); }
    } else if (s_dsp_cour && s_dsp_mel < 1) {
        s_dsp_mel += pas; if (s_dsp_mel > 1) s_dsp_mel = 1;
    }
    if (!s_dsp_cour) return x;
    float y = biquad(s_dsp_lp, biquad(s_dsp_hp, x));
    if (s_dsp_cour == DSP_CW) y *= 1.6f;              // le passe-bande etroit enleve beaucoup d'energie
    return x + (y - x) * s_dsp_mel;
}

static volatile bool s_silence = false;
static float s_sil_gain = 1.0f;
void silence(bool oui) { if (oui != s_silence && oui) b_sil = b_sil + 1; s_silence = oui; }
bool silence() { return s_silence; }

void lire_sortie(int16_t *st, int trames)
{
    if (s_raz) {
        s_raz = false;
        s_niv_g = 1.0f;                                 // niveleur reparti de 0 dB (pas de bouffee forte)
        s_lu = s_ecrit;
        s_fir_hist = 0;
        s_frac = 0;
        s_lecture = false;
        s_corr = 1.0f;
        s_fondu = 0;
        s_t_coupure = 0;
        s_saut = false;
    }
    {   // 3 minutes sans coupure : la reserve ajoutee redescend doucement
        uint32_t t = plat_ms();
        if (s_extra_ms > 0 && t - s_t_calme > 180000) { s_extra_ms = s_extra_ms > 100 ? s_extra_ms - 100 : 0; s_t_calme = t; }
    }
    float fs = s_fs;
    const bool accord_on = fs < 24000 && en_accord();  // son KiwiSDR seulement
    if (accord_on) s_remonte = true;
    uint32_t vise = (uint32_t)(fs * (accord_on ? 150 : s_vise_ms + s_extra_ms) / 1000.0f);
    if (vise > N / 4) vise = N / 4;
    uint32_t dispo = s_ecrit - s_lu;
    if (dispo > N - 4096) { s_lu = s_ecrit - vise; dispo = vise; }           // debordement : on rattrape tout de suite
    else if (s_lecture && dispo > 3 * vise + (uint32_t)(fs / 2)) s_saut = true;   // trop de retard : on rattrape, en fondu
    else if (accord_on && s_lecture && dispo > vise + (uint32_t)(fs * 0.08f)) s_saut = true;   // accord : pas de retard
    if (s_saut && s_fondu <= 0) {                                            // le son est descendu : on saute, puis il remonte
        b_sauts = b_sauts + 1;
        s_lu = s_ecrit - vise;
        dispo = vise;
        s_saut = false;
    }
    if (!s_lecture && dispo >= vise) s_lecture = true;

    // correction lente de la derive des horloges (KiwiSDR ~12 001 Hz, carte 12 000 Hz).
    // la reserve est mesuree en MOYENNE sur ~2 s. Avant, elle suivait chaque paquet (2048 echantillons =
    // 170 ms en son compresse) : la vitesse de lecture oscillait ~6 fois par seconde (vibrato leger, entendu comme
    // des pulsations sur une porteuse ou un sifflement). Correction +-0,5 % au plus, tres progressive.
    static float s_dispo_moy = -1;
    {
        float dt = (float)trames / FS_SORTIE;
        if (s_dispo_moy < 0 || !s_lecture) s_dispo_moy = (float)dispo;
        else s_dispo_moy += ((float)dispo - s_dispo_moy) * (dt / 2.0f);
    }
    float err = (s_dispo_moy - (float)vise) / (float)(vise + 1);
    // +-0,15 % au plus : l'ecart d'horloge reel est de l'ordre de 0,01 % ; au-dela, c'est
    // le rattrapage en fondu qui agit. Moins de variation de vitesse = pas de vibrato.
    float cible = 1.0f + 0.0015f * (err > 1 ? 1 : (err < -1 ? -1 : err));
    // apres un accord, la reserve remonte en lisant 1 % moins vite (au lieu de 0,15 %) jusqu'a 90 % de la visee
    if (s_remonte && !accord_on) {
        if (s_dispo_moy < 0.9f * vise && s_lecture) cible = 0.99f;
        else s_remonte = false;
    }
    s_corr += (cible - s_corr) * 0.005f;
    double pas = (double)fs / FS_SORTIE * s_corr;
    if (s_lecture) {
        int r = (int)(dispo * 1000.0f / fs);
        if (r < b_res_min) b_res_min = r;
        if (r > b_res_max) b_res_max = r;
        if (s_corr < b_corr_min) b_corr_min = s_corr;
        if (s_corr > b_corr_max) b_corr_max = s_corr;
    }
    float niv_somme = 0;                                // energie du bloc avant niveleur
    const bool kiwi_son = fs < 24000;

    int crete = 0;
    const float pas_fondu = 1.0f / (FS_SORTIE * 0.005f);   // 5 ms
    const uint32_t bas = (uint32_t)(fs * 0.006f) + 2;       // moins de 6 ms d'avance : on baisse le son avant le manque
    const bool fir_ok = s_fir && fs < 24000;           // son KiwiSDR (12 kHz) ; FM et webradio a 48 kHz : inutile
    bool a_fir = false;
    for (int i = 0; i < trames; i++) {
        float v = 0;
        if (s_lecture && s_anneau) {
            uint32_t reste = s_ecrit - s_lu;
            if (reste < 2) {                    // plus rien (le son est deja descendu) : on se remet en reserve
                s_lecture = false;
                coupure();
            } else {
                if (fir_ok && s_fir_hist >= (uint32_t)FIR_G && reste > (uint32_t)(FIR_PTS - FIR_G)) {
                    v = fir_lire(s_lu, (float)s_frac);      // vrai filtre d'interpolation
                    a_fir = true;
                } else {
                    int16_t a = s_anneau[s_lu & MASQUE], b = s_anneau[(s_lu + 1) & MASQUE];
                    v = a + (float)((b - a) * s_frac);
                    a_fir = false;
                }
                s_frac += pas;
                while (s_frac >= 1.0) { s_frac -= 1.0; s_lu = s_lu + 1; if (s_fir_hist < 1000) s_fir_hist++; }
                s_dernier = v;
            }
            float cible = (reste < bas || s_saut) ? 0.0f : 1.0f;
            if (s_fondu < cible) { s_fondu += pas_fondu; if (s_fondu > 1) s_fondu = 1; }
            else if (s_fondu > cible) { s_fondu -= pas_fondu; if (s_fondu < 0) s_fondu = 0; }
        } else {                                // en reserve : on finit de descendre depuis le dernier echantillon
            if (s_fondu > 0) { s_fondu -= pas_fondu; if (s_fondu < 0) s_fondu = 0; }
            v = s_dernier;
        }
        v *= s_fondu;
        // deux poles a ~5,5 kHz : enleve le grain du reechantillonnage lineaire
        float y = v;
        if (fs < 24000) {
            // son du KiwiSDR (~12 kHz) : gain choisi puis filtre ; la FM (48 kHz) passe telle quelle
            v *= GAINS[s_gain_niv];
            s_lp1 += (v - s_lp1) * 0.52f;
            s_lp2 += (s_lp1 - s_lp2) * 0.52f;
            y = a_fir ? v : s_lp2;                      // le filtre d'interpolation remplace les 2 poles
        }
        if (fs < 24000) y = dsp_tick(y);                // profil DSP local (son KiwiSDR seulement)
        if (s_ton) y = biquad(s_aigu, biquad(s_grave, y));
        if (kiwi_son) { niv_somme += y * y; if (s_niveleur) y *= s_niv_g; }
        if (s_limiteur || (fs < 24000 && s_gain_niv) || (kiwi_son && s_niveleur)) {   // avec du gain, le limiteur reste toujours actif
            // limiteur : attaque immediate, retour lent (~0,3 s) ; plafond ~ -9 dB pleine echelle
            // gain anticipe. Le son est retarde de 2 ms ; le gain a le temps de descendre en douceur
            // avant que la crete sorte. Avant, la 1re crete etait coupee net (claquement sur les parasites AM).
            // plafond -6 dB (16000) et retour en ~0,15 s : un craquement ne creuse plus le son pendant 0,3 s
            // (pompage audible comme des pulsations sur une AM bruitee)
            float a = y < 0 ? -y : y;
            s_env = a > s_env ? a : s_env * 0.99986f;
            float cible = s_env > 16000.0f ? 16000.0f / s_env : 1.0f;
            if (cible < s_lim_g) s_lim_g += (cible - s_lim_g) * 0.06f;   // ~0,3 ms : fini avant la sortie de la crete
            else s_lim_g = cible;                                         // remontee : suit l'enveloppe (~0,3 s)
            float d = s_retard[s_ret_i];
            s_retard[s_ret_i] = y;
            s_ret_i = (s_ret_i + 1) % RETARD;
            y = d * s_lim_g;
            if (s_lim_g < b_lim_min) b_lim_min = s_lim_g;
        }
        // squelch : fondu d'environ 10 ms, sans claquement
        s_sil_gain += ((s_silence ? 0.0f : 1.0f) - s_sil_gain) * 0.004f;
        y *= s_sil_gain;
        int s = (int)y;
        if (s > 32767) s = 32767;
        if (s < -32768) s = -32768;
        int a = s < 0 ? -s : s;
        if (a > crete) crete = a;
        st[2 * i] = st[2 * i + 1] = (int16_t)s;
    }
    int c = crete * 100 / 32768;
    s_crete = c > s_crete ? c : (s_crete * 7 + c) / 8;
    // niveleur lent. Vise ~3000 efficaces (-21 dB pleine echelle) ; ne monte pas sur un bloc presque muet
    // (silence, squelch, mise en reserve) : pas de souffle remonte entre deux phrases.
    if (kiwi_son && trames > 0 && s_lecture && !s_silence) {
        float rms = sqrtf(niv_somme / trames);
        float dt = (float)trames / FS_SORTIE;
        if (rms > 60.0f) {
            float voulu = 3000.0f / rms;
            if (voulu > 8.0f) voulu = 8.0f;             // +18 dB au plus
            if (voulu < 1.0f) voulu = 1.0f;             // jamais d'attenuation (le limiteur s'en charge)
            if (voulu > s_niv_g) { s_niv_g *= powf(10.0f, 3.0f * dt / 20.0f); if (s_niv_g > voulu) s_niv_g = voulu; }
            else { s_niv_g *= powf(10.0f, -20.0f * dt / 20.0f); if (s_niv_g < voulu) s_niv_g = voulu; }
        }
    } else if (!kiwi_son) s_niv_g = 1.0f;
}

}  // namespace aud
