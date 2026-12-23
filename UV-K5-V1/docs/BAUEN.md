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

1. **EEPROM sichern**, solange die bisherige Firmware noch läuft: Darin liegt die Kalibrierung, die es nur
   für dieses eine Gerät gibt. Zum Beispiel mit [k5prog](https://github.com/sq5bpf/k5prog). Diese Firmware
   liest die Kalibrierung nur, die Sicherung geht mit ihr aber nicht mehr.
2. Gerät ausschalten, mit gedrückter PTT einschalten: Die Taschenlampe leuchtet, das Display bleibt leer.
   Kabel anstecken.
3. https://armel.github.io/uvtools/ öffnen und `uvk5v1-6pack.packed.bin` flashen.
4. Aus- und wieder einschalten: Das Hauptbild erscheint.

Zurück geht es auf demselben Weg mit der alten Firmware; der Bootloader bleibt unberührt.

## Der erste Test am Gerät

Nichts davon ist bisher am Gerät geprüft. Reihenfolge, die am wenigsten riskiert:

1. Anzeige, Tasten, Akkuspannung (mit einem Messgerät vergleichen).
2. Verbindung: Paxon mit Gerätetyp PR430 am COM-Port des Kabels, `HOST` erscheint oben im Display. Bleibt es
   aus, eine andere `Baud rate` probieren (nur mit Gerätetyp 6PACK): Der Teiler für 57600 ist aus dem
   der Originalfirmware für 38400 abgeleitet.
3. Empfang AFSK 1200, kurze und lange Frames. Beide Einstellungen von `AFSK RX` vergleichen.
4. Senden AFSK 1200 an einem Dummyload, `Power` auf `Minimum`; Frequenz, Hub (`AFSK level`) und Leistung
   messen.
5. FM am Dummyload: Hub von Sprache, Rufton, CTCSS und mit `Audio: Flat`.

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
- EEPROM: Kalibrierung `0x1E00`–`0x1FFF` wird nur gelesen; geschrieben wird allein `0x1D80`–`0x1DFF`, hinter
  dem, was quansheng-packet benutzt.
