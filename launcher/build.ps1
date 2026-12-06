# Builds the Triforce launcher: one self-contained file per system.
#   powershell -NoProfile -ExecutionPolicy Bypass -File launcher\build.ps1 -Version v0.6.0 [-Rid win-x64|linux-x64|all]
# Output: launcher\out\TriforceSetup.exe (Windows; the release asset old installs update onto) and launcher\out\triforce-launcher (Linux).
param([string]$Version = 'dev', [string]$Rid = 'all', [string]$Dotnet = 'D:\src\tools\dotnet\dotnet.exe')
$ErrorActionPreference = 'Stop'
$here = Split-Path -Parent $MyInvocation.MyCommand.Path; $repo = Split-Path -Parent $here
$gen = Join-Path $here 'App\obj\gen'; New-Item -ItemType Directory -Force $gen | Out-Null
$env:DOTNET_CLI_TELEMETRY_OPTOUT = '1'; $env:DOTNET_NOLOGO = '1'

# ---- the icon: our crest (assets\triforce.png) centred in a square, PNG entries 16..256 (as setup\build.ps1) ----
Add-Type -AssemblyName System.Drawing
function Square([System.Drawing.Image]$src, [int]$s) {
    $b = New-Object System.Drawing.Bitmap $s, $s, ([System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
    $g = [System.Drawing.Graphics]::FromImage($b); $g.InterpolationMode = 'HighQualityBicubic'; $g.PixelOffsetMode = 'HighQuality'
    $k = [math]::Min($s / $src.Width, $s / $src.Height); $w = $src.Width * $k; $h = $src.Height * $k
    $g.DrawImage($src, [single](($s - $w) / 2), [single](($s - $h) / 2), [single]$w, [single]$h); $g.Dispose(); return $b
}
# ((Triforce, 12-05) the small entries (16 to 32 px) a touch crisper and fuller in colour (an unsharp mask of 3 x 3 and 15% more
# saturation, on the colour premultiplied by its alpha so the clear edge adds no dark rim): the crest's stones and the Christmas
# crest's hat still read at 16 px. Alpha is left as drawn)
function Crisp([System.Drawing.Bitmap]$b, [double]$amount, [double]$sat) {
    $w = $b.Width; $h = $b.Height
    $d = $b.LockBits((New-Object System.Drawing.Rectangle 0, 0, $w, $h), 'ReadWrite', [System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
    $n = $d.Stride * $h; $px = New-Object byte[] $n
    [Runtime.InteropServices.Marshal]::Copy($d.Scan0, $px, 0, $n)
    $p = New-Object 'double[]' ($w * $h * 3)
    for ($y = 0; $y -lt $h; $y++) { for ($x = 0; $x -lt $w; $x++) { $i = $y * $d.Stride + $x * 4; $a = $px[$i + 3] / 255.0
        for ($c = 0; $c -lt 3; $c++) { $p[($y * $w + $x) * 3 + $c] = $px[$i + $c] * $a } } }
    $k = @(1, 2, 1)
    for ($y = 0; $y -lt $h; $y++) { for ($x = 0; $x -lt $w; $x++) {
        $i = $y * $d.Stride + $x * 4; $a = $px[$i + 3] / 255.0; if ($a -le 0) { continue }
        $o = @(0.0, 0.0, 0.0)
        for ($c = 0; $c -lt 3; $c++) { $blur = 0.0
            for ($dy = -1; $dy -le 1; $dy++) { for ($dx = -1; $dx -le 1; $dx++) {
                $yy = [math]::Max(0, [math]::Min($h - 1, $y + $dy)); $xx = [math]::Max(0, [math]::Min($w - 1, $x + $dx))
                $blur += $p[($yy * $w + $xx) * 3 + $c] * $k[$dy + 1] * $k[$dx + 1] } }
            $v = $p[($y * $w + $x) * 3 + $c]; $o[$c] = $v + $amount * ($v - $blur / 16.0) }
        $l = 0.114 * $o[0] + 0.587 * $o[1] + 0.299 * $o[2]   # (B, G, R)
        for ($c = 0; $c -lt 3; $c++) { $v = ($l + $sat * ($o[$c] - $l)) / $a; $px[$i + $c] = [byte][math]::Max(0, [math]::Min(255, [math]::Round($v))) } } }
    [Runtime.InteropServices.Marshal]::Copy($px, 0, $d.Scan0, $n); $b.UnlockBits($d); return $b
}
$crest = [System.Drawing.Image]::FromFile((Join-Path $repo 'assets\triforce.png'))
$sizes = 16, 20, 24, 32, 40, 48, 64, 96, 128, 256
$pngs = foreach ($s in $sizes) { $ms = New-Object IO.MemoryStream; $bm = Square $crest $s; if ($s -le 32) { $bm = Crisp $bm $(if ($s -le 20) { 0.8 } else { 0.55 }) 1.15 }
    $bm.Save($ms, [System.Drawing.Imaging.ImageFormat]::Png); , $ms.ToArray() }
(Square $crest 256).Save((Join-Path $gen 'triforce.png'), [System.Drawing.Imaging.ImageFormat]::Png)
$ico = New-Object IO.MemoryStream; $bw = New-Object IO.BinaryWriter $ico
$bw.Write([uint16]0); $bw.Write([uint16]1); $bw.Write([uint16]$sizes.Count); $off = 6 + 16 * $sizes.Count
for ($i = 0; $i -lt $sizes.Count; $i++) { $s = $sizes[$i]; $d = if ($s -ge 256) { 0 } else { $s }
    $bw.Write([byte]$d); $bw.Write([byte]$d); $bw.Write([byte]0); $bw.Write([byte]0); $bw.Write([uint16]1); $bw.Write([uint16]32)
    $bw.Write([uint32]$pngs[$i].Length); $bw.Write([uint32]$off); $off += $pngs[$i].Length }
foreach ($p in $pngs) { $bw.Write($p) }; $bw.Flush(); [IO.File]::WriteAllBytes((Join-Path $gen 'triforce.ico'), $ico.ToArray()); $crest.Dispose()

# ---- publish ----
$out = Join-Path $here 'out'; New-Item -ItemType Directory -Force $out | Out-Null
$numeric = if ($Version -match '(\d+)\.(\d+)\.(\d+)') { "$($Matches[1]).$($Matches[2]).$($Matches[3])" } else { '0.0.0' }
$common = @('-c', 'Release', "-p:Version=$numeric", "-p:InformationalVersion=$Version", "-p:TriforceVersion=$Version", '-nowarn:MSB3277', '-v', 'q')
if ($Rid -in 'all', 'win-x64') {
    & $Dotnet publish (Join-Path $here 'App\Triforce.Launcher.csproj') -f net10.0-windows -r win-x64 -o (Join-Path $out 'win') @common
    if ($LASTEXITCODE) { throw 'windows publish failed' }
    Copy-Item (Join-Path $out 'win\TriforceSetup.exe') $out -Force
}
if ($Rid -in 'all', 'linux-x64') {
    & $Dotnet publish (Join-Path $here 'App\Triforce.Launcher.csproj') -f net10.0 -r linux-x64 -o (Join-Path $out 'linux') @common
    if ($LASTEXITCODE) { throw 'linux publish failed' }
    Copy-Item (Join-Path $out 'linux\triforce-launcher') $out -Force
    Copy-Item (Join-Path $gen 'triforce.png') (Join-Path $out 'triforce.png') -Force
}
Get-ChildItem $out -File | ForEach-Object { '{0,-24} {1,8:N1} MB' -f $_.Name, ($_.Length / 1MB) }
