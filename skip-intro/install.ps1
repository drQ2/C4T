# C4 Skip Intro (Windows). Removes the Activision / Toys for Bob / HSL / Unreal logo movies at startup.
#   install.ps1            install
#   install.ps1 -Uninstall put everything back
# How: the engine skips a startup movie whose file is missing, so the 4 logo files are renamed to *.mp4.skipintro
# (nothing is deleted), and Game.ini tells the engine not to wait for movies. Steam "Verify files" also undoes the rename.
param([switch]$Uninstall, [string]$Game = 'C:\Program Files (x86)\Steam\steamapps\common\Crash Bandicoot 4')
$ErrorActionPreference = 'Stop'
$movies = Join-Path $Game 'Lava\Content\Movies'
$cfg = Join-Path $env:LOCALAPPDATA 'CrashBandicoot4\Saved\Config\WindowsNoEditor\Game.ini'
$here = $PSScriptRoot
if (Get-Process CrashBandicoot4 -ErrorAction SilentlyContinue) { throw 'Close Crash Bandicoot 4 first.' }
foreach ($n in 'BumperATVI', 'BumperTFB', 'Bumper_HSL_Sting', 'BumperUnreal') {
    $on = Join-Path $movies "$n.mp4"; $off = "$on.skipintro"
    if ($Uninstall) { if (Test-Path $off) { Move-Item $off $on -Force; "restored $n" } }
    else { if (Test-Path $on) { Move-Item $on $off -Force; "skipped $n" } elseif (Test-Path $off) { "$n already skipped" } }
}
New-Item -ItemType Directory -Force (Split-Path $cfg) | Out-Null
$bak = "$cfg.pre-skipintro"
if ($Uninstall) {
    if (Test-Path $bak) { Move-Item $bak $cfg -Force; 'Game.ini restored' }
} else {
    if ((Test-Path $cfg) -and -not (Test-Path $bak)) { Copy-Item $cfg $bak }
    $t = (Get-Content (Join-Path $here 'Game.ini') -Raw) -replace "`r?`n", "`r`n"
    [IO.File]::WriteAllText($cfg, $t); 'Game.ini written'
}
