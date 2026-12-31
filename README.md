# Laughless Saint Performance Fix

**Same graphics. Same gameplay. Far fewer stutters and more FPS in *The Lantern of the Laughless Saint*.**

![Laughless Saint Performance Fix: +20 % FPS, +105 % 1 % low FPS, no stutter left on a 7-minute ride, same graphics and gameplay](docs/img/hero.jpg)

**[Download version 2.4.0](../../releases/latest)** · [How each fix works](docs/findings.md) · [What is still open](ROADMAP.md) · [How to help](CONTRIBUTING.md)

One DLL and one settings file, placed next to the game's exe. It changes the running game in memory only: no game file is touched, and
your saves stay byte for byte what the game itself would have written.

| | |
|---|---|
| **Latest version** | 2.4.0, 31 December 2026. This is the version the author has installed. |
| **Made for** | the Steam build of 19 December 2026 (build 27517935, exe stamp `1FCE7DD2`, Unreal Engine 5.8) |
| **Measured on** | one PC: RTX 5090, Ryzen 7 7800X3D, 2880x1620, everything on Epic, hardware ray tracing on |

## Results

**A 7-minute ride across the whole map at mount speed, with the autosaves the game makes on the way.** Same PC, same save, same path,
same settings. The only difference is the fix: "the game as it is" is the same DLL with every fix switched off. Two rides each, in the
order off, on, on, off. No other mod was loaded. Measured with version 2.4.0.

| | The game as it is | With the fix | |
|---|---|---|---|
| **Average FPS** | 150 | **180** | +20&nbsp;% |
| **1 % low FPS** | 63 | **129** | +105&nbsp;% |
| **Stutters** (frames of 33.3 ms or more) | 18 and 19 | **0 and 0** | |
| Frames of more than 100 ms | 5 and 4 | **0 and 0** | |
| **Longest frame** | 155 and 154 ms | **12 and 13 ms** | |
| Frames over 16.7 ms (below 60 fps) | 183 and 173 | **0 and 0** | |
| Frames of 8.3 ms or more (below 120 fps) | 2,756 and 2,563 | **107 and 110** | -96&nbsp;% |

![Frame times of the ride, the game as it is above and with the fix below. The game as it is has many spikes of 50 to 154 ms, with the fix the line is flat and no frame is longer than 13 ms.](docs/img/ride.png)

What the chart shows, said plainly:

* **With the fix the line is flat.** No frame of the ride took longer than 13 ms, so not one frame in seven minutes fell below
  60 fps. In the game as it is 173 to 183 did, and 18 or 19 of them were stutters nobody can miss.
* **The two tall spikes with a mark under them are autosaves.** The game made two in the seven minutes, one when a fight near the
  path ended and one by its 5-minute timer, and each froze the picture for about 150 ms.
* **With the fix the autosave is not gone. It waits.** The game asked for its save at the same moment. A save that is waiting also stands
  for every automatic save that comes due while it waits, so one save was made where the game alone made two. The fix held it and made it one
  second after the ride ended, when the character stood still: one frame of 74 ms there (the first save after a long journey is the
  longest, later ones take 24-38 ms). It is not in the chart because the chart ends where the ride ends. A save waits for 5 minutes at
  most: had this ride gone on for 20 seconds more, that frame would have been in it. [How that works and what it costs](#autosaves-version-by-version).
* **The other spikes are the world loading in and out as you ride:** paths for characters, the fish of a lake, the collision of a
  forest, characters near a town, areas that stay behind, the light of a wood. In the game as it is 16 or 17 of them per ride were
  stutters, the longest 151-155 ms (the spike at 1:14). With the fix the longest is 12-13 ms.
* **The whole line sits lower: more FPS all the time.** Standing still, before and after the ride: 126 -> 149 fps in a village and
  133 -> 166 fps in a town. This part comes from changes in how the graphics card is used, and the picture stays the same (see below).
* **The two rides of each side agree** to within 0.3 % in FPS, so this is not luck of the run.

How it was measured, so that you know what is in it and what is not:

* A script moves the character along the path at the mount's speed, so that both sides ride exactly the same way. There is no
  mount animation, no fight, no menu and no player input in it.
* The double-check of the first three saves (see [below](#what-it-does-not-fix)) was switched off for these rides. With it, the first
  three saves after installing stutter like the game's own.
* The chart shows the second ride of each side. All four recordings gave the table above.
* **This table cannot be set beside the one that stood here for 2.2 and 2.3.** That ride's script also asked the game for saves by
  itself, five or six in seven minutes where the game alone makes two. This one has only the game's own. Two things said here about
  those rides were also wrong: "every stutter that is left is an autosave" (two of the four rides with the fix had one frame of 24-25 ms
  that was no save), and that the game makes five or six saves in such a ride.
* **Against 2.3,** one ride with the same script: longest frame 64 -> 12-13 ms (with 2.3 its two autosaves fell into the ride, 64 and
  33 ms, and one more frame took 26 ms), frames below 60 fps 7 -> 0, frames of 8.3 ms or more 685 -> 107-110, 1 % low 104 -> 129 fps,
  average 176 -> 180 fps.

**Your gain depends on your PC.** These numbers are from one very fast PC. Most of the stutters that are fixed are work for the
processor, so a slower processor should have longer ones to begin with. Nobody has measured that yet. If you do,
[please send the numbers](../../issues/new/choose), good or bad.

### Flatter still: a frame cap (your choice)

The fix sets no frame cap. If a ruler-flat line matters more to you than the highest FPS, a cap is the strongest lever that is left:
the small waves in the line above are the picture getting cheaper and dearer as you ride, and a cap below what your PC can do evens
them out. One ride with 2.4.0 and a cap of 144 fps, against the same ride without a cap:

| | 2.4.0, no cap | 2.4.0, capped at 144 fps |
|---|---|---|
| Average FPS | 180 | 144 |
| 1 % low FPS | 128-129 | **136** |
| Longest frame | 12-13 ms | 11.5 ms |
| Frames of 8.3 ms or more | 107-110 | **49** |
| Frames more than 1 ms longer than the usual frame | 8.3 % | **0.13 %** |

![Frame times of the ride with version 2.4.0, without a cap above and with a cap of 144 fps below. Without a cap the line wavers between 4 and 8 ms; with the cap it is a straight line at 6.9 ms with a few short ticks of up to 11.5 ms.](docs/img/ride-cap.png)

With the cap 99 of 100 frames took between 6.94 and 7.00 ms. What is left are short ticks of up to 11.5 ms, mostly where a town or a
village loads in. One ride only, measured with the engine's own limit (`t.MaxFPS`) and with autosaves off; the frame-rate limit in the
game's settings or in your graphics driver should do the same, which was not measured. Pick a cap your PC holds at all times.

### Autosaves, version by version

In the game as it is an autosave freezes the picture for 150-200 ms. Versions 2.0 to 2.3 made that frame shorter. The frame in which
the game autosaves, standing still, 24 saves a side:

| | 2.2 | 2.3 and 2.4 |
|---|---|---|
| On a road | 28.3 ms | **24.1 ms** |
| In a town | 49.5 ms | **38.5 ms** |
| The first save after loading | 53-71 ms | 2.3: 53-71 ms; 2.4: 24 instead of 38 ms in one test in a village |

That is still a frame you can see in the middle of a ride, and more than half of it cannot be moved off the game's main thread from
outside. So **2.4 does not make the save shorter, it moves it**: with `AutosaveMode=1` (the default) an automatic save waits until you
have stood still for a second or have left the game's window, where one frame of 24-38 ms does not show.

* A save that has waited 5 minutes is made anyway, wherever you are. You can change that limit, go back to the game's own timing
  (`AutosaveMode=0`) or switch these saves off (`2`; one is then still made when you leave the game's window and the last save is more
  than two minutes old, unless you also set `AutosaveSafetyNet=0`).
* **A save that waits does not exist yet.** If you die or the game crashes before it is made, you go back to the save before it.
* Your own saves, quick saves and the saves at level changes are never held back. What a save contains does not change.

### Real play: on foot, doors, fights, menus

Measured with 2.3 and not again with 2.4: a script plays the character through the game's own controls. One session per topic
with every fix off and one with 2.3. Longest frame, the first time an action happens / when it is repeated:

| | The game as it is | With the fix |
|---|---|---|
| Sprinting in open country | 31 / 27 ms | **10 / 9 ms** |
| Sprinting through a town | 63 / 61 ms, 47 frames below 60 fps | **15 / 15 ms, none** |
| First camera turn in open country | 233 ms | **9 ms** |
| Leaving a shack | 39 / 58 ms | **12 / 12 ms** |
| Leaving the ruins | 19 / 34 ms | **9 / 14 ms** |
| First spell, first hit | 19 / 9-14 ms | 6-9 / 8-9 ms |
| The autosave when a fight ends | 164 / 88 ms | **53 / 30 ms** |
| Taking from a chest | 21 / 18 ms | 23 / 17 ms |
| Opening the inventory | 32 / 25 ms | 30 / 23 ms |
| Opening the map | 47-105 ms | 49-111 ms |
| Opening the save menu | 63-75 ms | 62-75 ms |
| Closing the map (two long frames) | 43 + 32 ms | 43 + 42 ms |

* **On foot, at doors and after fights the fix does what it does when travelling.**
* **Menus are not helped.** The map and the save menu cost a frame of 50-110 ms every time you open them, with or without the fix.
* **One thing is worse with the fix: closing the map,** by about 10 ms, and now and then one more frame of 62-66 ms. One of the engine
  settings behind `GpuBatching` does it; it is worth about 1 % of the FPS. It has been so since 2.0, was only found with 2.3 and is
  unchanged in 2.4.
* In 23 minutes of mixed play with 2.3 nothing built up: the ordinary frame stayed at 5.3-5.5 ms from start to end.

A script is not a player: it walks up to a creature and strikes, and the character cannot die. One session a side, so single numbers
can be off by a few ms. [All of it](docs/findings.md#12-real-play-measured-for-23).

### The worst case: flying across the map

A stress test, not normal play: a flight across the whole map at about six times mount speed, so that the game has to load the world
as fast as it can. This is where the travel stutters show most clearly. No autosaves in this one. Two flights each, measured with 2.4.0.

| | The game as it is | With the fix |
|---|---|---|
| Average FPS | 142 | **170-171** |
| 1 % low FPS | 37 | **107** |
| Stutters (frames of 33.3 ms or more) | 17 and 19 | **0 and 0** |
| Longest frame | 153 and 153 ms | **15 and 20 ms** |
| Frames over 16.7 ms (below 60 fps) | 115 and 122 | **0 and 1** |
| Frames of 8.3 ms or more (below 120 fps) | 1,063 and 1,073 | **139 and 140** |

![Frame times of the stress test, the game as it is above and with the fix below. The game as it is has spikes of up to 153 ms, with the fix the line is flat and no frame is longer than 20 ms.](docs/img/stress.png)

The longest frames that are left (15-20 ms) all come at one place near the end of the flight, where several areas leave and arrive at
once; the game as it is needs 100-111 ms there. Against 2.3 on the same night, two flights each: longest frame 19 and 25 -> 15 and 20 ms,
frames of 8.3 ms or more 373 and 382 -> 139 and 140, 1 % low 87-89 -> 107 fps, average 169 -> 170-171 fps.

### The same picture

Nothing is switched to a lower quality. The same frozen scene with every fix off and on:

![Two scenes, each shown with every fix off and with every fix on. The pictures look the same.](docs/img/same-picture.jpg)

Measured, not judged by eye, with 2.4: with every fix off and on, the two pictures differ by 0.36-0.57 of 255 brightness steps on average. Two
pictures taken with every fix off both times differ by 0.39-0.62. So the difference is the game's own flicker from frame to frame. The one
setting that does change the picture, `SmallLookChanges`, is off unless you switch it on.

### Don't take our word for it

* **In two minutes, no tools:** every part of the fix has its own switch in `LaughlessPerfFix.ini`, and nearly all of them work while the game
  runs (the few that are read only at the start are named under [What it fixes](#what-it-fixes)). Ride somewhere, set the switches to 0, save the file, ride back. `LaughlessPerfFix.log` lists every frame of 40 ms or more with
  its time, and says when it was a save.
* **With your own frame-time graph:** any overlay that shows frame times will do. Compare the same stretch with the fixes at 1 and at 0.
* **The exact test above:** the ride is [`tests/rig/scripts/ride.txt`](tests/rig/scripts/ride.txt), the driver that rides it and records
  every frame is in [`tests/rig`](tests/rig/HOWTO.md), and [`tools/charts.py`](tools/charts.py) drew the charts from those recordings.

## What it fixes

The game does several big jobs inside a single frame. The fix makes those jobs cheaper or spreads them over many frames. Nothing is
left out: the same tiles, fish, trees, characters and saves, at the same quality.

| Setting | What the game does | What the fix does |
|---|---|---|
| **Travelling** | | |
| `NavmeshLinks`, `NavmeshSpread` | links up to 4,600 pathfinding tiles with all their neighbours in one frame: up to 165 ms | compares only tiles whose borders can meet (identical links, at most 9 ms) and spreads that over frames, 1-2 ms each |
| `SpreadFish` | puts up to 500 fish into a lake in one frame: 66-77 ms | the same number of fish over 2-3 seconds, 2 ms a frame at most; since 2.4 also in fishing areas |
| `CollisionInSteps` | makes the collision of a big wood or rock field in one go: three frames of 50-70 ms | takes about a third of a second for it; the area appears once it is complete, as before. Since 2.4 the collision of a wood that stays behind is also deleted in steps |
| `CollisionTreeInSteps` (new in 2.4) | brings a new search tree of the physics up to date in one frame while an area loads: about 6 ms | does it over several frames, under 3 ms each; the old tree stays in use until then |
| `LoadingInSteps` (new in 2.4) | finishes what was just loaded in one frame: about 7 ms | takes up to four frames, 3 ms each; when much is loading, the game's own limit counts |
| `SpreadAreaUnload` (new in 2.4) | takes an area that stays behind you out in one go: frames of 15-22 ms at the same places in every ride | a few objects at a time; if the game saves meanwhile, the rest of the area goes first |
| `LumenUpload` (new in 2.4) | when the indirect light of one plant changes, writes a table for the whole wood again, up to a million plants: up to 6 ms | writes only what changed, 1 ms at most |
| `LumenListRoom` (new in 2.4) | now and then moves the whole list of what the indirect light covers: 18 ms | gives the list its room early |
| `SceneUploadThreads` (new in 2.4) | lets one thread write the places of tens of thousands of plants that come into view, and waits for it: frames of 12-13 ms | lets several threads do it, with the engine's own code: about 8 ms |
| `CalmSkyLight` (new in 2.4) | builds the sun and the moon anew about ten times a second for changes nobody can see, about 3 ms each time | leaves them until a value has changed by 1 % |
| `KeepPipelines` | throws graphics pipelines away after a minute or two and remakes them mid-frame, now and then 65-170 ms | keeps them |
| `KeepMemoryPools` | gives empty video memory back and fetches it again seconds later, 14-20 ms each time | keeps it while enough is free |
| `KeepFrameMemory` (new in 2.4) | frees a 128 MB block of scratch video memory and fetches it again, 26 times in a 7-minute ride | keeps it, for about 0.2 GB more video memory. That this prevents long frames is not proven |
| `SpreadNPCs` | near a town, creates up to two characters per frame, each with its body in the same frame: 10-20 ms | one character at a time, its body one frame after it; the same characters |
| **More FPS, same picture** | | |
| `SunShadowCache` | redraws the sun's whole shadow map every frame, because the sun moves a tiny bit every frame | moves the sun in steps of 0.05 degrees and keeps the shadow map in between |
| `GpuBatching` | hands the graphics card many small lists of work | fewer, larger ones; some ray tracing work runs beside other work |
| **Saving** | | |
| `SaveParallel` | writes 15,000+ records one after the other | writes them on several threads |
| `SaveNameCache` | converts about 800,000 names to text per save | converts each different name once per thread |
| `SaveReserve` | grows the output step by step, copying it each time | starts at the size of the last save |
| `SaveReuse` (since 2.2) | writes every record again at every save, though nearly all are unchanged | a record that is byte for byte what it was at the last save gets the bytes it got then |
| `SaveGatherParallel` (since 2.3) | before writing, turns every character, container and other object near you into save data, one after the other on its main thread | does that on the save threads for the kinds of objects whose code was read and found safe for it; the rest stays with the game |
| `AutosaveMode` (new in 2.4) | makes its automatic saves whenever they are due, also in the middle of a ride | lets them wait for a moment in which a long frame hardly shows, see below |
| `SaveWarmup` (new in 2.4) | has every record still to write in the first save after loading | prepares the first save after loading, about 1 ms a frame for a second or two, so that `SaveReuse` already helps there |
| `SaveQuietFinish` (new in 2.4) | gives about 200 MB back to Windows a quarter of a second after an autosave, and waits for it | does that on a thread of its own: that frame gets 1-2 ms shorter |
| **A crash of the game** | | |
| `StreamingCrashGuard` | can read a texture that was just unloaded after a jump across the map, and crash (`3116A56`); 4 of 4 test runs without any fix did | checks first whether the texture still exists; 0 of 3 runs crashed |

Everything in the table is on by default, has its own switch in `LaughlessPerfFix.ini` (0 = the game's own way) and can be switched while the game
runs. Exceptions: `KeepPipelines` and `KeepFrameMemory` are read only when the game starts, and `SaveGatherParallel` can be switched on again only if it was on
at the start. The cause of each stutter, the game function behind it and the measurements
for each fix are in [findings.md](docs/findings.md).

**Off by default, because they change something:** `SmallLookChanges` (a few more frames for a slightly softer picture) and `ShaderCachePlain` (new in 2.4, read
only when the game starts): it takes the compression off the file in which Windows keeps this game's finished shaders, so that Windows' writing to it
in the middle of play, for which the game may have to wait, took 23-39 ms in tests instead of 194-230 ms. We recommend it, but the file belongs to Windows and lies outside the game's folder, so that is your decision.

**When the game saves:** with `AutosaveMode=1` the automatic saves after 5 minutes, fights and dialogue wait until you stand still for a second or leave the game's window. After
5 minutes of waiting they are made anyway, also in a fight, as soon as the game allows one. **A save that waits does not exist yet:** if you die or the game crashes first, you go back to
the save before it. `0` = whenever the game wants, `2` = none of these saves. With `1` and `2` a save is also made when you leave the window and the last one is more than two minutes old
(`AutosaveSafetyNet`). Your own saves, quick saves and saves at level changes are never held back. The other `Autosave...` keys are explained in the ini.

## What it does not fix

* **An autosave is still one long frame:** about 24 ms on a road and 38 ms in a town, and 74 ms for the first one after a long journey,
  against 150-200 ms. Since 2.4 it waits until you stand still, so you should rarely see it. If you travel for more than 5 minutes
  without stopping, it is made where you are. More than half of that frame is the game going through every actor near you, which has
  to stay on the game's main thread.
* **The first three or four big saves after you install it stutter as before, or more.** They are also made the game's own way and compared in
  full, for your safety. The same happens once after each update of the game or of the fix.
* **The first save after loading a game is longer than the rest.** With 2.3 it took 53-71 ms. `SaveWarmup` prepares it: 24 instead of 38 ms in a village, in a test that
  threw away what was kept. After a real load less of it is ready, and that frame has not been measured without the safety comparison.
* **A save that waits does not exist yet** (`AutosaveMode=1`). Dying or a crash before it is made costs the time since the save before. `AutosaveMode=0` is the game's own timing.
* **Autosaves while mounted are not tested:** the test program cannot ride a mount. From the code, a waiting save is made when you stop; if not, the time limit makes it.
* **What is left while travelling:** in a 7-minute ride without saves the longest frame was 12.6 ms, and 13 frames took 10 ms or more (2.3: 25.0 ms and 180 frames). The longest ones
  left are characters' bodies in a town, waits for the physics and the collision of arriving areas ([details](docs/findings.md#what-is-left-in-the-ride)).
* **Menus:** opening the map, the save menu or the inventory costs what it cost before, and closing the map costs about 10 ms more
  ([above](#real-play-on-foot-doors-fights-menus)). The change that was planned for this is not in 2.4; it is still open.
* **Something new on screen** can still cause a single stall, up to 160 ms in tests, when the game needs a shader for the first time.
  `ShaderCachePlain` (off by default) shortens only the part in which Windows is writing its shader cache at that moment.
* **Characters near a town** are created one after the other. The last of a group is there a fraction of a second later than before
  (8 of them after 0.2-0.3 s instead of 0.1 s at high FPS, longer at low FPS). They are made 55 m or more away, the nearest first.
* **Loading screens** are not faster.
* **Memory:** about 0.4 GB more RAM and 0.5 GB more video memory at the end of the ride above, about what 2.3 used. `KeepMemoryPools`
  lets go by itself when less than 1 GB of video memory is free. `KeepFrameMemory` (about 0.2 GB at most) does not: set it to 0 on a
  card at its limit.
* **Not measured at all yet:** bosses, quest scenes, dungeons on a level of their own, a real dialogue with its autosave, co-op, sessions of
  more than half an hour in one go, AMD and Intel graphics cards, cards with little memory, slower processors, Linux/Proton, HDR, frame generation.

## Will the developers fix this themselves?

Moderators on the developers' Discord have told the maintainer that many of the problems this fix deals with are already fixed on
their side and will come in official updates, with or without this project. That is good news and the best ending this project could
have: most of these causes are far easier to fix in the game's own source code than from outside.

Until those updates are out, this fix works on the build you can play today. And when they arrive:

* A fix whose piece of game code has changed switches itself off and says so in the log. It does not guess.
* **This project will be kept up to date for every game update:** tested and measured again on the new build, and every fix the game
  no longer needs taken out.

## Install (two minutes)

1. Download the zip from [Releases](../../releases/latest).
2. In Steam, right-click the game > Manage > Browse local files, and open `The_Holy_Fool\Binaries\Win64`.
3. Put `version.dll` and `LaughlessPerfFix.ini` there, next to `The_Holy_Fool-Win64-Shipping.exe`.

To check that it works, look for `LaughlessPerfFix.log` in the same folder after starting the game. It starts with the version and
lists every part that was installed.

**Update:** replace both files. **Uninstall:** delete `version.dll` and the `LaughlessPerfFix` files. Nothing else was changed.

**After a game update:** each fix checks the game's code before touching it. If the code has changed, that fix stays off, says so
in the log, and the game runs as it would without it.

## Is it safe for my saves?

* The game's own code still makes the bytes of every record and of every object. The fix runs that code on several threads, puts the
  pieces together in order, and since 2.2 uses a record's earlier bytes again when the record has not changed by a single byte.
* The first three big saves on each game and fix version are compared in full with the game's own output. In those saves the step
  added in 2.3 (`SaveGatherParallel`) moves nothing: every object it would take is done both ways and compared. After that, samples of every save are: one object in 32, and a share of the records.
* If anything ever differed, the game would get its own bytes and that save fix would switch itself off. With the step of 2.3,
  that kind of object is left to the game at once, and from the next start of the game the step stays off on that PC; the log says so.
* In the tests for 2.3, 541 saves were compared in full with the game's own output, all identical, and 898,875 objects were done both
  ways, none different. Twenty errors put in on purpose were each caught by the offline test.
* A second AI reader went through the new save code of 2.3 once before release. It found no fault in the normal path and six weak spots in the
  safety checks; those were fixed and tested again. No human has read it. [What it found and what is still open](docs/findings.md#11-collecting-on-several-threads-save_gathercpp-since-23).
* **New in 2.4 is when an automatic save is made, not what is in it.** With `AutosaveMode=1` the save waits until you stand still,
  5 minutes at most, and is then made by the game's own function at a moment the game itself allows. While it waits it does not
  exist: if you die or the game crashes in that time, you go back to the save before it. `AutosaveMode=0` is the game's own timing.
* An area that is leaving when a save begins is taken out completely first (`SpreadAreaUnload`), so that a save never holds half an area.
* In the tests for 2.4, 140 saves were compared in full with the game's own output, all identical. Second AI readers went through
  the autosave timing three times and the other changes around saving twice; what they found was fixed and tested again. No human has read it.
* The limit, said plainly: after the first three saves, a single wrong record or object could go unnoticed for some saves before the samples
  meet it. It never happened in testing. A copy of your saves is a good idea with any mod. To switch only the step of 2.3 off, set `SaveGatherParallel=0`.

## Works with

* **SCSKiller** (`d3d12.dll`): yes, as far as is known. You don't need it for this fix, and you don't have to remove it. The author plays with both; what
  is and is not measured about the pair is below.
* **Other mods that use `version.dll`:** not at the same time.

<details>
<summary><b>More about SCSKiller</b></summary>

They use different files and mostly solve different problems:

| | SCSKiller | This fix |
|---|---|---|
| Shaders needed for the first time | compiles them before you play | does not help |
| Shaders the game threw away and makes again | not tested | keeps them |
| Area loading, fish, forests, autosaves, FPS | the stutters were there with it on | this is what it is for |

* **New here?** Start with this fix alone. The results at the top were measured without SCSKiller.
* **Already using SCSKiller?** Keep it. The two ran side by side in the author's own play sessions with version 2.0. The automated tests say nothing about
  the pair: see the correction below.
* **Still a stall when something new appears?** SCSKiller may be worth a try: compiling shaders early is its job, and this fix does not do that. It is no
  guarantee: part of such a stall is Windows writing its own shader cache (see `ShaderCachePlain`), which compiling early may not avoid. Not measured here.
* **8-12 GB of video memory?** This fix keeps about 0.5 GB more of it. Most of that is let go by itself when less than 1 GB is free; the part that
  `KeepFrameMemory` keeps (about 0.2 GB) is not, so set that one to 0 on a card at its limit. You can also set
  `KeepMemoryPools=0`, but `GpuBatching` then rests too, which costs some FPS. SCSKiller's traversal option should add little: in this game its blocks
  were only used for transfers, which normally sit in RAM (at most about 0.8 GB). Only a 32 GB card was tested.

**SCSKiller's traversal option (`traversal_suballocate=1`) does not compete with this fix.** It makes it cheaper for a game to get memory for graphics. This
game already manages most of that itself, so the option has little to do here: in a 24-minute session without this fix it served 345 requests, none of them
for textures or buffers in video memory. The big travel stutters are jobs for the processor (pathfinding tiles, fish, collision), which it does not touch. In the
author's two play sessions with version 2.0 the option was on and did no harm that we saw; switching off only that option was not tested.

**A correction, made with version 2.4.** Earlier versions of this page said that most of the automated tests ran with SCSKiller present, and gave a stress
test "with the option on in every run". SCSKiller's file was in the test folder and was loaded into the game, but it never wrote its log there, as it does
in a normal install, so it was most likely idle in every automated test. What is known about the two together comes from the author's own play: two sessions
with version 2.0 in which both tools wrote their logs. No measurement of this fix beside a working SCSKiller exists, for any version. If you use both, a
report with both logs is welcome.

</details>

## Found a hitch?

`LaughlessPerfFix.log` lists every frame of 40 ms or more with its time. For a useful report set `ProfileHitches=1` in the ini
**before** starting the game: the log then also says which part of the game a long frame was in. Copy the log before you start the
game again, because each start overwrites it. Then [open an issue](../../issues/new/choose).

## Made with AI, and built so that you can check it

This project is one player's, [VersaceWaterfall](https://github.com/VersaceWaterfall), made with Claude Code. To be plain about it:
AI agents did the reverse engineering, wrote the code, ran the measurements and wrote this page. The maintainer set the goal and the
rules, decides what is released, and plays the game with it.

If that makes you doubt the numbers, good. None of this needs to be taken on trust:

* **Every number here is an on/off comparison that can be repeated.** The switches are in the ini, and the test route, the test driver
  and the chart tool are in this repository.
* **Every fix names the game function it changes**, with its address, what the game does there and why the result is the same:
  [findings.md](docs/findings.md). Someone with a disassembler can check each claim.
* **Every fix compares the game's code with what it expects before it touches it.** A game update or another mod in the way: that fix
  stays off.
* **Saves are compared, not assumed.** See above.
* **What did not work is written down too:** [what was tried and left out](docs/findings.md#tried-and-left-out), the
  [problems that are still open](ROADMAP.md), the one thing the fix makes worse (closing the map), the flaw for which the
  newest save step was kept out of 2.2 until it was fixed, and the two sentences about the ride of 2.2 and 2.3 that were wrong
  ([above](#results)).
* **All of the source is here.** It builds with one command, and the released DLL is the same, byte for byte, as the one that command makes.

What it cannot tell you is how the fix runs on your PC. It was measured on one.

## Build it yourself

You need [Zig](https://ziglang.org/) 0.17 and a POSIX shell (Git Bash is fine). No Visual Studio, no libraries.

    ZIG=/path/to/zig sh build.sh

That makes `dist/version.dll` and the offline tests. More in [CONTRIBUTING.md](CONTRIBUTING.md).

## Credits and licence

* The approach (a `version.dll` that finds, checks and patches engine code in memory, live ini switches, the name cache for saves) comes from
  [Oblivion Remastered Performance Fix](https://github.com/LTSharpe/OblivionRemasteredPerformanceFix) by **LTSharpe**, MIT licence, see
  [LICENSE-OblivionPerfFix.txt](LICENSE-OblivionPerfFix.txt). The code here is new, written for this game's engine version (Unreal Engine 5.8).
* [MIT licence](LICENSE). This is a fan project with no connection to the game's developers. It contains no game files.
