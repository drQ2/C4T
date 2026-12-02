#!/usr/bin/env bash
# C4 Skip Intro (Ally / Bazzite / Steam Deck). Removes the Activision / Toys for Bob / HSL / Unreal logo movies at startup.
#   bash install.sh             install
#   bash install.sh --uninstall put everything back
# Renames the 4 logo movies to *.mp4.skipintro (nothing deleted) and writes Game.ini into the game's Proton prefix.
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
steam="$HOME/.local/share/Steam"
# Game folder: whichever Steam library has it
game=""
for lib in "$steam" $(grep -o '"path"[[:space:]]*"[^"]*"' "$steam/steamapps/libraryfolders.vdf" | cut -d'"' -f4); do
    [ -d "$lib/steamapps/common/Crash Bandicoot 4/Lava" ] && game="$lib/steamapps/common/Crash Bandicoot 4" && break
done
[ -n "$game" ] || { echo "Crash Bandicoot 4 not found"; exit 1; }
# Prefix: the one Steam actually uses has the newest user.reg
prefix=$(ls -t "$steam"/steamapps/compatdata/1378990/pfx/user.reg /run/media/*/*/steamapps/compatdata/1378990/pfx/user.reg 2>/dev/null | head -1 | xargs -r dirname)
[ -n "$prefix" ] || { echo "Proton prefix for 1378990 not found (run the game once first)"; exit 1; }
if pgrep -f 'Win64/[C]rashBandicoot4' >/dev/null; then echo "Close Crash Bandicoot 4 first."; exit 1; fi
movies="$game/Lava/Content/Movies"
cfgdir="$prefix/drive_c/users/steamuser/AppData/Local/CrashBandicoot4/Saved/Config/WindowsNoEditor"
cfg="$cfgdir/Game.ini"
for n in BumperATVI BumperTFB Bumper_HSL_Sting BumperUnreal; do
    on="$movies/$n.mp4"; off="$on.skipintro"
    if [ "${1:-}" = "--uninstall" ]; then [ -f "$off" ] && mv -f "$off" "$on" && echo "restored $n"
    else
        if [ -f "$on" ]; then mv -f "$on" "$off" && echo "skipped $n"; elif [ -f "$off" ]; then echo "$n already skipped"; fi
    fi
done
mkdir -p "$cfgdir"
if [ "${1:-}" = "--uninstall" ]; then
    [ -f "$cfg.pre-skipintro" ] && mv -f "$cfg.pre-skipintro" "$cfg" && echo "Game.ini restored"
else
    [ -f "$cfg" ] && [ ! -f "$cfg.pre-skipintro" ] && cp -p "$cfg" "$cfg.pre-skipintro"
    sed 's/$/\r/' "$here/Game.ini" > "$cfg" && echo "Game.ini written to $cfg"
fi
