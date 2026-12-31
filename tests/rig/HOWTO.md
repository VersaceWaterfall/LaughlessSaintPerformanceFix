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
| `play_scout` | real play, checking only: every action of the `play_*` scripts once, with pictures and lists of what is around. Run it first on a new save | 5 min |
| `play_menus`, `play_foot`, `play_fight`, `play_talk`, `play_doors`, `play_travel`, `play_weather` | real play, measured per action (see *Playing*) | 3-6 min each |
| `play_long` | seven rounds of mixed play with the game's own autosaves: do hitches or memory grow? | 32 min |

Commands, one per line, `#` starts a comment: `menu` wait for the main menu; `load SAVE`; `nosave` no autosaves; `calm` the weather stays; `time 1200` time of day 0-2400; `wait SEC`; `go X,Y,Z|route` jump and wait for loading;
`fly SPEED route|X,Y,Z X,Y,Z ...`; `still SEC`; `cvar NAME=VALUE`; `fix Section.Name=VALUE` a setting of the fix, live; `begin NAME` / `end` a measured section; `profile on [PERIOD_US] [WORKERS_EVERY_N]` / `profile off`;
`autosave` the game's own autosave, now; `askautosave REASON` only the request, the game's shortest gap of 30 s stays (after `autosave` it is 0 for the rest of the session); `autosavetimer SEC` the game's autosave timer from the next save on; `savewithmenu` a save in the frame in which the next menu opens; `unfocus 1|2|0` the fix is told that the window is not in front, is in front, or the truth; `scriptautosave` the request as the game's scripts make it; `viewtarget sel|pc|pawn` moves the camera to the selected actor, the controller or back; `mayautosave` would the game save now, and why not; `shot NAME [N]` a picture of the window (`tools/charts.py png` reads it); `dilate 0.0001` stop the world for pictures; `savehalf N` an autosave the next N times an area is half gone (`SpreadAreaUnload`); `slow MS` every pipeline made for the first time takes at least that long, 0 = off (stands in for a write-back of Windows' shader cache; `skipped.csv` then shows what `SkipDrawWhileCompiling` left out); `lights face` look at the sun or the moon; `lights 0.99` build them anew with 99 % of their bloom values, `lights 1` as they are; `fishgone N` ends the next N fishing areas while fish still wait for them (`SpreadFish`)
`dump cvars|objects|sdk NAME`; `call CLASS FUNCTION [number]`; `res 2880x1620w`; `window` log the size; `quit` always last.

## Playing

`play.cpp` lets the rig play with the real character: it presses keys in the game's window, feeds the game's own input actions and calls the functions the game's own screens call.
The `play_*` scripts use it. They are written for one save: the names of the weapon, the spell and the places in them (`tests/rig/scripts`, top of each file) must exist in yours. `play_scout` shows what works.

| command | what |
|---|---|
| `key NAME [SEC]` | a key press in the game's window: a letter, `Escape`, `Tab`, `Space`, `Enter`, `F5`, `F9`, arrows |
| `click X Y` | a left click, 0..1 of the window |
| `hold ACTION [X Y Z]`, `release ACTION\|all`, `tap ACTION [SEC]` | an input action of the game, such as `IA_Move 0 1 0` (forward), `IA_Jump`, `IA_Attack`. `keys` lists them |
| `walk SEC X,Y,Z ...`, `sprint SEC X,Y,Z ...` | on foot towards the points, jumps when stuck |
| `look YAW PITCH`, `spin DEG_PER_SEC SEC` | the camera |
| `tele X,Y,Z`, `tele sel [DISTANCE]`, `settle SEC` | puts the character there (or next to the selected actor) and waits for the world; `settle` only waits |
| `nearest CLASS [N] [PART_OF_NAME]`, `living CLASS [N]`, `list CLASS [RADIUS]`, `select TARGET` | choose an actor; `living`: only those the game calls alive |
| `hostile [N]`, `friendly [N]` | choose the N-th nearest living creature within 90 m (`hostile`, waits up to 8 s for one to appear) or person (`friendly`). The game calls no creature hostile before it is struck, so they are told apart by kind |
| `approach [DISTANCE [f\|i]]`, `aim [SEC]`, `face` | stand next to the chosen actor and look at its middle. `f`: in front of it. `i`: try up to four sides until the game offers something to interact with |
| `fight SEC` | face the chosen actor and strike until it is down |
| `untilpeace SEC` | wait until the game says the fight is over |
| `travel N` | fast travel to the N-th nearest place that allows it |
| `do TARGET FUNCTION [Param=Value ...]` | call a function of the game. TARGET: `pc`, `pawn`, `sel`, `ret`, `world`, a class name (its object), `obj:NAME`, `mine:CLASS` (an object of the character), each with `.Property` |
| `show TARGET [part]`, `ui [q]`, `where`, `keys` | properties of an object, the open screens (`q`: only remember them), the place, the key bindings: all into the log |
| `back [N]`, `escif` | close whatever screens are open with Escape, at most N times (3); `escif` presses Escape once if the last `ui` or `back` saw a screen. If the game's "you died" screen is open, `back` ends the script at its last `quit`. Neither presses anything when none is open: a bare Escape then opens the pause menu, and every action after it happens inside that menu |
| `god 1` | the character is healed twice a second |
| `live SEC` | takes commands from `live.txt` in the run's folder while the game runs, until `endlive` |

Every action sits in a `begin NAME` / `end` section, and sections whose names differ only in the number at the end (`map_open1`, `map_open2`) are repeats of one action: the first shows what loading costs, the others what the action costs.

What it cannot do: it is not a player. Fights are a walk to a creature and strikes, dialogues are opened and closed, nothing is bought, crafted or read. In the save it was written for, no place allows fast travel, there are no mounts or alchemy tables placed in the world, and sitting down did not work.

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
* In the flight scripts the rig moves the pawn itself, without a mount, fights or input. That part of the cost is missing there; the `play_*` scripts have it.
* NPCs, the companion and fish differ a little from run to run.
* Times per thread are the engine's own counters and come 1-3 frames late; the hitch list allows for that.
