# Packs Triforce-Tools.zip, the release asset Triforce Setup downloads: a "tools" folder with everything a build needs.
# ((Triforce, 11-18) and the same in two parts, Triforce-Tools-code.zip and Triforce-Tools-base.zip, with tools/base.list:
# an update fetches the code part alone and keeps the base it has. Publish all three)
#   powershell -File setup\pack_tools.ps1 -Tag v1.0.0 [-Deps D:\src\release\triforce-deps] [-Out setup\out\release]
# From this checkout: nx2, host, gpu, scripts, third_party (tracked files, as they are on disk), the speed profile in work\.
# From -Deps (not in git, too big or binary): python\ (with lz4 numpy capstone unicorn zstandard), cpm\ (Vulkan headers, FFmpeg),
# wgpu-native\, llvm-mingw\ (the compiler; without it a player's PC would need Visual Studio), third_party\ (SDL2.dll, zbic.dll/.lib).
# Built here: RenHDrum's renhdrum.dll (scripts/renhdrum.py build, from third_party/renhdrum with -Deps' llvm-mingw; its pinned
# Rust kept in -Deps\renhdrum-rust), into tools\third_party\renhdrum\, where nx2/build.py copies it beside the player's game.
param(
    [Parameter(Mandatory = $true)][string]$Tag,
    [string]$Deps = 'D:\src\release\triforce-deps',
    [string]$Out = (Join-Path $PSScriptRoot 'out\release'),
    [switch]$AllowNoCompiler,
    [switch]$AllowNoStateList,
    [switch]$AllowNoRenhdrum
)
$ErrorActionPreference = 'Stop'
$repo = Split-Path $PSScriptRoot
foreach ($need in 'python\python.exe', 'cpm', 'wgpu-native') {
    if (-not (Test-Path (Join-Path $Deps $need))) { throw "missing $need in $Deps" }
}
if (-not (Test-Path (Join-Path $Deps 'llvm-mingw\bin\clang.exe')) -and -not $AllowNoCompiler) {
    throw "no llvm-mingw in ${Deps}: players' builds would need Visual Studio. (-AllowNoCompiler packs anyway, for tests)"
}
# (v0.3.5 shipped without them: no prompts folder was made on any player's PC and the Button prompts setting did nothing)
$pins = Get-Content (Join-Path $repo 'nx2\prompt_requirements.txt') | ForEach-Object { ($_ -split '#')[0].Trim() } | Where-Object { $_ }
foreach ($pin in $pins) {
    $n, $v = $pin -split '=='
    $info = Join-Path $Deps ('python\Lib\site-packages\{0}-{1}.dist-info' -f ($n -replace '-', '_'), $v)
    if (-not (Test-Path $info)) { throw "the tools' Python in $Deps lacks $pin (nx2\prompt_requirements.txt): players would get no button prompts" }
}
$stage = Join-Path $Out 'stage'
$tools = Join-Path $stage 'tools'
if (Test-Path $stage) { Remove-Item -Recurse -Force $stage }
New-Item -ItemType Directory -Force $tools | Out-Null

# 1. this checkout's sources (tracked files, working-tree versions)
# (11-13: and assets/triforce.png. nx2/build.py makes the start-up screen's crest from it (nx2/logo_rgba.py), and a source
# tree without the picture builds a screen with the wordmark alone: every pack up to v0.3.5 left the assets folder out, so
# no player's game showed the crest while its shaders were prepared. Reported for AMD cards, where that screen stays longest)
if (-not (Test-Path (Join-Path $repo 'assets\triforce.png') -PathType Leaf)) { throw 'assets\triforce.png is missing: the tools would build a game without the crest on its start-up screen' }
$files = git -C $repo ls-files -- nx2 host gpu scripts third_party LICENSE assets/triforce.png assets/triforce_assets
foreach ($f in $files) {
    $src = Join-Path $repo $f
    if (-not (Test-Path $src -PathType Leaf)) { continue }
    $dst = Join-Path $tools $f
    New-Item -ItemType Directory -Force (Split-Path $dst) | Out-Null
    Copy-Item $src $dst
}
"sources: $($files.Count) files"

# 1b. ((Triforce, 11-29) RenHDrum: renhdrum.dll, the library host/rumble_renhdrum.c plays a DualSense's voice coils and the
# HD rumble of Switch and Xbox controllers with (Controls > Vibration). Ignored by git, so step 1 never packed it: every
# release from v0.8.0 to v0.8.5.2 had the code and not the library, and every controller fell back to its motors or its own
# HD rumble. Built from the tracked source each pack (the same source gives the same bytes) and checked by the build)
$rhOut = Join-Path $tools 'third_party\renhdrum\renhdrum.dll'
$rhMingw = Join-Path $Deps 'llvm-mingw'
if (Test-Path (Join-Path $rhMingw 'bin\x86_64-w64-mingw32-clang.exe')) {
    & (Join-Path $Deps 'python\python.exe') -I (Join-Path $repo 'scripts\renhdrum.py') build --target windows --llvm-mingw $rhMingw --cache (Join-Path $Deps 'renhdrum-rust') --out $rhOut
    if ($LASTEXITCODE -ne 0 -or -not (Test-Path $rhOut)) {
        if (-not $AllowNoRenhdrum) { throw "RenHDrum was not built (scripts\renhdrum.py build): players' controllers would get no HD haptics. (-AllowNoRenhdrum packs anyway)" }
        "renhdrum: not built (-AllowNoRenhdrum)"
    } else { "renhdrum: {0:N0} bytes, sha256 {1}" -f (Get-Item $rhOut).Length, (Get-FileHash $rhOut -Algorithm SHA256).Hash }
} elseif (-not $AllowNoRenhdrum) {
    throw "no llvm-mingw in $Deps to build RenHDrum with (-AllowNoRenhdrum packs without it)"
} else { "renhdrum: not built (no llvm-mingw, -AllowNoRenhdrum)" }

# 2. the dependencies
foreach ($d in 'python', 'cpm', 'wgpu-native', 'llvm-mingw', 'third_party') {
    $src = Join-Path $Deps $d
    if (Test-Path $src) { robocopy $src (Join-Path $tools $d) /E /NFL /NDL /NJH /NJS /NP | Out-Null; "deps: $d" }
}

# 3. the speed profile (hot functions, link order, play profile, chunk list) and the Triforce icon for the game's exe
$work = Join-Path $tools 'work'
New-Item -ItemType Directory -Force $work | Out-Null
foreach ($n in 'hot_funcs.txt', 'hot_order.txt', 'hookshot_pieces.prof', 'triforce_vk.profdata') {
    if (Test-Path (Join-Path $repo "work\$n")) { Copy-Item (Join-Path $repo "work\$n") $work }
}
# 3b. the pipeline state list (nx2/pipeline_states.py --out work\pipeline_states.bin <lists from play>): nx2/make_game.py puts it
# beside the game as triforce_pipeline_states_shipped.bin and the first start builds its pipelines before the title. Without it
# every player compiles each pipeline when it is first drawn: the stutter of every first visit (v0.2.0 shipped none: "0 shipped"
# in every log). Hashes and draw state only, no game code.
$states = Join-Path $repo 'work\pipeline_states.bin'
if (Test-Path $states) {
    Copy-Item $states $work
    "work: pipeline state list, {0:N0} pipelines" -f (((Get-Item $states).Length - 12) / 528)
} elseif (-not $AllowNoStateList) {
    throw "no work\pipeline_states.bin: players would compile every pipeline in play. Make it with nx2/pipeline_states.py --out (or -AllowNoStateList)"
}
if (Test-Path (Join-Path $repo 'work\image')) { robocopy (Join-Path $repo 'work\image') (Join-Path $work 'image') /E /NFL /NDL /NJH /NJS /NP | Out-Null }

Add-Type -AssemblyName System.Drawing
$crest = [System.Drawing.Image]::FromFile((Join-Path $repo 'assets\triforce.png'))
$sizes = 16, 24, 32, 48, 64, 128, 256
$pngs = foreach ($s in $sizes) {
    $b = New-Object System.Drawing.Bitmap $s, $s, ([System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
    $g = [System.Drawing.Graphics]::FromImage($b); $g.InterpolationMode = 'HighQualityBicubic'; $g.PixelOffsetMode = 'HighQuality'
    $k = [math]::Min($s / $crest.Width, $s / $crest.Height); $w = $crest.Width * $k; $h = $crest.Height * $k
    $g.DrawImage($crest, [single](($s - $w) / 2), [single](($s - $h) / 2), [single]$w, [single]$h); $g.Dispose()
    $ms = New-Object IO.MemoryStream; $b.Save($ms, [System.Drawing.Imaging.ImageFormat]::Png); , $ms.ToArray()
}
$crest.Dispose()
# .ico
$ico = New-Object IO.MemoryStream; $w = New-Object IO.BinaryWriter $ico
$w.Write([uint16]0); $w.Write([uint16]1); $w.Write([uint16]$sizes.Count); $off = 6 + 16 * $sizes.Count
for ($i = 0; $i -lt $sizes.Count; $i++) { $d = $sizes[$i] -band 255; $w.Write([byte]$d); $w.Write([byte]$d); $w.Write([uint16]0); $w.Write([uint16]1); $w.Write([uint16]32); $w.Write([uint32]$pngs[$i].Length); $w.Write([uint32]$off); $off += $pngs[$i].Length }
foreach ($p in $pngs) { $w.Write($p) }; $w.Flush(); [IO.File]::WriteAllBytes((Join-Path $work 'hookshot.ico'), $ico.ToArray())
# .res (as nx2/make_icon.py: RT_ICON entries + RT_GROUP_ICON 1, which the game's window class loads)
function ResEntry([int]$kind, [int]$name, [byte[]]$data, [int]$flags) {
    $m = New-Object IO.MemoryStream; $x = New-Object IO.BinaryWriter $m
    $x.Write([uint32]$data.Length); $x.Write([uint32]32); $x.Write([uint16]0xFFFF); $x.Write([uint16]$kind); $x.Write([uint16]0xFFFF); $x.Write([uint16]$name)
    $x.Write([uint32]0); $x.Write([uint16]$flags); $x.Write([uint16]0x0409); $x.Write([uint32]0); $x.Write([uint32]0)
    $x.Write($data); $pad = (4 - ($data.Length % 4)) % 4; for ($j = 0; $j -lt $pad; $j++) { $x.Write([byte]0) }
    $x.Flush(); , $m.ToArray()
}
$group = New-Object IO.MemoryStream; $gw = New-Object IO.BinaryWriter $group
$gw.Write([uint16]0); $gw.Write([uint16]1); $gw.Write([uint16]$sizes.Count)
for ($i = 0; $i -lt $sizes.Count; $i++) { $d = $sizes[$i] -band 255; $gw.Write([byte]$d); $gw.Write([byte]$d); $gw.Write([uint16]0); $gw.Write([uint16]1); $gw.Write([uint16]32); $gw.Write([uint32]$pngs[$i].Length); $gw.Write([uint16]($i + 1)) }
$gw.Flush()
$res = New-Object IO.MemoryStream
$res.Write(($e = ResEntry 0 0 ([byte[]]@()) 0), 0, $e.Length)
for ($i = 0; $i -lt $sizes.Count; $i++) { $e = ResEntry 3 ($i + 1) $pngs[$i] 0x1010; $res.Write($e, 0, $e.Length) }
$e = ResEntry 14 1 $group.ToArray() 0x1030; $res.Write($e, 0, $e.Length)
[IO.File]::WriteAllBytes((Join-Path $work 'hookshot.res'), $res.ToArray())
"work: profile + Triforce icon"

# 4. the release name, read by nx2/version.py and Triforce Setup
Set-Content (Join-Path $tools 'version.txt') $Tag -Encoding ASCII

# 4b. ((Triforce, 11-18) the base list: the folders that do not change from one release to the next (the compiler, Python, the
# libraries; 95 % of the zip), each file with its size and SHA-256 (setup/Setup.cs Tools.ParseBaseList reads it). Triforce Setup
# then updates tools that hold this base with the code part alone (Triforce-Tools-code.zip, 12 MB) and keeps the base it has;
# Triforce-Tools-base.zip only for tools that do not. third_party and assets hold tracked files, so they stay in the code)
$baseDirs = @('llvm-mingw', 'python', 'cpm', 'wgpu-native') | Where-Object { Test-Path (Join-Path $tools $_) }
$sha = [Security.Cryptography.SHA256]::Create()
$rows = New-Object Collections.Generic.List[string]
$toolsRoot = (Resolve-Path $tools).Path.TrimEnd('\') + '\'
foreach ($d in $baseDirs) {
    foreach ($f in Get-ChildItem (Join-Path $tools $d) -Recurse -File) {
        $rel = $f.FullName.Substring($toolsRoot.Length).Replace('\', '/')
        # ((Triforce, 11-22) not the bundled Python's bytecode caches: Python rewrites them as it runs (launcher Tools.Regenerated),
        # and a listed one at another size stopped v0.7.0's updates of kept bases. They still ship in the zips)
        if ($rel -match '\.pyc$' -or $rel -match '/__pycache__/') { continue }
        $s = [IO.File]::OpenRead($f.FullName)
        try { $h = -join ($sha.ComputeHash($s) | ForEach-Object { $_.ToString('x2') }) } finally { $s.Dispose() }
        $rows.Add("file`t$($f.Length)`t$h`t$rel")
    }
}
$rows.Sort([StringComparer]::Ordinal)
$body = (($baseDirs | ForEach-Object { "dir`t$_" }) + $rows) -join "`n"
$body += "`n"
$id = -join ($sha.ComputeHash([Text.Encoding]::UTF8.GetBytes($body)) | ForEach-Object { $_.ToString('x2') })
[IO.File]::WriteAllText((Join-Path $tools 'base.list'), "triforce-tools-base`t1`nid`t$id`n" + $body, (New-Object Text.UTF8Encoding $false))
"base: $($baseDirs -join ', '): $($rows.Count) files, id $($id.Substring(0, 12))"

# 5. the zips (tools/... inside): the whole one (older Setups, a first install), the code part and the base part
Add-Type -AssemblyName System.IO.Compression, System.IO.Compression.FileSystem
$base = (Resolve-Path $stage).Path.TrimEnd('\') + '\'
$all = Get-ChildItem $tools -Recurse -File
function Test-InBase($f) {
    $rel = $f.FullName.Substring($toolsRoot.Length)
    foreach ($d in $baseDirs) { if ($rel.StartsWith($d + '\', [StringComparison]::OrdinalIgnoreCase)) { return $true } }
    return $false
}
function Write-ToolsZip([string]$zip, $files) {
    if (Test-Path $zip) { Remove-Item $zip }
    # (entries written one by one: Windows PowerShell's CreateFromDirectory names them with backslashes)
    $fs = [IO.File]::Open($zip, 'CreateNew')
    $archive = New-Object IO.Compression.ZipArchive $fs, ([IO.Compression.ZipArchiveMode]::Create)
    foreach ($f in $files) {
        $name = $f.FullName.Substring($base.Length).Replace('\', '/')
        [void][IO.Compression.ZipFileExtensions]::CreateEntryFromFile($archive, $f.FullName, $name, [IO.Compression.CompressionLevel]::Optimal)
    }
    $archive.Dispose(); $fs.Dispose()
    "packed $zip ({0:N1} MB)" -f ((Get-Item $zip).Length / 1MB)
}
Write-ToolsZip (Join-Path $Out 'Triforce-Tools.zip') $all
Write-ToolsZip (Join-Path $Out 'Triforce-Tools-code.zip') ($all | Where-Object { -not (Test-InBase $_) })
Write-ToolsZip (Join-Path $Out 'Triforce-Tools-base.zip') ($all | Where-Object { Test-InBase $_ })
Remove-Item -Recurse -Force $stage
