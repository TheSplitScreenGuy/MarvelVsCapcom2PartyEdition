# Builds build\MvC2PartySetup.exe (future-work item 23): src\installer\installer.cpp + the mod's files appended
# (payload format: see installer.cpp). Run after src\party\build.ps1 (it takes the DLLs / editor from build\).
# Stages come from the game folder (the current versions, TheSplitScreenGuy's own edits included).
# The decoded MvC2 stages (decoded-*) go in as recipes (2026-12-17, src\tools\stagerecipe.py): the installer rebuilds their
# pictures and models from the player's own game_50.arc (src\installer\rebuild.h). Needs python (numpy, PIL) here, not there.
#   powershell -ExecutionPolicy Bypass -File src\tools\makeinstaller.ps1
#   -OnlyCore [-Out <exe>]: a small test installer without the optional stage sets, palettes and music
#   -OnlyCore -TracksTest: the same + the extra music tracks, to test that option
#   -OnlyCore -Cps2Test: the same + the arcade stage sets (their recipes), to test the CPS2 rebuild
#   Also makes the Steam Deck / Linux installer (build\MvC2PartySetup-SteamDeck, same payload) unless -NoLinux.
# The arcade stages (xmcota-, msh-, xvsf-, mvs-, mvc-) also go in as recipes (2026-12-18, src\tools\cps2recipe.py; the first run
# takes about 10 minutes, then only changed stages are made again; build\recipes\<id>.key).
param([switch]$OnlyCore, [string]$Out = '', [string]$Game = '', [switch]$NoLinux, [switch]$Cps2Test, [switch]$TracksTest)
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'gamepath.ps1')
if (-not $Game) { $Game = Get-MvcGameDir }   # finds the game through Steam (or $env:MVC2_GAME)
$root = Resolve-Path (Join-Path $PSScriptRoot '..\..')
$bdir = Join-Path $root 'build'   # (not $out: PowerShell names ignore case, -Out is the result)
$obj = Join-Path $bdir 'obj\installer'
New-Item -ItemType Directory -Force $obj | Out-Null
$vc = 'C:\Program Files (x86)\Microsoft Visual Studio\2019\Community\VC\Auxiliary\Build\vcvars64.bat'
$exe = if ($Out) { $Out } else { Join-Path $bdir 'MvC2PartySetup.exe' }
$srcDir = Join-Path $root 'src\installer'
$cmd = "`"$vc`" >nul 2>nul && cd /d `"$srcDir`" && rc /nologo /fo `"$obj\installer.res`" installer.rc && cl /nologo /W4 /O2 /MT /EHsc /std:c++17 /DUNICODE /D_UNICODE /Fo`"$obj\\`" installer.cpp /link /SUBSYSTEM:WINDOWS /DEPENDENTLOADFLAG:0x800 /OUT:`"$exe`" `"$obj\installer.res`" user32.lib shell32.lib ole32.lib advapi32.lib gdi32.lib windowscodecs.lib"
cmd /c $cmd
if ($LASTEXITCODE -ne 0) { throw "installer build failed ($LASTEXITCODE)" }

# Stage groups (2026-12-16: one option per stage set): decoded-* = Hero Clash fixes for built-in stages (0, always),
# xmcota-* = COTA (2), msh-* = MSH (4), xvsf-* = XvSF (5), mvs-* = MSHvSF (6), mvc-* = MvC (7), every other stage = ours (1).
# Test stages (*-test, in the TEST tab) = the optional example stages (8, TheSplitScreenGuy 2026-12-16).
$items = New-Object System.Collections.Generic.List[object]
function Add-Item($group, $rel, $path) { $items.Add([pscustomobject]@{ G = $group; Rel = $rel; Path = $path }) }
Add-Item 0 'xinput1_3.dll' (Join-Path $bdir 'xinput1_3.dll')
Add-Item 0 'dinput8.dll' (Join-Path $bdir 'dinput8.dll')
Add-Item 0 'party_editor.exe' (Join-Path $bdir 'party_editor.exe')
$edDir = Join-Path $root 'src\editor'   # (with subfolders: the guide's pictures are in guide\)
Get-ChildItem $edDir -File -Recurse | % { Add-Item 0 ("party_editor\" + $_.FullName.Substring($edDir.Length + 1)) $_.FullName }
# (party_stages\stage_XX.bmp, the game's 17 stages' pictures, are no longer shipped: the installer draws them from the rebuilt decoded-* stages, thumbinstall.h; 2026-12-19)
Add-Item 0 'party_editor\LICENSE.txt' (Join-Path $root 'LICENSE')
Add-Item 0 'party_editor\THIRD-PARTY-NOTICES.txt' (Join-Path $root 'THIRD-PARTY-NOTICES.txt')
Get-ChildItem (Join-Path $root 'src\monitor') -Filter *.png | % { Add-Item 0 "party_monitor\$($_.Name)" $_.FullName }   # screen 2 placeholders
# (2026-12-17, TheSplitScreenGuy: the Deck install had no new Abyss art) The Abyss forms' winner art and Abyss 2 / 3 select-tile faces,
# made as src\party\build.ps1 -Install makes them (keep the face boxes the same as there): party_palettes\<18|19|1A>\art\_default\.
$abyss = Join-Path $obj 'abyss'
foreach ($n in 1..3) {
    $png = Join-Path $root "src\party\art\abyss$($n)_winner.png"
    # not in the public repo (TheSplitScreenGuy's own art): without it the Abyss forms keep the game's winner art
    if (-not (Test-Path $png)) { Write-Warning "no $png - Abyss $n winner art left out"; continue }
    $ch = '{0:X2}' -f (0x17 + $n)
    $dir = Join-Path $abyss $ch
    New-Item -ItemType Directory -Force $dir | Out-Null
    python -I (Join-Path $PSScriptRoot 'bosswinner.py') $png (Join-Path $dir 'winner.bin') | Out-Null
    if ($LASTEXITCODE -ne 0) { throw "bosswinner.py failed for Abyss $n" }
    Add-Item 0 "party_palettes\$ch\art\_default\winner.bin" (Join-Path $dir 'winner.bin')
    $box = @{ 2 = @(300, 38, 210); 3 = @(545, 235, 200) }[$n]
    if ($box) {
        python -I (Join-Path $PSScriptRoot 'bossface.py') $png (Join-Path $dir 'face.bin') $box[0] $box[1] $box[2] | Out-Null
        if ($LASTEXITCODE -ne 0) { throw "bossface.py failed for Abyss $n" }
        Add-Item 0 "party_palettes\$ch\art\_default\face.bin" (Join-Path $dir 'face.bin')
    }
}
$musicIds = @{}
$recipes = Join-Path $bdir 'recipes'
New-Item -ItemType Directory -Force $recipes | Out-Null
python (Join-Path $PSScriptRoot 'stagerecipe.py') all (Join-Path $Game 'party_stages\custom') $recipes
if ($LASTEXITCODE -ne 0) { throw 'a decoded stage has no exact recipe (see above): installer not built' }
# (2026-12-18) The arcade stages (xmcota- msh- xvsf- mvs- mvc-) too: src\tools\cps2recipe.py, from the players' ROMs in game_NN.arc.
# A stage ending in -test stays plain files (it is in the examples group).
if (-not $OnlyCore -or $Cps2Test) {
    python (Join-Path $PSScriptRoot 'cps2recipe.py') all (Join-Path $Game 'party_stages\custom') $recipes $Game
    if ($LASTEXITCODE -ne 0) { throw 'an arcade stage has no exact recipe (see above): installer not built' }
}
# Stages that never ship: they stay in the game folder, only the installers leave them out. Every other stage of our own must be
# listed in src\installer\stages.txt (2026-12-28): a private or unfinished one can't go in by itself.
$neverShip = @('test-hills', 'gilded-throne', 'hyperspace-strike', 'twinfall-vigil', 'zz-video-test')
$okStages = @(Get-Content (Join-Path $srcDir 'stages.txt') | % { $_.Trim() } | ? { $_ -and -not $_.StartsWith('#') })
$notListed = @()
foreach ($d in Get-ChildItem (Join-Path $Game 'party_stages\custom') -Directory) {
    if ($neverShip -contains $d.Name -or $d.Name -like 'zz-*') { continue }   # zz-* = temporary test stages
    $sj = Join-Path $d.FullName 'stage.json'
    if (-not (Test-Path $sj)) { continue }
    $json = [IO.File]::ReadAllText($sj)
    $g = switch -regex ($d.Name) { '-test$' { 8 } '^decoded-' { 0 } '^xmcota-' { 2 } '^msh-' { 4 } '^xvsf-' { 5 } '^mvs-' { 6 } '^mvc-' { 7 } default { 1 } }
    if ($OnlyCore -and $g -ne 0 -and -not ($Cps2Test -and $g -in 2, 4, 5, 6, 7)) { continue }
    if ($g -in 1, 8 -and $okStages -notcontains $d.Name) { $notListed += $d.Name; continue }
    if ($d.Name -like 'decoded-*') { Add-Item 0 "party_stages\custom\$($d.Name).recipe" (Join-Path $recipes "$($d.Name).recipe") }
    elseif ($g -in 2, 4, 5, 6, 7) {
        $rp = Join-Path $recipes "$($d.Name).recipe"
        if (-not (Test-Path $rp)) { throw "no recipe for $($d.Name)" }
        Add-Item $g "party_stages\custom\$($d.Name).recipe" $rp
    }
    else { Get-ChildItem $d.FullName -File | ? { $_.Extension -in '.json', '.png', '.obj', '.wav' -and ($_.Name -notmatch '(?i)bak|before' -or $json.Contains($_.Name)) -and
        ($_.Name -notmatch '^layer-mx.*\.png$' -or $json.Contains($_.Name)) } |   # (2026-12-17) editor pictures no layer uses any more stay out
        % { Add-Item $g "party_stages\custom\$($d.Name)\$($_.Name)" $_.FullName } }
    $m = [regex]::Match($json, '"music"\s*:\s*"([^"\\]+)"')
    if ($m.Success) { $musicIds[$m.Groups[1].Value] = $g }
}
if ($notListed) { throw "not in src\installer\stages.txt (approve them there, or add them to `$neverShip): $($notListed -join ', ')" }
# The stages' own music tracks (party_music\<id>.wav + their tracks.txt lines; the installer merges tracks.txt)
$mdir = Join-Path $Game 'party_music'
$lines = if (Test-Path "$mdir\tracks.txt") { Get-Content "$mdir\tracks.txt" } else { @() }
$add = @()
foreach ($id in $musicIds.Keys) {
    $wav = Join-Path $mdir "$id.wav"
    $line = $lines | ? { $_ -like "$id|*" } | select -First 1
    if ((Test-Path $wav) -and $line) { Add-Item $musicIds[$id] "party_music\$id.wav" $wav; $add += $line }
}
if ($add) { $tmp = Join-Path $obj 'tracks.txt'; [IO.File]::WriteAllText($tmp, ($add -join "`r`n") + "`r`n"); Add-Item 1 'party_music\tracks.txt' $tmp }
# (2026-12-23) Extra music tracks (10): the songs that no stage uses. Only ids listed in src\installer\extra-tracks.txt ship, so a
# song someone added in the editor (maybe not ours to share) never goes in by itself.
if (-not $OnlyCore -or $TracksTest) {
    $used = @{}
    foreach ($sj in Get-ChildItem (Join-Path $Game 'party_stages\custom') -Directory | % { Join-Path $_.FullName 'stage.json' } | ? { Test-Path $_ }) {
        $m = [regex]::Match([IO.File]::ReadAllText($sj), '"music"\s*:\s*"([^"\\]+)"')
        if ($m.Success) { $used[$m.Groups[1].Value] = 1 }
    }
    $listed = Get-Content (Join-Path $srcDir 'extra-tracks.txt') | % { $_.Trim() } | ? { $_ -and -not $_.StartsWith('#') }
    $extra = @()
    foreach ($line in $lines | ? { $_ -like '*|*' }) {
        $id = $line.Split('|')[0]
        if ($used[$id]) { continue }
        if ($listed -notcontains $id) { Write-Warning "song $id belongs to no stage and is not in extra-tracks.txt: left out"; continue }
        $wav = Join-Path $mdir "$id.wav"
        if (-not (Test-Path $wav)) { Write-Warning "no $wav"; continue }
        Add-Item 10 "party_music\$id.wav" $wav; $extra += $line
    }
    if ($extra) { $tmp = Join-Path $obj 'tracks-extra.txt'; [IO.File]::WriteAllText($tmp, ($extra -join "`r`n") + "`r`n"); Add-Item 10 'party_music\tracks.txt' $tmp }
}
# Named palettes (9): party_palettes\named\<CH>\*.json from the game folder (made by src\tools\namedpalettes.py)
$named = Join-Path $Game 'party_palettes\named'
if ((Test-Path $named) -and -not $OnlyCore) { Get-ChildItem $named -Directory | % { $ch = $_.Name; Get-ChildItem $_.FullName -Filter *.json | % { Add-Item 9 "party_palettes\named\$ch\$($_.Name)" $_.FullName } } }
$menu = Join-Path $bdir 'menu.arc'; $menuOrig = Join-Path $bdir 'menu.arc.orig'
# (2026-12-19, docs\capcom-content-audit.md) The 8-tile menu ships as a patch, not as the game's menu.arc: menupatch.py
# takes the 8-tile layout from build\menu.arc (carousel8.py's) as a delta against the original's game_select_2 + our own
# Party tile picture (partytile.py); the installer applies it to the player's own menu.arc (src\installer\menupatch.h).
$menuPatch = $null
if ((Test-Path $menu) -and (Test-Path $menuOrig)) {
    $tile = Join-Path $obj 'party_tile.tex'; $menuPatch = Join-Path $obj 'menu.arc.partypatch'
    python (Join-Path $PSScriptRoot 'partytile.py') $tile | Out-Null
    if ($LASTEXITCODE -ne 0) { throw 'partytile.py failed: installer not built' }
    # (2026-12-20) the real tile is made on the player's PC from their own box art + our text overlay (partytile.py);
    # party_tile.tex above is the fallback
    $overlay = Join-Path $obj 'party_tile_overlay.png'
    python (Join-Path $PSScriptRoot 'partytile.py') --overlay $overlay | Out-Null
    if ($LASTEXITCODE -ne 0) { throw 'partytile.py --overlay failed: installer not built' }
    python (Join-Path $PSScriptRoot 'menupatch.py') make $menuOrig $menu $tile $menuPatch $overlay
    if ($LASTEXITCODE -ne 0) { throw 'menupatch.py make failed: installer not built' }
    python (Join-Path $PSScriptRoot 'menupatch.py') check $menuOrig $menu $tile $menuPatch $overlay
    if ($LASTEXITCODE -ne 0) { throw 'the menu patch does not rebuild the 8-tile menu: installer not built' }
}

# Append the payload, compressed (2026-12-17, src\tools\packfiles.py): meta first (the installer needs menuOrigSize before menu.arc), then the files.
$list = New-Object System.Collections.Generic.List[string]
$list.Add("255`tbuilt`t$(Get-Date -Format 'yyyy-MM-dd')")
if ($menuPatch) { $list.Add("3`tnativeDX11x64\arc\pc\menu.arc.partypatch`t$menuPatch") }
$n = @{}
foreach ($it in $items) { $list.Add("$($it.G)`t$($it.Rel)`t$($it.Path)"); $n[[int]$it.G] = 1 + [int]$n[[int]$it.G] }
$lst = Join-Path $obj 'payload.tsv'
[IO.File]::WriteAllLines($lst, $list)
python (Join-Path $PSScriptRoot 'packfiles.py') $exe $lst
if ($LASTEXITCODE -ne 0) { throw 'packing failed: the installer is not complete' }
$mb = [math]::Round((Get-Item $exe).Length / 1MB, 1)
Write-Output "built $exe ($mb MB): files per group - mod $($n[0]), ours $($n[1]), COTA $($n[2]), MSH $($n[4]), XvSF $($n[5]), MSHvSF $($n[6]), MvC $($n[7]), examples $($n[8]), named palettes $($n[9]), extra tracks $($n[10]); menu patch $([bool]$menuPatch)"
# (2026-12-17) The Steam Deck / Linux installer from the same payload: <exe name>-SteamDeck next to it (makelinuxinstaller.ps1, needs Zig in tools-ext\).
if (-not $NoLinux) {
    $linux = Join-Path (Split-Path $exe) ([IO.Path]::GetFileNameWithoutExtension($exe) + '-SteamDeck')
    & (Join-Path $PSScriptRoot 'makelinuxinstaller.ps1') -Exe $exe -Out $linux
}
