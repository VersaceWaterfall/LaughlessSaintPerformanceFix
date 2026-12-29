# Changes

## 2.2.0 (29 December 2026)

* New: `SaveReuse`. At every autosave the game wrote all 15,000+ records of a save again, though nearly all of them were unchanged. A record that is byte for byte what it was at the last save now gets the bytes it got then.
  The frame of an autosave: 35 -> 28.5 ms on a road, 56.5 -> 50 ms in a town. The first autosave after the game starts has nothing to use again yet and takes about 5 ms longer than in 2.1. About 60 MB more memory. [Details](docs/findings.md#10-records-that-did-not-change-save_reuseh-since-22).
* The README now starts with a measurement of normal play: a ride of 7 minutes across the map at mount speed with the game's own autosaves, the game as it is against the fix, with charts and pictures.
  The ride (`tests/rig/scripts/ride.txt`) and the tool that drew the charts (`tools/charts.py`) are included.
* `experiments/save-in-background.patch` is gone: `SaveReuse` took its place. A newer experiment for the collecting step of a save is in the source, but a released DLL cannot switch it on: [experiments](experiments/README.md).

Checked before release: the offline tests (a real save replayed through the game's code: 25 checks; every single-byte change to a save record noticed: 2,796 of 2,796). In the game: 127 saves compared in full, all identical, through switches during play, saves 0.3 s apart, quick save and load, jumps across the map, the menu, closing right after a save and a 9-minute session. Reuse off against on: faster in 12 of 12 pairs. Four whole-map flights against 2.1: nothing got worse. Then the four rides and four stress flights of the README. No crash in any of these runs. The released DLL was started in a copy of the game: every part installed.

## 2.1.0 (29 December 2026)

* New: `SpreadNPCs`. Near a town the game created up to two characters in one frame, each with its body: 10-20 ms. They now come one at a time. Longest frame past a town 22-28 -> 16-20 ms, at mount speed
  21-22 -> 16-18.5 ms. The same characters; the last of a group is there a fraction of a second later. [Details](docs/findings.md#9-characters-near-towns-fix_npcscpp-since-21).

Checked before release: self-test; 16 on/off laps past towns at two speeds; the same 53 townspeople in four laps; a run limited to 30 fps; a stress run with quick saves and loads. Four whole-map flights: nothing from 2.0 got worse (longest frame 28 -> 23 ms, stutter time -30 %).
A session of 9 minutes with 29 saves, all compared in full and identical. No crash in any run.

## 2.0.0 (29 December 2026), first public version

* Travelling: `NavmeshLinks`, `NavmeshSpread`, `SpreadFish`, `CollisionInSteps`, `KeepPipelines`, `KeepMemoryPools`.
* More FPS with the same picture: `SunShadowCache`, `GpuBatching`.
* Saving: `SaveParallel`; the first three big saves are compared in full instead of one.
* `StreamingCrashGuard` against a crash of the game itself after jumps across the map.
* Off by default: `SmallLookChanges`, `HoldAutosaves`.
* Log: `ProfileHitches` names the functions a long frame was in.

Checked before release: self-test, on/off comparisons, three stability sessions (28 minutes, 91 saves, jumps, quick loads, menu trips, switches changed during play) and three crash guard runs, all without a crash.

## 1.0.0 (28 December 2026), not published

* `SaveNameCache` and `SaveReserve`: autosaves serialised about twice as fast.
