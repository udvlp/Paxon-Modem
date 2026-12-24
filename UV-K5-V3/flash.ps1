# Writes a firmware into a UV-K5 V3 over USB. The radio has to be in its bootloader: switch it off,
# switch it on with PTT held, plug it in. The protocol is the one of UV Studio
# (https://armel.github.io/uvstudio, js/flash.js) and of tools/serialtool in armel's firmware.
# Nothing gets sent before a bootloader 7.x has reported itself.
#   ./flash.ps1                 what build.ps1 has built
#   ./flash.ps1 -Check          only look for a bootloader
param(
    [string]$Image,
    [string]$Port,          # e.g. COM9; without it every port is listened to
    [switch]$Check
)
$ErrorActionPreference = 'Stop'

$table = [byte[]](0x16, 0x6c, 0x14, 0xe6, 0x2e, 0x91, 0x0d, 0x40, 0x21, 0x35, 0xd5, 0x40, 0x13, 0x03, 0xe9, 0x80)

function New-Packet([byte[]]$message) {
    $crc = 0
    foreach ($b in $message) {
        $crc = $crc -bxor ([int]$b -shl 8) # a byte would stay a byte
        for ($i = 0; $i -lt 8; $i++) {
            $crc = ($crc -band 0x8000) ? ((($crc -shl 1) -bxor 0x1021) -band 0xFFFF) : ($crc -shl 1)
        }
    }
    $n = $message.Length
    $body = $message + [byte[]](($crc -band 255), ($crc -shr 8))
    for ($i = 0; $i -lt $body.Length; $i++) { $body[$i] = $body[$i] -bxor $table[$i -band 15] }
    # the sum of two byte[] is an object[], which the serial port does not take
    , [byte[]]([byte[]](0xAB, 0xCD, ($n -band 255), ($n -shr 8)) + $body + [byte[]](0xDC, 0xBA))
}

function New-PagePacket([byte[]]$firmware, [int]$page, [int]$pages, [uint32]$id) {
    $m = [byte[]]::new(272)
    [BitConverter]::GetBytes([uint16]0x0519).CopyTo($m, 0)
    [BitConverter]::GetBytes([uint16]268).CopyTo($m, 2)
    [BitConverter]::GetBytes($id).CopyTo($m, 4)
    [BitConverter]::GetBytes([uint16]$page).CopyTo($m, 8)
    [BitConverter]::GetBytes([uint16]$pages).CopyTo($m, 10)
    $at = $page * 256
    [Array]::Copy($firmware, $at, $m, 16, [Math]::Min(256, $firmware.Length - $at))
    , (New-Packet $m)
}

# Takes what has arrived into $buffer and returns the next whole message in it, or nothing. The
# bootloader sends no valid checksum.
function Read-Message($serial, [Collections.Generic.List[byte]]$buffer) {
    $n = $serial.BytesToRead
    if ($n) {
        $new = [byte[]]::new($n)
        $got = $serial.Read($new, 0, $n)
        for ($i = 0; $i -lt $got; $i++) { $buffer.Add($new[$i]) }
    }
    while ($buffer.Count -ge 8) {
        if ($buffer[0] -ne 0xAB -or $buffer[1] -ne 0xCD) { $buffer.RemoveAt(0); continue }
        $n = $buffer[2] -bor ([int]$buffer[3] -shl 8)
        if ($n -lt 4 -or $n -gt 0x7F8) { $buffer.RemoveAt(0); continue }
        if ($buffer.Count -lt $n + 8) { return }
        if ($buffer[$n + 6] -ne 0xDC -or $buffer[$n + 7] -ne 0xBA) { $buffer.RemoveAt(0); continue }
        $m = [byte[]]::new($n)
        for ($i = 0; $i -lt $n; $i++) { $m[$i] = $buffer[4 + $i] -bxor $table[$i -band 15] }
        $buffer.RemoveRange(0, $n + 8)
        return , $m
    }
}

function Get-Type([byte[]]$m) { [BitConverter]::ToUInt16($m, 0) }

# Waits for some reports in a row; returns the version of the bootloader or nothing.
function Wait-Bootloader($serial, [Collections.Generic.List[byte]]$buffer, [int]$seconds) {
    $watch = [Diagnostics.Stopwatch]::StartNew()
    $count = 0
    while ($watch.Elapsed.TotalSeconds -lt $seconds) {
        $m = Read-Message $serial $buffer
        if (-not $m) { Start-Sleep -Milliseconds 10; continue }
        if ((Get-Type $m) -ne 0x0518 -or $m.Length -lt 36) { $count = 0; continue }
        if (++$count -ge 5) {
            return ([Text.Encoding]::ASCII.GetString($m, 20, 16) -split "`0")[0]
        }
    }
}

function Open-Port([string]$name) {
    $serial = [IO.Ports.SerialPort]::new($name, 38400)
    $serial.DtrEnable = $true
    $serial.WriteTimeout = 3000
    $serial.Open()
    $serial
}

# Loaded by the check of the protocol: only the functions.
if ($MyInvocation.InvocationName -eq '.') { return }

if (-not $Image) {
    $Image = Join-Path $PSScriptRoot 'build\firmware\uvk5v3-6pack.bin'
}
$firmware = [IO.File]::ReadAllBytes((Resolve-Path $Image))
$stack = [BitConverter]::ToUInt32($firmware, 0)
$reset = [BitConverter]::ToUInt32($firmware, 4)
if ($firmware.Length -gt 118KB -or $stack -lt 0x20000000 -or $stack -gt 0x20004000 -or
    $reset -lt 0x08002800 -or $reset -ge 0x08020000) {
    throw "$Image is no firmware for the UV-K5 V3."
}

$found = @()
foreach ($name in ($Port ? @($Port) : [IO.Ports.SerialPort]::GetPortNames() | Sort-Object -Unique)) {
    $serial = $null
    try {
        $serial = Open-Port $name
        $version = Wait-Bootloader $serial ([Collections.Generic.List[byte]]::new()) 5
        Write-Host "${name}: $($version ? "bootloader $version" : 'no bootloader')"
        if ($version) { $found += $name }
    } catch {
        Write-Host "${name}: $($_.Exception.Message)"
    } finally {
        if ($serial) { $serial.Dispose() }
    }
}
if ($Check) { return }
if ($found.Count -ne 1) {
    throw ($found.Count ? "More than one bootloader, choose with -Port: $($found -join ', ')" :
        'No bootloader found: switch the radio off, switch it on with PTT held, plug it in.')
}

$pages = [int][Math]::Ceiling($firmware.Length / 256)
$id = [uint32]([DateTimeOffset]::UtcNow.ToUnixTimeMilliseconds() -band 0xFFFFFFFFL)
$packets = foreach ($page in 0..($pages - 1)) { , (New-PagePacket $firmware $page $pages $id) }
Write-Host "$Image`: $($firmware.Length) bytes, SHA256 $((Get-FileHash $Image).Hash.ToLower())"

$serial = Open-Port $found[0]
try {
    $buffer = [Collections.Generic.List[byte]]::new()
    $version = Wait-Bootloader $serial $buffer 5
    if ($version -notmatch '^7\.') { throw "Bootloader '$version' is not one of the UV-K5 V3." }

    # The bootloader wants to hear the start of its version, then it stops reporting itself.
    $m = [byte[]]::new(8)
    [BitConverter]::GetBytes([uint16]0x0530).CopyTo($m, 0)
    [BitConverter]::GetBytes([uint16]4).CopyTo($m, 2)
    [Text.Encoding]::ASCII.GetBytes($version.Substring(0, [Math]::Min(4, $version.Length))).CopyTo($m, 4)
    $hello = New-Packet $m
    $watch = [Diagnostics.Stopwatch]::StartNew()
    for ($n = 0; $n -lt 3; ) {
        if ($watch.Elapsed.TotalSeconds -gt 5) { throw 'The bootloader went silent. Nothing has been written.' }
        $r = Read-Message $serial $buffer
        if ($r -and (Get-Type $r) -eq 0x0518) { $serial.Write($hello, 0, $hello.Length); $n++ }
        Start-Sleep -Milliseconds 50
    }
    Start-Sleep -Milliseconds 200

    $failures = 0
    for ($page = 0; $page -lt $pages; ) {
        $serial.Write($packets[$page], 0, $packets[$page].Length)
        $watch.Restart()
        $done = $false
        while (-not $done -and $watch.ElapsedMilliseconds -lt 3000) {
            $r = Read-Message $serial $buffer
            if (-not $r) { Start-Sleep -Milliseconds 2; continue }
            if ((Get-Type $r) -ne 0x051A -or [BitConverter]::ToUInt16($r, 8) -ne $page) { continue }
            if ([BitConverter]::ToUInt16($r, 10)) { break }
            $done = $true
        }
        if ($done) {
            $failures = 0
            $page++
            if ($page % 20 -eq 0 -or $page -eq $pages) { Write-Host "page $page of $pages" }
        } elseif (++$failures -gt 3) {
            throw "Page $($page + 1) of $pages failed. The bootloader is still there: start it again and repeat."
        }
    }
    Write-Host 'Done. Switch the radio off and on.'
} finally {
    $serial.Dispose()
}
