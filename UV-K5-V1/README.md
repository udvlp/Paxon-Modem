# 6PACK-Firmware für den Quansheng UV-K5 V1

Die Variante der [Firmware für den UV-K5 V3](../UV-K5-V3/README.md) für das ältere Gerät (Prozessor
DP32G030, Funkchip BK4819): **Paxon NT** steuert es wie einen PR430. Die Daten gehen über das
**serielle Programmierkabel** an der Kenwood-Buchse; die USB-C-Buchse des V1 lädt nur.

| | V1 | V3 |
|---|---|---|
| Anschluss | seriell an der Kenwood-Buchse, 57600 Baud | USB-C |
| AFSK 1200 Empfang | ja, mit dem FSK-Empfänger im Funkchip | ja, eigener Demodulator |
| FX.25 (Fehlerkorrektur) | Empfang | nein |
| AFSK 1200 Senden | ja | ja |
| FSK 9600 | nein | Empfang ja, Senden Versuch |
| FM | ja; dazu ungefiltertes Audio für ein Soundmodem am PC | ja |

**Warum kein FSK 9600:** Beim V1 führt keine Leitung das Empfangsaudio zum Prozessor. Er sieht nur, was
das Modem im Funkchip erkannt hat, und das kann G3RUH nicht. Der Weg dafür ist der von
[quansheng-packet](https://github.com/M0LTE/quansheng-packet): `FM` mit `Audio: Flat` und ein Soundmodem
am PC ([Bedienung](docs/BEDIENUNG.md#9600-baud-mit-soundmodem)).

**Stand:** Noch **auf keinem echten Gerät gelaufen**, nur im Emulator gegen Paxons eigene Treiber. Wie gut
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
