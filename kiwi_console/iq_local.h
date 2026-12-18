// iq_local.h - « IQ Expert » : demodulation sur la carte a partir du flux IQ du KiwiSDR
//
// Le KiwiSDR envoie alors les echantillons complexes (I, Q) en 16 bits, sans compression, deja filtres par
// la bande passante choisie. La carte fait elle-meme :
//  - AM : detection synchrone par boucle a verrouillage de phase (PLL) sur la porteuse ; tant que la boucle
//    n'est pas accrochee (signal faible, porteuse qui disparait), on glisse en douceur vers la detection
//    d'enveloppe. Une seule bande (haute/basse) se choisit par la bande passante envoyee au serveur.
//  - BLU / CW : partie reelle du signal complexe (le filtre du serveur ne garde qu'une bande).
//  - niveau : petit AGC de sortie (le niveau IQ depend du signal).
// Ce fichier ne depend pas du materiel : il tourne aussi dans le simulateur PC et dans les tests.
#pragma once
#include <stdint.h>
#include <stddef.h>

namespace iql {

const size_t ENTETE = 20;          // "SND" + drapeaux + sequence + S-metre (10) + GPS (10)
const uint8_t DRAPEAU_IQ = 0x08, DRAPEAU_PETIT_BOUTISTE = 0x80;

// nombre de paires I/Q d'un paquet SND (0 : pas un paquet IQ valable)
size_t paires(const uint8_t *d, size_t n);

class Demod {
public:
    // mode : cfg::AM (0), LSB (1), USB (2), CW (3) ; fs : cadence du flux (Hz)
    void regler(int mode, float fs);
    void raz();
    // decode un paquet SND IQ complet vers out (cap echantillons) ; renvoie le nombre d'echantillons
    int decoder(const uint8_t *d, size_t n, int16_t *out, int cap);
    int16_t echantillon(float i, float q);
    float accroche() const { return m_blend; }       // 0 (enveloppe) .. 1 (synchrone accrochee)
    float ecart_hz() const;                          // ecart de la porteuse vue par la boucle (Hz)
private:
    int m_mode = -1;
    float m_fs = 12000;
    // PLL
    float m_phase = 0, m_omega = 0, m_alpha = 0, m_beta = 0, m_omax = 0;
    float m_qual = 0, m_blend = 0;
    float m_cr = 0, m_ci = 0, m_k_car = 0;           // porteuse filtree (detecteur de phase)
    float m_dc_env = 0, m_dc_sync = 0, m_k_dc = 0;
    bool m_init = false;
    // AGC de sortie
    float m_env = 0, m_gain = 1;
};

}  // namespace iql
