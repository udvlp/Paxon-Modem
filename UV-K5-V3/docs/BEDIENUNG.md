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
| Squelch (FM) | 0–9 | Rauschsperre; 0: offen |
| CTCSS (FM) | Off, 67.0–254.1 Hz | Unterton beim Senden, 50 Töne |
| AFSK level | 10–127 | Hub beim Senden, 66 ab Werk |
| AFSK twist | −6 bis +6 dB | 2200 Hz gegenüber 1200 Hz |
| 9600 TX (test) | Off, PLL 1, PLL 2 | siehe unten |
| 9600 deviation | 1.0–4.0 kHz | Hub mit 9600, 2.4 ab Werk |
| Light | Off, 10 s, On | Beleuchtung |

Ablage und Lautsprecher lassen sich umstellen, ohne einen laufenden Empfang zu stören; Modus, Bandbreite
und Frequenz nicht.

## Sprechfunk über Relais

`Mode` auf FM, `Shift` wie am Relais, dazu was es zum Öffnen braucht:

- **CTCSS:** den Ton im Menü wählen; er wird bei jedem Sprechen mitgesendet. Beim Empfang wertet das
  Gerät keinen Ton aus, die Rauschsperre öffnet nach der Feldstärke. DCS gibt es nicht.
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
| `9600 FREQ` | Senden mit 9600 geht auf dieser Frequenz nicht, siehe unten |

Daten senden höchstens 30 s am Stück, dann folgt 1 s Pause. Beginnt in ihr jemand anderes, geht es
erst nach ihm weiter.

## Senden mit 9600 Baud ist ein Versuch

Moduliert wird der Funkchip sonst über den Mikrofoneingang. So sendet auch
[quansheng-packet](https://github.com/M0LTE/quansheng-packet) 9600 (älterer UV-K5): Ein Soundmodem auf dem
PC erzeugt das Signal, ein Kabel führt es als Audio zu, im Chip sind alle Filter überbrückt. Hier
kommen nur Daten über USB an, und eine Leitung vom Prozessor zum Mikrofoneingang ist beim V3 nicht
bekannt. Die Firmware verstellt deshalb je Bit die Frequenz des Synthesizers. Ob das am BK4829 ein
brauchbares Signal ergibt, **ist nicht erprobt**; darum ist es ab Werk aus. Zum Prüfen: Dummyload, kleinste Leistung, ein zweiter Empfänger mit
Spektrumsanzeige.

- **PLL 1** geht beim Wechsel erst auf die Mitte, dann aufs Ziel: schmaleres Signal.
- **PLL 2** springt direkt.

Die Frequenz steht im Funkchip in zwei Registern. Wo der Hub eine Grenze des oberen überschreitet, ginge
jeder Wechsel über eine Frequenz, die 655 kHz daneben liegt. Dort ist das Senden mit 9600 gesperrt: auf
431,225, 432,5375, 433,850, 435,8125, 437,125 und 438,4375 MHz, ab 3 kHz Hub auch auf 144,8375 und
145,4875 MHz. Es zählt die Sendefrequenz, also mit Ablage. Empfang und AFSK sind nicht betroffen.

Erst auf Sendung gehen, wenn Bandbreite und Nebenaussendungen in Ordnung sind.
