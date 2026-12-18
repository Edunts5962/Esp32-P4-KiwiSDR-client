// garde_adpcm.h - surveillance du son compresse (IMA-ADPCM) du KiwiSDR.
//
// En mode compresse, le KiwiSDR envoie l'ecart entre chaque echantillon et le precedent. Si le decodeur
// de la carte se decale une seule fois par rapport au serveur, il ne se recale jamais tout seul : le son
// derive vers un niveau continu ou sature (silence apres le limiteur), ou devient minuscule (pas de
// quantification decale). Un vrai signal radio ne donne jamais cela pendant une demi-seconde.
// Cette garde regarde le son decode par fenetres d'environ 0,5 s et signale :
//   1 : niveau continu, colle d'un seul cote (2 fenetres de suite, ~1 s) ; un son fort, meme sature,
//       passe par zero et n'est pas concerne
//   2 : son soudain 6 fois plus faible (-15 dB) qu'avant pendant ~2 s, alors que le S-metre n'a pas bouge
//       (pas de quantification decale : le son decode devient minuscule)
// Apres une alerte, elle ne se redeclenche qu'apres une fenetre normale (pas d'alertes en boucle
// si le son est vraiment ainsi), et le niveau habituel est reappris. Il l'est aussi a chaque changement
// de frequence, de mode, de filtre ou d'AGC (raz()).
#pragma once
#include <stdint.h>
#include <math.h>

struct GardeAdpcm {
    int fenetre = 6000;          // echantillons par fenetre (~0,5 s a 12 kHz)
    int n = 0;
    double somme = 0, somme2 = 0;
    int sat = 0, pos = 0, neg = 0;
    int mauvais = 0, calme = 0;
    float ref = 0, ref_rssi = 0;  // niveau habituel du son et du S-metre (moyennes lentes des fenetres normales)
    bool attente_normal = false; // une alerte a eu lieu : attendre une fenetre normale avant la suivante
    // derniere fenetre (diagnostic)
    float moyenne = 0, ecart = 0, efficace = 0, part_sat = 0;

    void raz()
    {
        n = 0; somme = somme2 = 0; sat = pos = neg = 0; mauvais = calme = 0; attente_normal = false;
        ref = 0; ref_rssi = 0;
    }

    // x : echantillons decodes ; rssi : S-metre (dBm). Retour : 0 rien, 1 ou 2 : alerte.
    int ajouter(const int16_t *x, int k, float rssi)
    {
        for (int i = 0; i < k; i++) {
            int v = x[i];
            somme += v;
            somme2 += (double)v * v;
            if (v >= 32000 || v <= -32000) sat++;
            if (v > 0) pos++; else if (v < 0) neg++;
        }
        n += k;
        if (n < fenetre) return 0;
        moyenne = (float)(somme / n);
        double var = somme2 / n - (somme / n) * (somme / n);
        ecart = (float)sqrt(var > 0 ? var : 0);
        efficace = (float)sqrt(somme2 / n);
        part_sat = (float)sat / n;
        float un_cote = (float)(moyenne > 0 ? pos : neg) / n;   // part des echantillons du cote de la moyenne
        n = 0; somme = somme2 = 0; sat = pos = neg = 0;

        bool continu = fabsf(moyenne) > 8000.0f && (ecart < 3000.0f || un_cote > 0.97f);
        bool sature = false;                                    // (la saturation seule n'est pas un signe : son fort)
        bool meme_signal = ref_rssi != 0 && fabsf(rssi - ref_rssi) < 6.0f;
        bool faible = ref > 300.0f && efficace < ref / 6.0f && meme_signal;
        bool normal = !continu && !sature && efficace > 200.0f && !faible;
        if (normal && fabsf(moyenne) < efficace / 2) {  // niveau habituel : moyenne lente (~5 s), son sans niveau continu
            ref = ref ? ref * 0.9f + efficace * 0.1f : efficace;
            ref_rssi = ref_rssi ? ref_rssi * 0.9f + rssi * 0.1f : rssi;
        }
        if (normal) attente_normal = false;
        if (attente_normal) { mauvais = calme = 0; return 0; }
        mauvais = (continu || sature) ? mauvais + 1 : 0;
        calme = faible ? calme + 1 : 0;
        if (mauvais >= 2) { mauvais = calme = 0; attente_normal = true; ref = ref_rssi = 0; return 1; }
        if (calme >= 4) { mauvais = calme = 0; attente_normal = true; ref = ref_rssi = 0; return 2; }
        return 0;
    }
};
