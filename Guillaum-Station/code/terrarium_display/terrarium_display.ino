#include <Wire.h>
#include <ESP8266WiFi.h>
#include <ESP8266WiFiMulti.h>
#include <sntp.h>                        // fuer sntp_stop()
#include <ArduinoOTA.h>
#include <ESP8266HTTPClient.h>
#include <WiFiClientSecure.h>
#include <time.h>
#include <ArduinoJson.h>
#include <GxEPD2_BW.h>
#include <Fonts/FreeSans9pt7b.h>
#include <Fonts/FreeSans12pt7b.h>
#include <Fonts/FreeSansBold12pt7b.h>
#include <Fonts/FreeSansBold24pt7b.h>
#include "Adafruit_SHT4x.h"
#include "Adafruit_SGP41.h"
#include <VOCGasIndexAlgorithm.h>
#include <NOxGasIndexAlgorithm.h>

// ===== WLAN-Liste: es wird das staerkste Netz genommen, das gerade vorhanden ist =====
// Beliebig viele Eintraege moeglich, einfach Zeilen kopieren oder loeschen.
struct WlanEintrag { const char* ssid; const char* pass; };
#include "secrets.h"   // WLAN_LISTE und OTA_PASS, Vorlage: secrets.example.h
const int WLAN_ANZAHL = sizeof(WLAN_LISTE) / sizeof(WLAN_LISTE[0]);
const unsigned long WLAN_VERSUCH_TIMEOUT_MS = 5000;   // pro Verbindungsversuch
const unsigned long WLAN_NEUSUCHE_MS        = 30000;  // wenn getrennt: alle 30 s neu suchen

// ===== Ort und Zeit =====
const float LATITUDE  = 47.2692;          // Breitengrad deines Ortes
const float LONGITUDE = 11.4041;          // Laengengrad deines Ortes
const char* STADT     = "INNSBRUCK";      // Anzeige oben
const char* ZEITZONE  = "CET-1CEST,M3.5.0,M10.5.0/3";  // Mitteleuropa mit Sommerzeit

// Over-the-Air-Updates
const char* OTA_NAME  = "terrarium";          // erscheint als Netzwerk-Port in der Arduino-IDE

// e-Paper
#define EPD_CS   D8
#define EPD_DC   D3
#define EPD_RST  D4
#define EPD_BUSY D2

// I2C fuer SHT41 + SGP41
#define I2C_SDA  D6
#define I2C_SCL  D1

// Nebel: Der Vernebler wird ueber seinen Taster gesteuert (1x druecken = an, 2x druecken = aus)
#define NEBEL_PIN 3                          // RX (GPIO3) direkt am Taster-Kontakt (IC-Seite); beim USB-Flashen Leitung abziehen
const int NEBEL_AN_DRUECKE  = 1;             // Tastendruecke zum Einschalten
const int NEBEL_AUS_DRUECKE = 2;             // Tastendruecke zum Ausschalten
const unsigned long TASTE_DRUCK_MS = 150;    // Dauer eines Tastendrucks
const unsigned long TASTE_PAUSE_MS = 250;    // Pause zwischen zwei Tastendruecken

// ===== Nebel-Betriebsart: GENAU EINE Zeile aktiv lassen, die andere mit // auskommentieren =====
//#define NEBEL_MODUS_TEST       // TEST:    alle 2 Minuten fuer 30 Sekunden, rund um die Uhr
#define NEBEL_MODUS_BETRIEB       // BETRIEB: alle 2 Stunden fuer 1 Minute, nur zwischen NEBEL_START_STUNDE und NEBEL_ENDE_STUNDE

#if defined(NEBEL_MODUS_TEST) && defined(NEBEL_MODUS_BETRIEB)
  #error "Bitte nur EINE Betriebsart aktivieren (NEBEL_MODUS_TEST oder NEBEL_MODUS_BETRIEB)."
#elif defined(NEBEL_MODUS_TEST)
  const int  NEBEL_INTERVALL_MIN = 2;            // alle 2 Minuten
  const unsigned long NEBEL_DAUER_MS = 30000;    // 30 Sekunden
  const bool NEBEL_NUR_TAGS = false;             // rund um die Uhr
  const int  NEBEL_TOLERANZ_MIN = 1;             // Start nur in der ersten Minute des Intervalls
#elif defined(NEBEL_MODUS_BETRIEB)
  const int  NEBEL_INTERVALL_MIN = 120;          // alle 2 Stunden
  const unsigned long NEBEL_DAUER_MS = 60000;    // 1 Minute
  const bool NEBEL_NUR_TAGS = true;              // nur zwischen Start- und Endstunde
  const int  NEBEL_TOLERANZ_MIN = 5;             // Start bis 5 Minuten nach der vollen Zeit (z.B. nach einem Neustart)
#else
  #error "Bitte eine Betriebsart aktivieren: NEBEL_MODUS_TEST oder NEBEL_MODUS_BETRIEB."
#endif
const int NEBEL_START_STUNDE = 9;            // nur Betrieb: erster Nebel um 09:00
const int NEBEL_ENDE_STUNDE  = 21;           // nur Betrieb: ab 21:00 kein Nebel mehr (letzter Nebel um 19:00)

// Licht (LED ueber Transistor/MOSFET)
#define LICHT_PIN D0                         // GPIO16, ist beim Booten kurz HIGH
const bool LICHT_AKTIV_LOW = false;          // false: Transistor/MOSFET schaltet bei HIGH
const int  LICHT_AN_STUNDE  = 9;             // an ab 09:00
const int  LICHT_AUS_STUNDE = 21;            // aus ab 21:00
const bool LICHT_BEI_ZEITFEHLER = false;     // Zustand, solange keine gueltige Uhrzeit da ist

// Temperatur-Korrektur (Eigenerwaermung durch das Gehaeuse), nach der Kalibrierung eintragen
const float TEMP_OFFSET = 0.0;   // gemessen minus Referenz in Grad C (z.B. 1.2 -> Anzeige wird um 1.2 Grad kaelter)
const bool  LOG_CSV     = true;  // true: Rohdaten als CSV ueber Serial (fuer die Kalibrierung), false: normale Ausgabe

const unsigned long MESS_INTERVALL_MS    = 1000;
const unsigned long DISPLAY_INTERVALL_MS = 60000;
const unsigned long VOLLBILD_INTERVALL_MS = 3600000UL;  // alle 60 Minuten alles neu zeichnen (gegen Geisterbilder), 0 = nie
const unsigned long WETTER_INTERVALL_MS  = 600000;  // alle 10 Minuten

GxEPD2_BW<GxEPD2_420_GDEY042T81, GxEPD2_420_GDEY042T81::HEIGHT / 4>
  display(GxEPD2_420_GDEY042T81(EPD_CS, EPD_DC, EPD_RST, EPD_BUSY));

Adafruit_SHT4x sht4 = Adafruit_SHT4x();
Adafruit_SGP41 sgp41;
VOCGasIndexAlgorithm vocAlgo;
NOxGasIndexAlgorithm noxAlgo;
ESP8266WiFiMulti wifiMulti;

float temp = 0, feuchte = 0;          // korrigierte Werte (Anzeige + SGP41-Kompensation)
float tempRoh = 0, feuchteRoh = 0;    // Rohwerte des SHT41
int32_t vocIndex = 0, noxIndex = 0;
int konditionierung = 10;

float aussenTemp = 0;
int aussenFeuchte = 0;
int wetterId = 0;      // intern: Wetter-ID (800 = klar, 5xx = Regen, ...)
bool wetterOk = false;

unsigned long letzteMessung = 0, letztesDisplay = 0, letztesWetter = 0;
bool ersteAnzeige = true;

// Anzeige: aktuelle Texte und was zuletzt pro Bereich gezeichnet wurde
struct AnzeigeText {
  char zeit[8], datum[40], t[12], f[12], a[12], n[40], l[32], ae[40];
  int level;
};
AnzeigeText az;
char sigKopf[64] = "", sigInnen[32] = "", sigLuft[96] = "", sigAussen[96] = "";
bool displayLeer = true;               // noch nichts gezeichnet -> erstes Mal komplett
unsigned long letztesVollbild = 0;

bool otaLaeuft = false;        // OTA wurde gestartet
bool zeitGestartet = false;    // NTP wurde gestartet
bool zeitFest = false;         // Zeit wurde einmal gesetzt, NTP ist danach gestoppt

enum NebelPhase { N_AUS, N_AN, N_STOPP };   // aus / laeuft / Ausschalt-Tastendruecke laufen noch
NebelPhase nebelPhase = N_AUS;
unsigned long nebelStart = 0;

// Taster-Emulation fuer den Vernebler
int tasteOffen = 0;                 // noch auszufuehrende Tastendruecke
bool tasteGedrueckt = false;
unsigned long tasteZeit = 0;
long letzterNebelSlot = -1;   // verhindert doppelten Nebel im selben Zeitfenster
bool lichtAn = false;

const char* MONATE[] = {"JAN","FEB","MAR","APR","MAI","JUN","JUL","AUG","SEP","OKT","NOV","DEZ"};
const char* LUFT_NAMEN[] = {"SEHR GUT", "GUT", "MAESSIG", "SCHLECHT", "SEHR SCHLECHT"};

// ===== Luftqualitaet: Stufe 0 (sehr gut) bis 4 (sehr schlecht), -1 = Sensor misst noch =====
int luftLevel() {
  if (vocIndex == 0) return -1;
  int lv = vocIndex <= 80 ? 0 : vocIndex <= 120 ? 1 : vocIndex <= 200 ? 2 : vocIndex <= 300 ? 3 : 4;
  int ln = noxIndex <= 2 ? 0 : noxIndex <= 20 ? 1 : noxIndex <= 100 ? 2 : noxIndex <= 250 ? 3 : 4;
  return max(lv, ln);
}

// Open-Meteo liefert WMO-Wettercodes, hier auf interne IDs umgesetzt
int wmoZuId(int code) {
  if (code == 0)                   return 800;  // klar
  if (code == 1 || code == 2)      return 801;  // heiter
  if (code == 3)                   return 804;  // bewoelkt
  if (code == 45 || code == 48)    return 741;  // Nebel
  if (code >= 51 && code <= 57)    return 300;  // Nieselregen
  if (code == 66 || code == 67)    return 511;  // Eisregen
  if (code >= 61 && code <= 65)    return 500;  // Regen
  if (code >= 80 && code <= 82)    return 500;  // Regenschauer
  if (code >= 71 && code <= 77)    return 600;  // Schnee
  if (code == 85 || code == 86)    return 600;  // Schneeschauer
  if (code >= 95)                  return 200;  // Gewitter
  return 804;
}

const char* wetterText(int id) {
  if (id >= 200 && id < 300) return "Gewitter";
  if (id >= 300 && id < 400) return "Nieselregen";
  if (id == 511)             return "Eisregen";
  if (id >= 500 && id < 600) return "Regen";
  if (id >= 600 && id < 700) return "Schnee";
  if (id >= 700 && id < 800) return "Nebel";
  if (id == 800)             return "Klar";
  if (id == 801 || id == 802) return "Heiter";
  if (id >= 803)             return "Bewoelkt";
  return "";
}

// ===== Zeichenhilfen =====
void zeichneWolke(int x, int y, uint16_t farbe, int g) {
  display.fillCircle(x + 14, y + 20, 10 + g, farbe);
  display.fillCircle(x + 28, y + 14, 13 + g, farbe);
  display.fillCircle(x + 42, y + 22, 9 + g, farbe);
  display.fillRect(x + 14, y + 20 - g, 28, 10 + 2 * g, farbe);
}

void zeichneSonne(int cx, int cy, int r) {
  display.fillCircle(cx, cy, r, GxEPD_BLACK);
  for (int i = 0; i < 8; i++) {
    float a = i * PI / 4;
    int x1 = cx + cos(a) * (r + 4), y1 = cy + sin(a) * (r + 4);
    int x2 = cx + cos(a) * (r + 10), y2 = cy + sin(a) * (r + 10);
    display.drawLine(x1, y1, x2, y2, GxEPD_BLACK);
    display.drawLine(x1 + 1, y1, x2 + 1, y2, GxEPD_BLACK);
  }
}

void zeichneWetterIcon(int x, int y, int id) {
  if (id >= 200 && id < 300) {                       // Gewitter
    zeichneWolke(x, y + 2, GxEPD_BLACK, 0);
    display.fillTriangle(x + 30, y + 34, x + 20, y + 46, x + 29, y + 46, GxEPD_BLACK);
    display.fillTriangle(x + 27, y + 44, x + 35, y + 44, x + 24, y + 56, GxEPD_BLACK);
  } else if (id >= 300 && id < 600) {                // Regen
    zeichneWolke(x, y + 2, GxEPD_BLACK, 0);
    for (int i = 0; i < 3; i++) {
      int lx = x + 14 + i * 12;
      display.drawLine(lx, y + 38, lx - 4, y + 48, GxEPD_BLACK);
      display.drawLine(lx + 1, y + 38, lx - 3, y + 48, GxEPD_BLACK);
    }
  } else if (id >= 600 && id < 700) {                // Schnee
    zeichneWolke(x, y + 2, GxEPD_BLACK, 0);
    for (int i = 0; i < 3; i++)
      display.fillCircle(x + 14 + i * 12, y + 40 + (i % 2) * 7, 2, GxEPD_BLACK);
  } else if (id >= 700 && id < 800) {                // Nebel
    for (int i = 0; i < 4; i++)
      display.fillRect(x + 6 + (i % 2) * 6, y + 10 + i * 10, 40, 3, GxEPD_BLACK);
  } else if (id == 800) {                            // Klar
    zeichneSonne(x + 28, y + 28, 11);
  } else if (id == 801 || id == 802) {               // Heiter
    zeichneSonne(x + 18, y + 16, 8);
    zeichneWolke(x + 4, y + 22, GxEPD_WHITE, 3);
    zeichneWolke(x + 4, y + 22, GxEPD_BLACK, 0);
  } else {                                           // Bewoelkt
    zeichneWolke(x + 2, y + 14, GxEPD_BLACK, 0);
  }
}

void zeichneGrad(int x, int y) {
  display.drawCircle(x, y, 3, GxEPD_BLACK);
  display.drawCircle(x, y, 2, GxEPD_BLACK);
}

void textZentriert(const char* s, int y) {
  int16_t x1, y1;
  uint16_t w, h;
  display.getTextBounds(s, 0, y, &x1, &y1, &w, &h);
  display.setCursor((400 - w) / 2 - x1, y);
  display.print(s);
}

// ===== Display: nur geaenderte Bereiche aktualisieren =====
// Bereiche (volle Breite, damit die 8-Pixel-Ausrichtung des Displays immer passt).
// Die Trennlinien bei y=110 und y=236 liegen bewusst ausserhalb der Bereiche.
const int16_t REGION_KOPF_Y   = 0,   REGION_KOPF_H   = 109;   // Datum + Uhrzeit
const int16_t REGION_INNEN_Y  = 112, REGION_INNEN_H  = 36;    // Innen-Temperatur + Feuchte
const int16_t REGION_LUFT_Y   = 150, REGION_LUFT_H   = 84;    // Luftqualitaet + Balken
const int16_t REGION_AUSSEN_Y = 238, REGION_AUSSEN_H = 62;    // Wetter draussen

// Texte fuer die Anzeige aus den aktuellen Werten berechnen
void anzeigeTexteBerechnen() {
  time_t jetzt = time(nullptr);
  if (jetzt > 1700000000) {
    struct tm* t = localtime(&jetzt);
    snprintf(az.zeit, sizeof(az.zeit), "%02d:%02d", t->tm_hour, t->tm_min);
    snprintf(az.datum, sizeof(az.datum), "%s, %d. %s", STADT, t->tm_mday, MONATE[t->tm_mon]);
  } else {
    snprintf(az.zeit, sizeof(az.zeit), "--:--");
    snprintf(az.datum, sizeof(az.datum), "%s", STADT);
  }
  snprintf(az.t, sizeof(az.t), "%.1f", temp);
  snprintf(az.f, sizeof(az.f), "%.0f", feuchte);
  snprintf(az.a, sizeof(az.a), "%.0f", aussenTemp);
  snprintf(az.n, sizeof(az.n), "VOC %ld | NOx %ld", (long)vocIndex, (long)noxIndex);
  snprintf(az.ae, sizeof(az.ae), "%s | %d %%", wetterText(wetterId), aussenFeuchte);
  az.level = luftLevel();
  snprintf(az.l, sizeof(az.l), "LUFT: %s", az.level < 0 ? "MISST..." : LUFT_NAMEN[az.level]);
}

// Datum + Uhrzeit
void zeichneKopf() {
  display.setFont(&FreeSans12pt7b);
  textZentriert(az.datum, 26);

  display.setFont(&FreeSansBold24pt7b);
  display.setTextSize(2);
  textZentriert(az.zeit, 98);
  display.setTextSize(1);
}

// Innen-Temperatur + Feuchte
void zeichneInnen() {
  display.setFont(&FreeSansBold12pt7b);
  display.setCursor(20, 136);
  display.print("Innen: ");
  display.print(az.t);
  int cx = display.getCursorX() + 6;
  zeichneGrad(cx, 122);
  display.setCursor(cx + 6, 136);
  display.print("C  |  ");
  display.print(az.f);
  display.print(" %");
}

// Luftqualitaet: Text + Zahlen + Balken mit 5 Stufen
void zeichneLuft() {
  display.setFont(&FreeSansBold12pt7b);
  display.setCursor(20, 170);
  display.print(az.l);

  display.setFont(&FreeSans9pt7b);
  int16_t x1, y1;
  uint16_t w, h;
  display.getTextBounds(az.n, 0, 170, &x1, &y1, &w, &h);
  display.setCursor(380 - w - x1, 170);
  display.print(az.n);

  for (int i = 0; i < 5; i++) {
    int bx = 20 + i * 73;
    if (i == az.level) display.fillRect(bx, 180, 66, 18, GxEPD_BLACK);
    else               display.drawRect(bx, 180, 66, 18, GxEPD_BLACK);
  }
  if (az.level >= 0) {
    int px = 20 + az.level * 73 + 33;
    display.fillTriangle(px, 201, px - 6, 211, px + 6, 211, GxEPD_BLACK);
  }
  display.setFont(&FreeSans9pt7b);
  display.setCursor(20, 226);
  display.print("sehr gut");
  display.getTextBounds("schlecht", 0, 226, &x1, &y1, &w, &h);
  display.setCursor(380 - w - x1, 226);
  display.print("schlecht");
}

// Wetter draussen
void zeichneAussen() {
  if (wetterOk) zeichneWetterIcon(20, 240, wetterId);
  display.setFont(&FreeSansBold12pt7b);
  display.setCursor(92, 262);
  if (wetterOk) {
    display.print("Draussen: ");
    display.print(az.a);
    int ax = display.getCursorX() + 6;
    zeichneGrad(ax, 248);
    display.setCursor(ax + 6, 262);
    display.print("C");
    display.setFont(&FreeSans12pt7b);
    display.setCursor(92, 286);
    display.print(az.ae);
  } else {
    display.print("Draussen: --");
    display.setFont(&FreeSans12pt7b);
    display.setCursor(92, 286);
    display.print("keine Wetterdaten");
  }
}

// Die beiden Trennlinien
void zeichneLinien() {
  display.drawFastHLine(20, 110, 360, GxEPD_BLACK);
  display.drawFastHLine(20, 236, 360, GxEPD_BLACK);
}

// Alles komplett neu zeichnen (Voll-Refresh, das Display blinkt dabei kurz)
void zeichneVollbild() {
  display.setRotation(2);   // 180 Grad gedreht
  display.setFullWindow();
  display.firstPage();
  do {
    display.fillScreen(GxEPD_WHITE);
    display.setTextColor(GxEPD_BLACK);
    zeichneKopf();
    zeichneLinien();
    zeichneInnen();
    zeichneLuft();
    zeichneAussen();
  } while (display.nextPage());
}

// Nur einen Bereich neu zeichnen (Teil-Aktualisierung, kein Blinken des restlichen Bildes)
void teilbereich(int16_t y, int16_t h, void (*zeichne)()) {
  display.setRotation(2);
  display.setPartialWindow(0, y, 400, h);
  display.firstPage();
  do {
    display.fillScreen(GxEPD_WHITE);
    display.setTextColor(GxEPD_BLACK);
    zeichne();
  } while (display.nextPage());
}

// Zeichnet nur die Bereiche neu, deren Inhalt sich seit dem letzten Mal geaendert hat.
// Nach dem Start und danach alle VOLLBILD_INTERVALL_MS einmal komplett (gegen Geisterbilder).
void aktualisiereAnzeige(unsigned long jetzt) {
  anzeigeTexteBerechnen();

  char kopf[64], innen[32], luft[96], aussen[96];
  snprintf(kopf,   sizeof(kopf),   "%s|%s", az.datum, az.zeit);
  snprintf(innen,  sizeof(innen),  "%s|%s", az.t, az.f);
  snprintf(luft,   sizeof(luft),   "%s|%s|%d", az.l, az.n, az.level);
  snprintf(aussen, sizeof(aussen), "%d|%d|%s|%s", wetterOk ? 1 : 0, wetterId, az.a, az.ae);

  bool vollbild = displayLeer ||
                  (VOLLBILD_INTERVALL_MS > 0 && jetzt - letztesVollbild >= VOLLBILD_INTERVALL_MS);

  if (vollbild) {
    zeichneVollbild();
    displayLeer = false;
    letztesVollbild = jetzt;
  } else {
    bool geaendert = false;
    if (strcmp(kopf,   sigKopf)   != 0) { teilbereich(REGION_KOPF_Y,   REGION_KOPF_H,   zeichneKopf);   geaendert = true; }
    if (strcmp(innen,  sigInnen)  != 0) { teilbereich(REGION_INNEN_Y,  REGION_INNEN_H,  zeichneInnen);  geaendert = true; }
    if (strcmp(luft,   sigLuft)   != 0) { teilbereich(REGION_LUFT_Y,   REGION_LUFT_H,   zeichneLuft);   geaendert = true; }
    if (strcmp(aussen, sigAussen) != 0) { teilbereich(REGION_AUSSEN_Y, REGION_AUSSEN_H, zeichneAussen); geaendert = true; }
    if (!geaendert) return;                      // nichts zu tun
  }

  snprintf(sigKopf,   sizeof(sigKopf),   "%s", kopf);
  snprintf(sigInnen,  sizeof(sigInnen),  "%s", innen);
  snprintf(sigLuft,   sizeof(sigLuft),   "%s", luft);
  snprintf(sigAussen, sizeof(sigAussen), "%s", aussen);
  display.powerOff();                            // Panel stromlos, Bild bleibt stehen
}

// ===== Open-Meteo (kein API-Key noetig) =====
bool holeWetter() {
  if (WiFi.status() != WL_CONNECTED) return false;

  WiFiClientSecure client;
  client.setInsecure();                 // keine Zertifikatspruefung (spart RAM)
  client.setBufferSizes(4096, 512);     // bei Verbindungsfehlern diese Zeile entfernen

  char url[220];
  snprintf(url, sizeof(url),
           "https://api.open-meteo.com/v1/forecast?latitude=%.4f&longitude=%.4f"
           "&current=temperature_2m,relative_humidity_2m,weather_code",
           LATITUDE, LONGITUDE);

  HTTPClient http;
  if (!http.begin(client, url)) return false;
  http.useHTTP10(true);                 // keine Chunked-Antwort
  int code = http.GET();
  if (code != 200) {
    Serial.print("Wetter-Abruf fehlgeschlagen, Code: ");
    Serial.println(code);
    http.end();
    return false;
  }

  JsonDocument filter;
  filter["current"]["temperature_2m"] = true;
  filter["current"]["relative_humidity_2m"] = true;
  filter["current"]["weather_code"] = true;

  JsonDocument doc;
  DeserializationError err = deserializeJson(doc, http.getStream(),
                                             DeserializationOption::Filter(filter));
  http.end();
  if (err) {
    Serial.print("JSON-Fehler: ");
    Serial.println(err.c_str());
    return false;
  }

  float t = doc["current"]["temperature_2m"] | -999.0f;
  if (t < -900) return false;
  aussenTemp = t;
  aussenFeuchte = doc["current"]["relative_humidity_2m"] | 0;
  wetterId = wmoZuId(doc["current"]["weather_code"] | 3);
  Serial.print("Wetter: ");
  Serial.print(aussenTemp, 1);
  Serial.print(" C, ID ");
  Serial.println(wetterId);
  return true;
}

// ===== Korrektur + Logging =====
// Die relative Feuchte haengt von der Temperatur ab: Ist der Sensor waermer als die Raumluft,
// zeigt er zu wenig Feuchte. Umrechnung ueber den Saettigungsdampfdruck (Magnus-Formel).
float feuchteKorrigiert(float rhRoh, float tRoh, float tKorr) {
  float esRoh  = 6.112 * exp(17.62 * tRoh  / (243.12 + tRoh));
  float esKorr = 6.112 * exp(17.62 * tKorr / (243.12 + tKorr));
  float rh = rhRoh * esRoh / esKorr;
  return constrain(rh, 0.0f, 100.0f);
}

void csvZeile() {
  char zeit[12] = "--:--:--";
  time_t t = time(nullptr);
  if (t > 1700000000) {
    struct tm* lt = localtime(&t);
    snprintf(zeit, sizeof(zeit), "%02d:%02d:%02d", lt->tm_hour, lt->tm_min, lt->tm_sec);
  }
  Serial.printf("D,%lu,%s,%.2f,%.2f,%.2f,%.2f,%ld,%ld,%d\n",
                millis() / 1000, zeit, tempRoh, feuchteRoh, temp, feuchte,
                (long)vocIndex, (long)noxIndex, nebelPhase == N_AN ? 1 : 0);
}

// ===== Nebel =====
// Taster-Emulation: Der Pin zieht den Taster-Kontakt gegen GND (OUTPUT LOW = gedrueckt, INPUT = losgelassen).
// Nie HIGH ausgeben, der Kontakt hat seine eigene Spannung.
void tasteDruecken(int anzahl) {
  tasteOffen += anzahl;
}

// Nicht blockierend, wird in loop() aufgerufen
void tastePruefen(unsigned long jetzt) {
  if (tasteGedrueckt) {
    if (jetzt - tasteZeit >= TASTE_DRUCK_MS) {
      pinMode(NEBEL_PIN, INPUT);                   // loslassen
      tasteGedrueckt = false;
      tasteZeit = jetzt;
    }
    return;
  }
  if (tasteOffen > 0 && jetzt - tasteZeit >= TASTE_PAUSE_MS) {
    digitalWrite(NEBEL_PIN, LOW);
    pinMode(NEBEL_PIN, OUTPUT);                    // druecken
    tasteGedrueckt = true;
    tasteOffen--;
    tasteZeit = jetzt;
  }
}

// Blockierend, nur fuer den OTA-Start, wenn loop() gleich nicht mehr laeuft
void tasteBlockierend(int anzahl) {
  for (int i = 0; i < anzahl; i++) {
    digitalWrite(NEBEL_PIN, LOW);
    pinMode(NEBEL_PIN, OUTPUT);
    delay(TASTE_DRUCK_MS);
    pinMode(NEBEL_PIN, INPUT);
    delay(TASTE_PAUSE_MS);
  }
}

// Vor einem OTA-Update: laufenden Nebel ausschalten
void nebelNotAus() {
  if (tasteGedrueckt) {
    pinMode(NEBEL_PIN, INPUT);
    tasteGedrueckt = false;
    delay(TASTE_PAUSE_MS);
  }
  int rest = (nebelPhase == N_AN) ? NEBEL_AUS_DRUECKE : tasteOffen;
  tasteOffen = 0;
  nebelPhase = N_AUS;
  if (rest > 0) tasteBlockierend(rest);
}

// Nicht blockierend: schaltet Nebel nach Zeitplan ein und nach Ablauf der Dauer wieder aus
void nebelPruefen(unsigned long jetzt) {
  tastePruefen(jetzt);

  if (nebelPhase == N_AN) {
    if (jetzt - nebelStart >= NEBEL_DAUER_MS) {
      tasteDruecken(NEBEL_AUS_DRUECKE);
      nebelPhase = N_STOPP;
      Serial.println("Nebel: aus");
    }
    return;
  }
  if (nebelPhase == N_STOPP) {
    if (tasteOffen == 0 && !tasteGedrueckt) nebelPhase = N_AUS;   // erst jetzt wieder Display/Wetter erlaubt
    return;
  }

  time_t t = time(nullptr);
  if (t < 1700000000) return;                      // ohne gueltige Uhrzeit kein Nebel
  struct tm* lt = localtime(&t);
  int minTag = lt->tm_hour * 60 + lt->tm_min;      // Minuten seit Mitternacht

  int start = NEBEL_NUR_TAGS ? NEBEL_START_STUNDE * 60 : 0;
  int ende  = NEBEL_NUR_TAGS ? NEBEL_ENDE_STUNDE * 60 : 24 * 60;
  if (minTag < start || minTag >= ende) return;

  int seitSlot = (minTag - start) % NEBEL_INTERVALL_MIN;   // Minuten seit Beginn des aktuellen Zeitfensters
  if (seitSlot >= NEBEL_TOLERANZ_MIN) return;

  long slot = (long)lt->tm_yday * 1440 + (minTag - seitSlot);
  if (slot == letzterNebelSlot) return;            // in diesem Zeitfenster schon genebelt
  letzterNebelSlot = slot;

  nebelStart = jetzt;
  tasteDruecken(NEBEL_AN_DRUECKE);
  nebelPhase = N_AN;
  Serial.println("Nebel: an");
}

// ===== Licht =====
void lichtSchalten(bool an) {
  lichtAn = an;
  digitalWrite(LICHT_PIN, (an != LICHT_AKTIV_LOW) ? HIGH : LOW);
  Serial.println(an ? "Licht: an" : "Licht: aus");
}

// Einmal pro Sekunde pruefen: Licht von LICHT_AN_STUNDE bis LICHT_AUS_STUNDE an
void lichtPruefen(unsigned long jetzt) {
  static unsigned long letztePruefung = 0;
  if (jetzt - letztePruefung < 1000) return;
  letztePruefung = jetzt;

  bool an;
  time_t t = time(nullptr);
  if (t < 1700000000) {
    an = LICHT_BEI_ZEITFEHLER;
  } else {
    struct tm* lt = localtime(&t);
    an = lt->tm_hour >= LICHT_AN_STUNDE && lt->tm_hour < LICHT_AUS_STUNDE;
  }
  if (an != lichtAn) lichtSchalten(an);
}

// ===== OTA =====
void otaStarten() {
  ArduinoOTA.setHostname(OTA_NAME);
  ArduinoOTA.setPassword(OTA_PASS);
  ArduinoOTA.onStart([]() {
    nebelNotAus();                                 // waehrend des Updates laeuft loop() nicht -> Vernebler vorher ausschalten
    Serial.println("OTA-Update startet");
  });
  ArduinoOTA.onEnd([]() { Serial.println("\nOTA fertig"); });
  ArduinoOTA.onError([](ota_error_t error) {
    Serial.printf("OTA-Fehler [%u]\n", error);
  });
  ArduinoOTA.begin();
  Serial.println("OTA bereit");
}

// ===== Zeit: einmal per NTP holen, danach laeuft sie intern weiter =====
void zeitStarten() {
  configTime(ZEITZONE, "pool.ntp.org", "time.nist.gov");
  zeitGestartet = true;
}

// Sobald die Zeit einmal gesetzt ist, NTP stoppen: keine weiteren Abfragen mehr
void zeitPruefen() {
  if (zeitFest || !zeitGestartet) return;
  if (time(nullptr) > 1700000000) {
    zeitFest = true;
    sntp_stop();
    Serial.println("Zeit gesetzt, NTP gestoppt (Zeit laeuft intern weiter)");
  }
}

// ===== WLAN: Verbindung halten, OTA und Zeit starten, sobald ein Netz da ist =====
void wlanPruefen(unsigned long jetzt) {
  static bool ersteSuche = true;
  static unsigned long letzteSuche = 0;

  if (WiFi.status() == WL_CONNECTED) {
    if (!otaLaeuft) { otaStarten(); otaLaeuft = true; }
    if (!zeitGestartet) zeitStarten();
    return;
  }

  // Nicht verbunden: nur suchen, wenn kein Nebel laeuft (die Suche blockiert einige Sekunden)
  if (nebelPhase != N_AUS) return;
  if (!ersteSuche && jetzt - letzteSuche < WLAN_NEUSUCHE_MS) return;
  ersteSuche = false;
  letzteSuche = jetzt;

  Serial.println("WLAN: suche Netz ...");
  if (wifiMulti.run(WLAN_VERSUCH_TIMEOUT_MS) == WL_CONNECTED) {
    Serial.print("WLAN verbunden mit ");
    Serial.println(WiFi.SSID());
  }
}

// Bei Sensorfehler nicht stehenbleiben: WLAN, OTA, Licht und Nebel laufen weiter,
// damit man per OTA nachflashen kann und das Terrarium trotzdem versorgt wird
void fehlerSchleife() {
  while (1) {
    unsigned long jetzt = millis();
    ArduinoOTA.handle();
    wlanPruefen(jetzt);
    zeitPruefen();
    nebelPruefen(jetzt);
    lichtPruefen(jetzt);
    delay(10);
  }
}

void setup() {
  Serial.begin(115200, SERIAL_8N1, SERIAL_TX_ONLY);  // nur Senden, RX-Pin ist damit als Taster-Ausgang frei
  pinMode(NEBEL_PIN, INPUT);                       // Taster losgelassen (hochohmig)
  pinMode(LICHT_PIN, OUTPUT);
  digitalWrite(LICHT_PIN, LICHT_AKTIV_LOW ? HIGH : LOW);   // Licht erst mal aus, lichtPruefen() uebernimmt
  delay(1000);
  Serial.println("\nSHT41 + SGP41 + e-Paper + Wetter");

  display.init(115200, true, 2, false);

  // WLAN (Liste) + Uhrzeit + erstes Wetter
  WiFi.mode(WIFI_STA);
  for (int i = 0; i < WLAN_ANZAHL; i++) wifiMulti.addAP(WLAN_LISTE[i].ssid, WLAN_LISTE[i].pass);
  Serial.print("WLAN suche");
  for (int i = 0; i < 4 && wifiMulti.run(WLAN_VERSUCH_TIMEOUT_MS) != WL_CONNECTED; i++) {
    Serial.print(".");
  }
  if (WiFi.status() == WL_CONNECTED) {
    Serial.print(" verbunden mit ");
    Serial.println(WiFi.SSID());
    wlanPruefen(millis());                         // startet OTA und die Zeit-Abfrage
    for (int i = 0; i < 20 && time(nullptr) < 1700000000; i++) delay(500);
    zeitPruefen();                                 // NTP stoppen, sobald die Zeit da ist
    wetterOk = holeWetter();
  } else {
    Serial.println(" kein bekanntes Netz gefunden (weiter ohne Wetter/Uhrzeit, Suche laeuft im Hintergrund)");
  }
  letztesWetter = millis();

  // I2C-Pins fest setzen
  Wire.pins(I2C_SDA, I2C_SCL);
  Wire.begin(I2C_SDA, I2C_SCL);

  if (!sht4.begin(&Wire)) {
    Serial.println("SHT41 nicht gefunden. Verkabelung pruefen!");
    fehlerSchleife();
  }
  sht4.setPrecision(SHT4X_HIGH_PRECISION);
  sht4.setHeater(SHT4X_NO_HEATER);
  Serial.println("SHT41 gefunden.");

  if (!sgp41.begin()) {
    Serial.println("SGP41 nicht gefunden. Verkabelung pruefen!");
    fehlerSchleife();
  }
  Serial.println("SGP41 gefunden.");

  if (LOG_CSV) Serial.println("D,uptime_s,zeit,temp_roh,rh_roh,temp_korr,rh_korr,voc,nox,nebel");
}

void loop() {
  unsigned long jetzt = millis();

  ArduinoOTA.handle();
  wlanPruefen(jetzt);
  zeitPruefen();
  nebelPruefen(jetzt);
  lichtPruefen(jetzt);

  if (jetzt - letzteMessung >= MESS_INTERVALL_MS) {
    letzteMessung = jetzt;

    sensors_event_t luftfeuchte, temperatur;
    sht4.getEvent(&luftfeuchte, &temperatur);
    tempRoh = temperatur.temperature;
    feuchteRoh = luftfeuchte.relative_humidity;
    temp = tempRoh - TEMP_OFFSET;
    feuchte = feuchteKorrigiert(feuchteRoh, tempRoh, temp);

    uint16_t rohVoc = 0, rohNox = 0;
    bool ok;
    if (konditionierung > 0) {
      ok = sgp41.executeConditioning(&rohVoc, feuchte, temp);
      konditionierung--;
    } else {
      ok = sgp41.measureRawSignals(&rohVoc, &rohNox, feuchte, temp);
      if (ok) {
        vocIndex = vocAlgo.process(rohVoc);
        noxIndex = noxAlgo.process(rohNox);
      }
    }

    if (LOG_CSV) {
      csvZeile();
    } else if (!ok) {
      Serial.println("SGP41 Messfehler");
    } else {
      Serial.print("Temperatur: ");
      Serial.print(temp, 1);
      Serial.print(" C   Luftfeuchte: ");
      Serial.print(feuchte, 0);
      Serial.print(" %   VOC: ");
      Serial.print(vocIndex);
      Serial.print("   NOx: ");
      Serial.println(noxIndex);
    }
  }

  // Waehrend des Nebels kein Wetter-Abruf und kein Display-Refresh
  // (beides blockiert einige Sekunden und wuerde das Abschalten verzoegern)
  if (nebelPhase != N_AUS) return;

  // Wetter neu holen (bei Fehlschlag nach 60 s erneut versuchen)
  if (jetzt - letztesWetter >= (wetterOk ? WETTER_INTERVALL_MS : 60000UL)) {
    letztesWetter = jetzt;
    wetterOk = holeWetter();
  }

  if (ersteAnzeige || jetzt - letztesDisplay >= DISPLAY_INTERVALL_MS) {
    ersteAnzeige = false;
    letztesDisplay = jetzt;
    aktualisiereAnzeige(jetzt);
  }
}