# Terrarium-Station ("Feuchtarium")

Steuerung und Anzeige für ein Terrarium mit Moos und Pflanzen (keine Tiere). Ein Wemos D1 mini (ESP8266) misst Temperatur, Luftfeuchte und Luftqualität, zeigt alles auf einem e-Paper an, schaltet das Licht und lässt den Vernebler nach Zeitplan laufen. Software-Updates kommen per WLAN (OTA).

<img src="Fotos/Fertig_feucht.jpg" alt="Die fertige Terrarium-Station" width="360">

![Gesamtschaltplan](Guillaum-Station/schaltplan/schaltplan_gesamt.svg)

---

## Funktionen

| Funktion | Verhalten |
|---|---|
| Messung | Temperatur + Luftfeuchte (SHT41), VOC- und NOx-Index (SGP41), jede Sekunde |
| Anzeige | e-Paper 4.2" (400×300), um 180° gedreht: Datum, Uhrzeit, Innenwerte, Luftqualität mit 5-Stufen-Balken, Wetter draußen |
| Teil-Aktualisierung | Es wird nur der Bereich neu gezeichnet, dessen Inhalt sich geändert hat (meist nur die Uhrzeit). Alle 60 Minuten einmal komplett, gegen Geisterbilder |
| Wetter | Open-Meteo (kein API-Key), alle 10 Minuten |
| Uhrzeit | NTP nur einmal nach dem WLAN-Start, danach läuft sie intern weiter |
| WLAN | Liste mit mehreren Netzen, es wird das stärkste vorhandene genommen; bei Verbindungsverlust Neusuche alle 30 s |
| Licht | LED über Transistor an D0, täglich 09:00–21:00 Uhr |
| Nebel | Vernebler-Taster per RX: 1× Druck = an, 2× Druck = aus. Betrieb: alle 2 h für 1 min, 09:00–21:00 Uhr (Test: alle 2 min für 30 s, rund um die Uhr) |
| OTA | Updates per WLAN über die Arduino-IDE, mit Passwort. Ein laufender Nebel wird vorher ausgeschaltet |
| Kalibrierung | CSV-Log für den Temperatur-Offset (Gehäuse-Eigenerwärmung) |

---

## Hardware

| Bauteil | Hinweis |
|---|---|
| Wemos D1 mini (ESP8266) | Hauptcontroller |
| e-Paper 4.2", GDEY042T81, 400×300 | SPI, Pull-down 2 kΩ an CS, Pull-up 1 kΩ an RST |
| SHT41 | I²C `0x44`, Temperatur/Feuchte |
| SGP41 | I²C `0x59`, VOC/NOx |
| Ultraschall-Vernebler (Board mit Taster) | dauerhaft an 5V/GND, Taster wird vom Wemos "gedrückt" |
| Elko 470 µF | an 5V/GND des Vernebler-Boards |
| LED(s) + Vorwiderstand | eigener Vorwiderstand passend zur LED, Versorgung aus 5V |
| NPN-Transistor PN2222A | schaltet die LED |
| Widerstände | 270 Ω und 10 kΩ an der Transistorbasis, 2 kΩ (CS), 1 kΩ (RST) |

### Pinbelegung

| Wemos-Pin | GPIO | Verwendung |
|---|---|---|
| D6 | 12 | I²C SDA (SHT41 + SGP41) |
| D1 | 5 | I²C SCL (SHT41 + SGP41) |
| D7 | 13 | e-Paper DIN (MOSI) |
| D5 | 14 | e-Paper CLK |
| D8 | 15 | e-Paper CS (mit 2 kΩ nach GND) |
| D3 | 0 | e-Paper DC |
| D4 | 2 | e-Paper RST (mit 1 kΩ nach 3V3) |
| D2 | 4 | e-Paper BUSY |
| **RX** | 3 | **Vernebler-Taster** (Taster-Kontakt, IC-Seite) |
| **D0** | 16 | **Licht** (Basis des PN2222A über 270 Ω) |
| 5V / G / 3V3 | – | Versorgung |

### Schaltung im Detail

**Licht (D0):**
D0 → 270 Ω → Basis des PN2222A. 10 kΩ von der Basis nach GND. Emitter an GND. Kollektor an die LED-Kathode. LED-Anode über den Vorwiderstand an 5V. Der Transistor schaltet bei D0 = HIGH. Beim PN2222A (Gehäuse TO-92, flache Seite zu dir) ist die Reihenfolge E-B-C. D0 ist beim Booten kurz HIGH, das Licht kann daher beim Start kurz aufblitzen.

**Vernebler (RX):**
Der Taster-Kontakt auf der IC-Seite (nicht die GND-Seite) geht direkt an RX (GPIO3). Der Code zieht den Pin auf LOW (= Taster gedrückt) oder lässt ihn hochohmig (= losgelassen). Er gibt nie HIGH aus. Dafür läuft die serielle Schnittstelle nur noch zum Senden (`SERIAL_TX_ONLY`). Beim Flashen per USB muss die RX-Leitung abgezogen sein.

**Wichtig vor dem Anschluss:** Miss die Spannung am Taster-Kontakt gegen GND. Sie darf höchstens 3,3 V betragen, denn RX verträgt kein 5 V. Liegt sie höher, braucht es einen Transistor oder Optokoppler dazwischen.

---

## Software

Sketch: `Guillaum-Station/code/terrarium_display/terrarium_display.ino` (Ordnername = Sketchname, sonst meckert die Arduino-IDE).

**Board:** ESP8266, "LOLIN(WEMOS) D1 R2 & mini".

**Bibliotheken:** GxEPD2, Adafruit GFX, Adafruit SHT4x, Adafruit SGP41, Sensirion Gas Index Algorithm (VOC + NOx), ArduinoJson (Version 7).

### Zuerst: Zugangsdaten anlegen

WLAN-Namen und Passwörter sind **nicht** im Repository. Vor dem ersten Kompilieren:

1. Im Sketch-Ordner `secrets.example.h` kopieren und die Kopie `secrets.h` nennen.
2. In `secrets.h` die eigenen WLAN-Netze (`WLAN_LISTE`) und ein eigenes OTA-Passwort (`OTA_PASS`) eintragen.
3. `secrets.h` nie committen (steht in `.gitignore`).

### Vor dem ersten Flashen anpassen

| Einstellung | Wo | Bedeutung |
|---|---|---|
| `WLAN_LISTE` | `secrets.h` | eigene Netze eintragen, ungenutzte Zeilen löschen |
| `OTA_PASS` | `secrets.h` | eigenes OTA-Passwort setzen |
| `LATITUDE`, `LONGITUDE`, `STADT` | Anfang | Ort für das Wetter |
| `NEBEL_MODUS_TEST` / `NEBEL_MODUS_BETRIEB` | Anfang | genau eine Zeile aktiv lassen |
| `LICHT_AN_STUNDE`, `LICHT_AUS_STUNDE` | Licht | Zeiten des Lichts (volle Stunden) |
| `NEBEL_START_STUNDE`, `NEBEL_ENDE_STUNDE` | Nebel | Zeitfenster im Betriebsmodus |
| `NEBEL_INTERVALL_MIN`, `NEBEL_DAUER_MS` | Nebel-Block | Takt und Dauer |
| `VOLLBILD_INTERVALL_MS` | Konstanten | komplette Neuzeichnung, `0` = nie |
| `LOG_CSV` | Kalibrierung | `true` für Logging, nach der Kalibrierung `false` |
| `TEMP_OFFSET` | Kalibrierung | Korrekturwert nach der Kalibrierung |

### Nebelzeitplan

Der Nebel startet ab `NEBEL_START_STUNDE` im Takt des Intervalls. Mit 09:00 und 120 Minuten kommt er um 9, 11, 13, 15, 17 und 19 Uhr. Ohne gültige Uhrzeit gibt es keinen Nebel. Nach einem Neustart startet er noch bis 5 Minuten nach der vollen Zeit. Während der Taster gedrückt wird, pausieren Display, Wetterabruf und WLAN-Suche, damit aus einem Druck kein langer Druck wird.

### OTA-Update

1. Wemos ist im WLAN, in der Arduino-IDE erscheint unter **Werkzeuge → Port** der Netzwerk-Port "terrarium".
2. Port wählen, hochladen, OTA-Passwort eingeben.
3. Bei "Authentication failed" stimmt das Passwort nicht mit der **aktuell laufenden** Firmware überein. Nach einer Passwortänderung muss die erste Übertragung noch mit dem alten Passwort erfolgen.
4. Bei Fehlern wie "User abort" oder einem leeren Port einmal die IDE neu starten und kurz warten, bis der Port wieder auftaucht (mDNS).

---

## Temperatur-Kalibrierung

Der SHT41 sitzt in einem Gehäuse und erwärmt sich dort selbst. Mit einem Referenzthermometer wird der Offset bestimmt.

1. Sketch mit `LOG_CSV = true` und `TEMP_OFFSET = 0.0` flashen.
2. Mindestens 1 Stunde Warmlauf, damit sich das Gehäuse eingependelt hat.
3. 3–4 Stunden loggen. Das Referenzthermometer steht frei in der Nähe, aber nicht im Gehäuse.
4. Die CSV-Zeilen der seriellen Ausgabe (115200 Baud) mitschneiden und alle 10 Minuten die Referenztemperatur notieren.
5. Offset = Mittelwert (Sensor − Referenz) im eingeschwungenen Bereich. Den Wert bei `TEMP_OFFSET` eintragen und `LOG_CSV = false` setzen.

Die Feuchte wird mit der Magnus-Formel automatisch zur korrigierten Temperatur umgerechnet.

---

## Bau

| Acrylglas im Backofen biegen | Betonsockel | Sockel mit Acrylglas | Sensorhalter | Zusammenbau |
|---|---|---|---|---|
| <img src="Fotos/Acrylglas_biegung.jpeg" alt="Acrylglas im Backofen biegen" width="170"> | <img src="Fotos/Betonsockel.jpeg" alt="Betonsockel" width="170"> | <img src="Fotos/Beton_Glas.jpeg" alt="Sockel mit Acrylglas" width="170"> | <img src="Fotos/SensorMount.jpeg" alt="Sensorhalter" width="170"> | <img src="Fotos/Zusammenbau.jpg" alt="Zusammenbau" width="170"> |

---

## Aufbau im Feuchtraum

- Gehäuse aus Eiche (verleimte Arbeitsplatte), überall dort, wo Nebel hinkommt, mit gutem 2K-PU-Lack versiegelt (sonst Epoxidharz).
- Elektronik und Display sind vom Nebel getrennt, nach oben zum Display mit Plexiglas versiegelt.
- Sensoren in einem eigenen Kunststoffgehäuse mit Lüftungsgitter, möglichst hochkant, damit die Luft gut umströmt. Der Außensensor und der Luftqualitätssensor brauchen Frischluft, z. B. über einen Spalt hinten im Holz und einen Acryl-"Tunnel".
- Der SGP41 verträgt keine Silikondämpfe und Lösungsmitteldämpfe. Frisch lackierte oder silikonierte Teile erst gut auslüften lassen.
- Nur Kleinspannung (5V). Elektronische Teile spritzwassergeschützt bzw. vergossen einbauen, Kontakte von Nebel fernhalten.

---

## Fehlersuche

| Problem | Ursache / Lösung |
|---|---|
| WLAN wird nicht gefunden | nur 2,4 GHz, Name und Passwort exakt (Groß-/Kleinschreibung, Leerzeichen, Passwort ≥ 8 Zeichen), Hotspot am Handy auf 2,4 GHz. Test mit einem Scan-Sketch (`WiFi.scanNetworks()`) |
| Licht geht nicht an | im Seriellen Monitor "Licht: an" prüfen (Zeit muss gültig sein, Zeitfenster 09–21 Uhr), Verdrahtung des PN2222A (E-B-C), Vorwiderstand und LED-Polung, 270 Ω an der Basis |
| Nebel startet nicht | Zeit gültig? Modus (Test/Betrieb) richtig? Spannung am Taster-Kontakt (siehe oben) und der richtige Taster-Pol (IC-Seite) |
| Upload per USB schlägt fehl | RX-Leitung zum Vernebler abziehen |
| Display zeigt Geisterbilder | `VOLLBILD_INTERVALL_MS` verkleinern, z. B. auf 1800000 (30 min) |
| Sensor nicht gefunden | Verkabelung SDA/SCL prüfen. Das System läuft trotzdem weiter (WLAN, OTA, Licht, Nebel), damit man per OTA nachflashen kann |

---

## Dateien

| Datei | Inhalt |
|---|---|
| `Guillaum-Station/code/terrarium_display/terrarium_display.ino` | Hauptsketch |
| `Guillaum-Station/code/terrarium_display/secrets.example.h` | Vorlage für WLAN- und OTA-Zugangsdaten |
| `Guillaum-Station/3d_druck/` | STL-Dateien für Gehäuse und Halter |
| `Guillaum-Station/schaltplan/schaltplan_gesamt.svg` | Gesamtschaltplan |
| `README.md` | diese Beschreibung |
