// =====================================================================
// zip_flux.h - archive ZIP "stockee" (sans compression) ecrite au fil de l'eau
// Sert a telecharger une session de copies d'ecran (des JPEG : deja
// compresses, la compression ZIP ne gagnerait rien). La taille totale est
// connue a l'avance (en-tete HTTP Content-Length) ; le CRC de chaque fichier
// est calcule pendant l'envoi et place dans un descripteur apres les donnees
// (bit 3 des drapeaux), puis dans le repertoire central.
// Portable (aucune dependance Arduino) : verifie sur PC avec Python zipfile.
// =====================================================================
#pragma once
#include <stdint.h>
#include <stddef.h>
#include <string.h>

namespace zipf {

inline uint32_t crc32(uint32_t crc, const uint8_t *d, size_t n)
{
    static uint32_t T[256];
    static bool pret = false;
    if (!pret) {
        for (uint32_t i = 0; i < 256; i++) {
            uint32_t c = i;
            for (int k = 0; k < 8; k++) c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            T[i] = c;
        }
        pret = true;
    }
    crc = ~crc;
    while (n--) crc = T[(crc ^ *d++) & 0xFF] ^ (crc >> 8);
    return ~crc;
}

struct Entree { char nom[40]; uint32_t taille, crc, decalage; };

inline void le16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
inline void le32(uint8_t *p, uint32_t v) { le16(p, (uint16_t)v); le16(p + 2, (uint16_t)(v >> 16)); }

// taille exacte de l'archive pour ces fichiers (noms et tailles)
inline uint32_t taille_totale(const Entree *e, int n)
{
    uint32_t t = 22;                                     // fin du repertoire central
    for (int i = 0; i < n; i++) {
        uint32_t ln = (uint32_t)strlen(e[i].nom);
        t += 30 + ln + e[i].taille + 16;                 // en-tete local + donnees + descripteur
        t += 46 + ln;                                    // repertoire central
    }
    return t;
}

// en-tete local (CRC et tailles a zero : ils suivent les donnees) ; rend sa longueur
inline size_t entete_local(uint8_t *b, const Entree &e, uint16_t heure, uint16_t date)
{
    size_t ln = strlen(e.nom);
    memset(b, 0, 30);
    le32(b, 0x04034B50);
    le16(b + 4, 20);                                     // version 2.0
    le16(b + 6, 0x0008);                                 // bit 3 : descripteur apres les donnees
    le16(b + 8, 0);                                      // stocke
    le16(b + 10, heure); le16(b + 12, date);
    le16(b + 26, (uint16_t)ln);
    memcpy(b + 30, e.nom, ln);
    return 30 + ln;
}

inline size_t descripteur(uint8_t *b, const Entree &e)
{
    le32(b, 0x08074B50); le32(b + 4, e.crc); le32(b + 8, e.taille); le32(b + 12, e.taille);
    return 16;
}

inline size_t central(uint8_t *b, const Entree &e, uint16_t heure, uint16_t date)
{
    size_t ln = strlen(e.nom);
    memset(b, 0, 46);
    le32(b, 0x02014B50);
    le16(b + 4, 20); le16(b + 6, 20);
    le16(b + 8, 0x0008); le16(b + 10, 0);
    le16(b + 12, heure); le16(b + 14, date);
    le32(b + 16, e.crc); le32(b + 20, e.taille); le32(b + 24, e.taille);
    le16(b + 28, (uint16_t)ln);
    le32(b + 42, e.decalage);
    memcpy(b + 46, e.nom, ln);
    return 46 + ln;
}

inline size_t fin(uint8_t *b, int n, uint32_t taille_central, uint32_t debut_central)
{
    memset(b, 0, 22);
    le32(b, 0x06054B50);
    le16(b + 8, (uint16_t)n); le16(b + 10, (uint16_t)n);
    le32(b + 12, taille_central); le32(b + 16, debut_central);
    return 22;
}

// date et heure MS-DOS a partir d'une date (annee, mois 1-12, jour, h, min, s)
inline void dos(int an, int mo, int j, int h, int mi, int s, uint16_t *heure, uint16_t *date)
{
    if (an < 1980) { an = 1980; mo = 1; j = 1; }
    *heure = (uint16_t)((h << 11) | (mi << 5) | (s / 2));
    *date = (uint16_t)(((an - 1980) << 9) | (mo << 5) | j);
}

}  // namespace zipf
