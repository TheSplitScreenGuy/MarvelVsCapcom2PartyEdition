# Builds build\MvC2PartySetup-SteamDeck (2026-12-17): the Linux / Steam Deck installer, src\installer\installer_linux.cpp
# compiled with Zig as one static x86_64 Linux program, + the SAME payload as the Windows installer (copied from the
# end of build\MvC2PartySetup.exe, so both installers carry identical files). makeinstaller.ps1 calls this at its end.
#   powershell -ExecutionPolicy Bypass -File src\tools\makelinuxinstaller.ps1 [-Exe <windows setup>] [-Out <file>] [-WinTest]
# -WinTest also builds build\obj\installer-linux\setup-wintest.exe: the same Linux code built for Windows (MinGW) with the
# payload, to run the install logic here against a scratch folder (it doesn't check for the game running there).
# Zig: tools-ext\zig-x86_64-windows-0.17.1 (from ziglang.org, SHA-256 checked); -Zig <zig.exe> for another one.
param([string]$Exe = '', [string]$Out = '', [string]$Zig = '', [switch]$WinTest)
$ErrorActionPreference = 'Stop'
$root = Resolve-Path (Join-Path $PSScriptRoot '..\..')
$bdir = Join-Path $root 'build'
if (-not $Exe) { $Exe = Join-Path $bdir 'MvC2PartySetup.exe' }
if (-not $Out) { $Out = Join-Path $bdir 'MvC2PartySetup-SteamDeck' }
if (-not $Zig) { $Zig = Join-Path $root 'tools-ext\zig-x86_64-windows-0.17.1\zig.exe' }
if (-not (Test-Path $Zig)) { throw "Zig not found ($Zig): download zig-x86_64-windows from ziglang.org into tools-ext\" }
$obj = Join-Path $bdir 'obj\installer-linux'
New-Item -ItemType Directory -Force $obj | Out-Null
$src = Join-Path $root 'src\installer\installer_linux.cpp'

function Build($target, $file, $extra) {
    $a = @('c++', '-target', $target, '-O2', '-std=c++17', '-Wno-bitwise-op-parentheses', '-o', $file, $src) + $extra
    & $Zig @a
    if ($LASTEXITCODE -ne 0) { throw "zig build for $target failed ($LASTEXITCODE)" }
}
# Appends the Windows installer's payload (records + trailer "MVC2PTY2" + u64 offset of the first record) to $prog.
function AddPayload($prog, $dst) {
    $in = [IO.File]::OpenRead($Exe)
    try {
        $t = New-Object byte[] 16
        $in.Seek(-16, 'End') | Out-Null
        if ($in.Read($t, 0, 16) -ne 16 -or [Text.Encoding]::ASCII.GetString($t, 0, 8) -ne 'MVC2PTY2') { throw "$Exe has no payload" }
        $first = [BitConverter]::ToUInt64($t, 8)
        $end = $in.Length - 16
        $progBytes = [IO.File]::ReadAllBytes($prog)
        $o = [IO.File]::Create($dst)
        try {
            $o.Write($progBytes, 0, $progBytes.Length)
            $in.Seek([int64]$first, 'Begin') | Out-Null
            $buf = New-Object byte[] (4MB)
            $left = $end - [int64]$first
            while ($left -gt 0) {
                $n = $in.Read($buf, 0, [int][math]::Min($buf.Length, $left))
                if ($n -le 0) { throw 'short read' }
                $o.Write($buf, 0, $n); $left -= $n
            }
            $o.Write([Text.Encoding]::ASCII.GetBytes('MVC2PTY2'), 0, 8)
            $o.Write([BitConverter]::GetBytes([uint64]$progBytes.Length), 0, 8)
        } finally { $o.Close() }
    } finally { $in.Close() }
}

$elf = Join-Path $obj 'MvC2PartySetup-SteamDeck.elf'
Build 'x86_64-linux-musl' $elf @('-static', '-s')
AddPayload $elf $Out
$mb = [math]::Round((Get-Item $Out).Length / 1MB, 1)
Write-Output "built $Out ($mb MB; program $([math]::Round((Get-Item $elf).Length / 1KB)) KB + the payload of $(Split-Path $Exe -Leaf))"
if ($WinTest) {
    $wexe = Join-Path $obj 'setup-wintest-bare.exe'
    Build 'x86_64-windows-gnu' $wexe @()
    AddPayload $wexe (Join-Path $obj 'setup-wintest.exe')
    Write-Output "built $(Join-Path $obj 'setup-wintest.exe') (Windows test build)"
}
