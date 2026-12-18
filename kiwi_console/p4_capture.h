// =====================================================================
// p4_capture.h - copies d'ecran JPEG de la carte ESP32-P4
//   - l'interface demande une copie (bouton photo, page web, moniteur serie) ;
//   - a l'image suivante, l'image 800 x 480 est copiee (1 ms environ) ;
//   - une tache de fond l'encode avec l'encodeur JPEG materiel du P4
//     (qualite 95, YUV444) et l'ecrit sur la carte SD :
//       /kiwi/captures/S0001/0001_RADIO.jpg, 0002_MENU.jpg...
//     une session = un dossier ; une nouvelle session a chaque demarrage
//     (a la premiere copie) ou a la demande ;
//   - la derniere copie reste aussi en memoire : /api/p4/screenshot.jpg
//   - portail web : liste des sessions, images, archive ZIP d'une session.
// =====================================================================
#pragma once
#include <stdint.h>
#include <WebServer.h>

namespace cap {
bool init();                                   // apres la carte SD ; false : pas d'encodeur JPEG
void demander(const char *origine);
void cadre(const uint16_t *image);             // appele a chaque image par l'interface
void nouvelle_session();
void etat(int *session, int *nombre, bool *occupee);
bool bouton();
void bouton_regler(bool oui);                  // enregistre en NVS par l'appelant
void web(WebServer &s);                        // routes /api/p4/capture...
// moniteur serie
uint32_t total();
uint32_t echecs();
const char *derniere_raison();
}
