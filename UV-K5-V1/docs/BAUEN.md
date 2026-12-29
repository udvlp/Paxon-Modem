# Bauen, testen, flashen

## Bauen

Die Werkzeuge sind die des V3: [TOOLCHAIN.md](../../UV-K5-V3/docs/TOOLCHAIN.md). Der Ordner `UV-K5-V3` muss
daneben liegen, von dort kommen HDLC, Protokoll und Schrift.

```powershell
./build.ps1
```

| Ergebnis in `build\firmware` | wofür |
|---|---|
| `uvk5v1-6pack.packed.bin` | Format des Herstellers (verschleiert, mit Version und Prüfsumme): **zum Flashen** |
| `uvk5v1-6pack.bin` | dasselbe unverpackt, für den Emulator |

## Testen

```powershell
./test.ps1
```

Das fertige Image läuft in einem Emulator (`tests/paxon/src/emu.c`): Prozessor, serielle Schnittstelle,
Display, EEPROM, Tasten und die Register des Funkchips. Paxons Treiber `Pr430` und `Sixpack` hängen an der
Schnittstelle, eine Gegenstation an der Antenne. `./test.ps1 sends_afsk` startet nur die Tests mit diesem
Namen, Displaybilder landen in `build\screens`.

Den FSK-Empfänger des Funkchips bildet der Emulator nach Datenblatt und Messungen anderer nach (freilaufender
Bittakt, Sync auf Rauschen). Die Dekodierraten der Tests sind darum **keine Vorhersage** für das Gerät.

Die gemeinsamen Module testet `../UV-K5-V3/test.ps1`; nach Änderungen an ihnen beide Skripte laufen lassen.

## Flashen

Nur für den **UV-K5 V1** (Prozessor DP32G030). Das Image des V3 läuft hier nicht und umgekehrt.

Nötig ist das Programmierkabel für die Kenwood-Buchse, dazu Chrome oder Edge. Über die USB-C-Buchse geht es
nicht.

1. **EEPROM sichern**, am besten solange die bisherige Firmware noch läuft: Darin liegt die Kalibrierung, die
   es nur für dieses eine Gerät gibt. Zum Beispiel mit [k5prog](https://github.com/sq5bpf/k5prog). Mit dieser
   Firmware geht es ab Version 1.2 [auch](#kalibrierung-sichern-und-zurückspielen).
2. Gerät ausschalten, mit gedrückter PTT einschalten: Die Taschenlampe leuchtet, das Display bleibt leer.
   Kabel anstecken.
3. https://armel.github.io/uvtools/ öffnen und `uvk5v1-6pack.packed.bin` flashen.
4. Aus- und wieder einschalten: Das Hauptbild erscheint.

Der Bootloader bleibt unberührt.

## Kalibrierung sichern und zurückspielen

Ab Version 1.2 geht beides, während diese Firmware läuft. Paxon vorher beenden oder den Port schließen, das
Gerät normal einschalten, Kabel anstecken.

**Mit UV Studio** (Chrome oder Edge), nur die Kalibrierung: Es benutzt 38400 Baud, darum vorher im Menü
`Baud rate` auf 38400 stellen und danach wieder auf 57600, sonst findet Paxon das Gerät nicht.

- Sichern: https://armel.github.io/uvstudio/#dump-calib. Heraus kommt `calibration.dat` mit 512 Bytes. UV Studio
  hält das Gerät dabei für ein UV-K1 oder UV-K5 V3.
- Zurückspielen: https://armel.github.io/uvstudio/#restore-calib, nur die Sicherung **desselben Geräts**.
  Währenddessen nicht ausschalten. Danach startet das Gerät neu.

**Mit k5prog** das ganze EEPROM sichern, ohne die Baudrate umzustellen:
`k5prog -r -s 57600 -p <Port> -f eeprom.raw`. Zurückspielen kann k5prog mit dieser Firmware nicht: Es schreibt
immer auch andere Bereiche, und die nimmt sie nicht an.

Geschrieben wird erst, wenn die ganze Kalibrierung angekommen ist und glaubwürdige Sendeleistungen enthält;
danach liest die Firmware alles zurück und vergleicht. Meldet UV Studio erst beim letzten Block einen Fehler,
hat sie die Datei abgelehnt oder das Schreiben ist misslungen. Dass eine Sicherung von einem anderen Gerät
stammt, erkennt sie nicht.

Bisher nur im Emulator geprüft, nicht mit diesen Programmen an einem echten Gerät.

## Zurück zur Originalfirmware

1. Die Originalfirmware laden. Ein Archiv ist
   [amnemonic/Quansheng_UV-K5_Firmware](https://github.com/amnemonic/Quansheng_UV-K5_Firmware/tree/main/firmware),
   Dateien `k5_v2.01.…_publish.bin`; die neueste dort für den UV-K5 ist 2.01.39. Offiziell gibt es sie bei
   [Quansheng](https://en.qsfj.com/support/downloads/3002).
2. Die **erste Ziffer der Version muss zum Bootloader passen**: 2 beim UV-K5, 3 beim UV-K5(8) und UV-K6, 4 beim
   UV-5R Plus. Sonst bricht das Flashprogramm ab. `7.…` ist für das V3 und `k5_py030…` für das V2, beide laufen
   hier nicht.
3. Wie beim [Flashen](#flashen) mit gedrückter PTT einschalten und die Datei mit
   https://armel.github.io/uvtools/ schreiben. Es nimmt die `_publish.bin`, wie sie ist.
4. Aus- und wieder einschalten.

Kalibrierung, Kanäle und Einstellungen liegen im EEPROM und bleiben stehen: Diese Firmware schreibt dort sonst
nur `0x1D80` bis `0x1DFF`, und das benutzt die Originalfirmware nach den bekannten
[Beschreibungen](https://github.com/sq5bpf/uvk5-reverse-engineering) nicht.

Der Weg ist hier nicht an einem Gerät ausprobiert.

## Der erste Test am Gerät

Nichts davon ist bisher am Gerät geprüft. Reihenfolge, die am wenigsten riskiert:

1. Anzeige, Tasten, Akkuspannung (mit einem Messgerät vergleichen).
2. Verbindung: Paxon mit Gerätetyp PR430 am COM-Port des Kabels, `HOST` erscheint oben im Display. Bleibt es
   aus, eine andere `Baud rate` probieren (nur mit Gerätetyp 6PACK): Der Teiler für 57600 ist aus dem
   der Originalfirmware für 38400 abgeleitet.
3. Empfang AFSK 1200, kurze und lange Frames, auch nach einigen Sekunden Pause. Beide Einstellungen von `AFSK1k2 RX`
   vergleichen.
4. Senden AFSK 1200 an einem Dummyload, `Power` auf `Minimum`; Frequenz, Hub (`AFSK1k2 level`) und Leistung
   messen.
5. Squelch in FM: ohne Signal auf allen Stufen von 1 bis 9 zu, mit Signal offen.
6. FM am Dummyload: Hub von Sprache, Rufton, CTCSS und im Modus `Soundmodem`.

**Frequenznachführung:** Seit Version 1.4 ist die AFC des Funkchips (`REG_73`, Bit 4 schaltet sie ab) mit AFSK aus, in FM
an. Beim [V3](../../UV-K5-V3/docs/BAUEN.md#messwerte-mit-1200-baud) (BK4829) lief sie im Rauschen davon und kostete den
ersten Frame nach einer Pause; ob der BK4819 das auch tut, ist nicht gemessen. Im Modus `Soundmodem` bleibt sie an wie bei
quansheng-packet.

Der Empfang ist der unsicherste Punkt. Andere haben mit dem FSK-Empfänger dieser Chipfamilie gemessen: mit
einer Abtastung je Bit kam nur ein kleiner Teil der Frames an, mit zwei (Voreinstellung hier) 5 bis 7 von 10
([Open-UV5R-Mini, PR 175](https://github.com/MegaTheLEGEND/Open-UV5R-Mini/pull/175), verwandter Chip in einem
anderen Gerät). Das waren kurze Testframes von etwa 30 Bytes; lange Frames dürften deutlich schlechter
durchkommen.

Die falschen Bits entstehen im Funkchip, ein besserer Dekoder für AX.25 holt aus seinen Daten nicht mehr
heraus. Was hilft, ist **FX.25** beim Sender: Es hängt Prüfbytes an, mit denen die Firmware falsche Bytes
korrigiert, und bleibt für Stationen ohne FX.25 lesbar. An Bitfolgen, die andere von einem echten Chip
aufgezeichnet haben (dieselben kurzen Testframes, zwei Sender, 20 Frames), findet der Code dieser Firmware
ohne FX.25 10 Frames, mit FX.25 14. Mehr als 239 Bytes (mit FCS und Stopfbits) passen in keinen Block, solche
Frames gehen als normales AX.25 hinaus.

## Speicher

- Flash ab 0, 60 KB; der Bootloader liegt dahinter. RAM 16 KB.
- EEPROM: geschrieben wird `0x1D80`–`0x1DFF`, hinter dem, was quansheng-packet benutzt. Die Kalibrierung
  `0x1E00`–`0x1FFF` wird gelesen und nur beim [Zurückspielen](#kalibrierung-sichern-und-zurückspielen)
  geschrieben.
