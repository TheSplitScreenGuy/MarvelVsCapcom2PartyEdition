# Builds src\party -> build\xinput1_3.dll (x64, static CRT).
#   build.ps1 [-Install]   -Install also copies it into the game folder (game must be closed).
param([switch]$Install)
$ErrorActionPreference = 'Stop'
$src = $PSScriptRoot
$root = Resolve-Path (Join-Path $src '..\..')
$out = Join-Path $root 'build'
New-Item -ItemType Directory -Force $out | Out-Null
$vc = 'C:\Program Files (x86)\Microsoft Visual Studio\2019\Community\VC\Auxiliary\Build\vcvars64.bat'
$obj = Join-Path $out 'obj'
New-Item -ItemType Directory -Force $obj | Out-Null
# In-game fighter shader (shaderfx.cpp): compiled here with fxc into a header (no shader compiler needed at run time).
$fxc = 'C:\Program Files (x86)\Windows Kits\10\bin\10.0.18362.0\x64\fxc.exe'
& $fxc /nologo /T ps_5_0 /E main /O3 /Vn g_fighterPs /Fh (Join-Path $src 'fighter_ps.h') (Join-Path $src 'fighter_ps.hlsl') | Out-Null
if ($LASTEXITCODE -ne 0) { throw "fighter shader compile failed ($LASTEXITCODE)" }
& $fxc /nologo /T ps_5_0 /E mainPal /O3 /Vn g_fighterPalPs /Fh (Join-Path $src 'fighter_pal_ps.h') (Join-Path $src 'fighter_ps.hlsl') | Out-Null
if ($LASTEXITCODE -ne 0) { throw "fighter palette shader compile failed ($LASTEXITCODE)" }
& $fxc /nologo /T ps_5_0 /E mainPalBoss /O3 /Vn g_fighterBossPs /Fh (Join-Path $src 'fighter_boss_ps.h') (Join-Path $src 'fighter_ps.hlsl') | Out-Null
if ($LASTEXITCODE -ne 0) { throw "fighter palette shader compile failed ($LASTEXITCODE)" }
& $fxc /nologo /T vs_5_0 /E vs /O3 /Vn g_rimVs /Fh (Join-Path $src 'rim_vs.h') (Join-Path $src 'rim_pass.hlsl') | Out-Null
if ($LASTEXITCODE -ne 0) { throw "rim pass VS compile failed ($LASTEXITCODE)" }
& $fxc /nologo /T ps_5_0 /E ps /O3 /Vn g_rimPs /Fh (Join-Path $src 'rim_ps.h') (Join-Path $src 'rim_pass.hlsl') | Out-Null
if ($LASTEXITCODE -ne 0) { throw "rim pass PS compile failed ($LASTEXITCODE)" }
& $fxc /nologo /T ps_5_0 /E tint /O3 /Vn g_rimTintPs /Fh (Join-Path $src 'rim_tint_ps.h') (Join-Path $src 'rim_pass.hlsl') | Out-Null
if ($LASTEXITCODE -ne 0) { throw "fighter tint PS compile failed ($LASTEXITCODE)" }
& $fxc /nologo /T ps_5_0 /E psHeight /O3 /Vn g_normalHPs /Fh (Join-Path $src 'normal_h_ps.h') (Join-Path $src 'normal_pass.hlsl') | Out-Null
if ($LASTEXITCODE -ne 0) { throw "normal height PS compile failed ($LASTEXITCODE)" }
& $fxc /nologo /T ps_5_0 /E psLight /O3 /Vn g_normalLPs /Fh (Join-Path $src 'normal_l_ps.h') (Join-Path $src 'normal_pass.hlsl') | Out-Null
if ($LASTEXITCODE -ne 0) { throw "normal light PS compile failed ($LASTEXITCODE)" }
& $fxc /nologo /T ps_5_0 /E psSnow /O3 /Vn g_normalSPs /Fh (Join-Path $src 'normal_s_ps.h') (Join-Path $src 'normal_pass.hlsl') | Out-Null
if ($LASTEXITCODE -ne 0) { throw "normal snow PS compile failed ($LASTEXITCODE)" }
$cmd = "`"$vc`" >nul 2>nul && cd /d `"$src`" && cl /nologo /W4 /O2 /MT /LD /EHsc /std:c++17 /Fo`"$obj\\`" party.cpp input.cpp gfx.cpp cursor.cpp vsel.cpp overlay.cpp selui.cpp sprcap.cpp sprdata.cpp editsrv.cpp skins.cpp selgame.cpp sndrep.cpp artrep.cpp gamemute.cpp simul.cpp glassfx.cpp crystal.cpp monitors.cpp assign.cpp onebtn.cpp tourney.cpp robin.cpp robinart.cpp menuovl.cpp colfont.cpp presets.cpp presetui.cpp stageui.cpp shadow.cpp atmos.cpp shaderfx.cpp stagelight.cpp stagecfg.cpp music.cpp drset.cpp hyperbg.cpp selfx.cpp customstage.cpp videolayer.cpp stagesnd.cpp testkeys.cpp fxcolors.cpp boxedit.cpp animedit.cpp xinput_forward.cpp /link /DEF:exports.def /OUT:`"$out\xinput1_3.dll`" /IMPLIB:`"$obj\party.lib`" user32.lib ws2_32.lib shell32.lib ole32.lib windowscodecs.lib dxgi.lib dwmapi.lib msimg32.lib gdi32.lib"
cmd /c $cmd
if ($LASTEXITCODE -ne 0) { throw "DLL build failed ($LASTEXITCODE)" }
Write-Output "built $out\xinput1_3.dll"
$cmd2 = "`"$vc`" >nul 2>nul && cd /d `"$src`" && cl /nologo /W4 /O2 /MT /EHsc /std:c++17 /Fo`"$obj\\`" padprobe.cpp input.cpp xinput_forward.cpp /link /OUT:`"$out\padprobe.exe`" user32.lib"
cmd /c $cmd2
if ($LASTEXITCODE -ne 0) { throw "padprobe build failed ($LASTEXITCODE)" }
Write-Output "built $out\padprobe.exe"
New-Item -ItemType Directory -Force (Join-Path $obj 'off') | Out-Null
# The editor preview's effects kits (src\editor\fx.wasm = atmos.cpp for the page): again when atmos.cpp changed
$fxw = Join-Path $root 'src\editor\fx.wasm'; $fxb = Join-Path $root 'src\editor-fx\build.ps1'
if ((Test-Path $fxb) -and (-not (Test-Path $fxw) -or (Get-Item $fxw).LastWriteTime -lt (Get-Item (Join-Path $src 'atmos.cpp')).LastWriteTime)) {
    try { & $fxb } catch { Write-Warning "fx.wasm not rebuilt, the editor preview keeps the old effects: $_" }
}
# Offline editor (party_editor.exe, offline_main.cpp): the editor server without the game, from <game>\party_cache\editor
$cmdE = "`"$vc`" >nul 2>nul && cd /d `"$src`" && cl /nologo /W4 /O2 /MT /EHsc /std:c++17 /DPARTY_OFFLINE /Fo`"$obj\off\\`" offline_main.cpp offline_stubs.cpp editsrv.cpp presets.cpp fxcolors.cpp stagecfg.cpp stagelight.cpp /link /SUBSYSTEM:WINDOWS /OUT:`"$out\party_editor.exe`" user32.lib ws2_32.lib shell32.lib"
cmd /c $cmdE
if ($LASTEXITCODE -ne 0) { throw "offline editor build failed ($LASTEXITCODE)" }
Write-Output "built $out\party_editor.exe"
# Early loader (dinput8.dll proxy, src\early): loads at process start, captures the game's D3D11 shaders for the
# in-game shaders (shaderfx.cpp). Optional: the mod runs without it.
$early = Join-Path $root 'src\early'
$cmd3 = "`"$vc`" >nul 2>nul && cd /d `"$early`" && cl /nologo /W4 /O2 /MT /LD /EHsc /std:c++17 /Fo`"$obj\\`" early.cpp /link /DEF:early.def /OUT:`"$out\dinput8.dll`" /IMPLIB:`"$obj\early.lib`""
cmd /c $cmd3
if ($LASTEXITCODE -ne 0) { throw "early loader build failed ($LASTEXITCODE)" }
Write-Output "built $out\dinput8.dll"
if ($Install) {
    . (Join-Path $PSScriptRoot '..\tools\gamepath.ps1')   # finds the game through Steam (or $env:MVC2_GAME)
    $game = "$(Get-MvcGameDir)"
    if (Get-Process -Name 'MarvelVsCapcomFightingCollection' -ErrorAction SilentlyContinue) { throw 'close the game before installing' }
    # (2026-12-19) The DLLs log to <game>\logs unless <game>\party_logdir.txt names another folder: here, the project's
    # logs folder, where the test scripts read party.log and the dumps (src\party\logdir.h). Dev PC only: never in an installer.
    [IO.File]::WriteAllText("$game\party_logdir.txt", (Join-Path $root 'logs') + "`r`n")
    Copy-Item "$out\xinput1_3.dll" "$game\xinput1_3.dll" -Force
    Copy-Item "$out\dinput8.dll" "$game\dinput8.dll" -Force   # early loader (in-game shaders)
    # offline editor (no game needed after the first run). While it runs (e.g. sessions editing stages) its file is
    # locked: then the old exe is left in place with a warning (each build differs byte-wise, so no hash check; the
    # editor page itself, party_editor\, is still copied below). Re-install after it quits if editor-server code changed.
    try { Copy-Item "$out\party_editor.exe" "$game\party_editor.exe" -Force -ErrorAction Stop }
    catch { Write-Warning "party_editor.exe is running - old exe left in place (install again after it quits if editsrv code changed)" }
    New-Item -ItemType Directory -Force "$game\party_editor" | Out-Null
    Copy-Item (Join-Path $root 'src\editor\*') "$game\party_editor\" -Force -Recurse   # (-Recurse: the guide's pictures, guide\*.jpg)
    # Screen 2 placeholders for Simultaneous on 2 monitors (monitors.cpp; made by src\tools\monitorart.py)
    if (Test-Path (Join-Path $root 'src\monitor\*.png')) {
        New-Item -ItemType Directory -Force "$game\party_monitor" | Out-Null
        Copy-Item (Join-Path $root 'src\monitor\*.png') "$game\party_monitor\" -Force
    }
    # 8-tile game-select carousel (built by src\tools\carousel8.py + arcpack.py; original kept in build\menu.arc.orig)
    # Stage selector thumbnails (src\tools\stagethumbs.ps1; stageui.cpp reads <game>\party_stages\stage_XX.bmp)
    if (Test-Path (Join-Path $root 'src\stages\*.bmp')) {
        New-Item -ItemType Directory -Force "$game\party_stages" | Out-Null
        Copy-Item (Join-Path $root 'src\stages\*.bmp') "$game\party_stages\" -Force
    }
    $arc = Join-Path $root 'build\menu.arc'
    if (Test-Path $arc) { Copy-Item $arc "$game\nativeDX11x64\arc\pc\menu.arc" -Force }
    # Abyss forms' default winner art (src\party\art\abyss<n>_winner.png -> party_palettes\<18|19|1A>\art\_default\winner.bin)
foreach ($n in 1..3) {
    $png = Join-Path $root "src\party\art\abyss$($n)_winner.png"
    if (-not (Test-Path $png)) { continue }
    $dir = Join-Path $game ("party_palettes\{0:X2}\art\_default" -f (0x17 + $n))
    New-Item -ItemType Directory -Force $dir | Out-Null
    python -I (Join-Path $root 'src\tools\bosswinner.py') $png (Join-Path $dir 'winner.bin') | Out-Null
    # select-tile face (Abyss 2 / 3 only; TheSplitScreenGuy: Abyss 1's tile stays): square box x0 y0 size in the winner picture
    $box = @{ 2 = @(300, 38, 210); 3 = @(545, 235, 200) }[$n]
    if ($box) { python -I (Join-Path $root 'src\tools\bossface.py') $png (Join-Path $dir 'face.bin') $box[0] $box[1] $box[2] | Out-Null }
}
Write-Output "installed to $game"
}
