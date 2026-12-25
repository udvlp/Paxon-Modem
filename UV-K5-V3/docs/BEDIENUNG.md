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

Weil der Rechner beim Senden über das USB-Kabel an der Antenne hängt, gehört ein Ferrit ans Kabel;
eine abgesetzte Antenne ist besser als die aufgesteckte.

## Anzeige

Die Texte auf dem Display sind englisch.

| Zeile | Inhalt |
|---|---|
| oben | Modus, Verbindung (`USB`: angesteckt und der PC wach, `HOST`: Paxon läuft), Akkuspannung |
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
| Seitentaste 1 | Lautsprecher ein/aus |
| Seitentaste 2 | sendet den Rufton 1750 Hz, solange sie gedrückt ist, nur im Modus FM |
| PTT | sendet Sprache, nur im Modus FM |

## Menü

| Punkt | Werte | Bemerkung |
|---|---|---|
| Mode | AFSK 1200, FSK 9600, FM | Modus |
| Power | Minimum, Low, Medium, High | Sendeleistung |
| Bandwidth | 25, 12.5 kHz | Bandbreite; gilt für AFSK und FM |
| Shift | 0, ±0.6, ±1.6, ±7.6, −9.4 MHz | Ablage |
| Speaker | Off, On | Lautsprecher: Mithören der Daten |
| Squelch (FM) | 0–9 | Rauschsperre nach Pegel und Rauschen, mit den Schwellen der Werkskalibrierung wie in der Originalfirmware; 0: offen |
| CTCSS (FM) | Off, 67.0–254.1 Hz | Unterton beim Senden, 50 Töne |
| AFSK level | 10–127 | Hub beim Senden, 66 ab Werk |
| AFSK twist | −6 bis +6 dB | 2200 Hz gegenüber 1200 Hz |
| 9600 TX | Off, On | Senden mit 9600, ab Werk aus, [siehe unten](#senden-mit-9600-baud) |
| 9600 deviation | 1.0–4.0 kHz | Hub mit 9600, 2.4 ab Werk |
| Light | Off, 10 s, On | Beleuchtung |

Ablage und Lautsprecher lassen sich umstellen, ohne einen laufenden Empfang zu stören; Modus, Bandbreite
und Frequenz nicht.

## Sprechfunk über Relais

`Mode` auf FM, `Shift` wie am Relais, dazu was es zum Öffnen braucht:

- **CTCSS:** den Ton im Menü wählen; er wird bei jedem Sprechen mitgesendet. Beim Empfang wertet das
  Gerät keinen Ton aus, die Rauschsperre öffnet nach Pegel und Rauschen. DCS gibt es nicht.
- **1750 Hz:** Seitentaste 2 etwa eine Sekunde halten, dann mit der PTT sprechen. Geht auch, während die
  PTT gedrückt ist; das Mikrofon ist so lange aus. Die Tastensperre sperrt den Rufton, nicht die PTT.

Nach 3 Minuten endet eine Aussendung; weiter geht es erst, wenn die Tasten losgelassen waren.

## Speichern

Einstellungen werden 3 s nach der letzten Änderung gespeichert, wenn gerade weder gesendet noch ein
Datensignal empfangen wird. In FM stört ein offener Squelch dabei nicht.
Wird das Gerät genau dabei ausgeschaltet, gelten die vorigen Einstellungen.

## Wann der Sender gesperrt ist

| Anzeige | Grund |
|---|---|
| `BAND` | Sendefrequenz nicht in 144–146 oder 430–440 MHz (10 kHz Abstand zum Rand) |
| `CALIBR.` | keine brauchbare Werkskalibrierung der Leistung im Gerät |
| `LOW BATT.`, `VOLTAGE` | unter 6,3 V, über 8,9 V |
| `9600` | Senden mit 9600 ist ausgeschaltet (Voreinstellung) |

Daten senden höchstens 30 s am Stück, dann folgt 1 s Pause. Beginnt in ihr jemand anderes, geht es
erst nach ihm weiter.

## Senden mit 9600 Baud

`9600 TX` auf `On` stellen. Die beiden Tongeneratoren des Funkchips stehen dann still, 180° auseinander, und jeder
Wechsel der Leitung schaltet um, welcher zu hören ist. Frames zwischen zwei UV-K5 V3 kommen damit in beide Richtungen an
([Messwerte](BAUEN.md#messwerte-mit-9600-baud)).

Ab Werk ist es aus, weil Hub, Bandbreite und Nebenaussendungen noch niemand gemessen hat. Die Skala von
`9600 deviation` ist geschätzt.

**TXDELAY:** Zwischen zwei UV-K5 V3 mit Version 1.3 genügen 60 ms, bei 9600 wie bei 1200 Baud. Andere Gegenstationen
können mehr brauchen. Kürzer als 38 ms (1200 Baud: 54 ms) wird es nie: So lange brauchen Sender und erste Flags.

Bis Version 1.2 gab es hier `PLL 1` und `PLL 2`. Beide konnten nur einen Träger senden, denn der Funkchip übernimmt eine
neue Frequenz erst, wenn der Sendezweig neu gestartet wird. War einer davon gewählt, steht `9600 TX` jetzt auf `On`.

Erst auf Sendung gehen, wenn Bandbreite und Nebenaussendungen in Ordnung sind.
