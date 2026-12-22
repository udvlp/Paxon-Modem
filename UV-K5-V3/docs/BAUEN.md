# Bauen, testen, flashen

## Bauen

Einmalig die Werkzeuge installieren: [TOOLCHAIN.md](TOOLCHAIN.md). Dann im Projektordner:

```powershell
./build.ps1
```

Ergebnis: `build\firmware\uvk5v3-6pack.bin`; das Skript zeigt Größe und SHA256. `-Clean` baut alles neu.

## Testen

```powershell
./test.ps1
```

Drei Stufen, ohne Funkgerät:

1. **Modems** (`tests/host`): Empfänger und Sender bei Rauschen, Frequenzablage, Taktfehler, Twist.
   `./test.ps1 -Table` gibt die Dekodierraten als Tabelle aus.
2. **Protokoll** (`tests/paxon/tests/paxon.rs`): die echten Treiber `Pr430` und `Sixpack` aus Paxon NT
   gegen die Module der Firmware.
3. **Fertiges Image** (`tests/paxon/tests/image.rs`): die `.bin` läuft in einem Emulator
   (`tests/paxon/src/emu.c`) mit Prozessor, Timer, USB, Display, Flash, Tasten und den Registern des
   Funkchips; Paxons Treiber hängt am USB, eine Gegenstation an der Antenne. Displaybilder landen als
   PBM in `build\screens`.

Der Emulator bildet Funkchip und USB-Teil so ab, wie die Vorlage sie benutzt. Dass der echte Chip sich
so verhält, zeigt erst das Gerät. Paxon NT muss in `..\..\Paxon-NT` liegen, sonst die Zeile `devices` in
`tests\paxon\Cargo.toml` anpassen.

## Flashen

Nur für den **UV-K5 V3** (Prozessor PY32F071). Ältere UV-K5 haben einen anderen.

1. **Kalibrierung sichern**, solange die bisherige Firmware noch läuft:
   https://armel.github.io/uvstudio/#dump-calib (Chrome oder Edge). Diese Firmware liest die
   Kalibrierung nur, die Sicherung geht mit ihr aber nicht mehr.
2. Gerät ausschalten, in den DFU-Modus bringen (mit gedrückter PTT einschalten), an der
   USB-C-Buchse anstecken, mit einem Kabel von USB-A auf C ([warum](BEDIENUNG.md#in-paxon-nt)).
3. https://armel.github.io/uvstudio/#flash öffnen und `uvk5v3-6pack.bin` als lokale Datei wählen.
4. Aus- und wieder einschalten: Das Hauptbild erscheint, Windows meldet eine neue COM-Schnittstelle.

Zurück geht es auf demselben Weg mit der alten Firmware; der Bootloader bleibt unberührt.

## Der erste Test am Gerät

Am echten Gerät getestet sind Flashen über USB-C, Anzeige, USB und AFSK 1200 auf 2 m (Empfang und
Senden). FSK 9600, Sprechfunk (mit CTCSS und Rufton) und das Setzen von 2 m aus Paxon liefen bisher nur
im Emulator. Reihenfolge, die am wenigsten riskiert:

1. Anzeige, Tasten, Akkuspannung (mit einem Messgerät vergleichen).
2. USB: Paxon mit Gerätetyp PR430 verbindet sich, setzt Frequenz und Modus.
3. Empfang AFSK 1200, dann FSK 9600.
4. Senden AFSK 1200 an einem Dummyload, `Power` auf `Minimum`; Frequenz, Hub (`AFSK level`) und Leistung
   messen.
5. Sprechfunk FM am Dummyload: Hub von Sprache, Rufton und CTCSS (üblich 0,3–0,7 kHz), Klang im Lautsprecher.
6. Senden FSK 9600: [Hinweise](BEDIENUNG.md#senden-mit-9600-baud-ist-ein-versuch).

## Speicher

- Flash ab `0x08002800` (118 KB hinter dem Bootloader), RAM 16 KB.
- SPI-Flash: Kalibrierung bei `0x010000` wird nur gelesen; geschrieben wird allein der Sektor
  `0x1C8000`, den die Vorlage nicht benutzt.
