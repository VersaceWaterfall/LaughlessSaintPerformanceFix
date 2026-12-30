# Laughless Saint Performance Fix

**Same graphics. Same gameplay. Far fewer stutters and more FPS in *The Lantern of the Laughless Saint*.**

![Laughless Saint Performance Fix: +18 % FPS, +79 % 1 % low FPS, 84 % fewer stutters on a 7-minute ride, same graphics and gameplay](docs/img/hero.jpg)

**[Download version 2.3.0](../../releases/latest)** · [How each fix works](docs/findings.md) · [What is still open](ROADMAP.md) · [How to help](CONTRIBUTING.md)

One DLL and one settings file, placed next to the game's exe. It changes the running game in memory only: no game file is touched, and
your saves stay byte for byte what the game itself would have written.

| | |
|---|---|
| **Latest version** | 2.3.0, 30 December 2026. This is the version the author plays with. |
| **Made for** | the Steam build of 19 December 2026 (build 27517935, exe stamp `1FCE7DD2`, Unreal Engine 5.8) |
| **Measured on** | one PC: RTX 5090, Ryzen 7 7800X3D, 2880x1620, everything on Epic, hardware ray tracing on |

## Results

**A 7-minute ride across the whole map at mount speed, with the autosaves the game makes on the way.** Same PC, same save, same path,
same settings. The only difference is the fix: "the game as it is" is the same DLL with every fix switched off. Two rides each, in the
order off, on, on, off. No other mod was loaded. The rides were made with version 2.2. Version 2.3 makes autosaves shorter again
([below](#autosaves-version-by-version)); nothing else in a ride changed with it.

| | The game as it is | With the fix | |
|---|---|---|---|
| **Average FPS** | 162 | **192** | +18&nbsp;% |
| **1 % low FPS** | 60 | **108** | +79&nbsp;% |
| **Stutters** (frames of 33.3 ms or more) | 25 and 20 | **3 and 4** | -84&nbsp;% |
| Frames of more than 100 ms | 9 and 7 | **0 and 0** | |
| Longest frame | 204 and 188 ms | **71 and 65 ms** | |
| Frames over 16.7 ms (below 60 fps) | 179 and 199 | **7 and 8** | -96&nbsp;% |

![Frame times of the ride, the game as it is above and with the fix below. The game as it is has many spikes of 50 to 190 ms, with the fix the highest is 65 ms.](docs/img/ride.png)

What the chart shows, said plainly:

* **The tall spikes with a mark under them are autosaves.** The game made five or six of them in the seven minutes, and each one froze
  the picture for 150-200 ms. With the fix (2.2 in this chart) they take 26-41 ms on the road, 54-61 ms in the town at the end, and
  65-71 ms for the first one after the game starts. That is still a hitch you can see if you look for it. It is no longer a freeze.
* **The other spikes are the world loading in as you ride:** paths for characters, the fish of a lake, the collision of a forest,
  characters near a town. In the game as it is, 15 to 19 of them per ride were stutters, the longest 150 ms. With the fix none was:
  every stutter that is left in these rides is an autosave.
* **The whole line sits lower: more FPS all the time.** Standing still, before and after the ride: 139 -> 161 fps in a village and
  143 -> 170 fps in a town. This part comes from two changes in how the graphics card is used, and the picture stays the same (see below).
* **The two rides of each side agree** to within 1 % in FPS, so this is not luck of the run.

How it was measured, so that you know what is in it and what is not:

* A script moves the character along the path at the mount's speed, so that both sides ride exactly the same way. There is no
  mount animation, no fight, no menu and no player input in it.
* The double-check of the first three saves (see [below](#what-it-does-not-fix)) was switched off for these rides. With it, the first
  three autosaves after installing stutter like the game's own.
* The chart shows the second ride of each side. All four recordings gave the table above.

**Your gain depends on your PC.** These numbers are from one very fast PC. Most of the stutters that are fixed are work for the
processor, so a slower processor should have longer ones to begin with. Nobody has measured that yet. If you do,
[please send the numbers](../../issues/new/choose), good or bad.

### Autosaves, version by version

Autosaves are the biggest hitch that is left, so this is where 2.2 and 2.3 went. In the game as it is an autosave freezes the
picture for 150-200 ms (the ride above; 144-155 ms standing, when a fight ends). The frame in which the game autosaves, standing
still, 24 saves a side:

| | 2.2 | **2.3** |
|---|---|---|
| On a road | 28.3 ms | **24.1 ms** |
| In a town | 49.5 ms | **38.5 ms** |
| The autosave the game makes when a fight ends | 28-33 ms | about 3 ms less |

Every single save with 2.3 was shorter than every save with 2.2. Still long: the first autosave after each start of the game,
53-71 ms.

### Real play: on foot, doors, fights, menus

New in 2.3, and measured for the first time: a script plays the character through the game's own controls. One session per topic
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
  settings behind `GpuBatching` does it; it is worth about 1 % of the FPS. It has been so since 2.0 and was only found now. Taking it out is
  the next change.
* In 23 minutes of mixed play with 2.3 nothing built up: the ordinary frame stayed at 5.3-5.5 ms from start to end.

A script is not a player: it walks up to a creature and strikes, and the character cannot die. One session a side, so single numbers
can be off by a few ms. [All of it](docs/findings.md#12-real-play-measured-for-23).

### The worst case: flying across the map

A stress test, not normal play: a flight across the whole map at about six times mount speed, so that the game has to load the world
as fast as it can. This is where the travel stutters show most clearly. No autosaves in this one. Two flights each, off, on, on, off.

| | The game as it is | With the fix |
|---|---|---|
| Average FPS | 152 | **182** |
| 1 % low FPS | 38 | **88** |
| Stutters (frames of 33.3 ms or more) | 17 and 16 | **0 and 0** |
| Longest frame | 152 and 150 ms | **25 and 24 ms** |

![Frame times of the stress test, the game as it is above and with the fix below. The game as it is has spikes of up to 149 ms, with the fix no frame is longer than 24 ms.](docs/img/stress.png)

### The same picture

Nothing is switched to a lower quality. The same frozen scene with every fix off and on:

![Two scenes, each shown with every fix off and with every fix on. The pictures look the same.](docs/img/same-picture.jpg)

Measured, not judged by eye: with every fix off and on, the two pictures differ by 0.51-0.55 of 255 brightness steps on average. Two
pictures taken with every fix off both times differ by 0.59-0.70. So the difference is the game's own flicker from frame to frame. The one
setting that does change the picture, `SmallLookChanges`, is off unless you switch it on.

### Don't take our word for it

* **In two minutes, no tools:** every part of the fix has its own switch in `LaughlessPerfFix.ini`, and all but one work while the game
  runs. Ride somewhere, set the switches to 0, save the file, ride back. `LaughlessPerfFix.log` lists every frame of 40 ms or more with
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
| `SpreadFish` | puts up to 500 fish into a lake in one frame: 66-77 ms | the same number of fish over 2-3 seconds, 2 ms a frame at most |
| `CollisionInSteps` | makes the collision of a big wood or rock field in one go: three frames of 50-70 ms | takes about a third of a second for it; the area appears once it is complete, as before |
| `KeepPipelines` | throws graphics pipelines away after a minute or two and remakes them mid-frame, now and then 65-170 ms | keeps them |
| `KeepMemoryPools` | gives empty video memory back and fetches it again seconds later, 14-20 ms each time | keeps it while enough is free |
| `SpreadNPCs` | near a town, creates up to two characters per frame, each with its body in the same frame: 10-20 ms | one character at a time, its body one frame after it; the same characters |
| **More FPS, same picture** | | |
| `SunShadowCache` | redraws the sun's whole shadow map every frame, because the sun moves a tiny bit every frame | moves the sun in steps of 0.05 degrees and keeps the shadow map in between |
| `GpuBatching` | hands the graphics card many small lists of work | fewer, larger ones; some ray tracing work runs beside other work |
| **Saving** | | |
| `SaveParallel` | writes 15,000+ records one after the other | writes them on several threads |
| `SaveNameCache` | converts about 800,000 names to text per save | converts each different name once per thread |
| `SaveReserve` | grows the output step by step, copying it each time | starts at the size of the last save |
| `SaveReuse` (since 2.2) | writes every record again at every save, though nearly all are unchanged | a record that is byte for byte what it was at the last save gets the bytes it got then |
| `SaveGatherParallel` (new in 2.3) | before writing, turns every character, container and other object near you into save data, one after the other on its main thread | does that on the save threads for the kinds of objects whose code was read and found safe for it; the rest stays with the game |
| **A crash of the game** | | |
| `StreamingCrashGuard` | can read a texture that was just unloaded after a jump across the map, and crash (`3116A56`); 4 of 4 test runs without any fix did | checks first whether the texture still exists; 0 of 3 runs crashed |

Everything is on by default, has its own switch in `LaughlessPerfFix.ini` (0 = the game's own way) and can be switched while the game
runs, except `KeepPipelines`, which is read at the start. The cause of each stutter, the game function behind it and the measurements
for each fix are in [findings.md](docs/findings.md).

**Off by default, because they change something:** `SmallLookChanges` (a few more frames for a slightly softer picture) and
`HoldAutosaves` (automatic saves wait while you move fast, 60 seconds at most).

## What it does not fix

* **Autosaves are still a hitch:** about 24 ms on a road and 38 ms in a town, against 150-200 ms. More than half of what is left is the game going through every
  actor near you, which has to stay on the game's main thread.
* **The first three or four big saves after you install it stutter as before, or more.** They are also made the game's own way and compared in
  full, for your safety. The same happens once after each update of the game or of the fix.
* **The first autosave after each start of the game is the longest,** 53-71 ms: it has nothing to use again yet. The second is about 8 ms
  longer than the rest, because every object is done both ways once and compared.
* **Menus:** opening the map, the save menu or the inventory costs what it cost before, and closing the map costs about 10 ms more
  ([above](#real-play-on-foot-doors-fights-menus)).
* **Something new on screen** can still cause a single stall, up to 160 ms in tests, when the game needs a shader for the first time.
* **Characters near a town** are created one after the other. The last of a group is there a fraction of a second later than before
  (8 of them after 0.2-0.3 s instead of 0.1 s at high FPS, longer at low FPS). They are made 55 m or more away, the nearest first.
* **Loading screens** are not faster.
* **Memory:** about 0.4 GB more RAM and 0.5 GB more video memory at the end of the ride above. The video memory part switches itself off when less than 1 GB is free.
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
* The first three big saves on each game and fix version are compared in full with the game's own output. In those saves the new step
  of 2.3 moves nothing: every object it would take is done both ways and compared. After that, samples of every save are: one object in 32, and a share of the records.
* If anything ever differed, the game would get its own bytes and that save fix would switch itself off. With the new step of 2.3,
  that kind of object is left to the game at once, and from the next start of the game the step stays off on that PC; the log says so.
* In the tests for 2.3, 541 saves were compared in full with the game's own output, all identical, and 898,875 objects were done both
  ways, none different. Twenty errors put in on purpose were each caught by the offline test.
* A second AI reader went through the new save code of 2.3 once before release. It found no fault in the normal path and six weak spots in the
  safety checks; those were fixed and tested again. No human has read it. [What it found and what is still open](docs/findings.md#11-collecting-on-several-threads-save_gathercpp-since-23).
* The limit, said plainly: after the first three saves, a single wrong record or object could go unnoticed for some saves before the samples
  meet it. It never happened in testing. A copy of your saves is a good idea with any mod. To switch only the new step off, set `SaveGatherParallel=0`.

## Works with

* **SCSKiller** (`d3d12.dll`): yes. You don't need it for this fix, and you don't have to remove it. The author plays with both.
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
* **Already using SCSKiller?** Keep it. Most of the earlier measurements were made with it present, on both sides.
* **Still a stall when something new appears?** SCSKiller may be worth a try. It is no guarantee: single stalls of up to 160 ms were seen in tests with it
  present, probably because part of the wait is for Windows' own shader cache.
* **8-12 GB of video memory?** This fix keeps about 0.5 GB more of it and lets go by itself when less than 1 GB is free. You can also set
  `KeepMemoryPools=0`, but `GpuBatching` then rests too, which costs some FPS. SCSKiller's traversal option should add little: in this game its blocks
  were only used for transfers, which normally sit in RAM (at most about 0.8 GB). Only a 32 GB card was tested.

**SCSKiller's traversal option (`traversal_suballocate=1`) does not compete with this fix.** It makes it cheaper for a game to get memory for graphics. This
game already manages most of that itself, so the option has little to do here: in a 24-minute session without this fix it served 345 requests, none of them
for textures or buffers in video memory. The big travel stutters are jobs for the processor (pathfinding tiles, fish, collision), which it does not touch. With the
option on in every run, the longest frame of an earlier stress test was 157 ms without this fix and 27 ms with it. Leaving it on did no harm that we saw; switching off
only that option was not tested.

</details>

## Found a hitch?

`LaughlessPerfFix.log` lists every frame of 40 ms or more with its time. For a useful report set `ProfileHitches=1` in the ini
**before** starting the game: the log then also says which part of the game a long frame was in. Copy the log before you start the
game again, because each start overwrites it. Then [open an issue](../../issues/new/choose).

## Made with AI, and built so that you can check it

This project is one player's, [VersaceWaterfall](https://github.com/VersaceWaterfall), made with Claude Code. To be plain about it:
AI agents did the reverse engineering, wrote the code, ran the measurements and wrote this page. The maintainer set the goal and the
rules, decides what is released, and plays every release.

If that makes you doubt the numbers, good. None of this needs to be taken on trust:

* **Every number here is an on/off comparison that can be repeated.** The switches are in the ini, and the test route, the test driver
  and the chart tool are in this repository.
* **Every fix names the game function it changes**, with its address, what the game does there and why the result is the same:
  [findings.md](docs/findings.md). Someone with a disassembler can check each claim.
* **Every fix compares the game's code with what it expects before it touches it.** A game update or another mod in the way: that fix
  stays off.
* **Saves are compared, not assumed.** See above.
* **What did not work is written down too:** [what was tried and left out](docs/findings.md#tried-and-left-out), the
  [problems that are still open](ROADMAP.md), the one thing the fix makes worse (closing the map), and the flaw for which the
  newest save step was kept out of 2.2 until it was fixed.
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
