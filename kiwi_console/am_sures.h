// am_sures.h - stations AM "sures" (ondes courtes) qui emettent en continu ou presque
//
// Liste verifiee le 18/12/2026 dans les guides BDXC de la saison d'hiver 2026/27 (B26, mis a jour le
// 7/12/2026) et sur les pages des stations. Les horaires sont en UTC. CHU (Canada) n'y est plus : la
// station a cesse d'emettre en juin 2026. Les horaires changent fin mars (saison d'ete) : a reverifier.
// Ce fichier ne depend pas du materiel : il tourne aussi dans le simulateur PC.
#pragma once
#include <stdint.h>

namespace ams {

struct Station {
    const char *nom;        // "Channel 292"
    const char *pays;       // "Allemagne"
    const char *info;       // "musique, variétés · 10 kW"
    float khz;
    int16_t debut, fin;     // minutes UTC ; debut == fin : 24 h sur 24
    float lat, lon;         // emetteur
};

int nb();
const Station &station(int i);
// a l'antenne a cette heure (epoch UTC en secondes) ; epoch 0 (heure inconnue) : true
bool a_lantenne(const Station &s, uint32_t epoch);
// minutes avant la prochaine reprise (0 si a l'antenne)
int minutes_avant(const Station &s, uint32_t epoch);
// "24 h/24" ou "07:50 – 03:00 UTC"
void horaire(const Station &s, char *dst, int n);

}  // namespace ams
