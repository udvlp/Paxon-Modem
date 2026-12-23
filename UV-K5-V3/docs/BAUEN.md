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

1. **Kalibrierung sichern**, am besten solange die bisherige Firmware noch läuft:
   https://armel.github.io/uvstudio/#dump-calib (Chrome oder Edge). Mit dieser Firmware geht es ab Version
   1.1 [genauso](#kalibrierung-sichern-und-zurückspielen).
2. Gerät ausschalten, in den DFU-Modus bringen (mit gedrückter PTT einschalten), an der
   USB-C-Buchse anstecken, mit einem Kabel von USB-A auf C ([warum](BEDIENUNG.md#in-paxon-nt)).
3. https://armel.github.io/uvstudio/#flash öffnen und `uvk5v3-6pack.bin` als lokale Datei wählen.
4. Aus- und wieder einschalten: Das Hauptbild erscheint, Windows meldet eine neue COM-Schnittstelle.

Der Bootloader bleibt unberührt.

## Kalibrierung sichern und zurückspielen

Die Kalibrierung gibt es nur für dieses eine Gerät. Ab Version 1.1 liest und schreibt UV Studio sie auch,
während diese Firmware läuft. Paxon vorher beenden oder den Port schließen, das Gerät normal einschalten und
anstecken.

- **Sichern:** https://armel.github.io/uvstudio/#dump-calib, die COM-Schnittstelle des Geräts wählen. Heraus
  kommt `calibration.dat` mit 512 Bytes.
- **Zurückspielen:** https://armel.github.io/uvstudio/#restore-calib, nur die Sicherung **desselben Geräts**.
  Währenddessen nicht ausschalten; ist es doch passiert, noch einmal zurückspielen. Danach startet das Gerät
  neu.

Geschrieben wird erst, wenn die ganze Sicherung angekommen ist und glaubwürdige Sendeleistungen enthält;
danach liest die Firmware alles zurück und vergleicht. Meldet UV Studio erst beim letzten Block einen Fehler,
hat sie die Datei abgelehnt oder das Schreiben ist misslungen. Dass eine Sicherung von einem anderen Gerät
stammt, erkennt sie nicht.

Bisher nur im Emulator geprüft, nicht mit UV Studio an einem echten Gerät.

## Zurück zur Originalfirmware

1. Die Originalfirmware **7.00.11** für den UV-K5 V3 laden, so wie UV Studio sie benutzt:
   [quansheng.k5v3.stock.firmware.v7.00.11.bin](https://armel.github.io/uvstudio/assets/factory/quansheng.k5v3.stock.firmware.v7.00.11.bin)
   (71712 Bytes, SHA256 `f4e5264a6f9a5436a6c75f7b217c60ba002cec04928f247392b9968c5c9458cb`). Dateien
   `…_publish.bin` von Quansheng sind vermutlich verpackt; UV Studio schreibt eine Datei so, wie sie ist, darum
   dort keine solche nehmen.
2. Wie beim [Flashen](#flashen) in den DFU-Modus bringen und die Datei mit
   https://armel.github.io/uvstudio/#flash schreiben.
3. Aus- und wieder einschalten.

Die Kalibrierung bleibt dabei, wo sie ist. Kanäle und Einstellungen der Originalfirmware sollten auch noch da
sein: Diese Firmware schreibt im SPI-Flash sonst nur die Sektoren `0x015000` und `0x016000` (Version 1.1:
`0x1C8000`), und die sind im Werksabbild von UV Studio leer.

War vorher die **Firmware von armel (F4HWN)** auf dem Gerät, hat sie den SPI-Flash anders belegt. Dann erst
wieder deren Fusion-Version ab 8.0.0 flashen, normal einschalten und in UV Studio *Factory reset* wählen: Das
stellt SPI-Flash und Originalfirmware her und lässt die Kalibrierung stehen. Direkt aus dieser Firmware
heraus geht *Factory reset* nicht.

Der Weg ist aus UV Studio und dem Aufbau des Flash abgeleitet und hier nicht an einem Gerät ausprobiert.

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
- SPI-Flash: geschrieben werden die Sektoren `0x015000` und `0x016000`. Von `0x012000` bis `0x016FFF` ist das
  Werksabbild leer, und auch armels Firmware lässt den Bereich frei. Ist der eine Sektor voll, wird der andere
  gelöscht; die letzten Einstellungen sind so immer da. `0x1C8000`, wo Version 1.1 sie hatte, wird nur noch
  gelesen: Dort liegen bei armel inzwischen Apps.
- Die Kalibrierung bei `0x010000` wird gelesen und nur beim
  [Zurückspielen](#kalibrierung-sichern-und-zurückspielen) geschrieben. Steht in ihrem Sektor noch etwas
  anderes, kommt davon vorher eine Kopie in den freien der beiden Sektoren; nach einem Stromausfall stellt der
  nächste Start es wieder her.
