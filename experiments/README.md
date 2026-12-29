# Not finished, not in the released DLL

Two pieces of work that were stopped half way. Both are for people who build and test themselves. **Copy your saves first.**

## `fix_npcs.cpp`: NPCs come one step at a time (`SpreadNPCs`)

Near a town the game starts up to two waiting NPC spawners per frame, and an NPC's actor (3-5 ms) and body (4-6 ms) usually land in the same frame. The module starts one spawner, rests three frames, and lets the body arrive one frame after the actor.

Measured off against on in one session, with something else using part of the GPU on both sides:

| | off | on |
|---|---|---|
| longest frame, 5000 uu/s (8 laps) | 24.0-25.5 ms | 16.2-19.3 ms |
| longest frame, 850 uu/s (8 laps) | 21.2-27.8 ms | 15.4-18.8 ms |
| frames over 6 ms above the median caused by the game thread, 5000 uu/s | 9-13 | 0-4 |

Average FPS does not change. The same NPCs appear (54-55 people in each of four laps), but the last of a group come later: a group of 8 after 330 ms instead of 60 at about 100 fps, later still at low FPS.

**State:** built and measured by one worker; the second check was not completed. Not tested: dungeons, fights, co-op. Known wish: when switched off it sets `hf.PerfManager.MaxSpawnsPerFrame` to 2 instead of the value it had before (`CvarText` in `patch.h` can read it).

**To try it:** copy the file to `src/`, then

* `src/fix.h`: in `Config` add `volatile LONG spreadNpcs = 1;`, and below the other declarations `bool InstallNpcFix();`
* `src/dllmain.cpp`: in `g_settings` add `{L"Fixes", L"SpreadNPCs", &g_cfg.spreadNpcs},`, and in `Start()` before `InstallGpuFix`: `if (!InstallNpcFix()) Log("[npc] NOT installed");`
* `src/LaughlessPerfFix.ini`: under `[Fixes]` add `SpreadNPCs=1`

## `save-in-background.patch`: write an autosave's records after its frame (`SaveInBackground`)

The game already writes the *file* of an autosave on a background thread, but makes its *bytes* on the game thread before. With the patch the frame of the save only collects the actors and writes what comes before and after the records.
The records follow right after it on a few threads, and the game's file writer waits for them. Everything that could change a record first waits until they are written. Saves for a level change and by hand are still made inside the frame.

**State: do not use it with saves you care about.** An earlier build ran once: three autosaves, all three compared in full and identical. The version here was changed after that; it compiles, but it has not run in the game, its gain was not measured, and nobody has reviewed it.

**To try it:** `git apply experiments/save-in-background.patch`, set `VerifySaves=2`, and look for `DIFFERS` in the log.

Still to do: an A-B-B-A measurement, quick saves right after each other, quitting and going to the menu while records are being written, loading a save made this way.
