# Baut die Firmware: build\firmware\uvk5v3-6pack.bin
#   ./build.ps1          bauen
#   ./build.ps1 -Clean   vorher aufräumen
param([switch]$Clean)
$ErrorActionPreference = 'Stop'

# Direkt nach der Installation kennt eine schon offene Shell die neuen Pfade noch nicht.
$extra = @("$env:LOCALAPPDATA\Microsoft\WinGet\Links")
$arm = Join-Path ${env:ProgramFiles(x86)} 'Arm GNU Toolchain arm-none-eabi'
if (Test-Path $arm) {
    $extra += Get-ChildItem $arm -Directory | Sort-Object Name -Descending | ForEach-Object { Join-Path $_.FullName 'bin' }
}
$env:Path = "$env:Path;$($extra -join ';')"
foreach ($tool in 'cmake', 'ninja', 'arm-none-eabi-gcc') {
    if (-not (Get-Command $tool -ErrorAction SilentlyContinue)) { throw "$tool fehlt, siehe docs\TOOLCHAIN.md" }
}

$build = Join-Path $PSScriptRoot 'build\firmware'
if ($Clean -and (Test-Path $build)) { Remove-Item -Recurse -Force $build }
# die Toolchain-Datei zählt nur beim ersten Mal
# @(): ein einzelner String zerfiele beim Übergeben in seine Zeichen
$first = @(if (Test-Path (Join-Path $build 'CMakeCache.txt')) { @() } else { "-DCMAKE_TOOLCHAIN_FILE=$(Join-Path $PSScriptRoot 'cmake\gcc-arm-none-eabi.cmake')" })
cmake -G Ninja -S $PSScriptRoot -B $build -DCMAKE_BUILD_TYPE=Release @first
if ($LASTEXITCODE) { exit $LASTEXITCODE }
cmake --build $build
if ($LASTEXITCODE) { exit $LASTEXITCODE }
$bin = Get-Item (Join-Path $build 'uvk5v3-6pack.bin')
"{0}: {1} Bytes, SHA256 {2}" -f $bin.FullName, $bin.Length, (Get-FileHash $bin -Algorithm SHA256).Hash.ToLower()
