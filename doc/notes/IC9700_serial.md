# IC-9700 Direktsteuerung via serieller CI-V-Schnittstelle

Stand: Dezember 2026 · Branch: `feature/ic9700-direct-serial`

Dieses Dokument beschreibt das Feature, mit dem Gpredict einen ICOM
IC-9700 **ohne Hamlib/rigctld** direkt über die serielle CI-V-Schnittstelle
steuert.

---

## 1. Überblick

Bisher kommunizierte Gpredict ausschließlich per TCP mit `rigctld` (Hamlib).
Bei direkter Steuerung gilt stattdessen:

```
Gpredict (gtk-rig-ctrl.c)
   │  Hamlib-Textbefehle intern ("F 145890000", "I 435000000", "T 1", …)
   ▼
icom_dispatch_command()  ──►  icom-serial.c (CI-V-Frames, Termios)
                                     │
                                     ▼
                              /dev/ttyUSB0 (bzw. Symlink /dev/ic9700a)
                                     │
                                     ▼
                              ICOM IC-9700
```

Der restliche Gpredict-Code bleibt unverändert: `_send_rigctld_command()`
ist der einzige Flaschenhals für alle Funkgerätekommandos. Ist ein serielles
Device konfiguriert, werden die Hamlib-Textbefehle dort in CI-V-Kommandos
übersetzt statt über den TCP-Socket gesendet.

---

## 2. Konfiguration

### 2.1 Datei `.rig` (Gruppe `[Radio]`)

| Schlüssel            | Typ    | Default | Bedeutung                                        |
|----------------------|--------|---------|--------------------------------------------------|
| `serialDevice`       | String | *(leer)* | Serielles Gerät, z. B. `/dev/ttyUSB0` oder ein udev-Symlink wie `/dev/ic9700a`. **Leer = rigctld/Hamlib wie bisher.** |
| `serialBaude`        | Int    | `115200` | Baudrate der seriellen Verbindung.                |
| `IcomTrxCivAdress`   | String | `0xA2`   | CI-V-Adresse des Funkgeräts (hex `A2`, `0xA2` oder dezimal `162`). |

Beispiel:

```ini
[Radio]
Host=localhost
Port=4532
Type=3
PTT=0
Cycle=5000
VFO_UP=3
VFO_DOWN=4
serialDevice=/dev/ic9700a
serialBaude=115200
IcomTrxCivAdress=0xA2
```

Die Schlüsselnamen entsprechen exakt der gewünschten Benennung
(`serialBaude` und `IcomTrxCivAdress` bewusst in dieser Schreibweise).

### 2.2 GUI

*Edit → Preferences → Interfaces → Radios → (Konfiguration) → Edit*:

- **Serial device** – Pfad zum seriellen Gerät (leer lassen für rigctld).
- **Serial baud** – Baudrate, z. B. `115200`.
- **CI-V address** – hex, z. B. `A2`.

Wichtig: Die Werte werden erst beim **OK des Preferences-Fensters** in die
`.rig`-Datei geschrieben (die Radio-Liste ist ein `GtkListStore`, aus dem
`sat_pref_rig_ok()` alle Dateien neu erzeugt). Ein OK im Editor-Dialog allein
speichert noch nichts.

### 2.3 Einstellungen am IC-9700

- CI-V USB Baud Rate = 115200 (oder passend zu `serialBaude`)
- CI-V Address = A2h (bzw. passend zu `IcomTrxCivAdress`)
- CI-V USB Echo Back: beliebig (Echo wird erkannt und ignoriert)
- Der Benutzer muss Zugriff auf das Device haben (typisch: Gruppe `dialout`).

---

## 3. Datenstrukturen

`radio_conf_t` (`src/radio-conf.h`):

```c
gchar serial_device[RADIO_SERIAL_DEVICE_MAX]; /* 64 Byte, "" = rigctld */
gint  serial_baud;                             /* Default 115200 */
gint  civ_addr;                               /* Default 0xA2 */
```

`serial_device` ist bewusst ein festes Array: `radio_conf_t` wird an
mehreren Stellen mit `g_try_new()` ohne Nullung allociert und mit
`g_free(conf->host)` u. ä. freigegeben – ein Array vermeidet
uninitialisierte Zeiger und zusätzliche Free-Stellen.

`radio_conf_read()` setzt die Felder **immer** (auch wenn die Schlüssel
fehlen), da die Struktur nicht immer genullt ist.

---

## 4. CI-V-Protokoll

### 4.1 Frame-Format

```
FE FE <to> <from> <cmd> [<data> …] FD
```

- Steuerung → Funkgerät: `FE FE A2 E0 … FD` (`A2` = IC-9700, `E0` = PC)
- Funkgerät → Steuerung: `FE FE E0 A2 … FD` (Adressen getauscht)
- Bestätigung: `… FB FD` (OK), `… FA FD` (NG/Ablehnung)
- Leseantworten enthalten das ursprüngliche Kommando + Daten.

Das Echo der eigenen Frames (CI-V Echo Back = ON) wird anhand der
Quelladresse `E0` erkannt und ignoriert.

### 4.2 Verwendete Kommandos

| CI-V                | Bedeutung                        | Verwendung in Gpredict             |
|---------------------|----------------------------------|------------------------------------|
| `05 <5 Byte BCD>`   | Frequenz setzen                 | `F`/`I` (RX/TX-Frequenz)            |
| `03`                | Frequenz lesen                  | `f`/`i`                            |
| `06 <mode> <filter>`| Mode + Filter setzen            | Mode aus Transponderdaten, FIL1    |
| `07 D0` / `07 D1`   | VFO MAIN / SUB wählen           | Satellitenmodus: MAIN = RX, SUB = TX |
| `16 5A <00|01>`     | Satellitenmodus aus/ein         | `S … 1 …` / `S … 0 …`               |
| `0F 10`             | Simplex (DUP aus)               | einmalig beim Engage                |
| `1C 00 <0|1>`       | PTT aus/ein (bzw. lesen ohne Daten) | `T`/`t`                        |

Die Frequenzübertragung erfolgt als **5-Byte-BCD**, niederwertigstes Byte
zuerst, zwei Dezimalziffern pro Byte (1 Hz Auflösung beim IC-9700):

```
145 890 000 Hz  →  00 00 89 45 01
```

### 4.3 Satellitenmodus und VFO-Zuordnung

Laut IC-9700-Handbuch und CI-V-Referenz:

- **Normalbetrieb**: Senden ist nur auf **MAIN** möglich (Ausnahme:
  Split-Betrieb).
- **Satellitenmodus**: **MAIN = Downlink (RX)**, **SUB = Uplink (TX)**.

Daraus folgt für die direkte Steuerung im Duplex-Modus:

| Richtung | VFO | CI-V |
|----------|-----|------|
| Downlink/RX | MAIN | `07 D0` |
| Uplink/TX   | SUB  | `07 D1` |

Die im Dialog einstellbare VFO-Up/Down-Auswahl wird damit im direkten
ICOM-Duplex-Pfad **ignoriert** (sie gilt weiterhin für den Hamlib-Weg).
Nach jedem Duplex-Zyklus wird wieder MAIN (= RX) angewählt, damit der
Benutzer die Downlink-Frequenz am Bandknopf nachziehen kann.

Der Satellitenmodus erfordert unterschiedliche Bänder für Up- und
Downlink; andernfalls lehnt das Gerät das Kommando ggf. mit NG ab.

Zum Einschalten wird das Kommando `16 5A 01` (aus: `16 5A 00`) verwendet.
Hinweis: Die CI-V-Referenz dokumentiert den Satellitenmodus als Menüpunkt
`1A 05 00 5A`, die IC-9700 lehnt diesen jedoch mit NG ab (am Gerät geprüft);
`16 5A` ist am Gerät verifiziert und wird z. B. auch vom HB0TR-VarAC-QSY-Proxy
genutzt. Beim Einschalten tauscht die IC-9700 die MAIN- und SUB-Frequenzen in
die Satelliten-VFOs; es gilt danach weiterhin MAIN = RX, SUB = TX.

Wichtig: Im Sat-Modus ist jedes VFO fest auf ein Band eingelegt –
Frequenz-Schreibbefehle (`05`) für ein anderes Band werden mit NG abgelehnt.
Die Bänder werden beim Einschalten übernommen und können gegenüber der
gewünschten Richtung vertauscht sein. Gpredict liest deshalb beim Engage und
bei einem Wechsel von Satellit oder Transponder die MAIN- und SUB-Frequenz
und vergleicht sie mit der gewünschten Downlink-/Uplink-Frequenz (aus den
Satelliten-Frequenzknöpfen, inkl. Doppler und Konverter-LO – nicht aus den
Radio-Knöpfen, die vor dem ersten Zyklus noch die Frequenzen des vorherigen
Satelliten enthalten). Ist die Zuordnung vertauscht, werden MAIN/SUB mit
`07 B0` getauscht (am Gerät verifiziert). Nach einem Sat-Mode-Wechsel oder
Band-Tausch wird die Dial-Synchronisation invalidiert, damit das Zurücklesen
nicht als Benutzerabstimmung fehlinterpretiert wird.

### 4.4 Simplex-Kanäle

Der Satellitenmodus der IC-9700 erfordert unterschiedliche Bänder für MAIN
und SUB. Bei Simplex- oder Beacon-Transpondern ohne eigenen Uplink bzw. mit
Up- und Downlink im selben Band (z. B. ISS APRS auf 145,825 MHz) wird der
Satellitenmodus deshalb ausgeschaltet (`16 5A 00`) und **nur MAIN**
gesteuert: kein Band-Tausch, kein SUB-Frequenz- oder Modusbefehl, kein
Fokuswechsel auf SUB. Zusätzlich wird beim Engage einmalig `0F 10`
(Simplex, DUP aus) gesendet, damit das Gerät keine Repeater-Duplex-Anzeige
aktiv hat. Der Modus wird auf MAIN gesetzt (AFSK → FM), und die
Downlink-Frequenz kann auf jedem Band frei eingestellt werden. Beim Wechsel
zwischen Simplex und Duplex (auch im laufenden Betrieb) werden Satellitenmodus,
Modi und Bandzuordnung entsprechend angepasst.

---

## 5. Umsetzung

### 5.1 Dateien

| Datei | Änderung |
|-------|----------|
| `src/radio-conf.h/.c` | Drei neue Felder, Lesen/Speichern der `.rig`-Schlüssel, Defaults |
| `src/sat-pref-rig-editor.c` | GUI-Felder + Validierung/Übernahme |
| `src/sat-pref-rig-data.h` | Drei neue Spalten im Radio-Listenmodell |
| `src/sat-pref-rig.c` | Serialisierung der Spalten (Anzeigen, Editieren, Add, Speichern) |
| `src/gtk-rig-ctrl.c` | Serieller statt TCP-Pfad, Kommandoübersetzung, VFO-/Mode-Logik, Merken der Geräteauswahl |
| `src/sat-cfg.h/.c` | Neue Schlüssel `GLOBAL/RIG_DEVICE` und `GLOBAL/RIG_DEVICE2` in `gpredict.cfg` |
| `src/icom-serial.c/.h` | Neu: serieller Port und CI-V-Protokoll |
| `src/Makefile.am` | Neue Quelldateien |

### 5.2 Laufzeitpfade

- `open_rigctld_socket()`: bei gesetztem `serialDevice` →
  `icom_serial_open()` statt TCP-Verbindung. Der Dateideskriptor wandert wie
  bisher der Socket in `ctrl->sock` / `ctrl->sock2`.
- `close_rigctld_socket()`: schließt das Device, sendet kein `q`-Kommando.
- `_send_rigctld_command()`: erkennt anhand von `sock == ctrl->sock2`, zu
  welcher Konfiguration der Socket gehört, und leitet bei direkter Steuerung
  an `icom_dispatch_command()` weiter.
- `create_conf_widgets()`: stellt die zuletzt gewählten Geräte aus
  `gpredict.cfg` wieder her; Änderungen an „1. Gerät"/„2. Gerät" werden beim
  Beenden gespeichert. Default-Frequenzen `<= 0` überschreiben die
  Satelliten-Frequenzknöpfe nicht.
- `apply_icom_modes()`: beim Engage (in `rigctrl_open()`) und bei
  Transponderwechsel, siehe Abschnitt 6.
- `exec_duplex_cycle()`: wählt am Zyklusende MAIN (RX) an.
- `rigctl_run()` / Timer-Loop bleibt sonst unverändert.

### 5.3 Threading

Der Funkverkehr läuft im Worker-Thread (`rigctl_run`). Schreibzugriffe
werden durch `ctrl->writelock` in `send_rigctld_command()` serialisiert – das
gilt auch für den seriellen Pfad.

### 5.4 Baudraten

Unterstützt werden 1200, 2400, 4800, 9600, 19200, 38400, 57600, 115200 und
230400. Unbekannte Werte erzeugen eine Fehlermeldung und fallen auf 115200
zurück. 8N1, kein Hardware-Handshake, keine Software-Flusskontrolle.

### 5.5 Zeitverhalten

- Antwort-Timeout: 200 ms pro CI-V-Kommando.
- `poll()`-Intervall: 50 ms.
- Vor jedem Senden wird der Eingangspuffer verworfen (`tcflush`), um
  Reste vorheriger Kommandos nicht als Antwort zu interpretieren.

---

## 6. Modus-Umschaltung

Beim Engage und bei Transponderwechsel wird der Transponder-Modus gesetzt
(nicht in jedem Takt):

| Transponder-`MODE` | CI-V-Mode |
|--------------------|-----------|
| `FM`, `FMN`, `AFSK`, `DSTAR` | `05` (FM) |
| `SSTV`, `SSDV`, `FSK`, `GMSK`, `GFSK`, `BPSK`, `QPSK`, `LoRa`, `APT`, … | `05` (FM) – FM-basierte Datenmodulationen |
| `PSK31`, `QPSK31`, `FT8`, `WSJT` | `01` (USB) – Schwachsignal-Digitalmodes |
| `USB`     | `01` (USB) |
| `LSB`     | `00` (LSB) |
| `CW`      | `03` (CW) |
| `AM`, `DSB` | `02` (AM) |
| leer, `0`, `UNKNOWN` | keine Änderung, Warnung im Log |

Die Modusnamen stammen unverändert aus der SatNOGS-Modeliste (`modes.json`);
die `.trsp`-Dateien beschreiben damit die Modulation, nicht den Empfängermodus.

Die Filterbreite wird immer auf **FIL1** gesetzt (Datenbyte `01`).

Bei SSB und invertierendem Transponder (`INVERT=true`) wird der Uplink auf
das entgegengesetzte Seitenband gesetzt:

- Downlink USB → Uplink LSB
- Downlink LSB → Uplink USB

Beispiel JY1SAT (`MODE=USB`, `INVERT=true`): Downlink USB, Uplink LSB.

Ziel-VFOs: Downlink-Modus auf MAIN (RX), Uplink-Modus auf SUB (TX) im
Satellitenmodus. Bei einem einzelnen Funkgerät ohne Duplex wird nur ein Mode
gesetzt – bei `RX only`, `Half-duplex` und Toggle-Betrieb der Downlink-Mode,
bei `TX only` der Uplink-Mode. Bei zwei getrennten Geräten gilt die Zuordnung
Gerät 1 = RX, Gerät 2 = TX.

---

## 7. Übersetzungstabelle Hamlib → CI-V

`icom_dispatch_command()` verarbeitet die Textbefehle zeilenweise:

| Hamlib-Befehl            | Bedeutung                    | CI-V-Aktion | Antwort           |
|--------------------------|------------------------------|-------------|-------------------|
| `F [currVFO] <Hz>`       | RX-Frequenz setzen           | `07 D0` + `05` | `RPRT 0`        |
| `f [currVFO]`            | RX-Frequenz lesen            | `07 D0` + `03` | `<Hz>`          |
| `I [currVFO] <Hz>`       | TX-Frequenz setzen           | `07 D1` + `05` | `RPRT 0`        |
| `i [currVFO]`            | TX-Frequenz lesen            | `07 D1` + `03` | `<Hz>`          |
| `T [currVFO] 0|1`        | PTT                          | `1C 00 <0|1>`  | `RPRT 0`        |
| `t [currVFO]`            | PTT lesen                    | `1C 00`        | `0` / `1`       |
| `S [<vfo>] 1 <vfo>`      | Split/Sat-Mode an            | `16 5A 01`     | `RPRT 0`        |
| `S [<vfo>] 0 <vfo>`      | Split/Sat-Mode aus           | `16 5A 00`     | `RPRT 0`        |
| `\chk_vfo`               | VFO-Option von rigctld?      | –              | `0` (nein)      |
| `AOS` / `LOS` / `U …`    | Signalisierung/IQ-Recording  | –              | `RPRT 0`        |
| `q`                      | Verbindung schließen         | –              | `RPRT 0`        |

Fehlerhafte Set-Kommandos liefern `RPRT -9`, damit Gpredicts
`check_set_response()` sie als Fehler erkennt und `errcnt` erhöht (nach
`MAX_ERROR_COUNT = 5` wird die Steuerung automatisch deaktiviert).

---

## 8. Betriebsarten des Funkgeräte-Eintrags

- **RX only / TX only / Half-duplex / Toggle**:
  Keine VFO-Selektion, kein Satellitenmodus. Es wird der aktuell am Gerät
  gewählte VFO verwendet.
- **Full-duplex (Duplex)**:
  Satellitenmodus wird aktiviert, MAIN = RX, SUB = TX, nach jedem Zyklus
  zurück auf MAIN.
- **Zwei Geräte**: Gerät 1 steuert den Downlink, Gerät 2 den Uplink; beide
  können seriell oder gemischt (seriell/rigctld) sein.

---

## 9. Bauen, Debuggen und Testen

### 9.1 Bauen

```sh
./autogen.sh        # nur nach Änderungen an configure.ac/Makefile.am nötig
make -j"$(nproc)"
./src/gpredict      # direkt aus dem Build-Verzeichnis starten
```

Voraussetzungen: `libgtk-3-dev`, `libcurl4-openssl-dev`, autoconf, automake,
libtool, gettext, gcc, make, pkg-config.

### 9.2 Debug-Log

1. *Edit → Preferences → Debug* → Debug level = **Level 4: Debug**
2. Gpredict neu starten (der Level wird beim Start gelesen)
3. *File → Log browser* (Ctrl+L) oder aus dem Terminal starten

Nützliche Meldungen:

```
Serial device /dev/ic9700a opened at 115200 baud
Setting ICOM modes: downlink 0x01, uplink 0x00, filter FIL1
Radio rejected CI-V command 0x16 (NG).
Timeout waiting for response to CI-V command 0x05.
```

### 9.3 Protokolltest ohne Hardware (PTY)

`/tmp/opencode/test-icom.c` öffnet ein Pseudo-Terminal und simuliert einen
IC-9700. Geprüft werden Frequenz setzen/lesen, PTT setzen/lesen, Mode +
Filter, VFO-Wahl und Satellitenmodus:

```sh
gcc -DHAVE_CONFIG_H -I. -Isrc $(pkg-config --cflags gtk+-3.0) \
    /tmp/opencode/test-icom.c src/icom-serial.c \
    $(pkg-config --libs gtk+-3.0) -o /tmp/opencode/test-icom
/tmp/opencode/test-icom
```

### 9.4 Hardware-Test des Satellitenmodus

```sh
/tmp/opencode/icom-sat-test /dev/ic9700a 0xA2 r   # nur lesen
/tmp/opencode/icom-sat-test /dev/ic9700a 0xA2 1   # Sat-Mode an (falls nötig)
/tmp/opencode/icom-sat-test /dev/ic9700a 0xA2 0   # Sat-Mode aus (falls nötig)
```

Das Tool liest zuerst den aktuellen Zustand (`16 5A`) und schreibt nur, wenn
der gewünschte Zustand abweicht. Ausgabe z. B. `current satellite mode: OFF`
gefolgt von `set satellite mode ON: OK` und `satellite mode now: ON`.

---

## 10. Fehlersuche

| Symptom | Ursache / Abhilfe |
|---------|-------------------|
| Serial Device wird nicht gespeichert | Werte werden erst beim OK im Preferences-Fenster geschrieben; verwende einen Build mit den List-Model-Spalten (dieser Branch). |
| Uplink landet „im falschen“ VFO | Im Satellitenmodus ist SUB der TX-VFO (MAIN = RX). Bei aktivem Sat-Mode ist das korrekt. |
| IC-9700 bleibt im Normalmodus | Neuen Binary verwenden (gpredict neu starten), richtige `.rig`-Konfiguration im Controller wählen, NG im Debug-Log prüfen, unterschiedliche Bänder Main/Sub. |
| `Failed to open serial device` | Device-Pfad, Symlink und Rechte prüfen (`dialout`-Gruppe). |
| Timeouts im Log | Baudrate/CI-V-Adresse am Gerät und in der Konfiguration abgleichen; USB-Kabel/Port prüfen. |
| Keine Antwort nach Energie-Sparmodus | Gerät einschalten/anstecken; ggf. Engage erneut. |

---

## 11. Bekannte Einschränkungen / offene Punkte

- **Nur POSIX (Linux/macOS)**: Unter Windows ist die Funktion nicht
  implementiert; sie loggt einen Fehler und liefert `FALSE` (der Build läuft
  weiter).
- Der Satellitenmodus wird beim Disengage **nicht** ausgeschaltet.
- Modes werden beim Engage und bei Transponderwechsel gesetzt, nicht in
  jedem Zyklus.
- Filterbreite ist immer FIL1.
- Die CI-V-Adresse ist pro Gerätekonfiguration, nicht pro Band.
- Kein CTS/RTS-Handshake; 8N1.
- Der Satellitenmodus wird derzeit nur bei `RIG_TYPE_DUPLEX` aktiviert.
- Unaufgeforderte CI-V-Frames (Transceive) werden nur verworfen, wenn sie
  zur eigenen Adressprüfung passen – sie werden nicht aktiv ausgewertet.

---

## 12. Referenzen

- ICOM IC-9700 CI-V Reference Guide (Cmd `03/05` Frequenz, `04/06` Mode,
  `07 00/01/A0/B0/D0/D1` VFO, `1C 00` PTT; Satellitenmodus: `16 5A` (am Gerät verifiziert – der CI-V-Guide nennt `1A 05 00 5A`, das die IC-9700 aber mit NG ablehnt))
- ICOM IC-9700 Instruction Manual, Kapitel 7 „Satellite communication“
  (Satellitenmodus: MAIN = Downlink, SUB = Uplink)
- `doc/notes/ic-9700.txt` – ältere Notizen zum rigctld/Hamlib-Betrieb
