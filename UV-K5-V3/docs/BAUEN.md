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
   Funkchips; Paxons Treiber hängt am USB oder am Programmierkabel, eine Gegenstation an der Antenne. Displaybilder landen als
   PBM in `build\screens`.

Der Emulator bildet Funkchip und USB-Teil so ab, wie die Vorlage sie benutzt. Dass der echte Chip sich
so verhält, zeigt erst das Gerät. Paxon NT muss in `..\..\Paxon-NT` liegen, sonst die Zeile `devices` in
`tests\paxon\Cargo.toml` anpassen.

## Flashen

Nur für den **UV-K5 V3** und das **UV-K1** (beide mit dem Prozessor PY32F071; auf dem UV-K1 läuft sie nach dem Bericht eines
Anwenders). Ältere UV-K5 haben einen anderen.

1. **Kalibrierung sichern**, am besten solange die bisherige Firmware noch läuft:
   https://armel.github.io/uvstudio/#dump-calib (Chrome oder Edge). Mit dieser Firmware geht es ab Version
   1.1 [genauso](#kalibrierung-sichern-und-zurückspielen).
2. Gerät ausschalten, in den DFU-Modus bringen (mit gedrückter PTT einschalten), an der
   USB-C-Buchse anstecken, mit einem Kabel von USB-A auf C ([warum](BEDIENUNG.md#in-paxon-nt)).
3. https://armel.github.io/uvstudio/#flash öffnen und `uvk5v3-6pack.bin` als lokale Datei wählen.
4. Aus- und wieder einschalten: Das Hauptbild erscheint, Windows meldet eine neue COM-Schnittstelle.

Der Bootloader bleibt unberührt.

Ohne Browser schreibt statt Schritt 3 auch ein Skript die Firmware, mit demselben Protokoll. Es sucht das Gerät
selbst und sendet erst, wenn sich ein Bootloader 7.x gemeldet hat:

```powershell
./flash.ps1
```

`-Check` sieht nur nach, `-Port COM9` wählt einen von mehreren, `-Image` eine andere Datei. Am Gerät
erprobt mit Bootloader 7.00.07; es startete danach von selbst neu. Die COM-Nummer kann im Bootloader eine andere
sein.

## Messwerte mit 9600 Baud

Vom 24.12.2026, Version 1.3, zwei UV-K5 V3 auf 438,100 MHz, kleinste Leistung, beide im selben Haus. Gezählt sind beide
Richtungen zusammen.

| Daten je Frame | TXDELAY | angekommen |
|---|---|---|
| 20 Bytes, aufgezeichnet | 50 ms | 1200 von 1200 |
| 20 Bytes | 60 ms | 1200 von 1200 |
| 250 Bytes | 60 ms | 400 von 400 |
| 20 Bytes, je einer direkt nach 1200 Baud | 60 ms | 30 von 30 |
| 20 Bytes, die ersten nach dem Einschalten | 60 ms | 10 von 10 |

Ein Stand kurz vor der Veröffentlichung verlor noch einzelne: 2 von 600 mit 50 ms, und direkt nach 1200 Baud je Richtung den
ersten. Beides ist geklärt und behoben (unten, „Entscheider“ und „Generatoren auf null“). Mit ihm sind auch die übrigen
TXDELAY gemessen: 10, 40, 80 und 100 ms je 200 von 200, 120 ms 1000 von 1000, mit 250 Bytes 200 von 200. Unter 38 ms wird
TXDELAY nie: Darum ist 10 ms tatsächlich 38.

Was dafür nötig war:

- **Sendefilter:** Den Weg vom Tongenerator zum Sender begrenzt ein Tiefpass bei 3 kHz. Ihn öffnet eins der nicht
  dokumentierten Bits 3 bis 5 in `REG_2B`; wie die übrigen dort wirkt es nur, wenn es vor `REG_30` geschrieben
  wird. `REG_43` = `31E8` öffnet weiter als `3128`. Bit 0 in `REG_47` überbrückt zwar alle Filter, damit aber auch den
  Generator.
- **Umschalten statt drehen:** Der Generator hält bei Wert 0 seine Phase, rechnet aber nur
  26 MHz / 1024 = 25,4 kHz mal in der Sekunde. Wer ihn je Bit um 180° dreht, muss genau diese Schritte treffen, und
  jeder Fehler bleibt stehen. Darum stehen beide Generatoren, 180° auseinander, und `REG_70` schaltet um, welcher zu
  hören ist.
- **Generatoren auf null:** Beide laufen ab `REG_30` los, auch solange `REG_70` sie abschaltet. Steht in `REG_71`
  noch der letzte Ton von AFSK, stehen sie danach nicht 180° auseinander, und der erste Frame hat fast keinen Hub.
  Darum werden `REG_71` und `REG_72` vor dem Start gelöscht. Geprüft mit den Messbefehlen: mit `71` = `1000` oder `2000`
  vor `REG_30` kam keiner von 10 Frames an, mit gelöschten Registern nach 1200 Baud alle 34, darunter 12 erste. Dasselbe trifft
  vermutlich den ersten Frame nach dem Einschalten, der früher zweimal fehlte.
- **Flanken:** Der Generator übernimmt eine neue Verstärkung nur alle 39,4 µs, zu Zeitpunkten, die niemand kennt. Ein
  harter Wechsel käme bis zu 0,38 Bit zu spät, jedes Mal anders. Darum läuft jeder Wechsel über drei
  Zwischenwerte im Abstand von 13 µs: Der Chip greift dann etwa den Wert ab, der zu seinem Zeitpunkt passt.
- **Verstärkung des Empfängers:** Sie steht bei 9600 fest auf dem höchsten Wert (`REG_7E` = `B03E`). Sonst regelt der
  Chip nach dem Anfang eines Signals bis zu 25 ms lang nach, und jeder Schritt stört ein Bit.
- **Entscheider:** Der erste in `demod.c` ist auf Aufnahmen vom Signal eines anderen UV-K5 V3 abgestimmt. Die
  früheren hielten nach dem Rauschen oft an dessen Amplitude fest; Version 1.2 hat den Fehler noch. In den 2 Verlusten
  bei 50 ms war je ein einziges Bit falsch, knapp neben der Schwelle: Bestimmte Bitmuster kamen dort immer schwach an.
  Darum entscheidet jetzt ein eigener Filter (`OWN_DECIDE`), an 300 Aufnahmen angepasst und an 300 anderen geprüft; der Takt
  behält seinen. Der Pegel wird ohne die Rückkopplung gemessen, sonst hält sie sich nach dem Rauschen selbst.
  Nachgerechnet mit allen Aufnahmen und zugesetztem Rauschen:

  | Rauschen (Schritte des Wandlers) | verloren vorher | jetzt |
  |---|---|---|
  | 0 | 2 von 599 | 0 von 599 |
  | 5 | 13 von 1797 | 0 von 1797 |
  | 8 | 35 von 1797 | 3 von 1797 |
  | 14 | 326 von 1797 | 96 von 1797 |

- **Akkumessung:** Sie hielt die Abtastung alle 2 s für 70 µs an, manchmal mitten im Frame. Jetzt liegt sie zwischen
  zwei Abtastwerten.

Aufgezeichnet und verstellt wurde das alles mit den [Messbefehlen](PROTOKOLL.md#messbefehle).

Nicht gemessen sind der absolute Hub (die Skala von `FSK9k6 deviation` ist geschätzt), die Bandbreite, der Betrieb mit
anderen Gegenstationen und die Übertragung auf 2 m. Zu den Nebenaussendungen gibt es erste Werte, siehe
[Oberwellen](#oberwellen).

## Messwerte mit 1200 Baud

Gleicher Aufbau, AFSK 1200, 20 Bytes je Frame. Mit TXDELAY 10, 60, 80, 100, 150, 200 und 300 ms kamen je Richtung
50 von 50 Frames an (10 ms ist tatsächlich 54). Mit der fertigen Version 1.3 und 60 ms waren es in beiden
Richtungen zusammen 400 von 400, mit 250 Bytes 100 von 100.

- **Frequenznachführung:** Bis Version 1.2 war die AFC des Funkchips eingeschaltet (`REG_73`, Bit 4 schaltet sie ab).
  Ohne Signal läuft sie im Rauschen davon und kommt während eines Frames nicht zurück: Nach 2 s Pause ging der
  erste Frame 12 von 12 Mal verloren, ohne AFC keiner von 12. Gemessen mit abgeschraubter Antenne am Empfänger. Jetzt läuft
  sie nur noch beim Sprechfunk.
- **Ablage ohne AFC:** Mit 25 kHz Bandbreite kommen alle Frames noch bei 4 kHz neben der Frequenz an. Mit
  12,5 kHz auf beiden Seiten sind 2 kHz sicher, bei 3 kHz hängt es von der Richtung ab. Ein Empfänger auf 12,5 kHz und
  ein Sender auf 25 kHz verlieren schon bei 2 kHz Ablage Frames.
- **Filter:** Beide Töne kommen gleich laut an (Unterschied höchstens 0,4 dB), mit den Filtern für Sprache in
  `REG_2B` auf beiden Seiten. An einem schwachen Signal war kein anderer Wert von `REG_43` besser als
  `3028`; `7E2C` von FSK ist deutlich schlechter.
- **Verstärkung des Empfängers:** Fest eingestellt bringt sie hier nichts, sie regelt weiter selbst.

## Oberwellen

Ein Funkamateur hat ein UV-K5 V3 mit Version 1.6 am Spektrumanalysator gemessen, Abstand zur Grundwelle:

| | 2 m | 70 cm |
|---|---|---|
| 2. Harmonische | −45 dB | −45 dB |
| 3. Harmonische, AFSK 1200 | −51 dB | nicht gemessen |
| 3. Harmonische, FSK 9600 | −53 dB | nicht gemessen |

Laut derselben Quelle haben andere mit der Originalfirmware dasselbe gemessen. Die Werte sind vorläufig: Das passende
Dämpfungsglied fehlte, die Messung wird wiederholt. Die Sendeleistung ist nicht bekannt. Über die Bandbreite nah am Träger
sagen sie nichts.

## Messwerte des Squelch

Vom 24.12.2026, Version 1.4, dieselben zwei Geräte in FM mit 25 kHz. Bis Version 1.3 entschied nur der Pegel (−124 dBm bei Stufe
1 bis −92 dBm bei Stufe 9); im Rauschen dieses Hauses schloss er damit kaum.

| | Rauschen | Signal | zum Öffnen, 70 cm: Stufe 1 | Stufe 9 |
|---|---|---|---|---|
| Pegel (`REG_67`) | −104 bis −70 dBm | −57 bis −26 dBm | ab −113 dBm | ab −104,5 dBm |
| Rauschen (`REG_65`) | 47–65 | 8–9 | bis 45 | bis 20 |
| Störspitzen (`REG_63`) | 105–165 | 0 | bis 17 | bis 4 |

- **Ohne Signal** blieb er auf 438,100 und 145,500 MHz bei beiden Geräten auf allen Stufen von 1 bis 9 zu.
- **Mit Signal** (AFSK, 438,100 MHz, kleinste Leistung, je Stufe und Richtung ein Frame von 2 s) öffnete er nach 16 bis 80 ms,
  blieb ohne Aussetzer offen und war 20 bis 68 ms nach dem Ende wieder zu.

Nicht gemessen ist, ab welcher Feldstärke er bei einem schwachen Signal öffnet. Seit Version 1.5 schließt er mit der
längeren Verzögerung aus DualTachyons Treiber (`REG_4E` = `6Fxx` statt `6Cxx`); damit ist noch nicht gemessen.

## Kalibrierung sichern und zurückspielen

Die Kalibrierung gibt es nur für dieses eine Gerät. Ab Version 1.1 liest und schreibt UV Studio sie auch,
während diese Firmware läuft. Paxon vorher beenden oder den Port schließen, das Gerät normal einschalten und
anstecken.

Über das Programmierkabel geht es auch. UV Studio benutzt dort 38400 Baud: vorher im Menü `Baud rate` darauf stellen, danach
wieder auf 57600.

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
Senden). Auf 70 cm gingen AFSK 1200 und FSK 9600 in beide Richtungen (Messwerte mit
[9600](#messwerte-mit-9600-baud) und [1200 Baud](#messwerte-mit-1200-baud)). In FM ist der
[Squelch](#messwerte-des-squelch) geprüft; Senden in FM (mit CTCSS und Rufton) und das Setzen von 2 m aus Paxon
liefen bisher nur im Emulator. Reihenfolge, die am wenigsten riskiert:

1. Anzeige, Tasten, Akkuspannung (mit einem Messgerät vergleichen).
2. USB: Paxon mit Gerätetyp PR430 verbindet sich, setzt Frequenz und Modus.
3. Empfang AFSK 1200, dann FSK 9600.
4. Senden AFSK 1200 an einem Dummyload, `Power` auf `Minimum`; Frequenz, Hub (`AFSK1k2 level`) und Leistung
   messen.
5. Sprechfunk FM am Dummyload: Hub von Sprache, Rufton und CTCSS (üblich 0,3–0,7 kHz), Klang im Lautsprecher.
6. Modus `Soundmodem` am Dummyload: Frequenzgang und Hub beim Senden (`Soundmodem level`), Frequenzgang beim Empfang. Die
   Werte in `sound_setup` stammen vom BK4819.
7. Senden FSK 9600: [Hinweise](BEDIENUNG.md#senden-mit-9600-baud).
8. [Programmierkabel](BEDIENUNG.md#mit-dem-programmierkabel), USB-C abgezogen: `HOST` erscheint oben im Display, Empfang und
   Senden wie über USB. In FM darf der Sender nicht angehen, während Paxon läuft, und die PTT muss trotzdem gehen.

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
