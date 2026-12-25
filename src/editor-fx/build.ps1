# Builds src\editor\fx.wasm: the stage effects (src\party\atmos.cpp) for the Stage editor's preview. Run it again after
# changing the effects in atmos.cpp. Uses the Zig compiler of the Steam Deck installer (tools-ext\).
param([string]$Zig = '')
$root = Split-Path (Split-Path $PSScriptRoot)
if (-not $Zig) { $Zig = Join-Path $root 'tools-ext\zig-x86_64-windows-0.17.1\zig.exe' }
if (-not (Test-Path $Zig)) { throw "Zig not found ($Zig)" }
$out = Join-Path $root 'src\editor\fx.wasm'
$a = @('c++', '-target', 'wasm32-wasi', '-mexec-model=reactor', '-std=c++20', '-O2', '-s', '-fno-exceptions', '-fno-rtti', '-w',
       '-I', (Join-Path $PSScriptRoot 'shim'), '-I', (Join-Path $root 'src\party'), '-o', $out, (Join-Path $PSScriptRoot 'fx.cpp'))
& $Zig @a
if ($LASTEXITCODE -ne 0) { throw "zig build failed ($LASTEXITCODE)" }
"built $out ($((Get-Item $out).Length) bytes)"
