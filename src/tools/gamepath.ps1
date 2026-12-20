# Finds MARVEL vs. CAPCOM Fighting Collection (Steam app 2634890) on any PC, so no script names a fixed folder.
# Dot-source it:   . (Join-Path $PSScriptRoot 'gamepath.ps1')        (from src\party: '..\tools\gamepath.ps1')
#   Get-MvcGameDir     the game folder
#   Get-MvcBackupDir   where scripts put dated backups
# Order: the MVC2_GAME environment variable, then every Steam library (Steam's libraryfolders.vdf).
# Backups: the MVC2_BACKUP environment variable, else <project>\backups (ignored by git).

$script:MvcAppId = '2634890'

function Get-MvcSteamDir {
    foreach ($k in 'HKCU:\Software\Valve\Steam', 'HKLM:\SOFTWARE\WOW6432Node\Valve\Steam', 'HKLM:\SOFTWARE\Valve\Steam') {
        $p = Get-ItemProperty $k -ErrorAction SilentlyContinue
        foreach ($v in @($p.SteamPath, $p.InstallPath)) { if ($v -and (Test-Path $v)) { return (Resolve-Path $v).Path } }
    }
    foreach ($d in "${env:ProgramFiles(x86)}\Steam", "$env:ProgramFiles\Steam") { if (Test-Path $d) { return $d } }
    return $null
}

function Get-MvcGameDir {
    if ($env:MVC2_GAME -and (Test-Path $env:MVC2_GAME)) { return $env:MVC2_GAME }
    $steam = Get-MvcSteamDir
    if (-not $steam) { throw 'Steam not found: set the MVC2_GAME environment variable to the game folder' }
    $libs = @($steam)
    $vdf = Join-Path $steam 'steamapps\libraryfolders.vdf'
    if (Test-Path $vdf) {
        foreach ($m in [regex]::Matches((Get-Content $vdf -Raw), '"path"\s+"([^"]+)"')) { $libs += $m.Groups[1].Value -replace '\\\\', '\' }
    }
    foreach ($lib in ($libs | Select-Object -Unique)) {
        $acf = [IO.Path]::Combine($lib, 'steamapps', "appmanifest_$script:MvcAppId.acf")   # (no Join-Path: a library on a missing drive must not error)
        if ([IO.File]::Exists($acf)) {
            $dir = [regex]::Match([IO.File]::ReadAllText($acf), '"installdir"\s+"([^"]+)"').Groups[1].Value
            $game = [IO.Path]::Combine($lib, 'steamapps', 'common', $dir)
            if ($dir -and [IO.Directory]::Exists($game)) { return $game }
        }
    }
    throw 'MARVEL vs. CAPCOM Fighting Collection not found in any Steam library: set MVC2_GAME to the game folder'
}

function Get-MvcBackupDir {
    if ($env:MVC2_BACKUP) { return $env:MVC2_BACKUP }
    return (Join-Path (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path 'backups')
}
