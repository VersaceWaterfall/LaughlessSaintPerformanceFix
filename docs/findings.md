# What makes the game stutter, and what each fix does

For people who want to check, improve or port the work. Addresses are RVAs (image base `0x140000000`) in the game build with exe
stamp `1FCE7DD2` (Steam build 27517935, Unreal Engine 5.8). Function names are the engine's as far as they could be recognised.
Numbers are from 2880x1620, everything on Epic, RTX 5090 and Ryzen 7 7800X3D, unless it says otherwise. "uu/s" = engine units
(centimetres) per second; the mount does about 850.

How to read the evidence: an on/off comparison inside one session, in the order A-B-B-A, counts most. Separate runs count less,
because the state of the PC changes. Every fix except the crash guard (8) and the reuse of save records (10) was built by one worker and then checked by a second one, in the disassembly and in the running game.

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

**Open.** This does not help a pipeline that is needed for the first time. One of those met a write-back in a test: a 160 ms frame **with the fix on**. No fix for that yet, see the [roadmap](../ROADMAP.md).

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

## Tried and left out

| what | result |
|---|---|
| `r.Nanite.MaterialVisibility=1` ("12 % faster") | **scenery was missing.** Always compare pictures |
| First pose of far-away NPCs later | 8-9 % less stutter at 5000 uu/s, nothing at riding speed; an earlier version showed the stiff reference pose for a frame |
| Video memory freed on another thread | small gain, nothing left to do once `KeepMemoryPools` is on |
| Spreading the physics search tree update (`CollisionTreeInSteps`) | no gain of its own once `CollisionInSteps` is on; removed |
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

## Traps when measuring

* **Look at what else uses the GPU** (`nvidia-smi pmon -c 1`). An animated screen saver took a quarter of the card for hours here and made every FPS number look wrong.
* **Compare only inside one session** or in alternating runs. The same build gave 13-25 ms frames more or less often from one hour to the next.
* **An offline replay is not the game.** It gave the wrong answer twice (byte arrays, occlusion queries).
* **A faster frame can be a missing object.** Compare pictures of a frozen world, on/off/on/off.
* Hitches come back at the same position on the map, so compare them by position, not by frame number.
