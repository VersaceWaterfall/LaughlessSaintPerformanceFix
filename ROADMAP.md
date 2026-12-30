# What still needs doing

Ordered by how much a player would notice. Take anything; say so in an issue first so that two people don't do the same.

## Needs players, not programmers

1. **Reports from real play.** Since 2.3 a script has played through menus, walking, fights, doors, chests and dialogue ([the table](docs/findings.md#12-real-play-measured-for-23)), but a script is not a player.
   Wanted: dungeons, bosses, quest scenes, fast travel, mounts, sessions of an hour or more, and where it stutters for *you*.
2. **Other PCs.** Everything was measured on an RTX 5090 with a Ryzen 7 7800X3D. Wanted: AMD and Intel graphics cards, cards with 8-12 GB, processors with 4-6 cores, 16 GB RAM, hard disks and slow SSDs.
   The GPU settings may behave differently on AMD and Intel: compare with `SunShadowCache=0` and `GpuBatching=0`.
3. **Linux/Proton, HDR, frame generation, co-op.** Never tried.

## Known hitches that are left

4. **Autosaves, 24-38 ms; the first one of a session 53-71 ms.** Still the largest regular hitch, and the game also saves the moment a fight ends. Since 2.3 two thirds of the collecting run on the save threads
   ([details](docs/findings.md#11-collecting-on-several-threads-save_gathercpp-since-23)). What is left in a town save of 38 ms: collecting on the game thread 22 ms, finishing on the threads 5 ms,
   writing 3 ms, the rest of the frame 9 ms.
   * Idea: `USceneComponent::Serialize` (`29085F0`) is 2.4 ms of the collecting in a town and still runs on the game thread, because nobody has read it to the end. If it is as plain as the four that were read,
     its classes could go to the threads too.
   * The events in the collecting are the actors' own Blueprint code (4.5 ms in a town), so they have to stay on the game thread. Spreading them over several frames would mix
     moments in one save: not planned.
   * The player's own objects are saved on a separate path that the fix leaves alone: 2-3 ms.
   * The first save of a session has nothing kept yet and writes every record anew.
   * About a quarter of a second after every autosave the game writes the save's metadata file on the game thread and waits for the disk: 4 ms on a fast disk (one frame of about 13 ms), possibly much more on a slow one.
     Nobody has measured a slow disk.
   * Saves for a level change and saves by hand write the file inside the frame, about 37 ms more.
   * `HoldAutosaves=1` in the ini already makes automatic saves wait until you slow down.
   * `SaveGatherParallel` needs eyes: a second person reading `save_gather.cpp` and the four `Serialize` functions it relies on.
4a. **Menus.** Not helped by anything so far. Opening the map is one frame of 50-110 ms on the render thread, every time; the map tab 49 ms, the quests tab 43 ms, opening the save menu 62-75 ms on the game thread,
   the inventory 23-30 ms. None of these has been looked into.
   * One part is the fix's own doing: `r.RHICmd.ParallelTranslate.BatchSubmissions=1`, one of the four engine settings behind `GpuBatching`, makes the frame after closing the map about 10 ms longer and now and then
     adds one of 62-66 ms, and opening the map slower. It is worth about 1 % of the frame rate. Leave it out (one line in `src/fix_gpu.cpp`), then check the map and the frame rate again. [The table](docs/findings.md#12-real-play-measured-for-23).
5. **The first use of a shader, up to 160 ms, rare.** A pipeline that is needed for the first time can meet Windows' shader cache while it writes its journal to disk, and waits. Seen in tests as single frames of 31, 123 and 160 ms.
   Ideas: make these pipelines earlier (the game's own precaching is on but misses some), or keep the cache's writing away from moments of drawing. Changing `D3DSCache.dll` itself was judged too risky.
6. **Characters near towns: what is left.** `SpreadNPCs` (since 2.1) creates them one at a time: the longest frame there went from 22-28 to 16-20 ms. Open:
   * It waits three *frames* between two characters. With a 30 fps limit a queue of 4 took 0.57 s instead of 0.1 s. A wait in milliseconds may suit slow PCs better: needs someone who can measure at 30-60 fps.
   * Not tested in dungeons, interiors, fights and co-op. [Details](docs/findings.md#9-characters-near-towns-fix_npcscpp-since-21).
7. **Smaller things while travelling:** navmesh detach (6-8 ms), saving the actors of a level that leaves (up to 16 ms; both can fall into one frame), one heavy NPC's body set-up (9-11 ms), many small waits for physics workers.
8. **The game's own log file** `Saved/StreamingWatchdog.log` is opened, written and closed in the middle of a frame. Usually 0.4 ms, but stalls of 7-33 ms were seen. The console variable `hf.StreamingWatchdog.WriteForensicFile=0` should stop it (read in the code, not tried).
9. **Hitches nobody has explained.** The old session had single frames of about 150 ms without a save. Two were pipelines made again (fixed); others are open.
10. **Loading a save:** single frames of 1-1.8 s. Behind a loading screen, so not looked at.

## More FPS

11. The game waits for the graphics card nearly all the time at high settings. [The cost table](docs/findings.md#6-more-frames-same-picture-fix_gpucpp) shows where the time goes: sun shadows, wind-moved foliage and TSR are the big ones.
12. **Slower processors** may be limited by the game or render thread instead. Nobody has measured one.
13. **Input delay** with `GpuBatching` was not measured. The engine's help text says that batching can add a little.

## Project

14. Support for new game versions: each game update can switch fixes off until their code patterns are adapted. The navmesh fix is the most sensitive.
15. A build check on GitHub Actions (Zig is all it needs).
16. Tell the developers. Most of the causes in [findings.md](docs/findings.md) are easy to fix in the game's own code, and that would be the best ending for this project.
