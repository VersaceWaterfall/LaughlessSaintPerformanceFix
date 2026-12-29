# Laughless Saint Performance Fix

**Far less travel stutter and about 20 % more FPS in *The Lantern of the Laughless Saint*, with the same graphics and gameplay.**
One DLL and one settings file. It changes the running game in memory only: no game file is touched, and your saves stay byte for
byte what the game itself would have written.

**[Download the latest release](../../releases/latest)** · [How each fix works](docs/findings.md) · [What still needs doing](ROADMAP.md) ·
[How to help](CONTRIBUTING.md)

> **Early days.** Everything here was measured on **one PC** (RTX 5090, Ryzen 7 7800X3D). It has had long automated test runs but
> very little real play. If you have a different graphics card, less memory or a slower processor, your report is exactly what
> this project needs: [send one](../../issues/new/choose).

## Results

2880x1620, everything on Epic, hardware ray tracing on. "Off" is the same DLL with every fix switched off.

| | Off | On |
|---|---|---|
| **Stress test: flight across the whole map** (about six times mount speed, two runs each) | | |
| Longest frame | 157-158 ms | **27 ms** |
| Frames over 33 ms / over 100 ms | 19-22 / 3 | **0 / 0** |
| Frames over 16.7 ms | 140-150 | **14-15** |
| 1 % low | 29 fps | **66 fps** |
| Time lost to stutter in 87 s | 1.6 s | **0.17-0.19 s** |
| **A real route at mount speed** (71 s, one run each) | | |
| Longest frame | 30 ms | **17 ms** |
| Frames over 16.7 ms | 13 | **1** |
| Average | 88 fps | **104 fps** |
| **Standing in a village** | 83-84 fps | **101-102 fps** |
| **The frame of an autosave**, in a town | 176-186 ms | **56-58 ms** (on the road 35-40 ms) |

Another program was using about a quarter of the graphics card during the first three tests, on both sides alike. The graphics
settings alone, measured without it: **village 137-141 -> 171-174 fps, the route 150-151 -> 181-183 fps**.

**New in 2.1: characters near towns.** With everything else on, `SpreadNPCs` off against on, alternating inside each session:

| | Off | On |
|---|---|---|
| Flying past a town, longest frame (4 laps each) | 21.6-27.8 ms | **16.2-20.0 ms** |
| Frames over 16.7 ms per lap | 6-9 | **0-2** |
| Past a village at mount speed, longest frame (4 laps each) | 20.7-21.8 ms | **15.9-18.5 ms** |

Average FPS stays the same: it is the same work, spread over more frames. On the whole-map flight it took the longest frame from 28 to 23 ms
and a third off the remaining stutter time (these runs had the graphics card to themselves, 181 fps on both sides).

### In real play

| | Before the fix (22 min) | With 2.0 (2 min) |
|---|---|---|
| Average | 137 fps | 163 fps |
| 1 % low | 66 fps | 99 fps |
| Frames of 33 ms or more | 29 (about 1.3 a minute) | 0 |
| Longest frame | loading and 115-172 ms hitches | 26 ms |

Two minutes is a good sign, not proof: it was not the same place, and about 3 in 10 stretches of that length in the old session
had no such frame either. The autosave right after it took 230 ms, because the first three saves are double-checked (see below).

## Install

1. Download the zip from [Releases](../../releases/latest).
2. In Steam, right-click the game > Manage > Browse local files, and open `The_Holy_Fool\Binaries\Win64`.
3. Put `version.dll` and `LaughlessPerfFix.ini` there, next to `The_Holy_Fool-Win64-Shipping.exe`.

To check that it works, look for `LaughlessPerfFix.log` in the same folder after starting the game. It lists every part that was installed.

**Uninstall:** delete `version.dll` and the `LaughlessPerfFix` files. Nothing else was changed.

**After a game update:** each fix checks the game's code before touching it. If the code has changed, that fix stays off, says so
in the log, and the game runs as it would without it. Made for the game build with exe stamp `1FCE7DD2`.

## What to expect

* **The first three big saves still stutter.** They are also made the game's own way and compared in full, for your safety.
* **Later autosaves** are still a small hitch of about 35-58 ms.
* **Characters near a town** are created one after the other. The last of a group is there a fraction of a second later than before
  (8 of them after 0.2-0.3 s instead of 0.1 s at high FPS, longer at low FPS). They are made 55 m or more away, the nearest first.
* **Something new on screen** can still cause a single stall, up to 160 ms in tests, when the game needs a shader for the first time.
* **Memory:** about 0.4 GB more RAM and 450 MB more video memory. The video memory part switches itself off when less than 1 GB is free.
* **Loading screens** are not faster.

## What it fixes

The game does several big jobs inside a single frame. The fix makes those jobs cheaper or spreads them over many frames.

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
| **A crash of the game** | | |
| `StreamingCrashGuard` | can read a texture that was just unloaded after a jump across the map, and crash (`3116A56`); 4 of 4 test runs without any fix did | checks first whether the texture still exists; 0 of 3 runs crashed |

"Same picture" was checked with frozen scenes: the difference between on and off is as small as between two pictures of the
unchanged game. Everything is on by default, has its own switch in `LaughlessPerfFix.ini` (0 = the game's own way) and can be switched
while the game runs, except `KeepPipelines`, which is read at the start.

**Off by default, because they change something:** `SmallLookChanges` (a few more frames for a slightly softer picture) and
`HoldAutosaves` (automatic saves wait while you move fast, 60 seconds at most).

## Is it safe for my saves?

* The game's own code still writes every record; the fix only runs it on several threads and puts the pieces together in order.
* The first three big saves on each game version are compared in full with the game's own output. After that, samples of every save are.
* If anything ever differed, the game would get its own bytes and the save fixes would switch themselves off. In testing, nothing
  differed except where an error was put in on purpose, and the game still got the right bytes each time.
* The sample check alone could miss a single wrong byte. A copy of your saves is a good idea with any mod.

## Works with

* **SCSKiller** (`d3d12.dll`): yes, see below.
* **Other mods that use `version.dll`:** not at the same time.
* **Not tested:** AMD and Intel graphics cards, cards with little memory, Linux/Proton, co-op, HDR, frame generation.

### Together with SCSKiller?

You don't need SCSKiller for this fix, and you don't have to remove it either. They use different files and mostly solve different problems:

| | SCSKiller | This fix |
|---|---|---|
| Shaders needed for the first time | compiles them before you play | does not help |
| Shaders the game threw away and makes again | not tested | keeps them |
| Area loading, fish, forests, autosaves, FPS | the stutters were there with it on, see below | this is what it is for |

* **New here?** Start with this fix alone.
* **Already using SCSKiller?** Keep it. The main measurements above were made with it present, on both sides.
* **Still a stall when something new appears?** SCSKiller may be worth a try. It is no guarantee: single stalls of up to 160 ms were seen in tests with it
  present, probably because part of the wait is for Windows' own shader cache.
* **8-12 GB of video memory?** This fix keeps about 450 MB more of it and lets go by itself when less than 1 GB is free. You can also set
  `KeepMemoryPools=0`, but `GpuBatching` then rests too, which costs some FPS. SCSKiller's traversal option should add little: in this game its blocks
  were only used for transfers, which normally sit in RAM (at most about 0.8 GB). Only a 32 GB card was tested.

**SCSKiller's traversal option (`traversal_suballocate=1`) does not compete with this fix.** It makes it cheaper for a game to get memory for graphics. This
game already manages most of that itself, so the option has little to do here: in a 24-minute session without this fix it served 345 requests, none of them
for textures or buffers in video memory. The big travel stutters are jobs for the processor (pathfinding tiles, fish, collision), which it does not touch. With the
option on in every run, the longest frame of the stress test was 157 ms without this fix and 27 ms with it. Leaving it on did no harm that we saw; switching off
only that option was not tested.

How much each of them brings on its own has not been compared; one stability session of 9 minutes ran fine without SCSKiller. If you
measure it, please [share the numbers](../../issues/new/choose).

## Found a hitch?

`LaughlessPerfFix.log` lists every frame of 40 ms or more with its time. For a useful report set `ProfileHitches=1` in the ini
**before** starting the game: the log then also says which part of the game a long frame was in. Copy the log before you start the
game again, because each start overwrites it. Then [open an issue](../../issues/new/choose).

## Build it yourself

You need [Zig](https://ziglang.org/) 0.17 and a POSIX shell (Git Bash is fine). No Visual Studio, no libraries.

    ZIG=/path/to/zig sh build.sh

That makes `dist/version.dll` and `tests/selftest.exe`. More in [CONTRIBUTING.md](CONTRIBUTING.md).

## Credits and licence

* The approach (a `version.dll` that finds, checks and patches engine code in memory, live ini switches, the name cache for saves) comes from
  [Oblivion Remastered Performance Fix](https://github.com/LTSharpe/OblivionRemasteredPerformanceFix) by **LTSharpe**, MIT licence, see
  [LICENSE-OblivionPerfFix.txt](LICENSE-OblivionPerfFix.txt). The code here is new, written for this game's engine version (Unreal Engine 5.8).
* Made by [VersaceWaterfall](https://github.com/VersaceWaterfall) with Claude Code: AI agents did the analysis, the code and the
  measurements described here. Please check their work as critically as anyone's.
* [MIT licence](LICENSE). This is a fan project with no connection to the game's developers. It contains no game files.
