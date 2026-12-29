# What still needs doing

Ordered by how much a player would notice. Take anything; say so in an issue first so that two people don't do the same.

## Needs players, not programmers

1. **Reports from real play.** Fights, menus, the map, fast travel, dungeons and interiors, dialogue, sessions of an hour or more. None of this has been measured properly.
2. **Other PCs.** Everything was measured on an RTX 5090 with a Ryzen 7 7800X3D. Wanted: AMD and Intel graphics cards, cards with 8-12 GB, processors with 4-6 cores, 16 GB RAM, hard disks and slow SSDs.
   The GPU settings may behave differently on AMD and Intel: compare with `SunShadowCache=0` and `GpuBatching=0`.
3. **Linux/Proton, HDR, frame generation, co-op.** Never tried.

## Known hitches that are left

4. **Autosaves, 35-58 ms.** The largest regular hitch. Two parts are left: about 15 ms of writing, and 15-57 ms of collecting the state of every live actor.
   * The writing can move out of the frame. An unfinished patch does that: [`experiments/save-in-background.patch`](experiments/README.md).
   * The collecting runs the actors' own Blueprint events, so it cannot simply go to another thread. Idea: collect part of the actors per frame, if their states may be some frames apart.
   * Saves for a level change and saves by hand write the file inside the frame, about 37 ms more.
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
