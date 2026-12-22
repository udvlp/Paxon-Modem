# Builds the firmware: build\firmware\uvk5v1-6pack.bin, and the same packed for flashing programs
# that want the format of the manufacturer: uvk5v1-6pack.packed.bin
#   ./build.ps1          build
#   ./build.ps1 -Clean   clean up first
param([switch]$Clean)
$ErrorActionPreference = 'Stop'

# Right after the installation a shell that was already open does not know the new paths yet.
$extra = @("$env:LOCALAPPDATA\Microsoft\WinGet\Links")
$arm = Join-Path ${env:ProgramFiles(x86)} 'Arm GNU Toolchain arm-none-eabi'
if (Test-Path $arm) {
    $extra += Get-ChildItem $arm -Directory | Sort-Object Name -Descending | ForEach-Object { Join-Path $_.FullName 'bin' }
}
$env:Path = "$env:Path;$($extra -join ';')"
foreach ($tool in 'cmake', 'ninja', 'arm-none-eabi-gcc') {
    if (-not (Get-Command $tool -ErrorAction SilentlyContinue)) { throw "$tool is missing, see ..\UV-K5-V3\docs\TOOLCHAIN.md" }
}

$build = Join-Path $PSScriptRoot 'build\firmware'
if ($Clean -and (Test-Path $build)) { Remove-Item -Recurse -Force $build }
# the toolchain file counts the first time only
# @(): a single string would be passed character by character
$first = @(if (Test-Path (Join-Path $build 'CMakeCache.txt')) { @() } else { "-DCMAKE_TOOLCHAIN_FILE=$(Join-Path $PSScriptRoot 'cmake\gcc-arm-none-eabi.cmake')" })
cmake -G Ninja -S $PSScriptRoot -B $build -DCMAKE_BUILD_TYPE=Release @first
if ($LASTEXITCODE) { exit $LASTEXITCODE }
cmake --build $build
if ($LASTEXITCODE) { exit $LASTEXITCODE }
$bin = Get-Item (Join-Path $build 'uvk5v1-6pack.bin')
$packed = Join-Path $build 'uvk5v1-6pack.packed.bin'
& (Join-Path $PSScriptRoot 'pack.ps1') $bin.FullName $packed '6PACK 1.0'
foreach ($f in $bin, (Get-Item $packed)) {
    "{0}: {1} bytes, SHA256 {2}" -f $f.FullName, $f.Length, (Get-FileHash $f -Algorithm SHA256).Hash.ToLower()
}
