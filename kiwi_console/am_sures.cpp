// am_sures.cpp - stations AM sures (voir am_sures.h pour les sources)
#include "am_sures.h"
#include <stdio.h>

namespace ams {

#define H(h, m) ((int16_t)((h) * 60 + (m)))
static const Station S[] = {
    // signaux horaires : toujours la, une voix donne l'heure UTC chaque minute
    { "WWV · horloge parlante", "USA (Colorado)", "heure UTC à la voix, top chaque seconde", 10000, 0, 0, 40.68f, -105.04f },
    { "WWV · horloge parlante", "USA (Colorado)", "le jour, ou la nuit vers l'Europe", 15000, 0, 0, 40.68f, -105.04f },
    { "WWV · horloge parlante", "USA (Colorado)", "plutôt la nuit", 5000, 0, 0, 40.68f, -105.04f },
    // Europe
    { "Channel 292", "Allemagne", "musique, émissions variées", 6070, 0, 0, 48.62f, 11.55f },
    { "Channel 292", "Allemagne", "musique, émissions variées", 9670, 0, 0, 48.62f, 11.55f },
    { "Radio Mi Amigo", "Allemagne", "musique pop, un peu de français", 6085, H(8, 0), H(18, 0), 50.48f, 6.52f },
    { "Shortwave Radio", "Allemagne", "musique, émissions variées", 6160, H(8, 0), H(16, 0), 53.36f, 10.21f },
    { "World Music Radio", "Danemark", "musique du monde · faible puissance", 5930, 0, 0, 55.47f, 8.70f },
    // Ameriques du Nord
    { "WRMI", "USA (Floride)", "programmes variés, vers l'Europe", 15770, 0, 0, 27.46f, -80.94f },
    { "WRMI", "USA (Floride)", "programmes variés", 9395, 0, 0, 27.46f, -80.94f },
    { "WRMI", "USA (Floride)", "programmes variés", 7730, 0, 0, 27.46f, -80.94f },
    { "CFRX Toronto", "Canada", "infos en anglais (même fréquence que Channel 292)", 6070, 0, 0, 43.51f, -79.63f },
    // Amerique du Sud
    { "Radio Nacional da Amazônia", "Brésil", "portugais, musique brésilienne", 11780, H(11, 0), H(3, 0), -15.61f, -47.60f },
    { "Radio Nacional da Amazônia", "Brésil", "portugais, musique brésilienne", 6180, H(7, 50), H(3, 0), -15.61f, -47.60f },
    { "Radio Inconfidência", "Brésil", "portugais, musique", 15190, 0, 0, -19.92f, -43.94f },
    { "Radio Nove de Julho", "Brésil", "portugais, religieux", 9818.7f, 0, 0, -23.55f, -46.63f },
    // Asie
    { "China National Radio 1", "Chine", "chinois, infos · horaires 2025", 9500, H(20, 25), H(18, 5), 38.04f, 114.51f },
};
#undef H
static const int N = sizeof(S) / sizeof(S[0]);

int nb() { return N; }
const Station &station(int i) { return S[i < 0 ? 0 : (i >= N ? N - 1 : i)]; }

static int minute_utc(uint32_t epoch) { return (int)((epoch % 86400u) / 60u); }

bool a_lantenne(const Station &s, uint32_t epoch)
{
    if (!epoch || s.debut == s.fin) return true;
    int m = minute_utc(epoch);
    if (s.debut < s.fin) return m >= s.debut && m < s.fin;
    return m >= s.debut || m < s.fin;            // passe minuit
}

int minutes_avant(const Station &s, uint32_t epoch)
{
    if (a_lantenne(s, epoch)) return 0;
    int m = minute_utc(epoch);
    return (s.debut - m + 1440) % 1440;
}

void horaire(const Station &s, char *dst, int n)
{
    if (s.debut == s.fin) { snprintf(dst, n, "24 h/24"); return; }
    snprintf(dst, n, "%02d:%02d – %02d:%02d UTC", s.debut / 60, s.debut % 60, s.fin / 60, s.fin % 60);
}

}  // namespace ams
