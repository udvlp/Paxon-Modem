# Werkzeuge: was installiert wurde und wie man es wiederholt

Stand: 21.12.2026, Windows 11 Pro (10.0.26300, x64). Die drei Pakete zum Bauen kamen mit winget
v1.30.320 aus der Quelle `winget`; winget prüft dabei die SHA256-Summe des Downloads gegen das Manifest.
Später dazugekommen: [Werkzeuge für den ADALM-Pluto](#für-messungen-mit-dem-adalm-pluto).

## Installiert

| Paket (winget-Id) | Version | wofür |
|---|---|---|
| `Kitware.CMake` | 4.4.4 | Buildsystem |
| `Ninja-build.Ninja` | 1.13.2 | führt den Build aus |
| `Arm.GnuArmEmbeddedToolchain` | 14.2.Rel1 | Compiler, Linker, objcopy für den Cortex-M0+ |

### Befehle

```powershell
winget install --id Kitware.CMake --version 4.4.4 --exact --source winget --silent --accept-package-agreements --accept-source-agreements --disable-interactivity
```

```powershell
winget install --id Ninja-build.Ninja --version 1.13.2 --exact --source winget --silent --accept-package-agreements --accept-source-agreements --disable-interactivity
```

```powershell
winget install --id Arm.GnuArmEmbeddedToolchain --version '14.2.Rel1' --exact --source winget --silent --accept-package-agreements --accept-source-agreements --disable-interactivity
```

Danach **eine neue Shell öffnen**: Erst sie kennt den geänderten PATH. Die ARM-Toolchain installiert
für alle Benutzer (Rückfrage der Benutzerkontensteuerung möglich).

### Quellen und Prüfsummen

Für eine Installation ohne winget:

| Paket | Download | SHA256 |
|---|---|---|
| CMake | https://github.com/Kitware/CMake/releases/download/v4.4.4/cmake-4.4.4-windows-x86_64.zip | `bace36e94b31c68ab6fa295f26dfa11219e0701cf7c94b0284a7d1cb13dac536` |
| Ninja | https://github.com/ninja-build/ninja/releases/download/v1.13.2/ninja-win.zip | `07fc8261b42b20e71d1720b39068c2e14ffcee6396b76fb7a795fb460b78dc65` |
| ARM-Toolchain | https://developer.arm.com/-/media/Files/downloads/gnu/14.2.rel1/binrel/arm-gnu-toolchain-14.2.rel1-mingw-w64-i686-arm-none-eabi.exe | `8a53f7e9688eaa6816843cd03261d7a1538e861f8fe91c1d4b72d2e5069cbcbd` |

### Wo es liegt

| Paket | Pfad |
|---|---|
| CMake | `%LOCALAPPDATA%\Microsoft\WinGet\Packages\Kitware.CMake_Microsoft.Winget.Source_8wekyb3d8bbwe\cmake-4.4.4-windows-x86_64\bin\` |
| Ninja | `%LOCALAPPDATA%\Microsoft\WinGet\Packages\Ninja-build.Ninja_Microsoft.Winget.Source_8wekyb3d8bbwe\ninja.exe` |
| ARM-Toolchain | `C:\Program Files (x86)\Arm GNU Toolchain arm-none-eabi\14.2 rel1\bin\` |

In den **PATH des Benutzers** kamen dadurch `%LOCALAPPDATA%\Microsoft\WinGet\Links` (Verknüpfungen
auf CMake und Ninja) und der `bin`-Ordner der ARM-Toolchain. Sonst wurde am System nichts geändert.

### Prüfen

```powershell
cmake --version; ninja --version; arm-none-eabi-gcc --version
```

Erwartet:

```text
cmake version 4.4.4
1.13.2
arm-none-eabi-gcc.exe (Arm GNU Toolchain 14.2.Rel1 (Build arm-14.52)) 14.2.1 20241119
```

### Entfernen

```powershell
winget uninstall --id Kitware.CMake
```

```powershell
winget uninstall --id Ninja-build.Ninja
```

```powershell
winget uninstall --id Arm.GnuArmEmbeddedToolchain
```

## Für Messungen mit dem ADALM-Pluto

Installiert am 24.12.2026, um das gesendete Signal zu untersuchen. Zum Bauen und für `test.ps1` nicht nötig.

| Paket | Version | wofür | Ziel |
|---|---|---|---|
| PlutoSDR-M2k-USB-Win-Drivers | 0.9 | USB-Treiber (Netzwerk, seriell, USB, DFU) | `C:\Program Files\Analog Devices\PlutoSDR-M2K\`, dazu der Treiberspeicher von Windows |
| libiio | 0.26 | Zugriff auf den Pluto, `iio_info`, `iio_attr`, `iio_readdev` | `C:\Windows\System32\`; `iio.h` und `libiio.lib` unter `C:\Program Files (x86)\Microsoft Visual Studio 12.0\VC\`, `libiio-sharp.dll` unter `C:\Program Files\Common Files\libiio\` |
| `pylibiio` | 0.25 | Python-Anbindung an libiio | `site-packages` von Python 3.14 |
| `pyadi-iio` | 0.0.21 | Python-Klasse `adi.Pluto` | `site-packages` von Python 3.14 |

libiio 1.0.0 gibt es schon, es bricht aber mit der Schnittstelle von 0.x. Darum bleiben libiio und
`pylibiio` hier zusammen auf 0.x; `pylibiio` ohne Versionsangabe würde 1.0 holen.

### Quellen und Prüfsummen

Beide Installer sind von „Analog Devices International UC“ signiert. Für sie nennt GitHub keine Prüfsummen; die
Werte hier sind an den heruntergeladenen Dateien berechnet.

| Paket | Download | SHA256 |
|---|---|---|
| USB-Treiber | https://github.com/analogdevicesinc/plutosdr-m2k-drivers-win/releases/download/v0.9/PlutoSDR-M2k-USB-Drivers.exe | `c53dac79be6af8e268b2b5460856d46501f3a61c7b820cbfc3fe24288960550d` |
| libiio | https://github.com/analogdevicesinc/libiio/releases/download/v0.26/libiio-0.26.ga0eca0d2-setup.exe | `9f2341f2240b952ba675bc0db89e8a75c7f07719b763938f7e74eb4161b3e5ff` |

### Befehle

Im Ordner mit den beiden Installern; Windows fragt jeweils nach Administratorrechten.

```powershell
Start-Process .\PlutoSDR-M2k-USB-Drivers.exe -ArgumentList '/SILENT','/SUPPRESSMSGBOXES','/NORESTART' -Verb RunAs -Wait
```

```powershell
Start-Process .\libiio-0.26.ga0eca0d2-setup.exe -ArgumentList '/SILENT','/SUPPRESSMSGBOXES','/NORESTART' -Verb RunAs -Wait
```

```powershell
python -m pip install 'pylibiio==0.25' 'pyadi-iio==0.0.21'
```

### Prüfen

```powershell
iio_info -S
```

Zeigt den angeschlossenen Pluto mit seiner Adresse (`usb:…`), ohne ihn `No IIO context found.`

```powershell
python -c 'import iio, adi; print(iio.version, iio.scan_contexts())'
```

### Entfernen

Treiber und libiio über die Windows-Einstellungen unter „Installierte Apps“ (`PlutoSDR-M2k-USB-Win-Drivers`,
`Libiio`), die Python-Pakete mit:

```powershell
python -m pip uninstall pyadi-iio pylibiio
```

## War schon da, nur für die Tests nötig

Zum **Bauen der Firmware reichen die drei Pakete oben**. `test.ps1` braucht zusätzlich:

| Werkzeug | benutzte Version | wofür |
|---|---|---|
| Visual Studio mit „Desktopentwicklung mit C++" (oder die Build Tools) | 18 Insiders, MSVC 19.52 | C-Teile der Tests auf dem PC |
| Rust | cargo und rustc 1.100.1 | Tests gegen Paxons Treiber |
| Quellen von Paxon NT | neben diesem Projekt: `..\..\Paxon-NT` | werden nur gelesen |

Auf einem Rechner ohne sie:

```powershell
winget install --id Microsoft.VisualStudio.2022.BuildTools --exact --override '--quiet --wait --add Microsoft.VisualStudio.Workload.VCTools --includeRecommended'
```

```powershell
winget install --id Rustlang.Rustup --exact
```

Diese beiden Befehle wurden hier nicht ausgeführt, weil beides vorhanden war.

## Fremder Quelltext im Projekt

Nichts davon wird beim Bauen geladen, alles liegt unter `vendor/`: Startcode, CMSIS, LL-Treiber
(Puya) und CherryUSB, übernommen aus
https://github.com/armel/uv-k1-k5v3-firmware-custom, Stand
`2e7f5a1b9349c5dcaf8d68315204d80c4c3382b9` (4.12.2026). Lizenzen: [NOTICE](../NOTICE).
