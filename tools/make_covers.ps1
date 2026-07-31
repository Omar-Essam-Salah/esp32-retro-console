# Converts cover images into the raw RGB565 ".rgb" files the console draws.
# For every game (.nes/.gb/.gbc/.sms/.gg) under /roms, if a cover image with
# the SAME base name exists in -CoversFolder, it is resized (aspect-
# preserved) and written next to the game as "<game>.rgb".
#
# Usage:
#   powershell -File make_covers.ps1 -Drive E -CoversFolder "C:\my_covers"
#
# Cover images: .png/.jpg/.bmp named exactly like the ROM (e.g. the ROM
# "Metroid.nes" -> the image "Metroid.png").

param(
    [string]$Drive = "E",
    [Parameter(Mandatory = $true)][string]$CoversFolder,
    [int]$MaxW = 92,
    [int]$MaxH = 104
)

Add-Type -AssemblyName System.Drawing
$roms = "${Drive}:\roms"
if (-not (Test-Path $roms)) { Write-Error "No $roms"; exit 1 }

# index available cover images by lowercase base name
$imgs = @{}
Get-ChildItem $CoversFolder -Recurse -File -ErrorAction SilentlyContinue |
    Where-Object { $_.Extension -match '(?i)\.(png|jpe?g|bmp)$' } |
    ForEach-Object { $imgs[$_.BaseName.ToLower()] = $_.FullName }
Write-Host "$($imgs.Count) cover images found."

$games = Get-ChildItem $roms -Recurse -File |
    Where-Object { $_.Extension -match '(?i)\.(nes|gb|gbc|sms|gg)$' }

$done = 0
foreach ($g in $games) {
    $key = $g.BaseName.ToLower()
    if (-not $imgs.ContainsKey($key)) { continue }
    try {
        $src = [System.Drawing.Image]::FromFile($imgs[$key])
        $ratio = [Math]::Min($MaxW / $src.Width, $MaxH / $src.Height)
        $w = [int]($src.Width * $ratio); $h = [int]($src.Height * $ratio)
        if ($w -lt 1) { $w = 1 }; if ($h -lt 1) { $h = 1 }
        $bmp = New-Object System.Drawing.Bitmap($w, $h)
        $gfx = [System.Drawing.Graphics]::FromImage($bmp)
        $gfx.InterpolationMode = 'HighQualityBicubic'
        $gfx.DrawImage($src, 0, 0, $w, $h)

        $rect = New-Object System.Drawing.Rectangle 0, 0, $w, $h
        $bd = $bmp.LockBits($rect, 'ReadOnly', 'Format24bppRgb')
        $stride = $bd.Stride
        $buf = New-Object byte[] ($stride * $h)
        [System.Runtime.InteropServices.Marshal]::Copy($bd.Scan0, $buf, 0, $buf.Length)
        $bmp.UnlockBits($bd)

        $out = New-Object byte[] (4 + $w * $h * 2)
        [BitConverter]::GetBytes([uint16]$w).CopyTo($out, 0)
        [BitConverter]::GetBytes([uint16]$h).CopyTo($out, 2)
        $o = 4
        for ($y = 0; $y -lt $h; $y++) {
            $row = $y * $stride
            for ($x = 0; $x -lt $w; $x++) {
                $i = $row + $x * 3
                $b = $buf[$i]; $gr = $buf[$i + 1]; $r = $buf[$i + 2]
                $v = (($r -shr 3) -shl 11) -bor (($gr -shr 2) -shl 5) -bor ($b -shr 3)
                $out[$o] = $v -band 0xFF; $out[$o + 1] = ($v -shr 8) -band 0xFF
                $o += 2
            }
        }
        $dst = [System.IO.Path]::ChangeExtension($g.FullName, ".rgb")
        [System.IO.File]::WriteAllBytes($dst, $out)
        $gfx.Dispose(); $bmp.Dispose(); $src.Dispose()
        $done++
    } catch { Write-Host "skip $($g.Name): $($_.Exception.Message)" }
}
Write-Host "Wrote $done cover files (.rgb)."
