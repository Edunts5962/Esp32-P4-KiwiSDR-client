// =====================================================================
// p4_carte.h - carte GUITION JC4880P443C_I_W (ESP32-P4 + ESP32-C6)
// Broches relevees sur la carte (schema V1.0) et deja eprouvees sur le
// materiel lors des essais (ecran, PPA, tactile, SD).
// Les broches SDIO du C6 (18, 19, 14-17, reset 54) sont reservees a
// ESP-Hosted : elles ne doivent servir a rien d'autre.
// =====================================================================
#pragma once

namespace p4 {
// ecran MIPI-DSI ST7701S, natif portrait 480 x 800, affiche en paysage 800 x 480
constexpr int ECRAN_L = 800, ECRAN_H = 480;          // paysage (ce que dessine l'interface)
constexpr int NATIF_L = 480, NATIF_H = 800;          // portrait (ce que recoit la dalle)
constexpr int LCD_RST = 5, LCD_BL = 23;
constexpr int DSI_LDO_CANAL = 3, DSI_LDO_MV = 2500;  // alimentation du PHY MIPI
// bus I2C partage : tactile GT911 + codec ES8311
constexpr int I2C_SDA = 7, I2C_SCL = 8;
constexpr int GT911_ADR1 = 0x5D, GT911_ADR2 = 0x14;  // RST (22) et INT (21) ne sont pas pilotes
constexpr int ES8311_ADR = 0x18;
// carte microSD : emplacement 0 du SDMMC (broches IO MUX), alimentee par le LDO canal 4
constexpr int SD_CLK = 43, SD_CMD = 44, SD_D0 = 39, SD_D1 = 40, SD_D2 = 41, SD_D3 = 42;
constexpr int SD_LDO_CANAL = 4;
constexpr int SD_KHZ = 10000;                         // 10 MHz : valeur eprouvee (le C6 occupe l'emplacement 1)
// audio I2S vers le codec ES8311, ampli du haut-parleur
constexpr int I2S_MCLK = 13, I2S_BCLK = 12, I2S_WS = 10, I2S_DOUT = 9, I2S_DIN = 48;
constexpr int PA = 11;
// reserve DMA interne demandee avant d'ouvrir une connexion radio (Wi-Fi par le C6) : NE PAS ABAISSER
constexpr unsigned DMA_LIBRE_MIN = 24576, DMA_BLOC_MIN = 16384;
}
