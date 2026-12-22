# C4 Skip Intro

Removes the Activision, Toys for Bob, HSL and Unreal logo movies when Crash Bandicoot 4 starts, so the game goes straight to its loading bar and the title screen.

It is separate from C4Access and the trainer, and doesn't need UE4SS.

## Install

The release for your platform contains the installer: `C4SkipIntro-<version>-windows.zip` or
`C4SkipIntro-<version>-linux.tar.gz`. Extract it, then run:

| Where | Command |
|---|---|
| Windows | `powershell -ExecutionPolicy Bypass -File C4SkipIntro\install.ps1` |
| Steam Deck / Bazzite / SteamOS | `bash C4SkipIntro/install.sh` |

From a source checkout the scripts are in `skip-intro/` (`bash skip-intro/install.sh` on Linux).

To remove it, run the same command with `-Uninstall` on Windows or `--uninstall` on Linux.

If the game isn't in the default Steam folder on Windows, add `-Game "D:\SteamLibrary\steamapps\common\Crash Bandicoot 4"`. The Linux script finds the game library by itself.

Close the game before you install or uninstall.

## How it works

The logos are the engine's startup movies. They play while the game is still loading, which is before any UE4SS mod can run, so no script mod can skip them.

The installer does two things:

1. **Renames the 4 logo files.** In `Lava/Content/Movies`, `BumperATVI`, `BumperTFB`, `Bumper_HSL_Sting` and `BumperUnreal` become `*.mp4.skipintro`. Nothing is deleted. Unreal skips a startup movie whose file is missing.
2. **Writes `Game.ini`.** It goes into the game's user config folder and tells the engine not to wait for movies and to let them be skipped. The previous `Game.ini` is kept as `Game.ini.pre-skipintro`.

The config folder is:
- **Windows:** `%LOCALAPPDATA%\CrashBandicoot4\Saved\Config\WindowsNoEditor\`
- **Linux:** the same path inside the game's Proton prefix.

**After a game update or "Verify integrity of game files":** Steam puts the movie files back. Run the installer again.

Saves are never touched.

## Verified (2026-11-25)

| Device | Result |
|---|---|
| PC | Mods are ready about 11 s after launch, down from about 50 s. The game reaches the title screen normally. |
| ROG Ally (Bazzite) | Screenshots of a full launch show no logos, and the title screen appears at about 20 s. |
