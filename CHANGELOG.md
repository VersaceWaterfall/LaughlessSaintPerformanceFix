# Changes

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
