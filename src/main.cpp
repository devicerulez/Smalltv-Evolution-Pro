// ============================================================================
//  Small TV Evolution Pro  -  firmware per NM-TV-154 (ESP32-WROOM-32E)
//
//  Menu di schermate comandato dal pulsante touch superiore (GPIO32 / T9)
//  oppure dai tre tasti dell'interfaccia web:
//    MENU   : 1 tocco = avanti, 2 tocchi = indietro, tieni premuto = entra
//    DENTRO : 1 tocco = funzione successiva, 2 tocchi = funzione precedente,
//             tieni premuto = torna al menu
//    Tieni premuto 8 secondi = portale di configurazione WiFi/citta'
//
//  Meteo : principale | prossimi 3 giorni | grafico temperatura
//  Aria  : indice EAQI | salute (UV e pollini)
//  Cripto : candele in tempo reale delle criptovalute scelte dal web
//  Fasi Lunari : fase della luna di oggi, illuminazione e prossima luna piena
//  Timer : conto alla rovescia a ore, minuti e secondi (impostabile dal web)
//  Salvaschermo : dopo un po' di inattivita' mostra a giro le funzioni scelte dal web
//  Frattali, Countdown, Citazione, Numeri, Post-it : schermate nuove della 2.0.1
//  Radar ISS : posizione della stazione spaziale, traccia dell'orbita e prossimo passaggio
//  Bibigotchi : Bibi, il barboncino nero che cambia umore
//  Bibi AI : assistente AI su servizio esterno (chat dal web, espressioni animate, memoria)
//  Radar Voli : aerei in volo vicino a te (adsb.fi, rotte da adsbdb)
//  Foto : galleria delle foto caricate dal web
//  Quadranti : 5 orologi (semplice, analogico, flip, Matrix, citta' del mondo)
//  Pomodoro : timer di concentrazione | livelli, XP, badge e statistiche
//  Sistema : pioggia Matrix con statistiche del dispositivo
//  Dati: Open-Meteo (gratuito, nessuna chiave API)
// ============================================================================
#include <Arduino.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <WebServer.h>
#include <DNSServer.h>
#include <ESPmDNS.h>
#include <Preferences.h>
#include <Update.h>
#include <ArduinoJson.h>
#include <TFT_eSPI.h>
#include <LittleFS.h>
#include "jpegdec.h"
#include "bibi.h"
#include "iss.h"
#include "moon.h"
#include "moondraw.h"
#include "logo.h"
#include "fractal.h"
#include "lucky.h"
#include "quotes.h"
#include "qrender.h"
#include <time.h>
#include <math.h>

#define FW_VERSION "2.0.8"

// ---------------------------------------------------------------- Pin -------
#define PIN_BL        19   // retroilluminazione, PWM, attiva bassa
#define PIN_PANEL_PWR 21   // alimentazione pannello, va portato a LOW
#define PIN_TOUCH     32   // pulsante touch (canale T9)
#define AP_NAME       "NM-TV-Setup"

// ------------------------------------------------------------- Colori -------
#define RGB565(r, g, b) ((uint16_t)((((r) & 0xF8) << 8) | (((g) & 0xFC) << 3) | (((b) & 0xF8) >> 3)))

static inline uint16_t c565(uint32_t rgb) {
  return RGB565((rgb >> 16) & 255, (rgb >> 8) & 255, rgb & 255);
}

// t = 0 -> a, t = 255 -> b
uint32_t mixRGB(uint32_t a, uint32_t b, uint8_t t) {
  uint32_t r  = (((a >> 16) & 255) * (255 - t) + ((b >> 16) & 255) * t) / 255;
  uint32_t g  = (((a >> 8) & 255) * (255 - t) + ((b >> 8) & 255) * t) / 255;
  uint32_t bl = ((a & 255) * (255 - t) + (b & 255) * t) / 255;
  return (r << 16) | (g << 8) | bl;
}

// colori fissi (icone meteo e segnali): non dipendono dal tema
static const uint16_t C_SUN    = RGB565(255, 196, 40);
static const uint16_t C_CLOUD  = RGB565(206, 215, 232);
static const uint16_t C_CLOUDD = RGB565(120, 132, 156);
static const uint16_t C_RAIN   = RGB565(70, 150, 255);
static const uint16_t C_SNOW   = RGB565(235, 243, 255);
static const uint16_t C_BOLT   = RGB565(255, 225, 60);
static const uint16_t C_MAX    = RGB565(255, 150, 60);
static const uint16_t C_MIN    = RGB565(110, 190, 255);
static const uint16_t C_MOON   = RGB565(236, 236, 205);
static const uint16_t C_ERR    = RGB565(255, 110, 110);
static const uint16_t C_AIR    = RGB565(80, 220, 200);

// Temi (0xRRGGBB), gli stessi di SmallTV Evolution. Il primo (Neon) e' quello di default.
struct Theme {
  uint32_t bg, card, a1, a2, text, dim, band;
};
const Theme THEMES[] = {
  // bg        card      a1        a2        text      dim       band
  {0x05060F, 0x0E1230, 0x00E5FF, 0xFF2E93, 0xFFFFFF, 0x6B7399, 0x2A1470},  // Neon
  {0x030F0E, 0x0A2422, 0x2DFFB2, 0x7C5CFF, 0xEFFFFA, 0x5F8F86, 0x0B4A48},  // Aurora
  {0x120610, 0x2A0F26, 0xFF9F1C, 0xFF3D81, 0xFFF4E6, 0x9C6B7E, 0x6A1A4A},  // Tramonto
  {0x06101C, 0x0F2338, 0x7FD1FF, 0xA78BFA, 0xF2F8FF, 0x6F8CAB, 0x14487A},  // Ghiaccio
  {0x000000, 0x14100A, 0xFFB000, 0xFF6A00, 0xFFE9B8, 0x7A5C1E, 0x4A3400},  // Ambra
};
const uint8_t THEME_COUNT = sizeof(THEMES) / sizeof(THEMES[0]);
static const char* const THEME_NAME[5] = {"Neon (cyberpunk)", "Aurora", "Tramonto", "Ghiaccio", "Ambra"};
const Theme* th = &THEMES[0];

// colori del tema in uso (si impostano con applyTheme)
uint16_t C_BG = 0, C_CARD = 0, C_TRACK = 0, C_TEXT = 0xFFFF, C_DIM = 0, C_ACC = 0, C_ACC2 = 0;

void applyTheme(uint8_t i) {
  if (i >= THEME_COUNT) i = 0;
  th = &THEMES[i];
  C_BG    = c565(th->bg);
  C_CARD  = c565(th->card);
  C_TRACK = c565(mixRGB(th->card, th->dim, 90));
  C_TEXT  = c565(th->text);
  C_DIM   = c565(th->dim);
  C_ACC   = c565(th->a1);
  C_ACC2  = c565(th->a2);
}

// Fasce EAQI (indice europeo): 0-20, 20-40, 40-60, 60-80, 80-100, >100
static const uint16_t BANDCOL[6] = {
  RGB565(80, 240, 230), RGB565(80, 204, 170), RGB565(240, 230, 65),
  RGB565(255, 80, 80),  RGB565(160, 0, 60),   RGB565(135, 40, 140)
};
static const char* BANDTXT[6] = {"Ottima", "Buona", "Discreta", "Scadente", "Molto scadente", "Pessima"};

static const char* GIORNI[7] = {"Dom", "Lun", "Mar", "Mer", "Gio", "Ven", "Sab"};
static const char* MESI[12]  = {"Gennaio", "Febbraio", "Marzo", "Aprile", "Maggio", "Giugno",
                                "Luglio", "Agosto", "Settembre", "Ottobre", "Novembre", "Dicembre"};

static const char* TZ_ROME = "CET-1CEST,M3.5.0,M10.5.0/3";   // Europe/Rome, ora legale automatica

static const uint32_t WEATHER_MS = 10UL * 60UL * 1000UL;     // meteo ogni 10 minuti
static const uint32_t AIR_MS     = 30UL * 60UL * 1000UL;     // aria ogni 30 minuti

// ------------------------------------------------------- Configurazione -----
struct CdEvent {
  char name[17];   // nome dell'evento (ASCII)
  uint16_t y;      // anno
  uint8_t m, d;    // mese 1..12 e giorno 1..31 (m = 0: evento vuoto)
  bool yearly;     // si ripete ogni anno
};
struct NoteItem {
  char text[41];   // testo del post-it (ASCII, con emoticon come :) ;) :D <3)
  bool on;
};

static const int HA_N = 14;          // righe configurabili della schermata Casa
struct HaRow {
  uint8_t kind;    // 0 nessuna, 1 temperatura, 2 potenza, 3 energia giornaliera, 4 luce, 5 movimento
  char ent[48];    // entity_id di Home Assistant (es. light.salotto)
  char lab[9];     // nome breve sul display (ASCII)
};

struct Config {
  String ssid, pass, cityq, city;
  float lat = 0, lon = 0;
  bool geo = false, fmt12 = false, inv = true, rot = false;
  uint8_t theme = 0;
  uint8_t bright = 100;                        // luminosita' di giorno 5..100
  bool nightOn = false;                        // modalita' notturna
  uint16_t nStart = 22 * 60, nEnd = 7 * 60;    // fascia notturna (minuti dalla mezzanotte)
  uint8_t nBright = 10;                        // luminosita' notturna 0..100 (0 = spento)
  bool nightNoSs = false;                      // di notte: niente salvaschermo, resta il Meteo principale
  uint8_t startSel = 0;                        // 0 = menu, 1..N = apri subito quella funzione
  uint32_t cMask = 0x13;                       // criptovalute scelte (bit per bit): BTC, ETH, SOL
  uint8_t cSec = 5;                            // secondi per ogni cripto (1..60)
  uint8_t cInt = 1;                            // intervallo candele: 0=5m 1=15m 2=1h 3=4h
  uint8_t mig = 0;                             // versione di migrazione delle impostazioni
  uint8_t pSec = 5;                            // secondi per ogni foto (1..60)
  uint8_t pFit = 0;                            // foto caricate: 0 = adattate (riempiono), 1 = intere con bordi neri
  uint8_t pomW = 25, pomB = 5, pomL = 15;      // Pomodoro: lavoro, pausa, pausa lunga (minuti)
  uint8_t tmH = 0, tmM = 10, tmS = 0;          // Timer: ore, minuti, secondi iniziali
  // Bibi AI (servizio esterno): 0 = Claude (Anthropic), 1 = compatibile OpenAI (indirizzo, modello e chiave a scelta)
  uint8_t aiProv = 1;
  String aiUrl = "https://text.pollinations.ai/openai", aiModel = "openai", aiKey;
  bool aiDaily = true;                         // una frase nuova ogni giorno
  uint8_t flKm = 50;                           // Radar voli: raggio in km
  uint8_t eqMin = 25;                          // Terremoti Italia: magnitudo minima x10 (20, 25, 30, 40)
  uint8_t wc[4] = {0, 0, 0, 0};                // Quadrante citta: indici nell'elenco WC_CITY (riempiti al caricamento)
  String haUrl, haTok;                         // Casa: indirizzo di Home Assistant e token di accesso
  uint8_t haSec = 10;                          // Casa: secondi tra gli aggiornamenti (5..60)
  HaRow ha[HA_N] = {};                         // Casa: sensori e luci
  uint8_t xpGoal = 4;                          // obiettivo giornaliero di pomodori
  bool ssOn = false;                           // salvaschermo attivo
  uint8_t ssMin = 5;                           // minuti di inattivita' prima che parta (1..60)
  uint8_t ssSec = 5;                           // secondi per ogni funzione (1..60)
  uint32_t ssMask = 1;                         // funzioni scelte: bit n = n-esima funzione dell'elenco (la 1a = bit 0)
  CdEvent cd[3] = {};                          // eventi del Countdown
  NoteItem nt[3] = {};                         // note del Post-it
};
Config cfg;
Preferences prefs;

// testo ASCII: le lettere accentate italiane (UTF-8) diventano lettera + apostrofo (e' a' o'), il resto non ASCII e' scartato
static void noteCopy(char* dst, size_t n, const char* src) {
  size_t j = 0;
  for (size_t i = 0; src && src[i] && j < n - 1; i++) {
    const uint8_t c = (uint8_t)src[i];
    if (c >= 32 && c < 127) {
      dst[j++] = (char)c;
    } else if (c == 0xC3 && src[i + 1]) {
      const uint8_t d = (uint8_t)src[++i];
      char base = 0;
      switch (d) {
        case 0xA0: case 0xA1: base = 'a'; break;
        case 0xA8: case 0xA9: base = 'e'; break;
        case 0xAC: case 0xAD: base = 'i'; break;
        case 0xB2: case 0xB3: base = 'o'; break;
        case 0xB9: case 0xBA: base = 'u'; break;
        case 0x80: case 0x81: base = 'A'; break;
        case 0x88: case 0x89: base = 'E'; break;
        case 0x8C: case 0x8D: base = 'I'; break;
        case 0x92: case 0x93: base = 'O'; break;
        case 0x99: case 0x9A: base = 'U'; break;
        default: break;
      }
      if (base && j + 2 < n) {
        dst[j++] = base;
        dst[j++] = '\'';
      }
    }
  }
  dst[j] = 0;
  while (j > 0 && dst[j - 1] == ' ') dst[--j] = 0;
}

static void cdSetDate(CdEvent& e, const String& ds) {          // "AAAA-MM-GG"; data non valida = evento vuoto
  int y = 0, m = 0, d = 0;
  e.y = 0;
  e.m = 0;
  e.d = 0;
  if (sscanf(ds.c_str(), "%d-%d-%d", &y, &m, &d) == 3 && y >= 2000 && y <= 2100 && m >= 1 && m <= 12 && d >= 1 && d <= 31) {
    e.y = (uint16_t)y;
    e.m = (uint8_t)m;
    e.d = (uint8_t)d;
  }
}

void loadCfg() {
  prefs.begin("nmtv", true);
  cfg.ssid  = prefs.getString("ssid", "");
  cfg.pass  = prefs.getString("pass", "");
  cfg.cityq = prefs.getString("cityq", "Roma");
  cfg.city  = prefs.getString("city", "");
  cfg.lat   = prefs.getFloat("lat", 0);
  cfg.lon   = prefs.getFloat("lon", 0);
  cfg.geo   = prefs.getBool("geo", false);
  cfg.fmt12 = prefs.getBool("fmt12", false);
  cfg.inv   = prefs.getBool("inv", true);
  cfg.rot   = prefs.getBool("rot", false);
  cfg.theme = prefs.getUChar("theme", 0);
  cfg.bright  = prefs.getUChar("bri", 100);
  cfg.nightOn = prefs.getBool("nOn", false);
  cfg.nStart  = prefs.getUShort("nS", 22 * 60);
  cfg.nEnd    = prefs.getUShort("nE", 7 * 60);
  cfg.nBright = prefs.getUChar("nB", 10);
  cfg.nightNoSs = prefs.getBool("nNS", false);
  cfg.startSel = prefs.getUChar("st", 0);
  cfg.cMask = prefs.getUInt("cm", 0x13);
  cfg.cSec = prefs.getUChar("cs", 5);
  cfg.cInt = prefs.getUChar("ci", 1);
  cfg.mig = prefs.getUChar("mv", 0);
  cfg.pSec = prefs.getUChar("ps", 5);
  cfg.pFit = prefs.getUChar("pf", 0);
  cfg.pomW = prefs.getUChar("pw", 25);
  cfg.pomB = prefs.getUChar("pb", 5);
  cfg.pomL = prefs.getUChar("pl", 15);
  cfg.tmH = prefs.getUChar("tmh", 0);
  cfg.tmM = prefs.getUChar("tmm", 10);
  cfg.tmS = prefs.getUChar("tms", 0);
  if (cfg.tmH > 23 || cfg.tmM > 59 || cfg.tmS > 59 || (cfg.tmH + cfg.tmM + cfg.tmS) == 0) { cfg.tmH = 0; cfg.tmM = 10; cfg.tmS = 0; }
  cfg.aiProv = prefs.getUChar("aip", 1);
  cfg.aiUrl = prefs.getString("aiu", "https://text.pollinations.ai/openai");
  cfg.aiModel = prefs.getString("aim", "openai");
  cfg.aiKey = prefs.getString("aik", "");
  cfg.aiDaily = prefs.getBool("aid", true);
  if (cfg.aiProv > 1) cfg.aiProv = 1;
  cfg.flKm = prefs.getUChar("flk", 50);
  if (cfg.flKm < 10 || cfg.flKm > 250) cfg.flKm = 50;
  cfg.haUrl = prefs.getString("haU", "");
  cfg.haTok = prefs.getString("haT", "");
  cfg.haSec = prefs.getUChar("haS", 10);
  if (cfg.haSec < 5 || cfg.haSec > 60) cfg.haSec = 10;
  for (int i = 0; i < HA_N; i++) {
    char k[8];
    snprintf(k, sizeof k, "h%dk", i);
    cfg.ha[i].kind = prefs.getUChar(k, 0);
    if (cfg.ha[i].kind > 5) cfg.ha[i].kind = 0;
    snprintf(k, sizeof k, "h%de", i);
    strlcpy(cfg.ha[i].ent, prefs.getString(k, "").c_str(), sizeof cfg.ha[i].ent);
    snprintf(k, sizeof k, "h%dl", i);
    strlcpy(cfg.ha[i].lab, prefs.getString(k, "").c_str(), sizeof cfg.ha[i].lab);
  }
  cfg.eqMin = prefs.getUChar("eqm", 25);
  if (cfg.eqMin < 10 || cfg.eqMin > 50) cfg.eqMin = 25;
  cfg.wc[0] = prefs.getUChar("wc0", 0);
  cfg.wc[1] = prefs.getUChar("wc1", 255);
  cfg.wc[2] = prefs.getUChar("wc2", 255);
  cfg.wc[3] = prefs.getUChar("wc3", 255);
  cfg.xpGoal = prefs.getUChar("xpg", 4);
  if (cfg.xpGoal < 1 || cfg.xpGoal > 12) cfg.xpGoal = 4;
  cfg.ssOn = prefs.getBool("sso", false);
  cfg.ssMin = prefs.getUChar("ssm", 5);
  cfg.ssSec = prefs.getUChar("sst", 5);
  cfg.ssMask = prefs.getUInt("ssk", 1);
  if (cfg.ssMin < 1 || cfg.ssMin > 60) cfg.ssMin = 5;
  if (cfg.ssSec < 1 || cfg.ssSec > 60) cfg.ssSec = 5;
  if (!cfg.ssMask) cfg.ssMask = 1;
  for (int i = 0; i < 3; i++) {
    char k[8];
    snprintf(k, sizeof k, "c%dn", i);
    noteCopy(cfg.cd[i].name, sizeof cfg.cd[i].name, prefs.getString(k, i == 0 ? "Natale" : "").c_str());
    snprintf(k, sizeof k, "c%dd", i);
    cdSetDate(cfg.cd[i], prefs.getString(k, i == 0 ? "2026-12-25" : ""));
    snprintf(k, sizeof k, "c%dy", i);
    cfg.cd[i].yearly = prefs.getBool(k, i == 0);
    snprintf(k, sizeof k, "t%d", i);
    noteCopy(cfg.nt[i].text, sizeof cfg.nt[i].text, prefs.getString(k, i == 0 ? "Ciao! :)" : "").c_str());
    snprintf(k, sizeof k, "t%do", i);
    cfg.nt[i].on = prefs.getBool(k, i == 0);
  }
  prefs.end();
  if (cfg.theme >= THEME_COUNT) cfg.theme = 0;
  if (cfg.bright < 5 || cfg.bright > 100) cfg.bright = 100;
  if (cfg.nBright > 100) cfg.nBright = 10;
  if (cfg.startSel > 32) cfg.startSel = 0;
  if (cfg.pSec < 1 || cfg.pSec > 60) cfg.pSec = 5;
  if (cfg.pFit > 1) cfg.pFit = 0;
  if (cfg.pomW < 1 || cfg.pomW > 99) cfg.pomW = 25;
  if (cfg.pomB < 1 || cfg.pomB > 99) cfg.pomB = 5;
  if (cfg.pomL < 1 || cfg.pomL > 99) cfg.pomL = 15;
  cfg.cMask &= 0xFFFFFu;
  if (cfg.cMask == 0) cfg.cMask = 0x13;
  if (cfg.cSec < 1 || cfg.cSec > 60) cfg.cSec = 5;
  if (cfg.cInt > 3) cfg.cInt = 1;
  if (cfg.nStart > 1439) cfg.nStart = 22 * 60;
  if (cfg.nEnd > 1439) cfg.nEnd = 7 * 60;
}

void saveCfg() {
  prefs.begin("nmtv", false);
  prefs.putString("ssid", cfg.ssid);
  prefs.putString("pass", cfg.pass);
  prefs.putString("cityq", cfg.cityq);
  prefs.putString("city", cfg.city);
  prefs.putFloat("lat", cfg.lat);
  prefs.putFloat("lon", cfg.lon);
  prefs.putBool("geo", cfg.geo);
  prefs.putBool("fmt12", cfg.fmt12);
  prefs.putBool("inv", cfg.inv);
  prefs.putBool("rot", cfg.rot);
  prefs.putUChar("theme", cfg.theme);
  prefs.putUChar("bri", cfg.bright);
  prefs.putBool("nOn", cfg.nightOn);
  prefs.putUShort("nS", cfg.nStart);
  prefs.putUShort("nE", cfg.nEnd);
  prefs.putUChar("nB", cfg.nBright);
  prefs.putBool("nNS", cfg.nightNoSs);
  prefs.putUChar("st", cfg.startSel);
  prefs.putUInt("cm", cfg.cMask);
  prefs.putUChar("cs", cfg.cSec);
  prefs.putUChar("ci", cfg.cInt);
  prefs.putUChar("mv", cfg.mig);
  prefs.putUChar("ps", cfg.pSec);
  prefs.putUChar("pf", cfg.pFit);
  prefs.putUChar("pw", cfg.pomW);
  prefs.putUChar("pb", cfg.pomB);
  prefs.putUChar("pl", cfg.pomL);
  prefs.putUChar("tmh", cfg.tmH);
  prefs.putUChar("tmm", cfg.tmM);
  prefs.putUChar("tms", cfg.tmS);
  prefs.putUChar("aip", cfg.aiProv);
  prefs.putString("aiu", cfg.aiUrl);
  prefs.putString("aim", cfg.aiModel);
  prefs.putString("aik", cfg.aiKey);
  prefs.putBool("aid", cfg.aiDaily);
  prefs.putUChar("flk", cfg.flKm);
  prefs.putString("haU", cfg.haUrl);
  prefs.putString("haT", cfg.haTok);
  prefs.putUChar("haS", cfg.haSec);
  for (int i = 0; i < HA_N; i++) {
    char k[8];
    snprintf(k, sizeof k, "h%dk", i);
    prefs.putUChar(k, cfg.ha[i].kind);
    snprintf(k, sizeof k, "h%de", i);
    prefs.putString(k, cfg.ha[i].ent);
    snprintf(k, sizeof k, "h%dl", i);
    prefs.putString(k, cfg.ha[i].lab);
  }
  prefs.putUChar("eqm", cfg.eqMin);
  for (int i = 0; i < 4; i++) {
    char k[6];
    snprintf(k, sizeof k, "wc%d", i);
    prefs.putUChar(k, cfg.wc[i]);
  }
  prefs.putUChar("xpg", cfg.xpGoal);
  prefs.putBool("sso", cfg.ssOn);
  prefs.putUChar("ssm", cfg.ssMin);
  prefs.putUChar("sst", cfg.ssSec);
  prefs.putUInt("ssk", cfg.ssMask);
  for (int i = 0; i < 3; i++) {
    char k[8], ds[12] = "";
    snprintf(k, sizeof k, "c%dn", i);
    prefs.putString(k, cfg.cd[i].name);
    snprintf(k, sizeof k, "c%dd", i);
    if (cfg.cd[i].m) snprintf(ds, sizeof ds, "%04u-%02u-%02u", (unsigned)cfg.cd[i].y, (unsigned)cfg.cd[i].m, (unsigned)cfg.cd[i].d);
    prefs.putString(k, ds);
    snprintf(k, sizeof k, "c%dy", i);
    prefs.putBool(k, cfg.cd[i].yearly);
    snprintf(k, sizeof k, "t%d", i);
    prefs.putString(k, cfg.nt[i].text);
    snprintf(k, sizeof k, "t%do", i);
    prefs.putBool(k, cfg.nt[i].on);
  }
  prefs.end();
}

// ----------------------------------------------------------- Globali --------
TFT_eSPI tft = TFT_eSPI();
WebServer server(80);
DNSServer dns;
String netOpts;   // elenco reti WiFi (solo in modalita' portale)

// ------------------------------------------------------- Dati condivisi -----
struct Weather {
  bool valid = false;
  float t = 0, feels = 0, hum = 0, press = 0, wind = 0;
  int code = 0;
  bool day = true;
  float tmin[4] = {0, 0, 0, 0};
  float tmax[4] = {0, 0, 0, 0};
  int dcode[4] = {0, 0, 0, 0};
  String dday[4];
  int srH = 0, srM = 0, ssH = 0, ssM = 0;
  int8_t trend = 0;        // tendenza: 1 in aumento, -1 in calo, 0 stabile
  float hh[24];            // temperatura oraria, prime 24 ore a partire da adesso
  bool hvalid = false;
  int hstart = 0;          // ora del giorno del primo valore
  bool rvalid = false;     // dati del radar pioggia e delle allerte
  uint8_t pp[12] = {0};    // probabilita' di precipitazione (%) delle prossime 12 ore
  float pr[12] = {0};      // precipitazione (mm/h)
  uint8_t th[12] = {0};    // temporali: 0 no, 1 probabili, 2 con grandine
  uint8_t nAl = 0;         // allerte calcolate dalle previsioni (le piu' gravi per prime)
  uint8_t alLv[4] = {0};   // 1 gialla, 2 arancione, 3 rossa
  char alTx[4][30] = {{0}};
  time_t upd = 0;
};
struct Air {
  bool valid = false;
  float aqi = 0, pm25 = 0, pm10 = 0;
  float uv = 0, uvMax = 0;               // indice UV attuale e massimo previsto oggi
  float pGrass = 0, pOlive = 0, pBirch = 0;   // pollini in granuli/m3
  bool hasPollen = false;
  time_t upd = 0;
};

enum { ST_WIFI, ST_GEO, ST_FETCH, ST_OK, ST_ERR_GEO, ST_ERR_NET };

SemaphoreHandle_t mtx;
Weather Wsh, W;          // Wsh = scritto dal task dati, W = copia per il display
Air Ash, A;
volatile uint32_t gVer = 0;
volatile int gStatus = ST_WIFI;
volatile bool gPortal = false;   // vero durante il portale o un aggiornamento: il task dati si ferma
uint32_t seenVer = 0;

void setStatus(int s) {
  if (gStatus != s) {
    gStatus = s;
    gVer = gVer + 1;
  }
}

const char* statusText() {
  switch (gStatus) {
    case ST_WIFI:    return "Connessione WiFi...";
    case ST_GEO:     return "Ricerca citta...";
    case ST_FETCH:   return "Aggiorno i dati...";
    case ST_ERR_GEO: return "Citta non trovata";
    case ST_ERR_NET: return "Errore di rete";
    default:         return "";
  }
}

bool syncData() {
  if (gVer == seenVer) return false;
  xSemaphoreTake(mtx, portMAX_DELAY);
  W = Wsh;
  A = Ash;
  seenVer = gVer;
  xSemaphoreGive(mtx);
  return true;
}

// ----------------------------------------------------------- Utilita' -------
String urlEnc(const String& s) {
  String o;
  char b[4];
  for (size_t i = 0; i < s.length(); i++) {
    uint8_t c = (uint8_t)s[i];
    if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
      o += (char)c;
    } else {
      snprintf(b, sizeof b, "%%%02X", c);
      o += b;
    }
  }
  return o;
}

String htmlEsc(const String& s) {
  String o;
  for (size_t i = 0; i < s.length(); i++) {
    char c = s[i];
    if (c == '&') o += "&amp;";
    else if (c == '<') o += "&lt;";
    else if (c == '>') o += "&gt;";
    else if (c == '"') o += "&quot;";
    else if (c == '\'') o += "&#39;";
    else o += c;
  }
  return o;
}

bool getTm(struct tm& t) {
  time_t now = time(nullptr);
  if (now < 1700000000) return false;
  localtime_r(&now, &t);
  return true;
}

String fmtHM(int h, int m) {
  char b[16];
  if (cfg.fmt12) {
    int hh = h % 12;
    if (hh == 0) hh = 12;
    snprintf(b, sizeof b, "%d:%02d %s", hh, m, h >= 12 ? "PM" : "AM");
  } else {
    snprintf(b, sizeof b, "%02d:%02d", h, m);
  }
  return String(b);
}

String hourLabel(int h) {
  char b[8];
  if (cfg.fmt12) {
    int hh = h % 12;
    if (hh == 0) hh = 12;
    snprintf(b, sizeof b, "%d%s", hh, h >= 12 ? "PM" : "AM");
  } else {
    snprintf(b, sizeof b, "%02d", h);
  }
  return String(b);
}

int dowOf(int y, int m, int d) {   // 0 = domenica
  static const int tt[] = {0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4};
  if (m < 3) y -= 1;
  return (y + y / 4 - y / 100 + y / 400 + tt[m - 1] + d) % 7;
}

// ------------------------------------------------------ Luminosita' ---------
int curBright = -1;           // luminosita' applicata (-1 = ancora nessuna)

void setBacklight(uint8_t level) { ledcWrite(0, 255 - level); }   // retroilluminazione attiva bassa

// vero se l'ora attuale cade nella fascia notturna impostata
bool nightActive() {
  if (!cfg.nightOn || cfg.nStart == cfg.nEnd) return false;
  time_t now = time(nullptr);
  if (now < 1700000000) return false;        // ora non ancora sincronizzata
  struct tm ti;
  localtime_r(&now, &ti);
  int m = ti.tm_hour * 60 + ti.tm_min;
  if (cfg.nStart < cfg.nEnd) return m >= cfg.nStart && m < cfg.nEnd;
  return m >= cfg.nStart || m < cfg.nEnd;    // fascia a cavallo della mezzanotte
}

// applica la luminosita' di giorno o di notte (solo se cambiata, oppure con force)
void applyBrightness(bool force) {
  int target = nightActive() ? cfg.nBright : cfg.bright;
  if (force || target != curBright) {
    curBright = target;
    setBacklight((uint8_t)((target * 255 + 50) / 100));
  }
}

// ------------------------------------------------------------- Rete ---------
bool getJson(const String& url, JsonDocument& doc) {
  WiFiClientSecure client;
  client.setInsecure();
  HTTPClient http;
  http.setConnectTimeout(8000);
  http.setTimeout(10000);
  if (!http.begin(client, url)) return false;
  int code = http.GET();
  if (code != HTTP_CODE_OK) {
    http.end();
    return false;
  }
  String body = http.getString();
  http.end();
  return deserializeJson(doc, body) == DeserializationError::Ok;
}

// 0 = ok, 1 = errore di rete, 2 = citta' non trovata
int geocode() {
  String url = "https://geocoding-api.open-meteo.com/v1/search?name=" + urlEnc(cfg.cityq) +
               "&count=1&language=it&format=json";
  JsonDocument doc;
  if (!getJson(url, doc)) return 1;
  JsonArray r = doc["results"];
  if (r.isNull() || r.size() == 0) return 2;
  cfg.lat = r[0]["latitude"] | 0.0f;
  cfg.lon = r[0]["longitude"] | 0.0f;
  String nm = r[0]["name"].as<String>();
  cfg.city = nm.length() ? nm : cfg.cityq;
  cfg.geo = true;
  saveCfg();
  return 0;
}

bool fetchWeather() {
  String url = "https://api.open-meteo.com/v1/forecast?latitude=" + String(cfg.lat, 4) +
               "&longitude=" + String(cfg.lon, 4) +
               "&current=temperature_2m,relative_humidity_2m,apparent_temperature,is_day,"
               "weather_code,pressure_msl,wind_speed_10m"
               "&hourly=temperature_2m,precipitation_probability,precipitation,weather_code,wind_gusts_10m,cape"
               "&daily=weather_code,temperature_2m_max,temperature_2m_min,sunrise,sunset"
               "&timezone=Europe%2FRome&forecast_days=4&wind_speed_unit=kmh";
  JsonDocument doc;
  if (!getJson(url, doc)) return false;
  JsonObject cur = doc["current"];
  JsonObject d = doc["daily"];
  if (cur.isNull() || d.isNull()) return false;

  Weather w;
  w.valid = true;
  w.t     = cur["temperature_2m"] | 0.0f;
  w.feels = cur["apparent_temperature"] | 0.0f;
  w.hum   = cur["relative_humidity_2m"] | 0.0f;
  w.press = cur["pressure_msl"] | 0.0f;
  w.wind  = cur["wind_speed_10m"] | 0.0f;
  w.code  = cur["weather_code"] | 0;
  w.day   = (cur["is_day"] | 1) == 1;
  for (int i = 0; i < 4; i++) {
    w.dcode[i] = d["weather_code"][i] | 0;
    w.tmax[i]  = d["temperature_2m_max"][i] | 0.0f;
    w.tmin[i]  = d["temperature_2m_min"][i] | 0.0f;
    w.dday[i]  = d["time"][i].as<String>();
  }
  String sr = d["sunrise"][0].as<String>();   // "2026-11-15T06:55"
  String ss = d["sunset"][0].as<String>();
  if (sr.length() >= 16) { w.srH = sr.substring(11, 13).toInt(); w.srM = sr.substring(14, 16).toInt(); }
  if (ss.length() >= 16) { w.ssH = ss.substring(11, 13).toInt(); w.ssM = ss.substring(14, 16).toInt(); }

  // temperatura oraria: l'array parte da oggi alle 00:00, la prima ora utile e' quella attuale
  for (int i = 0; i < 24; i++) w.hh[i] = 0;
  String ct = cur["time"].as<String>();       // "2026-11-16T15:30"
  int h0 = (ct.length() >= 13) ? ct.substring(11, 13).toInt() : 0;
  if (h0 < 0 || h0 > 23) h0 = 0;
  JsonArray ha = doc["hourly"]["temperature_2m"];
  if (!ha.isNull() && (int)ha.size() >= h0 + 24) {
    for (int i = 0; i < 24; i++) w.hh[i] = ha[h0 + i] | 0.0f;
    w.hvalid = true;
    w.hstart = h0;
    const float dT = w.hh[3] - w.t;          // previsione tra 3 ore rispetto a adesso
    w.trend = dT >= 0.7f ? 1 : (dT <= -0.7f ? -1 : 0);
  }

  // radar pioggia, temporali e allerte (calcolate sulle previsioni delle prossime 24 ore)
  {
    JsonObject hr = doc["hourly"];
    JsonArray hp = hr["precipitation_probability"], hq = hr["precipitation"], hc = hr["weather_code"], hg = hr["wind_gusts_10m"], hk = hr["cape"];
    if (!hp.isNull() && !hq.isNull() && !hc.isNull() && !hg.isNull() && (int)hp.size() >= h0 + 24 && (int)hq.size() >= h0 + 24 &&
        (int)hc.size() >= h0 + 24 && (int)hg.size() >= h0 + 24) {
      w.rvalid = true;
      const bool hasCape = !hk.isNull() && (int)hk.size() >= h0 + 24;
      float maxR = 0, maxG = 0;
      bool thun = false, hail = false, snow = false, heavySnow = false;
      for (int i = 0; i < 24; i++) {
        const int k = h0 + i;
        const int pp = hp[k] | 0, wc = hc[k] | 0;
        const float pr = hq[k] | 0.0f, g = hg[k] | 0.0f, cape = hasCape ? (float)(hk[k] | 0.0f) : 0.0f;
        if (i < 12) {
          w.pp[i] = (uint8_t)(pp < 0 ? 0 : (pp > 100 ? 100 : pp));
          w.pr[i] = pr;
          w.th[i] = (wc == 96 || wc == 99) ? 2 : ((wc == 95 || (cape >= 1500.0f && pp >= 40 && pr >= 0.2f)) ? 1 : 0);
        }
        if (pr > maxR) maxR = pr;
        if (g > maxG) maxG = g;
        if (wc == 95) thun = true;
        if (wc == 96 || wc == 99) { thun = true; hail = true; }
        if ((wc >= 71 && wc <= 77) || wc == 85 || wc == 86) { snow = true; if (wc == 75 || wc == 86) heavySnow = true; }
      }
      uint8_t lv[6];
      char tx[6][30];
      int na = 0;
      if (thun) { lv[na] = hail ? 2 : 1; snprintf(tx[na], 30, hail ? "Temporali con grandine" : "Temporali"); na++; }
      if (maxR >= 4.0f) { lv[na] = maxR >= 20 ? 3 : (maxR >= 10 ? 2 : 1); snprintf(tx[na], 30, "Pioggia intensa %.0f mm/h", maxR); na++; }
      if (maxG >= 60.0f) { lv[na] = maxG >= 100 ? 3 : (maxG >= 80 ? 2 : 1); snprintf(tx[na], 30, "Vento forte %.0f km/h", maxG); na++; }
      if (snow) { lv[na] = heavySnow ? 2 : 1; snprintf(tx[na], 30, heavySnow ? "Neve abbondante" : "Neve"); na++; }
      const float hot = w.tmax[0] > w.tmax[1] ? w.tmax[0] : w.tmax[1], cold = w.tmin[0] < w.tmin[1] ? w.tmin[0] : w.tmin[1];
      if (hot >= 35.0f) { lv[na] = hot >= 40 ? 3 : (hot >= 38 ? 2 : 1); snprintf(tx[na], 30, "Caldo intenso %.0f C", hot); na++; }
      if (cold <= -3.0f) { lv[na] = cold <= -8 ? 2 : 1; snprintf(tx[na], 30, "Gelo %.0f C", cold); na++; }
      for (int a = 0; a < na; a++)                                  // ordina: prima le piu' gravi
        for (int b = a + 1; b < na; b++)
          if (lv[b] > lv[a]) {
            const uint8_t t = lv[a]; lv[a] = lv[b]; lv[b] = t;
            char tt[30]; memcpy(tt, tx[a], 30); memcpy(tx[a], tx[b], 30); memcpy(tx[b], tt, 30);
          }
      w.nAl = (uint8_t)(na > 4 ? 4 : na);
      for (int a = 0; a < w.nAl; a++) { w.alLv[a] = lv[a]; memcpy(w.alTx[a], tx[a], 30); }
    }
  }

  time_t n = time(nullptr);
  w.upd = (n > 1700000000) ? n : 0;

  xSemaphoreTake(mtx, portMAX_DELAY);
  Wsh = w;
  gVer = gVer + 1;
  xSemaphoreGive(mtx);
  return true;
}

bool fetchAir() {
  String url = "https://air-quality-api.open-meteo.com/v1/air-quality?latitude=" + String(cfg.lat, 4) +
               "&longitude=" + String(cfg.lon, 4) +
               "&current=european_aqi,pm10,pm2_5,uv_index,grass_pollen,olive_pollen,birch_pollen"
               "&daily=uv_index_max&forecast_days=1&timezone=Europe%2FRome";
  JsonDocument doc;
  if (!getJson(url, doc)) return false;
  JsonObject cur = doc["current"];
  if (cur.isNull()) return false;

  Air a;
  a.valid = true;
  a.aqi  = cur["european_aqi"] | 0.0f;
  a.pm25 = cur["pm2_5"] | 0.0f;
  a.pm10 = cur["pm10"] | 0.0f;
  a.uv    = cur["uv_index"] | 0.0f;
  a.uvMax = doc["daily"]["uv_index_max"][0] | 0.0f;
  a.hasPollen = !(cur["grass_pollen"].isNull() && cur["olive_pollen"].isNull() && cur["birch_pollen"].isNull());
  a.pGrass = cur["grass_pollen"] | 0.0f;
  a.pOlive = cur["olive_pollen"] | 0.0f;
  a.pBirch = cur["birch_pollen"] | 0.0f;
  time_t n = time(nullptr);
  a.upd = (n > 1700000000) ? n : 0;

  xSemaphoreTake(mtx, portMAX_DELAY);
  Ash = a;
  gVer = gVer + 1;
  xSemaphoreGive(mtx);
  return true;
}

// ------------------------------------------------------------ Cripto (dati) --
// Candele da Binance (mirror pubblico dei dati di mercato, nessuna chiave API).
static const int CR_COUNT = 20;   // criptovalute disponibili
static const int CR_N = 44;       // candele per grafico

struct CoinInfo { const char* sym; const char* name; uint32_t col; };
static const CoinInfo COINS[CR_COUNT] = {
  {"BTC", "Bitcoin", 0xF7931A}, {"ETH", "Ethereum", 0x627EEA}, {"BNB", "BNB", 0xF3BA2F},
  {"XRP", "XRP", 0xC8D2E1},     {"SOL", "Solana", 0x9945FF},   {"DOGE", "Dogecoin", 0xC2A633},
  {"ADA", "Cardano", 0x3C6EE6}, {"TRX", "TRON", 0xEB0029},     {"AVAX", "Avalanche", 0xE84142},
  {"LINK", "Chainlink", 0x2A5ADA}, {"DOT", "Polkadot", 0xE6007A}, {"TON", "Toncoin", 0x0098EA},
  {"SHIB", "Shiba Inu", 0xFFA400}, {"LTC", "Litecoin", 0x78A0DC}, {"BCH", "Bitcoin Cash", 0x8DC447},
  {"XLM", "Stellar", 0xC8C8DC}, {"UNI", "Uniswap", 0xFF007A}, {"ATOM", "Cosmos", 0x6E78BE},
  {"NEAR", "NEAR", 0x00EC97},   {"POL", "Polygon", 0x8247E5}};
static const char* const CR_INTV[4] = {"5m", "15m", "1h", "4h"};
static const uint16_t CR_INTMIN[4] = {5, 15, 60, 240};

struct CoinData {
  bool valid = false, err = false, tried = false;
  uint8_t n = 0, itv = 0;
  float o[CR_N], h[CR_N], l[CR_N], c[CR_N];
  time_t upd = 0;
  uint32_t tryAt = 0;
};
CoinData CD[CR_COUNT];
volatile uint32_t gCVer = 0;
volatile int gCryptoShow = -1;   // cripto mostrata adesso sul display (-1 = nessuna)

bool fetchCrypto(int id) {
  String url = String("https://data-api.binance.vision/api/v3/klines?symbol=") + COINS[id].sym +
               "USDT&interval=" + CR_INTV[cfg.cInt] + "&limit=" + String(CR_N);
  JsonDocument doc;
  bool ok = getJson(url, doc);
  CoinData c;
  if (ok) {
    JsonArray a = doc.as<JsonArray>();
    int n = (int)a.size();
    if (n > CR_N) n = CR_N;
    if (n < 2) ok = false;
    else {
      for (int i = 0; i < n; i++) {
        JsonArray k = a[i];
        c.o[i] = (float)atof(k[1] | "0");
        c.h[i] = (float)atof(k[2] | "0");
        c.l[i] = (float)atof(k[3] | "0");
        c.c[i] = (float)atof(k[4] | "0");
      }
      c.n = (uint8_t)n;
      c.valid = true;
      c.itv = cfg.cInt;
      time_t now = time(nullptr);
      c.upd = (now > 1700000000) ? now : 0;
    }
  }
  xSemaphoreTake(mtx, portMAX_DELAY);
  if (ok) {
    c.tried = true;
    c.tryAt = millis();
    CD[id] = c;
  } else {
    CD[id].tried = true;
    CD[id].err = true;
    CD[id].tryAt = millis();
  }
  gCVer = gCVer + 1;
  xSemaphoreGive(mtx);
  return ok;
}

// quale cripto aggiornare: quella mostrata ogni 10 s, le altre selezionate ogni 90 s
int pickCrypto() {
  const int want = gCryptoShow;
  if (want < 0 || want >= CR_COUNT) return -1;
  const uint32_t now = millis();
  for (int k = 0; k < CR_COUNT; k++) {
    const int i = (want + k) % CR_COUNT;
    if (k > 0 && !((cfg.cMask >> i) & 1u)) continue;
    const CoinData& d = CD[i];
    const bool good = d.valid && d.itv == cfg.cInt;
    const uint32_t lim = good ? (k == 0 ? 10000UL : 90000UL) : 8000UL;
    if (!d.tried || (now - d.tryAt) > lim) return i;
  }
  return -1;
}

// ------------------------------------------------------------ Radar ISS (dati) -
// Posizione reale da wheretheiss.at (HTTPS, nessuna chiave) con Open Notify di riserva; modello orbitale e prossimi passaggi calcolati qui.
// Tutto viene aggiornato dal task dati solo mentre la schermata Radar ISS e' aperta.
volatile bool gIssOpen = false;
static iss::Model issMsh = {false, 0, 0, 0, 0};     // modello condiviso (protetto da mtx)
static iss::Pass issNextSh = {}, issVisSh = {};
static bool issDoneSh = false;
static uint32_t issFixAt = 0;                       // quando e' arrivata l'ultima misura (secondi unix)
// stato interno del task dati
static float issN = iss::N_DEF, issPrevLat = 0, issAnchorU = 0;
static uint32_t issPrevT = 0, issAnchorT = 0, issScanAt = 0, issNextFetch = 0;
static bool issHaveAnchor = false;
static iss::Model issM = {false, 0, 0, 0, 0};
static iss::Scan issScan = {};

static void issApplyFix(uint32_t t, float lat, float lon) {
  bool asc = true, known = false;
  if (issPrevT && t > issPrevT + 4 && t - issPrevT < 900 && fabsf(lat - issPrevLat) > 0.0005f) {
    asc = lat > issPrevLat;
    known = true;
  } else if (issM.ok) {
    asc = iss::ascending(issM, t);
    known = true;
  }
  issPrevLat = lat;
  issPrevT = t;
  if (!known) return;                   // serve una seconda misura per capire se sale o scende
  iss::Model nm;
  iss::fit(t, lat, lon, asc, issN, nm);
  const float u = iss::argLat(nm, t);
  if (fabsf(cosf(u)) >= 0.35f) {
    if (!issHaveAnchor) {
      issHaveAnchor = true;
      issAnchorU = u;
      issAnchorT = t;
    } else {
      float ne;
      if (iss::refineN(issAnchorU, issAnchorT, u, t, issN, ne)) {
        issN = 0.5f * (issN + ne);
        nm.n = issN;
      }
      if (t - issAnchorT > 3UL * 3600UL) {
        issAnchorU = u;
        issAnchorT = t;
      }
    }
  }
  issM = nm;
  xSemaphoreTake(mtx, portMAX_DELAY);
  issMsh = nm;
  issFixAt = t;
  xSemaphoreGive(mtx);
}

static bool fetchIss() {
  // 1) wheretheiss.at (HTTPS, nessuna chiave); 2) Open Notify (HTTP) come riserva
  for (int src = 0; src < 2; src++) {
    String body;
    if (src == 0) {
      WiFiClientSecure client;
      client.setInsecure();
      HTTPClient http;
      http.setConnectTimeout(6000);
      http.setTimeout(6000);
      if (!http.begin(client, "https://api.wheretheiss.at/v1/satellites/25544")) continue;
      if (http.GET() != HTTP_CODE_OK) { http.end(); continue; }
      body = http.getString();                      // poche centinaia di byte
      http.end();
    } else {
      WiFiClient client;
      HTTPClient http;
      http.setConnectTimeout(4000);
      http.setTimeout(4000);
      if (!http.begin(client, "http://api.open-notify.org/iss-now.json")) continue;
      if (http.GET() != HTTP_CODE_OK) { http.end(); continue; }
      body = http.getString();
      http.end();
    }
    JsonDocument doc;
    if (!(deserializeJson(doc, body) == DeserializationError::Ok)) continue;
    JsonVariantConst root = doc.as<JsonVariantConst>();
    JsonVariantConst p = (src == 1) ? root["iss_position"] : root;   // Open Notify annida la posizione
    if (p["latitude"].isNull() || p["longitude"].isNull()) continue;
    const float la = p["latitude"].as<float>(), lo = p["longitude"].as<float>();   // numeri o stringhe
    if (la < -90.0f || la > 90.0f || lo < -180.0f || lo > 180.0f) continue;
    uint32_t ts = root["timestamp"] | 0UL;
    if (ts < 1700000000UL) {
      const time_t n = time(nullptr);
      if (n < 1700000000) continue;
      ts = (uint32_t)n;
    }
    issApplyFix(ts, la, lo);
    return true;
  }
  return false;
}

// chiamata dal task dati ad ogni giro: misura ogni minuto (15 s finche' manca il modello) e ricerca dei passaggi
static void issStep() {
  if (!gIssOpen) return;
  if ((int32_t)(millis() - issNextFetch) >= 0) {
    const bool ok = fetchIss();
    issNextFetch = millis() + (ok ? (issM.ok ? 60000UL : 15000UL) : 30000UL);
  }
  const time_t tn = time(nullptr);
  if (!issM.ok || tn < 1700000000) return;
  const uint32_t nowT = (uint32_t)tn;
  const bool idle = issScan.st == iss::Scan::IDLE || issScan.st == iss::Scan::DONE;
  if (idle && (issScan.st == iss::Scan::IDLE || nowT - issScanAt > 1200 || (issNextSh.valid && nowT > issNextSh.rise + issNextSh.dur))) {
    iss::scanStart(issScan, issM, cfg.lat, cfg.lon, nowT, 48UL * 3600UL);
    issScanAt = nowT;
    xSemaphoreTake(mtx, portMAX_DELAY);
    issDoneSh = false;
    xSemaphoreGive(mtx);
  }
  if (issScan.st == iss::Scan::COARSE || issScan.st == iss::Scan::FINE) {
    if (iss::scanStep(issScan, 150)) {
      xSemaphoreTake(mtx, portMAX_DELAY);
      issNextSh = issScan.first;
      issVisSh = issScan.firstVis;
      issDoneSh = true;
      xSemaphoreGive(mtx);
    }
  }
}

// ------------------------------------------------------------ Bibi AI (dati) ---
// L'intelligenza artificiale gira su un servizio esterno (Claude di Anthropic oppure un servizio compatibile OpenAI):
// l'ESP32 manda solo una richiesta HTTPS con il contesto (meteo, aria, cripto) e la memoria della conversazione.
const char* condText(int c);   // definite piu' sotto
int aqiBand(float v);

static const char* const AI_MOODS[15] = {"felice", "amore", "festa", "sorpreso", "triste", "pensieroso", "sonno",
                                         "freddo", "caldo", "pioggia", "neve", "tempesta", "su", "giu", "mascherina"};
static const int AI_HIST = 12;                       // messaggi ricordati (6 scambi)
struct AiMsg {
  bool user = false;
  String raw;                                        // testo come lo ha scritto l'utente o come lo ha dato l'AI
};
static AiMsg aiHist[AI_HIST];
static int aiHistN = 0;
static volatile uint8_t aiState = 0;                 // 0 libero, 1 richiesta in coda, 2 in elaborazione
static volatile uint32_t aiVer = 0;                  // cambia ad ogni risposta o errore
static String aiQ;                                   // domanda in coda
static uint8_t aiQKind = 0;                          // 0 domanda dal web, 1 commento rapido, 2 frase del giorno
static String aiShort, aiLong, aiErr;                // ultima risposta (breve per il display, completa per la chat) ed eventuale errore
static uint8_t aiMood = 0;
static uint32_t aiReplyAt = 0;                       // millis() dell'ultima risposta
static String aiDailyText;                           // frase del giorno
static uint8_t aiDailyMood = 0;
static int32_t aiDailyKey = 0;                       // giorno della frase (anno*1000 + giorno dell'anno)
static uint32_t aiDailyTry = 0;
static bool aiLoaded = false;
static bool fsOk = false;                            // memoria interna (LittleFS) disponibile

static int32_t aiDayKey() {
  struct tm t;
  const time_t n = time(nullptr);
  if (n < 1700000000) return 0;
  localtime_r(&n, &t);
  return (t.tm_year + 1900) * 1000 + t.tm_yday;
}

static void aiSaveHist() {                           // memoria su file (sopravvive al riavvio)
  if (!fsOk) return;
  File f = LittleFS.open("/bibi.json", "w");
  if (!f) return;
  JsonDocument d;
  JsonArray a = d["h"].to<JsonArray>();
  for (int i = 0; i < aiHistN; i++) {
    JsonObject o = a.add<JsonObject>();
    o["u"] = aiHist[i].user ? 1 : 0;
    o["r"] = aiHist[i].raw;
  }
  String out;
  serializeJson(d, out);
  f.write((const uint8_t*)out.c_str(), out.length());
  f.close();
}

static void aiLoadHist() {
  aiLoaded = true;
  Preferences pf;                                    // frase del giorno salvata
  pf.begin("nmtv", true);
  aiDailyKey = pf.getInt("bdk", 0);
  aiDailyText = pf.getString("bdt", "");
  aiDailyMood = pf.getUChar("bdm", 0);
  pf.end();
  if (aiDailyMood > 14) aiDailyMood = 0;
  if (!fsOk || !LittleFS.exists("/bibi.json")) return;
  File f = LittleFS.open("/bibi.json", "r");
  if (!f) return;
  String body;
  while (f.available()) body += (char)f.read();
  f.close();
  JsonDocument d;
  if (deserializeJson(d, body) != DeserializationError::Ok) return;
  aiHistN = 0;
  for (JsonObject o : d["h"].as<JsonArray>()) {
    if (aiHistN >= AI_HIST) break;
    aiHist[aiHistN].user = (o["u"] | 0) != 0;
    aiHist[aiHistN].raw = String(o["r"] | "");
    aiHistN++;
  }
  while (aiHistN > 0 && !aiHist[0].user) {           // la memoria deve iniziare da una domanda
    for (int i = 1; i < aiHistN; i++) aiHist[i - 1] = aiHist[i];
    aiHistN--;
  }
}

static void aiPushHist(bool user, const String& raw) {
  if (aiHistN >= AI_HIST) {                          // scarta lo scambio piu' vecchio (due messaggi)
    for (int i = 2; i < aiHistN; i++) aiHist[i - 2] = aiHist[i];
    aiHistN -= 2;
  }
  aiHist[aiHistN].user = user;
  aiHist[aiHistN].raw = raw;
  aiHistN++;
}

void aiClearHist() {
  xSemaphoreTake(mtx, portMAX_DELAY);
  aiHistN = 0;
  aiShort = "";
  aiLong = "";
  aiErr = "";
  aiVer = aiVer + 1;
  xSemaphoreGive(mtx);
  LittleFS.remove("/bibi.json");
}

// accoda una richiesta; falso se Bibi e' gia' impegnato
bool aiAsk(const String& q, uint8_t kind) {
  if (aiState != 0 || !q.length()) return false;
  xSemaphoreTake(mtx, portMAX_DELAY);
  aiQ = q;
  aiQKind = kind;
  aiErr = "";
  aiState = 1;
  aiVer = aiVer + 1;
  xSemaphoreGive(mtx);
  return true;
}

static bool aiKeyOk() { return cfg.aiProv == 1 || cfg.aiKey.length() > 8; }

// contesto: ora, meteo, aria e cripto (dati veri del dispositivo)
static String aiContext(bool wantCrypto) {
  String c;
  char b[200];
  struct tm t;
  if (getTm(t)) {
    snprintf(b, sizeof b, "Oggi e' %s %d %s %d, sono le %02d:%02d. ", GIORNI[t.tm_wday], t.tm_mday, MESI[t.tm_mon], t.tm_year + 1900, t.tm_hour, t.tm_min);
    c += b;
  }
  c += "Citta: " + (cfg.geo && cfg.city.length() ? cfg.city : cfg.cityq) + ". ";
  if (wantCrypto) {                                  // servono prezzi freschi: li scarica ora
    int got = 0;
    for (int i = 0; i < CR_COUNT && got < 3; i++) {
      if (!((cfg.cMask >> i) & 1u)) continue;
      got++;
      if (!(CD[i].valid && (millis() - CD[i].tryAt) < 600000UL)) fetchCrypto(i);
    }
  }
  xSemaphoreTake(mtx, portMAX_DELAY);
  const Weather w = Wsh;
  const Air a = Ash;
  xSemaphoreGive(mtx);
  if (w.valid) {
    snprintf(b, sizeof b, "Meteo adesso: %.0f gradi, %s, percepita %.0f, umidita %.0f%%, vento %.0f km/h. ", w.t, condText(w.code), w.feels, w.hum, w.wind);
    c += b;
    for (int d = 0; d < 3; d++) {
      snprintf(b, sizeof b, "%s: %s, min %.0f max %.0f. ", d == 0 ? "Oggi" : (d == 1 ? "Domani" : "Dopodomani"), condText(w.dcode[d]), w.tmin[d], w.tmax[d]);
      c += b;
    }
  } else {
    c += "Dati meteo non ancora disponibili. ";
  }
  if (a.valid) {
    snprintf(b, sizeof b, "Qualita dell'aria: indice europeo %.0f (%s), PM2.5 %.0f, PM10 %.0f, UV %.0f. ", a.aqi, BANDTXT[aqiBand(a.aqi)], a.pm25, a.pm10, a.uv);
    c += b;
  } else {
    c += "Dati sull'aria non ancora disponibili. ";
  }
  xSemaphoreTake(mtx, portMAX_DELAY);
  int n = 0;
  String cr;
  for (int i = 0; i < CR_COUNT && n < 4; i++) {
    const CoinData& d = CD[i];
    if (!d.valid || d.n < 2 || d.o[0] <= 0) continue;
    const float last = d.c[d.n - 1], chg = (last - d.o[0]) / d.o[0] * 100.0f;
    snprintf(b, sizeof b, "%s %.*f USDT (%+.1f%%), ", COINS[i].sym, last >= 100 ? 0 : (last >= 1 ? 2 : 4), last, chg);
    cr += b;
    n++;
  }
  xSemaphoreGive(mtx);
  if (n) c += "Criptovalute (variazione sul periodo del grafico): " + cr + ". ";
  return c;
}

static String aiSystem(bool wantCrypto) {
  String s =
      "Sei Bibi, un simpatico barboncino nero che vive dentro un piccolo display da tavolo. Parli in italiano, in prima persona, "
      "con tono affettuoso, vivace e un po' buffo. Rispondi SEMPRE con una sola riga nel formato: [umore] frase breve ## risposta completa. "
      "La frase breve e' per il display: massimo 60 caratteri, senza emoji. La risposta completa e' per la chat: massimo 220 caratteri, senza emoji e senza a capo. "
      "Gli umori possibili sono: felice, amore, festa, sorpreso, triste, pensieroso, sonno, freddo, caldo, pioggia, neve, tempesta, su, giu, mascherina "
      "(scegli quello che rispecchia la risposta: ad esempio pioggia se piove, su se le cripto salgono). "
      "Quando commenti meteo, aria o cripto usa solo i dati reali qui sotto e non inventare numeri; se un dato manca dillo con simpatia. DATI: ";
  return s + aiContext(wantCrypto);
}

// "[umore] breve ## lunga" -> campi
static void aiParse(const String& raw, uint8_t& mood, String& sh, String& lg) {
  mood = 0;
  String t = raw;
  t.trim();
  if (t.length() && t[0] == '[') {
    const int e = t.indexOf(']');
    if (e > 0) {
      String m = t.substring(1, e);
      m.toLowerCase();
      for (int i = 0; i < 15; i++)
        if (m == AI_MOODS[i]) { mood = (uint8_t)i; break; }
      t = t.substring(e + 1);
      t.trim();
    }
  }
  const int sep = t.indexOf("##");
  if (sep >= 0) {
    sh = t.substring(0, sep);
    lg = t.substring(sep + 2);
  } else {
    sh = t;
    lg = t;
  }
  sh.trim();
  lg.trim();
  if (!lg.length()) lg = sh;
  if (!sh.length()) sh = lg;
}

// una richiesta al servizio AI; ritorna il testo grezzo della risposta (vuoto in caso di errore, con aiErr compilato)
static int aiLastCode = 0;                           // ultimo codice HTTP del servizio AI

// una chiamata con al massimo "keep" messaggi di memoria (le risposte vecchie sono inviate in forma compatta)
static String aiCallN(const String& q, bool wantCrypto, int keep) {
  JsonDocument d;
  const String sys = aiSystem(wantCrypto);
  JsonArray msgs;
  if (cfg.aiProv == 0) {
    d["model"] = cfg.aiModel.length() ? cfg.aiModel : String("claude-haiku-5-5");
    d["max_tokens"] = 400;
    d["system"] = sys;
    msgs = d["messages"].to<JsonArray>();
  } else {
    d["model"] = cfg.aiModel.length() ? cfg.aiModel : String("openai");
    d["max_tokens"] = 400;
    d["temperature"] = 0.9;
    msgs = d["messages"].to<JsonArray>();
    JsonObject so = msgs.add<JsonObject>();
    so["role"] = "system";
    so["content"] = sys;
  }
  if (keep > 0) {
    xSemaphoreTake(mtx, portMAX_DELAY);
    int st = aiHistN > keep ? aiHistN - keep : 0;
    if (st < aiHistN && !aiHist[st].user) st++;        // la memoria inviata deve iniziare da una domanda
    for (int i = st; i < aiHistN; i++) {
      JsonObject o = msgs.add<JsonObject>();
      if (aiHist[i].user) {
        o["role"] = "user";
        o["content"] = aiHist[i].raw.substring(0, 120);
      } else {                                         // solo "[umore] frase breve": la parte lunga non serve come memoria
        uint8_t mood;
        String sh, lg;
        aiParse(aiHist[i].raw, mood, sh, lg);
        o["role"] = "assistant";
        o["content"] = String("[") + AI_MOODS[mood] + "] " + sh.substring(0, 100);
      }
    }
    xSemaphoreGive(mtx);
  }
  JsonObject uo = msgs.add<JsonObject>();
  uo["role"] = "user";
  uo["content"] = q;
  String body;
  serializeJson(d, body);

  String url = cfg.aiProv == 0 ? String("https://api.anthropic.com/v1/messages") : cfg.aiUrl;
  WiFiClientSecure client;
  client.setInsecure();
  HTTPClient http;
  http.setConnectTimeout(10000);
  http.setTimeout(30000);
  if (!http.begin(client, url)) {
    aiErr = "Indirizzo del servizio AI non valido";
    return "";
  }
  http.addHeader("Content-Type", "application/json");
  if (cfg.aiProv == 0) {
    http.addHeader("x-api-key", cfg.aiKey);
    http.addHeader("anthropic-version", "2023-06-01");
  } else if (cfg.aiKey.length()) {
    http.addHeader("Authorization", "Bearer " + cfg.aiKey);
  }
  const int code = http.POST(body);
  aiLastCode = code;
  String resp = code > 0 ? http.getString() : String("");
  http.end();
  if (code != 200) {
    aiErr = code > 0 ? "Errore del servizio AI (HTTP " + String(code) + ")" : String("Servizio AI non raggiungibile");
    if (code == 401 || code == 403) aiErr = "Chiave API non valida o mancante";
    if (code == 402 || code == 429) aiErr = "Limite del servizio AI raggiunto (HTTP " + String(code) + "): riprova tra poco";
    return "";
  }
  JsonDocument r;
  if (deserializeJson(r, resp) != DeserializationError::Ok) {
    aiErr = "Risposta AI non leggibile";
    return "";
  }
  String text;
  if (cfg.aiProv == 0) text = String(r["content"][0]["text"] | "");
  else text = String(r["choices"][0]["message"]["content"] | "");
  text.trim();
  if (!text.length()) aiErr = "Risposta AI vuota";
  return text;
}

// con la memoria completa; se il servizio rifiuta la richiesta (402, 413, 429: troppo lunga o limite del servizio gratuito)
// riprova con meno memoria e, in ultimo, senza
static String aiCall(const String& q, bool wantCrypto, bool useHist) {
  static const int KEEP[3] = {6, 2, 0};
  String r;
  for (int i = useHist ? 0 : 2; i < 3; i++) {
    r = aiCallN(q, wantCrypto, KEEP[i]);
    if (r.length()) return r;
    if (aiLastCode != 402 && aiLastCode != 413 && aiLastCode != 429) break;
    delay(i == 0 ? 1500 : 4000);                       // una breve pausa prima di riprovare
  }
  return r;
}

// chiamata dal task dati: elabora la richiesta in coda e la frase del giorno
static void aiStep() {
  if (!aiLoaded) aiLoadHist();
  if (aiState == 0 && cfg.aiDaily && aiKeyOk() && millis() > 45000UL) {   // frase del giorno: la prima volta che si puo', dopo le 6
    struct tm t;
    const int32_t k = aiDayKey();
    if (k && getTm(t) && t.tm_hour >= 6 && aiDailyKey != k && (aiDailyTry == 0 || millis() - aiDailyTry > 600000UL)) {
      aiDailyTry = millis();
      aiAsk("Dimmi la tua frase del giorno per oggi: un pensiero originale, allegro e diverso dai giorni scorsi, magari legato al tempo o alla stagione.", 2);
    }
  }
  if (aiState != 1) return;
  aiState = 2;
  const String q = aiQ;
  const uint8_t kind = aiQKind;
  String ql = q;
  ql.toLowerCase();
  const bool wantCr = ql.indexOf("cripto") >= 0 || ql.indexOf("bitcoin") >= 0 || ql.indexOf("btc") >= 0 || ql.indexOf("ethereum") >= 0 ||
                      ql.indexOf("eth") >= 0 || ql.indexOf("solana") >= 0 || ql.indexOf("mercat") >= 0;
  aiErr = "";
  String raw;
  if (!aiKeyOk()) aiErr = "Manca la chiave API: inseriscila nell'interfaccia web (Bibi AI)";
  else if (WiFi.status() != WL_CONNECTED) aiErr = "WiFi non connesso";
  else raw = aiCall(q, wantCr, kind != 2);
  if (kind == 2 && !raw.length()) aiErr = "";          // la frase del giorno e' un extra: se fallisce non disturba
  xSemaphoreTake(mtx, portMAX_DELAY);
  if (raw.length()) {
    uint8_t mood;
    String sh, lg;
    aiParse(raw, mood, sh, lg);
    if (kind == 2) {
      aiDailyText = sh.length() ? sh : lg;
      aiDailyMood = mood;
      aiDailyKey = aiDayKey();
      Preferences pf;
      pf.begin("nmtv", false);
      pf.putInt("bdk", aiDailyKey);
      pf.putString("bdt", aiDailyText.substring(0, 120));
      pf.putUChar("bdm", mood);
      pf.end();
      if (aiHistN == 0 || !aiShort.length()) { aiShort = sh; aiLong = lg; aiMood = mood; aiReplyAt = millis(); }
    } else {
      aiPushHist(true, q);
      aiPushHist(false, raw);
      aiShort = sh;
      aiLong = lg;
      aiMood = mood;
      aiReplyAt = millis();
    }
  }
  aiState = 0;
  aiVer = aiVer + 1;
  xSemaphoreGive(mtx);
  if (raw.length() && kind != 2 && fsOk) aiSaveHist();
}

// ------------------------------------------------------------- Radar voli (dati) -
// Aerei vicini da adsb.fi (dati ADS-B aperti, nessuna chiave); destinazione da adsbdb (rotta del codice volo).
struct Plane {
  char cs[9] = "";
  char org[5] = "", dst[5] = "", city[20] = "";
  uint8_t rt = 0;                                    // 0 rotta da cercare, 1 trovata, 2 sconosciuta
  float lat = 0, lon = 0, alt = 0, gs = 0, dKm = 0;  // alt in metri, gs in km/h
  int16_t trk = 0;
  uint32_t t = 0;                                    // millis() della misura
};
static const int FL_MAX = 12;
static Plane flSh[FL_MAX];
static int flShN = 0;
static volatile uint32_t flVer = 0;
static volatile uint8_t flStat = 0;                  // 0 in attesa, 1 ok, 2 errore
static uint32_t flNextAt = 0;
volatile bool gFlOpen = false;
static char gFlWant[9] = "";                         // codice volo selezionato sul display (la sua rotta ha la precedenza)

struct RouteCache { char cs[9]; char org[5], dst[5], city[20]; uint8_t rt; };
static RouteCache rcache[24];
static int rcN = 0, rcPos = 0;

static bool flFetch() {
  const float nm = cfg.flKm / 1.852f;
  char u[160];
  bool ok = false;
  JsonDocument doc;
  for (int pass = 0; pass < 2 && !ok; pass++) {
    if (pass == 0) snprintf(u, sizeof u, "https://opendata.adsb.fi/api/v3/lat/%.4f/lon/%.4f/dist/%.0f", cfg.lat, cfg.lon, nm);
    else snprintf(u, sizeof u, "https://api.adsb.lol/v2/point/%.4f/%.4f/%.0f", cfg.lat, cfg.lon, nm);
    WiFiClientSecure client;
    client.setInsecure();
    HTTPClient http;
    http.setConnectTimeout(8000);
    http.setTimeout(12000);
    if (!http.begin(client, u)) continue;
    if (http.GET() != HTTP_CODE_OK) { http.end(); continue; }
    if (http.getSize() > 120000) { http.end(); continue; }   // troppi aerei: non c'e' memoria
    const String body = http.getString();
    http.end();
    JsonDocument filter;
    for (const char* key : {"aircraft", "ac"}) {
      JsonObject f = filter[key][0].to<JsonObject>();
      f["flight"] = true;
      f["hex"] = true;
      f["lat"] = true;
      f["lon"] = true;
      f["alt_baro"] = true;
      f["alt_geom"] = true;
      f["gs"] = true;
      f["track"] = true;
    }
    doc.clear();
    ok = deserializeJson(doc, body, DeserializationOption::Filter(filter)) == DeserializationError::Ok;
  }
  if (!ok) return false;
  JsonArray arr = doc["aircraft"].is<JsonArray>() ? doc["aircraft"].as<JsonArray>() : doc["ac"].as<JsonArray>();
  Plane tmp[FL_MAX];
  int n = 0;
  const float kx = 111.32f * cosf(cfg.lat * 0.0174533f), ky = 110.57f;
  const uint32_t now = millis();
  for (JsonObject a : arr) {
    if (!a["lat"].is<float>() || !a["lon"].is<float>()) continue;
    if (a["alt_baro"].is<const char*>()) continue;               // "ground": a terra
    const float lat = a["lat"], lon = a["lon"];
    const float dx = (lon - cfg.lon) * kx, dy = (lat - cfg.lat) * ky;
    const float dk = sqrtf(dx * dx + dy * dy);
    if (dk > cfg.flKm * 1.05f) continue;
    Plane p;
    const char* fl = a["flight"] | "";
    int j = 0;
    for (int i = 0; fl[i] && j < 8; i++)
      if (fl[i] != ' ') p.cs[j++] = fl[i];
    p.cs[j] = 0;
    if (!j) {                                                    // senza codice volo: usa l'indirizzo ICAO
      const char* hx = a["hex"] | "";
      for (int i = 0; hx[i] && j < 6; i++) p.cs[j++] = (char)toupper((unsigned char)hx[i]);
      p.cs[j] = 0;
      p.rt = 2;
    }
    p.lat = lat;
    p.lon = lon;
    const float altFt = a["alt_baro"].is<float>() ? (float)a["alt_baro"] : (float)(a["alt_geom"] | 0.0f);
    p.alt = altFt * 0.3048f;
    p.gs = (float)(a["gs"] | 0.0f) * 1.852f;
    p.trk = (int16_t)lroundf((float)(a["track"] | 0.0f));
    p.dKm = dk;
    p.t = now;
    // inserimento ordinato per distanza (i piu' vicini)
    int pos = n < FL_MAX ? n : FL_MAX - 1;
    if (n >= FL_MAX && dk >= tmp[FL_MAX - 1].dKm) continue;
    while (pos > 0 && tmp[pos - 1].dKm > dk) {
      tmp[pos] = tmp[pos - 1];
      pos--;
    }
    tmp[pos] = p;
    if (n < FL_MAX) n++;
  }
  xSemaphoreTake(mtx, portMAX_DELAY);
  for (int i = 0; i < n; i++) {                                  // conserva le rotte gia' trovate
    for (int k = 0; k < rcN; k++)
      if (!strcmp(rcache[k].cs, tmp[i].cs)) {
        strcpy(tmp[i].org, rcache[k].org);
        strcpy(tmp[i].dst, rcache[k].dst);
        strcpy(tmp[i].city, rcache[k].city);
        tmp[i].rt = rcache[k].rt;
        break;
      }
    flSh[i] = tmp[i];
  }
  flShN = n;
  flVer = flVer + 1;
  xSemaphoreGive(mtx);
  return true;
}

// cerca la rotta (partenza e destinazione) di un codice volo
static void flRoute() {
  int pick = -1;
  xSemaphoreTake(mtx, portMAX_DELAY);
  for (int pass = 0; pass < 2 && pick < 0; pass++)
    for (int i = 0; i < flShN; i++) {
      if (flSh[i].rt != 0) continue;
      if (pass == 0 && strcmp(flSh[i].cs, gFlWant) != 0) continue;
      pick = i;
      break;
    }
  char cs[9] = "";
  if (pick >= 0) strcpy(cs, flSh[pick].cs);
  xSemaphoreGive(mtx);
  if (pick < 0) return;
  RouteCache rc = {};
  strcpy(rc.cs, cs);
  rc.rt = 2;
  JsonDocument doc;
  if (getJson(String("https://api.adsbdb.com/v0/callsign/") + cs, doc)) {
    JsonObject fr = doc["response"]["flightroute"];
    const char* o = fr["origin"]["iata_code"] | "";
    const char* d = fr["destination"]["iata_code"] | "";
    const char* c = fr["destination"]["municipality"] | "";
    if (d[0]) {
      strncpy(rc.org, o, 4);
      strncpy(rc.dst, d, 4);
      noteCopy(rc.city, sizeof rc.city, c);
      rc.rt = 1;
    }
  }
  xSemaphoreTake(mtx, portMAX_DELAY);
  RouteCache* slot = nullptr;
  for (int k = 0; k < rcN; k++)
    if (!strcmp(rcache[k].cs, cs)) slot = &rcache[k];
  if (!slot) {
    slot = &rcache[rcPos];
    rcPos = (rcPos + 1) % 24;
    if (rcN < 24) rcN++;
  }
  *slot = rc;
  for (int i = 0; i < flShN; i++)
    if (!strcmp(flSh[i].cs, cs)) {
      strcpy(flSh[i].org, rc.org);
      strcpy(flSh[i].dst, rc.dst);
      strcpy(flSh[i].city, rc.city);
      flSh[i].rt = rc.rt;
    }
  flVer = flVer + 1;
  xSemaphoreGive(mtx);
}

static void flStep() {
  if (!gFlOpen) return;
  if (!cfg.geo) return;
  if ((int32_t)(millis() - flNextAt) >= 0) {
    const bool ok = flFetch();
    flStat = ok ? 1 : 2;
    flVer = flVer + 1;
    flNextAt = millis() + (ok ? 15000UL : 45000UL);
    return;
  }
  flRoute();                                         // una ricerca di rotta per giro
}

// ------------------------------------------------ Spazio e Terremoti (dati) ---
// Meteo spaziale: NOAA SWPC (services.swpc.noaa.gov). Terremoti: INGV per l'Italia (USGS come riserva) e USGS per il mondo.
// Nessuna chiave API. Si scarica solo quando la schermata e' aperta.
static uint32_t isoToEpoch(const char* s) {            // "2026-11-28T10:12:00(.5)(Z)" (UTC) -> secondi Unix
  int Y = 0, M = 0, D = 0, h = 0, m = 0, sec = 0;
  if (!s || sscanf(s, "%d-%d-%d%*c%d:%d:%d", &Y, &M, &D, &h, &m, &sec) < 3 || Y < 2000 || M < 1 || M > 12) return 0;
  const int y = Y - (M <= 2 ? 1 : 0);
  const int era = y / 400;
  const int yoe = y - era * 400;
  const int doy = (153 * (M + (M > 2 ? -3 : 9)) + 2) / 5 + D - 1;
  const int doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  const int32_t days = era * 146097 + doe - 719468;
  return (uint32_t)days * 86400UL + h * 3600UL + m * 60UL + sec;
}

static bool jsonGet(const char* url, JsonDocument& doc, int maxBytes, JsonDocument* filter = nullptr) {
  WiFiClientSecure client;
  client.setInsecure();
  HTTPClient http;
  http.setConnectTimeout(8000);
  http.setTimeout(12000);
  http.setUserAgent("SmallTV-Evolution-Pro");
  if (!http.begin(client, url)) return false;
  if (http.GET() != HTTP_CODE_OK) { http.end(); return false; }
  if (http.getSize() > maxBytes) { http.end(); return false; }
  const String body = http.getString();
  http.end();
  if ((int)body.length() > maxBytes) return false;
  DeserializationError e = filter ? deserializeJson(doc, body, DeserializationOption::Filter(*filter)) : deserializeJson(doc, body);
  return e == DeserializationError::Ok;
}

// -------- Spazio
struct SpaceSh {
  bool haveKp = false, haveWind = false, haveFlare = false, haveScale = false;
  float kp = 0, bt = 0, bz = 0;
  int wind = 0;                                         // km/s
  char fcls[8] = "";                                    // classe dell'ultimo brillamento (es. M1.2)
  uint32_t ftime = 0;                                   // quando ha avuto il massimo (UTC)
  int8_t G = 0, S = 0, R = 0, Gf = 0;                   // scale NOAA attuali e G previsto nei prossimi 3 giorni
};
static SpaceSh spSh;
static volatile uint32_t spVer = 0;
static volatile uint8_t spStat = 0;                     // 0 in attesa, 1 ok, 2 errore
static uint32_t spNextAt = 0;
volatile bool gSpOpen = false;

static JsonObjectConst spObj(const JsonDocument& d) {   // oggetto singolo oppure array con un oggetto (formato cambiato nel 2026)
  JsonVariantConst root = d.as<JsonVariantConst>();
  if (root.is<JsonArray>()) return root[0].as<JsonObjectConst>();
  return root.as<JsonObjectConst>();
}

static bool spFetch() {
  SpaceSh n = spSh;
  bool any = false;
  {
    JsonDocument d;
    if (jsonGet("https://services.swpc.noaa.gov/products/noaa-planetary-k-index.json", d, 60000)) {
      JsonArray a = d.as<JsonArray>();
      if (a.size() > 0) {
        JsonVariant e = a[a.size() - 1];
        float k = -1;
        if (e.is<JsonArray>()) k = e[1].as<float>();
        else
          for (const char* key : {"Kp", "kp", "kp_index", "estimated_kp"})
            if (!e[key].isNull()) { k = e[key].as<float>(); break; }
        if (k >= 0 && k <= 9.01f) { n.kp = k; n.haveKp = true; any = true; }
      }
    }
  }
  {
    JsonDocument d;
    if (jsonGet("https://services.swpc.noaa.gov/products/noaa-scales.json", d, 30000)) {
      JsonObjectConst r = d.as<JsonObjectConst>();
      if (!r["0"].isNull()) {
        n.G = (int8_t)r["0"]["G"]["Scale"].as<int>();
        n.S = (int8_t)r["0"]["S"]["Scale"].as<int>();
        n.R = (int8_t)r["0"]["R"]["Scale"].as<int>();
        int gf = 0;
        for (const char* k : {"1", "2", "3"}) {
          const int v = r[k]["G"]["Scale"].as<int>();
          if (v > gf) gf = v;
        }
        n.Gf = (int8_t)gf;
        n.haveScale = true;
        any = true;
      }
    }
  }
  {
    JsonDocument d;
    if (jsonGet("https://services.swpc.noaa.gov/products/summary/solar-wind-speed.json", d, 4000)) {
      JsonObjectConst o = spObj(d);
      for (const char* key : {"WindSpeed", "proton_speed", "speed", "wind_speed"})
        if (!o[key].isNull()) {
          const int v = (int)lroundf(o[key].as<float>());
          if (v > 0 && v < 3000) { n.wind = v; n.haveWind = true; any = true; }
          break;
        }
    }
  }
  {
    JsonDocument d;
    if (jsonGet("https://services.swpc.noaa.gov/products/summary/solar-wind-mag-field.json", d, 4000)) {
      JsonObjectConst o = spObj(d);
      for (const char* key : {"Bt", "bt"})
        if (!o[key].isNull()) { n.bt = o[key].as<float>(); break; }
      for (const char* key : {"Bz", "bz", "Bz_gsm", "bz_gsm"})
        if (!o[key].isNull()) { n.bz = o[key].as<float>(); break; }
    }
  }
  {
    JsonDocument d;
    if (jsonGet("https://services.swpc.noaa.gov/json/goes/primary/xray-flares-latest.json", d, 8000)) {
      JsonArray a = d.as<JsonArray>();
      if (a.size() > 0) {
        const char* c = a[0]["max_class"] | "";
        if (!c[0]) c = a[0]["current_class"] | "";
        if (c[0]) {
          strlcpy(n.fcls, c, sizeof n.fcls);
          n.ftime = isoToEpoch(a[0]["max_time"] | "");
          n.haveFlare = true;
          any = true;
        }
      }
    }
  }
  xSemaphoreTake(mtx, portMAX_DELAY);
  if (any) spSh = n;
  xSemaphoreGive(mtx);
  return any;
}

static void spStep() {
  if (!gSpOpen) return;
  if ((int32_t)(millis() - spNextAt) < 0) return;
  const bool ok = spFetch();
  spStat = ok ? 1 : 2;
  spVer = spVer + 1;
  spNextAt = millis() + (ok ? 300000UL : 60000UL);
}

// -------- Terremoti
struct Quake {
  uint32_t t = 0;                                       // UTC
  float lat = 0, lon = 0, depth = 0, mag = 0, dist = -1;
  int16_t brg = 0;                                      // direzione dalla citta' (gradi)
  char pl[30] = "";
  uint8_t it = 0;                                       // 1 = Italia
};
static const int EQ_MAX = 24;
static Quake eqSh[EQ_MAX];
static int eqShN = 0;
static volatile uint32_t eqVer = 0;
static volatile uint8_t eqStat = 0;
static uint32_t eqNextAt = 0;
volatile bool gEqOpen = false;
static Quake eqAlertEv;
static volatile uint32_t eqAlertVer = 0;
static uint32_t eqSeen[48];
static int eqSeenN = 0;
static bool eqFirst = true;

static void eqSetPlace(Quake& q, const char* s) {       // niente lettere accentate sul display
  int o = 0;
  for (int i = 0; s[i] && o < (int)sizeof(q.pl) - 1; i++) {
    const uint8_t c = (uint8_t)s[i];
    if (c < 0x80) { q.pl[o++] = (char)c; continue; }
    if (c == 0xC3 && s[i + 1]) {
      const uint8_t d = (uint8_t)s[++i];
      char r = '?';
      if (d >= 0xA0 && d <= 0xA5) r = 'a';
      else if (d >= 0xA8 && d <= 0xAB) r = 'e';
      else if (d >= 0xAC && d <= 0xAF) r = 'i';
      else if (d >= 0xB2 && d <= 0xB6) r = 'o';
      else if (d >= 0xB9 && d <= 0xBC) r = 'u';
      else if (d >= 0x80 && d <= 0x85) r = 'A';
      else if (d >= 0x88 && d <= 0x8B) r = 'E';
      else if (d >= 0x8C && d <= 0x8F) r = 'I';
      else if (d >= 0x92 && d <= 0x96) r = 'O';
      else if (d >= 0x99 && d <= 0x9C) r = 'U';
      q.pl[o++] = r;
    } else {
      while (((uint8_t)s[i + 1] & 0xC0) == 0x80) i++;     // salta il resto del carattere
      q.pl[o++] = '?';
    }
  }
  q.pl[o] = 0;
}

static void eqGeo(Quake& q) {
  if (!cfg.geo) { q.dist = -1; q.brg = 0; return; }
  const float r = 0.0174533f;
  const float p1 = cfg.lat * r, p2 = q.lat * r, dl = (q.lon - cfg.lon) * r;
  const float sa = sinf((p2 - p1) / 2), sb = sinf(dl / 2);
  float a = sa * sa + cosf(p1) * cosf(p2) * sb * sb;
  if (a > 1) a = 1;
  q.dist = 12742.0f * asinf(sqrtf(a));
  const float y = sinf(dl) * cosf(p2), x = cosf(p1) * sinf(p2) - sinf(p1) * cosf(p2) * cosf(dl);
  float b = atan2f(y, x) / r;
  if (b < 0) b += 360;
  q.brg = (int16_t)b;
}

static bool eqSig(const Quake& q) {                     // terremoto "significativo"
  if (q.mag >= 6.0f) return true;
  if (q.it && q.mag >= 4.0f) return true;
  return q.dist >= 0 && q.dist <= 200 && q.mag >= 3.5f;
}

static int eqUsgs(const char* url, Quake* out, int maxN, uint8_t itFlag) {
  JsonDocument filter;
  JsonObject f = filter["features"][0].to<JsonObject>();
  f["properties"]["mag"] = true;
  f["properties"]["place"] = true;
  f["properties"]["time"] = true;
  f["properties"]["type"] = true;
  f["geometry"]["coordinates"] = true;
  JsonDocument d;
  if (!jsonGet(url, d, 90000, &filter)) return -1;
  int n = 0;
  for (JsonObject ft : d["features"].as<JsonArray>()) {
    if (n >= maxN) break;
    JsonObject p = ft["properties"];
    if (p["mag"].isNull()) continue;
    const char* ty = p["type"] | "earthquake";
    if (strcmp(ty, "earthquake") != 0) continue;
    JsonArray c = ft["geometry"]["coordinates"];
    if (c.size() < 2) continue;
    Quake& q = out[n];
    q = Quake();
    q.mag = p["mag"].as<float>();
    q.t = (uint32_t)(p["time"].as<double>() / 1000.0);
    q.lon = c[0].as<float>();
    q.lat = c[1].as<float>();
    q.depth = c.size() > 2 ? c[2].as<float>() : 0;
    q.it = itFlag;
    eqSetPlace(q, p["place"] | "");
    n++;
  }
  return n;
}

static int eqIngv(Quake* out, int maxN) {
  const time_t now = time(nullptr);
  if (now < 1700000000) return -1;
  const time_t st = now - 7 * 86400L;
  struct tm tv;
  gmtime_r(&st, &tv);
  char u[230];
  snprintf(u, sizeof u,
           "https://webservices.ingv.it/fdsnws/event/1/query?starttime=%04d-%02d-%02dT%02d:%02d:%02d&minmag=%.1f&orderby=time&limit=%d&format=text",
           tv.tm_year + 1900, tv.tm_mon + 1, tv.tm_mday, tv.tm_hour, tv.tm_min, tv.tm_sec, cfg.eqMin / 10.0f, maxN);
  WiFiClientSecure client;
  client.setInsecure();
  HTTPClient http;
  http.setConnectTimeout(8000);
  http.setTimeout(12000);
  http.setUserAgent("SmallTV-Evolution-Pro");
  if (!http.begin(client, u)) return -1;
  if (http.GET() != HTTP_CODE_OK) { http.end(); return -1; }
  const String body = http.getString();
  http.end();
  if (body.length() > 60000) return -1;
  int cT = 1, cLa = 2, cLo = 3, cD = 4, cM = 10, cP = 12, cY = 13;
  int n = 0;
  unsigned pos = 0;
  while (pos < body.length() && n < maxN) {
    int e = body.indexOf('\n', pos);
    if (e < 0) e = body.length();
    const String line = body.substring(pos, e);
    pos = e + 1;
    if (!line.length()) continue;
    String f[16];
    int nf = 0;
    unsigned s = 0;
    for (unsigned i = 0; i <= line.length() && nf < 16; i++)
      if (i == line.length() || line[i] == '|') { f[nf++] = line.substring(s, i); s = i + 1; }
    if (line[0] == '#') {                              // intestazione: trova le colonne per nome
      for (int i = 0; i < nf; i++) {
        String h = f[i];
        h.replace("#", "");
        if (h == "Time") cT = i;
        else if (h == "Latitude") cLa = i;
        else if (h == "Longitude") cLo = i;
        else if (h == "Depth/Km") cD = i;
        else if (h == "Magnitude") cM = i;
        else if (h == "EventLocationName") cP = i;
        else if (h == "EventType") cY = i;
      }
      continue;
    }
    const int need = std::max(std::max(cT, cLa), std::max(std::max(cLo, cD), std::max(cM, cP))) + 1;
    if (nf < need) continue;
    if (cY < nf && f[cY].length() && f[cY].indexOf("earthquake") < 0) continue;
    Quake& q = out[n];
    q = Quake();
    q.t = isoToEpoch(f[cT].c_str());
    q.lat = f[cLa].toFloat();
    q.lon = f[cLo].toFloat();
    q.depth = f[cD].toFloat();
    q.mag = f[cM].toFloat();
    q.it = 1;
    if (!q.t) continue;
    eqSetPlace(q, f[cP].c_str());
    n++;
  }
  return n;
}

static bool eqFetchAll() {
  static Quake itl[16], wdl[16], tmp[36];
  int ni = eqIngv(itl, 14);
  if (ni < 0) {
    char u[220];
    snprintf(u, sizeof u,
             "https://earthquake.usgs.gov/fdsnws/event/1/query?format=geojson&minmagnitude=%.1f&orderby=time&limit=14&minlatitude=35.5&maxlatitude=47.5&minlongitude=6&maxlongitude=19",
             cfg.eqMin / 10.0f > 2.5f ? cfg.eqMin / 10.0f : 2.5f);
    ni = eqUsgs(u, itl, 14, 1);
  }
  int nw = eqUsgs("https://earthquake.usgs.gov/fdsnws/event/1/query?format=geojson&minmagnitude=4.5&orderby=time&limit=14", wdl, 14, 0);
  if (ni < 0 && nw < 0) return false;
  int n = 0;
  for (int i = 0; i < ni; i++) tmp[n++] = itl[i];
  for (int i = 0; i < nw; i++) {
    bool dup = false;
    for (int k = 0; k < ni && !dup; k++)
      if (fabsf((float)wdl[i].t - (float)itl[k].t) <= 180 && fabsf(wdl[i].lat - itl[k].lat) < 1.5f && fabsf(wdl[i].lon - itl[k].lon) < 1.5f) dup = true;
    if (dup) continue;
    wdl[i].it = (wdl[i].lat > 35.5f && wdl[i].lat < 47.5f && wdl[i].lon > 6 && wdl[i].lon < 19) ? 1 : 0;
    tmp[n++] = wdl[i];
  }
  for (int i = 1; i < n; i++) {                         // dal piu' recente
    Quake k = tmp[i];
    int j = i - 1;
    while (j >= 0 && tmp[j].t < k.t) { tmp[j + 1] = tmp[j]; j--; }
    tmp[j + 1] = k;
  }
  if (n > EQ_MAX) n = EQ_MAX;
  for (int i = 0; i < n; i++) eqGeo(tmp[i]);
  const time_t now = time(nullptr);
  int best = -1;
  for (int i = 0; i < n; i++) {                         // eventi nuovi e significativi -> avviso visivo
    bool seen = false;
    for (int k = 0; k < eqSeenN && k < 48; k++)
      if (eqSeen[k] == tmp[i].t) { seen = true; break; }
    if (seen) continue;
    eqSeen[eqSeenN % 48] = tmp[i].t;
    eqSeenN++;
    const long age = (now > 1700000000) ? (long)now - (long)tmp[i].t : 999999L;
    if (eqSig(tmp[i]) && age <= (eqFirst ? 2700L : 21600L) && (best < 0 || tmp[i].mag > tmp[best].mag)) best = i;
  }
  eqFirst = false;
  xSemaphoreTake(mtx, portMAX_DELAY);
  for (int i = 0; i < n; i++) eqSh[i] = tmp[i];
  eqShN = n;
  if (best >= 0) {
    eqAlertEv = tmp[best];
    eqAlertVer = eqAlertVer + 1;
  }
  xSemaphoreGive(mtx);
  return true;
}

static void eqStep() {
  if (!gEqOpen) return;
  if (!cfg.geo) return;
  if ((int32_t)(millis() - eqNextAt) < 0) return;
  const bool ok = eqFetchAll();
  eqStat = ok ? 1 : 2;
  eqVer = eqVer + 1;
  eqNextAt = millis() + (ok ? 120000UL : 45000UL);
}

// -------- Casa (Home Assistant, API REST)
enum { HK_NONE, HK_TEMP, HK_POWER, HK_ENERGY, HK_LIGHT, HK_MOTION };
struct HaVal { bool have = false, unav = false, on = false; float v = 0; };
static HaVal haSh[HA_N];                                // valori condivisi (protetti da mtx)
static volatile uint32_t haVer = 0;
static volatile uint8_t haStat = 0;                     // 0 in attesa, 1 ok, 2 errore
static volatile int haCode = 0;                         // ultimo codice HTTP in caso di errore
static uint32_t haNextAt = 0;
static bool haWasOpen = false;
static volatile int8_t haTogReq = -1;                   // riga (luce) da accendere/spegnere
volatile bool gHaOpen = false;

struct HaLay {                                          // cosa si vede sul display (max 1+1+4+4+4)
  int8_t pw = -1, en = -1, t[4], l[4], m[4];
  uint8_t nt = 0, nl = 0, nm = 0;
  bool used[HA_N];
};
static void haLayout(HaLay& L, const HaRow* r) {
  for (int i = 0; i < 4; i++) L.t[i] = L.l[i] = L.m[i] = -1;
  for (int i = 0; i < HA_N; i++) L.used[i] = false;
  for (int i = 0; i < HA_N; i++) {
    if (!r[i].kind || !r[i].ent[0]) continue;
    const int k = r[i].kind;
    if (k == HK_POWER && L.pw < 0) L.pw = (int8_t)i;
    else if (k == HK_ENERGY && L.en < 0) L.en = (int8_t)i;
    else if (k == HK_TEMP && L.nt < 4) L.t[L.nt++] = (int8_t)i;
    else if (k == HK_LIGHT && L.nl < 4) L.l[L.nl++] = (int8_t)i;
    else if (k == HK_MOTION && L.nm < 4) L.m[L.nm++] = (int8_t)i;
    else continue;
    L.used[i] = true;
  }
}

// richiesta all'API REST: GET (body = nullptr) o POST; la risposta (se 200) va in *out
static int haCall(const String& base, const String& tok, const String& path, const char* body, String* out) {
  const bool tls = base.startsWith("https://");
  WiFiClientSecure* sc = nullptr;
  WiFiClient* pc = nullptr;
  if (tls) {
    sc = new WiFiClientSecure;
    sc->setInsecure();
  } else {
    pc = new WiFiClient;
  }
  int code = -1;
  {
    HTTPClient http;
    http.setConnectTimeout(4000);
    http.setTimeout(6000);
    http.setReuse(false);
    const String url = base + path;
    const bool okb = tls ? http.begin(*sc, url) : http.begin(*pc, url);
    if (okb) {
      http.addHeader("Authorization", "Bearer " + tok);
      if (body) {
        http.addHeader("Content-Type", "application/json");
        code = http.POST((uint8_t*)body, strlen(body));
      } else {
        code = http.GET();
      }
      if (code == 200 && out && http.getSize() <= 12000) *out = http.getString();
      http.end();
    }
  }
  delete sc;
  delete pc;
  return code;
}

static bool haFetch() {
  String base, tok;
  HaRow rows[HA_N];
  xSemaphoreTake(mtx, portMAX_DELAY);
  base = cfg.haUrl;
  tok = cfg.haTok;
  memcpy(rows, cfg.ha, sizeof rows);
  xSemaphoreGive(mtx);
  if (!base.length() || !tok.length()) { haCode = 0; return false; }

  const int tg = haTogReq;                              // prima l'eventuale comando di accensione/spegnimento
  haTogReq = -1;
  if (tg >= 0 && tg < HA_N && rows[tg].ent[0]) {
    char body[96];
    snprintf(body, sizeof body, "{\"entity_id\":\"%s\"}", rows[tg].ent);
    String dom = String(rows[tg].ent);
    const int p = dom.indexOf('.');
    dom = p > 0 ? dom.substring(0, p) : String("light");
    haCall(base, tok, "/api/services/" + dom + "/toggle", body, nullptr);
  }

  HaLay L;
  haLayout(L, rows);
  HaVal nv[HA_N];
  int okN = 0, lastCode = 0;
  for (int i = 0; i < HA_N; i++) {
    if (!L.used[i]) continue;
    String body;
    const int c = haCall(base, tok, "/api/states/" + String(rows[i].ent), nullptr, &body);
    lastCode = c;
    if (c == 401 || c == 403) break;                    // token sbagliato: inutile continuare
    HaVal& v = nv[i];
    v.have = true;
    if (c != 200) { v.unav = true; continue; }          // entita' non trovata o rete: la riga resta "non disponibile"
    JsonDocument f, d;
    f["state"] = true;
    f["attributes"]["unit_of_measurement"] = true;
    if (deserializeJson(d, body, DeserializationOption::Filter(f)) != DeserializationError::Ok) { v.unav = true; continue; }
    const char* st = d["state"] | "";
    const char* un = d["attributes"]["unit_of_measurement"] | "";
    okN++;
    if (!st[0] || !strcmp(st, "unavailable") || !strcmp(st, "unknown")) { v.unav = true; continue; }
    const int k = rows[i].kind;
    if (k == HK_LIGHT || k == HK_MOTION) {
      v.on = !strcmp(st, "on");
    } else {
      float x = (float)atof(st);
      if (k == HK_POWER && !strcmp(un, "kW")) x *= 1000.0f;
      else if (k == HK_ENERGY && !strcmp(un, "Wh")) x /= 1000.0f;
      else if (k == HK_ENERGY && !strcmp(un, "MWh")) x *= 1000.0f;
      else if (k == HK_TEMP && strchr(un, 'F')) x = (x - 32.0f) / 1.8f;
      v.v = x;
    }
  }
  if (okN == 0) { haCode = lastCode; return false; }
  xSemaphoreTake(mtx, portMAX_DELAY);
  for (int i = 0; i < HA_N; i++) haSh[i] = nv[i];
  xSemaphoreGive(mtx);
  return true;
}

static void haStep() {
  if (!gHaOpen) { haWasOpen = false; return; }
  if (!haWasOpen) { haWasOpen = true; haNextAt = millis(); }
  if (haTogReq < 0 && (int32_t)(millis() - haNextAt) < 0) return;
  const bool ok = haFetch();
  haStat = ok ? 1 : 2;
  haVer = haVer + 1;
  haNextAt = millis() + (ok ? (uint32_t)cfg.haSec * 1000UL : 15000UL);
}

void dataTask(void*) {
  uint32_t nextW = 0, nextA = 0, lastTry = millis();
  for (;;) {
    if (gPortal) {
      vTaskDelay(1000 / portTICK_PERIOD_MS);
      continue;
    }
    if (WiFi.status() != WL_CONNECTED) {
      setStatus(ST_WIFI);
      if (millis() - lastTry > 60000UL) {
        lastTry = millis();
        WiFi.disconnect();
        WiFi.begin(cfg.ssid.c_str(), cfg.pass.c_str());
      }
      vTaskDelay(1000 / portTICK_PERIOD_MS);
      continue;
    }
    lastTry = millis();

    if (!cfg.geo) {
      setStatus(ST_GEO);
      int r = geocode();
      if (r == 0) {
        setStatus(ST_FETCH);
        nextW = 0;
        nextA = 0;
      } else {
        setStatus(r == 2 ? ST_ERR_GEO : ST_ERR_NET);
        vTaskDelay(30000 / portTICK_PERIOD_MS);
        continue;
      }
    }

    bool failed = false;
    if ((int32_t)(millis() - nextW) >= 0) {
      bool ok = fetchWeather();
      nextW = millis() + (ok ? WEATHER_MS : 60000UL);
      if (!ok) failed = true;
    }
    if ((int32_t)(millis() - nextA) >= 0) {
      bool ok = fetchAir();
      nextA = millis() + (ok ? AIR_MS : 60000UL);
      if (!ok) failed = true;
    }
    setStatus(failed ? ST_ERR_NET : ST_OK);
    const int ci = pickCrypto();       // criptovalute: solo quando la schermata Cripto e' aperta
    if (ci >= 0) fetchCrypto(ci);
    issStep();                         // Radar ISS: solo quando la schermata e' aperta
    flStep();                          // Radar voli: idem
    spStep();                          // Spazio: idem
    eqStep();                          // Terremoti: idem
    haStep();                          // Casa (Home Assistant): idem
    aiStep();                          // Bibi AI: richieste in coda e frase del giorno
    vTaskDelay(1000 / portTICK_PERIOD_MS);
  }
}

// ------------------------------------------------------ Testo sul display ---
static int degW(int font) { return font == 4 ? 10 : 7; }

int strW(const String& s, int font) {
  int w = 0;
  for (size_t i = 0; i < s.length(); i++) {
    char c = s[i];
    if (c == '~') w += degW(font);
    else w += tft.textWidth(String(c), font);
  }
  return w;
}

// Disegna testo (font 2 o 4). Il carattere '~' diventa il simbolo del grado.
// align: 0 = sinistra, 1 = centro, 2 = destra. Ritorna la larghezza disegnata.
int drawStr(const String& s, int x, int y, uint8_t font, uint8_t align, uint16_t fg, uint16_t bg) {
  tft.setTextColor(fg, bg);
  int w = strW(s, font);
  if (align == 1) x -= w / 2;
  else if (align == 2) x -= w;
  int fh = tft.fontHeight(font);
  for (size_t i = 0; i < s.length(); i++) {
    char c = s[i];
    if (c == '~') {
      int r = (font == 4) ? 3 : 2;
      tft.fillRect(x, y, degW(font), fh, bg);
      tft.drawCircle(x + r + 2, y + (font == 4 ? 6 : 4), r, fg);
      if (font == 4) tft.drawCircle(x + r + 2, y + 6, r - 1, fg);
      x += degW(font);
    } else {
      x += tft.drawChar((uint16_t)c, x, y, font);
    }
  }
  return w;
}

// ------------------------------------------------------------ Icone ---------
enum { IC_CLEAR, IC_PARTLY, IC_CLOUD, IC_FOG, IC_DRIZZLE, IC_RAIN, IC_SNOW, IC_STORM };

static inline int S(float v, float k) { return (int)lroundf(v * k); }

void iconSun(int cx, int cy, float k) {
  for (int i = 0; i < 8; i++) {
    float a = i * 0.785398f;
    float ca = cosf(a), sa = sinf(a);
    int x0 = cx + (int)lroundf(ca * S(17, k)), y0 = cy + (int)lroundf(sa * S(17, k));
    int x1 = cx + (int)lroundf(ca * S(25, k)), y1 = cy + (int)lroundf(sa * S(25, k));
    tft.drawLine(x0, y0, x1, y1, C_SUN);
    tft.drawLine(x0 + 1, y0, x1 + 1, y1, C_SUN);
    tft.drawLine(x0, y0 + 1, x1, y1 + 1, C_SUN);
  }
  tft.fillCircle(cx, cy, S(12, k), C_SUN);
}

void iconMoon(int cx, int cy, float k, uint16_t bg) {
  tft.fillCircle(cx, cy, S(16, k), C_MOON);
  tft.fillCircle(cx + S(8, k), cy - S(5, k), S(14, k), bg);
}

void cloudShape(int cx, int cy, float k, uint16_t col) {
  tft.fillCircle(cx - S(14, k), cy + S(4, k), S(10, k), col);
  tft.fillCircle(cx, cy - S(5, k), S(14, k), col);
  tft.fillCircle(cx + S(15, k), cy + S(3, k), S(11, k), col);
  tft.fillRect(cx - S(14, k), cy + S(4, k), S(29, k), S(10, k), col);
}

void drops(int cx, int cy, float k, int len) {
  for (int i = 0; i < 3; i++) {
    int x = cx - S(12, k) + i * S(12, k);
    int y = cy + S(10, k) + (i % 2) * S(4, k);
    tft.drawLine(x, y, x - S(3, k), y + S(len, k), C_RAIN);
    tft.drawLine(x + 1, y, x - S(3, k) + 1, y + S(len, k), C_RAIN);
  }
}

void drawIcon(int cx, int cy, int type, bool day, float k, uint16_t bg) {
  switch (type) {
    case IC_CLEAR:
      if (day) iconSun(cx, cy, k * 1.05f);
      else iconMoon(cx, cy, k * 1.1f, bg);
      break;
    case IC_PARTLY:
      if (day) iconSun(cx - S(10, k), cy - S(10, k), k * 0.75f);
      else iconMoon(cx - S(10, k), cy - S(10, k), k * 0.8f, bg);
      cloudShape(cx + S(6, k), cy + S(8, k), k * 0.85f, C_CLOUD);
      break;
    case IC_CLOUD:
      cloudShape(cx, cy, k * 1.05f, C_CLOUD);
      break;
    case IC_FOG:
      cloudShape(cx, cy - S(10, k), k * 0.9f, C_CLOUDD);
      for (int i = 0; i < 3; i++) {
        int w = S(44, k) - (i % 2) * S(10, k);
        tft.fillRoundRect(cx - w / 2, cy + S(8, k) + i * S(7, k), w, S(3, k) + 1, 1, C_CLOUD);
      }
      break;
    case IC_DRIZZLE:
      cloudShape(cx, cy - S(8, k), k * 0.9f, C_CLOUD);
      drops(cx, cy - S(2, k), k * 0.9f, 5);
      break;
    case IC_RAIN:
      cloudShape(cx, cy - S(8, k), k * 0.9f, C_CLOUDD);
      drops(cx, cy - S(2, k), k * 0.9f, 10);
      break;
    case IC_SNOW:
      cloudShape(cx, cy - S(8, k), k * 0.9f, C_CLOUD);
      for (int i = 0; i < 3; i++) {
        int x = cx - S(12, k) + i * S(12, k);
        int y = cy + S(14, k) + (i % 2) * S(6, k);
        tft.fillCircle(x, y, S(2.6f, k) + 1, C_SNOW);
      }
      break;
    case IC_STORM:
      cloudShape(cx, cy - S(10, k), k * 0.9f, C_CLOUDD);
      tft.fillTriangle(cx + S(5, k), cy + S(2, k), cx - S(6, k), cy + S(16, k), cx + S(1, k), cy + S(16, k), C_BOLT);
      tft.fillTriangle(cx + S(1, k), cy + S(12, k), cx - S(3, k), cy + S(28, k), cx + S(9, k), cy + S(10, k), C_BOLT);
      break;
  }
}

void iconWind(int cx, int cy, float k, uint16_t c1, uint16_t c2, uint16_t bg) {
  // riga alta con ricciolo
  tft.fillRoundRect(cx - S(46, k), cy - S(14, k), S(64, k), S(6, k), S(3, k), c1);
  tft.fillCircle(cx + S(18, k), cy - S(23, k), S(11, k), c1);
  tft.fillCircle(cx + S(18, k), cy - S(23, k), S(6, k), bg);
  tft.fillRect(cx + S(6, k), cy - S(23, k), S(12, k), S(8, k), bg);
  // riga centrale con ricciolo
  tft.fillRoundRect(cx - S(58, k), cy + S(4, k), S(98, k), S(6, k), S(3, k), c2);
  tft.fillCircle(cx + S(40, k), cy - S(6, k), S(10, k), c2);
  tft.fillCircle(cx + S(40, k), cy - S(6, k), S(5, k), bg);
  tft.fillRect(cx + S(29, k), cy - S(6, k), S(11, k), S(8, k), bg);
  // riga bassa con ricciolo verso il basso
  tft.fillRoundRect(cx - S(38, k), cy + S(22, k), S(60, k), S(6, k), S(3, k), c1);
  tft.fillCircle(cx + S(22, k), cy + S(33, k), S(10, k), c1);
  tft.fillCircle(cx + S(22, k), cy + S(33, k), S(5, k), bg);
}

int iconFor(int c) {
  if (c == 0 || c == 1) return IC_CLEAR;
  if (c == 2) return IC_PARTLY;
  if (c == 3) return IC_CLOUD;
  if (c == 45 || c == 48) return IC_FOG;
  if (c >= 51 && c <= 57) return IC_DRIZZLE;
  if ((c >= 61 && c <= 67) || (c >= 80 && c <= 82)) return IC_RAIN;
  if ((c >= 71 && c <= 77) || c == 85 || c == 86) return IC_SNOW;
  if (c >= 95) return IC_STORM;
  return IC_CLOUD;
}

const char* condText(int c) {
  switch (c) {
    case 0: return "Sereno";
    case 1: return "Quasi sereno";
    case 2: return "Poco nuvoloso";
    case 3: return "Coperto";
    case 45: case 48: return "Nebbia";
    case 51: case 53: case 55: return "Pioviggine";
    case 56: case 57: return "Pioviggine gelata";
    case 61: return "Pioggia debole";
    case 63: return "Pioggia";
    case 65: return "Pioggia forte";
    case 66: case 67: return "Pioggia gelata";
    case 71: return "Neve debole";
    case 73: return "Neve";
    case 75: return "Neve forte";
    case 77: return "Granelli di neve";
    case 80: return "Rovesci";
    case 81: case 82: return "Rovesci forti";
    case 85: case 86: return "Rovesci di neve";
    case 95: return "Temporale";
    case 96: case 99: return "Temp. grandine";
    default: return "Variabile";
  }
}

// ------------------------------------------------------------ Gesti ---------
enum Gesture { G_NONE, G_SINGLE, G_DOUBLE, G_LONG, G_VLONG };

static const uint32_t LONG_MS    = 800;
static const uint32_t VLONG_MS   = 8000;
static const uint32_t DOUBLE_MS  = 350;
static const uint32_t MIN_TAP_MS = 30;

bool inSplash = true;      // durante la schermata iniziale i gesti sono ignorati

float touchBase = 60;
uint16_t thrOn = 50, thrOff = 55;
uint16_t touchRaw = 0;
bool tState = false;
uint32_t stuckSince = 0;
uint32_t warmUntil = 0;    // fino a questo istante il touch si calibra e i gesti sono ignorati
uint8_t belowCnt = 0;

// Soglie relative alla base a riposo: il tocco abbassa il valore di almeno il 10 %
// (minimo 4 unita'), il rilascio avviene a meta' di quella distanza (isteresi).
static void setThr() {
  float drop = touchBase * 0.10f;
  if (drop < 4) drop = 4;
  thrOn = (uint16_t)(touchBase - drop);
  thrOff = (uint16_t)(touchBase - drop * 0.5f);
}

uint16_t readTouch() {          // mediana di 5 letture (il WiFi disturba il sensore)
  uint16_t v[5];
  for (int i = 0; i < 5; i++) v[i] = touchRead(PIN_TOUCH);
  for (int i = 1; i < 5; i++) {
    uint16_t k = v[i];
    int j = i - 1;
    while (j >= 0 && v[j] > k) { v[j + 1] = v[j]; j--; }
    v[j + 1] = k;
  }
  return v[2];
}

void calibrateTouch() {
  touchRead(PIN_TOUCH);          // la prima lettura puo' essere sporca
  delay(30);
  uint32_t sum = 0;
  for (int i = 0; i < 16; i++) {
    sum += readTouch();
    delay(8);
  }
  touchBase = sum / 16.0f;
  setThr();
  Serial.printf("Touch: base=%.0f soglia on=%u off=%u\n", touchBase, thrOn, thrOff);
}

volatile uint32_t lastTouchAct = 0;      // ultimo istante in cui il pulsante e' stato toccato (per il salvaschermo)

bool touchPressed() {
  uint16_t v = readTouch();
  touchRaw = v;
  uint32_t now = millis();

  // Fase di assestamento (schermata iniziale e WiFi in avvio): la base segue il valore, nessun gesto.
  if (inSplash || (int32_t)(now - warmUntil) < 0) {
    touchBase += ((float)v - touchBase) / 8.0f;
    setThr();
    tState = false;
    belowCnt = 0;
    return false;
  }

  if (!tState) {
    if (v < thrOn) {
      if (++belowCnt >= 2) { tState = true; belowCnt = 0; lastTouchAct = now; }   // 2 letture di fila
    } else {
      belowCnt = 0;
    }
  } else if (v > thrOff) {
    tState = false;
    belowCnt = 0;
  }

  if (!tState) {
    stuckSince = 0;
    if (v >= thrOff) {                       // segue lentamente la deriva a riposo
      touchBase += ((float)v - touchBase) / 256.0f;
      setThr();
    }
  } else {
    if (!stuckSince) stuckSince = now;
    else if (now - stuckSince > 12000) {     // "premuto" da troppo: ricalibra
      touchBase = v;
      setThr();
      tState = false;
      stuckSince = 0;
    }
  }
  return tState;
}

Gesture readGesture() {
  static bool down = false, longF = false, vlongF = false;
  static uint32_t downAt = 0, lastRel = 0;
  static uint8_t taps = 0;
  uint32_t now = millis();
  bool p = touchPressed();

  if (p && !down) {
    down = true;
    downAt = now;
    longF = false;
    vlongF = false;
  } else if (p && down) {
    if (!longF && now - downAt >= LONG_MS) {
      longF = true;
      taps = 0;
      return G_LONG;
    }
    if (longF && !vlongF && now - downAt >= VLONG_MS) {
      vlongF = true;
      return G_VLONG;
    }
  } else if (!p && down) {
    down = false;
    if (!longF && now - downAt >= MIN_TAP_MS) {
      taps++;
      lastRel = now;
      if (taps >= 2) {
        taps = 0;
        return G_DOUBLE;
      }
    }
  }
  if (!down && taps == 1 && now - lastRel >= DOUBLE_MS) {
    taps = 0;
    return G_SINGLE;
  }
  return G_NONE;
}

// ------------------------------------------------------ Stato schermate -----
enum { M_METEO, M_ARIA, M_LUNA, M_ISS, M_SPAZIO, M_FLIGHT, M_QUAKE, M_CRIPTO, M_BIBI, M_BAI, M_CASA, M_FOTO, M_QUAD, M_FRAT, M_POMO, M_TIMER, M_COUNT, M_CITA, M_NUM, M_POST, M_AQUA, M_SIS };
static const int NMENU = 22;         // Meteo, Aria, Fasi Lunari, Radar ISS, Spazio, Radar Voli, Terremoti, Cripto, Bibigotchi, Bibi AI, Casa, Foto, Quadranti, Frattali, Pomodoro, Timer, Countdown, Citazione, Numeri, Post-it, Acquario, Sistema
int menuIdx = 0;
int funcIdx = 0;
bool inFunc = false;
bool needFull = true;

int funcCount(int m) { return m == M_METEO ? 4 : (m == M_ARIA ? 2 : (m == M_QUAD ? 6 : (m == M_POMO ? 2 : 1))); }

String cityName() { return (cfg.geo && cfg.city.length()) ? cfg.city : cfg.cityq; }

const char* menuName(int m) {
  static const char* const N[NMENU] = {"Meteo", "Aria", "Fasi Lunari", "Radar ISS", "Spazio", "Radar Voli", "Terremoti", "Cripto", "Bibigotchi", "Bibi AI", "Casa", "Foto", "Quadranti", "Frattali", "Pomodoro", "Timer", "Countdown", "Citazione", "Numeri", "Post-it", "Acquario", "Sistema"};
  return (m >= 0 && m < NMENU) ? N[m] : "";
}

const char* funcName(int m, int f) {
  if (m == 0) return f == 0 ? "Principale" : (f == 1 ? "Prossimi 3 giorni" : (f == 2 ? "Grafico temperatura" : "Radar pioggia e allerte"));
  if (m == 1) return f == 0 ? "Qualità dell'aria" : "Salute";
  if (m == M_TIMER) return "Timer a scalare";
  if (m == M_FLIGHT) return "Aerei vicino a te";
  if (m == M_SPAZIO) return "Meteo spaziale";
  if (m == M_QUAKE) return "Sismi in tempo reale";
  if (m == M_BAI) return "Assistente AI";
  if (m == M_CASA) return "Home Assistant";
  if (m == M_FRAT) return "Frattali animati";
  if (m == M_COUNT) return "Conto alla rovescia";
  if (m == M_CITA) return "Citazione del giorno";
  if (m == M_NUM) return "Numeri fortunati";
  if (m == M_POST) return "Una nota veloce";
  if (m == M_AQUA) return "Pesci e bolle";
  if (m == M_LUNA) return "Fase della luna";
  if (m == M_ISS) return "Posizione e passaggi";
  if (m == M_CRIPTO) return "Candele in tempo reale";
  if (m == M_BIBI) return "Il compagno Bibi";
  if (m == M_FOTO) return "Galleria foto";
  if (m == M_POMO) return f == 0 ? "Timer Pomodoro" : "Livelli e XP";
  if (m == M_QUAD) return f == 0 ? "Orologio semplice" : (f == 1 ? "Orologio analogico" : (f == 2 ? "Orologio flip" : (f == 3 ? "Orologio Matrix" : (f == 4 ? "Orologio Glass" : "Orologi nel mondo"))));
  return "Matrix";
}

// scelta "schermata all'avvio" (interfaccia web): 0 = menu, 1..N = una funzione, in ordine
int selTotal() {
  int n = 0;
  for (int m = 0; m < NMENU; m++) n += funcCount(m);
  return n;
}
bool selToMF(int sel, int& mi, int& fi) {
  if (sel < 1) return false;
  int k = sel - 1;
  for (int m = 0; m < NMENU; m++) {
    if (k < funcCount(m)) { mi = m; fi = k; return true; }
    k -= funcCount(m);
  }
  return false;
}

String stateText() {
  String r;
  if (inSplash) r = "Avvio in corso...";
  else if (!inFunc) r = String("Menu: ") + menuName(menuIdx);
  else r = String(menuName(menuIdx)) + " - " + funcName(menuIdx, funcIdx);
  if (nightActive()) r += " (modalità notturna)";
  return r;
}

// ------------------------------------------------------------- MENU ---------
void iconSystem(int cx, int cy);   // definita con la schermata Sistema
void iconClock(int cx, int cy);    // definita con i Quadranti
void iconTimer(int cx, int cy);
void iconFlight(int cx, int cy);
void iconSpace(int cx, int cy);
void iconQuake(int cx, int cy);
void iconAquarium(int cx, int cy);
void iconHome(int cx, int cy);
void iconBibiAi(int cx, int cy);
void iconFract(int cx, int cy);
void iconCount(int cx, int cy);
void iconQuote(int cx, int cy);
void iconLucky(int cx, int cy);
void iconNote(int cx, int cy);
void iconMoon(int cx, int cy);     // definita con la schermata Fasi Lunari
void iconIss(int cx, int cy);      // definita con la schermata Radar ISS
void iconCrypto(int cx, int cy);   // definita con la schermata Cripto
void iconPhoto(int cx, int cy);    // definita con la schermata Foto
void iconBibi(int cx, int cy);     // definita con la schermata Bibigotchi
void iconPomodoro(int cx, int cy); // definita con la schermata Pomodoro

void menuFull() {
  tft.fillScreen(C_BG);
  const char* title = menuName(menuIdx);

  // titolo con linea neon (piu' piccolo, cosi' il cerchio sta tutto sopra il contatore)
  const int CY = 138;                       // centro del cerchio e della grafica
  tft.setTextSize(1);
  tft.setTextColor(C_TEXT, C_BG);
  tft.setTextDatum(TC_DATUM);
  tft.drawString(title, 120, 9, 4);
  tft.setTextDatum(TL_DATUM);
  tft.fillRoundRect(70, 44, 100, 3, 1, C_ACC2);
  tft.fillRoundRect(95, 50, 50, 2, 1, C_ACC);

  // anelli decorativi dietro la grafica
  tft.drawCircle(120, CY, 68, c565(mixRGB(th->bg, th->a1, 110)));
  tft.drawCircle(120, CY, 70, c565(mixRGB(th->bg, th->a2, 80)));

  if (menuIdx == M_METEO) drawIcon(120, CY, IC_PARTLY, true, 1.6f, C_BG);
  else if (menuIdx == M_ARIA) iconWind(120, CY - 4, 1.15f, C_AIR, RGB565(150, 235, 255), C_BG);
  else if (menuIdx == M_LUNA) iconMoon(120, CY);
  else if (menuIdx == M_ISS) iconIss(120, CY);
  else if (menuIdx == M_SPAZIO) iconSpace(120, CY);
  else if (menuIdx == M_FLIGHT) iconFlight(120, CY);
  else if (menuIdx == M_QUAKE) iconQuake(120, CY);
  else if (menuIdx == M_BAI) iconBibiAi(120, CY);
  else if (menuIdx == M_CASA) iconHome(120, CY);
  else if (menuIdx == M_CRIPTO) iconCrypto(120, CY);
  else if (menuIdx == M_BIBI) iconBibi(120, CY);
  else if (menuIdx == M_FOTO) iconPhoto(120, CY);
  else if (menuIdx == M_QUAD) iconClock(120, CY);
  else if (menuIdx == M_TIMER) iconTimer(120, CY);
  else if (menuIdx == M_FRAT) iconFract(120, CY);
  else if (menuIdx == M_COUNT) iconCount(120, CY);
  else if (menuIdx == M_CITA) iconQuote(120, CY);
  else if (menuIdx == M_NUM) iconLucky(120, CY);
  else if (menuIdx == M_POST) iconNote(120, CY);
  else if (menuIdx == M_AQUA) iconAquarium(120, CY);
  else if (menuIdx == M_POMO) iconPomodoro(120, CY);
  else iconSystem(120, CY);

  // contatore della schermata: <n/N>
  char nb[8];
  snprintf(nb, sizeof nb, "%d", menuIdx + 1);
  char tb[8];
  snprintf(tb, sizeof tb, "/%d", NMENU);
  const int w1 = strW("<", 4), w2 = strW(nb, 4), w3 = strW(tb, 4), w4 = strW(">", 4);
  int cx0 = 120 - (w1 + w2 + w3 + w4) / 2;
  drawStr("<", cx0, 213, 4, 0, C_DIM, C_BG);
  cx0 += w1;
  drawStr(nb, cx0, 213, 4, 0, C_ACC, C_BG);
  cx0 += w2;
  drawStr(tb, cx0, 213, 4, 0, C_TEXT, C_BG);
  cx0 += w3;
  drawStr(">", cx0, 213, 4, 0, C_DIM, C_BG);
}

// -------------------------------------------------------- Schermata iniziale -
uint32_t splashStart = 0;
String splashIp = "";
bool splashIpDrawn = false;

// logo JPEG nella flash (PROGMEM), decodificato a pezzi direttamente sul display
struct PgmJpg { const uint8_t* d; size_t n, pos; int ox, oy; };
static int pgmJpgRead(void* c, uint8_t* b, int len) {
  PgmJpg* j = (PgmJpg*)c;
  size_t r = j->n - j->pos;
  if ((size_t)len < r) r = (size_t)len;
  memcpy_P(b, j->d + j->pos, r);
  j->pos += r;
  return (int)r;
}
static void pgmJpgOut(void* c, int x, int y, int w, int h, uint16_t* px) {
  PgmJpg* j = (PgmJpg*)c;
  tft.pushImage(x + j->ox, y + j->oy, w, h, px);
}
static void drawPgmJpg(const uint8_t* d, size_t n, int x0, int y0) {
  PgmJpg src = {d, n, 0, x0, y0};
  JpegDecoder* dec = new (std::nothrow) JpegDecoder(pgmJpgRead, &src);
  if (!dec) return;
  tft.setSwapBytes(true);
  if (dec->begin() == JpegDecoder::OK) dec->decode(pgmJpgOut, &src, false);
  delete dec;
}

void splashStatic() {
  tft.fillScreen(C_BG);
  drawPgmJpg(LOGO_BOOT_JPG, LOGO_BOOT_JPG_LEN, 0, 34);
  tft.setTextDatum(TC_DATUM);
  tft.setTextColor(C_DIM, C_BG);
  tft.drawString("V." FW_VERSION, 120, 92, 2);
  tft.setTextDatum(TL_DATUM);
  tft.fillRoundRect(40, 116, 160, 3, 1, C_ACC);
  tft.fillRoundRect(70, 122, 100, 2, 1, C_ACC2);
  drawStr("Non toccare il pulsante", 120, 192, 2, 1, C_DIM, C_BG);
  tft.fillRoundRect(20, 216, 200, 6, 3, C_TRACK);
  splashIpDrawn = false;
}

void splashTick() {
  static uint32_t lastDraw = 0;
  uint32_t now = millis();
  if (now - lastDraw < 100) return;
  lastDraw = now;
  uint32_t el = now - splashStart;

  bool con = (WiFi.status() == WL_CONNECTED);
  String ip = con ? WiFi.localIP().toString() : String("");
  if (!splashIpDrawn || ip != splashIp) {
    splashIp = ip;
    splashIpDrawn = true;
    tft.fillRect(0, 134, 240, 54, C_BG);
    if (con) {
      drawStr("Indirizzo IP", 120, 136, 2, 1, C_DIM, C_BG);
      drawStr(ip, 120, 156, 4, 1, C_TEXT, C_BG);
    } else {
      drawStr("Connessione WiFi...", 120, 150, 2, 1, C_DIM, C_BG);
    }
  }

  uint32_t e = el > 6000 ? 6000 : el;
  int w = (int)(e * 200UL / 6000UL);
  if (w > 0) tft.fillRoundRect(20, 216, w < 6 ? 6 : w, 6, 3, C_ACC);

  if (el >= 6000 && (con || el >= 12000)) {
    inSplash = false;
    warmUntil = now + 1500;      // ancora un attimo di assestamento dopo la connessione
    needFull = true;
    int sm, sf;
    if (selToMF(cfg.startSel, sm, sf)) {   // avvio diretto in una funzione scelta dal web
      menuIdx = sm;
      funcIdx = sf;
      inFunc = true;
    }
  }
}

// ------------------------------------------------------------ METEO 1 -------
static int lastSec = -1;
static uint32_t rotIdx = 0xFFFFFFFF;

void drawDate(const struct tm* t) {
  tft.fillRect(0, 4, 240, 18, C_BG);
  if (!t) {
    drawStr("Sincronizzo l'ora...", 120, 4, 2, 1, C_DIM, C_BG);
    return;
  }
  char b[48];
  snprintf(b, sizeof b, "%s %d %s %d", GIORNI[t->tm_wday], t->tm_mday, MESI[t->tm_mon], t->tm_year + 1900);
  drawStr(b, 120, 4, 2, 1, C_ACC2, C_BG);
}

void drawClock(const struct tm* t) {
  String s;
  bool pm = false;
  uint16_t col = C_TEXT;
  if (!t) {
    s = "00:00";
    col = C_TRACK;
  } else {
    int h = t->tm_hour;
    char b[16];
    if (cfg.fmt12) {
      pm = h >= 12;
      h %= 12;
      if (h == 0) h = 12;
      snprintf(b, sizeof b, "%d:%02d", h, t->tm_min);
    } else {
      snprintf(b, sizeof b, "%02d:%02d", h, t->tm_min);
    }
    s = b;
  }
  tft.setTextDatum(TC_DATUM);
  tft.setTextColor(col, C_BG);
  tft.setTextPadding(176);
  tft.drawString(s, 120, 24, 7);
  tft.setTextPadding(0);
  tft.setTextDatum(TL_DATUM);

  int w = tft.textWidth(s, 7);
  if (t && (t->tm_sec & 1)) {                        // i due punti lampeggiano ogni secondo
    const int ci = s.indexOf(':');
    if (ci > 0) {
      const int cxl = 120 - w / 2 + tft.textWidth(s.substring(0, ci), 7);
      tft.fillRect(cxl, 24, tft.textWidth(":", 7), 50, C_BG);
    }
  }
  int xr = 120 + w / 2 + 3;
  if (xr < 240) tft.fillRect(xr, 46, 240 - xr, 30, C_BG);
  if (t && cfg.fmt12) drawStr(pm ? "PM" : "AM", xr + 2, 50, 4, 0, C_ACC, C_BG);
}

void drawSecBar(const struct tm* t) {
  int w = 0;
  if (t) w = (t->tm_sec + 1) * 220 / 60;
  if (w > 0) tft.fillRect(10, 78, w, 6, C_ACC);
  if (w < 220) tft.fillRect(10 + w, 78, 220 - w, 6, C_TRACK);
}

// tre riquadri centrati (Min, Max, Umidita') con caratteri grandi
void statCards(int y, const char* l0, const String& v0, uint16_t c0,
               const char* l1, const String& v1, uint16_t c1,
               const char* l2, const String& v2, uint16_t c2, int h) {
  const int cx[3] = {44, 120, 196};
  const char* lab[3] = {l0, l1, l2};
  const String* val[3] = {&v0, &v1, &v2};
  const uint16_t cc[3] = {c0, c1, c2};
  const uint16_t edge = c565(mixRGB(th->card, th->a1, 110));
  for (int i = 0; i < 3; i++) {
    int x = cx[i] - 36;
    tft.fillRoundRect(x, y, 72, h, 10, C_CARD);
    tft.drawRoundRect(x, y, 72, h, 10, edge);
    drawStr(lab[i], cx[i], y + 3, 2, 1, C_DIM, C_CARD);
    drawStr(*val[i], cx[i], y + (h - 26) / 2 + 8, 4, 1, cc[i], C_CARD);
  }
}

// freccia di tendenza della temperatura: su = in aumento, giu = in calo, doppia freccia sinistra/destra = stabile
void drawTrend(int cx, int cy, int trend) {
  if (trend > 0) {
    tft.fillTriangle(cx, cy - 17, cx - 12, cy - 1, cx + 12, cy - 1, C_MAX);
    tft.fillRect(cx - 4, cy - 2, 9, 19, C_MAX);
  } else if (trend < 0) {
    tft.fillTriangle(cx, cy + 17, cx - 12, cy + 1, cx + 12, cy + 1, C_MIN);
    tft.fillRect(cx - 4, cy - 17, 9, 19, C_MIN);
  } else {
    tft.fillTriangle(cx - 16, cy, cx - 6, cy - 10, cx - 6, cy + 10, C_ACC);   // doppia freccia: stabile
    tft.fillTriangle(cx + 16, cy, cx + 6, cy - 10, cx + 6, cy + 10, C_ACC);
    tft.fillRect(cx - 7, cy - 3, 15, 7, C_ACC);
  }
}

void drawWeatherBlock() {
  tft.fillRect(0, 90, 240, 102, C_BG);
  if (!W.valid) {
    drawIcon(46, 116, IC_CLOUD, true, 0.95f, C_BG);
    drawStr("--", 100, 106, 4, 0, C_DIM, C_BG);
    statCards(145, "MIN", "--", C_DIM, "MAX", "--", C_DIM, "UMID.", "--", C_DIM, 46);
    return;
  }
  drawIcon(46, 116, iconFor(W.code), W.day, 0.95f, C_BG);

  int tv = (int)lroundf(W.t);
  bool neg = tv < 0;
  String ts = String(abs(tv));
  int tw = tft.textWidth(ts, 6);
  int total = tw + (neg ? 20 : 0);
  int x0 = 94;
  if (x0 + total + 34 + 30 > 238) x0 = 238 - 34 - 30 - total;   // lascia posto alla freccia di tendenza
  int y0 = 92;
  tft.setTextColor(C_TEXT, C_BG);
  tft.setTextDatum(TL_DATUM);
  if (neg) tft.fillRect(x0, y0 + 34, 14, 7, C_TEXT);
  tft.drawString(ts, x0 + (neg ? 20 : 0), y0, 6);
  int xe = x0 + total + 4;
  tft.drawCircle(xe + 5, y0 + 8, 4, C_TEXT);
  tft.drawCircle(xe + 5, y0 + 8, 3, C_TEXT);
  drawStr("C", xe + 14, y0 + 2, 4, 0, C_TEXT, C_BG);
  drawTrend(xe + 14 + 17 + (238 - (xe + 14 + 17)) / 2, y0 + 24, W.trend);

  statCards(145, "MIN", String((int)lroundf(W.tmin[0])) + "~", C_MIN,
            "MAX", String((int)lroundf(W.tmax[0])) + "~", C_MAX,
            "UMID.", String((int)lroundf(W.hum)) + "%", C_ACC, 46);
}

void drawCondLine() {
  tft.fillRoundRect(8, 194, 224, 30, 8, C_CARD);
  String s;
  uint16_t col = C_TEXT;
  if (!W.valid) {
    s = statusText();
    if (!s.length()) s = "In attesa dei dati";
    col = C_DIM;
  } else {
    switch (rotIdx % 6) {
      case 0: s = condText(W.code); col = C_TEXT; break;
      case 1: s = "Percepita " + String((int)lroundf(W.feels)) + "~"; col = C_MAX; break;
      case 2: s = "Vento " + String((int)lroundf(W.wind)) + " km/h"; col = C_ACC; break;
      case 3: s = "Atm " + String((int)lroundf(W.press)) + " hPa"; col = C_CLOUD; break;
      case 4: s = "Alba " + fmtHM(W.srH, W.srM); col = C_SUN; break;
      default: s = "Tramonto " + fmtHM(W.ssH, W.ssM); col = RGB565(255, 140, 100); break;
    }
  }
  uint8_t f = 4;
  if (strW(s, 4) > 212) f = 2;
  drawStr(s, 120, f == 4 ? 196 : 201, f, 1, col, C_CARD);
}

void drawFooter() {
  tft.fillRect(0, 224, 240, 16, C_BG);
  drawStr(cityName(), 8, 224, 2, 0, C_DIM, C_BG);
  if (gStatus != ST_OK || !W.valid) {
    String s = statusText();
    if (s.length()) drawStr(s, 232, 224, 2, 2, (gStatus == ST_ERR_GEO || gStatus == ST_ERR_NET) ? C_ERR : C_DIM, C_BG);
  } else if (W.upd) {
    struct tm u;
    localtime_r(&W.upd, &u);
    drawStr("agg. " + fmtHM(u.tm_hour, u.tm_min), 232, 224, 2, 2, C_DIM, C_BG);
  }
}

void meteoFull() {
  tft.fillScreen(C_BG);
  struct tm t;
  bool ok = getTm(t);
  const struct tm* tp = ok ? &t : nullptr;
  lastSec = ok ? t.tm_sec : -1;
  rotIdx = (millis() / 4000) % 6;
  drawDate(tp);
  drawClock(tp);
  drawSecBar(tp);
  drawWeatherBlock();
  drawCondLine();
  drawFooter();
}

void meteoTick(bool dataChanged) {
  struct tm t;
  bool ok = getTm(t);
  if (ok && t.tm_sec != lastSec) {
    static int lastDay = -1;
    if (lastSec == -1 || t.tm_mday != lastDay) {   // primo orario valido o cambio giorno
      drawDate(&t);
      lastDay = t.tm_mday;
    }
    lastSec = t.tm_sec;
    drawClock(&t);
    drawSecBar(&t);
  }
  uint32_t r = (millis() / 4000) % 6;
  if (r != rotIdx) {
    rotIdx = r;
    drawCondLine();
  }
  if (dataChanged) {
    drawWeatherBlock();
    drawCondLine();
    drawFooter();
  }
}

// ------------------------------------------------------------ METEO 2 -------
void previsioniFull() {
  tft.fillScreen(C_BG);
  drawStr("Prossimi 3 giorni", 120, 3, 2, 1, C_ACC2, C_BG);
  if (!W.valid) {
    String s = statusText();
    if (!s.length()) s = "In attesa dei dati";
    drawStr(s, 120, 110, 4, 1, C_DIM, C_BG);
    return;
  }
  for (int i = 1; i <= 3; i++) {
    int y = 22 + (i - 1) * 72;
    tft.fillRoundRect(6, y, 228, 66, 10, C_CARD);
    drawIcon(38, y + 33, iconFor(W.dcode[i]), true, 0.62f, C_CARD);

    String label;
    if (i == 1) {
      label = "Domani";
    } else {
      int yy = W.dday[i].substring(0, 4).toInt();
      int mm = W.dday[i].substring(5, 7).toInt();
      int dd = W.dday[i].substring(8, 10).toInt();
      if (mm >= 1 && mm <= 12) label = String(GIORNI[dowOf(yy, mm, dd)]) + " " + String(dd);
      else label = "--";
    }
    drawStr(label, 72, y + 6, 4, 0, C_TEXT, C_CARD);
    drawStr(condText(W.dcode[i]), 72, y + 40, 2, 0, C_DIM, C_CARD);
    drawStr(String((int)lroundf(W.tmax[i])) + "~", 228, y + 6, 4, 2, C_MAX, C_CARD);
    drawStr(String((int)lroundf(W.tmin[i])) + "~", 228, y + 36, 4, 2, C_MIN, C_CARD);
  }
}

// ------------------------------------------------------------ METEO 3 -------
// Grafico della temperatura nelle prossime 24 ore
void graficoFull() {
  tft.fillScreen(C_BG);
  drawStr("Temperatura - 24 ore", 120, 3, 2, 1, C_ACC2, C_BG);
  if (!W.valid || !W.hvalid) {
    String s = statusText();
    if (!s.length()) s = "In attesa dei dati";
    drawStr(s, 120, 110, 4, 1, C_DIM, C_BG);
    return;
  }

  float mn = W.hh[0], mx = W.hh[0];
  int imn = 0, imx = 0;
  for (int i = 1; i < 24; i++) {
    if (W.hh[i] < mn) { mn = W.hh[i]; imn = i; }
    if (W.hh[i] > mx) { mx = W.hh[i]; imx = i; }
  }
  float lo = floorf(mn) - 1.0f, hi = ceilf(mx) + 1.0f;
  if (hi - lo < 4.0f) {
    float m = (hi + lo) / 2.0f;
    lo = m - 2.0f;
    hi = m + 2.0f;
  }

  const int X0 = 18, X1 = 222, Y0 = 42, Y1 = 140;
  const int NX = X1 - X0 + 1;
  static int16_t ys[205];

  tft.fillRoundRect(6, 22, 228, 148, 12, C_CARD);
  tft.drawRoundRect(6, 22, 228, 148, 12, c565(mixRGB(th->card, th->a1, 110)));

  // area sotto la curva
  const uint16_t areaCol = c565(mixRGB(th->card, th->a1, 70));
  for (int x = X0; x <= X1; x++) {
    float f = (float)(x - X0) / (float)(X1 - X0) * 23.0f;
    int i = (int)f;
    if (i > 22) i = 22;
    float fr = f - (float)i;
    float v = W.hh[i] + (W.hh[i + 1] - W.hh[i]) * fr;
    int y = Y1 - (int)lroundf((v - lo) / (hi - lo) * (float)(Y1 - Y0));
    ys[x - X0] = (int16_t)y;
    tft.drawFastVLine(x, y, Y1 - y + 1, areaCol);
  }

  // griglia tratteggiata
  const uint16_t gridCol = c565(mixRGB(th->card, th->dim, 120));
  for (int g = 0; g <= 3; g++) {
    int y = Y0 + (Y1 - Y0) * g / 3;
    for (int x = X0; x <= X1; x += 8) tft.drawFastHLine(x, y, 3, gridCol);
  }

  // curva (spessore 2)
  for (int x = 1; x < NX; x++) {
    tft.drawLine(X0 + x - 1, ys[x - 1], X0 + x, ys[x], C_ACC);
    tft.drawLine(X0 + x - 1, ys[x - 1] + 1, X0 + x, ys[x] + 1, C_ACC);
  }

  // ora attuale
  tft.fillCircle(X0, ys[0], 5, C_ACC2);
  tft.drawCircle(X0, ys[0], 5, C_TEXT);

  // minimo e massimo con il valore
  int xmx = X0 + (X1 - X0) * imx / 23, xmn = X0 + (X1 - X0) * imn / 23;
  int ymx = ys[xmx - X0], ymn = ys[xmn - X0];
  tft.fillCircle(xmx, ymx, 3, C_MAX);
  tft.fillCircle(xmn, ymn, 3, C_MIN);
  int lx = xmx < 30 ? 30 : (xmx > 210 ? 210 : xmx);
  drawStr(String((int)lroundf(mx)) + "~", lx, ymx - 20, 2, 1, C_MAX, C_CARD);
  lx = xmn < 30 ? 30 : (xmn > 210 ? 210 : xmn);
  drawStr(String((int)lroundf(mn)) + "~", lx, ymn - 20, 2, 1, C_MIN, C_CARD);

  // etichette delle ore
  const int idx[4] = {0, 6, 12, 18};
  for (int k = 0; k < 4; k++) {
    int x = X0 + (X1 - X0) * idx[k] / 23;
    int xl = x < 30 ? 30 : x;
    drawStr(hourLabel((W.hstart + idx[k]) % 24), xl, 148, 2, 1, C_DIM, C_CARD);
  }

  statCards(176, "ADESSO", String((int)lroundf(W.t)) + "~", C_TEXT,
            "MIN", String((int)lroundf(mn)) + "~", C_MIN,
            "MAX", String((int)lroundf(mx)) + "~", C_MAX, 56);
}

// ------------------------------------------------------------- ARIA ---------
void ringSeg(int cx, int cy, int r0, int r1, float a0, float a1, uint16_t col) {
  const float step = 3.0f, D = 0.0174533f;
  for (float a = a0; a > a1 + 0.01f; a -= step) {
    float b = a - step;
    if (b < a1) b = a1;
    float ca = cosf(a * D), sa = sinf(a * D), cb = cosf(b * D), sb = sinf(b * D);
    int x0 = cx + (int)lroundf(r0 * ca), y0 = cy - (int)lroundf(r0 * sa);
    int x1 = cx + (int)lroundf(r1 * ca), y1 = cy - (int)lroundf(r1 * sa);
    int x2 = cx + (int)lroundf(r1 * cb), y2 = cy - (int)lroundf(r1 * sb);
    int x3 = cx + (int)lroundf(r0 * cb), y3 = cy - (int)lroundf(r0 * sb);
    tft.fillTriangle(x0, y0, x1, y1, x2, y2, col);
    tft.fillTriangle(x0, y0, x2, y2, x3, y3, col);
  }
}

int aqiBand(float v) {
  if (v < 20) return 0;
  if (v < 40) return 1;
  if (v < 60) return 2;
  if (v < 80) return 3;
  if (v < 100) return 4;
  return 5;
}

void pmRow(int y, const char* label, float v, float scale, const float* thr) {
  int band = 0;
  while (band < 5 && v >= thr[band]) band++;
  drawStr(label, 10, y, 2, 0, C_TEXT, C_BG);
  char b[24];
  snprintf(b, sizeof b, "%.1f ug/m3", v);
  drawStr(b, 230, y, 2, 2, BANDCOL[band], C_BG);
  tft.fillRoundRect(10, y + 19, 220, 7, 3, C_TRACK);
  float f = v / scale;
  if (f > 1) f = 1;
  if (f < 0) f = 0;
  int w = (int)lroundf(220 * f);
  if (w < 6 && v > 0) w = 6;
  if (w > 0) tft.fillRoundRect(10, y + 19, w, 7, 3, BANDCOL[band]);
}

void airFull() {
  tft.fillScreen(C_BG);
  drawStr("EAQI", 8, 2, 2, 0, C_DIM, C_BG);
  const int cx = 120, cy = 116;
  for (int i = 0; i < 6; i++) ringSeg(cx, cy, 64, 96, 179.0f - 30 * i, 151.0f - 30 * i, BANDCOL[i]);

  if (!A.valid) {
    String s = statusText();
    if (!s.length()) s = "In attesa dei dati";
    drawStr(s, 120, 84, 4, 1, C_DIM, C_BG);
  } else {
    float v = A.aqi;
    if (v < 0) v = 0;
    if (v > 120) v = 120;
    float ang = (180.0f - 180.0f * v / 120.0f) * 0.0174533f;
    float ca = cosf(ang), sa = sinf(ang);
    int tx = cx + (int)lroundf(100 * ca), ty = cy - (int)lroundf(100 * sa);
    float bx = cx + 114 * ca, by = cy - 114 * sa;
    tft.fillTriangle(tx, ty,
                     (int)lroundf(bx + 7 * sa), (int)lroundf(by + 7 * ca),
                     (int)lroundf(bx - 7 * sa), (int)lroundf(by - 7 * ca), C_TEXT);

    int band = aqiBand(A.aqi);
    int val = (int)lroundf(A.aqi);
    tft.setTextDatum(TC_DATUM);
    tft.setTextColor(C_TEXT, C_BG);
    tft.drawString(String(val), 120, val >= 100 ? 76 : 66, 7);
    tft.setTextDatum(TL_DATUM);
    drawStr(BANDTXT[band], 120, 126, 4, 1, BANDCOL[band], C_BG);

    static const float thPm25[5] = {10, 20, 25, 50, 75};
    static const float thPm10[5] = {20, 40, 50, 100, 150};
    pmRow(160, "PM2.5", A.pm25, 100, thPm25);
    pmRow(192, "PM10", A.pm10, 200, thPm10);
  }

  tft.fillRect(0, 224, 240, 16, C_BG);
  drawStr(cityName(), 8, 224, 2, 0, C_DIM, C_BG);
  if (gStatus != ST_OK || !A.valid) {
    String s = statusText();
    if (s.length()) drawStr(s, 232, 224, 2, 2, (gStatus == ST_ERR_GEO || gStatus == ST_ERR_NET) ? C_ERR : C_DIM, C_BG);
  } else if (A.upd) {
    struct tm u;
    localtime_r(&A.upd, &u);
    drawStr("agg. " + fmtHM(u.tm_hour, u.tm_min), 232, 224, 2, 2, C_DIM, C_BG);
  }
}

// ------------------------------------------------------------ ARIA 2 --------
// Salute: indice UV e pollini (graminacee, olivo, betulla), come in SmallTV Evolution
static const uint32_t UV_COL[5] = {0x3DDC84, 0xF2D338, 0xFF8A3D, 0xE5384F, 0xA24BD6};
static const char* const UV_NAME[5] = {"Basso", "Moderato", "Alto", "Molto alto", "Estremo"};
static const char* const UV_TIP[5] = {"Nessun rischio", "Metti la crema", "Crema e ombra", "Evita il sole", "Resta all'ombra"};
static const uint32_t PO_COL[5] = {0x6B7399, 0x3DDC84, 0xF2D338, 0xFF8A3D, 0xE5384F};
static const char* const PO_NAME[5] = {"Assenti", "Bassi", "Moderati", "Alti", "Molto alti"};

// livello UV: 0 basso (0-2), 1 moderato (3-5), 2 alto (6-7), 3 molto alto (8-10), 4 estremo (11+)
uint8_t uvLevel(float uv) { return uv < 3.0f ? 0 : uv < 6.0f ? 1 : uv < 8.0f ? 2 : uv < 11.0f ? 3 : 4; }

// livello pollini (granuli/m3): 0 assenti, 1 bassi, 2 moderati, 3 alti, 4 molto alti.
// Soglie indicative (tipo: 0 graminacee, 1 olivo, 2 betulla).
uint8_t pollenLevel(float v, uint8_t kind) {
  static const float T[3][3] = {{19, 50, 150}, {19, 50, 150}, {10, 70, 300}};  // fine "bassi", "moderati", "alti"
  if (v < 1.0f) return 0;
  const float* t = T[kind > 2 ? 2 : kind];
  return v < t[0] ? 1 : v < t[1] ? 2 : v < t[2] ? 3 : 4;
}

void healthFull() {
  const int oy = -8;
  const uint16_t cbg = C_CARD;
  tft.fillScreen(C_BG);
  drawStr("Salute", 120, 3, 2, 1, C_ACC2, C_BG);
  if (!A.valid) {
    String s = statusText();
    if (!s.length()) s = "In attesa dei dati";
    drawStr(s, 120, 110, 4, 1, C_DIM, C_BG);
    return;
  }
  tft.fillRoundRect(6, 25, 228, 209, 14, cbg);
  tft.drawRoundRect(6, 25, 228, 209, 14, c565(mixRGB(th->card, th->a1, 100)));
  const uint32_t inner = mixRGB(th->card, th->bg, 110);

  // --- indice UV: numero grande a sinistra, livello e consiglio a destra, scala a 5 fasce con indicatore
  const uint8_t ul = uvLevel(A.uv);
  const uint32_t uc = UV_COL[ul];
  char b[24];
  tft.setTextDatum(TL_DATUM);
  tft.setTextColor(C_DIM, cbg);
  tft.drawString("INDICE UV", 16, 40 + oy, 2);
  if (A.uvMax > 0.05f) {   // massimo previsto oggi (di notte l'indice attuale e' 0)
    char m[20];
    snprintf(m, sizeof(m), "max oggi %.1f", A.uvMax);
    tft.setTextDatum(TR_DATUM);
    tft.drawString(m, 224, 40 + oy, 2);
    tft.setTextDatum(TL_DATUM);
  }
  tft.setTextDatum(MC_DATUM);
  snprintf(b, sizeof(b), A.uv < 10.0f ? "%.1f" : "%.0f", A.uv);
  tft.setTextColor(c565(uc), cbg);
  tft.drawString(b, 62, 80 + oy, 6);
  const char* nm = UV_NAME[ul];
  tft.setTextColor(c565(uc), cbg);
  tft.drawString(nm, 172, 68 + oy, tft.textWidth(nm, 4) <= 108 ? 4 : 2);
  tft.setTextColor(c565(mixRGB(th->dim, th->text, 110)), cbg);
  tft.drawString(UV_TIP[ul], 172, 94 + oy, 2);
  // scala 0..12: 5 fasce (0-3, 3-6, 6-8, 8-11, 11-12) con la fascia attuale accesa
  static const uint8_t EDGE[6] = {0, 3, 6, 8, 11, 12};
  const int sx = 16, sw = 208, sy = 112 + oy, sh = 8;
  for (int i = 0; i < 5; i++) {
    const int x0 = sx + sw * EDGE[i] / 12, x1 = sx + sw * EDGE[i + 1] / 12;
    tft.fillRoundRect(x0 + 1, sy, x1 - x0 - 2, sh, 3, c565(i == ul ? UV_COL[i] : mixRGB(th->card, UV_COL[i], 70)));
  }
  float up = A.uv > 12.0f ? 12.0f : A.uv;
  const int mx = sx + (int)(sw * up / 12.0f);
  tft.fillTriangle(mx - 5, sy + sh + 2, mx + 5, sy + sh + 2, mx, sy + sh - 3, 0xFFFF);

  tft.drawFastHLine(16, 134 + oy, 208, c565(mixRGB(th->card, th->dim, 70)));

  // --- pollini
  tft.setTextDatum(TL_DATUM);
  tft.setTextColor(C_DIM, cbg);
  tft.drawString("POLLINI", 16, 137 + oy, 2);
  if (A.hasPollen && pollenLevel(A.pGrass, 0) == 0 && pollenLevel(A.pOlive, 1) == 0 && pollenLevel(A.pBirch, 2) == 0) {
    tft.setTextDatum(TR_DATUM);
    tft.drawString("nessuno rilevato", 224, 137 + oy, 2);
    tft.setTextDatum(TL_DATUM);
  }
  if (!A.hasPollen) {
    tft.setTextDatum(MC_DATUM);
    tft.setTextColor(c565(mixRGB(th->dim, th->text, 110)), cbg);
    tft.drawString("Non disponibili", 120, 182, 4);
    tft.setTextColor(C_DIM, cbg);
    tft.drawString("fuori stagione o zona", 120, 208, 2);
    tft.setTextDatum(TL_DATUM);
    return;
  }
  static const char* const LAB[3] = {"Graminacee", "Olivo", "Betulla"};
  const float val[3] = {A.pGrass, A.pOlive, A.pBirch};
  for (int i = 0; i < 3; i++) {
    const int y = 149 + i * 28, h = 24;
    const uint8_t lv = pollenLevel(val[i], (uint8_t)i);
    const uint32_t pc = PO_COL[lv];
    const uint16_t ib = c565(inner);
    tft.fillRoundRect(12, y, 216, h, 8, ib);
    tft.setTextDatum(ML_DATUM);
    tft.setTextColor(C_TEXT, ib);
    tft.drawString(LAB[i], 20, y + h / 2 + 1, 2);
    // 4 tacche: tante accese quanto il livello
    for (int k = 0; k < 4; k++) tft.fillRoundRect(98 + k * 14, y + 7, 11, 10, 3, c565(k < lv ? pc : mixRGB(th->card, th->dim, 60)));
    tft.setTextDatum(MR_DATUM);
    tft.setTextColor(c565(pc), ib);
    tft.drawString(PO_NAME[lv], 222, y + h / 2 + 1, 2);
  }
  tft.setTextDatum(TL_DATUM);
}

// ------------------------------------------------------------ SISTEMA -------
// Pioggia di caratteri stile Matrix con un pannello di statistiche (WiFi, IP, segnale, uptime, memoria),
// come in SmallTV Evolution. Colonne da 8 px, righe da 10 px (30 x 24 celle). Nessun buffer di caratteri:
// il carattere di ogni cella deriva da un hash di colonna, riga e seme, quindi resta stabile mentre scende.
static const uint8_t SY_COLS = 30, SY_ROWS = 24;
static const int SY_PX = 14, SY_PY = 40, SY_PW = 212, SY_PH = 168;  // pannello (le celle che lo toccano non si disegnano)
static int8_t syHead[SY_COLS];
static uint8_t sySpeed[SY_COLS], syLen[SY_COLS], syCnt[SY_COLS], sySeed[SY_COLS];
static uint32_t syNextFrame = 0, syNextPanel = 0;
static bool syCursor = false;

static int syHX = SY_PX, syHY = SY_PY, syHW = SY_PW, syHH = SY_PH;   // area coperta dal pannello (non si disegna la pioggia)

static inline bool syCellHidden(int c, int r) {
  const int x = c * 8, y = r * 10;
  return x + 8 > syHX && x < syHX + syHW && y + 10 > syHY && y < syHY + syHH;
}

static char syGlyph(int c, int r, uint8_t seed) {
  static const char G[] = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ+-*<>=#$%&?!";
  uint32_t hs = (uint32_t)c * 2654435761UL ^ (uint32_t)r * 40503UL ^ (uint32_t)seed * 2246822519UL;
  hs ^= hs >> 15;
  hs *= 2246822519UL;
  hs ^= hs >> 13;
  return G[hs % (sizeof(G) - 1)];
}

static void syDrawCell(int c, int r, uint16_t color) {
  if (r < 0 || r >= SY_ROWS || syCellHidden(c, r)) return;
  tft.setTextColor(color, 0);
  tft.drawChar(syGlyph(c, r, sySeed[c]), c * 8 + 1, r * 10 + 1, 1);
}

static void syEraseCell(int c, int r) {
  if (r < 0 || r >= SY_ROWS || syCellHidden(c, r)) return;
  tft.fillRect(c * 8, r * 10, 8, 10, 0);
}

static void syResetColumn(int c, bool initial) {
  syHead[c] = (int8_t)(initial ? -(int)(random(0, SY_ROWS + 6)) : -(int)(random(1, 10)));
  sySpeed[c] = (uint8_t)random(1, 4);
  syLen[c] = (uint8_t)random(8, 17);
  syCnt[c] = 0;
  sySeed[c] = (uint8_t)random(1, 255);
}

static void sySignalText(char* out, size_t n, int rssi) {
  int q = 2 * (rssi + 100);
  q = q < 0 ? 0 : (q > 100 ? 100 : q);
  const char* w = q >= 75 ? "Ottimo" : (q >= 55 ? "Buono" : (q >= 35 ? "Discreto" : "Debole"));
  snprintf(out, n, "%s %d%%", w, q);
}

static void syPanel(bool full) {
  const uint16_t g1 = RGB565(0, 255, 70), g2 = RGB565(0, 170, 45), g3 = RGB565(0, 90, 25), wt = RGB565(210, 255, 220);
  if (full) {
    tft.fillRect(SY_PX, SY_PY, SY_PW, SY_PH, 0);
    tft.drawRect(SY_PX, SY_PY, SY_PW, SY_PH, g3);
    tft.drawRect(SY_PX + 1, SY_PY + 1, SY_PW - 2, SY_PH - 2, RGB565(0, 40, 12));
  }
  tft.setTextDatum(TL_DATUM);
  tft.setTextPadding(0);
  tft.setTextColor(wt, 0);
  tft.drawString("> SISTEMA", SY_PX + 10, SY_PY + 8, 2);
  tft.fillRect(SY_PX + 10 + 80, SY_PY + 10, 8, 12, syCursor ? g1 : 0);

  char ssid[24], ip[20], sig[28], up[20], ram[24], tmp[20];
  const bool con = (WiFi.status() == WL_CONNECTED);
  if (con) snprintf(ssid, sizeof(ssid), "%.14s", WiFi.SSID().c_str());
  else snprintf(ssid, sizeof(ssid), "non connesso");
  snprintf(ip, sizeof(ip), "%s", con ? WiFi.localIP().toString().c_str() : "--");
  if (!con) {
    snprintf(sig, sizeof(sig), "--");
  } else {
    const int rssi = WiFi.RSSI();
    sySignalText(tmp, sizeof(tmp), rssi);
    snprintf(sig, sizeof(sig), "%s %d dBm", tmp, rssi);
  }
  const uint32_t s = millis() / 1000UL, dd = s / 86400UL;
  if (dd > 0) snprintf(up, sizeof(up), "%lud %02lu:%02lu:%02lu", (unsigned long)dd, (unsigned long)((s / 3600) % 24), (unsigned long)((s / 60) % 60), (unsigned long)(s % 60));
  else snprintf(up, sizeof(up), "%02lu:%02lu:%02lu", (unsigned long)(s / 3600), (unsigned long)((s / 60) % 60), (unsigned long)(s % 60));
  snprintf(ram, sizeof(ram), "%u KB (blk %u)", (unsigned)(ESP.getFreeHeap() / 1024), (unsigned)(ESP.getMaxAllocHeap() / 1024));

  const char* L[6] = {"Wi-Fi", "IP", "Segnale", "Uptime", "Memoria", "Firmware"};
  const char* V[6] = {ssid, ip, sig, up, ram, FW_VERSION};
  for (int i = 0; i < 6; i++) {
    const int y = SY_PY + 34 + i * 21;
    tft.setTextDatum(TL_DATUM);
    tft.setTextColor(g2, 0);
    tft.drawString(L[i], SY_PX + 10, y, 2);
    tft.setTextDatum(TR_DATUM);
    tft.setTextPadding(124);
    tft.setTextColor(i == 0 || i == 1 || i == 5 ? g1 : wt, 0);
    tft.drawString(V[i], SY_PX + SY_PW - 10, y, 2);
    tft.setTextPadding(0);
  }
  tft.setTextDatum(TL_DATUM);
}

void sysFull() {
  syHX = SY_PX; syHY = SY_PY; syHW = SY_PW; syHH = SY_PH;
  tft.fillScreen(0);
  tft.setTextSize(1);
  tft.setTextWrap(false);
  for (int c = 0; c < SY_COLS; c++) syResetColumn(c, true);
  syCursor = true;
  syPanel(true);
  syNextFrame = millis() + 50;
  syNextPanel = millis() + 500;
}

static void syRain() {
  const uint32_t ms = millis();
  if ((int32_t)(ms - syNextFrame) >= 0) {
    syNextFrame = ms + 55;
    tft.setTextSize(1);
    for (int c = 0; c < SY_COLS; c++) {
      if (++syCnt[c] < sySpeed[c]) continue;
      syCnt[c] = 0;
      const int hd = ++syHead[c];
      syEraseCell(c, hd - syLen[c]);
      if (hd - syLen[c] > (int)SY_ROWS) {   // la scia e' uscita: nuova caduta
        syResetColumn(c, false);
        continue;
      }
      static const uint8_t DIST[5] = {1, 2, 4, 7, 10};
      static const uint8_t TRAIL[5][3] = {{0, 255, 70}, {0, 215, 55}, {0, 160, 40}, {0, 100, 28}, {0, 55, 16}};
      for (int k = 4; k >= 0; k--)
        if (DIST[k] < syLen[c]) syDrawCell(c, hd - DIST[k], RGB565(TRAIL[k][0], TRAIL[k][1], TRAIL[k][2]));
      syDrawCell(c, hd, RGB565(210, 255, 220));
    }
    yield();
  }
}

void sysTick() {
  syRain();
  const uint32_t ms = millis();
  if ((int32_t)(ms - syNextPanel) >= 0) {
    syNextPanel = ms + 500;
    syCursor = !syCursor;
    syPanel(false);
  }
}

// icona del menu: monitor con pioggia di caratteri verdi
void iconSystem(int cx, int cy) {
  const uint16_t scr = RGB565(0, 14, 4), g1 = RGB565(0, 255, 70), g2 = RGB565(0, 170, 45), g3 = RGB565(0, 90, 25);
  const uint16_t wt = RGB565(210, 255, 220);
  tft.fillRoundRect(cx - 54, cy - 42, 108, 74, 9, scr);
  tft.drawRoundRect(cx - 54, cy - 42, 108, 74, 9, g2);
  tft.drawRoundRect(cx - 53, cy - 41, 106, 72, 8, g3);
  tft.fillRect(cx - 6, cy + 32, 12, 7, g3);
  tft.fillRoundRect(cx - 26, cy + 38, 52, 5, 2, g3);
  tft.setTextSize(1);
  for (int i = 0; i < 9; i++) {
    const int x = cx - 48 + i * 11;
    const int len = 3 + (i * 5) % 4;
    const int head = cy - 20 + ((i * 7) % 5) * 8;
    for (int k = 0; k < len; k++) {
      const int y = head - k * 10;
      if (y < cy - 38 || y > cy + 24) continue;
      tft.setTextColor(k == 0 ? wt : (k == 1 ? g1 : (k == 2 ? g2 : g3)), scr);
      tft.drawChar(syGlyph(i, k, 7), x, y, 1);
    }
  }
}

// ------------------------------------------------------------ CRIPTO --------
// Una cripto alla volta con candele; si passa alla successiva ogni N secondi (web) o col tocco.
static int crList[CR_COUNT], crN = 0, crPos = 0;
static uint32_t crSwitchAt = 0, crSeen = 0xFFFFFFFF;
static CoinData crCur;
static int crShown = -1, crBarW = -1;

static const uint16_t CR_UP = RGB565(0, 230, 118), CR_DN = RGB565(255, 61, 87);

static void crBuild() {
  crN = 0;
  for (int i = 0; i < CR_COUNT; i++)
    if ((cfg.cMask >> i) & 1u) crList[crN++] = i;
  if (crN == 0) crList[crN++] = 0;
  if (crPos >= crN) crPos = 0;
}

static int crCoin() {
  crBuild();
  return crList[crPos];
}

void crStep(int d) {
  crBuild();
  crPos = (crPos + d + crN) % crN;
  crSwitchAt = millis();
}

static void fmtPrice(char* b, size_t n, float p) {
  if (p >= 1000) snprintf(b, n, "%.2f", p);
  else if (p >= 10) snprintf(b, n, "%.3f", p);
  else if (p >= 1) snprintf(b, n, "%.4f", p);
  else if (p >= 0.01f) snprintf(b, n, "%.5f", p);
  else snprintf(b, n, "%.8f", p);
}

static void fmtCompact(char* b, size_t n, float p) {
  if (p >= 100000) snprintf(b, n, "%.0fk", p / 1000);
  else if (p >= 1000) snprintf(b, n, "%.1fk", p / 1000);
  else if (p >= 10) snprintf(b, n, "%.1f", p);
  else if (p >= 1) snprintf(b, n, "%.3f", p);
  else if (p >= 0.01f) snprintf(b, n, "%.4f", p);
  else snprintf(b, n, "%.6f", p);
}

static void crHeader(int id) {
  const uint16_t ac = c565(COINS[id].col);
  tft.fillCircle(24, 24, 18, ac);
  tft.drawCircle(24, 24, 19, c565(mixRGB(th->bg, COINS[id].col, 140)));
  char l[2] = {COINS[id].sym[0], 0};
  tft.setTextDatum(MC_DATUM);
  tft.setTextColor(RGB565(10, 12, 24), ac);
  tft.drawString(l, 24, 25, 4);
  tft.setTextDatum(TL_DATUM);
  drawStr(COINS[id].sym, 50, 3, 4, 0, C_TEXT, C_BG);
  drawStr(COINS[id].name, 50, 29, 2, 0, C_DIM, C_BG);
}

static void crDots(int id) {
  tft.fillRect(0, 224, 240, 16, C_BG);
  if (crN < 2) return;
  const uint16_t ac = c565(COINS[id].col);
  for (int i = 0; i < crN; i++) {
    const int x = 120 + (int)lroundf((i - (crN - 1) / 2.0f) * 10);
    tft.fillCircle(x, 228, i == crPos ? 3 : 2, i == crPos ? ac : C_TRACK);
  }
}

static void crBar(bool force) {
  if (crN < 2) {
    if (force || crBarW != 0) { tft.fillRect(4, 236, 232, 3, C_BG); crBarW = 0; }
    return;
  }
  const uint32_t tot = (uint32_t)cfg.cSec * 1000UL;
  uint32_t el = millis() - crSwitchAt;
  if (el > tot) el = tot;
  const int w = (int)((tot - el) * 232UL / tot);
  if (!force && w == crBarW) return;
  crBarW = w;
  const uint16_t ac = c565(COINS[crList[crPos]].col);
  if (w > 0) tft.fillRect(4, 236, w, 3, ac);
  if (w < 232) tft.fillRect(4 + w, 236, 232 - w, 3, C_TRACK);
}

static void crChart(const CoinData& c, int id) {
  const int cx0 = 4, cy0 = 100, cw = 232, ch = 106;
  tft.fillRoundRect(cx0, cy0, cw, ch, 10, C_CARD);
  tft.drawRoundRect(cx0, cy0, cw, ch, 10, c565(mixRGB(th->card, th->a1, 90)));
  if (!(c.valid && c.itv == cfg.cInt && c.n >= 2)) {
    drawStr(c.err ? "Dati non disponibili" : "Carico i dati...", 120, cy0 + 40, 4, 1, c.err ? C_ERR : C_DIM, C_CARD);
    if (c.err) drawStr("controlla la connessione", 120, cy0 + 72, 2, 1, C_DIM, C_CARD);
    return;
  }
  float lo = c.l[0], hi = c.h[0];
  for (int i = 1; i < c.n; i++) {
    if (c.l[i] < lo) lo = c.l[i];
    if (c.h[i] > hi) hi = c.h[i];
  }
  const float rawLo = lo, rawHi = hi;
  float pad = (hi - lo) * 0.06f;
  if (pad < hi * 0.0005f) pad = hi * 0.0005f + 1e-9f;
  lo -= pad;
  hi += pad;
  const int y0 = cy0 + 9, y1 = cy0 + ch - 9;
  const float sc = (float)(y1 - y0) / (hi - lo);
  auto Y = [&](float v) { return y1 - (int)lroundf((v - lo) * sc); };

  // griglia tratteggiata
  const uint16_t gr = c565(mixRGB(th->card, th->dim, 70));
  for (int g = 0; g < 3; g++) {
    const int gy = y0 + g * (y1 - y0) / 2;
    for (int x = 58; x < 232; x += 6) tft.drawFastHLine(x, gy, 3, gr);
  }
  // candele
  const int xr = 232;
  for (int i = 0; i < c.n; i++) {
    const int xi = xr - (c.n - i) * 4;
    const bool up = c.c[i] >= c.o[i];
    const uint16_t col = up ? CR_UP : CR_DN;
    const int yh = Y(c.h[i]), yl = Y(c.l[i]);
    int yt = Y(c.o[i]), yb = Y(c.c[i]);
    if (yt > yb) { const int t = yt; yt = yb; yb = t; }
    if (yb - yt < 1) yb = yt + 1;
    tft.drawFastVLine(xi + 1, yh, yl - yh + 1, col);
    tft.fillRect(xi, yt, 3, yb - yt + 1, col);
  }
  // ultimo prezzo: linea tratteggiata e freccetta
  const float last = c.c[c.n - 1];
  const uint16_t lc = last >= c.o[c.n - 1] ? CR_UP : CR_DN;
  const int ly = Y(last);
  for (int x = 58; x < 232; x += 4) tft.drawPixel(x, ly, lc);
  tft.fillTriangle(50, ly - 4, 50, ly + 4, 57, ly, lc);
  // minimo e massimo
  char b[16];
  fmtCompact(b, sizeof b, rawHi);
  drawStr(b, 8, Y(rawHi) - 4, 2, 0, C_DIM, C_CARD);
  fmtCompact(b, sizeof b, rawLo);
  drawStr(b, 8, Y(rawLo) - 12, 2, 0, C_DIM, C_CARD);
  (void)id;
}

static void crData(const CoinData& c, int id) {
  const bool ok = c.valid && c.itv == cfg.cInt && c.n >= 2;
  const uint16_t ac = c565(COINS[id].col);
  // variazione sulla finestra di candele
  tft.fillRect(118, 2, 122, 42, C_BG);
  if (ok) {
    const float chg = (c.c[c.n - 1] - c.o[0]) / (c.o[0] > 0 ? c.o[0] : 1) * 100.0f;
    const bool up = chg >= 0;
    const uint16_t col = up ? CR_UP : CR_DN;
    char b[16];
    snprintf(b, sizeof b, fabsf(chg) >= 10 ? "%+.1f%%" : "%+.2f%%", chg);
    const int w = strW(b, 4) + 34;
    const int x = 236 - w;
    tft.fillRoundRect(x, 6, w, 30, 15, c565(mixRGB(th->bg, up ? 0x00E676 : 0xFF3D57, 60)));
    tft.drawRoundRect(x, 6, w, 30, 15, col);
    if (up) tft.fillTriangle(x + 15, 14, x + 9, 26, x + 21, 26, col);
    else tft.fillTriangle(x + 15, 28, x + 9, 16, x + 21, 16, col);
    drawStr(b, x + 26, 9, 4, 0, col, c565(mixRGB(th->bg, up ? 0x00E676 : 0xFF3D57, 60)));
  }
  // prezzo
  tft.fillRect(0, 48, 240, 50, C_BG);
  if (ok) {
    char b[20];
    fmtPrice(b, sizeof b, c.c[c.n - 1]);
    tft.setTextColor(C_TEXT, C_BG);
    tft.setTextDatum(TC_DATUM);
    if (tft.textWidth(String(b), 6) <= 224) {
      tft.drawString(b, 120, 50, 6);
    } else {
      drawStr(b, 120, 62, 4, 1, C_TEXT, C_BG);
    }
    tft.setTextDatum(TL_DATUM);
  } else {
    drawStr("--", 120, 62, 4, 1, C_DIM, C_BG);
  }
  crChart(c, id);
  // piede: finestra e ora dell'aggiornamento
  tft.fillRect(0, 208, 240, 15, C_BG);
  if (ok) {
    const uint32_t mins = (uint32_t)c.n * CR_INTMIN[cfg.cInt];
    char b[32];
    if (mins < 120) snprintf(b, sizeof b, "Ultimi %lu min", (unsigned long)mins);
    else if (mins < 2880) snprintf(b, sizeof b, "Ultime %lu ore", (unsigned long)(mins / 60));
    else snprintf(b, sizeof b, "Ultimi %lu giorni", (unsigned long)(mins / 1440));
    drawStr(b, 8, 208, 2, 0, C_DIM, C_BG);
    if (c.upd) {
      struct tm u;
      localtime_r(&c.upd, &u);
      snprintf(b, sizeof b, "agg. %02d:%02d:%02d", u.tm_hour, u.tm_min, u.tm_sec);
      drawStr(b, 232, 208, 2, 2, C_DIM, C_BG);
    }
  }
  (void)ac;
}

void cryptoFull() {
  crBuild();
  const int id = crList[crPos];
  crShown = id;
  crSwitchAt = millis();
  tft.fillScreen(C_BG);
  xSemaphoreTake(mtx, portMAX_DELAY);
  crCur = CD[id];
  crSeen = gCVer;
  xSemaphoreGive(mtx);
  crHeader(id);
  crData(crCur, id);
  crDots(id);
  crBar(true);
}

void cryptoTick() {
  crBuild();
  if (crN > 1 && millis() - crSwitchAt >= (uint32_t)cfg.cSec * 1000UL) {   // passa alla cripto successiva
    crStep(1);
    needFull = true;
    return;
  }
  const int id = crList[crPos];
  if (id != crShown) {
    needFull = true;
    return;
  }
  if (gCVer != crSeen) {
    xSemaphoreTake(mtx, portMAX_DELAY);
    crCur = CD[id];
    crSeen = gCVer;
    xSemaphoreGive(mtx);
    crData(crCur, id);
  }
  static uint32_t barAt = 0;
  if (millis() - barAt >= 100) {
    barAt = millis();
    crBar(false);
  }
}

// icona del menu: candele giapponesi
void iconCrypto(int cx, int cy) {
  static const int8_t T[7] = {-4, -14, -8, -22, -12, -26, -20};   // inizio corpo (relativo)
  static const int8_t H[7] = {18, 22, 14, 26, 18, 24, 30};        // altezza corpo
  static const int8_t U[7] = {0, 1, 0, 1, 0, 1, 1};
  for (int i = 0; i < 7; i++) {
    const int x = cx - 42 + i * 14;
    const int yt = cy + T[i] + 10;
    const uint16_t col = U[i] ? CR_UP : CR_DN;
    tft.drawFastVLine(x + 4, yt - 8, H[i] + 16, col);
    tft.fillRect(x, yt, 9, H[i], col);
  }
  tft.drawFastHLine(cx - 50, cy + 46, 100, C_DIM);
}

// ------------------------------------------------------------ FASI LUNARI ----
// Disco lunare disegnato per pixel (mari, crateri, alone, stelle) con la fase di oggi, illuminazione e prossima luna piena.
static uint16_t mnCol(uint8_t r, uint8_t g, uint8_t b) { return RGB565(r, g, b); }
static void mnRow(int x, int y, int w, const uint16_t* px) { tft.pushImage(x, y, w, 1, (uint16_t*)px); }
static uint32_t mnNextDraw = 0;

static long mnDays(const struct tm& t) {          // giorni dal 1970 (calendario civile)
  long y = t.tm_year + 1900, m = t.tm_mon + 1, d = t.tm_mday;
  y -= m <= 2;
  const long era = (y >= 0 ? y : y - 399) / 400;
  const long yoe = y - era * 400;
  const long doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
  const long doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return era * 146097 + doe - 719468;
}

void moonFull() {
  tft.fillScreen(C_BG);
  tft.setTextDatum(TL_DATUM);
  drawStr("FASI LUNARI", 120, 3, 4, 1, C_ACC, C_BG);
  mnNextDraw = millis() + 600000UL;               // ridisegna ogni 10 minuti
  const time_t now = time(nullptr);
  if (now < 1700000000) {
    drawStr("In attesa dell'ora", 120, 100, 4, 1, C_TEXT, C_BG);
    drawStr("(serve la connessione WiFi)", 120, 136, 2, 1, C_DIM, C_BG);
    mnNextDraw = millis() + 3000UL;
    return;
  }
  struct tm ti;
  localtime_r(&now, &ti);
  const moon::Phase p = moon::phaseAt((double)now);
  tft.setSwapBytes(true);
  moon::drawDisc(120, 82, 40, 60, (float)p.elong, th->bg, th->a1, mnCol, mnRow, 30);
  drawStr(moon::phaseName(p), 120, 143, 4, 1, C_TEXT, C_BG);

  const int cy = 174, ch = 62, cw = 111;
  const int cx[2] = {6, 123};
  const uint16_t edge = c565(mixRGB(th->card, th->a1, 100));
  for (int i = 0; i < 2; i++) {
    tft.fillRoundRect(cx[i], cy, cw, ch, 12, C_CARD);
    tft.drawRoundRect(cx[i], cy, cw, ch, 12, edge);
  }
  drawStr("ILLUMINATA", cx[0] + cw / 2, cy + 4, 2, 1, C_ACC, C_CARD);
  drawStr("LUNA PIENA", cx[1] + cw / 2, cy + 4, 2, 1, C_ACC, C_CARD);
  char buf[28];
  snprintf(buf, sizeof buf, "%d%%", (int)lroundf((float)p.lit * 100.0f));
  drawStr(buf, cx[0] + cw / 2, cy + 20, 4, 1, C_TEXT, C_CARD);
  drawStr(p.elong < 180.0 ? "in crescita" : "in calo", cx[0] + cw / 2, cy + 44, 2, 1, C_DIM, C_CARD);

  const double nf = moon::nextFullMoon((double)now);
  const time_t nt = (time_t)nf;
  struct tm tf;
  localtime_r(&nt, &tf);
  const long days = mnDays(tf) - mnDays(ti);
  if (days <= 0) snprintf(buf, sizeof buf, "oggi");
  else snprintf(buf, sizeof buf, "%d %.3s", tf.tm_mday, MESI[tf.tm_mon]);
  drawStr(buf, cx[1] + cw / 2, cy + 20, 4, 1, C_TEXT, C_CARD);
  if (days <= 0) snprintf(buf, sizeof buf, "alle %02d:%02d", tf.tm_hour, tf.tm_min);
  else if (days == 1) snprintf(buf, sizeof buf, "domani");
  else snprintf(buf, sizeof buf, "tra %ld giorni", days);
  drawStr(buf, cx[1] + cw / 2, cy + 44, 2, 1, C_DIM, C_CARD);
}

void moonTick() {
  if ((int32_t)(millis() - mnNextDraw) >= 0) moonFull();
}

// icona del menu: falce di luna con qualche stella
void iconMoon(int cx, int cy) {
  const uint16_t lune = RGB565(246, 238, 210);
  tft.fillCircle(cx - 4, cy, 40, lune);
  tft.fillCircle(cx + 14, cy - 8, 34, C_BG);
  tft.fillCircle(cx - 22, cy + 6, 4, RGB565(222, 212, 178));
  tft.fillCircle(cx - 14, cy + 22, 3, RGB565(222, 212, 178));
  tft.fillCircle(cx - 18, cy - 14, 2, RGB565(222, 212, 178));
  const uint16_t st = RGB565(255, 255, 255);
  tft.fillRect(cx + 28, cy - 30, 3, 3, st);
  tft.drawFastHLine(cx + 25, cy - 29, 9, c565(mixRGB(th->bg, 0xFFFFFF, 140)));
  tft.drawFastVLine(cx + 29, cy - 33, 9, c565(mixRGB(th->bg, 0xFFFFFF, 140)));
  tft.fillRect(cx + 34, cy + 14, 2, 2, st);
  tft.fillRect(cx + 18, cy + 34, 2, 2, st);
}

// ------------------------------------------------------------ RADAR ISS ------
// Mappa del mondo a punti con giorno/notte, traccia dell'orbita, posizione dell'ISS e prossimo passaggio sopra la citta'.
static const int ISS_X0 = 9, ISS_Y0 = 33;          // angolo della mappa (74 x 31 celle da 3 pixel)
static uint32_t issFrame = 0, issNextFrame = 0, issNextInfo = 0;
static float issSunLat = 0, issSunLon = 0;
static uint32_t issSunT = 0, issTrT = 0;
static float issColCos[iss::MAP_COLS];
static int16_t issTrX[48], issTrY[48];
static uint8_t issTrN = 0, issTrPast = 0;
// copia locale (letta sotto mutex) dei dati calcolati dal task dati
static iss::Model uM = {false, 0, 0, 0, 0};
static iss::Pass uNext = {}, uVis = {};
static bool uDone = false;

static void issSync() {
  xSemaphoreTake(mtx, portMAX_DELAY);
  uM = issMsh;
  uNext = issNextSh;
  uVis = issVisSh;
  uDone = issDoneSh;
  xSemaphoreGive(mtx);
}

static void issMapXY(float lat, float lon, int& x, int& y) {
  x = ISS_X0 + (int)((lon + 180.0f) / 360.0f * (iss::MAP_COLS * 3));
  y = ISS_Y0 + (int)((iss::MAP_LAT_TOP - lat) / iss::MAP_LAT_SPAN * (iss::MAP_ROWS * 3));
}

// orario di un passaggio: "21:47", oppure "Gio 05:12" se non e' oggi
static void issFmtWhen(char* out, size_t n, uint32_t t, const struct tm& nowTm) {
  time_t tt = (time_t)t;
  struct tm lt;
  localtime_r(&tt, &lt);
  if (lt.tm_yday == nowTm.tm_yday && lt.tm_year == nowTm.tm_year) snprintf(out, n, "%02d:%02d", lt.tm_hour, lt.tm_min);
  else snprintf(out, n, "%s %02d:%02d", GIORNI[lt.tm_wday], lt.tm_hour, lt.tm_min);
}

static void issUpdateTrack(uint32_t now) {         // 12 punti indietro e 34 avanti, ogni 90 secondi
  issTrN = 0;
  issTrPast = 0;
  for (int k = -12; k < 34; k++) {
    float la, lo;
    iss::pos(uM, now + (int32_t)k * 90, la, lo);
    int x, y;
    issMapXY(la, lo, x, y);
    issTrX[issTrN] = (int16_t)x;
    issTrY[issTrN] = (int16_t)y;
    if (k < 0) issTrPast++;
    issTrN++;
  }
  issTrT = now;
}

static void issDrawMap(uint32_t now, uint32_t f) {
  const uint32_t cardRGB = th->card;
  const uint16_t cbg = c565(cardRGB);
  if (issSunT == 0 || now - issSunT > 120) {
    iss::sunPoint(now, issSunLat, issSunLon);
    issSunT = now;
    for (int c = 0; c < iss::MAP_COLS; c++) {
      const float lon = -180.0f + (c + 0.5f) * (360.0f / iss::MAP_COLS);
      issColCos[c] = cosf((lon - issSunLon) * iss::DEG);
    }
  }
  if (uM.ok && (issTrT != now || issTrN == 0)) issUpdateTrack(now);

  uint16_t oc[3], lc[3];
  oc[0] = c565(mixRGB(cardRGB, th->a1, 46));
  oc[1] = c565(mixRGB(cardRGB, th->a1, 30));
  oc[2] = c565(mixRGB(cardRGB, th->a1, 14));
  lc[0] = c565(mixRGB(cardRGB, th->a1, 215));
  lc[1] = c565(mixRGB(cardRGB, th->a1, 140));
  lc[2] = c565(mixRGB(cardRGB, th->a1, 70));
  const float sd = sinf(issSunLat * iss::DEG), cd = cosf(issSunLat * iss::DEG);
  static uint16_t line[iss::MAP_COLS * 3];
  tft.setSwapBytes(true);
  for (int r = 0; r < iss::MAP_ROWS; r++) {
    const float lat = iss::MAP_LAT_TOP - (r + 0.5f) * (iss::MAP_LAT_SPAN / iss::MAP_ROWS);
    const float A = sinf(lat * iss::DEG) * sd, B = cosf(lat * iss::DEG) * cd;
    for (int c = 0; c < iss::MAP_COLS; c++) {
      const float z = A + B * issColCos[c];
      const int lv = z > 0.05f ? 0 : (z > -0.10f ? 1 : 2);
      const uint16_t v = iss::landAt(c, r) ? lc[lv] : oc[lv];
      line[c * 3] = v;
      line[c * 3 + 1] = v;
      line[c * 3 + 2] = cbg;
    }
    tft.pushImage(ISS_X0, ISS_Y0 + r * 3, iss::MAP_COLS * 3, 1, line);
    tft.pushImage(ISS_X0, ISS_Y0 + r * 3 + 1, iss::MAP_COLS * 3, 1, line);
    tft.fillRect(ISS_X0, ISS_Y0 + r * 3 + 2, iss::MAP_COLS * 3, 1, cbg);
  }

  // la citta' impostata
  int cx, cy;
  issMapXY(cfg.lat, cfg.lon, cx, cy);
  const uint16_t yel = c565(0xFFD54A);
  tft.drawRect(cx - 2, cy - 2, 5, 5, yel);
  tft.drawPixel(cx, cy, yel);
  if (!uM.ok) return;

  // traccia: passato (fioca) e futuro (colorata)
  const uint16_t cPast = c565(mixRGB(cardRGB, th->a2, 90));
  for (int i = 0; i < issTrN; i++) {
    const bool past = i < issTrPast;
    const uint16_t c = past ? cPast : c565(mixRGB(cardRGB, th->a2, (uint8_t)(255 - (i - issTrPast) * 4)));
    tft.fillRect(issTrX[i] - 1, issTrY[i] - 1, 2, 2, c);
  }
  float la, lo;
  iss::pos(uM, now, la, lo);
  const float el = iss::elevFromCos(iss::cosPsi(cfg.lat, cfg.lon, la, lo));
  if (el >= 0) {                                  // sopra l'orizzonte: la citta' pulsa
    const int k = (int)(f % 3);
    tft.drawRect(cx - 4 - k, cy - 4 - k, 9 + 2 * k, 9 + 2 * k, yel);
  }
  // ISS: onda che si espande e icona del satellite
  int mx, my;
  issMapXY(la, lo, mx, my);
  const int rr = 4 + (int)(f % 8);
  tft.drawCircle(mx, my, rr, c565(mixRGB(cardRGB, th->a2, (uint8_t)(255 - rr * 20))));
  tft.fillRect(mx - 6, my - 1, 4, 3, C_ACC);
  tft.fillRect(mx + 3, my - 1, 4, 3, C_ACC);
  tft.fillRect(mx - 1, my - 1, 3, 3, 0xFFFF);
  tft.drawFastVLine(mx, my - 3, 2, 0xFFFF);
}

static void issDrawInfo(uint32_t now) {            // pannello delle informazioni (una volta al secondo)
  tft.fillRect(10, 134, 220, 102, C_CARD);
  tft.setTextDatum(TL_DATUM);
  char b[44];
  if (!uM.ok) {
    tft.setTextColor(C_TEXT, C_CARD);
    tft.drawString(WiFi.status() == WL_CONNECTED ? "Cerco l'ISS..." : "Manca la rete", 12, 146, 4);
    tft.setTextColor(C_DIM, C_CARD);
    tft.drawString("La posizione arriva in circa", 12, 186, 2);
    tft.drawString("un minuto (wheretheiss)", 12, 206, 2);
    return;
  }
  struct tm nowTm;
  time_t nt = (time_t)now;
  localtime_r(&nt, &nowTm);
  float la, lo;
  iss::pos(uM, now, la, lo);
  const float cp = iss::cosPsi(cfg.lat, cfg.lon, la, lo);
  const float el = iss::elevFromCos(cp);
  const float dist = acosf(cp > 1.0f ? 1.0f : cp) * iss::RE;
  const uint16_t soft = c565(mixRGB(th->dim, th->text, 110));

  snprintf(b, sizeof b, "%.1f%c %.1f%c", fabsf(la), la >= 0 ? 'N' : 'S', fabsf(lo), lo >= 0 ? 'E' : 'W');
  tft.setTextColor(C_TEXT, C_CARD);
  tft.drawString(b, 12, 135, 4);
  snprintf(b, sizeof b, "%d km da %.10s", (int)(dist + 0.5f), cityName().c_str());
  tft.setTextColor(soft, C_CARD);
  tft.drawString(b, 12, 163, 2);
  tft.drawFastHLine(12, 182, 216, c565(mixRGB(th->card, th->a1, 90)));

  if (el >= iss::MIN_EL) {
    const bool blink = ((issFrame / 3) & 1) == 0;
    tft.setTextColor(blink ? c565(0xFFD54A) : 0xFFFF, C_CARD);
    tft.drawString("SOPRA DI TE!", 12, 192, 4);
    snprintf(b, sizeof b, "elevazione %d gradi", (int)(el + 0.5f));
    tft.setTextColor(C_ACC, C_CARD);
    tft.drawString(b, 12, 222, 2);
    return;
  }
  tft.setTextColor(C_DIM, C_CARD);
  tft.drawString("Prossimo passaggio", 12, 186, 2);
  if (!(uNext.valid && (uNext.rise + uNext.dur) > now)) {
    tft.setTextColor(C_TEXT, C_CARD);
    tft.drawString(uDone ? "Nessuno in 48 ore" : "calcolo...", 12, 205, 4);
    return;
  }
  char when[20];
  issFmtWhen(when, sizeof when, uNext.rise, nowTm);
  tft.setTextColor(C_TEXT, C_CARD);
  tft.drawString(when, 12, 203, 4);
  const int mins = (int)(((int32_t)(uNext.rise - now) + 30) / 60);
  if (mins >= 60) snprintf(b, sizeof b, "tra %d h %d min", mins / 60, mins % 60);
  else snprintf(b, sizeof b, "tra %d min", mins < 0 ? 0 : mins);
  tft.setTextDatum(TR_DATUM);
  tft.setTextColor(C_ACC, C_CARD);
  tft.drawString(b, 226, 190, 2);
  tft.setTextDatum(TL_DATUM);
  snprintf(b, sizeof b, "max %d gr - %d min", uNext.maxEl, (uNext.dur + 30) / 60);
  tft.setTextColor(soft, C_CARD);
  tft.drawString(b, 12, 224, 2);
  if (uNext.vis) {
    tft.fillRoundRect(150, 205, 76, 20, 8, c565(0x1FB65A));
    tft.setTextDatum(MC_DATUM);
    tft.setTextColor(0xFFFF, c565(0x1FB65A));
    tft.drawString("VISIBILE", 188, 215, 2);
    tft.setTextDatum(TL_DATUM);
  } else if (uVis.valid) {
    char w2[20];
    issFmtWhen(w2, sizeof w2, uVis.rise, nowTm);
    tft.setTextDatum(TR_DATUM);
    tft.setTextColor(c565(0x4FD08A), C_CARD);
    tft.drawString("visibile", 226, 204, 2);
    tft.drawString(w2, 226, 219, 2);
    tft.setTextDatum(TL_DATUM);
  }
}

void issFull() {
  gIssOpen = true;
  tft.fillScreen(C_BG);
  tft.setTextDatum(TL_DATUM);
  drawStr("RADAR ISS", 120, 3, 4, 1, C_ACC, C_BG);
  const uint16_t edge = c565(mixRGB(th->card, th->a1, 100));
  tft.fillRoundRect(6, 31, 228, 99, 10, C_CARD);
  tft.drawRoundRect(6, 31, 228, 99, 10, edge);
  tft.fillRoundRect(6, 131, 228, 107, 10, C_CARD);
  tft.drawRoundRect(6, 131, 228, 107, 10, edge);
  issSync();
  const time_t now = time(nullptr);
  issFrame = 0;
  issTrN = 0;
  issSunT = 0;
  if (now < 1700000000) {
    tft.setTextColor(C_TEXT, C_CARD);
    tft.drawString("In attesa dell'ora", 12, 160, 4);
    issNextFrame = millis() + 1000;
    issNextInfo = millis() + 1000;
    return;
  }
  issDrawMap((uint32_t)now, 0);
  issDrawInfo((uint32_t)now);
  issNextFrame = millis() + 200;
  issNextInfo = millis() + 1000;
}

void issTick() {
  const uint32_t ms = millis();
  if ((int32_t)(ms - issNextFrame) < 0) return;
  const time_t now = time(nullptr);
  if (now < 1700000000) { issNextFrame = ms + 1000; return; }
  issNextFrame = ms + 200;
  issFrame++;
  issSync();
  issDrawMap((uint32_t)now, issFrame);
  if ((int32_t)(ms - issNextInfo) >= 0) {
    issNextInfo = ms + 1000;
    issDrawInfo((uint32_t)now);
  }
}

// icona del menu: la stazione spaziale con i pannelli solari
void iconIss(int cx, int cy) {
  const uint16_t pan = RGB565(42, 107, 255), panL = RGB565(120, 170, 255), met = RGB565(214, 220, 232);
  tft.fillRect(cx - 52, cy - 2, 104, 4, RGB565(150, 158, 178));
  for (int s = -1; s <= 1; s += 2) {
    for (int k = 0; k < 2; k++) {
      const int x = s < 0 ? cx - 50 + k * 14 : cx + 22 + k * 14;
      tft.fillRect(x, cy - 28, 12, 22, pan);
      tft.fillRect(x, cy + 6, 12, 22, pan);
      tft.drawRect(x, cy - 28, 12, 22, panL);
      tft.drawRect(x, cy + 6, 12, 22, panL);
      tft.drawFastHLine(x, cy - 17, 12, panL);
      tft.drawFastHLine(x, cy + 17, 12, panL);
    }
  }
  tft.fillRoundRect(cx - 12, cy - 11, 24, 22, 5, met);
  tft.fillRect(cx - 8, cy - 5, 16, 3, RGB565(120, 130, 150));
  tft.fillCircle(cx, cy + 4, 3, C_ACC2);
  tft.drawFastVLine(cx, cy - 20, 9, met);
  tft.fillCircle(cx, cy - 21, 3, C_ACC);
}

// ------------------------------------------------------------ SCHERMATE EXTRA (comuni) ----
static void nsLut(uint16_t* lut, uint32_t bg, uint32_t fg) {          // 16 livelli di trasparenza per i font anti-aliased
  for (int a = 0; a < 16; a++) lut[a] = c565(mixRGB(bg, fg, (uint8_t)(a * 17)));
}
static void nsFrame(const char* title) {                               // titolo + grande riquadro
  tft.fillScreen(C_BG);
  tft.setTextDatum(TL_DATUM);
  drawStr(title, 120, 3, 4, 1, C_ACC, C_BG);
  tft.fillRoundRect(6, 33, 228, 201, 14, C_CARD);
  tft.drawRoundRect(6, 33, 228, 201, 14, c565(mixRGB(th->card, th->a1, 100)));
}
static void nsDots(int n, int pos) {                                   // pallini "quale di n" sotto il riquadro
  if (n < 2) return;
  for (int i = 0; i < n; i++) tft.fillCircle(120 + (int)lroundf((i - (n - 1) / 2.0f) * 10), 237, 2, i == pos ? C_ACC : C_TRACK);
}
static bool nsTime(struct tm& ti, long& day) {                         // ora locale e numero di giorno
  const time_t now = time(nullptr);
  if (now < 1700000000) { memset(&ti, 0, sizeof ti); day = 0; return false; }
  localtime_r(&now, &ti);
  day = mnDays(ti);
  return true;
}
static float nsCov(float d) { return d <= -0.5f ? 0.0f : (d >= 0.5f ? 1.0f : d + 0.5f); }

// ------------------------------------------------------------ FRATTALI ------
// Disegno progressivo a blocchi sempre piu' fini; i frattali "morph" restano animati.
static fractal::Renderer FR;
static uint8_t frIdx = 255;
static bool frCap = false;
static uint16_t frColF(uint8_t r, uint8_t g, uint8_t b) { return RGB565(r, g, b); }
static void frFillF(int x, int y, int w, int h, uint16_t c) { tft.fillRect(x, y, w, h, c); }

void fractalStep(int d) {
  if (frIdx == 255) frIdx = 0;
  frIdx = (uint8_t)((frIdx + d + fractal::PRESET_COUNT) % fractal::PRESET_COUNT);
}

void fractalFull() {
  if (frIdx == 255) {                              // prima volta: parte da quello del giorno
    struct tm ti;
    long day;
    nsTime(ti, day);
    frIdx = (uint8_t)(day % fractal::PRESET_COUNT);
  }
  tft.fillScreen(0);
  tft.setSwapBytes(true);
  FR.begin(frIdx, frColF, frFillF, mnRow);
  frCap = false;
}

static void fractalCaption() {                     // nome del frattale in basso a sinistra, a disegno completo
  const char* nm = FR.pr->name;
  const int w = tft.textWidth(nm, 2) + 14;
  tft.fillRoundRect(8, 212, w, 20, 8, 0);
  tft.drawRoundRect(8, 212, w, 20, 8, RGB565(90, 90, 110));
  tft.setTextDatum(TL_DATUM);
  tft.setTextColor(RGB565(230, 230, 240), 0);
  tft.drawString(nm, 15, 215, 2);
}

void fractalTick() {
  if (FR.done) return;
  if (FR.step_(20) && !FR.pr->morph && !frCap) {
    frCap = true;
    fractalCaption();
  }
}

// icona del menu: un piccolo Mandelbrot calcolato al momento
void iconFract(int cx, int cy) {
  const int cw = 2, nx = 56, ny = 48;
  for (int j = 0; j < ny; j++) {
    for (int i = 0; i < nx; i++) {
      const int px = cx - 56 + i * cw + 1, py = cy - 48 + j * cw + 1;
      const int dx = px - cx, dy = py - cy;
      if (dx * dx + dy * dy > 54 * 54) continue;       // resta dentro il cerchio del menu, senza coprirlo
      const float x0 = -2.1f + 2.8f * i / nx, y0 = -1.2f + 2.4f * j / ny;
      float x = 0, y = 0;
      int k = 0;
      while (k < 24 && x * x + y * y < 4.0f) {
        const float t = x * x - y * y + x0;
        y = 2 * x * y + y0;
        x = t;
        k++;
      }
      if (k >= 24) continue;
      const uint32_t c = k < 12 ? mixRGB(0x2A1B7A, 0x2D8CFF, (uint8_t)(k * 21)) : mixRGB(0x2D8CFF, 0xFFD54A, (uint8_t)((k - 12) * 21));
      tft.fillRect(cx - 56 + i * cw, cy - 48 + j * cw, cw, cw, c565(c));
    }
  }
}

// ------------------------------------------------------------ COUNTDOWN -----
static uint8_t cdCur = 0;

// giorni mancanti all'evento (0 = oggi); -1 se vuoto o passato
static long cdDaysLeft(const CdEvent& e, const struct tm& ti, long* target = nullptr, struct tm* when = nullptr) {
  if (!e.m) return -1;
  struct tm t = ti;
  t.tm_mon = e.m - 1;
  t.tm_mday = e.d;
  t.tm_year = (e.yearly ? ti.tm_year + 1900 : e.y) - 1900;
  const long today = mnDays(ti);
  long tg = mnDays(t);
  if (e.yearly && tg < today) {
    t.tm_year++;
    tg = mnDays(t);
  }
  if (tg < today) return -1;
  if (target) *target = tg;
  if (when) *when = t;
  return tg - today;
}

static int cdValid(const struct tm& ti, uint8_t* idx) {      // elenco degli eventi validi
  int n = 0;
  for (uint8_t i = 0; i < 3; i++)
    if (cdDaysLeft(cfg.cd[i], ti) >= 0) idx[n++] = i;
  return n;
}

void countdownStep(int d) {
  struct tm ti;
  long day;
  if (!nsTime(ti, day)) return;
  uint8_t v[3];
  const int n = cdValid(ti, v);
  if (n < 2) return;
  int pos = 0;
  for (int k = 0; k < n; k++)
    if (v[k] == cdCur) pos = k;
  cdCur = v[(pos + d + n) % n];
}

// anello che si riempie in senso orario dall'alto (colori a1 -> a2), pallino luminoso in testa
static void cdRing(int cx, int cy, int rIn, int rOut, float fill, uint32_t cA, uint32_t cB, bool gold) {
  const uint32_t cardRGB = th->card;
  const uint16_t cbg = c565(cardRGB);
  const uint32_t track = mixRGB(cardRGB, th->dim, 70);
  const float fillAng = fill * 6.2831853f;
  const float rm = 0.5f * (rIn + rOut);
  const float tx = cx + rm * sinf(fillAng), ty = cy - rm * cosf(fillAng);
  const int x0 = cx - rOut - 4, w = 2 * rOut + 9;
  static uint16_t line[160];
  tft.setSwapBytes(true);
  for (int y = cy - rOut - 4; y <= cy + rOut + 4; y++) {
    const int dy = y - cy;
    for (int i = 0; i < w; i++) {
      const int dx = x0 + i - cx;
      uint32_t c = cardRGB;
      bool plain = true;
      const float r2 = (float)(dx * dx + dy * dy);
      if (r2 <= (float)((rOut + 1) * (rOut + 1)) && r2 >= (float)((rIn - 1) * (rIn - 1))) {
        const float r = sqrtf(r2);
        float cov = nsCov(rOut - r);
        const float c2 = nsCov(r - rIn);
        if (c2 < cov) cov = c2;
        if (cov > 0) {
          float ph = atan2f((float)dx, (float)-dy);
          if (ph < 0) ph += 6.2831853f;
          uint32_t rc = track;
          if (ph <= fillAng) {
            const uint8_t t = (uint8_t)(fillAng > 0 ? ph / fillAng * 255.0f : 0);
            rc = gold ? mixRGB(0xFFB000, 0xFFE066, t) : mixRGB(cA, cB, t);
          }
          c = mixRGB(cardRGB, rc, (uint8_t)(cov * 255));
          plain = false;
        }
      }
      if (fill > 0.0f) {
        const float ex = (float)(x0 + i) - tx, ey = (float)y - ty;
        const float d2 = ex * ex + ey * ey;
        if (d2 < 11.0f * 11.0f) {
          const float d = sqrtf(d2);
          c = mixRGB(c, gold ? 0xFFE066 : cB, (uint8_t)(nsCov(11.0f - d) * 255) / 4);
          c = mixRGB(c, 0xFFFFFF, (uint8_t)(nsCov(5.5f - d) * 255));
          plain = false;
        }
      }
      line[i] = plain ? cbg : c565(c);
    }
    tft.pushImage(x0, y, w, 1, line);
  }
}

void countdownFull() {
  nsFrame("COUNTDOWN");
  struct tm ti;
  long day;
  tft.setTextDatum(MC_DATUM);
  if (!nsTime(ti, day)) {
    tft.setTextColor(C_TEXT, C_CARD);
    tft.drawString("In attesa dell'ora", 120, 120, 4);
    tft.setTextDatum(TL_DATUM);
    return;
  }
  uint8_t v[3];
  const int n = cdValid(ti, v);
  if (n == 0) {
    tft.setTextColor(C_TEXT, C_CARD);
    tft.drawString("Nessun evento", 120, 110, 4);
    tft.setTextColor(C_DIM, C_CARD);
    tft.drawString("Aggiungilo dal web:", 120, 148, 2);
    tft.drawString("sezione Countdown", 120, 166, 2);
    tft.setTextDatum(TL_DATUM);
    return;
  }
  int pos = -1;
  for (int k = 0; k < n; k++)
    if (v[k] == cdCur) pos = k;
  if (pos < 0) { pos = 0; cdCur = v[0]; }
  const CdEvent& e = cfg.cd[cdCur];
  long target = 0;
  struct tm when = ti;
  const long days = cdDaysLeft(e, ti, &target, &when);
  const bool today = (days == 0);
  float fill = 1.0f - (float)days / 365.0f;
  if (fill < 0.03f) fill = 0.03f;
  if (today) fill = 1.0f;
  const int cx = 120, cy = 104, rIn = 52, rOut = 66;
  cdRing(cx, cy, rIn, rOut, fill, th->a1, th->a2, today);
  tft.setTextDatum(MC_DATUM);
  char b[24];
  if (today) {
    tft.setTextColor(c565(0xFFD54A), C_CARD);
    tft.drawString("OGGI!", cx, cy, 4);
    static const uint32_t CF[6] = {0xE8384F, 0x2D8CFF, 0x1FB65A, 0x9B5DE5, 0xFF8A1F, 0xFFC83D};
    uint32_t seed = (uint32_t)target * 2654435761u + 12345u;
    for (int p = 0; p < 34; p++) {                          // coriandoli
      seed = seed * 1664525u + 1013904223u;
      const int px = 14 + (int)((seed >> 8) % 212);
      seed = seed * 1664525u + 1013904223u;
      const int py = 40 + (int)((seed >> 8) % 134);
      const int dx = px - cx, dy = py - cy;
      if (dx * dx + dy * dy < 72 * 72) continue;
      const uint16_t cc = c565(CF[p % 6]);
      if (p & 1) tft.fillRect(px, py, 4, 4, cc);
      else tft.fillCircle(px, py, 2, cc);
    }
  } else {
    snprintf(b, sizeof b, "%ld", days);
    tft.setTextColor(C_TEXT, C_CARD);
    tft.drawString(b, cx, cy - 8, days >= 1000 ? 4 : 6);
    tft.setTextColor(C_DIM, C_CARD);
    tft.drawString(days == 1 ? "GIORNO" : "GIORNI", cx, cy + 28, 2);
  }
  tft.setTextColor(C_TEXT, C_CARD);
  const int nf = (tft.textWidth(e.name, 4) <= 212) ? 4 : 2;
  tft.drawString(e.name[0] ? e.name : "EVENTO", 120, 188, nf);
  char ds[32];
  snprintf(ds, sizeof ds, "%s %d %s %d", GIORNI[(target + 4) % 7], when.tm_mday, MESI[when.tm_mon], when.tm_year + 1900);
  tft.setTextColor(C_ACC, C_CARD);
  tft.drawString(ds, 120, 211, 2);
  tft.setTextDatum(TL_DATUM);
  nsDots(n, pos);
}

// icona del menu: anello che si riempie con un numero al centro
void iconCount(int cx, int cy) {
  const uint16_t tr = c565(mixRGB(th->bg, th->dim, 90));
  for (int a = 0; a < 360; a += 3) {
    const float r = a * 0.0174533f;
    const int x = cx + (int)lroundf(42.0f * sinf(r)), y = cy - (int)lroundf(42.0f * cosf(r));
    const uint16_t c = a <= 250 ? c565(mixRGB(th->a1, th->a2, (uint8_t)(a * 255 / 250))) : tr;
    tft.fillCircle(x, y, 5, c);
  }
  const float r = 250 * 0.0174533f;
  tft.fillCircle(cx + (int)lroundf(42.0f * sinf(r)), cy - (int)lroundf(42.0f * cosf(r)), 8, 0xFFFF);
  tft.setTextDatum(MC_DATUM);
  tft.setTextColor(C_TEXT, C_BG);
  tft.drawString("24", cx, cy - 2, 6);
  tft.setTextDatum(TL_DATUM);
}

// ------------------------------------------------------------ CITAZIONE -----
static int qtOff = 0;                    // 0 = citazione di oggi; tocco = avanti/indietro nell'elenco

void quoteStep(int d) { qtOff += d; }

void quoteFull() {
  nsFrame("CITAZIONE");
  struct tm ti;
  long day;
  nsTime(ti, day);
  tft.setSwapBytes(true);
  uint16_t lutM[16], lutT[16], lutA[16];
  nsLut(lutM, th->card, th->a2);
  nsLut(lutT, th->card, th->text);
  nsLut(lutA, th->card, th->a1);
  QGlyph g;
  const int mw = qr::glyph(QF_MARK, 0x201C, g) ? g.w : 30;
  qr::drawLine(QF_MARK, "\xE2\x80\x9C", 3, 16, 38, 208, lutM, mnRow, 0, (208 - mw) / 2);
  long i = (day + qtOff) % QUOTE_COUNT;
  if (i < 0) i += QUOTE_COUNT;
  char qt[200], qa[48];
  strncpy_P(qt, QUOTES[i].text, sizeof(qt) - 1);
  qt[sizeof(qt) - 1] = 0;
  strncpy_P(qa, QUOTES[i].author, sizeof(qa) - 1);
  qa[sizeof(qa) - 1] = 0;
  tft.drawFastHLine(100, 203, 40, c565(mixRGB(th->card, th->a2, 170)));
  qr::drawQuoteBody(qt, qa, 16, 70, 208, 158, lutT, lutA, mnRow);
}

// icona del menu: grandi virgolette
void iconQuote(int cx, int cy) {
  const uint16_t c1 = c565(th->a1), c2 = c565(th->a2);
  for (int k = 0; k < 2; k++) {
    const int x = cx - 24 + k * 44;
    const uint16_t c = k ? c2 : c1;
    tft.fillCircle(x, cy - 8, 17, c);
    tft.fillTriangle(x - 17, cy - 8, x + 17, cy - 8, x - 20, cy + 34, c);
    tft.fillCircle(x + 3, cy - 12, 5, C_BG);
  }
}

// ------------------------------------------------------------ NUMERI --------
static const uint32_t BALL_COL[5] = {0xE8384F, 0x2D8CFF, 0x1FB65A, 0x9B5DE5, 0xFF8A1F};
static const uint32_t JOLLY_COL = 0xFFC83D;
static int lkOff = 0;                    // 0 = oggi; tocco = giorni dopo/prima

void luckyStep(int d) { lkOff += d; }

static void drawClover(int cx, int cy) {
  const uint16_t g1 = c565(0x2ECC71), g2 = c565(0x1E9E52), gs = c565(0x178A44);
  tft.drawLine(cx + 1, cy + 3, cx + 5, cy + 9, gs);
  tft.drawLine(cx + 2, cy + 3, cx + 6, cy + 9, gs);
  const int o = 4;
  tft.fillCircle(cx - o + 1, cy - o + 1, 4, g1);
  tft.fillCircle(cx + o - 1, cy - o + 1, 4, g1);
  tft.fillCircle(cx - o + 1, cy + o - 1, 4, g1);
  tft.fillCircle(cx + o - 1, cy + o - 1, 4, g1);
  tft.fillCircle(cx, cy, 2, g2);
}

void luckyFull() {
  nsFrame("NUMERI");
  tft.setTextDatum(TL_DATUM);
  drawClover(120 + tft.textWidth("NUMERI", 4) / 2 + 14, 13);
  struct tm ti;
  long day;
  nsTime(ti, day);
  tft.setSwapBytes(true);
  // etichetta del giorno a sinistra del titolo
  char lb[16];
  if (lkOff == 0) snprintf(lb, sizeof lb, "oggi");
  else if (lkOff == 1) snprintf(lb, sizeof lb, "domani");
  else if (lkOff == -1) snprintf(lb, sizeof lb, "ieri");
  else snprintf(lb, sizeof lb, "%+d gg", lkOff);
  drawStr(lb, 6, 8, 2, 0, lkOff == 0 ? C_DIM : C_ACC, C_BG);

  uint8_t n[6];
  lucky::numbers(day + lkOff, n);
  static const uint8_t PX[5] = {58, 120, 182, 89, 151};
  static const uint8_t PY[5] = {66, 66, 66, 130, 130};
  tft.setTextDatum(MC_DATUM);
  char b[4];
  for (int i = 0; i < 5; i++) {
    lucky::drawBall(PX[i], PY[i], 27, BALL_COL[i], th->card, false, mnCol, mnRow);
    snprintf(b, sizeof b, "%d", n[i]);
    tft.setTextColor(c565(mixRGB(BALL_COL[i], 0x000000, 150)));
    tft.drawString(b, PX[i], PY[i] + 1, 4);
  }
  const uint16_t dc = c565(mixRGB(th->card, th->a1, 90));
  for (int x = 20; x < 220; x += 8) tft.drawFastHLine(x, 166, 4, dc);
  lucky::drawBall(178, 201, 24, JOLLY_COL, th->card, true, mnCol, mnRow);
  snprintf(b, sizeof b, "%d", n[5]);
  tft.setTextColor(c565(0x6B4A00));
  tft.drawString(b, 178, 202, 4);
  tft.setTextDatum(TL_DATUM);
  tft.setTextColor(c565(mixRGB(th->dim, th->text, 120)), C_CARD);
  tft.drawString("NUMERO", 20, 183, 2);
  tft.setTextColor(c565(JOLLY_COL), C_CARD);
  tft.drawString("JOLLY", 20, 201, 4);
}

// riga di pixel che salta lo sfondo: le palline restano "trasparenti" e non coprono cerchio e palline vicine
static void icRowSkipBg(int x, int y, int w, const uint16_t* px) {
  const uint16_t bg = C_BG;
  int i = 0;
  while (i < w) {
    while (i < w && px[i] == bg) i++;
    const int a = i;
    while (i < w && px[i] != bg) i++;
    if (i > a) tft.pushImage(x + a, y, i - a, 1, (uint16_t*)(px + a));
  }
}

// icona del menu: tre palline numerate
void iconLucky(int cx, int cy) {
  tft.setSwapBytes(true);
  static const int8_t PX[3] = {-27, 27, 0}, PY[3] = {-20, -20, 22};
  static const uint8_t NUM[3] = {7, 21, 13};
  tft.setTextDatum(MC_DATUM);
  for (int i = 0; i < 3; i++) {
    lucky::drawBall(cx + PX[i], cy + PY[i], 24, BALL_COL[i], th->bg, false, mnCol, icRowSkipBg);
    char b[4];
    snprintf(b, sizeof b, "%d", NUM[i]);
    tft.setTextColor(c565(mixRGB(BALL_COL[i], 0x000000, 150)));
    tft.drawString(b, cx + PX[i], cy + PY[i] + 1, 4);
  }
  tft.setTextDatum(TL_DATUM);
}

// ------------------------------------------------------------ POST-IT -------
enum EmoKind : uint8_t { EM_NONE, EM_SMILE, EM_WINK, EM_GRIN, EM_SAD, EM_TONGUE, EM_SURPRISE, EM_HEART, EM_COOL, EM_CRY, EM_HAPPY };

struct EmoCode {
  const char* code;
  uint8_t kind;
};
static const EmoCode EMO_CODES[] = {
    {":)", EM_SMILE},  {":-)", EM_SMILE}, {";)", EM_WINK},     {";-)", EM_WINK},     {":D", EM_GRIN},     {":-D", EM_GRIN},
    {":(", EM_SAD},    {":-(", EM_SAD},   {":P", EM_TONGUE},   {":p", EM_TONGUE},    {":-P", EM_TONGUE},  {":-p", EM_TONGUE},
    {":O", EM_SURPRISE}, {":o", EM_SURPRISE}, {":-O", EM_SURPRISE}, {":-o", EM_SURPRISE}, {"<3", EM_HEART}, {"8)", EM_COOL},
    {"8-)", EM_COOL},  {"B)", EM_COOL},   {"B-)", EM_COOL},    {":'(", EM_CRY},      {"^_^", EM_HAPPY},
};

static inline bool isAlnumC(char c) { return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z'); }

// riconosce un'emoticon alla posizione i del testo; ritorna il tipo (0 = nessuna) e la lunghezza
static uint8_t emoMatch(const char* s, size_t i, size_t& len) {
  uint8_t best = 0;
  len = 0;
  for (size_t k = 0; k < sizeof(EMO_CODES) / sizeof(EMO_CODES[0]); k++) {
    const char* c = EMO_CODES[k].code;
    const size_t n = strlen(c);
    if (n <= len || strncmp(s + i, c, n) != 0) continue;
    if (isAlnumC(c[0]) && i > 0 && isAlnumC(s[i - 1])) continue;       // "8)" e "B)" solo se isolati
    if (isAlnumC(c[n - 1]) && isAlnumC(s[i + n])) continue;           // ":D" in ":Domani" non e' un sorriso
    best = EMO_CODES[k].kind;
    len = n;
  }
  return best;
}

struct NoteTok {
  uint8_t emo;  // 0 = carattere normale
  char ch;
  uint8_t w;    // larghezza in pixel
};
struct NoteLine {
  uint8_t a, b;  // token [a, b)
  uint16_t w;
};

static const uint8_t NT_MAXTOK = 44;

static void noteEyes(int cx, int cy, int r, int sep, int er, uint16_t c) {
  tft.fillCircle(cx - sep, cy - r / 4, er, c);
  tft.fillCircle(cx + sep, cy - r / 4, er, c);
}

// arco della bocca: curve > 0 sorriso, curve < 0 smorfia triste
static void noteMouth(int cx, int cy, int w, int curve, int thick, uint16_t c) {
  for (int dx = -w; dx <= w; dx++) {
    const float u = (float)dx / (float)w;
    const int y = cy + (int)lroundf((float)curve * (1.0f - u * u));
    tft.fillRect(cx + dx, y - (curve < 0 ? 0 : 0), thick, thick, c);
  }
}

static void drawEmoticon(int cx, int cy, int r, uint8_t kind) {
  const uint16_t ink = c565(0x4A2F00), face = c565(0xFFC83D), white = c565(0xFFFFFF);
  const int thk = r >= 9 ? 2 : 1;
  if (kind == EM_HEART) {
    const uint16_t red = c565(0xE5384F);
    const int lr = r * 5 / 9;
    tft.fillCircle(cx - lr + 1, cy - r / 4, lr, red);
    tft.fillCircle(cx + lr - 1, cy - r / 4, lr, red);
    tft.fillTriangle(cx - r + 1, cy - r / 8, cx + r - 1, cy - r / 8, cx, cy + r, red);
    tft.fillCircle(cx - lr, cy - r / 3, r / 6 + 1, c565(0xFF9AA8));
    return;
  }
  tft.fillCircle(cx, cy, r, ink);
  tft.fillCircle(cx, cy, r - 1, face);
  const int sep = r / 3 + 1, er = r >= 9 ? 2 : 1;
  const int my = cy + r / 3;
  switch (kind) {
    case EM_SMILE:
      noteEyes(cx, cy, r, sep, er, ink);
      noteMouth(cx, my - 1, r / 2 + 1, r / 4 + 1, thk, ink);
      break;
    case EM_WINK:
      tft.fillCircle(cx - sep, cy - r / 4, er, ink);
      tft.drawFastHLine(cx + sep - er - 1, cy - r / 4, 2 * er + 3, ink);
      if (thk > 1) tft.drawFastHLine(cx + sep - er - 1, cy - r / 4 + 1, 2 * er + 3, ink);
      noteMouth(cx, my - 1, r / 2 + 1, r / 4 + 1, thk, ink);
      break;
    case EM_GRIN: {
      noteEyes(cx, cy, r, sep, er, ink);
      const int w = r / 2 + 2, h = r / 2 + 2;
      for (int y = 0; y <= h; y++) {
        const int hw = (int)lroundf((float)w * sqrtf(1.0f - (float)(y * y) / (float)(h * h + 1)));
        tft.drawFastHLine(cx - hw, my - 2 + y, 2 * hw + 1, y < 2 ? white : ink);
      }
      break;
    }
    case EM_SAD:
      noteEyes(cx, cy, r, sep, er, ink);
      noteMouth(cx, my + r / 4 + 1, r / 2, -(r / 4 + 1), thk, ink);
      // per la smorfia triste le estremita' stanno piu' in basso del centro
      break;
    case EM_TONGUE:
      noteEyes(cx, cy, r, sep, er, ink);
      tft.fillRect(cx - r / 2, my, r + 1, thk, ink);
      tft.fillRoundRect(cx, my, r / 2 + 2, r / 2 + 2, 2, c565(0xFF6F91));
      tft.drawFastVLine(cx + r / 4, my + 1, r / 3, ink);
      break;
    case EM_SURPRISE:
      tft.fillCircle(cx - sep, cy - r / 4, er + 1, white);
      tft.fillCircle(cx + sep, cy - r / 4, er + 1, white);
      tft.fillCircle(cx - sep, cy - r / 4, er > 1 ? 1 : 0, ink);
      tft.fillCircle(cx + sep, cy - r / 4, er > 1 ? 1 : 0, ink);
      tft.fillCircle(cx, my + 1, r / 4 + 1, ink);
      break;
    case EM_COOL:
      tft.fillRoundRect(cx - r + 2, cy - r / 3, r - 2, r / 2 + 1, 2, ink);
      tft.fillRoundRect(cx + 1, cy - r / 3, r - 2, r / 2 + 1, 2, ink);
      tft.drawFastHLine(cx - 2, cy - r / 3 + 1, 4, ink);
      tft.drawFastHLine(cx - r + 3, cy - r / 3 + 1, 2, white);
      noteMouth(cx, my, r / 2 + 1, r / 4 + 1, thk, ink);
      break;
    case EM_CRY:
      noteEyes(cx, cy, r, sep, er, ink);
      noteMouth(cx, my + r / 4 + 1, r / 2, -(r / 4 + 1), thk, ink);
      tft.drawFastVLine(cx - sep - 1, cy - r / 4 + er + 1, r / 2, c565(0x2D8CFF));
      tft.drawFastVLine(cx + sep + 1, cy - r / 4 + er + 1, r / 2, c565(0x2D8CFF));
      break;
    case EM_HAPPY: {
      for (int k = -1; k <= 1; k += 2) {
        const int ex = cx + k * sep;
        tft.drawLine(ex - er - 1, cy - r / 4 + er, ex, cy - r / 4 - er, ink);
        tft.drawLine(ex, cy - r / 4 - er, ex + er + 1, cy - r / 4 + er, ink);
      }
      noteMouth(cx, my - 1, r / 2 + 1, r / 4 + 1, thk, ink);
      break;
    }
    default: break;
  }
}

// divide il testo in token (caratteri ed emoticon); ritorna quanti
static int noteTokenize(const char* s, NoteTok* t, int font, int emoW) {
  int n = 0;
  char b[2] = {0, 0};
  for (size_t i = 0; s[i] && n < NT_MAXTOK;) {
    size_t len = 0;
    const uint8_t k = emoMatch(s, i, len);
    if (k) {
      t[n].emo = k;
      t[n].ch = 0;
      t[n].w = (uint8_t)emoW;
      n++;
      i += len;
    } else {
      b[0] = s[i];
      t[n].emo = 0;
      t[n].ch = s[i];
      t[n].w = (uint8_t)tft.textWidth(b, font);
      n++;
      i++;
    }
  }
  return n;
}

// va a capo (alle parole, o dopo un'emoticon; se una parola e' troppo lunga la spezza); ritorna il numero di righe o -1
static int noteLayout(const NoteTok* t, int n, int maxW, NoteLine* L, int maxL) {
  int nl = 0, a = 0, cw = 0, brk = -1;
  for (int i = 0; i < n; i++) {
    if (t[i].ch == ' ' && cw == 0 && !t[i].emo) {  // niente spazi a inizio riga
      a = i + 1;
      continue;
    }
    if (cw + t[i].w > maxW && i > a) {
      const int b = (brk > a) ? brk : i;
      if (nl >= maxL) return -1;
      L[nl].a = (uint8_t)a;
      L[nl].b = (uint8_t)b;
      nl++;
      a = b;
      while (a < i && t[a].ch == ' ' && !t[a].emo) a++;
      cw = 0;
      for (int j = a; j < i; j++) cw += t[j].w;
      brk = -1;
    }
    cw += t[i].w;
    if ((t[i].ch == ' ' && !t[i].emo) || t[i].emo) brk = i + 1;
  }
  if (a < n) {
    if (nl >= maxL) return -1;
    L[nl].a = (uint8_t)a;
    L[nl].b = (uint8_t)n;
    nl++;
  }
  for (int k = 0; k < nl; k++) {  // larghezza senza gli spazi finali
    int b = L[k].b, w = 0;
    while (b > L[k].a && t[b - 1].ch == ' ' && !t[b - 1].emo) b--;
    L[k].b = (uint8_t)b;
    for (int j = L[k].a; j < b; j++) w += t[j].w;
    L[k].w = (uint16_t)w;
  }
  return nl;
}


static uint8_t ntCur = 0;

static int ntValid(uint8_t* idx) {
  int n = 0;
  for (uint8_t i = 0; i < 3; i++)
    if (cfg.nt[i].on && cfg.nt[i].text[0]) idx[n++] = i;
  return n;
}

void noteStep(int d) {
  uint8_t v[3];
  const int n = ntValid(v);
  if (n < 2) return;
  int pos = 0;
  for (int k = 0; k < n; k++)
    if (v[k] == ntCur) pos = k;
  ntCur = v[(pos + d + n) % n];
}

void noteFull() {
  const uint16_t bg = C_BG;
  tft.fillScreen(bg);
  uint8_t v[3];
  const int na = ntValid(v);
  int pos = -1;
  for (int k = 0; k < na; k++)
    if (v[k] == ntCur) pos = k;
  if (na > 0 && pos < 0) { pos = 0; ntCur = v[0]; }
  const int idx = na > 0 ? ntCur : 0;
  static const uint32_t PAPER[3] = {0xFFE45E, 0xFFA8C8, 0xA9EFA4};
  const uint32_t pr = PAPER[idx];
  const uint16_t paper = c565(pr), ink = c565(0x23201A);

  // il foglio con l'angolo in basso a destra piegato
  tft.fillRoundRect(10, 12, 220, 214, 6, paper);
  tft.fillRect(10, 12, 220, 22, c565(mixRGB(pr, 0xFFFFFF, 70)));
  tft.drawFastHLine(10, 34, 220, c565(mixRGB(pr, 0x000000, 40)));
  tft.fillTriangle(230, 196, 230, 226, 200, 226, bg);
  tft.fillTriangle(230, 196, 200, 226, 200, 196, c565(mixRGB(pr, 0x000000, 90)));
  tft.fillCircle(120, 23, 7, c565(0x7A1222));                // puntina
  tft.fillCircle(119, 22, 6, c565(0xE5384F));
  tft.fillCircle(117, 20, 2, c565(0xFFB0BA));

  const char* txt = na > 0 ? cfg.nt[idx].text : "Scrivi una nota dal web :)";
  NoteTok tok[NT_MAXTOK];
  NoteLine ln[8];
  int font = 4, lh = 30, emoR = 11, nl, n;
  n = noteTokenize(txt, tok, 4, 25);
  nl = noteLayout(tok, n, 190, ln, 5);
  if (nl < 0) {
    font = 2;
    lh = 20;
    emoR = 7;
    n = noteTokenize(txt, tok, 2, 17);
    nl = noteLayout(tok, n, 192, ln, 8);
    if (nl < 0) nl = 8;
  }
  const int top = 40 + (150 - nl * lh) / 2;
  tft.setTextDatum(TL_DATUM);
  tft.setTextColor(ink, paper);
  char b[2] = {0, 0};
  for (int k = 0; k < nl; k++) {
    int x = 120 - ln[k].w / 2;
    const int y = top + k * lh;
    for (int j = ln[k].a; j < ln[k].b; j++) {
      if (tok[j].emo) {
        drawEmoticon(x + tok[j].w / 2, y + lh / 2 - 1, emoR, tok[j].emo);
      } else {
        b[0] = tok[j].ch;
        tft.drawString(b, x, y + (lh - (font == 4 ? 26 : 16)) / 2, font);
      }
      x += tok[j].w;
    }
  }
  if (na > 1)
    for (int i = 0; i < na; i++) tft.fillCircle(120 - (na - 1) * 7 + i * 14, 233, 3, i == pos ? C_TEXT : c565(mixRGB(th->bg, th->dim, 120)));
}

// icona del menu: foglietto giallo con puntina e sorriso
void iconNote(int cx, int cy) {
  const uint16_t paper = c565(0xFFE45E);
  tft.fillRoundRect(cx - 44, cy - 44, 88, 88, 6, paper);
  tft.fillRect(cx - 44, cy - 44, 88, 16, c565(mixRGB(0xFFE45E, 0xFFFFFF, 70)));
  tft.fillTriangle(cx + 44, cy + 20, cx + 44, cy + 44, cx + 20, cy + 44, C_BG);
  tft.fillTriangle(cx + 44, cy + 20, cx + 20, cy + 44, cx + 20, cy + 20, c565(mixRGB(0xFFE45E, 0x000000, 90)));
  tft.fillCircle(cx, cy - 36, 6, c565(0xE5384F));
  tft.fillCircle(cx - 2, cy - 38, 2, c565(0xFFB0BA));
  drawEmoticon(cx - 2, cy + 6, 22, EM_SMILE);
}

// ------------------------------------------------------------ BIBIGOTCHI -----
// Bibi, un barboncino nero pixel-art: cambia umore in base ai dati del firmware (meteo, aria, UV, pollini,
// notte, cripto, ora del giorno, feste). Col tocco avanti/indietro si scorrono i suoi stati attuali.
struct BibiEntry {
  bibi::State st;
  bibi::Sky sky;
  uint8_t variant;
  char cap[36];
  char sub[36];
};
static const int BB_MAX = 16;
static BibiEntry bbList[BB_MAX];
static int bbN = 0, bbIdx = 0;
static uint16_t bbFrame = 0;
static uint32_t bbNextFrame = 0;

static uint16_t bbCol(uint8_t r, uint8_t g, uint8_t b) { return RGB565(r, g, b); }
static void bbRow(int x, int y, int w, const uint16_t* px) { tft.pushImage(x, y, w, 1, (uint16_t*)px); }
static void bbRect(int x, int y, int w, int h, uint16_t c) { tft.fillRect(x, y, w, h, c); }

static void bbAdd(bibi::State st, bibi::Sky sky, uint8_t var, const char* cap, const char* sub) {
  if (bbN >= BB_MAX) return;
  BibiEntry& e = bbList[bbN++];
  e.st = st;
  e.sky = sky;
  e.variant = var;
  snprintf(e.cap, sizeof e.cap, "%s", cap);
  snprintf(e.sub, sizeof e.sub, "%s", sub);
}

// feste fisse (giorno, mese, nome)
static const char* bbHoliday(const struct tm& t) {
  static const struct { uint8_t d, m; const char* n; } H[] = {
    {1, 1, "Capodanno"}, {6, 1, "Epifania"}, {25, 4, "Liberazione"}, {1, 5, "Festa del lavoro"},
    {2, 6, "Festa della Repubblica"}, {15, 8, "Ferragosto"}, {1, 11, "Ognissanti"}, {8, 12, "Immacolata"},
    {25, 12, "Natale"}, {26, 12, "Santo Stefano"}, {31, 12, "San Silvestro"}};
  for (unsigned i = 0; i < sizeof(H) / sizeof(H[0]); i++)
    if (H[i].d == t.tm_mday && H[i].m == t.tm_mon + 1) return H[i].n;
  return nullptr;
}

// costruisce l'elenco degli stati attuali di Bibi, dal piu' importante al meno
static void bbBuild() {
  using namespace bibi;
  bbN = 0;
  const time_t now = time(nullptr);
  const bool tOk = now > 1700000000;
  struct tm ti;
  if (tOk) localtime_r(&now, &ti);
  else memset(&ti, 0, sizeof ti);
  const int hour = tOk ? ti.tm_hour : 12;
  const bool wxOk = W.valid;
  const int code = wxOk ? W.code : 0;
  const float temp = wxOk ? W.t : 20.0f;
  const bool night = nightActive() || (wxOk ? !W.day : (hour >= 22 || hour < 7));
  const bool storm = wxOk && code >= 95;
  const bool rainy = wxOk && ((code >= 51 && code <= 67) || (code >= 80 && code <= 82));
  const bool snowy = wxOk && ((code >= 71 && code <= 77) || code == 85 || code == 86);
  const bool aFresh = A.valid && (!A.upd || !tOk || (now - A.upd) < 3 * 3600);
  const bool badAir = aFresh && A.aqi >= 60;
  uint8_t polLv = 0;
  if (aFresh && A.hasPollen) {
    const uint8_t a = pollenLevel(A.pGrass, 0), b = pollenLevel(A.pOlive, 1), c = pollenLevel(A.pBirch, 2);
    polLv = a > b ? (a > c ? a : c) : (b > c ? b : c);
  }
  const bool strongUv = aFresh && A.uv >= 8.0f;

  // cripto: variazione piu' forte tra le monete caricate di recente (periodo del grafico)
  float bestChg = 0;
  const char* bestSym = "";
  xSemaphoreTake(mtx, portMAX_DELAY);
  for (int i = 0; i < CR_COUNT; i++) {
    const CoinData& d = CD[i];
    if (!d.valid || d.n < 2 || d.o[0] <= 0 || (millis() - d.tryAt) > 3UL * 3600UL * 1000UL) continue;
    const float chg = (d.c[d.n - 1] - d.o[0]) / d.o[0] * 100.0f;
    if (fabsf(chg) > fabsf(bestChg)) { bestChg = chg; bestSym = COINS[i].sym; }
  }
  xSemaphoreGive(mtx);
  const char* holiday = tOk ? bbHoliday(ti) : nullptr;

  char cap[40], sub[40], wsub[40];
  wsub[0] = 0;
  if (wxOk) snprintf(wsub, sizeof wsub, "%d C - %s", (int)lroundf(temp), rainy ? "pioggia" : snowy ? "neve" : storm ? "temporale" : "meteo");

  if (storm) bbAdd(ST_STORM, SKY_RAIN, 0, "Che paura, un temporale!", wsub);
  if (night) bbAdd(ST_SLEEP, SKY_NIGHT, 0, "Zzz... Bibi dorme", "buonanotte");
  if (holiday) {
    snprintf(cap, sizeof cap, "Oggi: %.14s!", holiday);
    bbAdd(ST_PARTY, SKY_PARTY, 0, cap, "Bibi festeggia!");
  }
  if (bestChg <= -5.0f) {
    snprintf(cap, sizeof cap, "%s crolla: %.1f%%", bestSym, bestChg);
    bbAdd(ST_CRASH, SKY_CRASH, 0, cap, "le cripto in picchiata");
  } else if (bestChg >= 5.0f) {
    snprintf(cap, sizeof cap, "%s vola: +%.1f%%", bestSym, bestChg);
    bbAdd(ST_PUMP, SKY_PUMP, 0, cap, "le cripto salgono!");
  }
  if (badAir) {
    snprintf(sub, sizeof sub, "indice EAQI %d", (int)lroundf(A.aqi));
    bbAdd(ST_MASK, SKY_SMOG, 0, "Aria pessima: mascherina!", sub);
  }
  if (polLv >= 3) {
    const uint8_t lg = pollenLevel(A.pGrass, 0), lo = pollenLevel(A.pOlive, 1), lb = pollenLevel(A.pBirch, 2);
    const char* who = (lg >= lo && lg >= lb) ? "graminacee" : (lo >= lb ? "olivo" : "betulla");
    snprintf(sub, sizeof sub, "%s: %s", who, polLv >= 4 ? "molto alti" : "alti");
    bbAdd(ST_SNEEZE, SKY_DAY, 0, "Etciu'! Che pollini!", sub);
  }
  if (rainy) bbAdd(ST_RAIN, SKY_RAIN, 0, "Piove: ecco l'ombrello!", wsub);
  if (snowy) bbAdd(ST_SNOW, SKY_SNOW, 0, "Nevica! Che freddo!", wsub);
  if (wxOk && temp >= 30.0f) bbAdd(ST_HOT, SKY_DAY, 0, "Che caldo! Un ghiacciolo?", wsub);
  if (wxOk && temp <= 3.0f) bbAdd(ST_COLD, SKY_CLOUD, 0, "Brrr, che freddo!", wsub);
  if (strongUv) {
    snprintf(sub, sizeof sub, "indice UV %.0f", A.uv);
    bbAdd(ST_UV, SKY_DAY, 0, "UV alto: crema e cappello!", sub);
  }
  const Sky calm = night ? SKY_NIGHT : ((wxOk && (code == 3 || code == 45 || code == 48)) ? SKY_CLOUD : SKY_DAY);
  if (!night && hour >= 7 && hour < 10) bbAdd(ST_COFFEE, calm, 0, "Buongiorno! Un caffe'?", wsub);
  if (!night && ((hour == 12 || hour == 13) || (hour >= 19 && hour < 21))) bbAdd(ST_FOOD, calm, 0, "E' ora della pappa!", wsub);
  // gli umori di tutti i giorni
  static const char* const HC[4] = {"Bau! Tutto bene!", "Ciao, amico!", "Balliamo con Bibi!", "Ti voglio bene!"};
  for (uint8_t v = 0; v < 4; v++) bbAdd(ST_HAPPY, calm, v, HC[v], wsub);
  if (bbIdx >= bbN) bbIdx = 0;
}

static void bbDrawFrame() {
  const BibiEntry& e = bbList[bbIdx];
  const bibi::Scene sc = {e.st, e.sky, e.variant};
  tft.setSwapBytes(true);
  bibi::drawFrame(sc, bbFrame, th->bg, bbCol, bbRow, 8, 35);
}

void bibiStep(int d) {
  bbBuild();
  if (bbN > 0) bbIdx = (bbIdx + d + bbN) % bbN;
}

void bibiFull() {
  bbBuild();
  tft.fillScreen(C_BG);
  drawStr("BIBIGOTCHI", 120, 3, 4, 1, C_ACC, C_BG);
  char b[12];
  snprintf(b, sizeof b, "%d/%d", bbIdx + 1, bbN);
  drawStr(b, 236, 8, 2, 2, C_DIM, C_BG);
  bbFrame = 0;
  bbDrawFrame();
  const BibiEntry& e = bbList[bbIdx];
  tft.setTextDatum(MC_DATUM);
  tft.setTextColor(C_TEXT, C_BG);
  const int f = (tft.textWidth(e.cap, 4) <= 226) ? 4 : 2;
  tft.drawString(e.cap, 120, 212, f);
  tft.setTextColor(C_DIM, C_BG);
  tft.drawString(e.sub, 120, 231, 2);
  tft.setTextDatum(TL_DATUM);
  bbNextFrame = millis() + 120;
}

void bibiTick() {
  const uint32_t ms = millis();
  if ((int32_t)(ms - bbNextFrame) < 0) return;
  bbNextFrame = ms + 120;
  bbFrame++;
  bbDrawFrame();
}

// icona del menu: il viso di Bibi
void iconBibi(int cx, int cy) {
  tft.setSwapBytes(true);
  bibi::portrait(th->bg, bbCol, bbRect, cx, cy);
}

// ------------------------------------------------------------ FOTO ----------
// Foto JPEG 240x240 salvate nella memoria interna (LittleFS) dall'interfaccia web e mostrate a giro.
static const int PH_MAX = 20;
static const size_t PH_MAX_BYTES = 40 * 1024;
static uint8_t phSlots[PH_MAX];
static int phN = 0, phPos = 0;
static uint32_t phRev = 1, phSeen = 0, phSwitchAt = 0;

static void phPath(char* out, size_t n, int slot) { snprintf(out, n, "/f%d.jpg", slot); }

void phScan() {
  phN = 0;
  if (fsOk) {
    char p[16];
    for (int i = 0; i < PH_MAX; i++) {
      phPath(p, sizeof p, i);
      if (LittleFS.exists(p)) phSlots[phN++] = (uint8_t)i;
    }
  }
  if (phPos >= phN) phPos = 0;
}

static int phRead(void* ctx, uint8_t* buf, int len) { return (int)((File*)ctx)->read(buf, (size_t)len); }
static void phOut(void*, int x, int y, int w, int h, uint16_t* px) {
  if (y >= 240) return;
  tft.pushImage(x, y, w, h, px);
}

// decodifica la foto dal file e la scrive sul display (stesso decoder dell'altro progetto: colori fedeli)
static bool phDraw(int slot) {
  char p[16];
  phPath(p, sizeof p, slot);
  File f = LittleFS.open(p, "r");
  if (!f) return false;
  JpegDecoder* dec = new (std::nothrow) JpegDecoder(phRead, &f);
  if (!dec) { f.close(); return false; }
  bool ok = false;
  tft.setSwapBytes(true);
  if (dec->begin() == JpegDecoder::OK) {
    if (dec->width() < 240 || dec->height() < 240) tft.fillScreen(0);
    ok = (dec->decode(phOut, nullptr, false) == JpegDecoder::OK);
  }
  delete dec;
  f.close();
  return ok;
}

void phStep(int d) {
  if (phN > 0) phPos = (phPos + d + phN) % phN;
  phSwitchAt = millis();
}

void photoFull() {
  tft.fillScreen(C_BG);
  tft.setTextDatum(TL_DATUM);
  phSeen = phRev;
  phSwitchAt = millis();
  if (!fsOk) {
    drawStr("Memoria foto", 120, 90, 4, 1, C_ERR, C_BG);
    drawStr("non disponibile", 120, 124, 4, 1, C_ERR, C_BG);
    return;
  }
  if (phN == 0) {
    drawStr("Nessuna foto", 120, 52, 4, 1, C_TEXT, C_BG);
    drawStr("Caricale dal browser", 120, 100, 2, 1, C_DIM, C_BG);
    drawStr("aprendo l'indirizzo", 120, 120, 2, 1, C_DIM, C_BG);
    drawStr(WiFi.status() == WL_CONNECTED ? WiFi.localIP().toString() : String("nmtv.local"), 120, 148, 4, 1, C_ACC, C_BG);
    drawStr("sezione Foto", 120, 190, 2, 1, C_DIM, C_BG);
    return;
  }
  for (int k = 0; k < phN; k++) {
    if (phDraw(phSlots[phPos])) return;
    phPos = (phPos + 1) % phN;
  }
  tft.fillScreen(C_BG);
  drawStr("Foto non leggibile", 120, 104, 4, 1, C_ERR, C_BG);
}

void photoTick() {
  if (phRev != phSeen) {            // foto aggiunta o eliminata dal web mentre e' aperta
    needFull = true;
    return;
  }
  if (phN > 1 && millis() - phSwitchAt >= (uint32_t)cfg.pSec * 1000UL) {
    phStep(1);
    needFull = true;
  }
}

// icona del menu: cornice con montagne e sole
void iconPhoto(int cx, int cy) {
  tft.fillRoundRect(cx - 52, cy - 40, 104, 80, 8, RGB565(40, 90, 160));
  tft.fillCircle(cx + 26, cy - 18, 9, RGB565(255, 210, 70));
  tft.fillTriangle(cx - 52, cy + 40, cx - 20, cy - 8, cx + 14, cy + 40, RGB565(30, 150, 100));
  tft.fillTriangle(cx - 6, cy + 40, cx + 24, cy + 6, cx + 52, cy + 40, RGB565(20, 105, 75));
  tft.drawRoundRect(cx - 52, cy - 40, 104, 80, 8, C_TEXT);
  tft.drawRoundRect(cx - 51, cy - 39, 102, 78, 7, C_TEXT);
}

// ------------------------------------------------------------ QUADRANTI ------
// Quattro orologi: 0 Semplice, 1 Analogico, 2 Flip, 3 Matrix.

// --- 0: Semplice (ora grande, data, icona meteo e temperatura) ---
static int clk1Day = -1;

static void clk1Weather() {
  tft.fillRect(0, 90, 240, 150, C_BG);
  if (!W.valid) {
    drawStr("In attesa dei dati", 120, 150, 4, 1, C_DIM, C_BG);
    return;
  }
  drawIcon(58, 162, iconFor(W.code), W.day, 1.1f, C_BG);
  const int tv = (int)lroundf(W.t);
  const bool neg = tv < 0;
  const String ts = String(abs(tv));
  const int tw = tft.textWidth(ts, 6);
  const int total = tw + (neg ? 20 : 0);
  int x0 = 122;
  if (x0 + total + 34 > 238) x0 = 238 - 34 - total;
  const int y0 = 138;
  tft.setTextColor(C_TEXT, C_BG);
  tft.setTextDatum(TL_DATUM);
  if (neg) tft.fillRect(x0, y0 + 34, 14, 7, C_TEXT);
  tft.drawString(ts, x0 + (neg ? 20 : 0), y0, 6);
  const int xe = x0 + total + 4;
  tft.drawCircle(xe + 5, y0 + 8, 4, C_TEXT);
  tft.drawCircle(xe + 5, y0 + 8, 3, C_TEXT);
  drawStr("C", xe + 14, y0 + 2, 4, 0, C_TEXT, C_BG);
}

void clk1Full() {
  tft.fillScreen(C_BG);
  struct tm t;
  const bool ok = getTm(t);
  lastSec = ok ? t.tm_sec : -1;
  clk1Day = ok ? t.tm_mday : -1;
  drawDate(ok ? &t : nullptr);
  drawClock(ok ? &t : nullptr);
  drawSecBar(ok ? &t : nullptr);
  clk1Weather();
}

void clk1Tick(bool dataChanged) {
  struct tm t;
  if (getTm(t) && t.tm_sec != lastSec) {
    if (lastSec == -1 || t.tm_mday != clk1Day) {
      drawDate(&t);
      clk1Day = t.tm_mday;
    }
    lastSec = t.tm_sec;
    drawClock(&t);
    drawSecBar(&t);
  }
  if (dataChanged) clk1Weather();
}

// --- 1: Analogico ---
static const int AX = 120, AY = 112, AR = 104;
static int anaSec = -1, anaMin = -1, anaHour = -1, anaDay = -1;
static float anaSA = 0, anaMA = 0, anaHA = 0;

static void anaHand(float deg, int len, int tail, int w, uint16_t col) {
  const float a = deg * 0.0174533f;
  const float dx = sinf(a), dy = -cosf(a);
  const int tx = AX + (int)lroundf(dx * len), ty = AY + (int)lroundf(dy * len);
  const int bx = (int)lroundf(-dy * w * 0.5f), by = (int)lroundf(dx * w * 0.5f);
  tft.fillTriangle(AX + bx, AY + by, AX - bx, AY - by, tx, ty, col);
  if (tail > 0) {
    const int hx = AX - (int)lroundf(dx * tail), hy = AY - (int)lroundf(dy * tail);
    tft.fillTriangle(AX + bx, AY + by, AX - bx, AY - by, hx, hy, col);
  }
}

static void anaDate(const struct tm* t) {
  tft.fillRect(0, 220, 240, 20, C_BG);
  if (!t) {
    drawStr("Sincronizzo l'ora...", 120, 220, 2, 1, C_DIM, C_BG);
    return;
  }
  char b[40];
  snprintf(b, sizeof b, "%s %d %s %d", GIORNI[t->tm_wday], t->tm_mday, MESI[t->tm_mon], t->tm_year + 1900);
  drawStr(b, 120, 220, 2, 1, C_ACC2, C_BG);
}

void anaTick() {
  struct tm t;
  if (!getTm(t)) return;
  if (t.tm_sec == anaSec) return;
  if (t.tm_mday != anaDay) {
    anaDate(&t);
    anaDay = t.tm_mday;
  }
  const bool minCh = (t.tm_min != anaMin || t.tm_hour != anaHour);
  if (anaSec >= 0) anaHand(anaSA, 84, 16, 2, C_CARD);        // cancella la lancetta dei secondi
  if (minCh && anaMin >= 0) {
    anaHand(anaHA, 52, 0, 7, C_CARD);
    anaHand(anaMA, 78, 0, 5, C_CARD);
  }
  anaHA = (float)((t.tm_hour % 12) * 30) + t.tm_min * 0.5f;
  anaMA = (float)t.tm_min * 6.0f;
  anaSA = (float)t.tm_sec * 6.0f;
  anaHand(anaHA, 52, 0, 7, C_TEXT);
  anaHand(anaMA, 78, 0, 5, C_ACC);
  anaHand(anaSA, 84, 16, 2, C_ACC2);
  tft.fillCircle(AX, AY, 6, C_ACC2);
  tft.fillCircle(AX, AY, 2, C_CARD);
  anaSec = t.tm_sec;
  anaMin = t.tm_min;
  anaHour = t.tm_hour;
}

void anaFull() {
  tft.fillScreen(C_BG);
  tft.fillCircle(AX, AY, AR, C_CARD);
  tft.drawCircle(AX, AY, AR, C_ACC);
  tft.drawCircle(AX, AY, AR - 1, C_ACC);
  for (int i = 0; i < 60; i++) {
    const float a = i * 6.0f * 0.0174533f;
    const float dx = sinf(a), dy = -cosf(a);
    if (i % 5 == 0) {
      const int x1 = AX + (int)lroundf(dx * 88), y1 = AY + (int)lroundf(dy * 88);
      const int x2 = AX + (int)lroundf(dx * 100), y2 = AY + (int)lroundf(dy * 100);
      tft.drawLine(x1, y1, x2, y2, C_TEXT);
      tft.drawLine(x1 + 1, y1, x2 + 1, y2, C_TEXT);
      tft.drawLine(x1, y1 + 1, x2, y2 + 1, C_TEXT);
    } else {
      tft.drawLine(AX + (int)lroundf(dx * 96), AY + (int)lroundf(dy * 96),
                   AX + (int)lroundf(dx * 100), AY + (int)lroundf(dy * 100), C_DIM);
    }
  }
  anaSec = anaMin = anaHour = anaDay = -1;
  struct tm t;
  if (!getTm(t)) anaDate(nullptr);
  anaTick();
}

// --- 2: Flip (cartellini che si girano) ---
static int8_t flipDig[6];
static bool flipNoTime = false;

static void flipRect(int i, int& x, int& y, int& w, int& h) {
  static const int16_t HX[4] = {12, 66, 124, 178};
  if (i < 4) { x = HX[i]; y = 44; w = 50; h = 84; }
  else       { x = (i == 4) ? 84 : 122; y = 148; w = 34; h = 56; }
}

// d: cifra 0..9, -2 = cartellino vuoto; blank = fotogramma intermedio del "giro"
static void flipDraw(int i, int d, bool blank) {
  int x, y, w, h;
  flipRect(i, x, y, w, h);
  const uint16_t shade = c565(mixRGB(th->card, th->bg, 150));
  const uint16_t edge = c565(mixRGB(th->card, th->a1, 110));
  tft.fillRoundRect(x, y, w, h, 8, blank ? shade : C_CARD);
  tft.drawRoundRect(x, y, w, h, 8, edge);
  if (!blank && d >= 0) {
    tft.setTextColor(C_TEXT, C_CARD);
    tft.setTextDatum(MC_DATUM);
    tft.drawString(String(d), x + w / 2, y + h / 2 + 2, i < 4 ? 6 : 4);
    tft.setTextDatum(TL_DATUM);
  }
  tft.fillRect(x + 1, y + h / 2 - 1, w - 2, 2, C_BG);       // cerniera
  tft.fillRect(x, y + h / 2 - 3, 3, 6, C_BG);
  tft.fillRect(x + w - 3, y + h / 2 - 3, 3, 6, C_BG);
}

// cartellino disegnato dentro uno sprite e copiato in un buffer (per la animazione del giro)
static void flipCardSprite(TFT_eSprite& sp, int i, int d) {
  int x, y, w, h;
  flipRect(i, x, y, w, h);
  sp.fillSprite(C_BG);
  sp.fillRoundRect(0, 0, w, h, 8, C_CARD);
  sp.drawRoundRect(0, 0, w, h, 8, c565(mixRGB(th->card, th->a1, 110)));
  if (d >= 0) {
    sp.setTextColor(C_TEXT, C_CARD);
    sp.setTextDatum(MC_DATUM);
    sp.drawString(String(d), w / 2, h / 2 + 2, i < 4 ? 6 : 4);
  }
  sp.fillRect(1, h / 2 - 1, w - 2, 2, C_BG);
  sp.fillRect(0, h / 2 - 3, 3, 6, C_BG);
  sp.fillRect(w - 3, h / 2 - 3, 3, 6, C_BG);
}

// animazione "a pagina": la meta' alta vecchia si abbassa sulla cerniera, poi la meta' bassa nuova si apre
static bool flipAnimate(int i, int dOld, int dNew) {
  int x, y, w, h;
  flipRect(i, x, y, w, h);
  TFT_eSprite sp(&tft);
  sp.setColorDepth(16);
  if (!sp.createSprite(w, h)) return false;
  uint16_t* bo = (uint16_t*)malloc((size_t)w * h * 2);
  uint16_t* bn = (uint16_t*)malloc((size_t)w * h * 2);
  if (!bo || !bn) {
    free(bo);
    free(bn);
    sp.deleteSprite();
    return false;
  }
  flipCardSprite(sp, i, dOld);
  for (int r = 0; r < h; r++)
    for (int c = 0; c < w; c++) bo[r * w + c] = sp.readPixel(c, r);
  flipCardSprite(sp, i, dNew);
  for (int r = 0; r < h; r++)
    for (int c = 0; c < w; c++) bn[r * w + c] = sp.readPixel(c, r);
  sp.deleteSprite();

  tft.setSwapBytes(true);
  const int mid = h / 2;
  const int T = (i < 4) ? 5 : 4;                       // fotogrammi per fase
  uint32_t next = millis();
  for (int f = 1; f <= 2 * T; f++) {
    if (f <= T) {                                      // fase 1: il vecchio foglio alto cade verso la cerniera
      const int hs = mid * (T - f) / T;                // altezza residua del foglio che cade
      for (int r = 0; r < mid - hs; r++) tft.pushImage(x, y + r, w, 1, bn + r * w);            // nuova meta' alta scoperta
      for (int r = 0; r < hs; r++) tft.pushImage(x, y + mid - hs + r, w, 1, bo + (r * mid / (hs ? hs : 1)) * w);
    } else {                                           // fase 2: il nuovo foglio basso si apre
      const int hs = mid * (f - T) / T;                // altezza del foglio che si apre
      for (int r = 0; r < hs; r++) tft.pushImage(x, y + mid + r, w, 1, bn + (mid + r * mid / hs) * w);
      for (int r = hs; r < mid; r++) tft.pushImage(x, y + mid + r, w, 1, bo + (mid + r) * w);
    }
    next += 12;                                        // ritmo costante, circa 80 fotogrammi al secondo
    while ((int32_t)(millis() - next) < 0) { }
  }
  free(bo);
  free(bn);
  return true;
}

static void flipUpdate(bool full) {
  struct tm t;
  const bool ok = getTm(t);
  int8_t dg[6];
  if (ok) {
    int h = t.tm_hour;
    if (cfg.fmt12) { h %= 12; if (h == 0) h = 12; }
    dg[0] = (cfg.fmt12 && h < 10) ? -2 : (int8_t)(h / 10);
    dg[1] = (int8_t)(h % 10);
    dg[2] = (int8_t)(t.tm_min / 10);
    dg[3] = (int8_t)(t.tm_min % 10);
    dg[4] = (int8_t)(t.tm_sec / 10);
    dg[5] = (int8_t)(t.tm_sec % 10);
  } else {
    for (int i = 0; i < 6; i++) dg[i] = -2;
  }
  if (ok == flipNoTime || full) {          // cambio di stato: ridisegna la data
    flipNoTime = !ok;
    drawDate(ok ? &t : nullptr);
  }
  bool any = false;
  if (!full) {
    for (int i = 0; i < 6; i++)
      if (flipDig[i] != dg[i]) {
        if (flipDig[i] != -1 && flipAnimate(i, flipDig[i], dg[i])) any = true;      // giro fluido
        else { flipDraw(i, flipDig[i], true); any = true; delay(45); }               // senza memoria: giro a due fotogrammi
      }
  }
  for (int i = 0; i < 6; i++) {
    if (full || flipDig[i] != dg[i]) {
      flipDraw(i, dg[i], false);
      flipDig[i] = dg[i];
    }
  }
  if (ok && cfg.fmt12) {
    static int8_t lastPm = -1;
    const int8_t pm = t.tm_hour >= 12;
    if (full || pm != lastPm) {
      lastPm = pm;
      drawStr(pm ? "PM" : "AM", 170, 164, 4, 0, C_ACC, C_BG);
    }
  }
}

void flipFull() {
  tft.fillScreen(C_BG);
  struct tm t;
  flipNoTime = getTm(t);                   // forza il primo ridisegno della data
  for (int i = 0; i < 6; i++) flipDig[i] = -1;
  tft.fillRoundRect(116, 72, 8, 8, 2, C_ACC);   // due punti tra ore e minuti
  tft.fillRoundRect(116, 98, 8, 8, 2, C_ACC);
  flipUpdate(true);
}

void flipTick() {
  static uint32_t at = 0;
  if (millis() - at < 100) return;
  at = millis();
  flipUpdate(false);
}

// --- 3: Matrix (pioggia di caratteri, ora, data e temperatura) ---
static const int MX_X = 14, MX_Y = 50, MX_W = 212, MX_H = 140;
static int mxSec = -1, mxMin = -1, mxDay = -1;

static void mxTemp() {
  const uint16_t g1 = RGB565(0, 255, 70), g2 = RGB565(0, 170, 45);
  tft.fillRect(MX_X + 4, MX_Y + 108, MX_W - 8, 20, 0);
  drawStr("Temp", MX_X + 12, MX_Y + 110, 2, 0, g2, 0);
  if (W.valid) drawStr(String((int)lroundf(W.t)) + "~C", MX_X + MX_W - 12, MX_Y + 110, 2, 2, g1, 0);
  else drawStr("--", MX_X + MX_W - 12, MX_Y + 110, 2, 2, g2, 0);
}

static void mxDraw(bool full, bool dataChanged) {
  const uint16_t g1 = RGB565(0, 255, 70), g2 = RGB565(0, 170, 45), wt = RGB565(210, 255, 220);
  struct tm t;
  const bool ok = getTm(t);
  tft.setTextDatum(TL_DATUM);
  tft.setTextPadding(0);
  if (full) {
    tft.fillRect(MX_X, MX_Y, MX_W, MX_H, 0);
    tft.drawRect(MX_X, MX_Y, MX_W, MX_H, RGB565(0, 90, 25));
    tft.drawRect(MX_X + 1, MX_Y + 1, MX_W - 2, MX_H - 2, RGB565(0, 40, 12));
    mxSec = mxMin = mxDay = -1;
  }
  tft.setTextColor(wt, 0);
  tft.drawString("> OROLOGIO", MX_X + 10, MX_Y + 8, 2);
  tft.fillRect(MX_X + 10 + 96, MX_Y + 10, 8, 12, syCursor ? g1 : 0);
  if (!ok) {
    if (full) drawStr("Sincronizzo l'ora...", MX_X + MX_W / 2, MX_Y + 70, 2, 1, g2, 0);
    if (dataChanged) mxTemp();
    return;
  }
  int h = t.tm_hour;
  const bool pm = h >= 12;
  if (cfg.fmt12) { h %= 12; if (h == 0) h = 12; }
  const int key = h * 100 + t.tm_min;
  if (full || key != mxMin) {
    mxMin = key;
    char b[8];
    if (cfg.fmt12) snprintf(b, sizeof b, "%d:%02d", h, t.tm_min);
    else snprintf(b, sizeof b, "%02d:%02d", h, t.tm_min);
    tft.fillRect(MX_X + 4, MX_Y + 30, 172, 52, 0);
    tft.setTextColor(wt, 0);
    tft.drawString(b, MX_X + 12, MX_Y + 32, 7);
    if (cfg.fmt12) drawStr(pm ? "PM" : "AM", MX_X + MX_W - 12, MX_Y + 34, 2, 2, g2, 0);
  }
  if (full || t.tm_sec != mxSec) {
    mxSec = t.tm_sec;
    char b[8];
    snprintf(b, sizeof b, "%02d", t.tm_sec);
    tft.setTextColor(g1, 0);
    tft.drawString(b, MX_X + MX_W - 12 - tft.textWidth("88", 4), MX_Y + 56, 4);
  }
  if (full || t.tm_mday != mxDay) {
    mxDay = t.tm_mday;
    char b[40];
    snprintf(b, sizeof b, "%s %d %s %d", GIORNI[t.tm_wday], t.tm_mday, MESI[t.tm_mon], t.tm_year + 1900);
    tft.fillRect(MX_X + 4, MX_Y + 86, MX_W - 8, 18, 0);
    drawStr(b, MX_X + MX_W / 2, MX_Y + 88, 2, 1, g2, 0);
  }
  if (full || dataChanged) mxTemp();
}

void mxFull() {
  tft.fillScreen(0);
  tft.setTextSize(1);
  tft.setTextWrap(false);
  syHX = MX_X; syHY = MX_Y; syHW = MX_W; syHH = MX_H;
  for (int c = 0; c < SY_COLS; c++) syResetColumn(c, true);
  syCursor = true;
  syNextFrame = millis() + 50;
  syNextPanel = millis() + 500;
  mxDraw(true, false);
}

void mxTick(bool dataChanged) {
  syRain();
  bool blink = false;
  if ((int32_t)(millis() - syNextPanel) >= 0) {
    syNextPanel = millis() + 500;
    syCursor = !syCursor;
    blink = true;
  }
  struct tm t;
  const bool secCh = getTm(t) && t.tm_sec != mxSec;
  if (blink || secCh || dataChanged) mxDraw(false, dataChanged);
}

// ------------------------------------------------- GLASS (orologio) --------
// Sfondo sfumato con "bolle" di colore calcolato pixel per pixel, pannello di vetro smerigliato e cifre a capsula.
static const int GL_PX0 = 10, GL_PY0 = 24, GL_PX1 = 229, GL_PY1 = 215, GL_PR = 26;
static int glDg[4], glSd[2], glCol = -1, glBar = -1, glDay = -1;
static bool glDrawn = false;
static void glFull();

static uint16_t glMix(uint16_t a, uint16_t b, uint8_t t) {   // t = peso di b (0..255)
  const int ra = (a >> 11) & 31, ga = (a >> 5) & 63, ba = a & 31;
  const int rb = (b >> 11) & 31, gb = (b >> 5) & 63, bb = b & 31;
  return (uint16_t)((((ra * (255 - t) + rb * t) / 255) << 11) | (((ga * (255 - t) + gb * t) / 255) << 5) | ((ba * (255 - t) + bb * t) / 255));
}

static uint16_t glBg(int x, int y) {
  static const int ox[3] = {50, 200, 190}, oy[3] = {60, 180, 40}, orr[3] = {90, 100, 60};
  static const int oc[3][3] = {{70, 200, 255}, {255, 90, 170}, {255, 190, 90}};
  static const int os[3] = {150, 150, 110};
  const int t = (x + y) * 255 / 478;
  int r, g, b;
  if (t < 128) {
    const int u = t * 2;
    r = 40 + 80 * u / 255; g = 30 + 20 * u / 255; b = 110 + 60 * u / 255;
  } else {
    const int u = (t - 128) * 2;
    r = 120 + 115 * u / 255; g = 50 + 50 * u / 255; b = 170 - 60 * u / 255;
  }
  for (int k = 0; k < 3; k++) {
    const int dx = x - ox[k], dy = y - oy[k];
    const int R2 = orr[k] * orr[k], d2 = dx * dx + dy * dy;
    if (d2 >= R2) continue;
    int w = (R2 - d2) * 255 / R2;
    w = w * w / 255;
    w = w * os[k] / 255;
    r += (oc[k][0] - r) * w / 255;
    g += (oc[k][1] - g) * w / 255;
    b += (oc[k][2] - b) * w / 255;
  }
  return RGB565(r, g, b);
}

static bool glIn(int x, int y) {                         // dentro il pannello (angoli arrotondati)
  if (x < GL_PX0 || x > GL_PX1 || y < GL_PY0 || y > GL_PY1) return false;
  const int cx = x < GL_PX0 + GL_PR ? GL_PX0 + GL_PR : (x > GL_PX1 - GL_PR ? GL_PX1 - GL_PR : x);
  const int cy = y < GL_PY0 + GL_PR ? GL_PY0 + GL_PR : (y > GL_PY1 - GL_PR ? GL_PY1 - GL_PR : y);
  const int dx = x - cx, dy = y - cy;
  return dx * dx + dy * dy <= GL_PR * GL_PR;
}

static uint16_t glPx(int x, int y) {
  const uint16_t c = glBg(x, y);
  if (!glIn(x, y)) return c;
  const int a = 58 - (y - GL_PY0) * 24 / (GL_PY1 - GL_PY0);   // il vetro e' piu' chiaro in alto
  return glMix(c, 0xFFFF, (uint8_t)a);
}

static void glRestore(int x, int y, int w, int h) {      // ridisegna lo sfondo (con il vetro) in un rettangolo
  static uint16_t line[240];
  if (x < 0) { w += x; x = 0; }
  if (y < 0) { h += y; y = 0; }
  if (x + w > 240) w = 240 - x;
  if (y + h > 240) h = 240 - y;
  if (w <= 0 || h <= 0) return;
  tft.setSwapBytes(true);
  for (int yy = y; yy < y + h; yy++) {
    for (int i = 0; i < w; i++) line[i] = glPx(x + i, yy);
    tft.pushImage(x, yy, w, 1, line);
  }
}

static void glSegs(int x, int y, int w, int h, int t, uint8_t m, uint16_t col) {
  const int mid = y + (h - t) / 2, rr = t / 2;
  const int vu = mid - (y + t) - 2, vl = (y + h - t) - (mid + t) - 2;
  if (m & 1)  tft.fillRoundRect(x + t, y, w - 2 * t, t, rr, col);                // a
  if (m & 2)  tft.fillRoundRect(x + w - t, y + t + 1, t, vu, rr, col);           // b
  if (m & 4)  tft.fillRoundRect(x + w - t, mid + t + 1, t, vl, rr, col);         // c
  if (m & 8)  tft.fillRoundRect(x + t, y + h - t, w - 2 * t, t, rr, col);        // d
  if (m & 16) tft.fillRoundRect(x, mid + t + 1, t, vl, rr, col);                 // e
  if (m & 32) tft.fillRoundRect(x, y + t + 1, t, vu, rr, col);                   // f
  if (m & 64) tft.fillRoundRect(x + t, mid, w - 2 * t, t, rr, col);              // g
}

static void glDigitAt(int x, int y, int w, int h, int t, int d) {   // d < 0 = cifra vuota
  static const uint8_t M[10] = {63, 6, 91, 79, 102, 109, 125, 7, 127, 111};
  glRestore(x - 1, y - 1, w + 5, h + 6);
  if (d < 0 || d > 9) return;
  glSegs(x + 2, y + 3, w, h, t, M[d], RGB565(52, 24, 96));          // ombra
  glSegs(x, y, w, h, t, M[d], RGB565(252, 250, 255));
}

static void glTick() {
  if (time(nullptr) < 1700000000) return;
  if (!glDrawn) { glFull(); return; }
  struct tm t;
  if (!getTm(t)) return;
  int hr = t.tm_hour;
  if (cfg.fmt12) { hr %= 12; if (!hr) hr = 12; }
  const int d[4] = {(cfg.fmt12 && hr < 10) ? -1 : hr / 10, hr % 10, t.tm_min / 10, t.tm_min % 10};
  static const int X[4] = {28, 72, 130, 174};
  for (int i = 0; i < 4; i++)
    if (d[i] != glDg[i]) { glDg[i] = d[i]; glDigitAt(X[i], 66, 38, 72, 7, d[i]); }
  const int cs = (t.tm_sec & 1) ? 0 : 1;                 // i due punti lampeggiano ogni secondo
  if (cs != glCol) {
    glCol = cs;
    glRestore(110, 80, 20, 54);
    if (cs) {
      tft.fillCircle(122, 92, 4, RGB565(52, 24, 96));
      tft.fillCircle(122, 116, 4, RGB565(52, 24, 96));
      tft.fillCircle(120, 90, 4, RGB565(252, 250, 255));
      tft.fillCircle(120, 114, 4, RGB565(252, 250, 255));
    }
  }
  const int s1 = t.tm_sec / 10, s2 = t.tm_sec % 10;
  if (s1 != glSd[0]) { glSd[0] = s1; glDigitAt(98, 152, 20, 36, 4, s1); }
  if (s2 != glSd[1]) { glSd[1] = s2; glDigitAt(122, 152, 20, 36, 4, s2); }
  if (t.tm_sec != glBar) {                               // barra dei secondi
    glBar = t.tm_sec;
    glRestore(36, 194, 168, 12);
    tft.fillRoundRect(40, 198, 160, 6, 3, RGB565(176, 146, 224));
    tft.fillRoundRect(40, 198, (t.tm_sec + 1) * 160 / 60, 6, 3, RGB565(252, 250, 255));
  }
  const int dk = t.tm_mon * 40 + t.tm_mday;
  if (dk != glDay) {                                     // data in una "pastiglia" di vetro
    glDay = dk;
    glRestore(20, 32, 200, 26);
    char b[24];
    snprintf(b, sizeof b, "%s %d %s", GIORNI[t.tm_wday], t.tm_mday, MESI[t.tm_mon % 12]);
    b[strlen(GIORNI[t.tm_wday]) + (t.tm_mday > 9 ? 2 : 1) + 5] = 0;   // mese abbreviato a 3 lettere
    const int w = strW(b, 2) + 24;
    const uint16_t chip = RGB565(150, 112, 205);
    tft.fillRoundRect(120 - w / 2, 36, w, 20, 10, chip);
    drawStr(b, 120, 38, 2, 1, RGB565(252, 250, 255), chip);
  }
}

static void glFull() {
  tft.setSwapBytes(true);
  glDrawn = false;
  if (time(nullptr) < 1700000000) {
    const uint16_t bg = RGB565(40, 30, 110);
    tft.fillScreen(bg);
    drawStr("Sincronizzo l'ora...", 120, 112, 2, 1, RGB565(252, 250, 255), bg);
    return;
  }
  glRestore(0, 0, 240, 240);
  tft.drawRoundRect(GL_PX0, GL_PY0, GL_PX1 - GL_PX0 + 1, GL_PY1 - GL_PY0 + 1, GL_PR, RGB565(214, 196, 245));
  glDrawn = true;
  for (int i = 0; i < 4; i++) glDg[i] = -2;
  glSd[0] = glSd[1] = -2;
  glCol = glBar = glDay = -1;
  glTick();
}

void wcFull();   // orologi nel mondo (definiti piu' sotto)
void wcTick();

void clockFull(int f) {
  if (f == 0) clk1Full();
  else if (f == 1) anaFull();
  else if (f == 2) flipFull();
  else if (f == 3) mxFull();
  else if (f == 4) glFull();
  else wcFull();
}

void clockTick(int f, bool dataChanged) {
  if (f == 0) clk1Tick(dataChanged);
  else if (f == 1) anaTick();
  else if (f == 2) flipTick();
  else if (f == 3) mxTick(dataChanged);
  else if (f == 4) glTick();
  else wcTick();
}

// icona del menu: quadrante analogico
void iconClock(int cx, int cy) {
  tft.fillCircle(cx, cy, 48, C_CARD);
  tft.drawCircle(cx, cy, 48, C_ACC);
  tft.drawCircle(cx, cy, 47, C_ACC);
  for (int i = 0; i < 12; i++) {
    const float a = i * 30.0f * 0.0174533f;
    const float dx = sinf(a), dy = -cosf(a);
    tft.drawLine(cx + (int)lroundf(dx * 38), cy + (int)lroundf(dy * 38),
                 cx + (int)lroundf(dx * 44), cy + (int)lroundf(dy * 44), C_TEXT);
  }
  tft.fillTriangle(cx - 3, cy - 2, cx + 3, cy + 2, cx - 20, cy - 22, C_TEXT);   // ore (circa le 10)
  tft.fillTriangle(cx - 2, cy + 3, cx + 2, cy - 3, cx + 26, cy - 18, C_ACC);    // minuti (circa le 2)
  tft.drawLine(cx, cy, cx - 6, cy + 30, C_ACC2);
  tft.fillCircle(cx, cy, 4, C_ACC2);
}

// ------------------------------------------------------------ POMODORO ------
// Tecnica del pomodoro: 25 min di lavoro, 5 di pausa; dopo 4 pomodori una pausa lunga (tempi regolabili dal web).
static uint8_t poPhase = 0;      // 0 lavoro, 1 pausa breve, 2 pausa lunga
static uint8_t poState = 0;      // 0 pronto, 1 in corso, 2 in pausa
static uint8_t poDone = 0;       // pomodori completati nel ciclo (0..4)
static uint32_t poEndAt = 0, poLeft = 0;
static int poLastSec = -1, poSeg = -1;
static bool poBlink = false;
static uint32_t poBlinkAt = 0;
static const int PCX = 120, PCY = 118, PRO = 100, PRI = 86;

static uint32_t poDur(uint8_t ph) {
  return (uint32_t)(ph == 0 ? cfg.pomW : (ph == 1 ? cfg.pomB : cfg.pomL)) * 60000UL;
}
static uint16_t poCol() {
  return poPhase == 0 ? RGB565(255, 86, 64) : (poPhase == 1 ? RGB565(70, 220, 140) : RGB565(90, 170, 255));
}
static void poLoad(uint8_t ph) {
  poPhase = ph;
  poLeft = poDur(ph);
}
void poReset() {
  poState = 0;
  poDone = 0;
  poLoad(0);
  poLastSec = -1;
  poSeg = -1;
}
static uint32_t poRemain() {
  if (poState == 1) {
    const int32_t d = (int32_t)(poEndAt - millis());
    return d > 0 ? (uint32_t)d : 0;
  }
  return poLeft;
}
void xpOnPomodoro();
bool xpCelebrating();
// fine della fase: passa alla successiva (e continua a contare). Vero se e' cambiata.
static bool poUpdate() {
  if (poState != 1 || (int32_t)(millis() - poEndAt) < 0) return false;
  if (poPhase == 0) {
    xpOnPomodoro();                       // un pomodoro in piu': XP, obiettivo e badge
    poDone++;
    poLoad(poDone >= 4 ? 2 : 1);
  } else {
    if (poPhase == 2) poDone = 0;
    poLoad(0);
  }
  poEndAt = millis() + poLeft;
  return true;
}
static void poToggle() {
  if (poState == 1) {
    poLeft = poRemain();
    poState = 2;
  } else {
    poEndAt = millis() + poLeft;
    poState = 1;
  }
}

static void poSegDraw(int i, uint16_t col) {
  const float a0 = i * 0.0174533f, a1 = (i + 1.8f) * 0.0174533f;
  const float s0 = sinf(a0), c0 = cosf(a0), s1 = sinf(a1), c1 = cosf(a1);
  const int ox0 = PCX + (int)lroundf(s0 * PRO), oy0 = PCY - (int)lroundf(c0 * PRO);
  const int ox1 = PCX + (int)lroundf(s1 * PRO), oy1 = PCY - (int)lroundf(c1 * PRO);
  const int ix0 = PCX + (int)lroundf(s0 * PRI), iy0 = PCY - (int)lroundf(c0 * PRI);
  const int ix1 = PCX + (int)lroundf(s1 * PRI), iy1 = PCY - (int)lroundf(c1 * PRI);
  tft.fillTriangle(ox0, oy0, ox1, oy1, ix1, iy1, col);
  tft.fillTriangle(ox0, oy0, ix1, iy1, ix0, iy0, col);
}

static void poRing(bool full) {
  const uint32_t tot = poDur(poPhase);
  const uint32_t rem = poRemain();
  int seg = tot ? (int)((tot - (rem > tot ? tot : rem)) * 360ULL / tot) : 0;
  if (seg > 360) seg = 360;
  const uint16_t col = poCol();
  if (full || poSeg < 0 || seg < poSeg) {
    tft.fillCircle(PCX, PCY, PRO, C_TRACK);
    tft.fillCircle(PCX, PCY, PRI, C_BG);
    for (int i = 0; i < seg; i++) poSegDraw(i, col);
  } else {
    for (int i = poSeg; i < seg; i++) poSegDraw(i, col);
  }
  poSeg = seg;
}

static void poTime() {
  const uint32_t s = (poRemain() + 999) / 1000;
  char b[12];
  snprintf(b, sizeof b, "%02lu:%02lu", (unsigned long)(s / 60), (unsigned long)(s % 60));
  tft.setTextDatum(MC_DATUM);
  tft.setTextPadding(136);
  tft.setTextColor(poState == 2 ? RGB565(255, 200, 60) : C_TEXT, C_BG);
  tft.drawString(b, PCX, PCY + 2, 7);
  tft.setTextPadding(0);
  tft.setTextDatum(TL_DATUM);
}

static void poLabels() {
  tft.setTextDatum(MC_DATUM);
  tft.setTextPadding(112);                 // resta dentro l'anello (non copre il cerchio)
  tft.setTextColor(poCol(), C_BG);
  const char* lb = poPhase == 0 ? "LAVORO" : (poPhase == 1 ? "PAUSA" : "PAUSA LUNGA");
  tft.drawString(lb, PCX, PCY - 44, tft.textWidth(lb, 4) <= 112 ? 4 : 2);
  tft.setTextPadding(100);
  const char* st = poState == 0 ? "PREMI AVANTI" : (poState == 1 ? "IN CORSO" : (poBlink ? "" : "IN PAUSA"));
  tft.setTextColor(poState == 2 ? RGB565(255, 200, 60) : C_DIM, C_BG);
  tft.drawString(st, PCX, PCY + 40, 2);
  tft.setTextPadding(0);
  tft.setTextDatum(TL_DATUM);
}

static void poDots() {
  for (int i = 0; i < 4; i++) {
    const int x = PCX + (int)lroundf((i - 1.5f) * 20);
    tft.fillCircle(x, PCY + 66, 6, C_BG);
    if (i < poDone) tft.fillCircle(x, PCY + 66, 6, RGB565(255, 86, 64));
    else tft.drawCircle(x, PCY + 66, 6, C_TRACK);
  }
}

static void poFooter() {
  tft.fillRect(0, 222, 240, 18, C_BG);
  drawStr(poState == 0 ? "Avanti: inizia - 2 tocchi: XP" : "Avanti pausa - Indietro azzera", 120, 223, 2, 1, C_DIM, C_BG);
}

void pomoFull() {
  poUpdate();
  tft.fillScreen(C_BG);
  drawStr("POMODORO", 120, 0, 2, 1, C_ACC2, C_BG);
  poSeg = -1;
  poRing(true);
  poTime();
  poLabels();
  poDots();
  poFooter();
  poLastSec = (int)((poRemain() + 999) / 1000);
}

void pomoTick() {
  if (poUpdate()) {                       // fase conclusa: lampeggia nel colore della nuova fase
    for (int k = 0; k < 3; k++) {
      tft.fillScreen(poCol());
      delay(110);
      pomoFull();
      delay(110);
    }
    if (xpCelebrating()) { funcIdx = 1; needFull = true; }   // obiettivo, badge o livello: Bibi festeggia nella schermata XP
    return;
  }
  const int sec = (int)((poRemain() + 999) / 1000);
  if (sec != poLastSec) {
    poLastSec = sec;
    poTime();
    poRing(false);
  }
  if (poState == 2 && millis() - poBlinkAt >= 500) {   // "IN PAUSA" lampeggia
    poBlinkAt = millis();
    poBlink = !poBlink;
    poLabels();
  }
}

// icona del menu: pomodoro
void iconPomodoro(int cx, int cy) {
  tft.fillCircle(cx, cy + 8, 42, RGB565(235, 60, 45));
  tft.fillCircle(cx - 15, cy - 2, 8, RGB565(255, 125, 105));
  const uint16_t lf = RGB565(50, 190, 90);
  tft.fillTriangle(cx, cy - 26, cx - 24, cy - 28, cx - 10, cy - 16, lf);
  tft.fillTriangle(cx, cy - 26, cx + 24, cy - 28, cx + 10, cy - 16, lf);
  tft.fillTriangle(cx, cy - 26, cx - 8, cy - 14, cx + 8, cy - 14, lf);
  tft.fillRect(cx - 2, cy - 40, 5, 14, RGB565(30, 140, 70));
}

// ------------------------------------------------------------ TIMER ---------
// Conto alla rovescia a ore, minuti e secondi (valore iniziale dal web, predefinito 0:10:00).
static uint8_t tmState = 0;      // 0 pronto, 1 in corso, 2 in pausa, 3 scaduto
static uint32_t tmEndAt = 0, tmLeft = 0, tmBlinkAt = 0;
static int tmLastSec = -1, tmBarPx = -1;
static bool tmBlink = false;

static uint32_t tmTotalMs() {
  uint32_t s = (uint32_t)cfg.tmH * 3600UL + (uint32_t)cfg.tmM * 60UL + cfg.tmS;
  if (!s) s = 600;
  return s * 1000UL;
}
void tmReset() {
  tmState = 0;
  tmLeft = tmTotalMs();
  tmLastSec = -1;
  tmBarPx = -1;
}
static uint32_t tmRemain() {
  if (tmState == 1) {
    const int32_t d = (int32_t)(tmEndAt - millis());
    return d > 0 ? (uint32_t)d : 0;
  }
  return tmState == 3 ? 0 : tmLeft;
}
static void tmToggle() {
  if (tmState == 1) {
    tmLeft = tmRemain();
    tmState = 2;
  } else if (tmState == 3) {
    tmReset();
  } else {
    tmEndAt = millis() + tmLeft;
    tmState = 1;
  }
}

static uint16_t tmColor() {                        // verde -> arancio -> rosso man mano che il tempo finisce
  const uint32_t tot = tmTotalMs(), rem = tmRemain();
  if (tmState == 3) return RGB565(255, 86, 64);
  if (rem * 2 > tot) return RGB565(70, 220, 140);
  if (rem * 5 > tot) return RGB565(255, 200, 60);
  return RGB565(255, 86, 64);
}

static void tmTime() {
  const uint32_t s = (tmRemain() + 999) / 1000;
  char b[16];
  if (tmTotalMs() >= 3600000UL) snprintf(b, sizeof b, "%lu:%02lu:%02lu", (unsigned long)(s / 3600), (unsigned long)((s / 60) % 60), (unsigned long)(s % 60));
  else snprintf(b, sizeof b, "%02lu:%02lu", (unsigned long)(s / 60), (unsigned long)(s % 60));
  const int font = tft.textWidth(b, 7) <= 232 ? 7 : 6;
  uint16_t col = C_TEXT;
  if (tmState == 2) col = RGB565(255, 200, 60);
  if (tmState == 3) col = tmBlink ? RGB565(255, 86, 64) : C_DIM;
  tft.setTextDatum(MC_DATUM);
  tft.setTextPadding(236);
  tft.setTextColor(col, C_BG);
  tft.drawString(b, 120, 92, font);
  tft.setTextPadding(0);
  tft.setTextDatum(TL_DATUM);
}

static void tmBar(bool full) {                     // barra di avanzamento (tempo rimasto)
  const int X = 20, Y = 138, W = 200, H = 14;
  const uint32_t tot = tmTotalMs(), rem = tmRemain();
  int px = (int)((uint64_t)W * (rem > tot ? tot : rem) / tot);
  if (!full && px == tmBarPx) return;
  tmBarPx = px;
  tft.fillRoundRect(X, Y, W, H, 7, C_TRACK);
  if (px > 0) tft.fillRoundRect(X, Y, px < 8 ? 8 : px, H, 7, tmColor());
}

static void tmStatus() {
  const char* st = tmState == 0 ? "PRONTO" : (tmState == 1 ? "IN CORSO" : (tmState == 2 ? (tmBlink ? "" : "IN PAUSA") : (tmBlink ? "TEMPO SCADUTO!" : "")));
  uint16_t col = C_DIM;
  if (tmState == 2) col = RGB565(255, 200, 60);
  if (tmState == 3) col = RGB565(255, 86, 64);
  tft.setTextDatum(MC_DATUM);
  tft.setTextPadding(236);
  tft.setTextColor(col, C_BG);
  tft.drawString(st, 120, 188, 4);
  tft.setTextPadding(0);
  tft.setTextDatum(TL_DATUM);
}

static void tmFooter() {
  tft.fillRect(0, 218, 240, 22, C_BG);
  drawStr(tmState == 0 ? "Avanti: avvia" : (tmState == 3 ? "Avanti: azzera" : "Avanti pausa - 2 tocchi azzera"), 120, 222, 2, 1, C_DIM, C_BG);
}

void timerFull() {
  if (tmState == 1 && (int32_t)(millis() - tmEndAt) >= 0) tmState = 3;   // scaduto mentre eri altrove
  tft.fillScreen(C_BG);
  drawStr("TIMER", 120, 6, 4, 1, C_ACC, C_BG);
  tmBarPx = -1;
  tmTime();
  tmBar(true);
  char b[28];
  const uint32_t tot = tmTotalMs() / 1000;
  snprintf(b, sizeof b, "Impostato: %lu:%02lu:%02lu", (unsigned long)(tot / 3600), (unsigned long)((tot / 60) % 60), (unsigned long)(tot % 60));
  drawStr(b, 120, 160, 2, 1, C_DIM, C_BG);
  tmStatus();
  tmFooter();
  tmLastSec = (int)((tmRemain() + 999) / 1000);
}

void timerTick() {
  if (tmState == 1 && (int32_t)(millis() - tmEndAt) >= 0) {       // tempo scaduto: lampeggia a schermo intero
    tmState = 3;
    tmBlink = true;
    for (int k = 0; k < 3; k++) {
      tft.fillScreen(RGB565(255, 86, 64));
      delay(110);
      timerFull();
      delay(110);
    }
    tmBlinkAt = millis();
    return;
  }
  const int sec = (int)((tmRemain() + 999) / 1000);
  if (sec != tmLastSec) {
    tmLastSec = sec;
    tmTime();
    tmBar(false);
  }
  if ((tmState == 2 || tmState == 3) && millis() - tmBlinkAt >= 500) {   // "IN PAUSA" / "TEMPO SCADUTO" lampeggiano
    tmBlinkAt = millis();
    tmBlink = !tmBlink;
    tmStatus();
    if (tmState == 3) tmTime();
  }
}

// icona del menu: clessidra
void iconTimer(int cx, int cy) {
  const uint16_t glass = c565(mixRGB(th->bg, 0x9FD8FF, 80)), sand = RGB565(255, 196, 64), fr = RGB565(220, 224, 236);
  tft.fillTriangle(cx - 30, cy - 38, cx + 30, cy - 38, cx, cy, glass);
  tft.fillTriangle(cx - 30, cy + 38, cx + 30, cy + 38, cx, cy, glass);
  tft.fillTriangle(cx - 20, cy - 32, cx + 20, cy - 32, cx, cy - 6, sand);      // sabbia in alto
  tft.fillTriangle(cx - 24, cy + 38, cx + 24, cy + 38, cx, cy + 14, sand);     // mucchio in basso
  tft.drawFastVLine(cx, cy - 6, 22, sand);                                      // filo di sabbia
  tft.fillRoundRect(cx - 36, cy - 46, 72, 8, 3, fr);
  tft.fillRoundRect(cx - 36, cy + 38, 72, 8, 3, fr);
}

// ------------------------------------------------------- OROLOGI NEL MONDO -----
// Quinto quadrante: l'ora di 4 citta scelte dal web. Le regole dell'ora legale sono calcolate qui (nessun database dei fusi).
struct WcCity { const char* name; int16_t std; uint8_t rule; };   // rule: 0 nessuna, 1 UE, 2 USA, 3 Australia sud, 4 Nuova Zelanda
static const WcCity WC_CITY[] = {
  {"Roma", 60, 1}, {"Londra", 0, 1}, {"Lisbona", 0, 1}, {"Atene", 120, 1}, {"Istanbul", 180, 0}, {"Mosca", 180, 0},
  {"Dubai", 240, 0}, {"Karachi", 300, 0}, {"Mumbai", 330, 0}, {"Bangkok", 420, 0}, {"Pechino", 480, 0}, {"Hong Kong", 480, 0},
  {"Singapore", 480, 0}, {"Tokyo", 540, 0}, {"Seul", 540, 0}, {"Sydney", 600, 3}, {"Auckland", 720, 4}, {"Honolulu", -600, 0},
  {"Anchorage", -540, 2}, {"Los Angeles", -480, 2}, {"Denver", -420, 2}, {"Chicago", -360, 2}, {"New York", -300, 2},
  {"Toronto", -300, 2}, {"Citta Messico", -360, 0}, {"Bogota", -300, 0}, {"Lima", -300, 0}, {"Sao Paulo", -180, 0},
  {"Buenos Aires", -180, 0}, {"Reykjavik", 0, 0}, {"Nairobi", 180, 0}, {"Johannesburg", 120, 0}, {"Lagos", 60, 0}};
static const int WC_N = (int)(sizeof(WC_CITY) / sizeof(WC_CITY[0]));

static int wcIdx(int i) {                      // citta scelta nella posizione i (con predefiniti: Roma, New York, Tokyo, Sydney)
  static const uint8_t DEF[4] = {0, 22, 13, 15};
  const uint8_t v = cfg.wc[i & 3];
  return v < WC_N ? v : DEF[i & 3];
}

static int32_t daysFromCivil(int y, int m, int d) {   // giorni dal 1970-01-01
  y -= m <= 2;
  const int era = (y >= 0 ? y : y - 399) / 400;
  const unsigned yoe = (unsigned)(y - era * 400);
  const unsigned doy = (unsigned)((153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1);
  const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return era * 146097 + (int32_t)doe - 719468;
}
static int wcLastSun(int y, int m) {
  static const uint8_t dim[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
  const int d = dim[m - 1];
  return d - dowOf(y, m, d);
}
static int wcNthSun(int y, int m, int n) { return 1 + (7 - dowOf(y, m, 1)) % 7 + 7 * (n - 1); }

static int wcOffset(const WcCity& c, time_t utc) {   // scostamento da UTC in minuti, con ora legale
  int off = c.std;
  if (!c.rule) return off;
  struct tm g;
  gmtime_r(&utc, &g);
  const int y = g.tm_year + 1900;
  const int64_t u = (int64_t)utc / 60;
  bool dst = false;
  int64_t st, en;
  switch (c.rule) {
    case 1:
      st = (int64_t)daysFromCivil(y, 3, wcLastSun(y, 3)) * 1440 + 60;
      en = (int64_t)daysFromCivil(y, 10, wcLastSun(y, 10)) * 1440 + 60;
      dst = u >= st && u < en;
      break;
    case 2:
      st = (int64_t)daysFromCivil(y, 3, wcNthSun(y, 3, 2)) * 1440 + 120 - c.std;
      en = (int64_t)daysFromCivil(y, 11, wcNthSun(y, 11, 1)) * 1440 + 120 - (c.std + 60);
      dst = u >= st && u < en;
      break;
    case 3:
      st = (int64_t)daysFromCivil(y, 10, wcNthSun(y, 10, 1)) * 1440 + 120 - c.std;
      en = (int64_t)daysFromCivil(y, 4, wcNthSun(y, 4, 1)) * 1440 + 180 - (c.std + 60);
      dst = u >= st || u < en;
      break;
    default:
      st = (int64_t)daysFromCivil(y, 9, wcLastSun(y, 9)) * 1440 + 120 - c.std;
      en = (int64_t)daysFromCivil(y, 4, wcNthSun(y, 4, 1)) * 1440 + 180 - (c.std + 60);
      dst = u >= st || u < en;
      break;
  }
  return dst ? off + 60 : off;
}

static int wcKey[4] = {-1, -1, -1, -1};

static void wcDraw(int i, bool full) {
  const WcCity& c = WC_CITY[wcIdx(i)];
  const time_t utc = time(nullptr);
  const int off = wcOffset(c, utc);
  const time_t lt = utc + (time_t)off * 60;
  struct tm g;
  gmtime_r(&lt, &g);
  const int key = g.tm_hour * 100 + g.tm_min + wcIdx(i) * 10000;
  if (!full && key == wcKey[i]) return;
  wcKey[i] = key;
  const int X = 5 + (i & 1) * 118, Y = 22 + (i >> 1) * 108, W = 112, H = 104;
  const bool day = g.tm_hour >= 7 && g.tm_hour < 19;
  const uint16_t bg = day ? C_CARD : c565(mixRGB(th->card, th->bg, 150));
  tft.fillRoundRect(X, Y, W, H, 10, bg);
  tft.drawRoundRect(X, Y, W, H, 10, c565(mixRGB(th->card, th->a1, 110)));
  drawStr(c.name, X + W / 2, Y + 8, 2, 1, C_ACC2, bg);
  char b[16];
  int h = g.tm_hour;
  const bool pm = h >= 12;
  if (cfg.fmt12) { h %= 12; if (h == 0) h = 12; snprintf(b, sizeof b, "%d:%02d", h, g.tm_min); }
  else snprintf(b, sizeof b, "%02d:%02d", h, g.tm_min);
  tft.setTextDatum(MC_DATUM);
  tft.setTextColor(day ? C_TEXT : c565(mixRGB(th->text, th->dim, 150)), bg);
  tft.drawString(b, X + W / 2 - (cfg.fmt12 ? 10 : 0), Y + 44, 4);
  tft.setTextDatum(TL_DATUM);
  if (cfg.fmt12) drawStr(pm ? "PM" : "AM", X + W - 12, Y + 38, 2, 2, C_ACC, bg);
  snprintf(b, sizeof b, "%s %d", GIORNI[g.tm_wday], g.tm_mday);
  drawStr(b, X + W / 2, Y + 68, 2, 1, C_DIM, bg);
  const int dl = off - wcOffset(WC_CITY[0], utc);          // differenza rispetto all'ora di Roma
  if (dl == 0) snprintf(b, sizeof b, "ora locale");
  else if (dl % 60 == 0) snprintf(b, sizeof b, "%+d h", dl / 60);
  else snprintf(b, sizeof b, "%+d:%02d h", dl / 60, abs(dl) % 60);
  drawStr(b, X + W / 2, Y + 86, 2, 1, dl == 0 ? C_ACC : C_DIM, bg);
  // sole (giorno) o mezzaluna (notte) nell'angolo
  const int ix = X + W - 14, iy = Y + 14;
  if (day) {
    tft.fillCircle(ix, iy, 4, RGB565(255, 200, 60));
  } else {
    tft.fillCircle(ix, iy, 5, RGB565(225, 230, 255));
    tft.fillCircle(ix + 3, iy - 2, 5, bg);
  }
}

void wcFull() {
  tft.fillScreen(C_BG);
  drawStr("OROLOGI NEL MONDO", 120, 3, 2, 1, C_ACC2, C_BG);
  for (int i = 0; i < 4; i++) wcKey[i] = -1;
  if (time(nullptr) < 1700000000) {
    drawStr("Sincronizzo l'ora...", 120, 112, 2, 1, C_DIM, C_BG);
    return;
  }
  for (int i = 0; i < 4; i++) wcDraw(i, true);
}

void wcTick() {
  static uint32_t last = 0;
  if (millis() - last < 500) return;
  last = millis();
  if (time(nullptr) < 1700000000) return;
  const bool first = wcKey[0] == -1;
  for (int i = 0; i < 4; i++) wcDraw(i, first);
}

// ---------------------------------------------------------- POMODORO: XP -------
// Ogni pomodoro completato vale 25 XP; raggiungere l'obiettivo del giorno vale 50 XP in piu'.
struct XpData {
  uint32_t xp = 0, total = 0;
  uint16_t badges = 0, streak = 0;
  int32_t lastDay = 0, goalDay = 0;
  uint8_t wk[7] = {0, 0, 0, 0, 0, 0, 0};          // pomodori degli ultimi 7 giorni (0 = oggi)
};
static XpData xs;
static bool xpLoaded = false, xpDirty = false;
static bool xpCelPending = false, xpCelActive = false;
static char xpCelText[40] = "";
static uint32_t xpCelStart = 0, xpCelNext = 0;
static uint16_t xpCelFrame = 0;
static int xpShown = -1;

static const char* const XP_BADGE[8] = {"Primo pomodoro", "Dieci pomodori", "Maratoneta", "Leggenda", "Obiettivo!", "Serie di 3", "Serie di 7", "Livello 5"};
static const char* const XP_RANK[7] = {"Cucciolo", "Curioso", "Studioso", "Concentrato", "Maestro", "Guru", "Leggenda"};

static void xpLoad() {
  if (xpLoaded) return;
  xpLoaded = true;
  Preferences pf;
  pf.begin("nmtv", true);
  xs.xp = pf.getUInt("xpx", 0);
  xs.total = pf.getUInt("xpt", 0);
  xs.badges = pf.getUShort("xpb", 0);
  xs.streak = pf.getUShort("xps", 0);
  xs.lastDay = pf.getInt("xpd", 0);
  xs.goalDay = pf.getInt("xpq", 0);
  if (pf.getBytes("xpw", xs.wk, 7) != 7) memset(xs.wk, 0, 7);
  pf.end();
}
static void xpSave() {
  Preferences pf;
  pf.begin("nmtv", false);
  pf.putUInt("xpx", xs.xp);
  pf.putUInt("xpt", xs.total);
  pf.putUShort("xpb", xs.badges);
  pf.putUShort("xps", xs.streak);
  pf.putInt("xpd", xs.lastDay);
  pf.putInt("xpq", xs.goalDay);
  pf.putBytes("xpw", xs.wk, 7);
  pf.end();
}
void xpReset() {
  xs = XpData();
  xpLoaded = true;
  xpSave();
  xpDirty = true;
  xpCelPending = false;
  xpCelActive = false;
}
static int xpLevel(uint32_t xp) {
  int l = 1;
  while (xp >= 50UL * l * l && l < 99) l++;
  return l;
}
static int32_t xpToday() {
  struct tm t;
  if (!getTm(t)) return 0;
  return daysFromCivil(t.tm_year + 1900, t.tm_mon + 1, t.tm_mday);
}
static void xpRoll(int32_t today) {                // scorre la settimana se e' cambiato il giorno
  if (!today) return;
  if (xs.lastDay == 0) xs.lastDay = today;
  if (today > xs.lastDay) {
    const int32_t dl = today - xs.lastDay;
    if (dl >= 7) {
      memset(xs.wk, 0, 7);
    } else {
      for (int k = 6; k >= 0; k--) xs.wk[k] = (k >= dl) ? xs.wk[k - dl] : 0;
    }
    xs.lastDay = today;
  }
  if (xs.goalDay && xs.goalDay < today - 1) xs.streak = 0;   // ieri l'obiettivo e' mancato: la serie riparte
}
static int xpStreakNow() {
  const int32_t today = xpToday();
  return (xs.goalDay && today && xs.goalDay >= today - 1) ? xs.streak : 0;
}

// chiamata a ogni pomodoro di lavoro concluso
void xpOnPomodoro() {
  xpLoad();
  const int lvOld = xpLevel(xs.xp);
  const int32_t today = xpToday();
  const uint16_t oldB = xs.badges;
  char msg[40] = "";
  xs.total++;
  xs.xp += 25;
  if (today) {
    xpRoll(today);
    if (xs.wk[0] < 250) xs.wk[0]++;
    if (xs.wk[0] >= cfg.xpGoal && xs.goalDay != today) {
      xs.streak = (xs.goalDay == today - 1) ? (uint16_t)(xs.streak + 1) : 1;
      xs.goalDay = today;
      xs.xp += 50;
      xs.badges |= 1u << 4;
      snprintf(msg, sizeof msg, "Obiettivo raggiunto!");
    }
  }
  const int lvNew = xpLevel(xs.xp);
  if (xs.total >= 1) xs.badges |= 1u << 0;
  if (xs.total >= 10) xs.badges |= 1u << 1;
  if (xs.total >= 50) xs.badges |= 1u << 2;
  if (xs.total >= 100) xs.badges |= 1u << 3;
  if (xpStreakNow() >= 3) xs.badges |= 1u << 5;
  if (xpStreakNow() >= 7) xs.badges |= 1u << 6;
  if (lvNew >= 5) xs.badges |= 1u << 7;
  const uint16_t gained = xs.badges & ~oldB;
  if (!msg[0] && gained) {
    for (int i = 0; i < 8; i++)
      if ((gained >> i) & 1u) { snprintf(msg, sizeof msg, "Badge: %s", XP_BADGE[i]); break; }
  }
  if (lvNew > lvOld) snprintf(msg, sizeof msg, "Livello %d raggiunto!", lvNew);
  xpSave();
  xpDirty = true;
  if (msg[0]) {
    snprintf(xpCelText, sizeof xpCelText, "%s", msg);
    xpCelPending = true;
  }
}
bool xpCelebrating() { return xpCelPending || xpCelActive; }
void xpEndCelebration() {
  xpCelPending = false;
  xpCelActive = false;
}

static void xpBadgeIcon(int cx, int cy, int i, bool on) {
  if (!on) {
    tft.drawCircle(cx, cy, 10, C_TRACK);
    return;
  }
  static const uint32_t COL[8] = {0xFF6B5A, 0xFFB347, 0x6CC7FF, 0xFFD54A, 0x3DDC84, 0xFF4FA0, 0xB68CFF, 0x00E5FF};
  const uint16_t c = c565(COL[i & 7]);
  tft.fillCircle(cx, cy, 10, c);
  tft.drawCircle(cx, cy, 10, C_TEXT);
  tft.fillCircle(cx, cy, 4, C_BG);
  tft.fillCircle(cx - 3, cy - 3, 2, C_TEXT);
}

void xpFull() {
  xpLoad();
  const int32_t today = xpToday();
  if (today) xpRoll(today);
  tft.fillScreen(C_BG);
  const int lv = xpLevel(xs.xp);
  char b[40];
  snprintf(b, sizeof b, "LIVELLO %d", lv);
  drawStr(b, 120, 2, 4, 1, C_ACC, C_BG);
  drawStr(XP_RANK[lv > 7 ? 6 : lv - 1], 120, 30, 2, 1, C_DIM, C_BG);
  // barra XP verso il livello successivo
  const uint32_t lo = 50UL * (lv - 1) * (lv - 1), hi = 50UL * lv * lv;
  const int W = 200;
  tft.fillRoundRect(20, 50, W, 14, 7, C_TRACK);
  const int px = (int)((uint64_t)W * (xs.xp - lo) / (hi - lo));
  if (px > 0) tft.fillRoundRect(20, 50, px < 8 ? 8 : px, 14, 7, C_ACC);
  snprintf(b, sizeof b, "%lu / %lu XP", (unsigned long)xs.xp, (unsigned long)hi);
  drawStr(b, 120, 68, 2, 1, C_TEXT, C_BG);
  // obiettivo di oggi
  const int goal = cfg.xpGoal, done = xs.wk[0];
  snprintf(b, sizeof b, "Oggi %d/%d", done, goal);
  drawStr(b, 8, 90, 2, 0, done >= goal ? RGB565(70, 220, 140) : C_TEXT, C_BG);
  for (int i = 0; i < goal && i < 12; i++) {
    const int x = 232 - (goal > 12 ? 12 : goal) * 11 + i * 11;
    if (i < done) tft.fillRoundRect(x, 92, 8, 12, 2, done >= goal ? RGB565(70, 220, 140) : RGB565(255, 86, 64));
    else tft.drawRoundRect(x, 92, 8, 12, 2, C_TRACK);
  }
  snprintf(b, sizeof b, "Serie %d g", xpStreakNow());
  drawStr(b, 8, 108, 2, 0, xpStreakNow() ? RGB565(255, 170, 60) : C_DIM, C_BG);
  snprintf(b, sizeof b, "Totale %lu", (unsigned long)xs.total);
  drawStr(b, 232, 108, 2, 2, C_DIM, C_BG);
  // statistiche della settimana
  int mx = goal;
  for (int k = 0; k < 7; k++) if (xs.wk[k] > mx) mx = xs.wk[k];
  struct tm t;
  const int wd = getTm(t) ? t.tm_wday : 0;
  static const char DL[8] = "DLMMGVS";
  const int base = 184, hmax = 40;
  for (int k = 0; k < 7; k++) {
    const int day = 6 - k;                             // colonna k = giorno (6-k) fa: l'ultima e' oggi
    const int x = 15 + k * 30;
    const int v = xs.wk[day];
    const int hgt = v * hmax / mx;
    tft.fillRoundRect(x, base - 3, 22, 3, 1, C_TRACK);
    if (v > 0) {
      tft.fillRoundRect(x, base - (hgt < 4 ? 4 : hgt), 22, hgt < 4 ? 4 : hgt, 3, day == 0 ? C_ACC : C_ACC2);
      char nb[6];
      snprintf(nb, sizeof nb, "%d", v);
      drawStr(nb, x + 11, base - (hgt < 4 ? 4 : hgt) - 16, 2, 1, C_TEXT, C_BG);
    }
    const char l[2] = {DL[(wd - day + 7) % 7], 0};
    drawStr(l, x + 11, 188, 2, 1, day == 0 ? C_ACC : C_DIM, C_BG);
  }
  const int gy = base - goal * hmax / mx;
  for (int x = 10; x < 230; x += 8) tft.drawFastHLine(x, gy, 4, c565(mixRGB(th->bg, th->a1, 120)));
  // badge
  for (int i = 0; i < 8; i++) xpBadgeIcon(24 + i * 27, 222, i, (xs.badges >> i) & 1u);
  xpShown = (int)xs.total;
  xpDirty = false;
}

static void xpCelDraw(bool full) {
  if (full) {
    tft.fillScreen(C_BG);
    drawStr("BRAVO!", 120, 3, 4, 1, C_ACC, C_BG);
    tft.fillRect(0, 196, 240, 44, C_BG);
    tft.setTextDatum(MC_DATUM);
    tft.setTextColor(C_TEXT, C_BG);
    tft.drawString(xpCelText, 120, 208, tft.textWidth(xpCelText, 4) <= 232 ? 4 : 2);
    tft.setTextDatum(TL_DATUM);
    char b[40];
    snprintf(b, sizeof b, "%lu XP - livello %d", (unsigned long)xs.xp, xpLevel(xs.xp));
    drawStr(b, 120, 224, 2, 1, C_DIM, C_BG);
  }
  const bibi::Scene sc = {bibi::ST_PARTY, bibi::SKY_PARTY, 0};
  tft.setSwapBytes(true);
  bibi::drawFrame(sc, xpCelFrame, th->bg, bbCol, bbRow, 8, 31);
}

void xpTick() {
  if (xpCelPending && !xpCelActive) {              // inizia la festa di Bibi
    xpCelPending = false;
    xpCelActive = true;
    xpCelStart = millis();
    xpCelFrame = 0;
    xpCelDraw(true);
    xpCelNext = millis() + 120;
    return;
  }
  if (xpCelActive) {
    if (millis() - xpCelStart > 9000UL) {
      xpCelActive = false;
      xpFull();
      return;
    }
    if ((int32_t)(millis() - xpCelNext) >= 0) {
      xpCelNext = millis() + 120;
      xpCelFrame++;
      xpCelDraw(false);
    }
    return;
  }
  if (xpDirty) xpFull();
}

// ------------------------------------------------------------- BIBI AI ---------
// Assistente AI: scrivi a Bibi dall'interfaccia web; sul display pensa, risponde e cambia espressione.
static uint32_t aiSeen = 0xFFFFFFFF, aiNextFrame = 0;
static uint16_t aiFrame = 0;
static int aiView = 0, aiQuick = 0;
static bool aiWasBusy = false;
static String aiLastKey;

static const char* const AI_QUICK[4] = {
  "Commenta il meteo di oggi e di domani.",
  "Come sta l'aria oggi? Commenta qualita dell'aria e UV.",
  "Commenta l'andamento delle criptovalute.",
  "Dammi un consiglio per la giornata in base a meteo e orario."};

static void aiScene(uint8_t mood, bool talk, bibi::Scene& sc) {
  using namespace bibi;
  const bool night = nightActive();
  sc.variant = 0;
  if (talk && (mood == 0 || mood == 1)) { sc.st = ST_TALK; sc.sky = night ? SKY_NIGHT : SKY_DAY; return; }
  switch (mood) {
    case 1: sc.st = ST_HAPPY; sc.sky = SKY_DAY; sc.variant = 3; break;
    case 2: sc.st = ST_PARTY; sc.sky = SKY_PARTY; break;
    case 3: sc.st = ST_WOW; sc.sky = SKY_DAY; break;
    case 4: sc.st = ST_SAD; sc.sky = SKY_CLOUD; break;
    case 5: sc.st = ST_THINK; sc.sky = SKY_DAY; break;
    case 6: sc.st = ST_SLEEP; sc.sky = SKY_NIGHT; break;
    case 7: sc.st = ST_COLD; sc.sky = SKY_CLOUD; break;
    case 8: sc.st = ST_HOT; sc.sky = SKY_DAY; break;
    case 9: sc.st = ST_RAIN; sc.sky = SKY_RAIN; break;
    case 10: sc.st = ST_SNOW; sc.sky = SKY_SNOW; break;
    case 11: sc.st = ST_STORM; sc.sky = SKY_RAIN; break;
    case 12: sc.st = ST_PUMP; sc.sky = SKY_PUMP; break;
    case 13: sc.st = ST_CRASH; sc.sky = SKY_CRASH; break;
    case 14: sc.st = ST_MASK; sc.sky = SKY_SMOG; break;
    default: sc.st = ST_HAPPY; sc.sky = night ? SKY_NIGHT : SKY_DAY; sc.variant = (uint8_t)(aiFrame / 40 % 2); break;
  }
}

// testo ASCII su 2 righe (font 2, 232 px)
static void aiWrap(const String& utf8, String& l1, String& l2) {
  char buf[220];
  noteCopy(buf, sizeof buf, utf8.c_str());
  l1 = "";
  l2 = "";
  String cur;
  bool second = false;
  char* save = nullptr;
  for (char* w = strtok_r(buf, " ", &save); w; w = strtok_r(nullptr, " ", &save)) {
    String t = cur.length() ? cur + " " + w : String(w);
    if (tft.textWidth(t, 2) <= 232) { cur = t; continue; }
    if (!second) {
      l1 = cur;
      second = true;
      cur = w;
    } else {
      l2 = cur;
      while (l2.length() > 3 && tft.textWidth(l2 + "...", 2) > 232) l2 = l2.substring(0, l2.length() - 1);
      l2 += "...";
      return;
    }
  }
  if (!second) l1 = cur;
  else l2 = cur;
}

// quale messaggio mostrare adesso: ritorna scena, righe e sottotitolo
static void aiCompose(bibi::Scene& sc, String& l1, String& l2, String& sub) {
  String shown;
  uint8_t mood = 0;
  bool talk = false, thinking = false;
  sub = "";
  xSemaphoreTake(mtx, portMAX_DELAY);
  const uint8_t st = aiState;
  const String err = aiErr;
  if (st != 0) {
    thinking = true;
  } else if (err.length()) {
    shown = err;
  } else if (aiView > 0) {
    int n = 0;
    for (int i = aiHistN - 1; i >= 0; i--)
      if (!aiHist[i].user && ++n == aiView + 1) {
        String lg;
        aiParse(aiHist[i].raw, mood, shown, lg);
        break;
      }
    sub = "Risposta precedente";
  } else if (aiShort.length()) {
    shown = aiShort;
    mood = aiMood;
    talk = millis() - aiReplyAt < 2500UL;
  } else if (aiDailyText.length() && aiDailyKey == aiDayKey()) {
    shown = aiDailyText;
    mood = aiDailyMood;
    sub = "Frase del giorno";
  }
  xSemaphoreGive(mtx);
  if (thinking) {
    sc.st = bibi::ST_THINK;
    sc.sky = bibi::SKY_DAY;
    sc.variant = 0;
    l1 = "Bibi sta pensando...";
    l2 = "";
    return;
  }
  if (err.length()) {
    sc.st = bibi::ST_SAD;
    sc.sky = bibi::SKY_CLOUD;
    sc.variant = 0;
    aiWrap(err, l1, l2);
    sub = "Controlla Bibi AI nel web";
    return;
  }
  if (!shown.length()) {
    sc.st = bibi::ST_HAPPY;
    sc.sky = nightActive() ? bibi::SKY_NIGHT : bibi::SKY_DAY;
    sc.variant = 1;
    l1 = "Scrivimi dal web!";
    l2 = WiFi.status() == WL_CONNECTED ? WiFi.localIP().toString() : String("");
    sub = "Avanti: un commento di Bibi";
    return;
  }
  aiScene(mood, talk, sc);
  aiWrap(shown, l1, l2);
}

static void aiDrawText(const String& l1, const String& l2, const String& sub) {
  tft.fillRect(0, 196, 240, 44, C_BG);
  tft.setTextDatum(MC_DATUM);
  tft.setTextColor(C_TEXT, C_BG);
  if (l2.length() || !sub.length()) {
    tft.drawString(l1, 120, 205, 2);
    if (l2.length()) tft.drawString(l2, 120, 223, 2);
  } else {
    tft.drawString(l1, 120, 205, 2);
  }
  if (sub.length() && !l2.length()) {
    tft.setTextColor(C_DIM, C_BG);
    tft.drawString(sub, 120, 224, 2);
  } else if (sub.length()) {
    tft.setTextColor(C_DIM, C_BG);
    tft.drawString(sub, 232, 190, 1);
  }
  tft.setTextDatum(TL_DATUM);
}

static void aiRender(bool full) {
  bibi::Scene sc;
  String l1, l2, sub;
  aiCompose(sc, l1, l2, sub);
  const String key = l1 + "|" + l2 + "|" + sub;
  if (full || key != aiLastKey) {
    aiLastKey = key;
    aiDrawText(l1, l2, sub);
  }
  tft.setSwapBytes(true);
  bibi::drawFrame(sc, aiFrame, th->bg, bbCol, bbRow, 8, 31);
}

void aiFullScreen() {
  tft.fillScreen(C_BG);
  drawStr("BIBI AI", 120, 3, 4, 1, C_ACC, C_BG);
  aiFrame = 0;
  aiSeen = aiVer;
  aiLastKey = "";
  aiRender(true);
  aiNextFrame = millis() + 120;
}

void aiTickScreen() {
  const uint32_t ms = millis();
  if (aiVer != aiSeen) {                         // e' arrivata una risposta (o un errore)
    aiSeen = aiVer;
    if (aiWasBusy && aiState == 0) aiView = 0;
  }
  aiWasBusy = aiState != 0;
  if ((int32_t)(ms - aiNextFrame) < 0) return;
  aiNextFrame = ms + 120;
  aiFrame++;
  aiRender(false);
}

void aiGesture(Gesture g) {
  if (g == G_SINGLE) {                           // un commento rapido di Bibi, a rotazione
    if (aiState == 0) {
      aiView = 0;
      aiAsk(AI_QUICK[aiQuick], 1);
      aiQuick = (aiQuick + 1) % 4;
    }
  } else if (g == G_DOUBLE) {                    // rilegge le risposte precedenti
    int n = 0;
    xSemaphoreTake(mtx, portMAX_DELAY);
    for (int i = 0; i < aiHistN; i++) if (!aiHist[i].user) n++;
    xSemaphoreGive(mtx);
    aiView = n > 1 ? (aiView + 1) % n : 0;
  }
}

// icona del menu: il viso di Bibi con il fumetto "AI"
void iconBibiAi(int cx, int cy) {
  iconBibi(cx - 6, cy + 8);
  tft.fillRoundRect(cx + 10, cy - 62, 54, 30, 9, C_ACC);
  tft.fillTriangle(cx + 18, cy - 34, cx + 32, cy - 34, cx + 16, cy - 24, C_ACC);
  tft.setTextDatum(MC_DATUM);
  tft.setTextColor(C_BG, C_ACC);
  tft.drawString("AI", cx + 37, cy - 47, 4);
  tft.setTextDatum(TL_DATUM);
}

// ----------------------------------------------------------- RADAR VOLI --------
static const int FR_CX = 120, FR_CY = 112, FR_R = 82;
static Plane fp[FL_MAX];
static int fpN = 0, fpSel = 0;
static uint32_t flSeen = 0xFFFFFFFF, flNextFrame = 0;
static int flAng = 0;
static int16_t flPx[FL_MAX], flPy[FL_MAX];
static bool flDrawn[FL_MAX];
static int flPrevAng = -1;
static bool flFirst = true;

static void flSync() {
  char sel[9] = "";
  if (fpSel >= 0 && fpSel < fpN) strcpy(sel, fp[fpSel].cs);
  xSemaphoreTake(mtx, portMAX_DELAY);
  for (int i = 0; i < flShN; i++) fp[i] = flSh[i];
  fpN = flShN;
  xSemaphoreGive(mtx);
  fpSel = 0;
  for (int i = 0; i < fpN; i++)
    if (sel[0] && !strcmp(fp[i].cs, sel)) { fpSel = i; break; }
  strcpy(gFlWant, fpN ? fp[fpSel].cs : "");
}

static void flXY(const Plane& p, uint32_t now, int& x, int& y) {
  const float dt = (now - p.t) / 1000.0f;
  const float km = p.gs * dt / 3600.0f, a = p.trk * 0.0174533f;
  const float lat = p.lat + km * cosf(a) / 110.57f;
  const float lon = p.lon + km * sinf(a) / (111.32f * cosf(cfg.lat * 0.0174533f));
  const float dx = (lon - cfg.lon) * 111.32f * cosf(cfg.lat * 0.0174533f), dy = (lat - cfg.lat) * 110.57f;
  x = FR_CX + (int)lroundf(dx / cfg.flKm * FR_R);
  y = FR_CY - (int)lroundf(dy / cfg.flKm * FR_R);
}

static uint16_t flColor(float altM) {
  return altM < 3000 ? RGB565(70, 220, 140) : (altM < 8000 ? RGB565(255, 200, 60) : RGB565(120, 205, 255));
}

static void flTitle() {
  tft.fillRect(0, 0, 240, 17, C_BG);
  drawStr("RADAR VOLI", 6, 0, 2, 0, C_ACC2, C_BG);
  char b[32];
  if (fpN) snprintf(b, sizeof b, "%d aerei - %d km", fpN, (int)cfg.flKm);
  else snprintf(b, sizeof b, "%d km", (int)cfg.flKm);
  drawStr(b, 234, 0, 2, 2, C_DIM, C_BG);
}

static void flPanel() {
  tft.fillRect(0, 195, 240, 45, C_BG);
  tft.drawFastHLine(8, 195, 224, C_TRACK);
  if (fpN == 0) {
    String s;
    if (!cfg.geo) s = "Attendo la posizione...";
    else if (flStat == 2) s = "Dati voli non disponibili";
    else if (flStat == 0) s = "Cerco aerei...";
    else s = "Nessun aereo entro " + String((int)cfg.flKm) + " km";
    drawStr(s, 120, 210, 2, 1, C_DIM, C_BG);
    return;
  }
  const Plane& p = fp[fpSel];
  char alt[14], spd[14];
  snprintf(alt, sizeof alt, "%d m", (int)lroundf(p.alt));
  snprintf(spd, sizeof spd, "%d km/h", (int)lroundf(p.gs));
  drawStr(p.cs, 8, 198, 4, 0, C_TEXT, C_BG);
  const int fa = strW(p.cs, 4) + strW(alt, 4) > 222 ? 2 : 4;
  drawStr(alt, 232, fa == 4 ? 198 : 204, fa, 2, flColor(p.alt), C_BG);
  String rt;
  if (p.rt == 1) {
    rt = p.org[0] ? String(p.org) + " > " + p.dst : String("a ") + p.dst;
    if (p.city[0]) rt += String(" ") + p.city;
  } else if (p.rt == 0) {
    rt = "Cerco la rotta...";
  } else {
    rt = "Rotta sconosciuta";
  }
  while (rt.length() > 4 && strW(rt, 2) > 146) rt = rt.substring(0, rt.length() - 1);
  drawStr(rt, 8, 223, 2, 0, p.rt == 1 ? C_ACC : C_DIM, C_BG);
  drawStr(spd, 232, 223, 2, 2, C_DIM, C_BG);
}

static void flRings() {
  const uint16_t r1 = c565(mixRGB(th->bg, th->a1, 150)), r2 = c565(mixRGB(th->bg, th->a1, 70));
  tft.drawFastHLine(FR_CX - FR_R, FR_CY, 2 * FR_R + 1, r2);
  tft.drawFastVLine(FR_CX, FR_CY - FR_R, 2 * FR_R + 1, r2);
  tft.drawCircle(FR_CX, FR_CY, FR_R / 3, r2);
  tft.drawCircle(FR_CX, FR_CY, FR_R * 2 / 3, r2);
  tft.drawCircle(FR_CX, FR_CY, FR_R, r1);
  tft.drawCircle(FR_CX, FR_CY, FR_R + 1, r1);
  tft.fillCircle(FR_CX, FR_CY, 3, C_ACC);
}

static void flSweep(int ang, bool erase) {
  for (int k = 0; k < 5; k++) {
    const float a = (ang - k * 5) * 0.0174533f;
    const int x = FR_CX + (int)lroundf(sinf(a) * (FR_R - 1)), y = FR_CY - (int)lroundf(cosf(a) * (FR_R - 1));
    tft.drawLine(FR_CX, FR_CY, x, y, erase ? C_BG : c565(mixRGB(th->bg, th->a1, (uint8_t)(255 - k * 50))));
  }
}

static void flPlaneDraw(int i, uint32_t now) {
  int x, y;
  flXY(fp[i], now, x, y);
  const int dx = x - FR_CX, dy = y - FR_CY;
  if (dx * dx + dy * dy > FR_R * FR_R) { flDrawn[i] = false; return; }
  const float a = fp[i].trk * 0.0174533f;
  const float sx = sinf(a), cy_ = -cosf(a);
  const uint16_t col = flColor(fp[i].alt);
  tft.fillTriangle(x + (int)lroundf(sx * 6), y + (int)lroundf(cy_ * 6),
                   x + (int)lroundf(-sx * 3 - cy_ * 3), y + (int)lroundf(-cy_ * 3 + sx * 3),
                   x + (int)lroundf(-sx * 3 + cy_ * 3), y + (int)lroundf(-cy_ * 3 - sx * 3), col);
  if (i == fpSel) {
    tft.drawCircle(x, y, 9, C_TEXT);
    drawStr(fp[i].cs, x < FR_CX ? x + 12 : x - 12, y - 7, 1, x < FR_CX ? 0 : 2, C_TEXT, C_BG);
  }
  flPx[i] = (int16_t)x;
  flPy[i] = (int16_t)y;
  flDrawn[i] = true;
}

static void flFrame() {
  const uint32_t now = millis();
  if (flPrevAng >= 0) flSweep(flPrevAng, true);
  for (int i = 0; i < FL_MAX; i++)
    if (flDrawn[i]) {
      tft.fillCircle(flPx[i], flPy[i], 10, C_BG);
      if (i == fpSel) tft.fillRect(flPx[i] - 52, flPy[i] - 8, 104, 10, C_BG);
      flDrawn[i] = false;
    }
  flRings();
  for (int i = 0; i < fpN; i++) flPlaneDraw(i, now);
  flAng = (flAng + 6) % 360;
  flSweep(flAng, false);
  flPrevAng = flAng;
}

void flightFull() {
  gFlOpen = true;
  tft.fillScreen(C_BG);
  flSync();
  flSeen = flVer;
  for (int i = 0; i < FL_MAX; i++) flDrawn[i] = false;
  flPrevAng = -1;
  flTitle();
  flPanel();
  flFrame();
  flNextFrame = millis() + 80;
}

void flightTick() {
  gFlOpen = true;
  if (flVer != flSeen) {
    flSeen = flVer;
    flSync();
    flTitle();
    flPanel();
  }
  if ((int32_t)(millis() - flNextFrame) < 0) return;
  flNextFrame = millis() + 80;
  flFrame();
}

void flightStep(int d) {
  if (fpN < 2) return;
  fpSel = (fpSel + d + fpN) % fpN;
  strcpy(gFlWant, fp[fpSel].cs);
  flPanel();
}

// icona del menu: radar con un aereo
void iconFlight(int cx, int cy) {
  tft.drawCircle(cx, cy, 52, C_ACC);
  tft.drawCircle(cx, cy, 34, c565(mixRGB(th->bg, th->a1, 140)));
  tft.drawCircle(cx, cy, 16, c565(mixRGB(th->bg, th->a1, 110)));
  tft.drawFastHLine(cx - 52, cy, 105, c565(mixRGB(th->bg, th->a1, 90)));
  tft.drawFastVLine(cx, cy - 52, 105, c565(mixRGB(th->bg, th->a1, 90)));
  tft.fillTriangle(cx, cy, cx + 50, cy - 14, cx + 38, cy - 34, c565(mixRGB(th->bg, th->a1, 90)));   // raggio del radar
  tft.drawLine(cx, cy, cx + 50, cy - 14, C_ACC);
  // aereo visto dall'alto
  const uint16_t pc = RGB565(255, 230, 120);
  const int px = cx - 20, py = cy + 14;
  tft.fillRoundRect(px - 2, py - 14, 5, 28, 2, pc);
  tft.fillTriangle(px, py - 3, px - 17, py + 9, px + 17, py + 9, pc);
  tft.fillTriangle(px, py + 8, px - 8, py + 16, px + 8, py + 16, pc);
  tft.fillCircle(cx + 28, cy - 30, 3, RGB565(255, 86, 64));
}

// ------------------------------------------------- RADAR PIOGGIA E ALLERTE ----
// Quarta funzione del Meteo: radar polare delle prossime 12 ore (un settore per ora, in senso orario da "adesso"),
// probabilita' di pioggia, temporali con fulmini animati e allerte calcolate sulle previsioni di Open-Meteo.
static const int RD_CX = 68, RD_CY = 92, RD_R = 56;
static uint32_t rdNext = 0;
static uint16_t rdFrame = 0;
static int rdSweep = 0;

static uint16_t rdDisk() { return c565(mixRGB(th->bg, th->card, 170)); }

static uint16_t rdColor(float mm, int pp) {   // intensita' della pioggia; piu' e' probabile, piu' il colore e' vivo
  uint32_t c;
  if (mm < 0.2f) c = 0x4A78C8;
  else if (mm < 1.0f) c = 0x5AAEFF;
  else if (mm < 4.0f) c = 0x2D6BFF;
  else if (mm < 10.0f) c = 0x9650FF;
  else c = 0xFF4678;
  return c565(mixRGB(th->card, c, (uint8_t)(70 + pp * 185 / 100)));
}

static void rdPt(float a, float r, int& x, int& y) {   // angolo in gradi dall'alto, in senso orario
  x = RD_CX + (int)lroundf(sinf(a * 0.0174533f) * r);
  y = RD_CY - (int)lroundf(cosf(a * 0.0174533f) * r);
}

static void rdBolt(int x, int y, uint16_t c) {
  tft.fillTriangle(x + 2, y - 8, x - 4, y + 1, x, y + 1, c);
  tft.fillTriangle(x - 1, y - 1, x + 4, y - 1, x - 3, y + 8, c);
}

static void rdRadar() {
  const uint16_t disk = rdDisk();
  const uint16_t grid = c565(mixRGB(th->card, th->a1, 90));
  for (int k = 0; k < 12; k++) {
    const float mm = W.pr[k];
    const int pp = W.pp[k];
    float r;
    if (mm >= 0.2f) r = RD_R * (0.24f + 0.76f * fminf(1.0f, sqrtf(mm / 8.0f)));
    else if (pp >= 30) r = RD_R * 0.18f;
    else r = 0;
    const uint16_t col = rdColor(mm, pp);
    for (int s = 0; s < 3; s++) {                       // ogni settore e' disegnato in 3 passi da 10 gradi
      const float a0 = k * 30.0f + s * 10.0f, a1 = a0 + 10.0f;
      int x0, y0, x1, y1, X0, Y0, X1, Y1;
      rdPt(a0, r, x0, y0);
      rdPt(a1, r, x1, y1);
      rdPt(a0, RD_R, X0, Y0);
      rdPt(a1, RD_R, X1, Y1);
      if (r > 0) {
        tft.fillTriangle(RD_CX, RD_CY, x0, y0, x1, y1, col);
        tft.fillTriangle(x0, y0, X0, Y0, X1, Y1, disk);
        tft.fillTriangle(x0, y0, X1, Y1, x1, y1, disk);
      } else {
        tft.fillTriangle(RD_CX, RD_CY, X0, Y0, X1, Y1, disk);
      }
    }
  }
  tft.drawCircle(RD_CX, RD_CY, RD_R / 3, grid);
  tft.drawCircle(RD_CX, RD_CY, RD_R * 2 / 3, grid);
  tft.drawCircle(RD_CX, RD_CY, RD_R, c565(mixRGB(th->card, th->a1, 170)));
  tft.drawCircle(RD_CX, RD_CY, RD_R + 1, c565(mixRGB(th->card, th->a1, 120)));
  for (int a = 0; a < 360; a += 90) {                   // croce: adesso, +3 h, +6 h, +9 h
    int x, y;
    rdPt((float)a, RD_R, x, y);
    tft.drawLine(RD_CX, RD_CY, x, y, grid);
  }
  for (int k = 0; k < 12; k++)                          // fulmini che lampeggiano nei settori con temporale
    if (W.th[k]) {
      if (((rdFrame + k * 3) % 10) >= 6) continue;
      int x, y;
      float r = RD_R * 0.62f;
      if (W.pr[k] >= 0.2f) r = fminf(RD_R - 9.0f, RD_R * (0.24f + 0.76f * fminf(1.0f, sqrtf(W.pr[k] / 8.0f))) + 4.0f);
      rdPt(k * 30.0f + 15.0f, r, x, y);
      rdBolt(x, y, W.th[k] == 2 ? RGB565(255, 120, 60) : RGB565(255, 226, 70));
    }
  for (int t = 0; t < 4; t++) {                         // raggio che gira, con scia
    int x, y;
    rdPt((float)(rdSweep - t * 5), RD_R - 1, x, y);
    tft.drawLine(RD_CX, RD_CY, x, y, c565(mixRGB(th->card, th->a1, (uint8_t)(255 - t * 60))));
  }
  tft.fillCircle(RD_CX, RD_CY, 3, C_ACC);
}

static void rdIcon() {                                   // nuvoletta animata nel pannello (pioggia, fulmine)
  const int X = 152, Y = 120, W_ = 82, H_ = 34;
  tft.fillRect(X, Y, W_, H_, C_BG);
  const bool thun = W.th[0] > 0 || W.th[1] > 0;
  const bool rain = W.pr[0] >= 0.2f || W.pp[0] >= 50;
  const uint16_t cl = thun ? c565(0x7C86A8) : c565(0xA9B4CC);
  const int cx = X + 41, cy = Y + 10;
  tft.fillCircle(cx - 12, cy + 2, 7, cl);
  tft.fillCircle(cx, cy - 3, 10, cl);
  tft.fillCircle(cx + 12, cy + 2, 7, cl);
  tft.fillRect(cx - 12, cy + 2, 25, 7, cl);
  if (rain) {
    for (int i = 0; i < 5; i++) {
      const int dx = cx - 16 + i * 8, dy = ((rdFrame * 2 + i * 7) % 18);
      tft.drawLine(dx, cy + 10 + dy / 2, dx - 2, cy + 14 + dy / 2, RGB565(90, 170, 255));
    }
  }
  if (thun && (rdFrame % 12) < 5) rdBolt(cx + 2, cy + 16, RGB565(255, 226, 70));
}

static void rdPanel() {
  tft.fillRect(146, 24, 94, 96, C_BG);
  int pm = 0;
  for (int i = 0; i < 3; i++) if (W.pp[i] > pm) pm = W.pp[i];
  drawStr("PIOGGIA 3 ORE", 193, 30, 1, 1, C_DIM, C_BG);
  char b[24];
  snprintf(b, sizeof b, "%d%%", pm);
  drawStr(b, 193, 42, 4, 1, pm < 30 ? RGB565(70, 220, 140) : (pm < 60 ? RGB565(255, 200, 60) : RGB565(90, 170, 255)), C_BG);
  int when = -1;
  for (int i = 1; i < 12; i++)
    if (W.pr[i] >= 0.2f || W.pp[i] >= 60) { when = i; break; }
  if (W.pr[0] >= 0.2f) snprintf(b, sizeof b, "Piove ora");
  else if (when > 0) snprintf(b, sizeof b, "Tra %d h", when);
  else snprintf(b, sizeof b, "Asciutto");
  drawStr(b, 193, 72, 2, 1, C_TEXT, C_BG);
  drawStr("TEMPORALI", 193, 94, 1, 1, C_DIM, C_BG);
  int tw = -1;
  for (int i = 0; i < 12; i++) if (W.th[i]) { tw = i; break; }
  uint16_t tc = RGB565(70, 220, 140);
  if (tw == 0) { snprintf(b, sizeof b, "In corso"); tc = RGB565(255, 86, 64); }
  else if (tw > 0) { snprintf(b, sizeof b, "Tra %d h", tw); tc = RGB565(255, 200, 60); }
  else snprintf(b, sizeof b, "Nessuno");
  drawStr(b, 193, 104, 2, 1, tc, C_BG);
}

static void rdAlerts() {
  tft.fillRect(0, 156, 240, 84, C_BG);
  tft.drawFastHLine(8, 157, 224, C_TRACK);
  drawStr("ALLERTE METEO", 120, 161, 1, 1, C_DIM, C_BG);
  if (W.nAl == 0) {
    tft.fillCircle(78, 190, 5, RGB565(70, 220, 140));
    drawStr("Nessuna allerta", 126, 182, 2, 1, C_TEXT, C_BG);
  } else {
    for (int i = 0; i < W.nAl && i < 3; i++) {
      const int y = 174 + i * 18;
      const uint16_t c = W.alLv[i] >= 3 ? RGB565(255, 70, 70) : (W.alLv[i] == 2 ? RGB565(255, 140, 40) : RGB565(255, 205, 60));
      tft.fillCircle(14, y + 8, 5, c);
      String t = W.alTx[i];
      while (t.length() > 4 && strW(t, 2) > 204) t = t.substring(0, t.length() - 1);
      drawStr(t, 26, y, 2, 0, C_TEXT, C_BG);
    }
  }
  drawStr("calcolate dalle previsioni", 120, 229, 1, 1, C_TRACK, C_BG);
}

void rainFull() {
  tft.fillScreen(C_BG);
  drawStr("RADAR PIOGGIA", 120, 3, 2, 1, C_ACC2, C_BG);
  if (!W.valid || !W.rvalid) {
    String s = statusText();
    if (!s.length()) s = "In attesa dei dati";
    drawStr(s, 120, 110, 4, 1, C_DIM, C_BG);
    return;
  }
  drawStr("ora", RD_CX, 20, 1, 1, C_DIM, C_BG);
  drawStr("+3h", RD_CX + RD_R + 12, RD_CY - 4, 1, 1, C_DIM, C_BG);
  drawStr("+6h", RD_CX, RD_CY + RD_R + 6, 1, 1, C_DIM, C_BG);
  rdPanel();
  rdAlerts();
  rdFrame = 0;
  rdRadar();
  rdIcon();
  rdNext = millis() + 120;
}

void rainTick(bool dataChanged) {
  if (dataChanged) {
    rainFull();
    return;
  }
  if (!W.valid || !W.rvalid) return;
  if ((int32_t)(millis() - rdNext) < 0) return;
  rdNext = millis() + 120;
  rdFrame++;
  rdSweep = (rdSweep + 6) % 360;
  rdRadar();
  rdIcon();
}

// ------------------------------------------------------------- SPAZIO -------
// Meteo spaziale: brillamenti solari, indice Kp, vento solare, tempeste geomagnetiche e stima delle aurore.
static SpaceSh spD;
static uint32_t spSeen = 0xFFFFFFFF, spNextFrame = 0;
static int spFrame = 0;
static float spKpDisp = 0, spPrevShown = 0;
static bool spNeedleOn = false;
static int spPrevRay = 0, spPrevPulse = 0;
static bool spRayOn = false;
static int spProb = 0;                                    // probabilita' aurora stimata (%)
static bool spProbOk = false;

static const int SP_SX = 28, SP_SY = 52, SP_SR = 13;      // sole
static const int SP_GX = 180, SP_GY = 84;                 // centro del quadrante Kp
static const int SP_AY = 216, SP_AH = 22;                 // fascia dell'aurora (y iniziale e altezza)

static uint16_t mx565(uint16_t a, uint16_t b, uint8_t t) {   // t = peso di b (0..255)
  const int ra = (a >> 11) & 31, ga = (a >> 5) & 63, ba = a & 31;
  const int rb = (b >> 11) & 31, gb = (b >> 5) & 63, bb = b & 31;
  return (uint16_t)((((ra * (255 - t) + rb * t) / 255) << 11) | (((ga * (255 - t) + gb * t) / 255) << 5) | ((ba * (255 - t) + bb * t) / 255));
}
static uint16_t spGcol(int g) {
  static const uint16_t C[6] = {RGB565(70, 220, 140), RGB565(255, 226, 70), RGB565(255, 176, 40),
                                RGB565(255, 120, 40), RGB565(255, 70, 70), RGB565(200, 70, 255)};
  return C[g < 0 ? 0 : (g > 5 ? 5 : g)];
}
static uint16_t spKcol(int i) {                           // colore del segmento del quadrante (Kp i..i+1)
  static const uint16_t C[9] = {RGB565(70, 220, 140), RGB565(70, 220, 140), RGB565(90, 225, 120), RGB565(170, 225, 70),
                                RGB565(255, 226, 70), RGB565(255, 176, 40), RGB565(255, 110, 40), RGB565(255, 60, 100),
                                RGB565(200, 70, 255)};
  return C[i < 0 ? 0 : (i > 8 ? 8 : i)];
}
static uint16_t spFlareCol(const char* c) {
  if (c[0] == 'X') return RGB565(255, 60, 50);
  if (c[0] == 'M') return RGB565(255, 140, 40);
  return RGB565(255, 200, 50);
}
static bool spHave() { return spD.haveKp || spD.haveScale || spD.haveWind || spD.haveFlare; }

static String spAgo(uint32_t t) {
  const time_t n = time(nullptr);
  if (!t || n < 1700000000 || (uint32_t)n < t) return "";
  const long s = (long)n - (long)t;
  char b[20];
  if (s < 3600) snprintf(b, sizeof b, "%ld min fa", s / 60);
  else if (s < 86400) snprintf(b, sizeof b, "%ld h fa", s / 3600);
  else snprintf(b, sizeof b, "%ld g fa", s / 86400);
  return String(b);
}

static void spCalcProb() {                                // stima dalla latitudine geomagnetica e dal Kp attuale
  spProbOk = cfg.geo && spD.haveKp;
  if (!spProbOk) { spProb = 0; return; }
  const float r = 0.0174533f, pl = 80.8f * r, pn = -72.8f * r;
  const float la = cfg.lat * r, lo = cfg.lon * r;
  float s = sinf(la) * sinf(pl) + cosf(la) * cosf(pl) * cosf(lo - pn);
  if (s > 1) s = 1;
  if (s < -1) s = -1;
  const float gm = asinf(s) / r;                          // latitudine geomagnetica (dipolo)
  const float boundary = 66.0f - 2.3f * spD.kp;           // limite verso l'equatore dell'ovale aurorale
  const float p = 100.0f / (1.0f + expf(-((gm - boundary) + 3.0f) / 2.2f));
  spProb = (int)lroundf(p);
  if (spProb < 0) spProb = 0;
  if (spProb > 100) spProb = 100;
}

static void spSync() {
  xSemaphoreTake(mtx, portMAX_DELAY);
  spD = spSh;
  xSemaphoreGive(mtx);
  spCalcProb();
}

static void spSunRays(int ang, int pulse, uint16_t col) {
  for (int i = 0; i < 10; i++) {
    const float a = (ang + i * 36) * 0.0174533f;
    const int len = (i & 1) ? 4 + pulse : 7 + pulse;
    const float c = cosf(a), s = sinf(a);
    const int r0 = SP_SR + 2, r1 = SP_SR + 2 + len;
    tft.drawLine(SP_SX + (int)lroundf(c * r0), SP_SY + (int)lroundf(s * r0), SP_SX + (int)lroundf(c * r1), SP_SY + (int)lroundf(s * r1), col);
  }
}

static void spNeedle(float kp, uint16_t col) {
  const float a = (180.0f + 20.0f * kp) * 0.0174533f;
  const int x = SP_GX + (int)lroundf(cosf(a) * 31), y = SP_GY + (int)lroundf(sinf(a) * 31);
  tft.drawLine(SP_GX, SP_GY, x, y, col);
  tft.drawLine(SP_GX + 1, SP_GY, x + 1, y, col);
  tft.drawLine(SP_GX, SP_GY - 1, x, y - 1, col);
}

static void spGauge() {
  const int kb = (int)spD.kp;
  for (int i = 0; i < 9; i++) {
    const uint16_t full = spKcol(i);
    const uint16_t col = (spD.haveKp && i <= kb) ? full : mx565(full, C_BG, 175);
    for (int d = 1; d < 20; d++) {
      const float a = (180.0f + i * 20.0f + d) * 0.0174533f;
      const float c = cosf(a), s = sinf(a);
      tft.drawLine(SP_GX + (int)lroundf(c * 35), SP_GY + (int)lroundf(s * 35), SP_GX + (int)lroundf(c * 46), SP_GY + (int)lroundf(s * 46), col);
    }
  }
}

static uint16_t spWindCol(int v) {
  return v < 400 ? RGB565(70, 220, 140) : (v < 500 ? RGB565(170, 225, 70) : (v < 600 ? RGB565(255, 226, 70) : (v < 700 ? RGB565(255, 150, 50) : RGB565(255, 70, 70))));
}

static void spStatic() {
  tft.fillScreen(C_BG);
  drawStr("SPAZIO", 6, 0, 2, 0, C_ACC2, C_BG);
  drawStr("NOAA SWPC", 234, 4, 1, 2, C_DIM, C_BG);
  spRayOn = false;
  spNeedleOn = false;
  if (!spHave()) {
    drawStr(spStat == 2 ? "Dati non disponibili" : "Carico i dati...", 120, 112, 2, 1, C_DIM, C_BG);
    return;
  }
  // sole e brillamento
  const uint16_t sc = spD.haveFlare ? spFlareCol(spD.fcls) : RGB565(255, 200, 50);
  tft.fillCircle(SP_SX, SP_SY, SP_SR, sc);
  tft.fillCircle(SP_SX, SP_SY, 8, mx565(sc, 0xFFFF, 120));
  drawStr("FLARE", 56, 22, 1, 0, C_DIM, C_BG);
  if (spD.haveFlare) {
    drawStr(spD.fcls, 56, 32, 4, 0, sc, C_BG);
    drawStr(spAgo(spD.ftime), 56, 60, 1, 0, C_DIM, C_BG);
  } else {
    drawStr("--", 56, 32, 4, 0, C_DIM, C_BG);
  }
  if (spD.haveScale) {
    char b[20];
    snprintf(b, sizeof b, "Radio R%d", spD.R);
    drawStr(b, 56, 74, 1, 0, spGcol(spD.R), C_BG);
    snprintf(b, sizeof b, "Radiaz. S%d", spD.S);
    drawStr(b, 56, 86, 1, 0, spGcol(spD.S), C_BG);
  }
  // quadrante Kp
  drawStr("INDICE Kp", SP_GX, 22, 1, 1, C_DIM, C_BG);
  spGauge();
  drawStr("0", SP_GX - 41, SP_GY + 3, 1, 1, C_DIM, C_BG);
  drawStr("9", SP_GX + 41, SP_GY + 3, 1, 1, C_DIM, C_BG);
  if (spD.haveKp) {
    char b[16];
    snprintf(b, sizeof b, "Kp %.1f", spD.kp);
    drawStr(b, SP_GX, 90, 4, 1, spKcol((int)spD.kp), C_BG);
  }
  // vento solare
  drawStr("VENTO SOLARE", 6, 116, 1, 0, C_DIM, C_BG);
  if (spD.haveWind) {
    char b[16];
    snprintf(b, sizeof b, "%d", spD.wind);
    const int w = drawStr(b, 6, 126, 4, 0, spWindCol(spD.wind), C_BG);
    drawStr("km/s", 6 + w + 4, 134, 2, 0, C_DIM, C_BG);
    snprintf(b, sizeof b, "Bt %.1f nT", spD.bt);
    drawStr(b, 234, 124, 1, 2, C_TEXT, C_BG);
    snprintf(b, sizeof b, "Bz %.1f nT", spD.bz);
    drawStr(b, 234, 136, 1, 2, spD.bz <= -5 ? RGB565(255, 80, 80) : C_TEXT, C_BG);
    for (int i = 0; i < 228; i++)
      tft.drawFastVLine(6 + i, 152, 6, mx565(RGB565(70, 220, 140), RGB565(255, 70, 70), (uint8_t)(i * 255 / 227)));
    float f = (spD.wind - 250) / 550.0f;
    if (f < 0) f = 0;
    if (f > 1) f = 1;
    const int px = 6 + (int)(f * 227);
    tft.fillRect(px - 1, 148, 3, 14, C_TEXT);
  } else {
    drawStr("--", 6, 126, 4, 0, C_DIM, C_BG);
  }
  // tempesta geomagnetica
  static const char* const GN[6] = {"Nessuna tempesta", "Tempesta minore", "Tempesta moderata", "Tempesta forte", "Tempesta severa", "Tempesta estrema"};
  const int g = spD.haveScale ? spD.G : 0;
  const uint16_t gc = spGcol(g);
  tft.drawRoundRect(6, 166, 228, 30, 6, gc);
  tft.fillRoundRect(11, 170, 34, 22, 5, gc);
  char gb[8];
  snprintf(gb, sizeof gb, "G%d", g);
  drawStr(gb, 28, 174, 2, 1, C_BG, gc);
  drawStr(GN[g < 0 ? 0 : (g > 5 ? 5 : g)], 54, 168, 2, 0, C_TEXT, C_BG);
  if (spD.haveScale) {
    char b[28];
    snprintf(b, sizeof b, "Prossimi 3 giorni: G%d", spD.Gf);
    drawStr(b, 54, 184, 1, 0, spGcol(spD.Gf), C_BG);
  }
  // aurora
  drawStr("AURORA (STIMA)", 6, 202, 1, 0, C_DIM, C_BG);
  if (spProbOk) {
    char b[8];
    snprintf(b, sizeof b, "%d%%", spProb);
    drawStr(b, 234, 198, 2, 2, spProb < 10 ? C_DIM : (spProb < 40 ? RGB565(255, 226, 70) : RGB565(70, 255, 150)), C_BG);
  } else {
    drawStr("--", 234, 198, 2, 2, C_DIM, C_BG);
  }
  tft.fillRect(6, SP_AY, 228, SP_AH, C_BG);
}

static void spAurora() {
  const float t = spFrame * 0.09f;
  const int amp = 3 + (int)(spProb * 0.19f);               // piu' probabile = tendaggi piu' alti
  const uint16_t gr = RGB565(70, 255, 150), vi = RGB565(150, 110, 255);
  for (int i = 0; i < 228; i++) {
    const float v = 0.5f + 0.5f * sinf(i * 0.055f + t) * (0.6f + 0.4f * sinf(i * 0.021f - t * 0.7f));
    int h = 2 + (int)(v * amp);
    if (h > SP_AH) h = SP_AH;
    const int hu = h * 35 / 100, hl = h - hu;
    const int x = 6 + i, yb = SP_AY + SP_AH;
    const uint8_t k = (uint8_t)(90 + v * 165);
    if (SP_AH - h > 0) tft.drawFastVLine(x, SP_AY, SP_AH - h, C_BG);
    if (hu > 0) tft.drawFastVLine(x, yb - h, hu, mx565(C_BG, vi, (uint8_t)(k * 0.7f)));
    if (hl > 0) tft.drawFastVLine(x, yb - hl, hl, mx565(C_BG, gr, k));
  }
}

static void spAnim() {
  spFrame++;
  const uint16_t sc = spD.haveFlare ? spFlareCol(spD.fcls) : RGB565(255, 200, 50);
  const int pulse = (int)lroundf(2.0f + 2.0f * sinf(spFrame * 0.25f));
  const int ang = (spFrame * 3) % 360;
  if (spRayOn) spSunRays(spPrevRay, spPrevPulse, C_BG);
  spSunRays(ang, pulse, sc);
  spPrevRay = ang;
  spPrevPulse = pulse;
  spRayOn = true;
  if (spD.haveKp) {
    spKpDisp += (spD.kp - spKpDisp) * 0.12f;
    float shown = spKpDisp + 0.05f * sinf(spFrame * 0.3f);
    if (shown < 0) shown = 0;
    if (shown > 9) shown = 9;
    if (spNeedleOn) spNeedle(spPrevShown, C_BG);
    spNeedle(shown, C_TEXT);
    tft.fillCircle(SP_GX, SP_GY, 3, C_ACC);
    spPrevShown = shown;
    spNeedleOn = true;
  }
  spAurora();
}

void spazioFull() {
  gSpOpen = true;
  spSync();
  spSeen = spVer;
  spKpDisp = 0;
  spFrame = 0;
  spStatic();
  spNextFrame = millis() + 90;
}

void spazioTick() {
  gSpOpen = true;
  if (spVer != spSeen) {
    spSeen = spVer;
    spSync();
    spStatic();
  }
  if (!spHave()) return;
  if ((int32_t)(millis() - spNextFrame) < 0) return;
  spNextFrame = millis() + 90;
  spAnim();
}

// icona del menu: sole con la corona e la Terra con l'aurora
void iconSpace(int cx, int cy) {
  const int sx = cx - 20, sy = cy - 16;
  for (int i = 0; i < 12; i++) {
    const float a = i * 30 * 0.0174533f;
    const int r1 = (i & 1) ? 30 : 36;
    tft.drawLine(sx + (int)lroundf(cosf(a) * 23), sy + (int)lroundf(sinf(a) * 23), sx + (int)lroundf(cosf(a) * r1), sy + (int)lroundf(sinf(a) * r1), C_SUN);
  }
  tft.fillCircle(sx, sy, 19, C_SUN);
  tft.fillCircle(sx, sy, 11, RGB565(255, 236, 150));
  const int ex = cx + 22, ey = cy + 24;
  tft.fillCircle(ex, ey, 19, RGB565(40, 110, 210));
  tft.fillCircle(ex - 6, ey - 4, 7, RGB565(60, 170, 110));
  tft.fillCircle(ex + 7, ey + 7, 5, RGB565(60, 170, 110));
  for (int d = 215; d <= 325; d += 5) {                      // aurora attorno al polo
    const float a = d * 0.0174533f;
    tft.drawLine(ex + (int)lroundf(cosf(a) * 20), ey + (int)lroundf(sinf(a) * 20), ex + (int)lroundf(cosf(a) * 27), ey + (int)lroundf(sinf(a) * 27),
                 (d / 5) & 1 ? RGB565(70, 255, 150) : RGB565(150, 110, 255));
  }
  tft.fillCircle(cx + 40, cy - 34, 2, C_TEXT);
  tft.fillCircle(cx - 44, cy + 20, 2, C_TEXT);
  tft.fillCircle(cx + 6, cy - 46, 1, C_TEXT);
  tft.fillCircle(cx - 10, cy + 44, 1, C_TEXT);
}

// ---------------------------------------------------------- TERREMOTI -------
// Radar circolare centrato sulla citta': la distanza e' in scala logaritmica (anelli a 100, 1000 e 5000 km).
static const int EQ_CX = 64, EQ_CY = 90, EQ_R = 54;
static Quake eq[EQ_MAX];
static int eqN = 0, eqSel = 0, eqWs = 0;
static uint32_t eqSeenVer = 0xFFFFFFFF, eqSeenAlert = 0, eqNextFrame = 0;
static int eqAng = 0, eqPrevAng = -1, eqFrame = 0;
static int16_t eqPx[EQ_MAX], eqPy[EQ_MAX];
static bool eqDrawn[EQ_MAX];
static bool eqAlertOn = false, eqAlertPhase = false;
static uint32_t eqAlertEnd = 0, eqAlertFlip = 0;
static Quake eqAlertCopy;

static uint16_t eqCol(float m) {
  return m < 3 ? RGB565(70, 220, 140) : (m < 4 ? RGB565(255, 226, 70) : (m < 5 ? RGB565(255, 150, 50) : (m < 6 ? RGB565(255, 70, 70) : RGB565(230, 80, 255))));
}
static const char* eqDir(int b) {
  static const char* const D[8] = {"N", "NE", "E", "SE", "S", "SO", "O", "NO"};
  return D[((b + 22) / 45) % 8];
}
static float eqRad(float d) {
  const float r = EQ_R * log10f(1.0f + d / 50.0f) / 2.6031f;
  return r > EQ_R ? (float)EQ_R : r;
}
static void eqXY(const Quake& q, int& x, int& y) {
  const float r = q.dist >= 0 ? eqRad(q.dist) : 0, a = q.brg * 0.0174533f;
  x = EQ_CX + (int)lroundf(sinf(a) * r);
  y = EQ_CY - (int)lroundf(cosf(a) * r);
}
static String eqAge(uint32_t t, bool shortF) {
  const time_t n = time(nullptr);
  if (n < 1700000000 || (uint32_t)n < t) return "--";
  const long s = (long)n - (long)t;
  char b[20];
  if (shortF) {
    if (s < 3600) snprintf(b, sizeof b, "%ldm", s / 60);
    else if (s < 86400) snprintf(b, sizeof b, "%ldh", s / 3600);
    else snprintf(b, sizeof b, "%ldg", s / 86400);
  } else {
    if (s < 60) snprintf(b, sizeof b, "adesso");
    else if (s < 3600) snprintf(b, sizeof b, "%ld min fa", s / 60);
    else if (s < 86400) snprintf(b, sizeof b, "%ld h fa", s / 3600);
    else snprintf(b, sizeof b, "%ld g fa", s / 86400);
  }
  return String(b);
}
static bool eqRecentSig() {                                // c'e' un evento significativo nelle ultime 24 ore?
  const time_t n = time(nullptr);
  for (int i = 0; i < eqN; i++)
    if (eqSig(eq[i]) && n > 1700000000 && (long)n - (long)eq[i].t < 86400L) return true;
  return false;
}

static void eqSync() {
  const uint32_t keep = (eqSel >= 0 && eqSel < eqN) ? eq[eqSel].t : 0;
  xSemaphoreTake(mtx, portMAX_DELAY);
  for (int i = 0; i < eqShN; i++) eq[i] = eqSh[i];
  eqN = eqShN;
  xSemaphoreGive(mtx);
  eqSel = 0;
  for (int i = 0; i < eqN; i++)
    if (keep && eq[i].t == keep) { eqSel = i; break; }
}

static void eqTitle() {
  tft.fillRect(0, 0, 240, 18, C_BG);
  drawStr("TERREMOTI", 6, 0, 2, 0, C_ACC2, C_BG);
  char b[20];
  snprintf(b, sizeof b, "%d eventi", eqN);
  const int w = drawStr(b, 234, 0, 2, 2, C_DIM, C_BG);
  if (eqRecentSig()) drawStr("!", 234 - w - 12, 0, 2, 0, RGB565(255, 70, 70), C_BG);
}

static void eqPanel() {
  tft.fillRect(132, 20, 108, 134, C_BG);
  if (eqN == 0) return;
  const Quake& q = eq[eqSel];
  const uint16_t mc = eqCol(q.mag);
  drawStr(q.it ? "ITALIA" : "MONDO", 186, 20, 1, 1, q.it ? C_ACC : C_DIM, C_BG);
  if (eqSig(q)) drawStr("SIGNIFICATIVO", 186, 30, 1, 1, RGB565(255, 70, 70), C_BG);
  char b[24];
  snprintf(b, sizeof b, "M%.1f", q.mag);
  drawStr(b, 186, 44, 4, 1, mc, C_BG);
  snprintf(b, sizeof b, "prof. %d km", (int)lroundf(q.depth));
  drawStr(b, 186, 76, 2, 1, C_TEXT, C_BG);
  if (q.dist >= 0) snprintf(b, sizeof b, "%d km %s", (int)lroundf(q.dist), eqDir(q.brg));
  else snprintf(b, sizeof b, "-- km");
  drawStr(b, 186, 96, 2, 1, C_TEXT, C_BG);
  drawStr(eqAge(q.t, false), 186, 116, 2, 1, C_DIM, C_BG);
  snprintf(b, sizeof b, "%d/%d", eqSel + 1, eqN);
  drawStr(b, 186, 140, 1, 1, C_DIM, C_BG);
}

static void eqList() {
  tft.fillRect(0, 156, 240, 84, C_BG);
  tft.drawFastHLine(8, 156, 224, C_TRACK);
  if (eqN == 0) {
    String s;
    if (!cfg.geo) s = "Attendo la posizione...";
    else if (eqStat == 2) s = "Dati non disponibili";
    else s = eqStat == 0 ? "Cerco i terremoti..." : "Nessun evento recente";
    drawStr(s, 120, 190, 2, 1, C_DIM, C_BG);
    return;
  }
  eqWs = std::max(0, std::min(eqSel - 1, eqN - 4));
  for (int r = 0; r < 4 && eqWs + r < eqN; r++) {
    const int i = eqWs + r, y = 159 + r * 20;
    const Quake& q = eq[i];
    const uint16_t bgc = (i == eqSel) ? C_CARD : C_BG;
    if (i == eqSel) {
      tft.fillRoundRect(4, y - 1, 232, 19, 4, C_CARD);
      tft.drawRoundRect(4, y - 1, 232, 19, 4, eqCol(q.mag));
    }
    tft.fillCircle(11, y + 8, 3, q.it ? C_ACC : C_DIM);
    char b[12];
    snprintf(b, sizeof b, "%.1f", q.mag);
    drawStr(b, 18, y, 2, 0, eqCol(q.mag), bgc);
    drawStr(eqAge(q.t, true), 56, y, 2, 0, C_DIM, bgc);
    String p = q.pl;
    while (p.length() > 3 && strW(p, 2) > 136) p = p.substring(0, p.length() - 1);
    drawStr(p, 94, y, 2, 0, C_TEXT, bgc);
  }
}

static void eqRings() {
  const uint16_t r1 = c565(mixRGB(th->bg, th->a1, 150)), r2 = c565(mixRGB(th->bg, th->a1, 70));
  tft.drawFastHLine(EQ_CX - EQ_R, EQ_CY, 2 * EQ_R + 1, r2);
  tft.drawFastVLine(EQ_CX, EQ_CY - EQ_R, 2 * EQ_R + 1, r2);
  tft.drawCircle(EQ_CX, EQ_CY, (int)eqRad(100), r2);
  tft.drawCircle(EQ_CX, EQ_CY, (int)eqRad(1000), r2);
  tft.drawCircle(EQ_CX, EQ_CY, (int)eqRad(5000), r2);
  tft.drawCircle(EQ_CX, EQ_CY, EQ_R, r1);
  tft.drawCircle(EQ_CX, EQ_CY, EQ_R + 1, r1);
  tft.fillCircle(EQ_CX, EQ_CY, 2, C_ACC);
}

static void eqSweep(int ang, bool erase) {
  for (int k = 0; k < 5; k++) {
    const float a = (ang - k * 5) * 0.0174533f;
    const int x = EQ_CX + (int)lroundf(sinf(a) * (EQ_R - 1)), y = EQ_CY - (int)lroundf(cosf(a) * (EQ_R - 1));
    tft.drawLine(EQ_CX, EQ_CY, x, y, erase ? C_BG : c565(mixRGB(th->bg, th->a1, (uint8_t)(255 - k * 50))));
  }
}

static void eqDot(int i, bool sel) {
  const Quake& q = eq[i];
  int x, y;
  eqXY(q, x, y);
  const time_t n = time(nullptr);
  const long age = (n > 1700000000 && (uint32_t)n >= q.t) ? (long)n - (long)q.t : 999999L;
  uint16_t col = eqCol(q.mag);
  if (age >= 86400L && !sel) col = mx565(col, C_BG, 110);
  int r = 2 + (int)((q.mag - 2.0f) * 1.1f);
  if (r < 2) r = 2;
  if (r > 7) r = 7;
  tft.fillCircle(x, y, r, col);
  if (sel || age < 3600L) tft.drawCircle(x, y, 3 + (eqFrame + i * 3) % 7, col);   // onda che si allarga
  if (sel) tft.drawCircle(x, y, r + 2, C_TEXT);
  eqPx[i] = (int16_t)x;
  eqPy[i] = (int16_t)y;
  eqDrawn[i] = true;
}

static void eqFrameDraw() {
  if (eqPrevAng >= 0) eqSweep(eqPrevAng, true);
  for (int i = 0; i < EQ_MAX; i++)
    if (eqDrawn[i]) {
      tft.fillCircle(eqPx[i], eqPy[i], 10, C_BG);
      eqDrawn[i] = false;
    }
  eqRings();
  if (cfg.geo) {
    for (int i = 0; i < eqN; i++)
      if (i != eqSel) eqDot(i, false);
    if (eqSel < eqN) eqDot(eqSel, true);
  }
  eqAng = (eqAng + 7) % 360;
  eqSweep(eqAng, false);
  eqPrevAng = eqAng;
  eqFrame++;
}

static void eqAlertDraw() {
  const uint16_t bg = eqAlertPhase ? RGB565(200, 20, 30) : RGB565(60, 0, 8);
  const uint16_t fg = RGB565(255, 255, 255), ye = RGB565(255, 230, 80);
  tft.fillScreen(bg);
  tft.drawRect(0, 0, 240, 240, fg);
  tft.drawRect(3, 3, 234, 234, ye);
  drawStr("TERREMOTO", 120, 16, 4, 1, ye, bg);
  char b[40];
  snprintf(b, sizeof b, "M%.1f", eqAlertCopy.mag);
  tft.setTextSize(3);
  tft.setTextDatum(MC_DATUM);
  tft.setTextColor(fg, bg);
  tft.drawString(b, 120, 88, 4);
  tft.setTextSize(1);
  tft.setTextDatum(TL_DATUM);
  String p = eqAlertCopy.pl;
  while (p.length() > 3 && strW(p, 2) > 224) p = p.substring(0, p.length() - 1);
  drawStr(p, 120, 136, 2, 1, fg, bg);
  if (eqAlertCopy.dist >= 0) snprintf(b, sizeof b, "%d km %s - prof. %d km", (int)lroundf(eqAlertCopy.dist), eqDir(eqAlertCopy.brg), (int)lroundf(eqAlertCopy.depth));
  else snprintf(b, sizeof b, "prof. %d km", (int)lroundf(eqAlertCopy.depth));
  drawStr(b, 120, 164, 2, 1, fg, bg);
  drawStr(eqAge(eqAlertCopy.t, false), 120, 188, 2, 1, ye, bg);
  drawStr("tocca per chiudere", 120, 214, 1, 1, fg, bg);
}

void quakeFull() {
  gEqOpen = true;
  tft.fillScreen(C_BG);
  eqSync();
  eqSeenVer = eqVer;
  eqSeenAlert = eqAlertVer;
  for (int i = 0; i < EQ_MAX; i++) eqDrawn[i] = false;
  eqPrevAng = -1;
  eqTitle();
  eqPanel();
  eqList();
  eqFrameDraw();
  eqNextFrame = millis() + 100;
}

void quakeTick() {
  gEqOpen = true;
  if (eqAlertVer != eqSeenAlert) {                         // terremoto significativo appena rilevato
    eqSeenAlert = eqAlertVer;
    xSemaphoreTake(mtx, portMAX_DELAY);
    eqAlertCopy = eqAlertEv;
    xSemaphoreGive(mtx);
    eqAlertOn = true;
    eqAlertEnd = millis() + 12000;
    eqAlertFlip = 0;
  }
  if (eqAlertOn) {
    if ((int32_t)(millis() - eqAlertEnd) >= 0) {
      eqAlertOn = false;
      quakeFull();
      return;
    }
    if ((int32_t)(millis() - eqAlertFlip) >= 0) {
      eqAlertFlip = millis() + 450;
      eqAlertPhase = !eqAlertPhase;
      eqAlertDraw();
    }
    return;
  }
  if (eqVer != eqSeenVer) {
    eqSeenVer = eqVer;
    eqSync();
    eqTitle();
    eqPanel();
    eqList();
  }
  if ((int32_t)(millis() - eqNextFrame) < 0) return;
  eqNextFrame = millis() + 100;
  eqFrameDraw();
}

bool quakeAlertActive() { return eqAlertOn; }

void quakeDismiss() {
  eqAlertOn = false;
  quakeFull();
}

void quakeStep(int d) {
  if (eqN < 2) return;
  eqSel = (eqSel + d + eqN) % eqN;
  eqPanel();
  eqList();
}

// icona del menu: radar con epicentro e sismogramma
void iconQuake(int cx, int cy) {
  tft.drawCircle(cx, cy, 52, C_ACC);
  tft.drawCircle(cx, cy, 34, c565(mixRGB(th->bg, th->a1, 140)));
  tft.drawCircle(cx, cy, 16, c565(mixRGB(th->bg, th->a1, 110)));
  tft.drawFastHLine(cx - 52, cy, 105, c565(mixRGB(th->bg, th->a1, 90)));
  tft.drawFastVLine(cx, cy - 52, 105, c565(mixRGB(th->bg, th->a1, 90)));
  const int ex = cx - 14, ey = cy + 14;                      // epicentro con le onde
  tft.fillCircle(ex, ey, 6, RGB565(255, 70, 70));
  tft.drawCircle(ex, ey, 12, RGB565(255, 110, 60));
  tft.drawCircle(ex, ey, 19, RGB565(255, 160, 60));
  tft.drawCircle(ex, ey, 27, RGB565(255, 210, 70));
  static const int8_t Z[11] = {0, 0, -4, 7, -15, 19, -11, 8, -4, 2, 0};   // sismogramma
  for (int i = 0; i < 10; i++)
    tft.drawLine(cx - 40 + i * 8, cy - 28 + Z[i], cx - 32 + i * 8, cy - 28 + Z[i + 1], C_TEXT);
}

// ----------------------------------------------------------- ACQUARIO -------
// Acquario pixel-art: pesci, medusa, bolle, piante, cibo e ciclo giorno/notte (segue l'ora del dispositivo).
static const uint8_t AQ_W[5] = {14,15,11,18,12};
static const uint8_t AQ_H[5] = {9,10,10,10,10};
static const char* const AQ_SPR[5][2][10] = {
  {
    {"..............", "....oooooo....", "..ooaawaaaoo..", ".oaaaawaaaaeo.", "oaaaaawaaaaaao", "oaaaaawaaaaao.", ".oaaaawaaaaoo.", "..ooaawaaoo...", "....oooooo....", ""},
    {"..............", "....oooooo....", "o.ooaawaaaoo..", "oaaaaawaaaaeo.", ".oaaaawaaaaaao", ".oaaaawaaaaao.", "oaaaaawaaaaoo.", "o.ooaawaaoo...", "....oooooo....", ""},
  },
  {
    {"...............", "....oooooo.....", "..oobbbbbboo...", "ooobbbbbbbbbo..", "yobbbbbbbbbeoo.", "yyobbbbbbbbbbo.", "yobbbbbbbbbbo..", "ooobbbbbbbboo..", "..oobbbbboo....", "....oooooo....."},
    {"...............", "....oooooo.....", "y.oobbbbbboo...", "yoobbbbbbbbbo..", "oobbbbbbbbbeoo.", "oyobbbbbbbbbbo.", "yoobbbbbbbbbo..", "y.oobbbbbboo...", "..oobbbbboo....", "....oooooo....."},
  },
  {
    {"....oo.....", "...oyyo....", "..oyaayo...", ".oyaaaayo..", "oaaaaaaeao.", "oaaaaaaaaoo", ".oaaaaaaao.", "..ooaaaoo..", "...oyyoo...", "....oo....."},
    {"....oo.....", "...oyyo....", "..oyaayo...", ".oyaaaayo..", "oaaaaaaeao.", ".oaaaaaaaoo", "..oaaaaaao.", "..ooaaaoo..", "....oyoo...", "....oo....."},
  },
  {
    {"..................", "......oooooooo....", "....oobbbbbbaaoo..", "..ooabbbbbbaaaaoo.", "oooaaabbbbaaaaaaeo", "owoaaaaaaaaaaaaaao", "oooaaaaaaaaaaaaao.", "..ooaaaaaaaaaaaoo.", "....oowwwwwwwoo...", "......oooooooo...."},
    {"..................", "......oooooooo....", "o...oobbbbbbaaoo..", "oo.ooabbbbbbaaaaoo", "owoaaabbbbaaaaaaeo", "owoaaaaaaaaaaaaaao", "ooaaaaaaaaaaaaaao.", "o.ooaaaaaaaaaaaoo.", "....oowwwwwwwoo...", "......oooooooo...."},
  },
  {
    {"...oooooo...", "..obbbbbbo..", ".obbwbbbbbo.", "obbbbbbbbbbo", "obbbbbbbbbbo", ".oooooooooo.", "..o.o..o.o..", "..o.o..o.o..", ".o..o.o..o..", "o...o.o...o."},
    {"...oooooo...", "..obbbbbbo..", ".obbwbbbbbo.", "obbbbbbbbbbo", "obbbbbbbbbbo", ".oooooooooo.", "..o..o.o..o.", "...o.o.o.o..", "...o..o..o..", "....o.o.o..."},
  },
};

static const int AQ_WY0 = 32, AQ_WY1 = 200;               // superficie dell'acqua e inizio della sabbia
enum { AQE_CASTLE = 0, AQE_CORAL = 1, AQE_PLANT0 = 2, AQE_JELLY = 7, AQE_FISH0 = 8, AQE_BUB0 = 13, AQE_FOOD0 = 23, AQE_N = 29 };
static const int AQ_NPL = 5, AQ_NF = 5, AQ_NB = 10, AQ_NFOOD = 6;

struct AqEnt {                                            // oggetto della scena con il suo rettangolo (attuale e disegnato)
  int16_t x, y, ox, oy;
  uint8_t w, h, ow, oh;
  bool vis, dirty, drawn;
};
static AqEnt aqE[AQE_N];
struct AqFish { int16_t tx, ty; int8_t dir; uint8_t kind, pv, sp, fr; uint32_t pause; };
static AqFish aqF[AQ_NF];
static uint8_t aqBsp[AQ_NB], aqJfr = 0;
static int16_t aqBx[AQ_NB];
static uint32_t aqFoodT[AQ_NFOOD];
static const int16_t AQ_PX[AQ_NPL] = {16, 40, 100, 128, 160};   // radici delle piante
static const uint8_t AQ_PH[AQ_NPL] = {52, 38, 60, 44, 36};      // altezze delle piante
static int aqFrame = 0, aqLastMin = -1;
static uint8_t aqK = 255, aqMode = 0;                     // aqK: luce 0 (notte) .. 255 (giorno); aqMode: 0 auto, 1 giorno, 2 notte
static uint16_t aqBand[10];
static uint16_t aqPal[6][6];
static uint32_t aqNext = 0;

static const uint32_t AQ_BASE[6][6] = {                   // o a b y w e
    {0x1E1832, 0xFF8C28, 0xFF8C28, 0xFFDC3C, 0xFFFFFF, 0x0A0A14},   // pagliaccio
    {0x1E1832, 0x4682FF, 0x4682FF, 0xFFDC3C, 0xFFFFFF, 0x0A0A14},   // blu
    {0x1E1832, 0xFFE65A, 0xFFE65A, 0x3C78FF, 0xFFFFFF, 0x0A0A14},   // angelo
    {0x1E1832, 0x6EBE78, 0x3C825A, 0xFFFFFF, 0xFFFFFF, 0x0A0A14},   // grosso
    {0x3A1850, 0xDC82FF, 0xDC82FF, 0xDC82FF, 0xFFFFFF, 0x0A0A14},   // medusa
    {0x1E1832, 0xFF6EAA, 0xFF6EAA, 0xFFDC3C, 0xFFFFFF, 0x0A0A14}};  // pagliaccio rosa

static uint16_t aqT(uint16_t c) {                         // scurisce i colori di notte
  return mx565(c, RGB565(8, 16, 50), (uint8_t)((255 - aqK) / 2));
}

static void aqMakePal() {
  for (int p = 0; p < 6; p++)
    for (int l = 0; l < 6; l++) {
      uint16_t c = c565(AQ_BASE[p][l]);
      if (p == 4) c = mx565(c, RGB565(255, 215, 255), (uint8_t)((255 - aqK) * 0.6f));   // la medusa si illumina di notte
      else c = aqT(c);
      aqPal[p][l] = c;
    }
}

static uint8_t aqCalcK(float h) {
  float k;
  if (h >= 7 && h < 18) k = 255;
  else if (h >= 18 && h < 20) k = 255.0f * (20.0f - h) / 2.0f;
  else if (h >= 20 || h < 5) k = 0;
  else k = 255.0f * (h - 5.0f) / 2.0f;
  return (uint8_t)(((int)(k + 8) / 17) * 17);
}

static float aqHour() {
  struct tm t;
  if (aqMode == 1) return 12.0f;
  if (aqMode == 2) return 0.0f;
  if (!getTm(t)) return 12.0f;
  return t.tm_hour + t.tm_min / 60.0f;
}

static void aqBg(int x, int y, int w, int h) {           // ridisegna lo sfondo dell'acqua in un rettangolo
  const int x0 = std::max(0, x), x1 = std::min(240, x + w), y0 = std::max(AQ_WY0, y), y1 = std::min(AQ_WY1, y + h);
  if (x1 <= x0 || y1 <= y0) return;
  for (int k = 0; k < 10; k++) {
    const int b0 = AQ_WY0 + k * 17, b1 = (k == 9) ? AQ_WY1 : b0 + 17;
    const int a = std::max(y0, b0), b = std::min(y1, b1);
    if (b > a) tft.fillRect(x0, a, x1 - x0, b - a, aqBand[k]);
  }
}

static void aqSkyDraw() {
  const int nk = 255 - aqK;
  const uint16_t s1 = mx565(RGB565(120, 200, 255), RGB565(6, 10, 36), (uint8_t)nk);
  const uint16_t s2 = mx565(RGB565(170, 222, 255), RGB565(16, 26, 64), (uint8_t)nk);
  tft.fillRect(0, 0, 240, 16, s1);
  tft.fillRect(0, 16, 240, 14, s2);
  tft.fillRect(0, 30, 240, 2, mx565(RGB565(205, 242, 255), RGB565(60, 90, 140), (uint8_t)nk));
  if (nk > 120) {                                          // stelle
    static const uint8_t SX[14] = {8, 22, 40, 58, 77, 96, 120, 143, 160, 178, 197, 212, 226, 232};
    static const uint8_t SY[14] = {20, 6, 14, 24, 9, 4, 25, 11, 5, 18, 8, 22, 13, 26};
    for (int i = 0; i < 14; i++) tft.fillRect(SX[i], SY[i], (i & 1) ? 2 : 1, (i & 1) ? 2 : 1, RGB565(235, 240, 255));
  }
  const float h = aqHour();
  const bool sun = h >= 6 && h < 18;
  const float hh = sun ? h - 6 : (h >= 18 ? h - 18 : h + 6);
  const float t = hh / 12.0f;
  const int cx = 70 + (int)(t * 150), cy = 22 - (int)(sinf(t * 3.14159f) * 15);
  if (sun) {
    tft.fillCircle(cx, cy, 5, RGB565(255, 222, 60));
    for (int k = 0; k < 8; k++) {
      const float a = k * 0.785398f;
      tft.fillRect(cx + (int)lroundf(cosf(a) * 9) - 1, cy + (int)lroundf(sinf(a) * 9) - 1, 3, 3, RGB565(255, 190, 40));
    }
  } else {
    tft.fillCircle(cx, cy, 6, RGB565(236, 236, 208));
    tft.fillCircle(cx - 2, cy - 2, 1, RGB565(205, 205, 180));
    tft.fillCircle(cx + 2, cy + 2, 2, RGB565(205, 205, 180));
  }
  struct tm tm_;
  char b[8];
  if (getTm(tm_)) snprintf(b, sizeof b, "%02d:%02d", tm_.tm_hour, tm_.tm_min);
  else snprintf(b, sizeof b, "--:--");
  const uint16_t tc = nk > 128 ? RGB565(225, 235, 255) : RGB565(20, 60, 100);
  drawStr(b, 4, 2, 2, 0, tc, s1);
  drawStr(aqMode == 0 ? "auto" : (aqMode == 1 ? "giorno" : "notte"), 4, 20, 1, 0, tc, s2);
}

static void aqStatic() {
  const int nk = 255 - aqK;
  for (int k = 0; k < 10; k++) {
    const uint16_t d = mx565(RGB565(90, 205, 235), RGB565(20, 95, 165), (uint8_t)(k * 255 / 9));
    const uint16_t n = mx565(RGB565(14, 30, 70), RGB565(4, 10, 30), (uint8_t)(k * 255 / 9));
    aqBand[k] = mx565(d, n, (uint8_t)nk);
    const int y0 = AQ_WY0 + k * 17;
    tft.fillRect(0, y0, 240, (k == 9) ? AQ_WY1 - y0 : 17, aqBand[k]);
  }
  const uint16_t sand = aqT(RGB565(214, 190, 130)), sandL = aqT(RGB565(236, 214, 156)), sandD = aqT(RGB565(176, 150, 98));
  tft.fillRect(0, AQ_WY1, 240, 240 - AQ_WY1, sand);
  tft.fillRect(0, AQ_WY1, 240, 2, sandL);
  uint32_t s = 12345;
  for (int i = 0; i < 34; i++) {                           // sassolini fissi
    s = s * 1103515245UL + 12345UL;
    const int x = (s >> 16) % 236;
    s = s * 1103515245UL + 12345UL;
    const int y = 205 + (s >> 16) % 31;
    tft.fillRect(x, y, 3, 2, (i & 1) ? sandD : sandL);
  }
  aqMakePal();
  aqSkyDraw();
  for (int i = 0; i < AQE_N; i++) {
    aqE[i].drawn = false;
    aqE[i].dirty = aqE[i].vis;
  }
}

static void aqRecalcK() {
  const uint8_t k = aqCalcK(aqHour());
  if (k != aqK) {
    aqK = k;
    aqStatic();
  } else {
    aqSkyDraw();
  }
}

static int aqLetter(char c) {
  switch (c) {
    case 'o': return 0;
    case 'a': return 1;
    case 'b': return 2;
    case 'y': return 3;
    case 'w': return 4;
    default: return 5;
  }
}

static void aqSprite(int kind, int fr, int dir, int pv, int x, int y) {
  const int W = AQ_W[kind], H = AQ_H[kind];
  for (int r = 0; r < H; r++) {
    const char* row = AQ_SPR[kind][fr][r];
    int c = 0;
    while (c < W) {
      const char ch = row[dir > 0 ? c : W - 1 - c];
      if (ch == '.') { c++; continue; }
      int c2 = c + 1;
      while (c2 < W && row[dir > 0 ? c2 : W - 1 - c2] == ch) c2++;
      tft.fillRect(x + c * 2, y + r * 2, (c2 - c) * 2, 2, aqPal[pv][aqLetter(ch)]);
      c = c2;
    }
  }
}

static void aqDrawCastle(int x, int y) {
  const uint16_t st = aqT(RGB565(176, 166, 156)), li = aqT(RGB565(205, 196, 186)), dk = aqT(RGB565(96, 88, 84)), rd = aqT(RGB565(200, 70, 70));
  tft.fillRect(x + 8, y + 18, 32, 26, st);
  tft.fillRect(x, y + 10, 12, 34, st);
  tft.fillRect(x + 36, y + 10, 12, 34, st);
  tft.fillRect(x + 18, y + 4, 12, 40, li);
  for (int k = 0; k < 3; k++) {                            // merli
    tft.fillRect(x + k * 4, y + 6, 4, 4, st);
    tft.fillRect(x + 36 + k * 4, y + 6, 4, 4, st);
  }
  tft.fillRect(x + 18, y, 4, 4, li);
  tft.fillRect(x + 26, y, 4, 4, li);
  tft.fillRect(x + 21, y - 0, 1, 1, rd);
  for (int yy = y + 22; yy < y + 44; yy += 6) tft.drawFastHLine(x + 8, yy, 32, dk);
  tft.fillRect(x + 20, y + 30, 8, 14, dk);
  tft.fillRect(x + 22, y + 28, 4, 2, dk);
  tft.fillRect(x + 4, y + 18, 4, 6, dk);
  tft.fillRect(x + 40, y + 18, 4, 6, dk);
  tft.fillRect(x + 22, y + 12, 4, 6, dk);
}

static void aqDrawCoral(int x, int y) {
  const uint16_t c1 = aqT(RGB565(255, 90, 130)), c2 = aqT(RGB565(255, 150, 90));
  tft.fillRect(x + 10, y + 8, 4, 18, c1);
  tft.fillRect(x + 4, y + 14, 4, 12, c1);
  tft.fillRect(x + 16, y + 12, 4, 14, c1);
  tft.fillRect(x + 8, y + 4, 8, 4, c1);
  tft.fillRect(x + 2, y + 10, 4, 4, c1);
  tft.fillRect(x + 16, y + 8, 4, 4, c1);
  tft.fillRect(x + 20, y + 16, 4, 4, c2);
  tft.fillRect(x + 0, y + 20, 4, 6, c2);
}

static void aqDrawPlant(int i, int x, int y) {
  const float ph = aqFrame * 0.12f + i * 1.7f;
  const int n = AQ_PH[i] / 4;
  const uint16_t g1 = aqT(RGB565(46, 178, 96)), g2 = aqT(RGB565(30, 132, 74));
  const int base = x + 14;
  for (int s = 0; s < n; s++) {
    const int yy = AQ_WY1 - 4 * (s + 1);
    const int off = (int)lroundf(sinf(ph + s * 0.5f) * (s * 0.45f));
    const int xx = base + off - 2;
    tft.fillRect(xx, yy, 4, 4, (s & 1) ? g1 : g2);
    if (s & 1) {
      if ((s / 2) & 1) tft.fillRect(xx - 3, yy + 1, 3, 2, g1);
      else tft.fillRect(xx + 4, yy + 1, 3, 2, g1);
    }
  }
  tft.fillRect(base - 2, AQ_WY1, 4, 4, g2);                 // radice nella sabbia
}

static void aqDrawBubble(const AqEnt& e) {
  const uint16_t c = aqT(RGB565(205, 242, 255));
  tft.drawRect(e.x + 1, e.y + 1, e.w - 2, e.h - 2, c);
  tft.fillRect(e.x + 2, e.y + 2, 1, 1, RGB565(255, 255, 255));
}

static void aqDrawEnt(int i) {
  const AqEnt& e = aqE[i];
  if (i == AQE_CASTLE) aqDrawCastle(e.x, e.y);
  else if (i == AQE_CORAL) aqDrawCoral(e.x, e.y);
  else if (i < AQE_JELLY) aqDrawPlant(i - AQE_PLANT0, e.x, e.y);
  else if (i == AQE_JELLY) aqSprite(4, aqJfr, 1, 4, e.x, e.y);
  else if (i < AQE_BUB0) {
    const AqFish& f = aqF[i - AQE_FISH0];
    aqSprite(f.kind, f.fr, f.dir, f.pv, e.x, e.y);
  } else if (i < AQE_FOOD0) aqDrawBubble(e);
  else {
    tft.fillRect(e.x, e.y, 4, 4, aqT(RGB565(214, 150, 60)));
    tft.fillRect(e.x, e.y, 2, 2, aqT(RGB565(246, 200, 100)));
  }
}

static bool aqHit(int ax, int ay, int aw, int ah, int bx, int by, int bw, int bh) {
  return ax < bx + bw && bx < ax + aw && ay < by + bh && by < ay + ah;
}

static void aqSetRect(int i, int x, int y) {              // sposta un oggetto e lo segna da ridisegnare
  AqEnt& e = aqE[i];
  if (e.x != x || e.y != y) { e.x = (int16_t)x; e.y = (int16_t)y; e.dirty = true; }
}

static void aqNewTarget(int i) {
  const AqEnt& e = aqE[AQE_FISH0 + i];
  aqF[i].tx = 4 + (int)random(240 - e.w - 8);
  aqF[i].ty = AQ_WY0 + 6 + (int)random(AQ_WY1 - AQ_WY0 - e.h - 12);
}

static void aqSpawnBubble(int x, int y) {
  for (int b = 0; b < AQ_NB; b++) {
    AqEnt& e = aqE[AQE_BUB0 + b];
    if (e.vis) continue;
    const int r = 1 + (int)random(3);
    e.w = e.h = (uint8_t)(2 * r + 3);
    aqBx[b] = (int16_t)x;
    aqBsp[b] = (uint8_t)(1 + random(2));
    e.x = (int16_t)x;
    e.y = (int16_t)y;
    e.vis = true;
    e.dirty = true;
    return;
  }
}

static void aqInit() {
  memset(aqE, 0, sizeof aqE);
  aqE[AQE_CASTLE] = {184, 160, 0, 0, 48, 44, 0, 0, true, true, false};
  aqE[AQE_CORAL] = {58, 178, 0, 0, 26, 26, 0, 0, true, true, false};
  for (int i = 0; i < AQ_NPL; i++) aqE[AQE_PLANT0 + i] = {(int16_t)(AQ_PX[i] - 14), (int16_t)(AQ_WY1 - AQ_PH[i]), 0, 0, 28, (uint8_t)(AQ_PH[i] + 4), 0, 0, true, true, false};
  aqE[AQE_JELLY] = {110, 70, 0, 0, 24, 20, 0, 0, true, true, false};
  static const uint8_t KI[AQ_NF] = {0, 1, 2, 3, 0}, PV[AQ_NF] = {0, 1, 2, 3, 5}, SP[AQ_NF] = {2, 3, 2, 4, 3};
  for (int i = 0; i < AQ_NF; i++) {
    AqFish& f = aqF[i];
    f.kind = KI[i];
    f.pv = PV[i];
    f.sp = SP[i];
    f.fr = 0;
    f.dir = (i & 1) ? -1 : 1;
    f.pause = 0;
    AqEnt& e = aqE[AQE_FISH0 + i];
    e.w = (uint8_t)(AQ_W[f.kind] * 2);
    e.h = (uint8_t)(AQ_H[f.kind] * 2);
    e.x = (int16_t)(10 + random(240 - e.w - 20));
    e.y = (int16_t)(AQ_WY0 + 10 + random(AQ_WY1 - AQ_WY0 - e.h - 40));
    e.vis = true;
    e.dirty = true;
    aqNewTarget(i);
  }
  aqFrame = 0;
}

static int aqNearestFood(int cx, int cy) {
  int best = -1, bd = 99999;
  for (int k = 0; k < AQ_NFOOD; k++) {
    const AqEnt& e = aqE[AQE_FOOD0 + k];
    if (!e.vis) continue;
    const int d = abs(e.x - cx) + abs(e.y - cy);
    if (d < bd) { bd = d; best = k; }
  }
  return best;
}

static void aqUpdate() {
  aqFrame++;
  const uint32_t now = millis();
  for (int i = 0; i < AQ_NF; i++) {                        // pesci
    AqFish& f = aqF[i];
    AqEnt& e = aqE[AQE_FISH0 + i];
    if (aqFrame % f.sp != 0) continue;
    const uint8_t fr = (uint8_t)((aqFrame / (f.sp * 3)) & 1);
    if (fr != f.fr) { f.fr = fr; e.dirty = true; }
    if ((int32_t)(now - f.pause) < 0) continue;
    const int cx = e.x + e.w / 2, cy = e.y + e.h / 2;
    const int fd = aqNearestFood(cx, cy);
    if (fd >= 0) {
      f.tx = aqE[AQE_FOOD0 + fd].x - e.w / 2;
      f.ty = aqE[AQE_FOOD0 + fd].y - e.h / 2;
    }
    const int dx = f.tx - e.x, dy = f.ty - e.y;
    int nx = e.x, ny = e.y;
    if (abs(dx) > 1) {
      nx += dx > 0 ? 2 : -2;
      const int8_t nd = abs(dx) > 8 ? (dx > 0 ? 1 : -1) : f.dir;
      if (nd != f.dir) { f.dir = nd; e.dirty = true; }
    }
    if (abs(dy) > 1 && ((aqFrame / f.sp) % 2 == 0)) ny += dy > 0 ? 2 : -2;
    if (fd < 0 && abs(dx) <= 3 && abs(dy) <= 3) {
      aqNewTarget(i);
      f.pause = now + 200 + random(1200);
    }
    nx = std::max(0, std::min(240 - (int)e.w, nx));
    ny = std::max(AQ_WY0 + 2, std::min(AQ_WY1 - (int)e.h - 2, ny));
    aqSetRect(AQE_FISH0 + i, nx, ny);
    if (fd >= 0) {                                         // mangia il cibo
      AqEnt& fe = aqE[AQE_FOOD0 + fd];
      if (abs(fe.x - (e.x + e.w / 2)) < e.w / 2 + 3 && abs(fe.y - (e.y + e.h / 2)) < e.h / 2 + 3) {
        fe.vis = false;
        fe.dirty = true;
        f.pause = now + 500;
        aqSpawnBubble(f.dir > 0 ? e.x + e.w : e.x - 4, e.y + 2);
      }
    }
  }
  if (aqFrame % 2 == 0) {                                  // medusa
    const float ph = aqFrame * 0.045f;
    const uint8_t fr = (uint8_t)((aqFrame / 6) & 1);
    if (fr != aqJfr) { aqJfr = fr; aqE[AQE_JELLY].dirty = true; }
    aqSetRect(AQE_JELLY, 110 + ((int)(sinf(ph * 0.7f) * 70) & ~1), 66 + ((int)(sinf(ph) * 30) & ~1));
  }
  if (aqFrame % 3 == 0)                                    // piante che ondeggiano
    for (int i = 0; i < AQ_NPL; i++) aqE[AQE_PLANT0 + i].dirty = true;
  if (aqFrame % 16 == 0) aqSpawnBubble(AQ_PX[random(AQ_NPL)] + (int)random(13) - 6, AQ_WY1 - 8);
  for (int b = 0; b < AQ_NB; b++) {                        // bolle
    AqEnt& e = aqE[AQE_BUB0 + b];
    if (!e.vis) continue;
    const int ny = e.y - aqBsp[b];
    if (ny < AQ_WY0 + 2) { e.vis = false; e.dirty = true; continue; }
    aqSetRect(AQE_BUB0 + b, aqBx[b] + (int)lroundf(sinf(ny * 0.15f + b) * 2), ny);
  }
  for (int k = 0; k < AQ_NFOOD; k++) {                     // cibo che affonda
    AqEnt& e = aqE[AQE_FOOD0 + k];
    if (!e.vis) continue;
    if (e.y < AQ_WY1 - 8) {
      if (aqFrame % 2 == 0) aqSetRect(AQE_FOOD0 + k, e.x, e.y + 2);
      if (e.y >= AQ_WY1 - 8) aqFoodT[k] = now;
    } else if (now - aqFoodT[k] > 8000) {
      e.vis = false;
      e.dirty = true;
    }
  }
}

static void aqRender() {
  for (int i = 0; i < AQE_N; i++)                          // 1) cancella le vecchie posizioni
    if (aqE[i].dirty && aqE[i].drawn) aqBg(aqE[i].ox, aqE[i].oy, aqE[i].ow, aqE[i].oh);
  for (int pass = 0; pass < 4; pass++) {                   // 2) ridisegna anche chi e' stato toccato
    bool ch = false;
    for (int i = 0; i < AQE_N; i++) {
      if (aqE[i].dirty || !aqE[i].drawn || !aqE[i].vis) continue;
      for (int j = 0; j < AQE_N && !aqE[i].dirty; j++) {
        if (!aqE[j].dirty) continue;
        if ((aqE[j].drawn && aqHit(aqE[i].x, aqE[i].y, aqE[i].w, aqE[i].h, aqE[j].ox, aqE[j].oy, aqE[j].ow, aqE[j].oh)) ||
            (aqE[j].vis && aqHit(aqE[i].x, aqE[i].y, aqE[i].w, aqE[i].h, aqE[j].x, aqE[j].y, aqE[j].w, aqE[j].h))) {
          aqE[i].dirty = true;
          ch = true;
        }
      }
    }
    if (!ch) break;
  }
  for (int i = 0; i < AQE_N; i++) {                        // 3) disegna dal fondo verso davanti
    AqEnt& e = aqE[i];
    if (!e.dirty) continue;
    if (e.vis) {
      aqDrawEnt(i);
      e.ox = e.x;
      e.oy = e.y;
      e.ow = e.w;
      e.oh = e.h;
      e.drawn = true;
    } else {
      e.drawn = false;
    }
    e.dirty = false;
  }
}

static void aqWave() {                                     // onde sulla superficie
  const int nk = 255 - aqK;
  tft.fillRect(0, 30, 240, 2, mx565(RGB565(205, 242, 255), RGB565(60, 90, 140), (uint8_t)nk));
  const uint16_t w = mx565(RGB565(120, 200, 235), RGB565(30, 60, 110), (uint8_t)nk);
  const int off = (aqFrame / 4) % 12;
  for (int x = -12 + off; x < 240; x += 12) tft.fillRect(x < 0 ? 0 : x, 30, x < 0 ? 6 + x : 6, 2, w);
}

void aquarioFull() {
  aqInit();
  aqLastMin = -1;
  aqK = aqCalcK(aqHour());
  aqStatic();
  aqNext = millis() + 100;
}

void aquarioTick() {
  if ((int32_t)(millis() - aqNext) < 0) return;
  aqNext = millis() + 100;
  struct tm t;
  if (aqMode == 0 && getTm(t) && t.tm_min != aqLastMin) {  // ogni minuto: luce e orologio
    aqLastMin = t.tm_min;
    aqRecalcK();
  }
  aqUpdate();
  aqRender();
  if (aqFrame % 4 == 0) aqWave();
}

void aquarioFeed() {                                       // un tocco: cibo per i pesci
  int n = 0;
  for (int k = 0; k < AQ_NFOOD && n < 5; k++) {
    AqEnt& e = aqE[AQE_FOOD0 + k];
    if (e.vis) continue;
    e.w = e.h = 4;
    e.x = (int16_t)(24 + random(190));
    e.y = (int16_t)(AQ_WY0 + 2 + random(14));
    e.vis = true;
    e.dirty = true;
    n++;
  }
}

void aquarioMode() {                                       // due tocchi: automatico / giorno / notte
  aqMode = (uint8_t)((aqMode + 1) % 3);
  aqLastMin = -1;
  aqRecalcK();
}

// icona del menu: l'acquario con due pesci
// ------------------------------------------------ CASA (Home Assistant) ----
static int haSel = 0;                                   // luce selezionata (tra quelle mostrate)
static uint32_t haKey[16];
static bool haForce = true;
static uint32_t haHeadKey = 0xFFFFFFFFu;
static uint32_t haLastTick = 0;

struct HaItem { int8_t row; uint8_t kind, idx; int16_t x, y, w, h; };
static void haAdd(HaItem* it, int& n, int row, int kind, int idx, int x, int y, int w, int h) {
  it[n].row = (int8_t)row; it[n].kind = (uint8_t)kind; it[n].idx = (uint8_t)idx;
  it[n].x = (int16_t)x; it[n].y = (int16_t)y; it[n].w = (int16_t)w; it[n].h = (int16_t)h;
  n++;
}
static int haItems(HaItem* it, const HaLay& L) {
  int n = 0;
  const bool both = L.pw >= 0 && L.en >= 0;
  if (L.pw >= 0) haAdd(it, n, L.pw, HK_POWER, 0, 2, 20, both ? 116 : 236, 50);
  if (L.en >= 0) haAdd(it, n, L.en, HK_ENERGY, 0, both ? 122 : 2, 20, both ? 116 : 236, 50);
  for (int i = 0; i < L.nt; i++) haAdd(it, n, L.t[i], HK_TEMP, i, 2 + (i & 1) * 120, 74 + (i >> 1) * 28, 116, 26);
  for (int i = 0; i < L.nl; i++) haAdd(it, n, L.l[i], HK_LIGHT, i, 2 + i * 60, 134, 56, 52);
  for (int i = 0; i < L.nm; i++) haAdd(it, n, L.m[i], HK_MOTION, i, 2 + (i & 1) * 120, 196 + (i >> 1) * 22, 116, 20);
  return n;
}

static void haDrawItem(const HaItem& it, const HaVal& v, bool sel, bool pulse) {
  const HaRow& r = cfg.ha[it.row];
  const int x = it.x, y = it.y, w = it.w, h = it.h;
  char buf[24];
  const bool ok = v.have && !v.unav;
  if (it.kind == HK_POWER || it.kind == HK_ENERGY) {
    const bool pw = it.kind == HK_POWER;
    const uint16_t col = pw ? C_ACC : C_ACC2;
    tft.fillRoundRect(x, y, w, h, 6, C_CARD);
    tft.fillRect(x, y + 10, 3, h - 20, col);
    drawStr(r.lab[0] ? String(r.lab) : String(pw ? "ORA" : "OGGI"), x + 10, y + 4, 2, 0, C_DIM, C_CARD);
    const char* unit = pw ? "W" : "kWh";
    if (!ok) strcpy(buf, "--");
    else if (pw) {
      if (v.v < 1000.0f) snprintf(buf, sizeof buf, "%d", (int)lroundf(v.v));
      else { snprintf(buf, sizeof buf, "%.2f", v.v / 1000.0f); unit = "kW"; }
    } else {
      snprintf(buf, sizeof buf, v.v >= 100.0f ? "%.1f" : "%.2f", v.v);
    }
    const int w1 = drawStr(buf, x + 10, y + 21, 4, 0, col, C_CARD);
    if (ok) drawStr(unit, x + 10 + w1 + 4, y + 29, 2, 0, C_DIM, C_CARD);
  } else if (it.kind == HK_TEMP) {
    tft.fillRoundRect(x, y, w, h, 5, C_CARD);
    drawStr(String(r.lab), x + 8, y + 5, 2, 0, C_DIM, C_CARD);
    uint16_t col = C_TEXT;
    if (ok && v.v <= 17.0f) col = RGB565(110, 200, 255);
    else if (ok && v.v >= 27.0f) col = RGB565(255, 160, 80);
    if (ok) snprintf(buf, sizeof buf, "%.1f~C", v.v);
    else strcpy(buf, "--");
    drawStr(buf, x + w - 8, y + 5, 2, 2, col, C_CARD);
  } else if (it.kind == HK_LIGHT) {
    tft.fillRoundRect(x, y, w, h, 6, C_CARD);
    if (sel) {
      tft.drawRoundRect(x, y, w, h, 6, C_ACC);
      tft.drawRoundRect(x + 1, y + 1, w - 2, h - 2, 5, C_ACC);
    }
    const int cx = x + w / 2, cy = y + 17;
    if (ok && v.on) {
      tft.fillCircle(cx, cy, 14, RGB565(110, 90, 30));               // alone
      tft.fillCircle(cx, cy, 10, RGB565(255, 214, 80));
      tft.fillCircle(cx - 3, cy - 3, 3, RGB565(255, 245, 190));
    } else if (ok) {
      tft.fillCircle(cx, cy, 10, C_TRACK);
    } else {
      tft.drawCircle(cx, cy, 10, C_DIM);
    }
    const uint16_t bc = (ok && v.on) ? RGB565(200, 170, 70) : C_DIM;
    tft.fillRect(cx - 4, cy + 11, 9, 3, bc);
    tft.fillRect(cx - 3, cy + 15, 7, 2, bc);
    String lb = String(r.lab);
    if (lb.length() > 7) lb = lb.substring(0, 7);
    drawStr(lb, cx, y + 34, 2, 1, (ok && v.on) ? C_TEXT : C_DIM, C_CARD);
  } else {
    tft.fillRect(x, y, w, h, C_BG);
    const int cx = x + 9, cy = y + 10;
    if (ok && v.on) {
      tft.fillCircle(cx, cy, 8, pulse ? RGB565(120, 40, 35) : RGB565(60, 24, 24));
      tft.fillCircle(cx, cy, 5, pulse ? RGB565(255, 90, 70) : RGB565(190, 60, 50));
    } else if (ok) {
      tft.fillCircle(cx, cy, 5, C_TRACK);
    } else {
      tft.drawCircle(cx, cy, 5, C_DIM);
    }
    String lb = String(r.lab);
    if (lb.length() > 8) lb = lb.substring(0, 8);
    drawStr(lb, x + 22, y + 2, 2, 0, (ok && v.on) ? C_TEXT : C_DIM, C_BG);
  }
}

static void haDrawHead() {
  const uint32_t key = (uint32_t)haStat * 1000u + (uint32_t)(haCode < 0 ? 999 : haCode);
  if (key == haHeadKey) return;
  haHeadKey = key;
  tft.fillRect(0, 0, 240, 19, C_BG);
  drawStr("CASA", 120, 1, 2, 1, C_ACC2, C_BG);
  const uint16_t dc = haStat == 1 ? RGB565(70, 220, 140) : (haStat == 2 ? RGB565(255, 70, 70) : RGB565(255, 200, 60));
  tft.fillCircle(228, 9, 4, dc);
  if (haStat == 2) {
    char b[16];
    if (haCode > 0) snprintf(b, sizeof b, "HTTP %d", haCode);
    else snprintf(b, sizeof b, "Rete");
    drawStr(b, 4, 1, 2, 0, RGB565(255, 100, 90), C_BG);
  }
}

void casaTick();
void casaFull() {
  tft.fillScreen(C_BG);
  haForce = true;
  haHeadKey = 0xFFFFFFFFu;
  haLastTick = 0;
  casaTick();
}

void casaTick() {
  if (!haForce && millis() - haLastTick < 250) return;
  haLastTick = millis();
  const bool force = haForce;
  haForce = false;
  haDrawHead();
  HaLay L;
  haLayout(L, cfg.ha);
  const bool anyRow = L.pw >= 0 || L.en >= 0 || L.nt || L.nl || L.nm;
  const bool conf = cfg.haUrl.length() && cfg.haTok.length();
  if (!conf || !anyRow) {
    if (force) {
      drawStr(conf ? "Aggiungi sensori e luci" : "Configura Home Assistant", 120, 96, 2, 1, C_TEXT, C_BG);
      drawStr("dal web, sezione Casa", 120, 118, 2, 1, C_DIM, C_BG);
    }
    return;
  }
  HaVal sh[HA_N];
  xSemaphoreTake(mtx, portMAX_DELAY);
  for (int i = 0; i < HA_N; i++) sh[i] = haSh[i];
  xSemaphoreGive(mtx);
  if (haSel >= L.nl) haSel = 0;
  const bool pulse = ((millis() / 500) & 1) != 0;
  HaItem it[16];
  const int n = haItems(it, L);
  for (int i = 0; i < n; i++) {
    const HaVal& v = sh[it[i].row];
    const bool sel = it[i].kind == HK_LIGHT && it[i].idx == haSel;
    const bool pl = it[i].kind == HK_MOTION && v.on && pulse;
    uint32_t k = (v.have ? 1u : 0u) | (v.unav ? 2u : 0u) | (v.on ? 4u : 0u) | (sel ? 8u : 0u) | (pl ? 16u : 0u);
    k = k * 2654435761u + (uint32_t)(int32_t)lroundf(v.v * 100.0f);
    if (force || k != haKey[i]) {
      haKey[i] = k;
      haDrawItem(it[i], v, sel, pulse);
    }
  }
}

void casaGesture(Gesture g) {                           // 1 tocco = luce successiva, 2 tocchi = accende/spegne
  HaLay L;
  haLayout(L, cfg.ha);
  if (!L.nl) return;
  if (haSel >= L.nl) haSel = 0;
  if (g == G_SINGLE) {
    haSel = (haSel + 1) % L.nl;
  } else {
    const int r = L.l[haSel];
    xSemaphoreTake(mtx, portMAX_DELAY);
    const bool can = haSh[r].have && !haSh[r].unav;
    if (can) haSh[r].on = !haSh[r].on;                  // subito sul display, poi arriva la conferma
    xSemaphoreGive(mtx);
    if (can) haTogReq = (int8_t)r;
  }
  haLastTick = 0;
}

void iconHome(int cx, int cy) {
  const uint16_t body = RGB565(232, 236, 250);
  tft.fillTriangle(cx - 38, cy - 2, cx + 38, cy - 2, cx, cy - 40, C_ACC);
  tft.fillRect(cx - 28, cy - 3, 56, 38, body);
  tft.fillRect(cx + 14, cy - 34, 9, 18, C_ACC2);                     // comignolo
  tft.fillRect(cx - 7, cy + 13, 14, 22, C_ACC2);                     // porta
  tft.fillCircle(cx + 3, cy + 25, 1, body);
  const uint16_t gl = RGB565(255, 214, 80);
  tft.fillRect(cx - 22, cy + 5, 11, 11, gl);
  tft.fillRect(cx + 11, cy + 5, 11, 11, gl);
  tft.drawFastHLine(cx - 22, cy + 10, 11, RGB565(200, 150, 40));
  tft.drawFastVLine(cx + 16, cy + 5, 11, RGB565(200, 150, 40));
  tft.drawRect(cx - 38, cy + 35, 77, 1, C_DIM);
}

void iconAquarium(int cx, int cy) {
  const uint8_t k = aqK;
  aqK = 255;
  aqMakePal();
  const int x0 = cx - 50, y0 = cy - 42;
  tft.fillRect(x0, y0, 100, 84, RGB565(60, 170, 225));
  tft.fillRect(x0, y0 + 34, 100, 28, RGB565(40, 135, 205));
  tft.fillRect(x0, y0 + 62, 100, 22, RGB565(40, 100, 160));
  tft.fillRect(x0, y0 + 70, 100, 14, RGB565(214, 190, 130));
  tft.drawRoundRect(x0 - 2, y0 - 2, 104, 88, 4, C_ACC);
  tft.drawRoundRect(x0 - 3, y0 - 3, 106, 90, 5, C_ACC2);
  aqSprite(0, 0, 1, 0, x0 + 14, y0 + 14);
  aqSprite(1, 0, -1, 1, x0 + 58, y0 + 34);
  for (int s = 0; s < 8; s++) {                            // alga
    tft.fillRect(x0 + 8 + ((s & 1) ? 2 : 0), y0 + 70 - s * 4 - 4, 4, 4, (s & 1) ? RGB565(46, 178, 96) : RGB565(30, 132, 74));
  }
  tft.drawRect(x0 + 76, y0 + 12, 5, 5, RGB565(205, 242, 255));
  tft.drawRect(x0 + 82, y0 + 4, 4, 4, RGB565(205, 242, 255));
  tft.drawRect(x0 + 70, y0 + 22, 3, 3, RGB565(205, 242, 255));
  aqK = k;
}

// ------------------------------------------------------ Interfaccia web -----
void handleGesture(Gesture g);   // definita piu' sotto

bool otaOk = false, otaBegun = false, otaFirst = false;
String otaErr = "";

void otaScreen(const char* l1, const char* l2) {
  tft.fillScreen(C_BG);
  tft.setTextDatum(TL_DATUM);
  drawStr("Aggiornamento", 120, 60, 4, 1, C_ACC, C_BG);
  drawStr(l1, 120, 110, 4, 1, C_TEXT, C_BG);
  drawStr(l2, 120, 150, 2, 1, C_DIM, C_BG);
}

String minToStr(uint16_t m) {
  char b[8];
  snprintf(b, sizeof(b), "%02d:%02d", m / 60, m % 60);
  return String(b);
}

String buildPage(bool ap) {
  String h;
  h.reserve(22000);
  h += R"HTML(<!DOCTYPE html><html lang='it'><head><meta charset='utf-8'>
<meta name='viewport' content='width=device-width,initial-scale=1'><title>Small TV Evolution Pro</title><style>
:root{--bg:#05060f;--card:#0e1230;--a1:#00e5ff;--a2:#ff2e93;--dim:#8b95bd}
*{box-sizing:border-box}
body{font-family:system-ui,sans-serif;background:var(--bg);color:#fff;margin:0 auto;padding:16px 16px 96px;max-width:480px}
.lg{text-align:center;margin:2px 0 12px}.lg img{width:100%;max-width:300px;height:auto;mix-blend-mode:lighten}
label{display:block;margin:14px 0 4px;color:var(--dim);font-size:14px}
input,select{width:100%;padding:12px;border-radius:10px;border:1px solid #2a3470;background:#0b1030;color:#fff;font-size:16px}
input[type=range]{padding:0;height:30px}
button.main{margin-top:22px;width:100%;padding:14px;border:0;border-radius:10px;background:var(--a1);color:#001018;font-size:17px;font-weight:700}
button.danger{margin-top:14px;width:100%;padding:14px;border:1.5px solid #ff5d6c;border-radius:10px;background:transparent;color:#ff8791;font-size:16px;font-weight:700}
.c{display:flex;align-items:center;gap:10px;margin-top:14px}.c input{width:auto}
.row{display:grid;grid-template-columns:1fr 1fr;gap:10px}
.coins{display:grid;grid-template-columns:1fr 1fr;gap:8px}.coins label{display:flex;margin:0;align-items:center;gap:8px;background:#0b1030;border:1px solid #2a3470;border-radius:10px;padding:9px;color:#fff;font-size:14px}.coins input{width:auto}
.thumbs{display:grid;grid-template-columns:repeat(4,1fr);gap:8px;margin-top:10px}.tb{position:relative;aspect-ratio:1}.tb img{width:100%;height:100%;object-fit:cover;border-radius:8px;display:block;background:#000}.tb button{position:absolute;top:2px;right:2px;width:24px;height:24px;border-radius:12px;border:0;background:rgba(0,0,0,.7);color:#fff;font-size:16px;line-height:1;padding:0}
.mini{width:auto;padding:8px 14px;border:1px solid #2a3470;border-radius:10px;background:#0b1030;color:#fff;font-size:14px;margin-right:8px}
small{color:#7d8db3;display:block;margin-top:6px}
.nav{position:sticky;top:0;z-index:5;background:var(--bg);padding:8px 0 10px;margin-bottom:6px}
.keys{display:grid;grid-template-columns:1fr 1fr 1fr;gap:10px}
.keys button{height:58px;border-radius:14px;border:1.5px solid var(--a1);background:var(--card);color:var(--a1);display:flex;align-items:center;justify-content:center}
.keys button:nth-child(2){border-color:var(--a2);color:var(--a2)}
.keys button:active{background:#18204a}
.st{text-align:center;color:var(--dim);font-size:13px;margin-top:8px;min-height:18px}
.card{background:var(--card);border:1px solid #2a3470;border-radius:12px;padding:14px;margin-top:22px}
.card h2{margin:0 0 6px;font-size:17px;color:var(--a1)}
progress{width:100%;height:12px;margin-top:12px}
.bar{position:fixed;left:0;right:0;bottom:0;padding:12px 16px calc(12px + env(safe-area-inset-bottom));background:linear-gradient(0deg,var(--bg) 70%,transparent)}
.bar div{max-width:480px;margin:0 auto;display:grid;grid-template-columns:1.2fr 1fr;gap:10px}
.bar button{padding:14px;border-radius:12px;font-size:16px;font-weight:700;border:0}
.bar .p{background:var(--a1);color:#001018}.bar .s{background:#1a2250;color:#fff;border:1px solid #2a3470}
#toast{position:fixed;left:50%;bottom:92px;transform:translateX(-50%);background:#000d;border:1px solid #2a3470;padding:10px 18px;border-radius:99px;opacity:0;transition:.3s;pointer-events:none;white-space:nowrap}
#toast.show{opacity:1}
</style></head><body><div class='lg'><img src='/logo.jpg' alt='Small TV Evolution Pro'></div>)HTML";

  if (!ap) {
    h += R"HTML(<div class='nav'><div class='keys'>
<button type='button' onclick="k('prev')" aria-label='Indietro (doppio click)'><svg viewBox='0 0 24 24' width='30' height='30'><path d='M15 5l-7 7 7 7' fill='none' stroke='currentColor' stroke-width='2.6' stroke-linecap='round' stroke-linejoin='round'/></svg></button>
<button type='button' onclick="k('enter')" aria-label='Entra / Esci (pressione lunga)'><svg viewBox='0 0 24 24' width='30' height='30'><path d='M10 4H5v16h5M13 8l4 4-4 4M8 12h9' fill='none' stroke='currentColor' stroke-width='2.4' stroke-linecap='round' stroke-linejoin='round'/></svg></button>
<button type='button' onclick="k('next')" aria-label='Avanti (click)'><svg viewBox='0 0 24 24' width='30' height='30'><path d='M9 5l7 7-7 7' fill='none' stroke='currentColor' stroke-width='2.6' stroke-linecap='round' stroke-linejoin='round'/></svg></button>
</div><div class='st' id='st'>&nbsp;</div></div>)HTML";
  }

  h += "<form id='cfg' method='POST' action='/save'>";
  h += "<label>Rete WiFi</label>";
  if (ap && netOpts.length()) {
    h += "<select name='ssid'><option value=''>-- scegli una rete --</option>";
    h += netOpts;
    h += "</select><label>oppure scrivi il nome della rete</label>";
  }
  h += "<input name='ssid_manual' autocapitalize='off' placeholder='" + htmlEsc(cfg.ssid) + "'>";
  h += "<label>Password WiFi</label><input name='pass' type='password' placeholder='lascia vuoto per non cambiarla'>";
  h += "<label>Citt&agrave;</label><input name='cityq' value='" + htmlEsc(cfg.cityq) + "'>";
  h += "<small>Scrivi il nome (es. Roma, Chieti, Milano). Le coordinate si trovano da sole.</small>";
  h += "<label>Formato ora</label><select name='fmt'><option value='24'";
  if (!cfg.fmt12) h += " selected";
  h += ">24 ore</option><option value='12'";
  if (cfg.fmt12) h += " selected";
  h += ">12 ore (AM/PM)</option></select>";
  h += "<label>Tema colori</label><select name='theme'>";
  for (int i = 0; i < THEME_COUNT; i++) {
    h += "<option value='" + String(i) + "'";
    if (i == cfg.theme) h += " selected";
    h += ">" + String(THEME_NAME[i]) + "</option>";
  }
  h += "</select>";
  if (!ap) {
    h += "<label>Schermata all'avvio (e subito con Aggiorna)</label><select name='ss'><option value='0'";
    if (cfg.startSel == 0) h += " selected";
    h += ">Menu (predefinito)</option>";
    int n = 0;
    for (int m = 0; m < NMENU; m++)
      for (int f = 0; f < funcCount(m); f++) {
        n++;
        h += "<option value='" + String(n) + "'";
        if (cfg.startSel == n) h += " selected";
        h += ">" + String(menuName(m)) + " - " + funcName(m, f) + "</option>";
      }
    h += "</select><small>Scegli un orologio (o un'altra funzione): all'accensione il dispositivo entra direttamente l&igrave;. Premendo Aggiorna ci va subito.</small>";
  }

  if (!ap) {
    h += "<div class='card' style='margin-top:18px'><h2>Salvaschermo</h2><input type='hidden' name='ssf' value='1'>";
    h += "<div class='c' style='margin-top:6px'><input type='checkbox' name='sso' id='sso'";
    if (cfg.ssOn) h += " checked";
    h += "><label for='sso' style='margin:0;color:#fff'>Attiva il salvaschermo</label></div>";
    h += "<small>Dopo un po' di inattivit&agrave; il dispositivo mostra a giro le funzioni scelte qui sotto. Un tocco al pulsante lo ferma e torna dov'eri.</small>";
    h += "<label>Parte dopo <b id='ssmv' style='color:#fff'>" + String(cfg.ssMin) + " min</b> di inattivit&agrave;</label>";
    h += "<input type='range' name='ssm' id='ssm' min='1' max='60' step='1' value='" + String(cfg.ssMin) + "' oninput=\"$('ssmv').textContent=this.value+' min'\">";
    h += "<label>Secondi per ogni funzione <b id='sstv' style='color:#fff'>" + String(cfg.ssSec) + " s</b></label>";
    h += "<input type='range' name='sst' id='sst' min='1' max='60' step='1' value='" + String(cfg.ssSec) + "' oninput=\"$('sstv').textContent=this.value+' s'\">";
    h += "<small>Se scegli una sola funzione resta quella; se ne scegli pi&ugrave; di una vanno a giro.</small>";
    h += "<label style='margin-top:10px'>Funzioni da mostrare</label><div class='coins'>";
    int sn = 0;
    for (int m = 0; m < NMENU; m++)
      for (int f = 0; f < funcCount(m); f++) {
        h += "<label><input type='checkbox' name='sf" + String(sn) + "'";
        if ((cfg.ssMask >> sn) & 1u) h += " checked";
        h += ">" + String(menuName(m)) + (funcCount(m) > 1 ? String(" - ") + funcName(m, f) : String("")) + "</label>";
        sn++;
      }
    h += "</div></div>";
  }

  if (!ap) {
    h += "<label style='margin-top:22px;color:var(--a1);font-size:16px'>Cripto</label>";
    h += "<small style='margin:0 0 8px'>Scegli le criptovalute da mostrare a giro nella schermata Cripto (prezzi in USDT).</small><div class='coins'>";
    for (int i = 0; i < CR_COUNT; i++) {
      h += "<label><input type='checkbox' name='c" + String(i) + "'";
      if ((cfg.cMask >> i) & 1u) h += " checked";
      h += ">" + String(COINS[i].sym) + " <span style='color:#7d8db3;font-size:12px'>" + COINS[i].name + "</span></label>";
    }
    h += "</div><div style='margin-top:10px'><button type='button' class='mini' onclick='ca(true)'>Tutte</button><button type='button' class='mini' onclick='ca(false)'>Nessuna</button></div>";
    h += "<label>Secondi per ogni cripto <b id='csv' style='color:#fff'>" + String(cfg.cSec) + " s</b></label>";
    h += "<input type='range' name='cs' id='cs' min='1' max='60' step='1' value='" + String(cfg.cSec) + "' oninput=\"$('csv').textContent=this.value+' s'\">";
    h += "<small>Col tocco avanti/indietro cambi cripto subito, senza aspettare.</small>";
    h += "<label>Intervallo delle candele</label><select name='ci'>";
    static const char* const CI_LAB[4] = {"5 minuti", "15 minuti", "1 ora", "4 ore"};
    for (int i = 0; i < 4; i++) {
      h += "<option value='" + String(i) + "'";
      if (i == cfg.cInt) h += " selected";
      h += String(">") + CI_LAB[i] + "</option>";
    }
    h += "</select>";
  }

  if (!ap) {
    h += "<label style='margin-top:22px;color:var(--a1);font-size:16px'>Foto</label>";
    h += "<label>Secondi per ogni foto <b id='phsv' style='color:#fff'>" + String(cfg.pSec) + " s</b></label>";
    h += "<input type='range' name='phs' id='phs' min='1' max='60' step='1' value='" + String(cfg.pSec) + "' oninput=\"$('phsv').textContent=this.value+' s'\">";
    h += "<small>Col tocco avanti/indietro cambi foto subito, senza aspettare.</small>";
    h += "<label>Come vengono caricate le foto</label><select name='phf' id='phf'><option value='0'";
    if (cfg.pFit == 0) h += " selected";
    h += ">Adattate automaticamente (riempiono lo schermo)</option><option value='1'";
    if (cfg.pFit == 1) h += " selected";
    h += ">Intere, con bordi neri</option></select><small>Vale per le foto che carichi da ora in poi: quelle gi&agrave; caricate restano come sono. Il caricamento &egrave; nella sezione &laquo;Foto caricate&raquo; qui sotto.</small>";
    h += "<label style='margin-top:22px;color:var(--a1);font-size:16px'>Pomodoro (minuti)</label><div class='row' style='grid-template-columns:1fr 1fr 1fr'>";
    h += "<div><label for='pw'>Lavoro</label><input type='number' name='pw' id='pw' min='1' max='99' value='" + String(cfg.pomW) + "'></div>";
    h += "<div><label for='pb'>Pausa</label><input type='number' name='pb' id='pb' min='1' max='99' value='" + String(cfg.pomB) + "'></div>";
    h += "<div><label for='pl'>Lunga</label><input type='number' name='pl' id='pl' min='1' max='99' value='" + String(cfg.pomL) + "'></div></div>";
    h += "<small>Dopo 4 pomodori di lavoro arriva la pausa lunga.</small>";
    h += "<label>Obiettivo giornaliero (pomodori al giorno)</label><input type='number' name='xpg' min='1' max='12' inputmode='numeric' value='" + String(cfg.xpGoal) + "'>";
    h += "<small>Ogni pomodoro completato vale 25 XP, l'obiettivo del giorno 50 XP in pi&ugrave;. Livelli, badge e statistiche sono nella seconda funzione del Pomodoro (a timer fermo: doppio tocco).</small>";
    h += "<button type='button' class='mini' style='margin-top:10px' onclick='xpr()'>Azzera XP e statistiche</button>";
    h += "<label style='margin-top:22px;color:var(--a1);font-size:16px'>Timer</label><input type='hidden' name='tmf' value='1'>";
    h += "<div class='row' style='grid-template-columns:1fr 1fr 1fr'>";
    h += "<div><label>Ore</label><input type='number' name='tmh' min='0' max='23' inputmode='numeric' value='" + String(cfg.tmH) + "'></div>";
    h += "<div><label>Minuti</label><input type='number' name='tmm' min='0' max='59' inputmode='numeric' value='" + String(cfg.tmM) + "'></div>";
    h += "<div><label>Secondi</label><input type='number' name='tms' min='0' max='59' inputmode='numeric' value='" + String(cfg.tmS) + "'></div></div>";
    h += "<small>Tempo da cui parte il conto alla rovescia della schermata Timer (predefinito 0 ore, 10 minuti, 0 secondi).</small>";
    h += "<label style='margin-top:22px;color:var(--a1);font-size:16px'>Bibi AI</label><input type='hidden' name='aif' value='1'>";
    h += "<small style='margin:0 0 8px'>L'intelligenza artificiale gira su un servizio esterno: il dispositivo manda solo la domanda con meteo, aria e cripto. Per scrivere a Bibi usa la chat qui sotto.</small>";
    h += "<label>Servizio AI</label><select name='aip'><option value='1'";
    if (cfg.aiProv == 1) h += " selected";
    h += ">Compatibile OpenAI (indirizzo a scelta)</option><option value='0'";
    if (cfg.aiProv == 0) h += " selected";
    h += ">Claude (Anthropic)</option></select>";
    h += "<label>Indirizzo del servizio (solo compatibili OpenAI, deve iniziare con https)</label><input name='aiu' autocapitalize='off' value='" + htmlEsc(cfg.aiUrl) + "'>";
    h += "<label>Modello</label><input name='aim' autocapitalize='off' value='" + htmlEsc(cfg.aiModel) + "'>";
    h += "<label>Chiave API</label><input name='aik' type='password' autocomplete='off' placeholder='" + String(cfg.aiKey.length() ? "chiave salvata: lascia vuoto per non cambiarla" : "incolla qui la chiave (se serve)") + "'>";
    h += "<small>Con Claude la chiave &egrave; obbligatoria (modello predefinito claude-haiku-5-5). L'indirizzo predefinito &egrave; un servizio gratuito senza chiave: puoi sostituirlo con un altro compatibile OpenAI.</small>";
    h += "<div class='c'><input type='checkbox' name='aid' id='aid'";
    if (cfg.aiDaily) h += " checked";
    h += "><label for='aid' style='margin:0;color:#fff'>Una frase nuova ogni giorno</label></div>";
    h += "<label style='margin-top:22px;color:var(--a1);font-size:16px'>Radar voli</label><select name='flk'>";
    static const uint8_t FLK[5] = {25, 50, 100, 150, 200};
    for (int i = 0; i < 5; i++) {
      h += "<option value='" + String(FLK[i]) + "'";
      if (cfg.flKm == FLK[i]) h += " selected";
      h += ">Raggio " + String(FLK[i]) + " km</option>";
    }
    h += "</select><small>Mostra gli aerei in volo vicino alla citt&agrave; impostata (dati ADS-B aperti, nessuna chiave).</small>";
    h += "<label style='margin-top:22px;color:var(--a1);font-size:16px'>Terremoti</label><select name='eqm'>";
    static const uint8_t EQM[4] = {20, 25, 30, 40};
    for (int i = 0; i < 4; i++) {
      h += "<option value='" + String(EQM[i]) + "'";
      if (cfg.eqMin == EQM[i]) h += " selected";
      h += ">Italia: magnitudo minima " + String(EQM[i] / 10) + "." + String(EQM[i] % 10) + "</option>";
    }
    h += "</select><small>Italia dati INGV, mondo magnitudo 4.5 o pi&ugrave; (USGS), nessuna chiave. Avviso visivo per eventi significativi (mondo M6+, Italia M4+, oppure M3.5+ entro 200 km).</small>";
    h += "<label style='margin-top:22px;color:var(--a1);font-size:16px'>Orologi nel mondo (Quadranti)</label>";
    for (int i = 0; i < 4; i++) {
      h += "<select name='wc" + String(i) + "' style='margin-top:6px'>";
      for (int c = 0; c < WC_N; c++) {
        h += "<option value='" + String(c) + "'";
        if (wcIdx(i) == c) h += " selected";
        h += ">" + String(WC_CITY[c].name) + "</option>";
      }
      h += "</select>";
    }
    h += "<small>Le quattro citt&agrave; del quinto quadrante. L'ora legale &egrave; calcolata in automatico.</small>";
    h += "<label style='margin-top:22px;color:var(--a1);font-size:16px'>Countdown (fino a 3 eventi)</label><input type='hidden' name='cdf' value='1'>";
    for (int i = 0; i < 3; i++) {
      char ds[12] = "";
      if (cfg.cd[i].m) snprintf(ds, sizeof ds, "%04u-%02u-%02u", (unsigned)cfg.cd[i].y, (unsigned)cfg.cd[i].m, (unsigned)cfg.cd[i].d);
      const String n = String(i);
      h += "<div class='row' style='grid-template-columns:1.3fr 1fr;margin-top:8px'><input type='text' name='c" + n + "n' maxlength='16' placeholder='Nome evento' value='" + htmlEsc(cfg.cd[i].name) + "'>";
      h += "<input type='date' name='c" + n + "d' value='" + String(ds) + "'></div>";
      h += "<div class='c' style='margin-top:4px'><input type='checkbox' name='c" + n + "y' id='c" + n + "y' value='1'";
      if (cfg.cd[i].yearly) h += " checked";
      h += "><label for='c" + n + "y' style='margin:0;color:#fff'>Si ripete ogni anno (compleanni, Natale...)</label></div>";
    }
    h += "<small>Un evento senza data o gi&agrave; passato non viene mostrato. Col tocco avanti/indietro passi da un evento all'altro.</small>";
    h += "<label style='margin-top:22px;color:var(--a1);font-size:16px'>Post-it (fino a 3 note)</label>";
    for (int i = 0; i < 3; i++) {
      const String n = String(i);
      h += "<input type='text' name='t" + n + "' maxlength='40' style='margin-top:8px' placeholder='Testo della nota (max 40 caratteri)' value='" + htmlEsc(cfg.nt[i].text) + "'>";
      h += "<div class='c' style='margin-top:4px'><input type='checkbox' name='t" + n + "o' id='t" + n + "o' value='1'";
      if (cfg.nt[i].on) h += " checked";
      h += "><label for='t" + n + "o' style='margin:0;color:#fff'>Nota " + String(i + 1) + " attiva</label></div>";
    }
    h += "<small>Emoticon riconosciute: :) ;) :D :( :P :O &lt;3 8) :'( ^_^ &mdash; diventano faccine disegnate. Le lettere accentate sono scritte con l'apostrofo (e').</small>";
  }

  h += "<label>Luminosit&agrave; <b id='brv' style='color:#fff'>" + String(cfg.bright) + "%</b></label>";
  h += "<input type='range' name='br' id='br' min='5' max='100' step='5' value='" + String(cfg.bright) + "' oninput=\"sv('br','brv')\">";

  h += "<div class='card' style='margin-top:18px'><h2>Modalit&agrave; notturna</h2>";
  h += "<div class='c' style='margin-top:6px'><input type='checkbox' name='nm' id='nm'";
  if (cfg.nightOn) h += " checked";
  h += "><label for='nm' style='margin:0;color:#fff'>Abbassa la luminosit&agrave; di notte</label></div>";
  h += "<small>nella fascia oraria scelta qui sotto</small>";
  h += "<div class='row'><div><label for='ns'>Dalle</label><input type='time' name='ns' id='ns' value='" + minToStr(cfg.nStart) + "'></div>";
  h += "<div><label for='ne'>Alle</label><input type='time' name='ne' id='ne' value='" + minToStr(cfg.nEnd) + "'></div></div>";
  h += "<label>Luminosit&agrave; notturna <b id='nbv' style='color:#fff'>" + String(cfg.nBright) + "%</b></label>";
  h += "<input type='range' name='nb' id='nb' min='0' max='100' step='1' value='" + String(cfg.nBright) + "' oninput=\"sv('nb','nbv')\">";
  h += "<small>0% = schermo spento durante la notte</small>";
  h += "<div class='c' style='margin-top:12px'><input type='checkbox' name='nns' id='nns'";
  if (cfg.nightNoSs) h += " checked";
  h += "><label for='nns' style='margin:0;color:#fff'>Disattiva salvaschermo in modalit&agrave; notturna</label></div>";
  h += "<small>Di notte il salvaschermo resta spento e il display mostra solo il Meteo (principale).</small></div>";

  if (!ap) {                                  // Casa: Home Assistant
    static const char* const HK[6] = {"-", "Temperatura", "Potenza istantanea", "Energia giornaliera", "Luce", "Movimento"};
    h += "<div class='card' style='margin-top:18px'><h2>Casa (Home Assistant)</h2><input type='hidden' name='haf' value='1'>";
    h += "<small style='margin-top:0'>Usa l'API REST di Home Assistant. Serve un token di accesso a lungo termine (profilo utente di Home Assistant, sezione Sicurezza).</small>";
    h += "<label for='hau'>Indirizzo di Home Assistant</label><input name='hau' id='hau' maxlength='80' placeholder='http://192.168.1.10:8123' value='" + htmlEsc(cfg.haUrl) + "'>";
    h += "<label for='hat'>Token</label><input type='password' name='hat' id='hat' maxlength='260' autocomplete='off' placeholder='";
    h += cfg.haTok.length() ? "salvato (lascia vuoto per non cambiarlo)" : "incolla qui il token";
    h += "'>";
    h += "<label for='has'>Secondi tra gli aggiornamenti (5-60)</label><input type='number' name='has' id='has' min='5' max='60' value='" + String(cfg.haSec) + "'>";
    h += "<button type='button' class='mini' onclick='hatest()'>Prova la connessione</button><div class='st' id='hast'>&nbsp;</div>";
    h += "<small>Sul display: 1 potenza, 1 energia giornaliera, 4 temperature, 4 luci e 4 sensori di movimento (le righe in pi&ugrave; sono ignorate). Tocco sul display: 1 tocco = luce successiva, 2 tocchi = accende/spegne.</small>";
    for (int i = 0; i < HA_N; i++) {
      h += "<div class='row' style='grid-template-columns:1.2fr 1.6fr .8fr;margin-top:6px'><select name='hk" + String(i) + "'>";
      for (int k = 0; k < 6; k++) {
        h += "<option value='" + String(k) + "'";
        if (cfg.ha[i].kind == k) h += " selected";
        h += ">" + String(HK[k]) + "</option>";
      }
      h += "</select><input name='he" + String(i) + "' maxlength='47' placeholder='sensor.nome_entita' value='" + htmlEsc(String(cfg.ha[i].ent)) + "'>";
      h += "<input name='hl" + String(i) + "' maxlength='8' placeholder='Nome' value='" + htmlEsc(String(cfg.ha[i].lab)) + "'></div>";
    }
    h += "</div>";
  }

  h += "<div class='c'><input type='checkbox' name='inv' id='inv'";
  if (cfg.inv) h += " checked";
  h += "><label for='inv' style='margin:0'>Inverti i colori (se lo schermo sembra un negativo)</label></div>";
  h += "<div class='c'><input type='checkbox' name='rot' id='rot'";
  if (cfg.rot) h += " checked";
  h += "><label for='rot' style='margin:0'>Ruota lo schermo di 180&deg;</label></div>";
  if (ap) h += "<button class='main' type='submit'>Salva e riavvia</button>";
  h += "</form>";

  if (!ap) {
    h += R"HTML(<div class='card'><h2>Chat con Bibi</h2>
<small style='margin-top:0'>Scrivi a Bibi: sul display si mette a pensare e poi risponde con la sua espressione. Ricorda gli ultimi scambi.</small>
<div id='bchat' style='max-height:280px;overflow:auto;margin-top:10px'></div>
<div class='row' style='grid-template-columns:1fr auto;margin-top:8px'><input id='bq' maxlength='160' placeholder='Bibi, come sar&agrave; il tempo domani?' onkeydown="if(event.key==='Enter')bsend()"><button type='button' class='mini' style='margin:0' onclick='bsend()'>Invia</button></div>
<div class='st' id='bst'>&nbsp;</div>
<button type='button' class='mini' onclick='bclear()'>Cancella la memoria</button><button type='button' class='mini' onclick='bdaily()'>Frase del giorno</button></div>
<div class='card'><h2>Foto caricate <span id='phn' style='color:var(--dim);font-size:14px'></span></h2>
<small style='margin-top:0'>Le foto vengono portate a 240&times;240 e compresse qui nel browser (8-15 KB ciascuna). Massimo 20.</small>
<div class='thumbs' id='thumbs'></div>
<input type='file' id='phfile' accept='image/*' multiple style='margin-top:12px'>
<button class='main' type='button' id='phadd' onclick='addPh()'>Carica le foto</button>
<div class='st' id='phm'>&nbsp;</div><small id='phfree'></small></div>)HTML";
    h += R"HTML(<div class='card'><h2>Aggiornamento firmware (OTA)</h2>
<small style='margin-top:0'>Scegli il file <b>nmtv-firmware-app.bin</b> (non quello &laquo;completo&raquo;) e premi Aggiorna. Il dispositivo si riavvia da solo.</small>
<input type='file' id='fw' accept='.bin' style='margin-top:12px'>
<button class='main' type='button' onclick='ota()'>Aggiorna firmware</button>
<progress id='pg' value='0' max='100'></progress><div class='st' id='om'>&nbsp;</div></div>
<div class='card' style='border-color:#6b2a35'><h2 style='color:#ff8791'>Ripristino di fabbrica</h2>
<small style='margin-top:0'>Cancella tutte le impostazioni e la rete WiFi: il dispositivo riparte dalla configurazione iniziale (rete NM-TV-Setup).</small>
<button class='danger' type='button' onclick='fact()'>Ripristina le impostazioni di fabbrica</button></div>)HTML";
  }
  h += "<small style='margin-top:18px'>Firmware ";
  h += FW_VERSION;
  h += "</small><div id='toast'></div>";

  if (!ap) {
    h += R"HTML(<div class='bar'><div><button class='p' id='ba' type='button' onclick='apply()'>Aggiorna</button><button class='s' type='button' onclick='rst()'>Riavvia</button></div></div>)HTML";
  }

  h += R"HTML(<script>
function $(i){return document.getElementById(i)}
function sv(i,o){$(o).textContent=$(i).value+'%'}
function toast(t){var e=$('toast');e.textContent=t;e.className='show';setTimeout(function(){e.className=''},2400)}
</script>)HTML";

  if (!ap) {
    h += R"HTML(<script>
function k(b){fetch('/tasto?b='+b).then(function(r){return r.text()}).then(function(t){$('st').textContent=t}).catch(function(){})}
function s(){fetch('/stato').then(function(r){return r.text()}).then(function(t){$('st').textContent=t}).catch(function(){})}
setInterval(s,3000);s();
function hatest(){var o=$('hast');o.textContent='Provo...';
fetch('/casa/test',{method:'POST',headers:{'Content-Type':'application/x-www-form-urlencoded'},body:new URLSearchParams({u:$('hau').value,t:$('hat').value}).toString()})
.then(function(r){return r.text()}).then(function(t){o.textContent=t}).catch(function(){o.textContent='Connessione interrotta'})}
function apply(){var b=$('ba');b.disabled=true;
fetch('/apply',{method:'POST',headers:{'Content-Type':'application/x-www-form-urlencoded'},body:new URLSearchParams(new FormData($('cfg'))).toString()})
.then(function(r){return r.text()}).then(function(t){toast(t=='OK'?'Aggiornato sul dispositivo':t);b.disabled=false;s()})
.catch(function(){toast('Connessione interrotta');b.disabled=false})}
function rst(){if(confirm('Riavviare il dispositivo?\n\nLe modifiche non applicate con Aggiorna andranno perse.')){
fetch('/riavvia',{method:'POST'}).catch(function(){});document.body.innerHTML='<h2 style="font-family:system-ui;padding:30px;color:#e8eefc">Riavvio in corso</h2><p style="font-family:system-ui;padding:0 30px;color:#8b95bd">Ricarica la pagina tra qualche secondo.</p>'}}
var PHN=0,PHMAX=20;
function phm(t){$('phm').textContent=t}
function phLoad(){fetch('/foto/elenco',{cache:'no-store'}).then(function(r){return r.json()}).then(function(j){
PHN=j.photos.length;PHMAX=j.max;var b=$('thumbs');b.innerHTML='';
j.photos.forEach(function(p){var d=document.createElement('div');d.className='tb';var im=document.createElement('img');im.src='/foto/img?i='+p.i+'&v='+j.rev;d.appendChild(im);
var x=document.createElement('button');x.type='button';x.textContent='×';x.onclick=function(){delPh(p.i)};d.appendChild(x);b.appendChild(d)});
$('phn').textContent=PHN+' / '+PHMAX;
$('phfree').textContent=(j.fs?('Spazio libero: '+Math.round(j.free/1024)+' KB'):'Memoria foto non disponibile')+((j.fs&&j.total<400000)?' - memoria ridotta: per 20 foto flasha una volta via cavo il file completo':'');
$('phadd').disabled=PHN>=PHMAX||!j.fs}).catch(function(){phm('Impossibile leggere le foto')})}
function toJpg(file,fill){return new Promise(function(ok,ko){var u=URL.createObjectURL(file),im=new Image();
im.onload=function(){URL.revokeObjectURL(u);var sw=im.naturalWidth,sh=im.naturalHeight;if(!sw||!sh){ko(new Error('immagine vuota'));return}
var s=fill?Math.max(240/sw,240/sh):Math.min(240/sw,240/sh),w=Math.round(sw*s),h=Math.round(sh*s);
var cur=im,cw=sw,ch=sh;
while(cw/2>=w&&ch/2>=h){var t=document.createElement('canvas');t.width=Math.ceil(cw/2);t.height=Math.ceil(ch/2);var g=t.getContext('2d');g.imageSmoothingQuality='high';g.drawImage(cur,0,0,t.width,t.height);cur=t;cw=t.width;ch=t.height}
var c=document.createElement('canvas');c.width=c.height=240;var g2=c.getContext('2d');g2.fillStyle='#000';g2.fillRect(0,0,240,240);g2.imageSmoothingQuality='high';g2.drawImage(cur,(240-w)/2,(240-h)/2,w,h);
var qs=[.92,.85,.78,.7,.62,.55,.48,.4,.33,.27],i=0,best=null;
(function next(){if(i>=qs.length){if(best&&best.size<=36000)ok(best);else ko(new Error('foto troppo complessa'));return}
c.toBlob(function(b){if(b&&b.size<=15000){ok(b);return}if(b)best=b;i++;next()},'image/jpeg',qs[i])})()};
im.onerror=function(){URL.revokeObjectURL(u);ko(new Error('immagine non leggibile'))};im.src=u})}
function addPh(){var fs=Array.prototype.slice.call($('phfile').files);if(!fs.length){phm('Scegli prima le foto');return}
var fill=$('phf').value!=='1',b=$('phadd');b.disabled=true;var n=0;
(function one(i){if(i>=fs.length||PHN+n>=PHMAX){b.disabled=false;$('phfile').value='';phm(n?(n+(n>1?' foto aggiunte':' foto aggiunta')):'Nessuna foto aggiunta');phLoad();return}
phm('Preparo '+fs[i].name+' ('+(i+1)+'/'+fs.length+')...');
toJpg(fs[i],fill).then(function(bl){phm('Invio '+fs[i].name+' ('+Math.round(bl.size/1024)+' KB)...');var fd=new FormData();fd.append('photo',bl,'photo.jpg');return fetch('/foto',{method:'POST',body:fd})})
.then(function(r){return r.json()}).then(function(j){if(!j.ok)throw new Error(j.err||'errore');n++;one(i+1)})
.catch(function(e){b.disabled=false;phm('Errore con '+fs[i].name+': '+e.message);phLoad()})})(0)}
function delPh(i){if(!confirm('Eliminare questa foto?'))return;fetch('/foto/del?i='+i,{method:'POST'}).then(phLoad).catch(phLoad)}
phLoad();
function bload(){fetch('/bibi/chat',{cache:'no-store'}).then(function(r){return r.json()}).then(function(j){var b=$('bchat');b.innerHTML='';
function add(u,t,m){var d=document.createElement('div');d.style.cssText='margin:6px 0;padding:8px 10px;border-radius:10px;background:'+(u?'#18204a':'#0b1030')+';text-align:'+(u?'right':'left');d.textContent=(u?'':'Bibi'+(m?' ('+m+')':'')+': ')+t;b.appendChild(d)}
if(j.daily&&!j.log.length)add(false,j.daily,'frase del giorno');
j.log.forEach(function(x){add(x.u,x.t,x.m)});if(j.busy&&j.pending)add(true,j.pending);b.scrollTop=b.scrollHeight;
$('bst').textContent=j.busy?'Bibi sta pensando...':(j.err||'\u00a0');if(j.busy)setTimeout(bload,1500)}).catch(function(){})}
function bsend(){var q=$('bq').value.trim();if(!q)return;$('bq').value='';
fetch('/bibi/ask',{method:'POST',headers:{'Content-Type':'application/x-www-form-urlencoded'},body:'q='+encodeURIComponent(q)}).then(function(r){return r.text()}).then(function(t){if(t!='OK')toast(t);bload()}).catch(function(){toast('Connessione interrotta')})}
function bdaily(){fetch('/bibi/ask',{method:'POST',headers:{'Content-Type':'application/x-www-form-urlencoded'},body:'q='+encodeURIComponent('Dimmi la tua frase del giorno.')}).then(function(r){return r.text()}).then(function(t){if(t!='OK')toast(t);bload()})}
function bclear(){if(confirm('Cancellare la memoria della conversazione?'))fetch('/bibi/clear',{method:'POST'}).then(bload)}
function xpr(){if(confirm('Azzerare XP, livelli, badge e statistiche del Pomodoro?'))fetch('/xp/reset',{method:'POST'}).then(function(){toast('XP azzerati')})}
bload();
function ca(v){document.querySelectorAll('.coins input').forEach(function(e){e.checked=v})}
function fact(){if(confirm('Ripristinare le impostazioni di fabbrica?\n\nVerranno cancellate tutte le impostazioni e la rete WiFi: il dispositivo ripartira dalla configurazione iniziale (rete NM-TV-Setup).')){
fetch('/factory',{method:'POST'}).then(function(){document.body.innerHTML='<h2 style="font-family:system-ui;padding:30px;color:#e8eefc">Ripristino in corso</h2><p style="font-family:system-ui;padding:0 30px;color:#8b95bd">Il dispositivo si riavvia. Tra qualche secondo collegati alla rete NM-TV-Setup e apri 192.168.4.1 per configurarlo.</p>'}).catch(function(){})}}
function ota(){var f=$('fw').files[0];if(!f){alert('Scegli prima il file .bin');return}
var fd=new FormData();fd.append('firmware',f,f.name);var x=new XMLHttpRequest();x.open('POST','/update');
x.upload.onprogress=function(e){if(e.lengthComputable){$('pg').value=e.loaded/e.total*100}};
x.onload=function(){$('om').textContent=(x.responseText=='OK')?'Aggiornamento completato: il dispositivo si riavvia...':'Errore: '+x.responseText};
x.onerror=function(){$('om').textContent='Connessione interrotta (se la barra era al 100% il dispositivo si sta riavviando)'};
$('om').textContent='Caricamento in corso, non scollegare il dispositivo...';x.send(fd)}
</script>)HTML";
  }
  h += "</body></html>";
  return h;
}

void handleRoot() {
  server.send(200, "text/html; charset=utf-8", buildPage(WiFi.getMode() == WIFI_AP || WiFi.getMode() == WIFI_AP_STA));
}

// "HH:MM" <-> minuti dalla mezzanotte
bool strToMin(const String& s, uint16_t& out) {
  if (s.length() < 5 || s[2] != ':') return false;
  int hh = s.substring(0, 2).toInt(), mm = s.substring(3, 5).toInt();
  if (hh < 0 || hh > 23 || mm < 0 || mm > 59) return false;
  out = (uint16_t)(hh * 60 + mm);
  return true;
}

struct Changes {
  bool wifi = false, city = false;
};

// legge i campi del modulo di configurazione (usato da "Salva e riavvia" e da "Aggiorna")
Changes readArgs() {
  Changes ch;
  String ssid = server.arg("ssid_manual");
  ssid.trim();
  if (!ssid.length()) {
    ssid = server.arg("ssid");
    ssid.trim();
  }
  String pass = server.arg("pass");
  if (ssid.length() && ssid != cfg.ssid) {
    cfg.ssid = ssid;
    cfg.pass = pass;
    ch.wifi = true;
  } else if (pass.length()) {
    cfg.pass = pass;
    ch.wifi = true;
  }
  String c = server.arg("cityq");
  c.trim();
  if (c.length() && c != cfg.cityq) {
    cfg.cityq = c;
    cfg.geo = false;
    ch.city = true;
  }
  cfg.fmt12 = server.arg("fmt") == "12";
  int t = server.arg("theme").toInt();
  cfg.theme = (t >= 0 && t < THEME_COUNT) ? (uint8_t)t : 0;
  cfg.inv = server.hasArg("inv");
  cfg.rot = server.hasArg("rot");
  if (server.hasArg("br")) {
    int b = server.arg("br").toInt();
    cfg.bright = (uint8_t)(b < 5 ? 5 : (b > 100 ? 100 : b));
  }
  if (server.hasArg("ss")) {
    int v = server.arg("ss").toInt();
    cfg.startSel = (uint8_t)((v < 0 || v > selTotal()) ? 0 : v);
  }
  if (server.hasArg("cs")) {                 // sezione Cripto presente nel modulo
    int v = server.arg("cs").toInt();
    cfg.cSec = (uint8_t)(v < 1 ? 1 : (v > 60 ? 60 : v));
    int ci = server.arg("ci").toInt();
    if (ci >= 0 && ci <= 3) cfg.cInt = (uint8_t)ci;
    uint32_t m = 0;
    for (int i = 0; i < CR_COUNT; i++)
      if (server.hasArg("c" + String(i))) m |= (1u << i);
    cfg.cMask = m ? m : 1u;                  // almeno una cripto
  }
  if (server.hasArg("phs")) {                // sezioni Foto e Pomodoro presenti nel modulo
    int v = server.arg("phs").toInt();
    cfg.pSec = (uint8_t)(v < 1 ? 1 : (v > 60 ? 60 : v));
    cfg.pFit = server.arg("phf") == "1" ? 1 : 0;
    int w = server.arg("pw").toInt(), b = server.arg("pb").toInt(), l = server.arg("pl").toInt();
    cfg.pomW = (uint8_t)(w < 1 ? 1 : (w > 99 ? 99 : w));
    cfg.pomB = (uint8_t)(b < 1 ? 1 : (b > 99 ? 99 : b));
    cfg.pomL = (uint8_t)(l < 1 ? 1 : (l > 99 ? 99 : l));
  }
  if (server.hasArg("tmf")) {                // sezione Timer presente nel modulo
    int th_ = server.arg("tmh").toInt(), tm_ = server.arg("tmm").toInt(), ts_ = server.arg("tms").toInt();
    th_ = th_ < 0 ? 0 : (th_ > 23 ? 23 : th_);
    tm_ = tm_ < 0 ? 0 : (tm_ > 59 ? 59 : tm_);
    ts_ = ts_ < 0 ? 0 : (ts_ > 59 ? 59 : ts_);
    if (th_ + tm_ + ts_ == 0) { tm_ = 10; }  // zero non ha senso: torna al predefinito
    cfg.tmH = (uint8_t)th_;
    cfg.tmM = (uint8_t)tm_;
    cfg.tmS = (uint8_t)ts_;
  }
  if (server.hasArg("xpg")) {
    int g = server.arg("xpg").toInt();
    cfg.xpGoal = (uint8_t)(g < 1 ? 1 : (g > 12 ? 12 : g));
  }
  if (server.hasArg("aif")) {                // sezioni Bibi AI, Radar voli e Orologi nel mondo presenti nel modulo
    const uint8_t oldProv = cfg.aiProv;
    cfg.aiProv = server.arg("aip").toInt() == 0 ? 0 : 1;
    String u = server.arg("aiu"), m = server.arg("aim"), k = server.arg("aik");
    u.trim();
    m.trim();
    k.trim();
    cfg.aiUrl = (u.length() && u.length() < 200) ? u : String("https://text.pollinations.ai/openai");
    cfg.aiModel = m.length() < 70 ? m : m.substring(0, 70);
    if (k.length() && k.length() < 200) cfg.aiKey = k;
    if (cfg.aiProv == 0 && (cfg.aiModel.length() == 0 || cfg.aiModel == "openai")) cfg.aiModel = "claude-haiku-5-5";
    if (cfg.aiProv == 1 && oldProv == 0 && cfg.aiModel.startsWith("claude")) cfg.aiModel = "openai";
    cfg.aiDaily = server.hasArg("aid");
    const int fk = server.arg("flk").toInt();
    cfg.flKm = (uint8_t)((fk >= 10 && fk <= 250) ? fk : 50);
    const int em = server.arg("eqm").toInt();
    cfg.eqMin = (uint8_t)((em >= 10 && em <= 50) ? em : 25);
    for (int i = 0; i < 4; i++) {
      const int v = server.arg("wc" + String(i)).toInt();
      cfg.wc[i] = (uint8_t)((v >= 0 && v < WC_N) ? v : 255);
    }
  }
  if (server.hasArg("cdf")) {                // sezioni Countdown e Post-it presenti nel modulo
    for (int i = 0; i < 3; i++) {
      const String n = String(i);
      noteCopy(cfg.cd[i].name, sizeof cfg.cd[i].name, server.arg("c" + n + "n").c_str());
      cdSetDate(cfg.cd[i], server.arg("c" + n + "d"));
      cfg.cd[i].yearly = server.hasArg("c" + n + "y");
      noteCopy(cfg.nt[i].text, sizeof cfg.nt[i].text, server.arg("t" + n).c_str());
      cfg.nt[i].on = server.hasArg("t" + n + "o");
    }
  }
  if (server.hasArg("ssf")) {                // sezione Salvaschermo presente nel modulo
    cfg.ssOn = server.hasArg("sso");
    int mn = server.arg("ssm").toInt(), sc = server.arg("sst").toInt();
    cfg.ssMin = (uint8_t)(mn < 1 ? 1 : (mn > 60 ? 60 : mn));
    cfg.ssSec = (uint8_t)(sc < 1 ? 1 : (sc > 60 ? 60 : sc));
    uint32_t mk = 0;
    for (int i = 0; i < selTotal() && i < 32; i++)
      if (server.hasArg("sf" + String(i))) mk |= (1u << i);
    cfg.ssMask = mk ? mk : 1u;               // almeno una funzione
  }
  if (server.hasArg("haf")) {                // sezione Casa presente nel modulo
    String u = server.arg("hau");
    u.trim();
    while (u.endsWith("/")) u.remove(u.length() - 1);
    if (u.length() && !u.startsWith("http://") && !u.startsWith("https://")) u = "http://" + u;
    String t = server.arg("hat");
    t.trim();
    int sc = server.arg("has").toInt();
    xSemaphoreTake(mtx, portMAX_DELAY);
    cfg.haUrl = u;
    if (t.length()) cfg.haTok = t;               // campo vuoto = tieni il token salvato
    cfg.haSec = (uint8_t)(sc < 5 ? 5 : (sc > 60 ? 60 : sc));
    for (int i = 0; i < HA_N; i++) {
      int k = server.arg("hk" + String(i)).toInt();
      cfg.ha[i].kind = (uint8_t)(k < 0 || k > 5 ? 0 : k);
      const String e = server.arg("he" + String(i));
      int o = 0;
      for (size_t j = 0; j < e.length() && o < (int)sizeof(cfg.ha[i].ent) - 1; j++) {
        char c = e[j];
        if (c >= 'A' && c <= 'Z') c = (char)(c + 32);
        if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '.') cfg.ha[i].ent[o++] = c;
      }
      cfg.ha[i].ent[o] = 0;
      const String l = server.arg("hl" + String(i));
      o = 0;
      for (size_t j = 0; j < l.length() && o < (int)sizeof(cfg.ha[i].lab) - 1; j++) {
        const char c = l[j];
        if (c >= 32 && c < 127 && c != '|' && c != '<' && c != '>' && c != '&' && c != '\'') cfg.ha[i].lab[o++] = c;
      }
      cfg.ha[i].lab[o] = 0;
    }
    xSemaphoreGive(mtx);
  }
  cfg.nightOn = server.hasArg("nm");
  cfg.nightNoSs = server.hasArg("nns");
  uint16_t m;
  if (strToMin(server.arg("ns"), m)) cfg.nStart = m;
  if (strToMin(server.arg("ne"), m)) cfg.nEnd = m;
  if (server.hasArg("nb")) {
    int b = server.arg("nb").toInt();
    cfg.nBright = (uint8_t)(b < 0 ? 0 : (b > 100 ? 100 : b));
  }
  return ch;
}

void handleCasaTest() {                      // prova la connessione a Home Assistant (con i valori del modulo)
  String u = server.arg("u"), t = server.arg("t");
  u.trim();
  t.trim();
  while (u.endsWith("/")) u.remove(u.length() - 1);
  if (!u.length()) u = cfg.haUrl;
  if (!t.length()) t = cfg.haTok;
  if (u.length() && !u.startsWith("http://") && !u.startsWith("https://")) u = "http://" + u;
  String r;
  if (!u.length() || !t.length()) r = "Inserisci indirizzo e token";
  else {
    String body;
    const int c = haCall(u, t, "/api/", nullptr, &body);
    if (c == 200) r = "Connessione riuscita";
    else if (c == 401 || c == 403) r = "Token non valido (" + String(c) + ")";
    else if (c > 0) r = "Risposta inattesa: HTTP " + String(c);
    else r = "Home Assistant non raggiungibile (controlla indirizzo e porta)";
  }
  server.send(200, "text/plain; charset=utf-8", r);
}

void handleSave() {
  readArgs();
  saveCfg();
  server.send(200, "text/html; charset=utf-8",
              String("<!DOCTYPE html><html lang='it'><head><meta charset='utf-8'>"
                     "<meta name='viewport' content='width=device-width,initial-scale=1'></head>"
                     "<body style='font-family:system-ui;background:#05060f;color:#e8eefc;padding:30px'>"
                     "<h2>Salvato!</h2><p>Il dispositivo si riavvia...</p></body></html>"));
  delay(1500);
  ESP.restart();
}

uint32_t wifiReconnectAt = 0;

// "Aggiorna": salva e applica subito le opzioni, senza riavviare
void handleApply() {
  if (inSplash || gPortal) {
    server.send(200, "text/plain; charset=utf-8", "Attendi la fine dell'avvio");
    return;
  }
  const uint8_t oldSel = cfg.startSel;
  Changes ch = readArgs();
  saveCfg();
  if (poState == 0) poReset();               // timer fermo: ricarica i tempi nuovi
  if (tmState == 0) tmReset();
  int sm, sf;
  if (cfg.startSel != oldSel && selToMF(cfg.startSel, sm, sf)) {   // scelta una funzione: ci va subito
    menuIdx = sm;
    funcIdx = sf;
    inFunc = true;
  }
  applyTheme(cfg.theme);
  tft.setRotation(cfg.rot ? 2 : 0);
  tft.invertDisplay(cfg.inv);
  applyBrightness(true);
  if (ch.wifi) wifiReconnectAt = millis() + 600;   // dopo aver risposto al browser
  needFull = true;
  server.send(200, "text/plain; charset=utf-8", "OK");
}

// ---- foto: elenco, anteprima, caricamento, eliminazione ----
static File upFile;
static int upSlot = -1;
static size_t upBytes = 0;
static bool upOk = false;
static const char* upErr = "errore sconosciuto";

static void upAbort(const char* why) {
  if (upFile) upFile.close();
  if (upSlot >= 0) {
    char p[16];
    phPath(p, sizeof p, upSlot);
    LittleFS.remove(p);
  }
  upSlot = -1;
  upOk = false;
  upErr = why;
}

// riceve la foto a blocchi (multipart) e la scrive direttamente nella memoria
void handlePhotoUpload() {
  HTTPUpload& u = server.upload();
  if (u.status == UPLOAD_FILE_START) {
    upOk = false;
    upErr = "errore sconosciuto";
    upBytes = 0;
    upSlot = -1;
    if (upFile) upFile.close();
    if (!fsOk) {
      upErr = "memoria foto non disponibile";
      return;
    }
    char p[16];
    for (int i = 0; i < PH_MAX; i++) {
      phPath(p, sizeof p, i);
      if (!LittleFS.exists(p)) {
        upSlot = i;
        break;
      }
    }
    if (upSlot < 0) {
      upErr = "limite di 20 foto raggiunto";
      return;
    }
    if (LittleFS.totalBytes() - LittleFS.usedBytes() < 24UL * 1024UL) {
      upSlot = -1;
      upErr = "memoria del dispositivo piena";
      return;
    }
    phPath(p, sizeof p, upSlot);
    upFile = LittleFS.open(p, "w");
    if (!upFile) {
      upSlot = -1;
      upErr = "scrittura non riuscita";
    }
  } else if (u.status == UPLOAD_FILE_WRITE) {
    if (!upFile) return;
    if (upBytes == 0 && (u.currentSize < 2 || u.buf[0] != 0xFF || u.buf[1] != 0xD8)) {
      upAbort("formato non valido");
      return;
    }
    if (upBytes + u.currentSize > PH_MAX_BYTES) {
      upAbort("foto troppo grande");
      return;
    }
    if (upFile.write(u.buf, u.currentSize) != u.currentSize) {
      upAbort("memoria del dispositivo piena");
      return;
    }
    upBytes += u.currentSize;
  } else if (u.status == UPLOAD_FILE_END) {
    if (!upFile) return;
    upFile.close();
    if (upBytes < 200) {
      upAbort("file non valido");
      return;
    }
    upOk = true;
  } else if (u.status == UPLOAD_FILE_ABORTED) {
    upAbort("invio interrotto");
  }
}

void handlePhotoDone() {
  server.sendHeader("Cache-Control", "no-store");
  if (upOk) {
    phScan();
    phRev++;
    char b[40];
    snprintf(b, sizeof b, "{\"ok\":true,\"i\":%d}", upSlot);
    server.send(200, "application/json", b);
  } else {
    server.send(400, "application/json", String("{\"ok\":false,\"err\":\"") + upErr + "\"}");
  }
  upOk = false;
  upSlot = -1;
}

void handlePhotoList() {
  String s;
  s.reserve(120 + phN * 24);
  s += "{\"max\":";
  s += PH_MAX;
  s += ",\"rev\":";
  s += (unsigned long)phRev;
  s += ",\"fs\":";
  s += fsOk ? "true" : "false";
  s += ",\"free\":";
  s += fsOk ? (unsigned long)(LittleFS.totalBytes() - LittleFS.usedBytes()) : 0UL;
  s += ",\"total\":";
  s += fsOk ? (unsigned long)LittleFS.totalBytes() : 0UL;
  s += ",\"photos\":[";
  for (int k = 0; k < phN; k++) {
    if (k) s += ',';
    s += "{\"i\":";
    s += (int)phSlots[k];
    s += '}';
  }
  s += "]}";
  server.sendHeader("Cache-Control", "no-store");
  server.send(200, "application/json", s);
}

void handlePhotoImg() {
  const int i = server.arg("i").toInt();
  char p[16];
  phPath(p, sizeof p, i);
  if (!fsOk || i < 0 || i >= PH_MAX || !LittleFS.exists(p)) {
    server.send(404, "text/plain", "non trovata");
    return;
  }
  File f = LittleFS.open(p, "r");
  server.sendHeader("Cache-Control", "max-age=86400");
  server.streamFile(f, "image/jpeg");
  f.close();
}

void handlePhotoDel() {
  const int i = server.arg("i").toInt();
  if (fsOk && i >= 0 && i < PH_MAX) {
    char p[16];
    phPath(p, sizeof p, i);
    LittleFS.remove(p);
    phScan();
    phRev++;
  }
  server.send(200, "text/plain; charset=utf-8", "OK");
}

void handleBibiChat() {
  JsonDocument d;
  JsonArray log = d["log"].to<JsonArray>();
  xSemaphoreTake(mtx, portMAX_DELAY);
  for (int i = 0; i < aiHistN; i++) {
    JsonObject o = log.add<JsonObject>();
    o["u"] = aiHist[i].user;
    if (aiHist[i].user) {
      o["t"] = aiHist[i].raw;
    } else {
      uint8_t mood;
      String sh, lg;
      aiParse(aiHist[i].raw, mood, sh, lg);
      o["t"] = lg;
      o["m"] = AI_MOODS[mood];
    }
  }
  d["busy"] = aiState != 0;
  if (aiState != 0) d["pending"] = aiQ;
  d["err"] = aiErr;
  d["daily"] = (aiDailyKey && aiDailyKey == aiDayKey()) ? aiDailyText : String("");
  xSemaphoreGive(mtx);
  String out;
  serializeJson(d, out);
  server.send(200, "application/json; charset=utf-8", out);
}
void handleBibiAsk() {
  String q = server.arg("q");
  q.trim();
  if (q.length() > 160) q = q.substring(0, 160);
  if (!q.length()) { server.send(200, "text/plain; charset=utf-8", "Scrivi qualcosa a Bibi"); return; }
  if (!aiAsk(q, 0)) { server.send(200, "text/plain; charset=utf-8", "Bibi sta ancora rispondendo: aspetta un attimo"); return; }
  server.send(200, "text/plain; charset=utf-8", "OK");
}
void handleBibiClear() {
  aiClearHist();
  server.send(200, "text/plain; charset=utf-8", "OK");
}
void handleXpReset() {
  xpReset();
  needFull = true;
  server.send(200, "text/plain; charset=utf-8", "OK");
}

void handleRestart() {
  server.send(200, "text/plain; charset=utf-8", "OK");
  delay(300);
  ESP.restart();
}

bool factoryPending = false;
uint32_t factoryAt = 0;

void handleFactory() {
  server.send(200, "text/plain; charset=utf-8", "OK");
  factoryPending = true;
  factoryAt = millis() + 800;
}

// ripristino di fabbrica: cancella impostazioni e rete WiFi, poi riparte dal portale di configurazione
void doFactory() {
  gPortal = true;
  tft.fillScreen(C_BG);
  drawStr("RIPRISTINO", 120, 96, 4, 1, C_TEXT, C_BG);
  drawStr("in corso...", 120, 136, 2, 1, C_DIM, C_BG);
  prefs.begin("nmtv", false);
  prefs.clear();
  prefs.end();
  if (fsOk) LittleFS.format();           // cancella anche le foto
  WiFi.disconnect(true, true);
  delay(400);
  ESP.restart();
}

// i tre tasti della pagina web: indietro = doppio click, entra/esci = pressione lunga, avanti = click
void handleKey() {
  String b = server.arg("b");
  if (!inSplash && !gPortal) {
    if (b == "prev") handleGesture(G_DOUBLE);
    else if (b == "enter") handleGesture(G_LONG);
    else if (b == "next") handleGesture(G_SINGLE);
  }
  server.send(200, "text/plain; charset=utf-8", stateText());
}

void handleState() {
  server.send(200, "text/plain; charset=utf-8", stateText());
}

// aggiornamento firmware da browser
void handleUpdateUpload() {
  HTTPUpload& u = server.upload();
  if (u.status == UPLOAD_FILE_START) {
    otaOk = true;
    otaBegun = false;
    otaFirst = true;
    otaErr = "";
    gPortal = true;                 // ferma il task dati durante l'aggiornamento
    if (u.filename.indexOf("completo") >= 0) {
      otaOk = false;
      otaErr = "usa il file nmtv-firmware-app.bin, non quello completo";
    } else {
      otaScreen("Caricamento...", "Non scollegare");
      Serial.printf("OTA: %s\n", u.filename.c_str());
      if (Update.begin(UPDATE_SIZE_UNKNOWN)) otaBegun = true;
      else { otaOk = false; otaErr = "spazio insufficiente"; }
    }
  } else if (u.status == UPLOAD_FILE_WRITE) {
    if (otaOk) {
      if (otaFirst) {
        otaFirst = false;
        if (u.buf[0] != 0xE9) { otaOk = false; otaErr = "file non valido"; }
      }
      if (otaOk && Update.write(u.buf, u.currentSize) != u.currentSize) {
        otaOk = false;
        otaErr = "scrittura fallita";
      }
    }
  } else if (u.status == UPLOAD_FILE_END) {
    if (otaOk) {
      if (!Update.end(true)) { otaOk = false; otaErr = "immagine non valida"; }
    } else if (otaBegun) {
      Update.abort();
    }
  } else if (u.status == UPLOAD_FILE_ABORTED) {
    if (otaBegun) Update.abort();
    otaOk = false;
    otaErr = "interrotto";
  }
}

void handleUpdateDone() {
  bool ok = otaOk && !Update.hasError();
  server.sendHeader("Connection", "close");
  server.send(200, "text/plain; charset=utf-8", ok ? String("OK") : (otaErr.length() ? otaErr : String("errore")));
  if (ok) {
    otaScreen("Fatto!", "Riavvio...");
    delay(800);
    ESP.restart();
  } else {
    gPortal = false;
    needFull = true;
  }
}

bool srvUp = false;

void handleLogo() {
  server.sendHeader("Cache-Control", "public, max-age=86400");
  server.send_P(200, "image/jpeg", (PGM_P)LOGO_WEB_JPG, LOGO_WEB_JPG_LEN);
}

void startServer() {
  if (srvUp) return;
  server.on("/", HTTP_GET, handleRoot);
  server.on("/save", HTTP_POST, handleSave);
  server.on("/casa/test", HTTP_POST, handleCasaTest);
  server.on("/tasto", HTTP_GET, handleKey);
  server.on("/stato", HTTP_GET, handleState);
  server.on("/update", HTTP_POST, handleUpdateDone, handleUpdateUpload);
  server.on("/apply", HTTP_POST, handleApply);
  server.on("/factory", HTTP_POST, handleFactory);
  server.on("/riavvia", HTTP_POST, handleRestart);
  server.on("/foto", HTTP_POST, handlePhotoDone, handlePhotoUpload);
  server.on("/logo.jpg", HTTP_GET, handleLogo);
  server.on("/foto/elenco", HTTP_GET, handlePhotoList);
  server.on("/foto/img", HTTP_GET, handlePhotoImg);
  server.on("/foto/del", HTTP_POST, handlePhotoDel);
  server.on("/bibi/chat", HTTP_GET, handleBibiChat);
  server.on("/bibi/ask", HTTP_POST, handleBibiAsk);
  server.on("/bibi/clear", HTTP_POST, handleBibiClear);
  server.on("/xp/reset", HTTP_POST, handleXpReset);
  server.onNotFound([]() {
    server.sendHeader("Location", "http://192.168.4.1/", true);
    server.send(302, "text/plain", "");
  });
  server.begin();
  srvUp = true;
}

// ------------------------------------------------------ Portale WiFi --------
void runPortal() {
  gPortal = true;   // ferma il task dati mentre il portale e' attivo
  tft.fillScreen(C_BG);
  drawStr("Configurazione", 120, 14, 4, 1, C_ACC, C_BG);
  drawStr("Cerco le reti WiFi...", 120, 70, 2, 1, C_DIM, C_BG);

  WiFi.mode(WIFI_AP_STA);
  int n = WiFi.scanNetworks();
  netOpts = "";
  for (int i = 0; i < n; i++) {
    String s = WiFi.SSID(i);
    if (!s.length() || netOpts.indexOf("'" + htmlEsc(s) + "'") >= 0) continue;
    netOpts += "<option value='" + htmlEsc(s) + "'>" + htmlEsc(s) + "</option>";
  }
  WiFi.softAP(AP_NAME);
  delay(300);
  dns.start(53, "*", WiFi.softAPIP());
  startServer();

  tft.fillScreen(C_BG);
  drawStr("Configurazione", 120, 14, 4, 1, C_ACC, C_BG);
  drawStr("1. Collegati al WiFi", 120, 64, 2, 1, C_TEXT, C_BG);
  drawStr(AP_NAME, 120, 86, 4, 1, C_ACC2, C_BG);
  drawStr("2. Apri il browser su", 120, 134, 2, 1, C_TEXT, C_BG);
  drawStr("192.168.4.1", 120, 156, 4, 1, C_ACC2, C_BG);
  drawStr("Imposta rete, citta e ora", 120, 204, 2, 1, C_DIM, C_BG);

  for (;;) {
    dns.processNextRequest();
    server.handleClient();
    delay(5);
  }
}

// ----------------------------------------------------- Gestione schermate ---
void drawFull() {
  gCryptoShow = (inFunc && menuIdx == M_CRIPTO) ? crCoin() : -1;   // dice al task dati cosa serve
  if (!inFunc) {
    menuFull();
  } else if (menuIdx == 0) {
    if (funcIdx == 0) meteoFull();
    else if (funcIdx == 1) previsioniFull();
    else if (funcIdx == 2) graficoFull();
    else rainFull();
  } else if (menuIdx == 1) {
    if (funcIdx == 0) airFull();
    else healthFull();
  } else if (menuIdx == M_LUNA) {
    moonFull();
  } else if (menuIdx == M_ISS) {
    issFull();
  } else if (menuIdx == M_SPAZIO) {
    spazioFull();
  } else if (menuIdx == M_QUAKE) {
    quakeFull();
  } else if (menuIdx == M_CASA) {
    casaFull();
  } else if (menuIdx == M_AQUA) {
    aquarioFull();
  } else if (menuIdx == M_FLIGHT) {
    flightFull();
  } else if (menuIdx == M_BAI) {
    aiFullScreen();
  } else if (menuIdx == M_CRIPTO) {
    cryptoFull();
  } else if (menuIdx == M_TIMER) {
    timerFull();
  } else if (menuIdx == M_FRAT) {
    fractalFull();
  } else if (menuIdx == M_COUNT) {
    countdownFull();
  } else if (menuIdx == M_CITA) {
    quoteFull();
  } else if (menuIdx == M_NUM) {
    luckyFull();
  } else if (menuIdx == M_POST) {
    noteFull();
  } else if (menuIdx == M_BIBI) {
    bibiFull();
  } else if (menuIdx == M_FOTO) {
    photoFull();
  } else if (menuIdx == M_QUAD) {
    clockFull(funcIdx);
  } else if (menuIdx == M_POMO) {
    if (funcIdx == 1) xpFull();
    else pomoFull();
  } else {
    sysFull();
  }
}

void handleGesture(Gesture g) {
  if (!inFunc) {
    if (g == G_SINGLE) menuIdx = (menuIdx + 1) % NMENU;
    else if (g == G_DOUBLE) menuIdx = (menuIdx + NMENU - 1) % NMENU;
    else if (g == G_LONG) {
      inFunc = true;
      funcIdx = 0;
    }
  } else if (menuIdx == M_LUNA || menuIdx == M_ISS || menuIdx == M_SPAZIO) {   // schermate di sola visione: la pressione lunga torna al menu
    if (g != G_LONG) return;
    inFunc = false;
  } else if (menuIdx == M_CRIPTO) {     // Cripto: avanti/indietro cambiano moneta a prescindere dal tempo
    if (g == G_SINGLE) crStep(1);
    else if (g == G_DOUBLE) crStep(-1);
    else if (g == G_LONG) inFunc = false;
  } else if (menuIdx == M_FRAT || menuIdx == M_COUNT || menuIdx == M_CITA || menuIdx == M_NUM || menuIdx == M_POST) {
    if (g == G_LONG) {
      inFunc = false;                                // pressione lunga: torna al menu
    } else {                                         // 1 tocco = avanti, 2 tocchi = indietro
      const int d = (g == G_SINGLE) ? 1 : -1;
      if (menuIdx == M_FRAT) fractalStep(d);
      else if (menuIdx == M_COUNT) countdownStep(d);
      else if (menuIdx == M_CITA) quoteStep(d);
      else if (menuIdx == M_NUM) luckyStep(d);
      else noteStep(d);
    }
  } else if (menuIdx == M_CASA) {       // Casa: 1 tocco = luce successiva, 2 tocchi = accende/spegne la luce scelta, pressione lunga = menu
    if (g == G_LONG) { inFunc = false; gHaOpen = false; }
    else { casaGesture(g); return; }
  } else if (menuIdx == M_AQUA) {       // Acquario: 1 tocco = cibo per i pesci, 2 tocchi = automatico/giorno/notte, pressione lunga = menu
    if (g == G_LONG) inFunc = false;
    else if (g == G_SINGLE) aquarioFeed();
    else aquarioMode();
  } else if (menuIdx == M_QUAKE) {      // Terremoti: avanti/indietro scorrono gli eventi, un tocco chiude l'avviso, pressione lunga = menu
    if (g == G_LONG) { inFunc = false; gEqOpen = false; }
    else if (quakeAlertActive()) quakeDismiss();
    else quakeStep(g == G_SINGLE ? 1 : -1);
  } else if (menuIdx == M_FLIGHT) {     // Radar voli: avanti/indietro scelgono l'aereo, pressione lunga = menu
    if (g == G_SINGLE) flightStep(1);
    else if (g == G_DOUBLE) flightStep(-1);
    else if (g == G_LONG) { inFunc = false; gFlOpen = false; }
  } else if (menuIdx == M_BAI) {        // Bibi AI: avanti = commento di Bibi, indietro = risposte precedenti, lunga = menu
    if (g == G_LONG) inFunc = false;
    else aiGesture(g);
  } else if (menuIdx == M_BIBI) {       // Bibigotchi: avanti/indietro scorrono gli stati di Bibi
    if (g == G_SINGLE) bibiStep(1);
    else if (g == G_DOUBLE) bibiStep(-1);
    else if (g == G_LONG) inFunc = false;
  } else if (menuIdx == M_FOTO) {       // Foto: avanti/indietro cambiano foto a prescindere dal tempo
    if (g == G_SINGLE) phStep(1);
    else if (g == G_DOUBLE) phStep(-1);
    else if (g == G_LONG) inFunc = false;
  } else if (menuIdx == M_TIMER) {      // Timer: avanti = avvia/pausa/riprendi, 2 tocchi = valore iniziale, pressione lunga = menu
    if (g == G_SINGLE) tmToggle();
    else if (g == G_DOUBLE) tmReset();
    else if (g == G_LONG) inFunc = false;
  } else if (menuIdx == M_POMO && funcIdx == 1) {   // Livelli e XP: ogni gesto chiude la festa; poi si torna al timer o al menu
    const bool cel = xpCelebrating();
    xpEndCelebration();
    if (g == G_LONG) inFunc = false;
    else if (!cel) funcIdx = 0;
  } else if (menuIdx == M_POMO) {       // Pomodoro: avanti = avvia/pausa/riprendi, indietro = azzera (a timer fermo: Livelli e XP)
    if (g == G_SINGLE) poToggle();
    else if (g == G_DOUBLE) {
      if (poState == 0) funcIdx = 1;
      else poReset();
    } else if (g == G_LONG) {
      if (poState == 0) inFunc = false;   // gia' azzerato: torna al menu
      else poReset();                     // altrimenti azzera
    }
  } else {
    int n = funcCount(menuIdx);
    if (g == G_SINGLE) funcIdx = (funcIdx + 1) % n;
    else if (g == G_DOUBLE) funcIdx = (funcIdx + n - 1) % n;
    else if (g == G_LONG) inFunc = false;
  }
  needFull = true;
}

void updateScreen() {
  if (needFull) {
    needFull = false;
    syncData();
    drawFull();
    return;
  }
  bool changed = syncData();
  if (!inFunc) {
#ifdef TOUCH_DEBUG
    static uint32_t dbgAt = 0;
    if (millis() - dbgAt > 150) {
      dbgAt = millis();
      char b[48];
      snprintf(b, sizeof b, "T:%u base:%.0f on:%u %s", touchRaw, touchBase, thrOn, tState ? "PREMUTO" : "");
      tft.fillRect(0, 224, 240, 16, C_BG);
      drawStr(b, 120, 224, 2, 1, tState ? C_ACC2 : C_DIM, C_BG);
    }
#endif
  } else if (menuIdx == 0 && funcIdx == 0) {
    meteoTick(changed);
  } else if (menuIdx == 0 && funcIdx == 3) {
    rainTick(changed);
  } else if (menuIdx == M_LUNA) {
    moonTick();
  } else if (menuIdx == M_ISS) {
    issTick();
  } else if (menuIdx == M_SPAZIO) {
    spazioTick();
  } else if (menuIdx == M_QUAKE) {
    quakeTick();
  } else if (menuIdx == M_CASA) {
    casaTick();
  } else if (menuIdx == M_AQUA) {
    aquarioTick();
  } else if (menuIdx == M_FLIGHT) {
    flightTick();
  } else if (menuIdx == M_BAI) {
    aiTickScreen();
  } else if (menuIdx == M_CRIPTO) {
    cryptoTick();
  } else if (menuIdx == M_TIMER) {
    timerTick();
  } else if (menuIdx == M_FRAT) {
    fractalTick();
  } else if (menuIdx == M_BIBI) {
    bibiTick();
  } else if (menuIdx == M_FOTO) {
    photoTick();
  } else if (menuIdx == M_QUAD) {
    clockTick(funcIdx, changed);
  } else if (menuIdx == M_POMO) {
    if (funcIdx == 1) xpTick();
    else pomoTick();
  } else if (menuIdx == M_SIS) {
    sysTick();
  } else if (changed) {
    drawFull();
  }
}

// -------------------------------------------------------------- setup -------
void setup() {
  Serial.begin(115200);
  delay(50);
  loadCfg();
  if (cfg.mig < 7) {                       // dalla 1.0.7 Cripto e' la terza schermata: sposta la scelta salvata
    if (cfg.startSel >= 6) cfg.startSel++;
    cfg.mig = 7;
    saveCfg();
  }
  if (cfg.mig < 8) {                       // dalla 1.0.8 ci sono Foto (dopo Cripto) e Pomodoro (prima di Sistema)
    if (cfg.startSel >= 7 && cfg.startSel <= 10) cfg.startSel++;      // Quadranti
    else if (cfg.startSel == 11) cfg.startSel = 13;                   // Sistema
    cfg.mig = 8;
    saveCfg();
  }
  if (cfg.mig < 9) {                       // dalla 1.0.9 c'e' Bibigotchi (dopo Cripto): le funzioni successive scalano di uno
    if (cfg.startSel >= 7) cfg.startSel++;
    cfg.mig = 9;
    saveCfg();
  }
  if (cfg.mig < 10) {                      // dalla 2.0.0 ci sono Fasi Lunari e Radar ISS (dopo Aria): da Cripto in poi scalano di due
    if (cfg.startSel >= 6) cfg.startSel += 2;
    cfg.mig = 10;
    saveCfg();
  }
  if (cfg.mig < 11) {                      // dalla 2.0.1: Frattali prima di Pomodoro e quattro schermate prima di Sistema
    if (cfg.startSel == 16) cfg.startSel = 21;         // Sistema
    else if (cfg.startSel == 15) cfg.startSel = 16;    // Pomodoro
    cfg.mig = 11;
    saveCfg();
  }
  if (cfg.mig < 12) {                      // dalla 2.0.3 c'e' il Timer dopo Pomodoro: le funzioni successive scalano di uno
    if (cfg.startSel >= 17) cfg.startSel++;
    cfg.ssMask = (cfg.ssMask & 0xFFFFu) | ((cfg.ssMask >> 16) << 17);   // anche la scelta del salvaschermo
    cfg.mig = 12;
    saveCfg();
  }
  if (cfg.mig < 13) {                      // dalla 2.0.4: Radar Voli, Bibi AI, un quadrante e una funzione Pomodoro in piu'
    auto mp = [](int o) -> int {           // vecchio numero di funzione (1..22) -> nuovo (1..26)
      if (o <= 7) return o;
      if (o == 8) return 9;
      if (o == 9) return 10;
      if (o == 10) return 12;
      if (o <= 14) return o + 2;
      if (o == 15) return 18;
      if (o == 16) return 19;
      if (o == 17) return 21;
      return o + 4;
    };
    if (cfg.startSel >= 1) cfg.startSel = (uint8_t)mp(cfg.startSel);
    uint32_t nm = 0;
    for (int i = 0; i < 22; i++)
      if ((cfg.ssMask >> i) & 1u) nm |= 1u << (mp(i + 1) - 1);
    cfg.ssMask = nm ? nm : 1u;
    cfg.mig = 13;
    saveCfg();
  }
  if (cfg.mig < 14) {                      // dalla 2.0.5 il Meteo ha 4 funzioni: tutte le successive scalano di uno
    if (cfg.startSel >= 4) cfg.startSel++;
    cfg.ssMask = (cfg.ssMask & 0x7u) | ((cfg.ssMask >> 3) << 4);
    cfg.mig = 14;
    saveCfg();
  }
  if (cfg.mig < 15) {                      // dalla 2.0.6 ci sono Spazio (dopo Radar ISS) e Terremoti (dopo Radar Voli)
    auto mp = [](int o) -> int { return o <= 8 ? o : (o == 9 ? 10 : o + 2); };   // vecchio numero di funzione -> nuovo
    if (cfg.startSel >= 1) cfg.startSel = (uint8_t)mp(cfg.startSel);
    uint32_t nm = 0;
    for (int i = 0; i < 30; i++)
      if ((cfg.ssMask >> i) & 1u) nm |= 1u << (mp(i + 1) - 1);
    cfg.ssMask = nm ? nm : 1u;
    cfg.mig = 15;
    saveCfg();
  }
  if (cfg.mig < 16) {                      // dalla 2.0.7 c'e' l'Acquario prima di Sistema: Sistema scala di uno
    if (cfg.startSel == 29) cfg.startSel = 30;
    if ((cfg.ssMask >> 28) & 1u) cfg.ssMask = (cfg.ssMask & ~(1u << 28)) | (1u << 29);
    cfg.mig = 16;
    saveCfg();
  }
  if (cfg.mig < 17) {                      // dalla 2.0.8 ci sono Casa (dopo Bibi AI) e Glass (dopo Matrix): le funzioni successive scalano
    auto mp = [](int o) -> int { return o <= 14 ? o : (o <= 19 ? o + 1 : o + 2); };   // vecchio numero di funzione -> nuovo
    if (cfg.startSel >= 1) cfg.startSel = (uint8_t)mp(cfg.startSel);
    uint32_t nm = 0;
    for (int i = 0; i < 30; i++)
      if ((cfg.ssMask >> i) & 1u) nm |= 1u << (mp(i + 1) - 1);
    cfg.ssMask = nm ? nm : 1u;
    cfg.mig = 17;
    saveCfg();
  }
  applyTheme(cfg.theme);

  Serial.printf("\n=== Small TV Evolution Pro v%s ===\n", FW_VERSION);
  pinMode(PIN_PANEL_PWR, OUTPUT);
  digitalWrite(PIN_PANEL_PWR, LOW);
  ledcSetup(0, 5000, 8);
  ledcAttachPin(PIN_BL, 0);
  setBacklight(0);
  delay(300);                       // il pannello ha bisogno di tempo dopo l'accensione

  tft.init();
  tft.setRotation(cfg.rot ? 2 : 0);
  tft.invertDisplay(cfg.inv);
  tft.fillScreen(C_BG);
  applyBrightness(true);
  Serial.println("Display ok");

  mtx = xSemaphoreCreateMutex();
  fsOk = LittleFS.begin(true);          // memoria interna per le foto (si formatta al primo avvio)
  phScan();
  poReset();
  tmReset();
  xpLoad();

  if (cfg.ssid.length() == 0) runPortal();   // primo avvio: portale di configurazione

  inSplash = true;
  splashStart = millis();
  splashStatic();

  WiFi.mode(WIFI_STA);
  WiFi.setHostname("nmtv");
  WiFi.setAutoReconnect(true);
  WiFi.begin(cfg.ssid.c_str(), cfg.pass.c_str());
  configTzTime(TZ_ROME, "pool.ntp.org", "time.google.com", "time.cloudflare.com");

  calibrateTouch();
  startServer();
  xTaskCreatePinnedToCore(dataTask, "dati", 20480, nullptr, 1, nullptr, 0);

  menuIdx = 0;
  inFunc = false;
  needFull = true;
  warmUntil = millis() + 6000;
}

// ------------------------------------------------------------ SALVASCHERMO -----
// Dopo ssMin minuti senza tocchi mostra a giro le funzioni scelte; un tocco lo ferma e ripristina la schermata di prima.
static bool ssActive = false, ssSavedIn = false, ssSwallow = false;
static int ssSavedM = 0, ssSavedF = 0, ssPos = -1;
static uint32_t ssNextAt = 0, ssSwallowUntil = 0, ssLastAct = 0, ssSeenAct = 0;

static int ssCount() {
  int n = 0;
  for (int i = 0; i < selTotal() && i < 32; i++)
    if ((cfg.ssMask >> i) & 1u) n++;
  return n;
}

static void ssAdvance() {                          // passa alla funzione scelta successiva
  const int tot = selTotal();
  for (int k = 1; k <= tot; k++) {
    const int i = (ssPos + k + tot) % tot;
    if (i < 32 && ((cfg.ssMask >> i) & 1u)) {
      int m, f;
      if (!selToMF(i + 1, m, f)) continue;
      ssPos = i;
      menuIdx = m;
      funcIdx = f;
      inFunc = true;
      needFull = true;
      break;
    }
  }
  ssNextAt = millis() + (uint32_t)cfg.ssSec * 1000UL;
}

static void ssStop() {
  ssActive = false;
  menuIdx = ssSavedM;
  funcIdx = ssSavedF;
  inFunc = ssSavedIn;
  needFull = true;
  ssLastAct = millis();
}

static void ssTick() {
  if (lastTouchAct != ssSeenAct) {                 // un tocco: e' attivita'
    ssSeenAct = lastTouchAct;
    ssLastAct = millis();
    if (ssActive) {
      ssStop();
      ssSwallow = true;                            // il gesto che ne segue serve solo a uscire
      ssSwallowUntil = millis() + 2500;
    }
  }
  static bool nightPrev = false;
  if (cfg.nightNoSs && nightActive()) {            // di notte: niente salvaschermo, resta il Meteo principale
    ssActive = false;
    const bool atMeteo = inFunc && menuIdx == M_METEO && funcIdx == 0;
    if (!gPortal && !otaBegun && !atMeteo && (!nightPrev || millis() - ssLastAct >= (uint32_t)cfg.ssMin * 60000UL)) {
      menuIdx = M_METEO;
      funcIdx = 0;
      inFunc = true;
      needFull = true;
      ssLastAct = millis();
    }
    nightPrev = true;
    return;
  }
  nightPrev = false;
  if (!cfg.ssOn) {
    if (ssActive) ssStop();
    return;
  }
  if (!ssActive) {
    if (!gPortal && !otaBegun && millis() - ssLastAct >= (uint32_t)cfg.ssMin * 60000UL) {
      ssActive = true;
      ssSavedIn = inFunc;
      ssSavedM = menuIdx;
      ssSavedF = funcIdx;
      ssPos = -1;
      ssAdvance();
    }
  } else if (ssCount() > 1 && (int32_t)(millis() - ssNextAt) >= 0) {
    ssAdvance();
  }
}

void loop() {
  static bool mdnsOk = false;
  if (!mdnsOk && WiFi.status() == WL_CONNECTED) {
    if (MDNS.begin("nmtv")) MDNS.addService("http", "tcp", 80);
    mdnsOk = true;
  }
  server.handleClient();

  static uint32_t brAt = 0;
  if (millis() - brAt > 1000) {   // luminosita' giorno/notte
    brAt = millis();
    applyBrightness(false);
  }
  if (wifiReconnectAt && (int32_t)(millis() - wifiReconnectAt) >= 0) {
    wifiReconnectAt = 0;
    WiFi.disconnect();
    WiFi.begin(cfg.ssid.c_str(), cfg.pass.c_str());
  }
  if (factoryPending && (int32_t)(millis() - factoryAt) >= 0) doFactory();

  if (inSplash) {                 // titolo e indirizzo IP: non toccare il pulsante
    touchPressed();               // intanto il sensore si assesta
    splashTick();
    delay(10);
    return;
  }

  gIssOpen = inFunc && menuIdx == M_ISS;   // il task dati aggiorna l'ISS solo se la schermata e' aperta
  gFlOpen = inFunc && menuIdx == M_FLIGHT; // idem per i voli
  gSpOpen = inFunc && menuIdx == M_SPAZIO; // e per lo spazio
  gEqOpen = inFunc && menuIdx == M_QUAKE;  // e per i terremoti
  gHaOpen = inFunc && menuIdx == M_CASA;   // e per Home Assistant
  if (!(inFunc && menuIdx == M_POMO && funcIdx == 0)) poUpdate();   // il Pomodoro avanza anche se guardi altro
  ssTick();
  Gesture g = readGesture();
  if (ssSwallow && g != G_NONE && g != G_VLONG) {   // gesto dell'uscita dal salvaschermo: non va eseguito
    ssSwallow = false;
    g = G_NONE;
  }
  if (ssSwallow && (int32_t)(millis() - ssSwallowUntil) >= 0) ssSwallow = false;
  if (g == G_VLONG) {
    runPortal();                // non ritorna
  } else if (g != G_NONE) {
    Serial.printf("Gesto: %d\n", (int)g);
    handleGesture(g);
  }
  updateScreen();
  delay(10);
}
