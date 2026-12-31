# Changes

## 2.4.0 (31 December 2026)

This version has one aim: a flat frame-time line while you travel. On the ride of the README (7 minutes across the map at mount speed,
the game's own autosaves) the longest frame is now 12-13 ms, against 64 ms with 2.3 and 154-155 ms in the game as it is.
Frames over 16.7 ms in the ride: 173-183 in the game as it is, none with the fix. Average FPS 150 -> 180, 1 % low 63 -> 129.

* New: **autosaves wait until you stand still** (`AutosaveMode`, new section `[Autosaves]`). An autosave is one long frame: 150-200 ms in the
  game as it is, 24-38 ms since 2.3. No version made it short enough not to show in the middle of a ride, so it now waits for a moment
  in which a long frame does not show: when you have stood still for a second, or when you leave the game's window. A save that has waited
  5 minutes is made anyway (`AutosaveMaxWaitSec`). `AutosaveMode=0` is the game's own timing, `2` makes no automatic saves except at level
  changes and, as a safety net, when you leave the game's window and the last save is more than two minutes old (`AutosaveSafetyNet`). Your own saves, quick saves and level-change saves are never held, and nothing is saved at a moment the game itself would refuse.
  **This is the first setting of the fix that changes when the game saves.** While a save waits it does not exist yet: if you die or the game
  crashes in that time, you go back to the save before it. What a save contains is unchanged. `HoldAutosaves` of earlier versions is gone.
  In the ride the game asked for one save; it waited 279-281 s and was made one second after the ride ended: one frame of 74 ms, standing.
* New: `LumenUpload`. A wood or a meadow is one mesh with up to a million copies. When the light of a single one changed, the game wrote a
  table entry for every copy again: about 80 million entries in 5 seconds of forest, 2.5-6 ms each time. Now only what changed is written.
  This was the largest source of small ticks: frames of 8.3 ms or more in a forest flight 76 -> 10 and 56 -> 5 (two tests). The fix can
  compare its table with the game's own, entry by entry: a first version failed that check and was corrected; the final one had no wrong entry
  in two forest flights and in a whole 7-minute ride (65,121 meshes handled by card, 1.4 billion entries not written again).
* New: `SceneUploadThreads`. When a mesh with tens of thousands of copies comes into view, the game let one thread write their places and
  waited for it. The engine's own code for several threads now takes over: longest frame at two such places 12-13 -> 8.3-8.5 ms.
* New: `CalmSkyLight`. The game rebuilt the sun and the moon about ten times a second for changes of 0.01 % in their light shafts, 2.5-3.3 ms
  each time. They now stay while the change is below 1 %. Pictures with and without that step differ no more than two pictures without it.
* New: `SpreadAreaUnload`. An area that stays behind you leaves a few objects at a time instead of all in one frame (15-22 ms). If the game
  saves while an area is half gone, the rest of it goes first, so a save never holds half an area.
* New: `CollisionTreeInSteps` and `LoadingInSteps`: two steps of loading an area that took about 6 and 7 ms in one frame are spread over several.
  `CollisionInSteps` now also deletes the collision of a leaving wood in steps.
* `SpreadFish` now covers fishing areas too (7.6-9.3 -> 1.9-2.1 ms per step).
* New: `LumenListRoom`: a list of Lumen's that the game moved as a whole in the middle of a journey (about 18 ms) gets its room at the start.
* New: `SaveWarmup` and `SaveQuietFinish`. The first save after loading is prepared during the first seconds of play (its frame 38 -> 24 ms
  in a village), and the memory a save gives back to Windows goes back on a thread of its own (the frame after a save 1-2 ms shorter).
* New, off, your choice: `ShaderCachePlain`. Now and then Windows writes its shader cache file back in the middle of play and the game
  waits for it: 194-230 ms in three measurements here, because Windows keeps that file compressed. With the setting on the file is
  unpacked once (about 6 seconds at the first start) and the wait is 23-39 ms. Off by default because it changes a file outside the game's
  folder (`%LOCALAPPDATA%\D3DSCache`).
* New: `KeepFrameMemory`. The renderer freed a 128 MB block of scratch video memory and fetched it again 26 times in a 7-minute ride; it
  now keeps it (about 0.2 GB more video memory, and unlike `KeepMemoryPools` it does not let go when memory is short: set it to 0 on a card
  at its limit). Whether this is what ended the rare single frames of 24-30 ms in which neither thread worked is not proven: none was seen
  in the five rides made with it, and before it about one ride in three had one.
* The test rig writes its log beside the game: a single write could take 15 ms and the rig then measured its own log (test builds only).

Tried and left out: leaving an object out while its shader compiles (`SkipDrawWhileCompiling`: never came into play in its test);
autosaves while a menu is open (`AutosaveInMenus`: the game then refused a later save, not explained); the engine's own switch for
spreading area removal (replaced by `SpreadAreaUnload`, which also guards saves); a tick of 0.5 ms ten times a second from the sun's
shadow (too small).

Corrections to what the README said for 2.3: "every stutter left in the ride is an autosave" was wrong for two of the four rides, which
each had one frame of 24-25 ms that was not a save; and the ride script made the game save five or six times where normal play has
about two. The ride now uses only the saves the game makes itself. The README also said that most automated tests ran with SCSKiller present:
its file was loaded into the game, but it never wrote its log in the test folder and was most likely idle in all of them. What is known
about the two together comes from two play sessions of the author's with version 2.0 (README, "Works with").

Measured, not a part of the fix: with 2.4.0 and a frame cap of 144 fps, 99 of 100 frames of the ride took 6.94-7.00 ms (README,
"Flatter still"). The fix sets no cap.

Checked before release: 63 game sessions in a test copy of the game (4.8 hours of game time), no crash. 140 big saves compared in full
with the game's own output, all identical, among them saves begun while an area was leaving and saves held by the new timing. A 13-minute
session of mixed play with every save compared: 10 of 10 identical, and the ordinary frame did not get longer. The whole 7-minute ride
with the Lumen table compared entry by entry: no wrong entry. The same frozen scene with every fix off and on differs by 0.36-0.57 of 255
brightness steps, two pictures with every fix off by 0.39-0.62. The worst-case flight against 2.3: better on every line. Offline tests:
43 of 43, with the game's code at its usual address and at another.

Not tested: mounts (the test rig cannot ride one; that a waiting save is made when you stop while mounted follows from the code only),
bosses, quest scenes, co-op, other PCs. Built and tested in one night by an AI; independent AI readers reviewed the autosave timing three
times, the area and save changes twice and the Lumen, physics, loading and scene changes twice, and their findings were fixed. No human
has read it.

## 2.3.0 (30 December 2026)

* New: `SaveGatherParallel`. Before a save is written the game turns every character, container and other object near you into save data, one after the other on the game thread: two thirds of what 2.2 left of an
  autosave's frame. That part now runs on the save threads once the game has gone through all of them. The objects' own "prepare for save" events stay where they were.
  The frame of an autosave, 2.2 against 2.3: 28.3 -> 24.1 ms on a road, 49.5 -> 38.5 ms in a town. The save file is the same.
  Safeguards: only kinds of objects whose data is plain and whose code was read; in the first save of a session every such object is done both ways and compared, after that 1 in 32; a kind that ever gives other bytes
  is left to the game, and the setting then stays off on that PC; in the first three big saves on each game version nothing is moved at all. The second autosave of a session is therefore about 8 ms longer than in 2.2, once.
  [Details](docs/findings.md#11-collecting-on-several-threads-save_gathercpp-since-23).
* `SaveReserve` now also keeps the buffers a save is written into from one save to the next: 1.9 ms of the numbers above. About 16 MB of memory.
* Measured for the first time: play instead of travel. The test rig can now play the character (menus, walking, fights, doors, chests, dialogue, quick save and load): `tests/rig/play.cpp`, scripts `tests/rig/scripts/play_*.txt`.
  The game saves the moment a fight ends: that frame is 144-155 ms in the game as it is and about 30 ms with the fix. On foot and at doors the long frames are gone (sprinting through a town: 61 -> 15 ms).
  Menus are not helped: opening the map is 50-110 ms every time, the save menu 62-75 ms. [The table](docs/findings.md#12-real-play-measured-for-23).
* The experiment of 2.2 is this release's `SaveGatherParallel`; `experiments/` has nothing in it at the moment.
* Found, not changed yet: with `GpuBatching` closing the map takes about 10 ms longer and now and then adds a frame of 62-66 ms (one of its four engine settings, worth about 1 % of the FPS; so since 2.0).
* The offline test (`tests/selftest.exe`) failed one check when Windows loaded the game's exe at an unusual address: the test's own made-up code found no free memory next to it. A fault of the test, found while
  building this release; it now searches further, and `selftest ... elsewhere` runs it at such an address on purpose.

Checked before release: in 78 test sessions (about six hours) 541 saves were compared in full with the game's own way, all identical, and 898,875 objects were done both ways, none different; no crash. Of that with the final code:
125 saves and 70,895 objects. Offline test: 35 checks, 20 planted bugs caught. The whole-map flight and the ride against 2.2 showed no difference that holds; they were run before the last changes to the safeguards, the
autosave timing after them.

Not tested: bosses, quest scenes, co-op, other PCs. Built and tested in one night by an AI; a second AI reader reviewed the new save code once and its findings were fixed. No human has read it.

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
