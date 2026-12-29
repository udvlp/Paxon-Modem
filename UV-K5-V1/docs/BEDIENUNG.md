# Bedienung

Hier steht, was anders ist als beim V3. Anzeige, Tasten, Speichern, Sprechfunk und die Gründe, aus denen der
Sender gesperrt ist, sind gleich: [Bedienung des V3](../../UV-K5-V3/docs/BEDIENUNG.md).

## In Paxon NT

Das Gerät mit dem **Programmierkabel** (USB-seriell auf Kenwood-Stecker) anschließen. Die USB-C-Buchse lädt
nur. In Paxon einen Port auf dem COM-Port des Kabels anlegen:

- Gerätetyp **PR430**: Paxon öffnet ihn immer mit 57600 Baud, das ist hier die Voreinstellung. Modus
  **AFSK 1200** wählen; verlangt Paxon FSK 9600, bleibt das Gerät bei AFSK.
- Gerätetyp **6PACK**: nur Daten; Baudrate in Paxon und im Menü gleich einstellen.

**2 m** setzt und zeigt Paxon wie beim V3 erst in der Version nach 4.0.4045.

Zum Kabel:

- Die Datenleitung vom PC liegt auf demselben Kontakt wie die PTT einer Sprechgarnitur. In den Datenmodi
  zählt die PTT nicht; in FM gilt sie erst als gedrückt, wenn die Leitung länger als ein Zeichen unten ist.
- Wer in FM die PTT drückt, unterbricht damit die Daten vom PC.
- Es gibt keinen Handshake. Schickt der PC mehr, als in die Warteschlange (8 KB) passt, meldet das Gerät
  die übrigen Frames als nicht gesendet (`LOST TX`).
- HF auf dem Kabel stört leicht: Ferrit ans Kabel, abgesetzte Antenne.
- Beim Senden nicht laden. quansheng-packet hat dabei starke Störungen auf dem Signal gemessen.

## Anzeige

Oben steht `HOST`, sobald Paxon läuft; ein `USB` gibt es nicht.

## Menü

| Punkt | Werte | Bemerkung |
|---|---|---|
| Mode | AFSK 1200, FM voice, Soundmodem | Modus; `FM voice` ist Sprechfunk, `Soundmodem` Audio ohne Filter mit immer offener Rauschsperre für ein [Modem am PC](#9600-baud-mit-soundmodem) |
| Power | Minimum, Low, Medium, High | Sendeleistung |
| Bandwidth | 25, 12.5 kHz | Bandbreite |
| Shift | 0, ±0.6, ±1.6, ±7.6, −9.4 MHz | Ablage |
| Speaker | Off, On | Lautsprecher: Mithören der Daten |
| Squelch (FM) | 0–9 | Rauschsperre nach Pegel und Rauschen, mit den Schwellen der Werkskalibrierung wie in der Originalfirmware; 0: offen |
| CTCSS (FM) | Off, 67.0–254.1 Hz | Unterton beim Senden |
| Soundmodem level | 1–40 | Hub mit `Soundmodem`, 0,75 dB je Stufe, 16 ab Werk |
| AFSK1k2 level | 10–127 | Hub beim Senden, 66 ab Werk |
| AFSK1k2 twist | −6 bis +6 dB | 2200 Hz gegenüber 1200 Hz |
| AFSK1k2 RX | 2 samples, 1 sample | Abtastungen je Bit im Funkchip; `1 sample` nur zum Vergleich |
| Baud rate | 57600, 38400, 19200, 9600 | serielle Schnittstelle; gilt, sobald der Punkt verlassen wird |
| Light | Off, 10 s, On | Beleuchtung |

## 9600 Baud mit Soundmodem

FSK 9600 geht nur mit einem Modem am PC, nach dem Vorbild von
[quansheng-packet](https://github.com/M0LTE/quansheng-packet). Das ist ein anderer Betrieb als oben: Statt des
Programmierkabels verbindet ein Audio-Interface mit PTT das Gerät mit dem PC, und Paxon steuert das Gerät
nicht.

1. Am Gerät `Mode` auf `Soundmodem`, `Bandwidth` auf 25 kHz, Frequenz eintippen.
2. In Paxon einen Port mit dem Soundmodem auf der Soundkarte des Interfaces anlegen, dazu dessen PTT.
3. Empfangspegel mit dem Lautstärkeknopf einstellen.
4. Sendepegel am PC knapp unter Vollaussteuerung, den Hub mit `Soundmodem level` einstellen und messen.

Genauso gehen andere Betriebsarten, die Paxons Soundmodem kann. CTCSS und Rufton gibt es in diesem Modus nicht. Für Paxons
Gerätetyp PR430 heißt er FM. Bis Version 1.6 war er eine Einstellung von FM (`Audio (FM)`: `Flat`); wer sie benutzt hat,
findet das Gerät nach dem Flashen im Modus `Soundmodem`.

## Unterschiede im Protokoll

Gegenüber der [Beschreibung des V3](../../UV-K5-V3/docs/PROTOKOLL.md):

| | V1 |
|---|---|
| Anschluss | 8N1, 57600 Baud (einstellbar), kein Handshake |
| volle Warteschlange | bremst nicht: Was in die 8192 Bytes nicht passt, wird sofort mit `48 A0` gemeldet |
| `02` Modus | `80` (FSK 9600) wird nicht übernommen, die Antwort nennt den geltenden Modus |
| `10` Zustand | Pegel immer 0, der Prozessor sieht das Audio nicht |
| `21` Version | `UV-K5-V1 6PACK 1.8` |
| `70`–`76` Messbefehle | gibt es nicht |
