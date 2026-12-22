# Baut und startet die Tests auf dem Rechner: Modems (C) und Paxons 6PACK-/PR430-Treiber gegen
# die Firmware (Rust), einmal gegen ihre Module, einmal gegen das fertige Image im Emulator.
#   ./test.ps1              alles
#   ./test.ps1 -Table       nur die Tabelle der Dekodierraten
# Paxon NT wird in ..\..\Paxon-NT erwartet; liegt es woanders, die Zeile 'devices' in
# tests\paxon\Cargo.toml anpassen.
param([switch]$Table)
$ErrorActionPreference = 'Stop'

# Umgebung des C-Compilers von Visual Studio (Arbeitslast "Desktopentwicklung mit C++")
if (-not $env:VSCMD_VER) {
    $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
    $vs = & $vswhere -latest -prerelease -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
    if (-not $vs) { throw 'Kein C-Compiler gefunden (Visual Studio Build Tools, siehe docs\TOOLCHAIN.md).' }
    cmd /c "`"$vs\VC\Auxiliary\Build\vcvars64.bat`" >nul && set" | ForEach-Object {
        if ($_ -match '^([^=]+)=(.*)$') { Set-Item -LiteralPath "env:$($Matches[1])" -Value $Matches[2] }
    }
}

$env:Path = "$env:Path;$env:LOCALAPPDATA\Microsoft\WinGet\Links"
$build = Join-Path $PSScriptRoot 'build\host'
cmake -G Ninja -S (Join-Path $PSScriptRoot 'tests\host') -B $build -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=cl
if ($LASTEXITCODE) { exit $LASTEXITCODE }
cmake --build $build
if ($LASTEXITCODE) { exit $LASTEXITCODE }
if ($Table) {
    & "$build\test_modem.exe" table
    exit $LASTEXITCODE
}
& "$build\test_modem.exe"
if ($LASTEXITCODE) { exit $LASTEXITCODE }

$rust = Join-Path $PSScriptRoot 'tests\paxon'
# das Image, das im Emulator läuft
& (Join-Path $PSScriptRoot 'build.ps1')
if ($LASTEXITCODE) { exit $LASTEXITCODE }
cargo test --manifest-path (Join-Path $rust 'Cargo.toml') --target-dir (Join-Path $PSScriptRoot 'build\paxon') --release -- --nocapture --test-threads=1
exit $LASTEXITCODE
