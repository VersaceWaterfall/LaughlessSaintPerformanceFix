# How to help

## With a report (no programming)

1. Set `ProfileHitches=1` in `LaughlessPerfFix.ini`, then start the game and play.
2. Note roughly when something felt bad and what you were doing.
3. Copy `LaughlessPerfFix.log` **before you start the game again** (each start overwrites it).
4. [Open an issue](../../issues/new/choose) with the log, your PC and your graphics settings.

A fair before/after: same place, same settings, all fixes on and then all at 0 in the ini (leave `StreamingCrashGuard=1`: it only stops a crash). They can be switched while the game runs, except `KeepPipelines`, `KeepFrameMemory` and `ShaderCachePlain` (read when the game starts).

## With code

### Build

You need [Zig](https://ziglang.org/) 0.17 (0.17.1 was used) and a POSIX shell.

    ZIG=/path/to/zig sh build.sh            # dist/version.dll, tests/selftest.exe and tests/reuse_test.exe
    ZIG=/path/to/zig sh build.sh bench      # also the save benchmark, never install this one
    ZIG=/path/to/zig sh tests/rig/build.sh  # the test driver, never install this one either

### Test

* **Offline, no game running:** replays one of your own saves through the game's code, with and without the fix, and compares the bytes.

      python tools/marks.py MySave.sav my.marks
      tests/selftest.exe "path/to/The_Holy_Fool-Win64-Shipping.exe" MySave.sav my.marks

* **Offline, no game needed at all:** `tests/reuse_test.exe` changes every byte of a save record in turn and checks that `SaveReuse` notices.
* **Offline, `ShaderCachePlain`:** `tests/shadercache_test.exe <empty folder on an NTFS drive>`, also made by `build.sh`, works on a file of its own in that folder and never touches the real shader cache.

* **In the game:** the rig in [`tests/rig`](tests/rig/HOWTO.md) flies fixed routes through a copy of the game, records every frame and can profile single hitches.

### How the code is laid out

| file | what |
|---|---|
| `src/dllmain.cpp` | start-up, the table of ini settings, which modules are installed |
| `src/patch.h`, `patch.cpp`, `scan.cpp` | finding code by its bytes, redirecting calls, console variables, frame callbacks |
| `src/frame_watch.cpp` | the hitch log and the small profiler |
| `src/fix_*.cpp`, `save_*.cpp` | one module per problem, each with `bool Install...Fix()` |
| `src/LaughlessPerfFix.ini` | the settings, with a plain explanation each |
| `tests/`, `tools/` | never part of the released DLL |
| `experiments/` | not finished, cannot be switched on in a released DLL |

### Rules for a fix

* **Same picture, same gameplay, same saves.** Whatever changes one of them is off by default and says so.
* **Look before you patch.** Every address goes through `FindCode` with a pattern that covers the instructions the fix relies on. If anything does not match: log one line, install nothing.
* **Everything has a switch** in the ini, 0 = the game's own way, and must cope with being switched while its queue is half done.
* **Think of the end of things:** the level unloads, another save is loaded, the player goes to the main menu or quits while work is waiting. Keep weak references, never bare pointers, across frames.
* **Measure on against off in one session**, A-B-B-A, and say what you did not test. "It feels smoother" is a fine start for an issue, not for a merge.
* Compact code, C headers only, comments in plain words: what the game does, what the fix does, why the result is the same.
* **No game files** in the repository: no executables, saves, assets, or long listings of the game's code.

### A pull request should say

What the hitch was and how to reproduce it, the numbers before and after with your PC, what could go wrong, and what you did not check.
