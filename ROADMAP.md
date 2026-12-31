# What still needs doing

Ordered by how much a player would notice. Take anything; say so in an issue first so that two people don't do the same.

## Needs players, not programmers

1. **Reports from real play.** Since 2.3 a script has played through menus, walking, fights, doors, chests and dialogue ([the table](docs/findings.md#12-real-play-measured-for-23)), but a script is not a player.
   Wanted: dungeons, bosses, quest scenes, fast travel, sessions of an hour or more, and where it stutters for *you*. And **mounts**: does a waiting autosave come when you stop? The `[autosave]` lines in the log say so.
2. **Other PCs.** Everything was measured on an RTX 5090 with a Ryzen 7 7800X3D. Wanted: AMD and Intel graphics cards, cards with 8-12 GB, processors with 4-6 cores, 16 GB RAM, hard disks and slow SSDs.
   The GPU settings may behave differently on AMD and Intel: compare with `SunShadowCache=0` and `GpuBatching=0`.
   With little video memory also try `KeepFrameMemory=0`.
3. **Linux/Proton, HDR, frame generation, co-op.** Never tried.

## Known hitches that are left

4. **Autosaves, 24-38 ms.** Still the largest regular hitch. Since 2.4 they wait until you stand still or the time limit is up ([details](docs/findings.md#13-autosaves-wait-until-you-stand-still-fix_autosavescpp-since-24)), but they are not shorter. Since 2.3 two thirds of the collecting run on the save threads
   ([details](docs/findings.md#11-collecting-on-several-threads-save_gathercpp-since-23)). What is left in a town save of 38 ms: collecting on the game thread 22 ms, finishing on the threads 5 ms,
   writing 3 ms, the rest of the frame 9 ms.
   * Idea: `USceneComponent::Serialize` (`29085F0`) is 2.4 ms of the collecting in a town and still runs on the game thread, because nobody has read it to the end. If it is as plain as the four that were read,
     its classes could go to the threads too.
   * The events in the collecting are the actors' own Blueprint code (4.5 ms in a town), so they have to stay on the game thread. Spreading them over several frames would mix
     moments in one save: not planned.
   * The player's own objects are saved on a separate path that the fix leaves alone: 2-3 ms.
   * The first save after loading: `SaveWarmup` (since 2.4) prepares its records, but after a real load writing them still took 19-20 ms instead of about 4. Most of that is put down to first use: a buffer that grows, new
     buffers, helper threads starting. Idea: make that room beforehand too. Estimate: 6-10 ms. Needs a review like all save code.
   * About a quarter of a second after every autosave the game writes the save's metadata file on the game thread and waits for the disk: 4 ms on a fast disk (one frame of about 13 ms), possibly much more on a slow one.
     Nobody has measured a slow disk.
   * Saves for a level change and saves by hand write the file inside the frame, about 37 ms more.
   * `SaveGatherParallel` needs eyes: a second person reading `save_gather.cpp` and the four `Serialize` functions it relies on.
4a. **Menus.** Not helped by anything so far. Opening the map is one frame of 50-110 ms on the render thread, every time; the map tab 49 ms, the quests tab 43 ms, opening the save menu 62-75 ms on the game thread,
   the inventory 23-30 ms. None of these has been looked into.
   * One part is the fix's own doing: `r.RHICmd.ParallelTranslate.BatchSubmissions=1`, one of the four engine settings behind `GpuBatching`, makes the frame after closing the map about 10 ms longer and now and then
     adds one of 62-66 ms, and opening the map slower. It is worth about 1 % of the frame rate. Not changed in 2.4, still open: leave it out (one line in `src/fix_gpu.cpp`), then check the map and the frame rate again. [The table](docs/findings.md#12-real-play-measured-for-23).
5. **The first use of a shader, up to 160 ms, rare.** A pipeline that is needed for the first time can meet Windows' shader cache while it writes its journal to disk, and waits. Seen in tests as single frames of 31, 123 and 160 ms.
   Since 2.4 `ShaderCachePlain` (off by default) shortens that writing from about 200 to 20-40 ms. The making of the pipeline itself is left. Idea: make these pipelines earlier (the game's own precaching is on but misses some).
6. **Characters near towns: what is left.** `SpreadNPCs` (since 2.1) creates them one at a time: the longest frame there went from 22-28 to 16-20 ms. Open:
   * It waits three *frames* between two characters. With a 30 fps limit a queue of 4 took 0.57 s instead of 0.1 s. A wait in milliseconds may suit slow PCs better: needs someone who can measure at 30-60 fps.
   * Not tested in dungeons, interiors, fights and co-op. [Details](docs/findings.md#9-characters-near-towns-fix_npcscpp-since-21).
7. **What is left in the ride.** Since 2.4 leaving areas, the tables of plants and the indirect light, and finishing what was loaded are spread or made cheaper. In a ride without saves 13 frames of 10 ms or more were left, the longest 12.6 ms
   ([the list](docs/findings.md#what-is-left-in-the-ride)):
   * characters' bodies in a town (10.5-12.6 ms): one call of the engine that only the game thread may make;
   * waiting for the physics where an area has just left (11.4 ms), and one frame of the same length that nobody has looked into;
   * the bodies of one instanced mesh in an arriving area (about 11 ms): other engine code reads the list while it would be half filled;
   * single frames of 24-30 ms in which neither thread works, about one ride in three before `KeepFrameMemory`. The cause is not known; whether that setting ends them is not proven.
8. **The game's own log file** `Saved/StreamingWatchdog.log` is opened, written and closed in the middle of a frame. Usually 0.4 ms, but stalls of 7-33 ms were seen. The console variable `hf.StreamingWatchdog.WriteForensicFile=0` should stop it (read in the code, not tried).
9. **Hitches nobody has explained.** The old session had single frames of about 150 ms without a save. Two were pipelines made again (fixed); others are open.
10. **Loading a save:** single frames of 1-1.8 s. Behind a loading screen, so not looked at.

## More FPS

11. **A frame cap** is your own choice; the fix sets none. A cap below what your PC reaches should leave room for a slightly longer frame. That is an expectation, not a measurement: numbers at different caps are welcome.
    Without one, the game waits for the graphics card nearly all the time at high settings. [The cost table](docs/findings.md#6-more-frames-same-picture-fix_gpucpp) shows where the time goes: sun shadows, wind-moved foliage and TSR are the big ones.
12. **Slower processors** may be limited by the game or render thread instead. Nobody has measured one.
13. **Input delay** with `GpuBatching` was not measured. The engine's help text says that batching can add a little.

## Project

14. Support for new game versions: each game update can switch fixes off until their code patterns are adapted. The navmesh fix is the most sensitive.
15. More readers: every part of 2.4 was read once by a second AI reader, and no human has read any of it. Left open by those readers: whether the sky writes other light values directly and counts on the rebuild that `CalmSkyLight` skips; whether a future Windows could load `D3DSCache.dll` in a way that leaves `ShaderCachePlain` without effect while the log says installed.
16. A build check on GitHub Actions (Zig is all it needs).
17. Tell the developers. Most of the causes in [findings.md](docs/findings.md) are easy to fix in the game's own code, and that would be the best ending for this project.
