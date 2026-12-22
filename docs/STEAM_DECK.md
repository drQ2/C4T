# C4Access on Steam Deck / Bazzite / SteamOS

Tested on a ROG Xbox Ally running Bazzite (Steam Game Mode, Proton). A Steam Deck works the same way.

## 1. Copy the files

Find the game folder: in Desktop Mode, Steam → Crash Bandicoot 4 → Manage → Browse local files. Download
`C4Access-<version>-linux.tar.gz` from [Releases](https://github.com/drQ2/C4T/releases/latest) and extract it into
the game folder, for example:

```bash
tar -xzf ~/Downloads/C4Access-1.0.0-linux.tar.gz -C "/path/to/Crash Bandicoot 4"
```

The archive adds `Lava/` and `C4Trainer/`. Then, as on Windows:

1. UE4SS v4.0.0 into `Lava/Binaries/Win64/` (`dwmapi.dll` + `ue4ss/`).
2. From UE4SS's `zCustomGameConfigs.zip` → `Crash Bandicoot 4`: `VTableLayout.ini` and `UE4SS-settings.ini` into
   `Lava/Binaries/Win64/ue4ss/`.
3. The archive's `Lava/Binaries/Win64/ue4ss/Mods/C4Access/` is the mod.
4. The `C4Trainer` folder can live anywhere you like, for example `~/Desktop/Cheats/` (keep `C4Trainer_gems`
   next to the exe).

## 2. Make Proton load UE4SS

UE4SS loads through `dwmapi.dll`, and Proton uses its own copy of that DLL unless told otherwise. Pick one:

**A. Launch option** (simplest, if you don't use CheatDeck). Steam → Crash Bandicoot 4 → Properties → Launch
Options:

```
WINEDLLOVERRIDES="dwmapi=n,b" %command%
```

**B. In the game's Proton prefix** (works with CheatDeck, which replaces the launch options). With the game
**closed**, in a Desktop Mode terminal:

```bash
PFX=~/.local/share/Steam/steamapps/compatdata/1378990/pfx
cp "$PFX/user.reg" "$PFX/user.reg.before-c4access"
grep -q '"dwmapi"=' "$PFX/user.reg" || sed -i '/^\[Software\\\\Wine\\\\DllOverrides\]/a "dwmapi"="native,builtin"' "$PFX/user.reg"
grep -A3 'DllOverrides\]' "$PFX/user.reg"
```

The last line should show `"dwmapi"="native,builtin"`. If the game is on an SD card, Steam may still keep the
prefix on the internal drive (the path above); the prefix Steam uses is the one whose `user.reg` changes when you
play. To undo: copy `user.reg.before-c4access` back.

Check it worked: start the game, wait for the title screen, and look for `ue4ss/UE4SS.log` in the game folder with
a line `Mod 'C4Access' has enabled.txt, starting mod`.

## 3. Start the trainer from Game Mode

The easy way is the [CheatDeck](https://github.com/SheffeyG/CheatDeck) Decky plugin: point it at `C4Trainer.exe`
for Crash Bandicoot 4, and it starts the trainer in the same Proton session as the game. Switch between the game
and the trainer with the Steam button.

- **Handheld mode** (TRAINER section): pick your screen's resolution (Steam Deck 1280 x 800, ROG Ally 1920 x 1080)
  so the trainer is drawn full screen and sharp instead of a small window stretched by Game Mode. The choice is
  kept in `C4Trainer.ini` next to the exe.
- **Pause game in trainer** stops the game from reacting to your controller while you use the trainer.
- When you quit, close the trainer too: while it runs, Steam treats the game as still running.

## Skip Intro on Linux

Extract `C4SkipIntro-<version>-linux.tar.gz` and run `bash C4SkipIntro/install.sh` (game closed). It finds the
game library and the Proton prefix by itself; `--uninstall` puts everything back. From a source checkout, run
`bash skip-intro/install.sh` instead.
