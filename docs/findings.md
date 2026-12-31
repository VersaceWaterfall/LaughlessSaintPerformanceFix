# What makes the game stutter, and what each fix does

For people who want to check, improve or port the work. Addresses are RVAs (image base `0x140000000`) in the game build with exe
stamp `1FCE7DD2` (Steam build 27517935, Unreal Engine 5.8). Function names are the engine's as far as they could be recognised.
Numbers are from 2880x1620, everything on Epic, RTX 5090 and Ryzen 7 7800X3D, unless it says otherwise. "uu/s" = engine units
(centimetres) per second; the mount does about 850.

How to read the evidence: an on/off comparison inside one session, in the order A-B-B-A, counts most. Separate runs count less,
because the state of the PC changes. Every fix except the crash guard (8) and the reuse of save records (10) was built by one worker and then checked by a second one, in the disassembly and in the running game. That is true up to 2.3. For 2.4 (13-20) an independent reader went through the code of the
fixes for autosave timing, areas, the first save and the frame after one, `LumenUpload`, loading, scene upload and `KeepFrameMemory`; `CalmSkyLight`, `LumenListRoom` and `ShaderCachePlain` were only tested. All of it was built and tested in one night by an AI. No human has read it.

## Where an ordinary frame goes

At these settings the game waits for the graphics card: GPU about 6.5 of 7.1 ms, game thread 2.4, render thread 2.3, RHI thread 2.6.
So average FPS is a GPU matter, and nearly all hitches are game thread or shader matters.

Long frames of a 5000 uu/s flight across the map before the fixes, excess over the median, ms per flight:

| cause | ms |
|---|---|
| navmesh attach | 590-630 |
| fish | 430-460 |
| physics after big instanced meshes | 250-290 |
| GPU late | 40-180 |
| making instanced bodies | 130-140 |
| world tick, not attributed | 80-140 |
| navmesh detach | 90-100 |
| EndPlay, component unregister | 90-125 |
| NPC spawning | 14-65 |
| async loading, BeginPlay, register | about 40 |
| garbage collection | about 8 |

At mount speed the same causes exist, but you meet them rarely: the plain game's 71 s test ride had 13 frames over 16.7 ms, the longest 30 ms.

## 1. Navmesh tiles (`fix_navmesh.cpp`)

**Cause.** When a map cell streams in it brings a piece of navmesh with up to 4,612 tiles. `dtNavMesh::addTile` links every tile with
every tile around it: up to 875,794 calls of `connectExtLinks` in one attach, 98.5 % of them without any link. Each is a full scan of the tile's polygons.
Call path: `3218770 > 53bb910 > 540db10 > 540db70 > 5385980 > 53891e0 > 538e4b0`.

**Fix.** `NavmeshLinks` remembers each tile's border edges and their bounds, grouped by place, and compares only pairs whose borders can meet, in
the game's order and with the game's arithmetic. The links were compared and are bit-identical. The largest attach goes from about 160 to 9.4 ms.
`NavmeshSpread` spreads the rest at about 1 ms a frame (longest share seen 2.1 ms). In loading screens everything is attached at once.

**Measured** over the two worst places, two runs A-B-B-A: longest frame 150-153 -> 71-96 ms (the rest was fish, below), 1 % low 19 -> 28-30 fps.

**Open.** NPC path finding on ground that has just appeared was not observed. Pieces are attached in order of arrival, not nearest first. 38 code patterns must
match, so a game update will probably switch this fix off until somebody adapts it.

## 2. Fish (`fix_fish.cpp`)

**Cause.** A water that streams in gets all its fish (50-500) in one call, about 0.15 ms each. Once a second up to 12 fish are placed around the player, and a water
that streams out removes all its fish at once (up to 13 ms).

**Fix.** The game's own loops still choose the number and the random places, but the call "try to put a fish here" (`5fd2c00`, called at `5fd2b95` and `5fdc9b9`) is
redirected and only writes the place down. A frame callback then tries these places in order with the game's function, 0.5-2 ms a frame. Only weak references are kept.

**Measured** at lakes, 5000 uu/s, eight legs: longest fish time in a frame 73-74 -> 2 ms, stutter time -23 %. The number of fish at the end is the same (1753 / 1753 / 1753 / 1755).

**Open.** Co-op (only the last player's fish wait), hooking a fish while a fill runs, filling the nearest water first.

## 3. Collision of big instanced meshes (`fix_collision.cpp`)

**Cause.** One map cell holds two instanced meshes with 14,322 and 801 collision bodies. The engine spreads the registration of a cell's components over frames, but
makes all bodies of one mesh in one call (`OnCreatePhysicsState` `2b3e4a0` > `InitStaticBodies` `2dc1490`): about 50 ms. The physics step after it takes about 42 ms for
the same bodies, and the rebuilt search tree gets every queued change at once about three frames later, another 43 ms. That makes three long frames in a row.

**Fix.** `InitStaticBodies` is called for part of the copies per frame, at least 256, done after about 0.35 s. The level is held in the middle of its registration with
the engine's own "time is up" exit, so nothing of it is visible or active before the last body exists. If a copy is within 40 m of the player, everything is made at once.

**Measured** in four A-B-B-A sessions past that cell: stutter time -26 to -30 %, 1 % low 20-21 -> 26-27 fps; longest frame where the cell is made 55-72 -> 11.5-12.6 ms. On the
whole-map flight 13-15 % less stutter time. 14,400 rays cast down over the mesh hit the same heights with the fix on and off.

**Open.** No walking test on a freshly loaded cell, no save made while bodies wait. Such an area appears up to 0.4 s later than before.

## 4. Pipelines thrown away and made again (`fix_pso.cpp`)

**Cause.** The game drops graphics pipelines that were not used for a minute or two and makes them again at draw time. That normally costs about 1 ms. But a new pipeline asks Windows' shader cache,
and while that cache writes its journal to disk (150-240 ms, every 10-72 s) the request waits for the lock: `D3DSCache!ShaderCache_FindValue1` against `ShaderCache_AddValue1`. The frame then takes 65-170 ms.

**Fix.** The engine has two switches for keeping pipelines (`b08c798`, `b08c799`). The fix sets both when the DLL loads. Four places in the code must name the same two addresses first.

**Measured.** Repeats per lap 29-81 -> 0 in every run. Memory +0.35-0.4 GB.

**Open.** This does not help a pipeline that is needed for the first time. One of those met a write-back in a test: a 160 ms frame **with the fix on**. Since 2.4 there is a setting for that, off by default: `ShaderCachePlain`, see [20](#20-two-waits-for-memory-and-disk-fix_shader_cachecpp-keepframememory-in-fix_gpucpp-since-24).

## 5. Video memory pools (`KeepMemoryPools` in `fix_gpu.cpp`)

**Cause.** `FD3D12PoolAllocator::CleanUpAllocations` (`4457b90`) frees a pool that was empty for 20 frames; a new one is often fetched soon after. It shows as pairs of long frames, about 20 and 14 ms.

**Fix.** Empty pools stay while Windows reports at least 1 GB of free video memory for the game, and come back into use only from 2 GB free on.

**Measured** at 2000 uu/s: frames over 13 ms 15-17 -> 5, stutter time 138-159 -> 58-59 ms. Costs about 450 MB. The two GPU settings below **double** these hitches without this one,
so `GpuBatching` rests whenever pools are not kept.

## 6. More frames, same picture (`fix_gpu.cpp`)

* `SunShadowCache` (`HF.Sky.ForceUncachedSunVSM` 1 -> 0, `HF.Sky.SunUpdateDegreeThreshold` 0 -> 0.05). The game turns the sun a little every frame and therefore draws its whole virtual shadow map again every
  frame, on purpose ("keeps frame pacing flat"). In steps of 0.05 degrees it can be kept in between. The pacing spikes that the help text warns of were not seen.
* `GpuBatching` (`r.RHICmd.ParallelTranslate.BatchSubmissions` 1, `...MaxCommandsPerTranslate` 1024, `r.Lumen.Reflections.AsyncCompute` 1, `r.RayTracing.AsyncBuild` 1). About -1.0 ms a frame in the village. 1024 is
  the value that never lost: higher ones help the village and slow the open road down.

**Measured** (nothing else using the GPU): village 7.2-7.3 -> 5.8 ms (137-141 -> 171-174 fps), route at mount speed 150-151 -> 181-183 fps, 1 % low 84-88 -> 105-106 fps.

**Is the picture the same?** World frozen, average of 12 pictures, difference in 8-bit steps: the same state twice 0.44-0.59, on against off 0.47-0.57. Films at low sun and with moving leaves showed no difference either.

**What costs the GPU time?** Change in ms when a feature is off (noise about 0.04). Useful if you look for more:

| off | village | open road |
|---|---|---|
| all shadows | -1.82 | -0.68 |
| instanced foliage | -1.60 | +0.20 |
| Nanite programmable raster (wind, masks) | -0.96 | -0.18 |
| resolution 67 % -> 50 % | -0.87 | -0.64 |
| TSR | -0.56 | -0.56 |
| TSR history 200 % -> 100 % | -0.33 | -0.33 |
| static meshes | -0.32 | -0.22 |
| Lumen reflections | -0.27 | -0.14 |
| water meshes | -0.26 | -0.14 |
| volumetric fog | -0.14 | -0.21 |
| skinned meshes | -0.11 | -0.35 |

## 7. Saving (`save_hooks.cpp`, `save_parallel.cpp`)

**Cause.** An autosave is made in one frame on the game thread: every 5 minutes, after fights, after dialogue and on level changes. It has two parts. *Collecting* asks every live actor for its state (15-18 ms on the
road, 35-39 in a town, up to 57 seen). *Serialising* writes about 59 MB, 98.6 % of it one map with 15,000+ records, and converts about 800,000 names to text: 110-130 ms.

**Fix.** `SaveNameCache` converts each different name once per thread. `SaveReserve` starts with the size of the last save. `SaveParallel` detours `FMapProperty::SerializeItem` for this one map: helpers and the game thread write 64 records
at a time with the game's own code and the game's own archive objects, and the pieces are joined in map order. A record never says where in the file it is, so the pieces fit. The game thread waits, so nothing changes meanwhile.

**Measured.** Serialising 110-130 -> about 15 ms. The whole frame: town 176-186 -> 56-58 ms, road 35-40 ms. The first save after a start takes about 30 ms to serialise.

**Safety.** Anything unexpected: the map is written again by the game's function. Every save: 2 of about 240 pieces are made again without the cache and compared. The first three big saves per game and fix version: compared in full.
In the 28 minutes of stability runs all fully compared saves (28 with `VerifySaves=2`, 6 with the default) were identical. Errors put in on purpose were caught and the game got the right bytes; a single wrong byte in one piece is caught
by the full comparison only.

**Open.** Since 2.2 unchanged records are not written again, see [10](#10-records-that-did-not-change-save_reuseh-since-22). What is left after that is mostly the collecting. Saves for a level change and by hand also write the file inside the frame (about 37 ms more).

## 8. The game's own crash after jumps (`fix_streaming_crash.cpp`)

**Cause.** `FRenderAssetInstanceState::CompileElements` (`3121a00`, helper `3116a10`) walks texture pointers that earlier frames of the texture streamer's incremental update collected, and reads the class of a texture that has been unloaded meanwhile.
Access violation at `3116a56`. Seen after flights and teleports, never on the ordinary route.

**Is it the game's?** Yes: with a DLL that contains only the test driver and no fix, 4 of 4 runs of the same teleport script crashed, two with and two without SCSKiller's `d3d12.dll`.

**Fix.** The call at `3116a45` goes through a check whether the texture still is in the engine's object table; if not, the code continues as for an empty entry. With it 3 of 3 runs finished all 8 rounds; the log counted 3 catches.

## 9. Characters near towns (`fix_npcs.cpp`, since 2.1)

**Cause.** The game's performance manager keeps a queue of NPC spawners that have come into range, nearest first, and starts up to two of them per frame (`hf.PerfManager.MaxSpawnsPerFrame`; queue function
`6115240`, called from the manager's tick `6128af0`). One character costs the game thread 3-5 ms for the actor and 4-6 ms for its body, clothes and first pose. The body is built when the character's data is
reported as loaded, and with the data already in memory that report comes in the same frame. So one frame can hold two actors and two bodies: 10-20 ms, for several frames in a row.

**Fix.** One spawner per frame, then three frames of rest. While the spawner runs, "your data is loaded" messages are set to arrive one frame later (`s.StreamableDelegateDelayFrames` plus one, only for that call), so the
body is built in the frame after the actor. The queue stays the game's own: same order, same checks before each spawn. With more than 12 waiting, as after a jump across the map, there is no rest. Code that asks
for a certain character (quests, dialogue: `hf.PerfManager.SpawnOnLookup`, `61276f0`) calls the spawn function itself and is not slowed down.

**Measured** with everything else on, off and on alternating inside each session (A-B-B-A and B-A-A-B):

| | off | on |
|---|---|---|
| past a town at 5000 uu/s: longest frame, 4 laps each | 21.6-27.8 ms | 16.2-20.0 ms |
| 99.9 % of frames below | 18.2-20.5 ms | 14.0-16.3 ms |
| frames over 16.7 ms per lap | 6-9 | 0-2 |
| frames 6 ms over the median caused by the game thread, per lap | 27-34 | 7-13 |
| at 850 uu/s: longest frame, 4 laps each | 20.7-21.8 ms | 15.9-18.5 ms |
| frames over 16.7 ms per lap | 3-4 | 0-2 |

An earlier build gave the same picture in another 16 laps (24.0-25.5 -> 16.2-19.3 ms and 21.2-27.8 -> 15.4-18.8 ms). Average FPS does not change: the same work, spread out. What is left in the "on" laps is mostly
other work: saving the actors of a level that leaves, navmesh detach, and once a character's body together with a loading step (the 20.0 ms frame). On the whole-map flight (two runs each, alternating): longest frame 27.5-28.4 -> 23.3-23.5 ms,
frames over 16.7 ms 9-10 -> 3-4, 1 % low 81 -> 89 fps, stutter time 890-921 -> 615-644 ms, average 181-182 fps on both sides.

**The price.** The last character of a group comes later. A group of 8 was complete after 0.22-0.29 s instead of 0.06-0.09 s at about 165 fps. The wait counts frames, so it grows at low FPS: with a 30 fps limit
a queue of 4 took 0.57 s instead of about 0.1 s. Seen as a whole it mattered less there: the village's 8-9 characters were complete 1.2 s after the first one with the fix and 1.0 s without, because the game itself
puts spawners into the queue in passes a third of a second apart. The nearest character always comes first. On a normal approach characters are created 54-67 m away at the nearest (median 66-83 m). After a jump into a town, 10 characters from 31 m on were complete after 0.36-0.42 s instead of 0.1 s.
After loading a save the nearest one (7 m away) came first, 44 ms after the world was up, and the first seven were there 1.5 s before the test driver found the player's character ready.

**Same characters?** Four laps of the same flight, off/on/off/on: 53 townspeople each time and the same 615 spawners. Slugs 21/18/17/20 and children 3/1/1/2: these vary in both directions.

**Checked.** A stress run with the fix switched during play, jumps across the map, a quick save, two quick loads, a trip to the menu, the other save and quitting: no crash, both saves identical. A session of 9 minutes with random travel, four loads, three trips to the menu and eight switches changed during play: no crash, 29 saves, each compared in full with the game's own output, all identical. Going to the main menu and closing the game with four spawners still waiting (the frame rate limited to 6 fps to make the queue last): the game's own queue was simply dropped, exit code 0.

**Open.** Dungeons, interiors, fights and co-op were not tested. At low FPS the frame-based wait is longer than it needs to be. `SpreadNPCs=0` switches it off and gives the game's setting its old value back.

## 10. Records that did not change (`save_reuse.h`, since 2.2)

**Cause.** With `SaveParallel` the writing step of an autosave still took about 14 ms: at every save the game turns all 15,000+ records of its big map into bytes again, although nearly all of them are as they were at the save before.

**Fix.** `SaveReuse` keeps, for each record, the bytes the game's code made of it and a copy of what they were made from. At the next save the record is compared with that copy, byte by byte, over everything the game's code reads from it:
GUID, name, transform, flags, map name, class reference, each component's name and bytes, and the actor's own bytes. The same: the kept bytes are used again. Different, new, or anything this code is not sure about (a class reference with a
sub path, sizes out of range, a layout that does not match the game's own description of the struct): the game's code writes the record, as before. No further game code is touched; it sits inside the detour `SaveParallel` already had.

**Measured.** Reuse off against on, alternating inside each session (A-B-B-A and B-A-A-B), 12 of 12 pairs:

| the frame of an autosave | off | on |
|---|---|---|
| standing on a road | 34.8 ms | 28.5 ms |
| standing in a town | 56.5 ms | 50.2 ms |
| riding into the town, a save every 4 s | 57.1 ms | 50.6 ms |
| the writing step alone | 14.2 ms | 7.4 ms |

The first big save after the game starts fills the memory and takes 31-36 ms to write, against 27.5 ms in 2.1. Memory: about the size of a save, 60 MB (by design, not measured on its own).

**Safety.**
* Without the game (`tests/reuse_test.exe`): every one of 2,796 single-byte changes to a record was noticed, and 265 of 265 records that must not be kept were refused.
* In the game, with every save compared in full against the game's own output (`VerifySaves=2`): 127 saves, all identical. That covered each switch flipped during play, saves 0.3 s apart, quick save and quick load, jumps across the map,
  the main menu, the other save file, closing the game right after a save, and a 9-minute session with a save every 6 s.
* Every save makes 1 in 64 of the kept records again the game's way and compares. The first three big saves per game and fix version are compared whole, as before.
* Faults put in on purpose: four kinds were caught at once. The fifth, a single kept record gone wrong with the whole-save comparison switched off, was noticed after 12-55 saves. That is the limit of the rolling check.

Built and tested in one session, without a second reviewer. Not tested: saves after fights and dialogue (the rig cannot start either; it triggers the same autosave directly), dungeons, co-op.

**Open.** What is left of an autosave's frame is nearly all collecting: 15 ms on a road, 36 ms in a town.

## 11. Collecting on several threads (`save_gather.cpp`, since 2.3)

For every actor near the player (1,300 on a road, 4,000 in a town) the game runs the actor's "prepare for save" events and then turns the actor and each of its components into bytes with their own `Serialize`, all on the game thread
(`5a3f6a0`, per actor `59fe3e0`). The second half was about two thirds of what 2.2 left of an autosave's frame. The fix leaves the events where they are, notes each object at the two places where the game calls `Serialize`
(`59fe72b` for the actor, `59fea1d` for a component), and turns the noted objects into bytes on the save threads once the game has gone through all actors. The game thread works along and waits, as it does for the writing.

**Measured** (standing, 24 saves a side, 2.2's settings against 2.3's in the same build; 8 of 8 pairs better):

| Frame of an autosave | 2.2 | 2.3 |
|---|---|---|
| on a road | 28.3 ms | 24.1 ms |
| in a town | 49.5 ms | 38.5 ms |

Every save with 2.3's settings was shorter than every save with 2.2's. Of the gain, 1.9 ms is the buffers (see "Tried with it"). After a fight (see 12) the frame went from 31.0 to 27.7 ms with this alone, 4 of 4 pairs.

**What keeps it right.**

* Only kinds of objects (classes) whose saved data is plain (numbers, names, references, arrays and structs of those) and whose `Serialize` is one of four functions that were read to the end: `25FF8C0` (actors), `2833D90`
  and `52BA6F0` (components) and `5C8C4B0` (inventories). Everything else stays with the game. The fourth one writes to its object while it runs (a vendor's record version, set and put back), which is why no object is ever
  taken twice in one save.
* What a thread makes is only used if the object's record is still the one it was noted for and nothing else has taken its place.
* The first objects of every class are done both ways and compared, in practice all objects in the first save of a session that takes any (3,643 of 3,643 in the ride). After that 1 in 32, picked afresh for every save.
  A class that ever gives other bytes is left to the game for the rest of the session, also after it was unloaded and loaded again (classes are told apart by name, package and number, not by address), and from the
  next start of the game the whole step stays off on that PC: `LaughlessPerfFix.state` remembers it until the fix or the game changes.
* In the first three big saves on each game version nothing is moved at all: every object that would be moved is done both ways and compared, on that PC, with that game and those mods, while the save as a whole is
  compared too (`VerifySaves`). Classes that would not be moved are not touched in that time either.
* Before a record goes into the game's map, the place of every object left for later must be there and empty (the game adds a component's entry whether or not it has bytes yet). If that were ever not so, the bytes made
  later would have no place and nothing else would show it: the record is completed at once, the log says so, and the step stays off for good on that PC.
* If an actor's event starts another save in the middle of one, or the game merges a record with an older one, what was noted so far is finished on the spot.

**Checked.** In the night of 30 December 2026, in 78 sessions in a copy of the game (about six hours, scripted play with fights, doors, menus and a save every 25 seconds in the long ones): 541 big saves
were compared as a whole with the game's own way, all identical; 898,875 objects were done both ways and compared, none differed; 4.67 million objects were turned into bytes on the threads; no crash. Of that with the
final code (after the review, see below): 125 saves, 70,895 objects done both ways, 634,420 on the threads. In the first saves of a fresh install: 0 moved, 6,412 of 6,412 done both ways, in each of saves 2 to 4. Offline: the
game's own archive, record and map code is run with stand-in objects (`tests/selftest.cpp`, 35 checks), and 20 bugs planted on purpose were each caught by it.

**Its limits.** The whole-save comparison (`VerifySaves`) cannot see this step, because the game cannot collect twice; only the object-by-object comparison can, and after the first saves that is a sample. An effect that changes
an object of an admitted class between its turn and the end of the collecting, and only rarely, could go through for some saves before the sample meets it; the offline test plants such an effect, and it is caught in the rounds that follow.
None was seen in the game. It also relies on things that were read in the game's code and that a test on one PC can only partly show: between a record's being put into the map and the end of
the collecting nothing reads its bytes except the merge; no garbage collection runs inside an actor's event; and what the four functions call is safe off the game thread. Built and tested in one night by an AI. A second AI reader went through the code once that night: it found no defect in the normal path and six weaknesses in the safeguards
(the last four points above are the answers to them). No human has read it.

**Tried with it.** Giving the save threads the allocator's per-thread cache: 0.7 ms in a town, not worth a call into the engine. More threads than cores: 12 and 16 threads were 0.3 to 1.6 ms slower than 8. Keeping the
buffers the save is written into from one save to the next: the writing went from 7.1 to 5.4 ms, in 8 of 8 pairs; that is now part of `SaveReserve` (about 16 MB).

**Open.** What is left of an autosave's frame in a town (38 ms; 39.6 ms with the profiler on, which these parts are from): collecting on the game thread 21.6 ms, of it the actors' own "prepare for save" events
4.5 ms and `USceneComponent::Serialize` (`29085F0`, not one of the four functions that were read, so it stays with the game) 2.4 ms; finishing on the threads 5.4 ms; writing 3.2 ms; the rest of the frame 9 ms. The first save of a session is still 53-71 ms: nothing is kept yet. About a quarter of a second after every autosave the game writes the save's small metadata file on the game
thread and waits for the disk (4 ms here, one frame of about 13 ms; more on a slow disk).

## 12. Real play (measured for 2.3)

Until 2.2 every number came from travelling. The test rig can now play the character through the game's own controls (`tests/rig/play.cpp`, scripts `tests/rig/scripts/play_*.txt`): walk, sprint, turn the camera, open
menus, fight, open doors and chests, talk, quick save and load. One session per topic with every fix off and one with 2.3, each action several times. The first time shows what loading something costs, the repeats what the action costs.

Longest frame in ms, first time / repeats:

| Action | Game as it is | With the fix |
|---|---|---|
| Sprinting in open country | 31 / 27 | 10 / 9 |
| Walking through a town | 21 / 22 | 10 / 10 |
| Sprinting through a town | 63 / 61, 47 frames over 16.7 ms | 15 / 15, none |
| First camera turn in open country | 233 | 9 |
| Inside the ruins, inside a shack | 10-20 / 15-21 | 8-10 / 9 |
| Leaving the ruins | 19 / 34 | 9 / 14 |
| Leaving a shack | 39 / 58 | 12 / 12 |
| First spell, first hit | 19 / 9-14 | 6-9 / 8-9 |
| The autosave when a fight ends | 164 / 88 | 53 / 30 |
| Quick save, the first save of a session | 169 | 62 |
| Taking from a chest | 21 / 18 | 23 / 17 |
| Opening the inventory | 32 / 25 | 30 / 23 |
| Opening the map | 47-105 | 49-111 |
| The map tab, the quests tab | 49, 43 | 49, 43 |
| Opening the save menu | 63-75 | 62-75 |
| Closing the map (two long frames) | 43 + 32 | 43 + 42 |

* **The game saves the moment a fight ends** (7 of 8 fights in the test), so that frame is part of every fight. Standing, with the save fixes off and on: 144-155 ms (12 saves) against 28-33 ms (11 saves) with 2.2,
  and about 3 ms less with 2.3. A dialogue with the companion that was opened and closed again did not save.
* **On foot and at doors** the long frames are the travel hitches of sections 1-5 again, and the fixes for those remove them.
* **Menus are not helped.** Opening the map is one frame of 50-110 ms on the render thread every time, the save menu one of 62-75 ms on the game thread; neither has been looked into.
* **One thing is worse with the fix: the map.** Closing it makes two long frames. The first (43 ms) is the game's own. The second is 19-38 ms without `GpuBatching` and 42-44 ms with it, and in 5 of 12 closes
  one frame of 62-66 ms came on top. Opening the map is 48-91 ms without it and 86-120 ms with it. Of the four engine settings behind `GpuBatching` it is `r.RHICmd.ParallelTranslate.BatchSubmissions=1` alone
  (each switched on by itself, two sessions): a task thread then waits about 30 ms for the graphics driver inside a draw call. This has been so since 2.0. Its share of the frame rate is small: standing in the village 159.5 fps with all four settings, 157.8 without this one,
  141.0 with none; in the route flight 163.6 against 161.3 fps. So about 1 % more frames for a map that closes worse. Not changed in 2.3; leaving that one setting out is the obvious next step.
* Weather changes (storm, fog, clear) made no long frame. A quick load is 3.4-3.8 s of loading either way.
* **23 minutes of mixed play with 2.3** (walking, menus, fights, doors, chests, an autosave about every 90 s): the ordinary frame stayed at 5.3-5.5 ms from the first minutes to the last and the number of loaded
  objects stayed level, so nothing builds up. After the first minute every frame of 50 ms or more was the map or another menu, except one door opened for the first time (52 ms). No autosave reached 50 ms.

**Limits.** A script is not a player: it walks up to a creature and strikes, and the character cannot die. One save game, one place per topic, one session per side, so single numbers can be off by a few ms.
The save has no fast-travel point, no mount and no separate dungeon level; bosses, quest scenes and co-op are not covered.

## 13. Autosaves wait until you stand still (`fix_autosaves.cpp`, since 2.4)

**Cause.** An autosave is one long frame. Sections 7, 10 and 11 brought it from 144-186 ms down to 24 ms on a road and 38 ms in a town, but an ordinary frame is 5-6 ms, so it still stands out. What is left is mostly
collecting: the game runs the "prepare for save" events of every object near the player on the game thread, in one frame, and nothing may change meanwhile. No version made that short enough not to show in the middle of a ride. So 2.4 changes when the save is made.

**When the game saves.** Its request function (`61cfb70`) gets a reason:

| reason | held by `AutosaveMode=1`? |
|---|---|
| timer, 300 s after the last save | yes |
| a fight ended | yes |
| a dialogue ended | yes |
| level change, manual save, quick save, co-op, a request from one of the game's scripts, the story | never |

On the test ride the game asks because of fights: creatures notice the rider and give up. A second request within 30 s of a save is refused by the game itself. (The rides recorded for 2.3 have five or six saves because the ride script asked for
two of them and the test driver's command removes the 30 s limit; on that path the game makes about two.)

**Fix.** The save itself is untouched. The fix calls the game's request function with the game's reason, or does not call it yet. A request the game would refuse anyway goes straight to the game and is refused. At most one request waits, and
it is made at the first hidden moment:

* the player has stood still for a second (place and view; moving slowly counts as moving), or
* the game's window was left less than two seconds ago.

In both cases the world's clock must run, no menu may be open, the player must have the controls, the camera must be on the player or on another pawn (not on a film camera), no fight may be on, and the game's own check (`61cb530`: dialogue, death, loading, the 30 s, maps
without autosaves) must allow it. The call is made between two frames, from the main loop only.

After `AutosaveMaxWaitSec` (300 s) a waiting save is made anyway, also while you ride or fight, as soon as the game's check allows it and the world's clock runs. The game's timer saves in fights too. If a request starts no save, it is kept and made
again 30 s later. The safety net (`AutosaveSafetyNet`) makes a save when the window is left and the last save is more than two minutes old. That can be a save the game would not have made.
A waiting request ends when another save is made, or with the world it belongs to; the game saves by itself before it leaves a world.

`AutosaveMode=0` is the game's own timing, `2` drops the three held kinds. `AutosaveOnTimer`, `AutosaveAfterFight` and `AutosaveAfterDialogue` switch off one reason each.

**The price.** While a save waits it does not exist. If you die or the game crashes in that time, you go back to the save before it. With the default you lose up to five minutes more than in the unmodified game, or longer if the game refuses a save when
the limit is reached. The long frame is not gone either: it falls into a moment in which a player hardly sees it, and the frame-time line still shows it.

**What the reviews found.** Three independent readings of the code, one per version. None found a way to a damaged save.

1. The first version could save while a menu was open, which the game's autosaves never do: its timer stands still there. It had no time limit by default, so a death could cost any amount of play. It could save in a fight, and from inside a film's
   message loop. It forgot the request before it knew whether a save had started. Changed: the 300 s limit, no saves in menus, only the main loop's own call, one waiting request at most, tied to its world.
2. The second version had no time limit in a fight, although the game itself saves there. It could let a save through one frame after the world had stopped, if no mouse cursor shows it (gamepad). And its camera rule might never have allowed a
   save on a mount. All three changed.
3. The third version was found ready as a default. One remark: a scripted scene that leaves the camera on a character and the controls switched on counts as standing. The game's timer can save there too.

**Tested** in the game, one run per version:

* Version 1, 20 rules: held while riding, made at the stop, each mode and switch, the time limit, a refused request made later. 19 passed. The one failure was the safety net: the game's window was not in front during the run, so it could not be left.
* Version 2, 25 rules: 24 passed, among them the safety net, no save in a fight, on the map or in the pause menu, leaving a level and loading the save. All 13 big saves were identical to the game's own way. The failure was in `AutosaveInMenus`, see "Tried and left out".
* Version 3, 12 rules: the time limit in a fight, a pause without a cursor, the camera on another character and on none. All passed, after a correction of the test's reader: it had demanded one save where a real fight had added a second,
  also made by the time limit. 7 saves identical.
* A rehearsal of the 7-minute ride with the default settings: the game asked once, 133 s into the ride. The save waited 279 s and was made 1.0 s after the rider had stopped. No frame of the ride was a save.

**Open.** Mounts: the test driver cannot ride one, and the game's mount class was not identified. That a waiting save is made when you stop while mounted follows from the code only; if not, the time limit makes it. The log names each combination of
player and camera it meets once, so a real ride will show it. Also not tested: the character creator, films, a gamepad.

## 14. Lumen's table (`LumenUpload` and `LumenListRoom` in `fix_lumen.cpp`, since 2.4)

This was the largest group of small ticks in the ride: in a profile without saves 113 frames of 9.5 ms or more, up to 12.2 ms.

**Cause.** Lumen (the indirect light) keeps a table for the graphics card that says, for every copy of every mesh, which light card belongs to it. A wood or a meadow is one mesh with up to a million copies, each with a card of its own. When one card
is made (`36bc160`) or thrown away (`36d4e60`), the game puts the whole mesh on the list of changed meshes, and the task `36ba200` writes the entry of every copy again. The render thread waits for it (`32f2ca0`). In one section of a forest flight that was
387 million entries and 1.9 s of work; the longest table took about 6 ms.

**First version: the same work, faster.** All entries, but with memory asked for ahead. Off/on/on/off, frames of 10 ms or more: off 43 and 54, on 8 and 37. One "on" section was better, the other hardly. It failed the rule set before the test: the loop
waits for memory, and that much memory has to be read either way. It is still there as `LumenUpload=2`.

**Second version: only the cards that changed.** The fix notes which card came or went and writes those entries only. A mesh that is on the list for any other reason, or whose table was not yet written in full at its place, is still written
in full. The gain was clear in both "on" sections (frames of 10 ms or more 50 and 40 -> 3 and 4, 1 % low 99.5 and 101.1 -> 128.8 and 129.7 fps). **But its self-check failed, with 2,560,084 wrong entries.** The check counted
an entry again at every upload for as long as it stayed wrong, so that number is far too high as a count of wrong entries, but they were real. The cause: a card remembers the place its mesh had in the scene's list when the card was made. When the card goes, the
game marks whatever mesh is at that place now. If the list was reordered in between, another mesh is marked and the right one keeps an old entry. In the unmodified game this hardly shows, because the next upload writes the whole mesh again.

**The version that ships** notes a card by the address of its mesh, not by its place, and also when the mesh is on the list already. As a net, a mesh written by card also gets 1,024 of its other entries renewed at each upload.

**The check.** In the test build `LumenUpload=3` keeps a copy of what the graphics card's table holds and compares it after every upload with what Lumen's own data say it should hold; the net is cut down to one entry, so the notes have to be right by themselves. Two flights:
0 wrong entries, with up to 3,690 meshes per 5 s written by card. The game marked another mesh up to 911 times per 5 s, which fits the cause above. The ordinary rides run without this comparison, so they say nothing about wrong entries. So the whole 7-minute ride was made once more with the check on, on the final code: 78,472 uploads, 65,121 times a mesh written by card, 1.4 billion entries not written again, 0 wrong.

**Measured** on the same stretch, one section each way, without the check:

| | off | on |
|---|---|---|
| frames of 8.3 ms or more | 56 | 5 |
| frames of 10 ms or more | 24 | 2 |
| 1 % low | 109.0 fps | 131.5 fps |
| longest table | 5.4-6.0 ms | 0.5-1.0 ms |
| writing tables, per 5 s | 327-397 ms | 37-80 ms |

In the ride: 553 frames of 8.3 ms or more with everything but this fix, 136 with it (one ride each).

**`LumenListRoom`.** Lumen also keeps lists of all copies in the scene. When one is full, the engine gets a bigger one and moves everything (`3797510` > `128e3c0`), while the render thread waits: 18 ms, in a frame of 25 ms. The fix asks for room for a million
entries once a list holds 16,384, and for eight million if it outgrows that. The long move then normally falls into the first seconds: in the test the list grew once at the start, 7.7 ms, and the frame in the ride was gone. The price is
32 MB of reserved memory per such list, 256 MB for one that passes a million. Windows counts reserved memory even before it is used, which matters on a PC with a small page file.

**What the review found** in the shipped `LumenUpload`: the cause was confirmed in the disassembly and noting by address found complete. Three points: the count for the renewing net was shared by all meshes, so it could miss some; many
meshes leaving in one frame would have forced a slow search on the render thread; and notes could be lost if an announced upload never came. Now each mesh has its own count, lost meshes are found in one pass, and after a missing upload everything is
written in full. The second reading found nothing new, and the second flight with the check was made after these changes.

**Open.** The table was compared, the picture was not.

## 15. Places of plants, written by several threads (`fix_scene_upload.cpp`, since 2.4)

**Cause.** When meshes arrive, the engine writes the place of every copy into its table of the scene (`353fb60` > `353ad10` > `3543270`). It can share that work between threads in portions of 64 copies, but it decides by the number of meshes or of rows of extra data: more than
2,048 of either (`353c23b`). The number of copies is never looked at. One mesh with tens of thousands of trees is therefore written by one thread, and the render thread waits for it.

**Fix.** `SceneUploadThreads` changes one byte in each of two comparisons, so that the number of copies decides instead of the number of meshes. The code that shares the work is the engine's own. A review found that its portions write only to their own places.

**Measured**, off/on/on/off at two places of the ride:

| | off | on |
|---|---|---|
| place 1: longest frame | 12.4 / 11.5 ms | 8.2 / 8.3 ms |
| place 2: longest frame | 13.4 / 11.9 ms | 8.3 / 8.5 ms |
| place 1: frames of 8.3 ms or more | 2 / 10 | 0 / 0 |
| place 2: frames of 8.3 ms or more | 4 / 6 | 0 / 1 |

**Are the plants in the right places?** Three places, each entered four times (off, on, on, off), with the world stopped: the pictures with the fix differ from the game's no more than two of the game's own differ from each other
(clouds, fog, a companion walking), and the plants stand in the same places in all twelve. One of the three shows mostly rock. 148 levels loaded in a stress run, none with a missing collision body.

## 16. The sun and the moon, built anew ten times a second (`fix_sky_light.cpp`, since 2.4)

**Cause.** The game's sky script gives the sun or the moon new values for its light shafts 9.4-9.8 times a second: scale, threshold and highest brightness (`28cb800`, `28cb8c0`, `28cb740`). They differ from the last ones by 0.01-0.05 %. The engine answers any
difference in the same way: it takes the light out of the scene, builds it again and tests it against every object. That is 2.5-3.3 ms on the render thread each time.

**Fix.** `CalmSkyLight` hands the light every value as before, but lets it be rebuilt only when a value is more than 1 % away from the one it was built with. One rebuild in 8-20 s is left. Any other reason to rebuild a light goes through and brings all values
up to date.

**Measured**, off/on/on/off on the same path:

| | off | on |
|---|---|---|
| standing: render thread spikes per second | 8.6 / 8.4 | 0.0 / 0.0 |
| standing: 1 % low | 136.5 / 134.4 fps | 138.0 / 138.1 fps |
| flying: render thread spikes per second | 12.3 / 12.0 | 3.5 / 3.9 |
| flying: frames of 8.3 ms or more | 64 / 62 | 68 / 82 |
| flying: 1 % low | 95.4 / 96.5 fps | 93.3 / 91.7 fps |

**The flight test alone shows no gain in frame time**, perhaps a small loss, perhaps noise: the PC was building other things at the time. The ride decided. In the first ride with this and the other fixes of that hour, the frames in which the render thread stood
out from its neighbours by 1.8 ms or more went from 4,353 to 789. That ride had the first `LumenUpload` in it too, and none was made with only this one switched off, so its own share in the ride is not known.

**Is the picture the same?** Dawn, noon, dusk, night and storm, world stopped, camera on the sun or the moon: exact values, values 1 % lower, exact values again. In all five the 1 % step differs from the exact picture no more than two exact pictures differ from each other
(dawn 1.31 against 1.45, storm 0.66 against 0.69, of 255).

**Open.** Around dawn 3.8 spikes a second are left with the fix on; they have other causes.

## 17. Areas that leave, and fishing areas (`fix_areas.cpp`, `fix_fish.cpp`, `fix_collision.cpp`, since 2.4)

**Cause.** When a map cell stays behind, the engine unregisters its parts a little per frame, but then ends all its actors in one frame (`2b84290`, called from `31df3da`). Ending an actor writes its state into the save's records; the actor that holds the navmesh
takes all of its tiles out in one go. That gave long frames at the same places in every ride.

**Fix.** `SpreadAreaUnload` ends one actor at a time and lets the engine look at the clock after each. The cell's navmesh tiles go first, 64 per call (this part needs `NavmeshSpread`). The engine has a switch for ending actors in portions, and that alone already removed most of these ticks
in a ride. The fix does not use it, because of the saves. The same setting lets the engine look at the clock after every actor of an arriving cell instead of after ten.

**The save guard.** With a cell half gone from one frame to the next, a save could find some of its records new and some old. The game does not collect actors of a leaving cell, so nothing would make up for it. Before a save begins, the fix therefore ends the rest
of such a cell with the engine's own function. That is a state the game leaves cells in today. The hook that spreads the work is only installed if the guard is.

**Measured** by place, separate rides of one night, 2.3 against the first build with several of the new fixes together:

| second of the ride | 2.3 | with the fixes |
|---|---|---|
| 61.6 | 15.3 ms | not among the long frames |
| 123.4 | 21.7 ms | under 11.6 ms |
| 159.7 | 15.3 ms | 12.5 ms |
| 181.0 | 17.2 ms | 12.0 ms |
| 364.5 | 18.3 ms | not among the long frames |
| 405, 409 | 16 ms | not among the long frames |

**Checked.** Saves asked for on purpose while a cell was half gone: 12 with the first version and 4 with the second. Each time the guard completed the cell first, no actor was left over, and the save was identical to the one made the game's own way. At 5000 uu/s cells do not pile up: at most 4
waiting instead of 3, 69 ms on average instead of 54, the longest 361 ms against 365.

**Fishing areas.** Areas for fishing that were placed by hand have a loop of their own for their first fish (`5ffa420`), which `SpreadFish` did not cover until 2.3. It now makes one fish per frame. The longest step went from 7.6 and 9.3 ms to 1.9 and 2.1 ms (off/on/on/off).

**What the reviews found.** No path to a wrong save. But fish could be made for an area that had already gone, and would never have been removed; a cell whose navmesh cannot be taken out could have hung the game or never left; and the guard skipped
every half-gone cell while any actor was being ended. All three were changed. In the game an area then left with 50 fish still to come, and none was made afterwards.

**Bodies of a leaving mesh.** `CollisionInSteps` already ended the collision bodies of a leaving wood in steps; now they are also deleted in those steps. Deleting them all together took 4.8 ms in a profile. The stress run (148 levels, none with a
missing body) and the ride after it were clean. The review found that each body is deleted once. It did not check whether some engine code reads a body of a hidden mesh without testing for "empty".

**Open.** One actor cannot be split. A spawner that takes its characters with it takes 3-4.5 ms. A leaving cell's records are written some frames later than in the unmodified game.

## 18. Loading in steps (`fix_search_tree.cpp`, `fix_loading.cpp`, since 2.4)

**`CollisionTreeInSteps`.** The physics makes its search tree anew all the time on another thread; one takes a second or more. Every change meanwhile goes into a queue. When the new tree is ready the whole queue is applied to it in one physics step (`1f40740`),
and the game thread waits: 1,000-2,000 changes while an area loads. The fix applies at least 256 per step, in 40 steps at most. The old tree gets every change at once and stays in use until the new one is complete, so nothing is missing at any time.

This fix was built once before and left out, because it showed no gain of its own. It was judged by total stutter at 5000 uu/s, where frames of 50-150 ms hid it. The frames it is for are 10-13 ms long and show at riding speed.

**`LoadingInSteps`.** The game thread finishes what the loading threads have read, with 15 ms allowed per frame. What arrives at once is therefore finished at once. The fix allows 3 ms, for at most four frames in a row; if there is
still work then, the game's own limit counts again. Loading screens, and limits the game raises because the ground under you is late, are not touched.

**Measured** together, off/on/on/off over a stretch of the ride:

| | off | on |
|---|---|---|
| longest frame | 14.0 / 13.1 ms | 11.7 / 10.7 ms |
| frames of 10 ms or more | 16 / 11 | 4 / 5 |
| frames of 12 ms or more | 6 / 2 | 0 / 0 |
| 1 % low | 108.7 / 113.0 fps | 120.5 / 119.5 fps |
| longest tree update | 6.70 / 5.51 ms | 2.36 / 2.71 ms |
| longest finishing of loaded objects | 6.54 / 7.64 ms | 3.00 / 3.01 ms |

A stress run with jumps, the menu and quitting while bodies wait: 148 of 148 levels complete, no crash. The review found nothing in either.

**Open.** The two were not measured apart. A single object that takes long to finish can still go over the 3 ms.

## 19. The first save, and the frame after a save (`fix_save_warmup.cpp`, `fix_quiet_free.cpp`, since 2.4)

**`SaveWarmup`.** `SaveReuse` (10) has nothing kept at the first save after loading a game. The warm-up makes those bytes beforehand, between frames, about 1 ms per frame: 15,250 records in 130 frames in the test. It writes no file and changes nothing in the
game's save object, and any save stops it. The save still compares each record with what was kept, byte for byte. With the kept bytes thrown away on purpose, the first save's frame was 37.6 and 37.8 ms without the warm-up and 24.3 ms with it (village).

**`SaveQuietFinish`.** A quarter of a second after an autosave the game lets go of several copies of the save, about 59 MB each. The engine's allocator gives them back to Windows while it holds a lock that the main threads need. The fix makes that call on a thread
of its own, with at most 64 blocks and 256 MB waiting. The allocator has already forgotten such a block, and its addresses stay taken in Windows until the call, so nobody can be given it twice.
Longest frame in the half second after a save, median: village 11.6 -> 10.0 ms, town 13.6 -> 11.4 ms. **That is a gain of 1.6 and 2.2 ms, and it missed its own target of 9 ms.** It stays because the gain is above the 1.5 ms set as the least worth keeping. What is left there is
at least partly the small metadata file, which the game writes on the game thread. We leave that alone: writing it later would lengthen the time in which a crash leaves a save without it.

**Checked.** 49 saves in a village and a town, all compared in full, all identical. A review found no way to change a save's bytes, but a possible crash: if a save on another thread failed its check during a warm-up step, the kept records were dropped while in use. Fixed, together
with running the warm-up only from the main loop and what happens when memory runs out.

**Open.** After really loading a game, writing the records in the first save still took 18.9 and 20.2 ms, against about 4 ms in the test above. About 16 ms of that is put down to things used for the first time, which the warm-up does not prepare (the output buffer growing, new buffers, helper threads
starting), and about 3 ms to records that had changed since. A change for this is thought out but not built. The first save after a second load, and quitting right after a save in a town, were not reached by the test.

## 20. Two waits for memory and disk (`fix_shader_cache.cpp`, `KeepFrameMemory` in `fix_gpu.cpp`, since 2.4)

**`ShaderCachePlain`, off by default.** This is the other half of section 4. Windows writes its shader cache back now and then in the middle of play, and a frame that needs a new pipeline at that moment waits. Windows keeps this file compressed (NTFS), and small writes to a compressed file are
slow. With the setting on, the game's own cache file is unpacked once while the game starts, and Windows' request to compress it again, made whenever it opens the file, is not passed on.

| four runs, off/on/on/off | off | on |
|---|---|---|
| write-backs during play | 194, 202, 230 ms | 39, 29, 23 ms |
| longest wait of a test pipeline made meanwhile | 195 / 229 ms | 18-29 ms |

The unpacking took 5.9 s, once; the file went from 1,582 to 1,614 MB on disk. The cache files of other programs were not touched. **It is off because it changes a property of a Windows file outside the game's folder**, and that should be your decision; we recommend it. Set back to 0,
Windows compresses the file again at the next start. It does not change an ordinary ride, only the rare spike.

**`KeepFrameMemory`.** The renderer's scratch memory grows by a block of 128 MB when a frame needs a little more, and the block is freed after 16 frames without use. In a 7-minute ride that happened 26 times. The engine reads the number of frames once at start-up (`3ea1b11`), so
the fix puts 100,000 into that code when the game starts. (The first version set the engine's switch later and had no effect; the review found that.) With it the video memory grew by such a step once in the ride and never shrank by one. The cost: 175 MB more video memory at the highest point of the ride, 224 MB more at its end.

**What it is for is not proven.** Now and then a ride has a single frame of 24-30 ms in which neither the game nor the render thread works: about one ride in three. In the last one seen, 27.4 ms, video memory grew by exactly 128 MB within the same second. But most of the 26 other steps in that ride made no long
frame, and no profile has caught such a frame, so this may be chance. One ride with the setting has had no such frame. That proves nothing yet. Unlike `KeepMemoryPools` it does not give blocks back when video memory is short, and after a peak (a change of resolution, say) several may stay for many minutes.
Set it to 0 if your card is at its limit.

## What is left in the ride

The 7-minute ride with the game's saves switched off, one ride each. The PC was partly busy with other work that night, so read the large differences and not the small ones:

| | 2.3 | everything in 2.4 |
|---|---|---|
| longest frame | 25.0 ms | 12.6 ms |
| frames of 16.7 ms or more | 4 | 0 |
| frames of 12 ms or more | 33 | 2 |
| frames of 10 ms or more | 180 | 13 |
| frames of 8.3 ms or more | 683 | 104 |
| 1 % low | 104.9 fps | 128.6 fps |
| average | 175.6 fps | 179.4 fps |

An earlier ride of the same night, without `SceneUploadThreads`, `KeepFrameMemory` and the deleting of bodies in steps, had the 27.4 ms frame of section 20.

The longest frames left, by cause:

* **Bodies of characters** in the town at the end: 10.5-12.6 ms. Making a character's animation with its first pose is one call of the engine.
* **The physics step**: 11.4 ms at one place where an area has just left. The game thread waits for the physics. Another frame of 11.4 ms, near the end of the ride, was not looked into.
* **An arriving area**: 11.2 and 10.9 ms at two places, making the bodies of one instanced mesh.
* The profile made before the last fixes also has frames with several small causes at once (up to 10.3 ms), waits for occlusion queries or the graphics card (9.7 ms) and garbage collection (10.5 ms). Nothing was built for these.

## Tried and left out

| what | result |
|---|---|
| `r.Nanite.MaterialVisibility=1` ("12 % faster") | **scenery was missing.** Always compare pictures |
| First pose of far-away NPCs later | 8-9 % less stutter at 5000 uu/s, nothing at riding speed; an earlier version showed the stiff reference pose for a frame |
| Video memory freed on another thread | small gain, nothing left to do once `KeepMemoryPools` is on |
| Spreading the physics search tree update (`CollisionTreeInSteps`) | no gain of its own once `CollisionInSteps` is on; removed then. Back since 2.4, see [18](#18-loading-in-steps-fix_search_treecpp-fix_loadingcpp-since-24) |
| Epic's `p.Chaos.EnableAsyncInitBody` | experimental, changes locking in about 50 places: too risky. Asynchronous body creation in one run: no gain, worst frame worse |
| Streaming granularity 1/1/1, time slice 2, EndPlay 5 | no gain that could be told from noise |
| Asynchronous navmesh queries for triggers | no gain |
| Larger ray tracing geometry pool, longer transient caches | no gain |
| Buffered occlusion queries | slower (+0.14 ms GPU, +0.18 ms frame) |
| Async compute for sun shadows, HZB, skinning, TSR | no gain |
| `s.StreamableDelegateDelayFrames=2` for everything | no better than spreading NPCs alone, delays all loading messages |
| Writing the game's own `StreamingWatchdog.log` on another thread | works (43 lines: 31.6 -> 0.5 ms on the game thread), but a slow line is rare: about 5 in 40 runs. Not worth a hook and a thread |
| Writing byte arrays in blocks (the Oblivion fix's `SaveBytesBulk`) | this engine version already does it |
| `s.AsyncLoadingTimeLimit` | leave it alone: the game raises it itself to keep you from falling through ground that is not loaded yet |
| `SkipDrawWhileCompiling`: leave an object out while its shader compiles | no verdict: in the test it never left out a single draw, and without it only one wait was over 20 ms. Stays in the code, off, not in the settings file |
| `AutosaveInMenus`: make a waiting save while the map or a menu is open | the game's own autosaves never happen there, and that such a save is always right is not proven. In a test the game refused a later request; probably a dialogue nearby, not shown for certain. It hides little: beside the opening map a save adds 7-29 ms. Stays in the code, off, not in the settings file |
| The engine's own switches for removing areas in portions (EndPlay and initialisation granularity 1) | most of the ticks at leaving areas went away in one ride. Replaced by `SpreadAreaUnload`, which works in finer steps and completes a half-gone area before a save |
| The tick of the graphics card, ten times a second | it is the sun's shadow being redrawn at each step of the sun (`SunShadowCache`). 0.5-0.65 ms on a frame of 5.8 ms; without the shadow cache every frame costs more than that. Not pursued |
| The body of one character, split over frames | the longest part is one engine call that only the game thread may make; doing it later shows the stiff pose |
| Making the bodies of an arriving mesh's list in parts (what is left at two places of the ride) | the mesh would exist for some frames with a half-filled list, which other engine code reads. Not built |
| `LumenUpload`, first version: write whole meshes, but faster | no reliable gain, see [14](#14-lumens-table-lumenupload-and-lumenlistroom-in-fix_lumencpp-since-24) |

## Traps when measuring

* **Look at what else uses the GPU** (`nvidia-smi pmon -c 1`). An animated screen saver took a quarter of the card for hours here and made every FPS number look wrong.
* **Compare only inside one session** or in alternating runs. The same build gave 13-25 ms frames more or less often from one hour to the next.
* **An offline replay is not the game.** It gave the wrong answer twice (byte arrays, occlusion queries).
* **A faster frame can be a missing object.** Compare pictures of a frozen world, on/off/on/off.
* Hitches come back at the same position on the map, so compare them by position, not by frame number.
