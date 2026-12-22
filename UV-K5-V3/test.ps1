# Builds and runs the tests on the computer: the modems (C) and Paxon's 6PACK and PR430 drivers
# against the firmware (Rust), once against its modules, once against the finished image in the
# emulator.
#   ./test.ps1              everything
#   ./test.ps1 -Table       only the table of the decode rates
# Paxon NT is expected in ..\..\Paxon-NT; if it is somewhere else, change the line 'devices' in
# tests\paxon\Cargo.toml.
param([switch]$Table)
$ErrorActionPreference = 'Stop'

# Environment of the C compiler of Visual Studio (workload "Desktop development with C++")
if (-not $env:VSCMD_VER) {
    $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
    $vs = & $vswhere -latest -prerelease -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
    if (-not $vs) { throw 'No C compiler found (Visual Studio Build Tools, see docs\TOOLCHAIN.md).' }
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
# the image that runs in the emulator
& (Join-Path $PSScriptRoot 'build.ps1')
if ($LASTEXITCODE) { exit $LASTEXITCODE }
cargo test --manifest-path (Join-Path $rust 'Cargo.toml') --target-dir (Join-Path $PSScriptRoot 'build\paxon') --release -- --nocapture --test-threads=1
exit $LASTEXITCODE
