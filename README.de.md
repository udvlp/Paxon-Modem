# Paxon-Modem

[English](README.md)

Firmware, die aus dem Handfunkgerät **Quansheng UV-K5** einen Packet-Radio-Transceiver mit eingebautem TNC
macht. [Paxon NT](https://github.com/udvlp/Paxon-NT) steuert ihn wie einen PR430: ein Kabel zum PC, keine
Soundkarte, keine PTT-Leitung. Mit dem Gerätetyp 6PACK gehen die Daten auch ohne die Fernsteuerung.

## Welche Variante

Die beiden Geräte haben verschiedene Prozessoren; jede Firmware läuft nur auf ihrem. Das **UV-K1** hat
Prozessor und Funkchip des UV-K5 V3 und läuft nach dem Bericht eines Anwenders mit dessen Firmware.

| | [UV-K5 V3, UV-K1](UV-K5-V3/README.md) | [UV-K5 V1](UV-K5-V1/README.md) |
|---|---|---|
| Aktuelle Version | 1.9 | 1.8 (Vorabversion) |
| Prozessor, Funkchip | PY32F071, BK4829 | DP32G030, BK4819 |
| Anschluss an den PC | USB-C; ab 1.9 auch serielles Programmierkabel an der Kenwood-Buchse (läuft am Gerät grundsätzlich, beim Senden [auf Einstrahlung achten](UV-K5-V3/docs/BEDIENUNG.md#ferrit-und-antenne)) | serielles Programmierkabel an der Kenwood-Buchse |
| AFSK 1200 | Empfang und Senden | Senden; Empfang mit Einschränkung (siehe unten) |
| FSK 9600 (G3RUH) | Empfang und Senden | nur mit Soundmodem am PC |
| FM-Sprechfunk | ja | ja |
| Audio ohne Filter für ein Soundmodem am PC | ja | ja |
| Stand | am Gerät getestet (bis 1.4): AFSK 1200 auf 2 m und 70 cm, FSK 9600 auf 70 cm, Squelch in FM; alles andere nur im Emulator | läuft bei einem Benutzer auf einem echten Gerät (Empfang mit AFSK 1200); alles andere nur im Emulator |

**Vorsicht beim V1:** Für die direkte AFSK-Dekodierung ist es nicht gut geeignet, besser das
Paxon-Soundmodem verwenden. Das Empfangsaudio erreicht dort den Prozessor nicht
([Begründung](UV-K5-V1/README.md)).

## Loslegen

1. Fertige Firmware aus den [Releases](https://github.com/udvlp/Paxon-Modem/releases) laden.
2. **Zuerst die Kalibrierung des Geräts sichern**, es gibt sie nur einmal. Dann flashen:
   [V3](UV-K5-V3/docs/BAUEN.md#flashen), [V1](UV-K5-V1/docs/BAUEN.md#flashen).
3. In Paxon NT einen Port mit dem Gerätetyp **PR430** auf der COM-Schnittstelle anlegen:
   [V3](UV-K5-V3/docs/BEDIENUNG.md#in-paxon-nt), [V1](UV-K5-V1/docs/BEDIENUNG.md#in-paxon-nt).
4. Die ersten Sendeversuche an einem Dummyload machen, mit der kleinsten Leistung.

**Schlechter Empfang beim V3?** Über das USB-Kabel können starke Störungen ins Gerät kommen. Ferrite am Kabel und eine
abgesetzte Antenne helfen ([Messwerte und Abhilfe](UV-K5-V3/docs/BEDIENUNG.md#schlechter-empfang-durch-das-usb-kabel)).

Der Sender arbeitet nur in 144–146 und 430–440 MHz.

Kalibrierung sichern und zurückspielen, während diese Firmware läuft (V3 ab 1.1, V1 ab 1.2):
[V3](UV-K5-V3/docs/BAUEN.md#kalibrierung-sichern-und-zurückspielen),
[V1](UV-K5-V1/docs/BAUEN.md#kalibrierung-sichern-und-zurückspielen).

## Zurück zur Originalfirmware

Das geht wie das Flashen, die Kalibrierung bleibt dabei stehen:
[V3](UV-K5-V3/docs/BAUEN.md#zurück-zur-originalfirmware), [V1](UV-K5-V1/docs/BAUEN.md#zurück-zur-originalfirmware).

## Selbst bauen

Die Skripte sind für PowerShell; was dafür installiert sein muss, steht in
[TOOLCHAIN.md](UV-K5-V3/docs/TOOLCHAIN.md). Im Ordner `UV-K5-V3` oder `UV-K5-V1`:

```powershell
./build.ps1
./test.ps1
```

Die Tests lassen das fertige Image in einem Emulator gegen Paxons eigene Gerätetreiber laufen. Dafür muss
Paxon NT als `Paxon-NT` neben diesem Repo liegen; zum Bauen braucht es das nicht.

Das V1 benutzt HDLC, Protokoll und Schrift aus `UV-K5-V3/src` mit: Änderungen dort gelten für beide Geräte.
Das Protokoll am Anschluss beschreibt [PROTOKOLL.md](UV-K5-V3/docs/PROTOKOLL.md).

## Lizenz

Apache 2.0 ([V3](UV-K5-V3/LICENSE), [V1](UV-K5-V1/LICENSE)). Woher die übernommenen Teile stammen, steht
in `NOTICE` ([V3](UV-K5-V3/NOTICE), [V1](UV-K5-V1/NOTICE)).

Benutzung auf eigene Gefahr. Senden nur mit Amateurfunkgenehmigung.
