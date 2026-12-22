# Changelog

## 1.0.0 (2026-12-02)

First public release. Tested on Crash Bandicoot 4 Steam build 9629143 with UE4SS v4.0.0, on Windows 11 and on a
ROG Xbox Ally (Bazzite, Proton), through a full playthrough.

- Trainer (`C4Trainer.exe`): one controller-friendly screen with live stats; keyboard, mouse and touch work too.
  Handheld mode draws it full screen at a chosen resolution (sharp in Steam Game Mode).
- Crash: invincibility, infinite double jump (Cortex: unlimited air jumps, also out of crate/enemy bounces, and
  unlimited air dashes), moon jump, run speed.
- Aku Aku: pick a mask level, keep the mask after hits.
- Crates: break all (counts for the score), crate locator (hold L2 / Tab to see crates through walls; spread over
  several frames so it doesn't stutter on handhelds).
- Level: freeze or set the death count, game speed, finish level.
- Time trial: freeze or set the clock, set what each time crate gives (a saved best time can never go negative).
- Hidden gems page in the trainer: every level's hidden gem (normal and N.Verted) with pictures, from
  FluffyCobra's Steam guides; opens on the level being played.
- License: CC BY-NC-SA 4.0 (non-commercial; changes must use the same license).
- Skip Intro: separate installer (Windows and Linux) that removes the startup logo movies. On Linux it finds
  the game library (including paths with spaces) and the Proton prefix on the internal drive or an SD card.
