// iq_local.cpp - IQ Expert (voir iq_local.h)
#include "iq_local.h"
#include <math.h>

namespace iql {

static const float PI2 = 6.28318530718f;

size_t paires(const uint8_t *d, size_t n)
{
    if (!d || n <= ENTETE || d[0] != 'S' || d[1] != 'N' || d[2] != 'D') return 0;
    if (!(d[3] & DRAPEAU_IQ) || (d[3] & 0x10)) return 0;          // IQ jamais compresse
    if ((n - ENTETE) % 4) return 0;
    size_t p = (n - ENTETE) / 4;
    return p > 4096 ? 0 : p;
}

void Demod::regler(int mode, float fs)
{
    if (mode == m_mode && fs == m_fs) return;
    m_mode = mode;
    m_fs = fs > 4000 ? fs : 12000;
    // boucle du 2e ordre, ~20 Hz de bande : suit une porteuse qui derive, pas la modulation
    float w = PI2 * 12.0f / m_fs;
    m_alpha = 1.41421356f * w;
    m_beta = w * w;
    m_omax = PI2 * 250.0f / m_fs;                                 // accroche jusqu'a +-250 Hz d'ecart
    m_k_dc = 1.0f - expf(-PI2 * 20.0f / m_fs);                    // la porteuse (continu) est retiree
    m_k_car = 1.0f - expf(-PI2 * 100.0f / m_fs);                  // filtre de la porteuse pour la boucle
    raz();
}

void Demod::raz()
{
    m_phase = m_omega = 0;
    m_qual = m_blend = 0;
    m_dc_env = m_dc_sync = 0;
    m_cr = m_ci = 0;
    m_init = false;
    m_env = 0;
    m_gain = 1;
}

float Demod::ecart_hz() const { return m_omega * m_fs / PI2; }

int16_t Demod::echantillon(float i, float q)
{
    float y;
    if (m_mode == 0) {
        float a = sqrtf(i * i + q * q);
        if (!m_init) { m_dc_env = a; m_init = true; }
        // porteuse ramenee sur l'axe reel
        float c = cosf(m_phase), s = sinf(m_phase);
        float re = i * c + q * s, im = q * c - i * s;
        // detecteur de phase sur la porteuse seule : moyenne complexe (~100 Hz) du signal ramene ; la
        // modulation s'y annule, meme quand l'evanouissement creuse la porteuse (surmodulation apparente)
        m_cr += (re - m_cr) * m_k_car;
        m_ci += (im - m_ci) * m_k_car;
        float cm = sqrtf(m_cr * m_cr + m_ci * m_ci);
        float err = 0;
        if (cm > 0.5f) {
            err = atan2f(m_ci, m_cr);
            m_qual += (m_cr / cm - m_qual) * 0.002f;          // cos(ecart) moyen : 1 = bien accroche
        } else {
            m_qual *= 0.998f;
        }
        m_omega += m_beta * err;
        if (m_omega > m_omax) m_omega = m_omax;
        if (m_omega < -m_omax) m_omega = -m_omax;
        m_phase += m_omega + m_alpha * err;
        if (m_phase > PI2) m_phase -= PI2;
        if (m_phase < 0) m_phase += PI2;
        // accroche : au-dessus de 0,85 on passe en synchrone, au-dessous de 0,5 on revient a l'enveloppe
        float cible = m_qual > 0.85f ? 1.0f : (m_qual < 0.5f ? 0.0f : (m_qual - 0.5f) / 0.35f);
        m_blend += (cible - m_blend) * 0.001f;
        m_dc_env += (a - m_dc_env) * m_k_dc;
        m_dc_sync += (re - m_dc_sync) * m_k_dc;
        float env = a - m_dc_env, syn = re - m_dc_sync;
        y = env + (syn - env) * m_blend;
    } else {
        y = 2.0f * i;                                             // BLU / CW : le serveur n'a garde qu'une bande
    }
    // plus d'AGC local (jusqu'a +32 dB, il faisait remonter le souffle et pomper) : le niveau est deja
    // regle par l'AGC du KiwiSDR, qui agit aussi sur le flux IQ.
    if (y > 32767) y = 32767;
    if (y < -32768) y = -32768;
    return (int16_t)y;
}

static inline int16_t lire16(const uint8_t *p, bool le)
{
    uint16_t u = le ? (uint16_t)(p[0] | p[1] << 8) : (uint16_t)(p[0] << 8 | p[1]);
    return (int16_t)u;
}

int Demod::decoder(const uint8_t *d, size_t n, int16_t *out, int cap)
{
    size_t np = paires(d, n);
    if (!np || !out || m_mode < 0) return 0;
    bool le = (d[3] & DRAPEAU_PETIT_BOUTISTE) != 0;
    int k = 0;
    for (size_t j = 0; j < np && k < cap; j++) {
        const uint8_t *p = d + ENTETE + 4 * j;
        out[k++] = echantillon(lire16(p, le), lire16(p + 2, le));
    }
    return k;
}

}  // namespace iql
