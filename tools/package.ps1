# Build the Windows release zips into dist\ (zip paths use forward slashes, so they extract correctly on Linux too).
# The Linux tar.gz archives are built by tools/package.sh from the same C4Trainer.exe.
#   powershell -ExecutionPolicy Bypass -File tools\package.ps1 [-NoBuild]
param([switch]$NoBuild)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.IO.Compression, System.IO.Compression.FileSystem
$root = Split-Path -Parent $PSScriptRoot
$ver = (Get-Content (Join-Path $root 'VERSION') -Raw).Trim()
$dist = Join-Path $root 'dist'
New-Item -ItemType Directory -Force $dist | Out-Null
if (-not $NoBuild) { & (Join-Path $root 'trainer/build.ps1') | Out-Null }

$exe = Join-Path $root 'trainer/bin/C4Trainer.exe'
if (-not (Test-Path $exe)) { throw "C4Trainer.exe was not found at $exe. Build it on Windows first." }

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
    @{ src = (Join-Path $root 'src/C4Access/enabled.txt'); name = "$mod/enabled.txt" },
    @{ src = $exe; name = 'C4Trainer/C4Trainer.exe' },
    @{ src = (Join-Path $root 'README.md'); name = 'C4Access-README.md' },
    @{ src = (Join-Path $root 'docs/STEAM_DECK.md'); name = 'C4Access-STEAM_DECK.md' },
    @{ src = (Join-Path $root 'LICENSE'); name = 'C4Access-LICENSE.txt' }
)
Get-ChildItem (Join-Path $root 'src/C4Access/Scripts') -Filter '*.lua' -File |
    Sort-Object Name |
    ForEach-Object { $e += @{ src = $_.FullName; name = "$mod/Scripts/$($_.Name)" } }
# Hidden-gem guides for the trainer (FluffyCobra, used with permission): C4Trainer_gems next to the exe.
$gems = Join-Path $root 'trainer/gems'
Get-ChildItem $gems -Recurse -File |
    Sort-Object FullName |
    ForEach-Object {
        $rel = $_.FullName.Substring($gems.Length + 1).Replace([string][char]92, '/')
        $e += @{ src = $_.FullName; name = "C4Trainer/C4Trainer_gems/$rel" }
    }
New-Zip (Join-Path $dist "C4Access-$ver-windows.zip") $e

$s = @()
foreach ($n in 'Game.ini', 'install.ps1', 'README.md') {
    $s += @{ src = (Join-Path $root "skip-intro/$n"); name = "C4SkipIntro/$n" }
}
$s += @{ src = (Join-Path $root 'LICENSE'); name = 'C4SkipIntro/LICENSE.txt' }
New-Zip (Join-Path $dist "C4SkipIntro-$ver-windows.zip") $s
