# Bedienung

## In Paxon NT

Das Gerät mit einem **USB-A-auf-USB-C-Datenkabel** anschließen. Hat der Rechner nur USB-C-Buchsen,
gehört ein Hub oder Adapter mit USB-A-Buchse dazwischen: Direkt mit einem Kabel von C auf C sah
Windows das Gerät nicht, es erschien kein Port. Vermutlich fehlen ihm die Widerstände, an denen eine
USB-C-Buchse ein angestecktes Gerät erkennt. Hat der Rechner es erkannt, steht oben im Display `USB`.

Dann in Paxon einen Port auf der neuen COM-Schnittstelle anlegen:

- Gerätetyp **PR430**: Frequenz, Ablage, Modus und Leistung stellt Paxon ein, S-Meter und
  Pegel kommen zurück.
- Gerätetyp **6PACK**: nur Daten; Frequenz und Modus am Gerät einstellen.

Eine in Paxon eingetragene Frequenz gilt: Wird sie am Gerät verstellt, setzt Paxon sie wieder. Wer am
Gerät abstimmen will, lässt das Feld leer.

**2 m** setzt und zeigt Paxon erst in der Version nach 4.0.4045. Mit älteren Versionen das Feld leer
lassen und die Frequenz am Gerät eintippen; Paxon zeigt dann keine an
([warum](PROTOKOLL.md#kommandos)).

### Mit dem Programmierkabel

Statt über USB-C geht alles auch über das **Programmierkabel** (USB-seriell auf Kenwood-Stecker), mit denselben beiden
Gerätetypen, auf dem COM-Port des Kabels. Einzustellen ist am Gerät nichts: Es antwortet dort, wo der PC sich meldet.

- **PR430** öffnet Paxon immer mit 57600 Baud, das ist die Voreinstellung. Bei **6PACK** die Baudrate in Paxon und im
  Menü (`Baud rate`) gleich einstellen.
- USB-C geht vor: Solange dort ein Programm den Port offen hat, zählt das Programmierkabel nicht. Zum Laden darf das
  USB-C-Kabel stecken.
- **FSK 9600:** Den genauen Sendetakt misst das Gerät am USB. Darum einmal mit USB-C an einen Rechner anschließen,
  15 Sekunden genügen; der Wert bleibt gespeichert. Ohne ihn liegt der Takt bis 1 % daneben, und bei der
  Gegenstation gehen Frames verloren. Die Baudrate auf 57600 oder 38400 lassen, langsamer als der Funk darf sie nicht sein.
- Die Datenleitung vom PC liegt vermutlich wie beim V1 auf demselben Kontakt wie die PTT einer Sprechgarnitur. In den Datenmodi zählt die PTT
  nicht; in FM und mit `Soundmodem` gilt sie erst als gedrückt, wenn die Leitung länger als ein Zeichen unten ist. Wer sie
  dort drückt, unterbricht die Daten vom PC.

An einem echten Gerät läuft das Programmierkabel mit Paxon grundsätzlich; beim Senden kann es durch
[Einstrahlung](#ferrit-und-antenne) ausfallen.

### Ferrit und Antenne

Weil der Rechner beim Senden über das USB-Kabel an der Antenne hängt, gehört ein Ferrit ans Kabel;
eine abgesetzte Antenne ist besser als die aufgesteckte.

Strahlt das Signal beim Senden ins Kabel ein, kann die Verbindung zum PC abbrechen. So sah es an einem Raspberry Pi mit
Programmierkabel aus: Der USB-Hub schaltete den Wandler im Kabel (CH340) in anderthalb Minuten
fünfmal ab, und Paxon öffnete den Port jedes Mal neu. Unter Linux steht das im Kernel-Protokoll (`journalctl -k`):

```
usb 1-1.3-port4: disabled by hub (EMI?), re-enabling...
```

Dagegen hilft:

- die Antenne absetzen, weg von Kabel, Hub und Rechner
- Ferrite an beide Enden des Kabels, mit mehreren Windungen
- den Wandler direkt an den Rechner stecken, ohne Hub dazwischen
- mit weniger Leistung senden

Ob es die Einstrahlung ist, zeigt ein Versuch mit Dummyload oder kleinster Leistung: Dann bleiben die Abbrüche aus.

### Schlechter Empfang durch das USB-Kabel

Über das Kabel kommen Störungen ins Gerät, die schwache Signale zudecken. Im Projekt von F4HWN hat das
[jemand gemessen](https://github.com/armel/uv-k1-k5v3-firmware-custom/issues/861), an einem UV-K5 V3 auf 2 m im Freien, mit
einem Smartphone statt eines PCs und mit der Firmware von F4HWN. Ohne Kabel lag das Rauschen bei −139 dBm:

| Ursache | Rauschen |
|---|---|
| Laden über das Kabel | etwa −92 dBm |
| der Rechner wartet ständig auf Daten, wie Paxon | −83 dBm, mit Ferriten −115 dBm |
| nur das Kabel | etwa 13 dB mehr |

Mit dieser Firmware ist es noch nicht gemessen. Zum Prüfen `FM voice` einstellen und die Feldstärke unten im Display ohne
Signal ablesen, einmal mit und einmal ohne Kabel. Steigt sie mit Kabel deutlich, helfen:

- Ferrite an beiden Enden des Kabels
- ein Datenkabel ohne 5-V-Ader, dann lädt der Rechner das Gerät nicht (dort liefen die Daten auch so)
- eine abgesetzte Antenne, weit weg von Rechner und Kabel
- vielleicht das [Programmierkabel](#mit-dem-programmierkabel) statt USB-C; ob es weniger stört, ist nicht gemessen

## Anzeige

Die Texte auf dem Display sind englisch.

| Zeile | Inhalt |
|---|---|
| oben | Modus, Verbindung (`USB`: angesteckt und der PC wach, `HOST`: Paxon läuft, an USB-C oder am Programmierkabel), Akkuspannung |
| darunter | `Paxon-Modem` und die Version der Firmware; bei Tastensperre `LOCKED` statt der Version |
| groß | Empfangsfrequenz in MHz, daneben Ablage und Leistung (MIN, LOW, MID, HIGH) |
| Mitte | `SENDING` (sendet), `CALL TONE` (Rufton) oder mit `TX OFF:`, warum der Sender gesperrt ist; sonst `LOST`, wenn seit dem Einschalten Frames verloren gingen (TX: nicht gesendet, RX: nicht zum PC gekommen oder Empfangspuffer übergelaufen) |
| unter der Mitte | Zahl der empfangenen und gesendeten Frames, die letzten Rufzeichen; bei FM der CTCSS-Ton |
| unten | Feldstärke in dBm, `RX` bei Signal |

LED grün: Signal. LED rot: Sender an.

## Tasten

| Taste | Wirkung |
|---|---|
| Ziffern | Frequenz eintippen (7 Stellen, `4383000` = 438,3000 MHz); MENU ergänzt Nullen, EXIT löscht |
| auf/ab | 12,5 kHz |
| MENU | Menü; darin auf/ab wählen, MENU ändern, EXIT zurück |
| F lang | Tastensperre ein/aus |
| Seitentaste 1 (oben) | öffnet den Squelch, solange sie gedrückt ist; mit AFSK und FSK schaltet sie so lange den Lautsprecher ein |
| Seitentaste 2 (unten) | Taschenlampe ein/aus |
| PTT | sendet, nur in den Modi FM (Sprache) und Soundmodem |
| PTT und eine Seitentaste | nur in FM: sendet den Rufton 1750 Hz statt der Sprache, solange beide gedrückt sind |

## Menü

| Punkt | Werte | Bemerkung |
|---|---|---|
| Mode | AFSK 1200, FSK 9600, FM voice, Soundmodem | Modus; `FM voice` ist Sprechfunk, `Soundmodem` [Audio ohne Filter](#andere-betriebsarten-mit-soundmodem) |
| Power | Minimum, Low, Medium, High | Sendeleistung |
| Bandwidth | 25, 12.5 kHz | Bandbreite; gilt nicht für FSK 9600 |
| Shift | 0, ±0.6, ±1.6, ±7.6, −9.4 MHz | Ablage |
| Speaker | Off, On | Lautsprecher: Mithören der Daten |
| Squelch (FM) | 0–9 | Rauschsperre nach Pegel und Rauschen, mit den Schwellen der Werkskalibrierung wie in der Originalfirmware; 0: offen |
| CTCSS (FM) | Off, 67.0–254.1 Hz | Unterton beim Senden, 50 Töne |
| Soundmodem level | 1–40 | Hub beim Senden mit `Soundmodem`, 0,75 dB je Stufe, 16 ab Werk |
| AFSK1k2 level | 10–127 | Hub beim Senden, 66 ab Werk |
| AFSK1k2 twist | −6 bis +6 dB | 2200 Hz gegenüber 1200 Hz |
| FSK9k6 deviation | 1.0–4.0 kHz | Hub mit 9600, 2.4 ab Werk, [siehe unten](#senden-mit-9600-baud) |
| Baud rate | 57600, 38400, 19200, 9600 | [Programmierkabel](#mit-dem-programmierkabel); gilt, sobald der Punkt verlassen wird |
| Light | Off, 10 s, On | Beleuchtung |

Ablage und Lautsprecher lassen sich umstellen, ohne einen laufenden Empfang zu stören; Modus, Bandbreite
und Frequenz nicht.

## Sprechfunk über Relais

`Mode` auf `FM voice`, `Shift` wie am Relais, dazu was es zum Öffnen braucht:

- **CTCSS:** den Ton im Menü wählen; er wird bei jedem Sprechen mitgesendet. Beim Empfang wertet das
  Gerät keinen Ton aus, die Rauschsperre öffnet nach Pegel und Rauschen. DCS gibt es nicht.
- **1750 Hz:** PTT drücken, dazu etwa eine Sekunde eine der beiden Seitentasten halten, dann sprechen. Das Mikrofon
  ist so lange aus. Die Tastensperre sperrt den Rufton, nicht die PTT.

Nach 3 Minuten endet eine Aussendung; weiter geht es erst, wenn die PTT losgelassen war.

## Andere Betriebsarten mit Soundmodem

Im Modus `Soundmodem` ist das Gerät nur Sender und Empfänger, das Modem läuft am PC. Der Weg vom Mikrofoneingang zum
Sender und vom Empfänger zum Lautsprecherausgang ist dann möglichst flach: ohne Hoch- und Tiefpass, ohne Pre- und
De-Emphasis, ohne Regelung des Mikrofons, mit fester Verstärkung des Empfängers. Der Lautsprecher bleibt immer offen,
CTCSS und Rufton gibt es nicht. LED und `RX` zeigen weiter, was der Squelch erkennt.

Nötig ist ein Audio-Interface mit PTT an der Kenwood-Buchse; über das USB-Kabel geht kein Audio.

1. Am Gerät `Mode` auf `Soundmodem`, `Bandwidth` nach Betriebsart (9600 Baud: 25 kHz), Frequenz eintippen.
2. In Paxon einen Port mit dem Soundmodem auf der Soundkarte des Interfaces anlegen, dazu dessen PTT.
3. Empfangspegel mit dem Lautstärkeknopf einstellen.
4. Sendepegel am PC knapp unter Vollaussteuerung, den Hub mit `Soundmodem level` einstellen und **messen**.

Für Paxons Gerätetyp PR430 heißt der Modus FM. Stellt Paxon FM ein, bleibt `Soundmodem` erhalten; AFSK oder FSK beenden ihn.
Frames vom PC über das USB-Kabel sendet das Gerät in diesem Modus nicht. Nach 3 Minuten endet eine Aussendung wie in FM.

Der Modus lief bisher nur im Emulator. Die Empfangswerte sind die von FSK 9600 und dort am Gerät gemessen, die für das
Senden stammen vom älteren Funkchip BK4819: Hub und Frequenzgang im V3 kennt noch niemand.

## Speichern

Einstellungen werden 3 s nach der letzten Änderung gespeichert, wenn gerade weder gesendet noch ein
Datensignal empfangen wird. In FM und mit `Soundmodem` stört ein offener Squelch dabei nicht.
Wird das Gerät genau dabei ausgeschaltet, gelten die vorigen Einstellungen.

## Wann der Sender gesperrt ist

| Anzeige | Grund |
|---|---|
| `BAND` | Sendefrequenz nicht in 144–146 oder 430–440 MHz (10 kHz Abstand zum Rand) |
| `CALIBR.` | keine brauchbare Werkskalibrierung der Leistung im Gerät |
| `LOW BATT.`, `VOLTAGE` | unter 6,3 V, über 8,9 V |

Daten senden höchstens 30 s am Stück, dann folgt 1 s Pause. Beginnt in ihr jemand anderes, geht es
erst nach ihm weiter.

## Senden mit 9600 Baud

Die beiden Tongeneratoren des Funkchips stehen dabei still, 180° auseinander, und jeder
Wechsel der Leitung schaltet um, welcher zu hören ist. Frames zwischen zwei UV-K5 V3 kommen damit in beide Richtungen an
([Messwerte](BAUEN.md#messwerte-mit-9600-baud)).

Hub und Bandbreite hat noch niemand gemessen. Die Skala von `FSK9k6 deviation` ist geschätzt. Bei den Oberwellen liegt nach
einer ersten, vorläufigen Messung die 2. Harmonische 45 dB unter der Grundwelle, die 3. auf 2 m mit FSK 9600 53 dB
([Messwerte](BAUEN.md#oberwellen)).

**TXDELAY:** Zwischen zwei UV-K5 V3 mit Version 1.3 genügen 60 ms, bei 9600 wie bei 1200 Baud. Andere Gegenstationen
können mehr brauchen. Kürzer als 38 ms (1200 Baud: 54 ms) wird es nie: So lange brauchen Sender und erste Flags.

Bis Version 1.5 war das Senden mit 9600 ab Werk gesperrt und wurde im Menü mit `9600 TX` freigegeben. Den Punkt gibt es
nicht mehr, auch ein gespeichertes `Off` gilt nicht mehr.

Erst auf Sendung gehen, wenn Bandbreite und Nebenaussendungen in Ordnung sind.
