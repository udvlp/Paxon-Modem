# 6PACK-Firmware für den Quansheng UV-K5 V3

Macht aus dem Handfunkgerät einen Packet-Radio-Transceiver mit eingebautem TNC, den **Paxon NT** wie
einen PR430 steuert: ein USB-C-Kabel oder das [Programmierkabel](docs/BEDIENUNG.md#mit-dem-programmierkabel), keine
Soundkarte, keine PTT-Leitung. Für das ältere Gerät gibt es
eine [eigene Variante](../UV-K5-V1/README.md); sie benutzt `src/modem` und die Schrift von hier mit.

Das **UV-K1** hat denselben Prozessor und Funkchip, auch die [Firmware von F4HWN](https://github.com/armel/uv-k1-k5v3-firmware-custom)
ist für beide dieselbe Datei. Nach dem Bericht eines Anwenders läuft diese Firmware dort. Die Tests und Messwerte hier
stammen alle vom V3.

| | AFSK 1200 | FSK 9600 (G3RUH) | FM |
|---|---|---|---|
| Empfang | ja | ja | ja |
| Senden | ja | ja | ja, PTT am Gerät |

Für andere Betriebsarten gibt es den Modus `Soundmodem`: Audio ohne Filter für ein Modem am PC
([Bedienung](docs/BEDIENUNG.md#andere-betriebsarten-mit-soundmodem)), bisher nur im Emulator gelaufen.

**Stand:** Die Firmware läuft auf einem echten Gerät. Getestet sind dort Empfang und Senden mit AFSK 1200
auf 2 m und 70 cm und mit FSK 9600 auf 70 cm, auf 70 cm zwischen zwei Geräten in beide Richtungen (Messwerte mit
[9600](docs/BAUEN.md#messwerte-mit-9600-baud) und [1200 Baud](docs/BAUEN.md#messwerte-mit-1200-baud)). In FM ist
der [Squelch](docs/BAUEN.md#messwerte-des-squelch) geprüft; Senden in FM (mit CTCSS und Rufton) und das Setzen von 2 m
aus Paxon liefen bisher nur im Emulator gegen Paxons eigene Treiber. Am Programmierkabel läuft das Gerät mit Paxon
grundsätzlich; beim Senden kann es durch [Einstrahlung](docs/BEDIENUNG.md#ferrit-und-antenne) ausfallen.

**Schlechter Empfang?** Über das USB-Kabel können starke Störungen ins Gerät kommen; Ferrite und eine abgesetzte Antenne
helfen ([Messwerte und Abhilfe](docs/BEDIENUNG.md#schlechter-empfang-durch-das-usb-kabel)).

- [Bauen, testen, flashen](docs/BAUEN.md)
- [Bedienung und Einstellungen in Paxon](docs/BEDIENUNG.md)
- [Protokoll](docs/PROTOKOLL.md)
- [Installierte Werkzeuge](docs/TOOLCHAIN.md)

## Aufbau

| Ordner | Inhalt |
|---|---|
| `src/modem` | HDLC, Modems, 6PACK/PR430; ohne Hardware, auf dem PC testbar |
| `src/drv` | Board, Funkchip, Display, Tasten, SPI-Flash, USB, serielle Schnittstelle |
| `src/app` | Ablauf: Funk, Oberfläche, Einstellungen |
| `vendor` | fremder Code, unverändert |
| `tests` | Tests auf dem PC, Emulator |

Lizenz: Apache 2.0 ([LICENSE](LICENSE)), Herkunft der übernommenen Teile in [NOTICE](NOTICE).
Senden nur mit Amateurfunkgenehmigung.
