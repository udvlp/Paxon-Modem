# 6PACK-Firmware für den Quansheng UV-K5 V1

Die Variante der [Firmware für den UV-K5 V3](../UV-K5-V3/README.md) für das ältere Gerät (Prozessor
DP32G030, Funkchip BK4819): **Paxon NT** steuert es wie einen PR430. Die Daten gehen über das
**serielle Programmierkabel** an der Kenwood-Buchse; die USB-C-Buchse des V1 lädt nur.

> **Vorsicht, das V1 ist für die direkte AFSK-Dekodierung nicht gut geeignet. Besser das
> Paxon-Soundmodem verwenden!**
>
> Grund: Beim V3 kommt das Empfangsaudio als analoges Signal am Prozessor an: Er tastet es mit 38,4 kHz
> ab, und die Firmware demoduliert selbst, kann also Filter, Takt und Entscheiderschwelle an das Signal
> anpassen. Beim V1 führt keine Audioleitung vom Funkchip (BK4819) zum Prozessor. Dort entscheidet der
> eingebaute FSK-Empfänger des Chips über jedes Bit, und die Firmware bekommt nur fertige Nullen und
> Einsen; was er falsch entscheidet, lässt sich nur noch nachträglich korrigieren, etwa mit FX.25, wenn
> die Gegenstation damit sendet.

| | V1 | V3 |
|---|---|---|
| Anschluss | seriell an der Kenwood-Buchse, 57600 Baud | USB-C |
| AFSK 1200 Empfang | ja, mit dem FSK-Empfänger im Funkchip | ja, eigener Demodulator |
| FX.25 (Fehlerkorrektur) | Empfang | nein |
| AFSK 1200 Senden | ja | ja |
| FSK 9600 | nein | ja |
| FM-Sprechfunk | ja | ja |
| Audio ohne Filter für ein Soundmodem am PC | ja | ja |

**Warum kein FSK 9600:** Beim V1 führt keine Leitung das Empfangsaudio zum Prozessor. Er sieht nur, was
das Modem im Funkchip erkannt hat, und das kann G3RUH nicht. Der Weg dafür ist der von
[quansheng-packet](https://github.com/M0LTE/quansheng-packet): der Modus `Soundmodem` und ein Modem
am PC ([Bedienung](docs/BEDIENUNG.md#9600-baud-mit-soundmodem)).

**Stand:** Läuft bei einem Benutzer auf einem echten UV-K5(8) und empfängt dort AFSK 1200. Alles andere ist **nur im
Emulator geprüft**, gegen Paxons eigene Treiber. Wie gut
der Empfang ist, muss das Gerät zeigen ([was offen ist](docs/BAUEN.md#der-erste-test-am-gerät)).

- [Bauen, testen, flashen](docs/BAUEN.md)
- [Bedienung und Einstellungen in Paxon](docs/BEDIENUNG.md)
- [Protokoll](../UV-K5-V3/docs/PROTOKOLL.md) (das des V3; [Unterschiede](docs/BEDIENUNG.md#unterschiede-im-protokoll))
- [Installierte Werkzeuge](../UV-K5-V3/docs/TOOLCHAIN.md) (dieselben)

## Aufbau

| Ordner | Inhalt |
|---|---|
| `src/drv` | Board, Funkchip, Display, Tasten, EEPROM, serielle Schnittstelle |
| `src/app` | Ablauf: Funk, Oberfläche, Einstellungen |
| `vendor` | fremder Code, unverändert |
| `tests` | Emulator und Tests auf dem PC |

HDLC, 6PACK/PR430 (`hdlc.c`, `tnc.c`) und die Schrift kommen aus `../UV-K5-V3/src`: Änderungen dort gelten
für beide Geräte.

Lizenz: Apache 2.0 ([LICENSE](LICENSE)), Herkunft der übernommenen Teile in [NOTICE](NOTICE).
Senden nur mit Amateurfunkgenehmigung.
