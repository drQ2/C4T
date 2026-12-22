# C4Access: cheats and assists for Crash Bandicoot 4

A trainer and a UE4SS mod for **Crash Bandicoot 4: It's About Time** (Steam, PC), that also run on the
**Steam Deck and other Linux handhelds** (Bazzite / SteamOS, Proton). It is built for controller use: everything
is on one screen and the button hints follow the input you use.

It also includes **Skip Intro**, a small separate mod that removes the four logo movies at startup.

## Download

Download the release for your platform from [GitHub Releases](https://github.com/drQ2/C4T/releases/latest):

| File | Platform |
|---|---|
| `C4Access-<version>-windows.zip` | Windows 10/11 |
| `C4Access-<version>-linux.tar.gz` | Steam Deck / Bazzite / SteamOS (Proton) |
| `C4SkipIntro-<version>-windows.zip` | Windows |
| `C4SkipIntro-<version>-linux.tar.gz` | Steam Deck / Bazzite / SteamOS (Proton) |

The trainer is the same Windows program on both platforms; on Linux it runs inside the game's Proton prefix.

## What it does

The trainer (`C4Trainer.exe`) is the control panel. The mod (`C4Access`) runs inside the game and does the work.
Cheats only work while the trainer is open; close it and every cheat turns off.

| Section | Options |
|---|---|
| **Crash** | Invincibility · Infinite double jump (Cortex: unlimited air jumps and air dashes) · Moon jump (higher jumps) · Run speed |
| **Aku Aku mask** | Get any mask level (Aku Aku, Gold, Invulnerable) · Keep mask (it comes back after every hit) |
| **Crates** | Break all crates (the game's own break: loot and score count) · Crate locator: hold **L2** (keyboard: **Tab**) to see every crate through walls |
| **Level** | Freeze death counter · Set death count · Game speed (slow motion to 3x) · Finish level |
| **Time trial** | Freeze clock · Set clock · What each time crate (1, 2, 3 s) gives, 0-60 s |
| **Trainer** | Pause the game while the trainer is in front · Handheld mode (full screen at a fixed resolution, sharp in Steam Game Mode) · All cheats off |

The trainer also shows live stats: level, deaths, mask, crates, wumpa and the time-trial clock.

**Hidden gems page** (LB / RB to switch): where every level's hidden gem is, in normal and N.Verted mode, with
the guide's pictures. It opens on the level you're playing. The guides are by
[FluffyCobra](#credits), included with permission.

## What ends up in your save

The cheats work live in memory and the mod keeps its own state, never in the save files. But the game itself
saves some results, and those include what the cheats changed:

- **Finish level** ends the level the normal way, so it counts as a finish.
- The **death count** of a level is saved by the game when the level ends.
- **Time-trial** records and relics earned with clock or crate cheats are saved like any other run.

If you care about a clean save, back up `%LOCALAPPDATA%\CrashBandicoot4\Saved\SaveGames` first, or only use
those options on a copy of your save.

## Requirements

- Crash Bandicoot 4: It's About Time, **Steam** version (tested on build 9629143). The game has no online
  mode, so there is no anti-cheat to worry about.
- **UE4SS v4.0.0** with the official Crash Bandicoot 4 game config (see Install).
- Windows 10/11, or Linux with Proton (Steam Deck, Bazzite, SteamOS).

## Install (Windows)

1. **UE4SS:** download `UE4SS v4.0.0` from the [UE4SS releases](https://github.com/UE4SS-RE/RE-UE4SS/releases) and
   extract it into `Crash Bandicoot 4\Lava\Binaries\Win64\` (you get `dwmapi.dll` and a `ue4ss` folder there).
2. **Crash 4 config for UE4SS** (required, or the game crashes about 45 s after launch): from the same release, take
   `zCustomGameConfigs.zip`, open its `Crash Bandicoot 4` folder and copy `VTableLayout.ini` and `UE4SS-settings.ini`
   into `Lava\Binaries\Win64\ue4ss\`.
3. **C4Access:** extract `C4Access-<version>-windows.zip` into the game folder (`Crash Bandicoot 4\`), so that
   `Lava\Binaries\Win64\ue4ss\Mods\C4Access\enabled.txt` exists.
4. **Trainer:** the `C4Trainer` folder can live anywhere; keep `C4Trainer_gems` next to `C4Trainer.exe` (without it
   the trainer still works, just without the Hidden gems page). Start the game, then the trainer. It finds the game and the mod
   by itself; the dot top-right turns green when they're connected.

## Install (Steam Deck / Bazzite / SteamOS)

See [docs/STEAM_DECK.md](docs/STEAM_DECK.md): `C4Access-<version>-linux.tar.gz` has the same files, plus one Proton
setting so UE4SS loads, and how to start the trainer next to the game from Game Mode.

## Skip Intro

Removes the Activision, Toys for Bob, HSL and Unreal logos at startup (the game reaches the title screen about
30 s sooner). It doesn't need UE4SS or the trainer. Download `C4SkipIntro-<version>-windows.zip` or
`C4SkipIntro-<version>-linux.tar.gz`; see [skip-intro/README.md](skip-intro/README.md).

## Uninstall

- C4Access: delete `Lava\Binaries\Win64\ue4ss\Mods\C4Access`.
- UE4SS: delete `Lava\Binaries\Win64\dwmapi.dll` and `Lava\Binaries\Win64\ue4ss`.
- Skip Intro: run its installer with `-Uninstall` (Windows) or `--uninstall` (Linux).
- Steam's "Verify integrity of game files" also restores everything the mods replaced.

## Troubleshooting

| Problem | Fix |
|---|---|
| Game crashes ~45 s after launch | The Crash 4 config for UE4SS is missing: step 2 of Install. |
| Trainer says "Waiting for the mod" | UE4SS isn't loading. Check `Lava\Binaries\Win64\ue4ss\UE4SS.log` exists and lists `C4Access`. On Linux, see the Proton setting in the Deck guide. |
| An option says "Coming soon" | The mod in the game is older than the trainer. Install both from the same release. |
| Crash reports | `%LOCALAPPDATA%\CrashBandicoot4\Saved\Crashes\` (on Linux, inside the game's Proton prefix). |

## Building from source

- **Mod:** plain Lua (UE4SS), no build step: `src/C4Access/`.
- **Trainer:** one C++ file, Win32 + GDI+. Needs Visual Studio 2022 with the C++ desktop workload:
  `powershell -ExecutionPolicy Bypass -File trainer\build.ps1` builds `trainer\bin\C4Trainer.exe` (static CRT, so it
  also runs under Proton without extra installs).
- **Release files:** `powershell -ExecutionPolicy Bypass -File tools\package.ps1` puts the Windows zips in `dist\`.
  On Linux, `bash tools/package.sh` turns the same `C4Trainer.exe` into the `.tar.gz` releases. Pushing a
  `v<version>` tag makes GitHub Actions build and attach all of them; see [docs/RELEASING.md](docs/RELEASING.md).

How the trainer and mod talk: the trainer writes `trainer_state.json` (settings plus a heartbeat) and
`commands.txt` (one-off actions) into the mod's folder; the mod writes `status.txt`. No network, no injection: the
mod runs through UE4SS, the trainer only reads and writes those files.

## Credits

- [UE4SS](https://github.com/UE4SS-RE/RE-UE4SS) (MIT) and its Crash Bandicoot 4 game config.
- Hidden gem guides: text and pictures by **FluffyCobra**, from their Steam guides
  [Crash 4 - Normal Hidden Gems](https://steamcommunity.com/sharedfiles/filedetails/?id=2877002359) and
  [Crash 4 - N.Verted Hidden Gems](https://steamcommunity.com/sharedfiles/filedetails/?id=2880721747). They are not covered by this project's license. I will comply with any take-down requests from FluffyCobra.
- AI usage: deepseek-v4-flash-1017 used for the crate locator, UI, movie-skip, and light coding help, directed and
  play-tested by the author on PC and on a ROG Xbox Ally running Bazzite.
- Crash Bandicoot is a trademark of Activision. This is an unofficial fan project; it contains no game files.

## License

[CC BY-NC-SA 4.0](https://creativecommons.org/licenses/by-nc-sa/4.0/), see [LICENSE](LICENSE): free to share and
change for non-commercial use, with credit to drQ2 and changes under the same license. **No commercial use**
(no selling it, no paywalls). The hidden gem guide data in `trainer/gems/` belongs to FluffyCobra; it is not covered by this license. (see credits)
