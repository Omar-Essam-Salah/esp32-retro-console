# Builds /roms/.gameindex on the SD card in the EXACT binary format the
# console reads, so the device never has to scan the card itself.
#
# Usage:  powershell -File make_index.ps1 -Drive E
# (Drive = the SD card's drive letter in the PC.)

param([string]$Drive = "E")

$roms = "${Drive}:\roms"
if (-not (Test-Path $roms)) { Write-Error "No $roms folder found"; exit 1 }

$INDEX_VER = 0x47494402  # bumped alongside menu.cpp's INDEX_VER: SYS_SMS added

Write-Host "Scanning $roms ..."
$files = Get-ChildItem $roms -Recurse -File -ErrorAction SilentlyContinue |
    Where-Object { $_.Extension -match '(?i)\.(nes|gb|gbc|sms|gg)$' -and $_.Name -notlike '.*' }

$games = foreach ($f in $files) {
    $rel = $f.FullName.Substring($roms.Length + 1) -replace '\\', '/'
    $ext = $f.Extension.ToLower()
    # 0=NES, 1=Game Boy (.gb/.gbc), 2=Sega SMS/GG (.sms/.gg) -- must match
    # the Sys enum order in menu.cpp exactly.
    $sys = if ($ext -eq '.nes') { 0 } elseif ($ext -eq '.gb' -or $ext -eq '.gbc') { 1 } else { 2 }
    [PSCustomObject]@{ rel = $rel; sys = $sys; key = $f.BaseName.ToLower() }
}

# sort by system first (NES block, then GB block, then SMS/GG block), then by name
$games = @($games | Sort-Object sys, key)

$sysCount = @(0, 0, 0)
$ms = New-Object System.IO.MemoryStream
$bw = New-Object System.IO.BinaryWriter($ms)
$bw.Write([uint32]$INDEX_VER)
$bw.Write([int]$games.Count)
foreach ($g in $games) {
    $path = New-Object byte[] 160
    $b = [System.Text.Encoding]::ASCII.GetBytes($g.rel)
    [Array]::Copy($b, $path, [Math]::Min($b.Length, 159))
    $bw.Write($path)                 # 160 bytes: relative path
    $bw.Write([byte]$g.sys)          # 1 byte: system id
    $sysCount[$g.sys]++
}
$bw.Write([int]$sysCount[0])
$bw.Write([int]$sysCount[1])
$bw.Write([int]$sysCount[2])
$bw.Flush()

[System.IO.File]::WriteAllBytes("$roms\.gameindex", $ms.ToArray())
Write-Host ("Wrote {0}\.gameindex : {1} games (NES {2}, Game Boy {3}, Sega SMS/GG {4})" -f `
    $roms, $games.Count, $sysCount[0], $sysCount[1], $sysCount[2])
