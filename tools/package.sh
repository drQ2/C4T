#!/usr/bin/env bash
# Build the Linux release archives (tar.gz) into dist/.
# Needs trainer/bin/C4Trainer.exe: build it on Windows with trainer/build.ps1, or copy the
# Windows build artifact there first. The game and trainer themselves are the Windows files.
set -euo pipefail

root="$(CDPATH='' cd -- "$(dirname -- "$0")/.." && pwd)"
ver="$(tr -d '[:space:]' < "$root/VERSION")"
dist="$root/dist"
exe="$root/trainer/bin/C4Trainer.exe"

if [ ! -f "$exe" ]; then
    echo "C4Trainer.exe not found at $exe" >&2
    echo "Build it on Windows with trainer/build.ps1, or copy the build artifact there first." >&2
    exit 1
fi

work="$(mktemp -d)"
trap 'rm -rf "$work"' EXIT
mkdir -p "$dist"

# C4Access: the UE4SS mod, the trainer and the documentation.
access="$work/access"
mod="$access/Lava/Binaries/Win64/ue4ss/Mods/C4Access"
mkdir -p "$mod/Scripts" "$access/C4Trainer"
cp "$root/src/C4Access/enabled.txt" "$mod/enabled.txt"
cp "$root"/src/C4Access/Scripts/*.lua "$mod/Scripts/"
cp "$exe" "$access/C4Trainer/C4Trainer.exe"
chmod 755 "$access/C4Trainer/C4Trainer.exe"
cp -R "$root/trainer/gems" "$access/C4Trainer/C4Trainer_gems"
cp "$root/README.md" "$access/C4Access-README.md"
cp "$root/docs/STEAM_DECK.md" "$access/C4Access-STEAM_DECK.md"
cp "$root/LICENSE" "$access/C4Access-LICENSE.txt"
tar -czf "$dist/C4Access-$ver-linux.tar.gz" -C "$access" \
    Lava C4Trainer C4Access-README.md C4Access-STEAM_DECK.md C4Access-LICENSE.txt

# Skip Intro: the Linux installer is executable in the archive.
skip="$work/skip/C4SkipIntro"
mkdir -p "$skip"
cp "$root/skip-intro/Game.ini" "$skip/Game.ini"
cp "$root/skip-intro/install.sh" "$skip/install.sh"
cp "$root/skip-intro/README.md" "$skip/README.md"
cp "$root/LICENSE" "$skip/LICENSE.txt"
chmod 755 "$skip/install.sh"
tar -czf "$dist/C4SkipIntro-$ver-linux.tar.gz" -C "$work/skip" C4SkipIntro

ls -lh "$dist/C4Access-$ver-linux.tar.gz" "$dist/C4SkipIntro-$ver-linux.tar.gz"
