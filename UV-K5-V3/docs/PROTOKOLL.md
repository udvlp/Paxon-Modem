# Protokoll am USB-Anschluss

Die Firmware spricht 6PACK mit den Erweiterungen des PR430, so wie Paxon NT sie benutzt. Dieselbe
Firmware bedient beide Gerätetypen von Paxon: **PR430** (mit Fernsteuerung) und **6PACK** (ohne).

Der Anschluss ist eine virtuelle serielle Schnittstelle (USB CDC, VID 36B7, PID FFFF); die
eingestellte Geschwindigkeit ist ohne Bedeutung.

## Einzelne Bytes

| Byte | Richtung | Bedeutung |
|---|---|---|
| `E8` | vom PC | Abgleich, alle 100 ms; Antwort `E9` (ein TNC) |
| `E0` | vom PC | Kalibrierung: 15 s Dauersignal; Antwort `E0` am Ende. Zählt nur zusammen mit dem nächsten `E8`, siehe unten |
| `80` + Bits | zum PC | Zustand, mindestens alle 500 ms: `08` DCD, `10` ein Frame folgt, `20` ein Frame ist gesendet |
| `48` | zum PC | ein Frame konnte nicht gesendet werden; danach `A0`, damit er nicht als offen zählt |
| `58` | zum PC | ein empfangener Frame ging verloren (USB-Puffer voll) |

LED-Bytes und andere Prioritätsbytes vom PC werden angenommen und nicht ausgewertet (LED-Bytes nur nach
`E0`). Während des Sendens ist DCD aus.

`E0` schaltet den Sender ein, und auf einer seriellen Leitung wird schon durch ein falsches Bit aus `E8` oder
einem LED-Byte ein `E0`. Darum startet das Dauersignal erst, wenn der PC im gewohnten Takt weitermacht:

- `E0 E8` direkt hintereinander, höchstens 500 ms nach dem vorigen `E8` (Gerätetyp PR430), oder
- `E0`, dann das LED-Byte für TNC 0 und direkt dahinter `E8`, höchstens 1,5 s nach dem vorigen `E8`
  (Gerätetyp 6PACK).

„Direkt“ heißt innerhalb von 10 ms. Jedes andere Byte dazwischen verwirft das `E0`. Beim Gerätetyp 6PACK sieht
ein `E0`, das zwischen zwei Takten aus dem Nichts kommt, genauso aus wie ein echtes und startet weiterhin.

## Frames

`40`, 6PACK-kodierte Daten (3 Bytes in 4 Zeichen zu 6 Bit), `40`. Nur TNC 0. Die dekodierten Daten:
ein Kopfbyte, der Inhalt, eine Prüfsumme (Summe aller Bytes einschließlich Prüfsumme = `FF`).

| Kopfbyte vom PC | Inhalt |
|---|---|
| `00`–`FB` | AX.25-Frame ohne FCS, 15 bis 398 Bytes; das Kopfbyte ist TXDELAY in 10 ms |
| `FE` | Kommando |

Zum PC hat ein AX.25-Frame das Kopfbyte `00`, eine Antwort `FE`.

Die Sendewarteschlange fasst 4096 Bytes. Ist sie voll, nimmt das Gerät keine Bytes mehr an (USB
bremst den PC). Paxon hält den Port für defekt, wenn es nach 10 s nicht alles losgeworden ist, egal wie
viele Frames das sind. Deshalb zählt die Zeit ab dem ersten Byte, das warten musste, bis 30 ms lang
nichts mehr kommt: Nach 9 s wird jeder Frame, für den kein Platz ist, verworfen und mit `48 A0` gemeldet.
Ist der Sender gesperrt, werden alle wartenden Frames sofort so gemeldet.

Während des Staus steckt auch der Abgleich `E8` fest. Damit der PC das Gerät nicht für verschwunden hält
(Paxon: nach 4 s), schickt es dann jede Sekunde von sich aus `E9`, sofern vorher ein `E8` kam.

## Kommandos

Alle Zahlen mit dem höchsten Byte zuerst.

| Kommando | Inhalt | Antwort |
|---|---|---|
| `01` Frequenz | leer: Frage; sonst Kanal (16 Bit: 12,5-kHz-Schritte ab 400 MHz), Ablage (Byte mit Vorzeichen, 100 kHz) | dieselbe Form; **keine unter 400 MHz** und wenn Frequenz oder Ablage nicht ins Raster passt (z. B. 438,305 MHz) |
| `02` Modus | leer: Frage; sonst `80` FSK 9600, `81` AFSK 1200, `10` FM | `02`, Modus |
| `03` Leistung | ein Byte | keine |
| `10` Zustand | – | ungefragt alle 500 ms: S-Wert 0–63 (−125 bis −50 dBm), Mitte `80`, Pegel |
| `20` Frequenz in Hz | leer: Frage; sonst Empfang (32 Bit, Hz), Ablage (32 Bit mit Vorzeichen, Hz) | dieselbe Form |
| `21` Version | – | Text, `UV-K5-V3 6PACK 1.2` |

`20` und `21` sind **eigene Erweiterungen**, die der PR430 nicht kennt: Das Kommando `01` kann 2 m
nicht ausdrücken. Paxon NT benutzt `20` in der Version **nach 4.0.4045**: Es fragt damit, wenn in den
Einstellungen eine Frequenz auf 2 m steht oder `01` zweimal ohne Antwort blieb, abwechselnd mit `01`.
Kommt eine Antwort, fragt und setzt es nur noch mit `20`. Ein echter PR430 beantwortet `01` immer und
bekommt `20` sonst nicht zu sehen. `21` benutzt Paxon nicht.

Bis 4.0.4045 fragt Paxon nur `01`: Für eine Frequenz auf 2 m zeigt es keine an und setzt auch keine;
empfangen und gesendet wird trotzdem.

Den Zustand (`10`) und Änderungen am Gerät meldet die Firmware nur, wenn in den letzten 5 s ein
Kommando kam. Ein normaler 6PACK-Treiber sieht die Erweiterungen so nie.

Leistung: `00`–`07` minimal (4/25 des kleinen Werts), `08`–`1F` klein, `20`–`9F` mittel, ab `A0` groß,
jeweils aus der Werkskalibrierung des Geräts.

## Kalibrierung sichern und zurückspielen

Am selben Anschluss antwortet die Firmware den Programmen, mit denen man die Kalibrierung eines Quansheng
sichert und zurückspielt (UV Studio, k5prog). Ihre Pakete beginnen mit `AB CD`; das kommt in 6PACK nicht vor.
Format: `AB CD`, Länge (16 Bit), Nachricht, CRC-16/XMODEM darüber, `DC BA`; Nachricht und CRC sind mit einer
festen Tabelle XOR-verknüpft (`src/modem/backup.c`). Hier steht das **niedrige Byte zuerst**. In den Antworten
steht statt der CRC `FFFF`, wie bei der Originalfirmware.

| Nachricht | Inhalt | Antwort |
|---|---|---|
| `0514` Anmeldung | 4 beliebige Bytes | `0515`: Name und Version in 16 Bytes, dann 20 Nullen |
| `051B` Lesen | Adresse (16 Bit), Länge (1 bis 128), `00`, 4 Bytes | `051C`: Adresse, Länge, `00`, Daten |
| `051D` Schreiben | Adresse, Länge (Vielfaches von 16, bis 128), ein Byte, die 4 Bytes der Anmeldung, Daten | `051E`: Adresse, `0000` |
| `05DD` Neustart | – | keine; nur nach dem Zurückspielen |

- Zu lesen sind nur die 512 Bytes der Kalibrierung, unter `1E00` (Originalfirmware) und `B000` (armels
  Firmware ab 5.0). Beim V1 ist es das ganze EEPROM, `0000` bis `1FFF`, die Kalibrierung nur unter `1E00`.
- **Zu schreiben ist nur die Kalibrierung, und nur ganz:** Die Stücke werden im Speicher der leeren
  Sendewarteschlange gesammelt und einzeln bestätigt. Sind alle 32 da, prüft die Firmware, ob in einem der
  beiden Bänder die Leistungswerte steigen, schreibt, was sich geändert hat, und vergleicht. Erst dann kommt
  die Antwort auf das letzte Stück; bleibt sie aus, ist nichts oder nicht alles geschrieben.
- Eine neue Anmeldung, jedes 6PACK-Byte und 15 s Stille verwerfen, was gesammelt ist. Ist geschrieben worden,
  startet das Gerät dann neu, auch ohne `05DD`.
- Alles andere bleibt ohne Antwort, auch wenn gerade gesendet wird.
- Diese Programme verstehen kein 6PACK. Ab ihrem ersten gültigen Paket schweigt es deshalb, bis 15 s lang
  keines mehr kommt oder der PC wieder etwas anderes schickt, etwa `E8`.
- Kein Byte aus einem solchen Paket gelangt zu 6PACK, auch nicht aus einem beschädigten: Dort würde `E0` den
  Sender einschalten.
