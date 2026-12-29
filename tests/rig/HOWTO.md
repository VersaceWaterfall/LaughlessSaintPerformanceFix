# The rig: fly a fixed route in the real game, record every frame, profile hitches

The rig is the fix plus a small test driver in one `version.dll`. It loads a save, flies a route, switches settings and writes one line per frame.
`build.sh` in the main folder never includes it. **Do not install it in the game you play.**

## Prepare (once)

1. **A test copy of the game you own**, in a folder outside of Steam's, for example `D:\LaughlessTest`. The installed game is never used for tests; `run.ps1` refuses paths inside `steamapps`.
2. **A folder with test saves**, for example `D:\LaughlessTestSaves`: copy `SaveGames` and `Config` from `%LOCALAPPDATA%\The_Holy_Fool\Saved` into it. Every run starts from a fresh copy of it, in its own folder
   `%LOCALAPPDATA%\The_Holy_Fool\Saved__LPFTest`. Your real saves are not touched.
3. The scripts load a save called `AutoSave2`. If you have none, change the name in the scripts to one of yours. Use a save in the open world.
4. Build it: `ZIG=/path/to/zig sh tests/rig/build.sh`

## Run

    pwsh -File tests\rig\run.ps1 -Tag my_first -Script tour -GameDir D:\LaughlessTest -Saves D:\LaughlessTestSaves

`-Script` is a name from `scripts` or a path. `-Dll` and `-Ini` test another build or other settings. Instead of `-GameDir` and `-Saves` you can set `LPF_TESTGAME` and `LPF_TESTSAVES`.
Results are in `runs\my_first`: `frames.csv` (a row per frame), `profile.bin` (profiled runs), `LaughlessPerfFix.log`, crash reports.
Exit code 75 or 76 = not started, because another run or a game is still there.

| script | what | about |
|---|---|---|
| `ride` | **normal play: across the whole map at mount speed with the game's autosaves. The numbers and the chart at the top of the README** | 8 min |
| `route`, `route_prof` | a real route at mount speed, 850 uu/s | 96 s |
| `fast`, `fast_prof` | the same at 2500 uu/s | 50 s |
| `tour`, `tour_prof` | across the map at 5000 uu/s: this is where the big hitches show | 112 s |
| `still` | a village, night and day: average FPS | 66 s |
| `places` | known busy places, 12 s each | 94 s |
| `ab` | pattern for A-B-B-A in one session | 180 s |
| `npc_town`, `npc_mid` | `SpreadNPCs` off/on/on/off past a town at 5000 uu/s, and off/on/off/on past a village at mount speed (both profiled) | 140 s, 180 s |

Commands, one per line, `#` starts a comment: `menu` wait for the main menu; `load SAVE`; `nosave` no autosaves; `calm` the weather stays; `time 1200` time of day 0-2400; `wait SEC`; `go X,Y,Z|route` jump and wait for loading;
`fly SPEED route|X,Y,Z X,Y,Z ...`; `still SEC`; `cvar NAME=VALUE`; `fix Section.Name=VALUE` a setting of the fix, live; `begin NAME` / `end` a measured section; `profile on [PERIOD_US] [WORKERS_EVERY_N]` / `profile off`;
`autosave` the game's own autosave, now; `shot NAME [N]` a picture of the window (`tools/charts.py png` reads it); `dilate 0.0001` stop the world for pictures;
`dump cvars|objects|sdk NAME`; `call CLASS FUNCTION [number]`; `res 2880x1620w`; `window` log the size; `quit` always last.

## Read the results

    python tests/rig/analyse.py RUN                         statistics per section and a list of hitches with their place
    python tests/rig/analyse.py RUN --cmp RUN2 RUN3         side by side
    python tests/rig/analyse.py RUN --sections A1 B1 B2 A2  sections of one run
    python tests/rig/analyse.py RUN --hitch worst           call tree of one frame (profiled runs)
    python tests/rig/analyse.py RUN --hot                   functions, ordinary against long frames

    python tools/charts.py frametimes out.png ride "Title" "Subtitle" OFF_RUN ON_RUN   the README's chart from two runs (needs numpy and Pillow)

Functions show as addresses. If you have names, put them into `symbols.tsv` in the main folder (`address in hex<TAB>name`) or use `--symbols FILE`; that file stays out of the repository.
*Stutter ms* = the sum of everything above 1.5 times the median. *1 % low* = average of the longest 1 % of the frames, as FPS.

## How far to trust a difference

* The same build twice: 1-2 % in FPS and 5-10 % in stutter time are noise. Run each side at least twice, or A-B-B-A in one session.
* Check what else uses the graphics card first (`nvidia-smi pmon -c 1`).
* The rig moves the pawn itself, without a mount, fights or input. That part of the cost is missing.
* NPCs, the companion and fish differ a little from run to run.
* Times per thread are the engine's own counters and come 1-3 frames late; the hitch list allows for that.
