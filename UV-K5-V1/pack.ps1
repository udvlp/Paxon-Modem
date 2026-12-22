# Packs the plain image for flashing programs that expect the format of the manufacturer:
#   ./pack.ps1 <image.bin> <packed.bin> <version>
# Obfuscated with a fixed table, the version at 0x2000, CRC-16/XMODEM at the end. Table and format
# from tools/fw-pack.py of https://github.com/nsnw/uv-k5-aprs (Apache-2.0), after DualTachyon.
param([Parameter(Mandatory)][string]$Image, [Parameter(Mandatory)][string]$Packed,
    [Parameter(Mandatory)][string]$Version)
$ErrorActionPreference = 'Stop'

$table = [Convert]::FromHexString(
    '4722C0525D574894B16060DB6FE34C7CD84AD68B30EC25E04CD9007FBFE35405' +
    'E93A976BB06E0CFBB11AE2C9C15647E9BAF142B6675F0F96F7C93C841B26E14E' +
    '3B6F66E6A06AB0BFC6A5703ABA189E271A535B71B1941E18F2D6810222FD5A28' +
    '91DBBA5D64C6FE86839C501C730311D6AF30F42C77B27DBB3F29285722D6928B')

$plain = [IO.File]::ReadAllBytes($Image)
if ($plain.Length -le 0x2000 -or $plain.Length -gt 0xF000) { throw "Image of $($plain.Length) bytes: does not fit" }
$field = [byte[]]::new(16)
$text = [Text.Encoding]::ASCII.GetBytes("*$Version")
[Array]::Copy($text, $field, [Math]::Min($text.Length, 15))

$out = [byte[]]::new($plain.Length + 18)
[Array]::Copy($plain, 0, $out, 0, 0x2000)
[Array]::Copy($field, 0, $out, 0x2000, 16)
[Array]::Copy($plain, 0x2000, $out, 0x2010, $plain.Length - 0x2000)
$crc = 0
for ($i = 0; $i -lt $out.Length - 2; $i++) {
    $b = $out[$i] -bxor $table[$i % 128]
    $out[$i] = $b
    $crc = $crc -bxor ($b -shl 8)
    for ($k = 0; $k -lt 8; $k++) {
        $crc = if ($crc -band 0x8000) { (($crc -shl 1) -bxor 0x1021) -band 0xFFFF } else { $crc -shl 1 }
    }
}
$out[-2] = $crc -band 0xFF
$out[-1] = $crc -shr 8
[IO.File]::WriteAllBytes($Packed, $out)
