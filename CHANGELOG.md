# Changes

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
