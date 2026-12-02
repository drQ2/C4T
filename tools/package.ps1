# Build the release zips into dist\ (zip paths use forward slashes, so they extract correctly on Linux too).
#   powershell -ExecutionPolicy Bypass -File tools\package.ps1 [-NoBuild]
param([switch]$NoBuild)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.IO.Compression, System.IO.Compression.FileSystem
$root = Split-Path -Parent $PSScriptRoot
$ver = (Get-Content (Join-Path $root 'VERSION') -Raw).Trim()
$dist = Join-Path $root 'dist'
New-Item -ItemType Directory -Force $dist | Out-Null
if (-not $NoBuild) { & (Join-Path $root 'trainer\build.ps1') | Out-Null }

function New-Zip($path, $entries) {   # entries: @(@{ src = <file>; name = <path in zip> }, ...)
    if (Test-Path $path) { Remove-Item $path }
    $zip = [System.IO.Compression.ZipFile]::Open($path, 'Create')
    try {
        foreach ($e in $entries) {
            [System.IO.Compression.ZipFileExtensions]::CreateEntryFromFile($zip, $e.src, $e.name, 'Optimal') | Out-Null
        }
    } finally { $zip.Dispose() }
    Get-Item $path | Select-Object Name, Length
}

$mod = 'Lava/Binaries/Win64/ue4ss/Mods/C4Access'
$e = @(
    @{ src = "$root\src\C4Access\enabled.txt"; name = "$mod/enabled.txt" },
    @{ src = "$root\trainer\bin\C4Trainer.exe"; name = 'C4Trainer/C4Trainer.exe' },
    @{ src = "$root\README.md"; name = 'C4Access-README.md' },
    @{ src = "$root\docs\STEAM_DECK.md"; name = 'C4Access-STEAM_DECK.md' },
    @{ src = "$root\LICENSE"; name = 'C4Access-LICENSE.txt' }
)
foreach ($f in Get-ChildItem "$root\src\C4Access\Scripts\*.lua") { $e += @{ src = $f.FullName; name = "$mod/Scripts/$($f.Name)" } }
# Hidden-gem guides for the trainer (FluffyCobra, used with permission): C4Trainer_gems next to the exe.
$gems = Join-Path $root 'trainer\gems'
foreach ($f in Get-ChildItem $gems -Recurse -File) {
    $rel = $f.FullName.Substring($gems.Length + 1).Replace([string][char]92, '/')
    $e += @{ src = $f.FullName; name = "C4Trainer/C4Trainer_gems/$rel" }
}
New-Zip (Join-Path $dist "C4Access-$ver.zip") $e

$s = @()
foreach ($n in 'Game.ini', 'install.ps1', 'install.sh', 'README.md') { $s += @{ src = "$root\skip-intro\$n"; name = "C4SkipIntro/$n" } }
$s += @{ src = "$root\LICENSE"; name = 'C4SkipIntro/LICENSE.txt' }
New-Zip (Join-Path $dist "C4SkipIntro-$ver.zip") $s
