// Benchmark inside the running game (only in the build made by "build.sh bench"; never part of the released version.dll).
// Some seconds after the main menu is up, on the game thread: the game's own LoadGameFromMemory turns a COPY of a save file into
// a real save object, which is then serialised in memory with the game's code and with the fix. Nothing is written to a save slot.
// Environment: LPF_BENCH_SAVE = copied save files, separated by "|", LPF_BENCH_DELAY = seconds to wait. The game closes itself afterwards.
#include "../src/save.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

namespace lpf {
extern volatile LONG g_testFault;
namespace {
constexpr uint32_t kLoadGameFromMemory = 0x2A988B0;  // game build 27517935 only
using LoadFn = void* (*)(const Array*);
using SaveFn = bool (*)(void*, Array*);
using GrowFn = int32_t (*)(uint32_t, uint32_t, int32_t, void*, int32_t*, int32_t*);
using FreeFn = void (*)(void*);

void Set(LONG names, LONG reserve, LONG parallel, LONG verify) { g_cfg.saveNameCache = names; g_cfg.saveReserve = reserve; g_cfg.saveParallel = parallel; g_cfg.verifySaves = verify; }

double Save(void* obj, Array* out)
{
    *out = {};
    const int64_t t = Now();
    const bool ok = reinterpret_cast<SaveFn>(g_sites.saveToMemory)(obj, out);
    const double ms = TicksToMs(Now() - t);
    if (!ok) Log("[bench] SaveGameToMemory failed");
    return ms;
}
void Free(Array* a) { if (a->data) reinterpret_cast<FreeFn>(g_sites.free)(a->data); *a = {}; }

void One(const char* path)
{
    FILE* f = fopen(path, "rb");
    if (!f) { Log("[bench] cannot open %s", path); return; }
    fseek(f, 0, SEEK_END); const long len = ftell(f); fseek(f, 0, SEEK_SET);
    Array file = {};
    reinterpret_cast<GrowFn>(g_sites.grow)(1, 1, static_cast<int32_t>(len), &file, &file.num, &file.max);
    const bool read = fread(file.data, 1, static_cast<size_t>(len), f) == static_cast<size_t>(len);
    fclose(f);
    if (!read) { Log("[bench] short read"); return; }
    const char* name = strrchr(path, '/');
    EndHitch();
    void* obj = reinterpret_cast<LoadFn>(g_sites.base + kLoadGameFromMemory)(&file);
    if (!obj) { Log("[bench] %s: the game could not load the copy", name); Free(&file); return; }
    Array ref = {}, out = {};
    Set(0, 0, 0, 0);
    Save(obj, &ref);
    Log("[bench] %s: %.1f MB, saving it again the game's own way: %s", name ? name + 1 : path, len / 1e6,
        ref.num == len && !memcmp(ref.data, file.data, static_cast<size_t>(len)) ? "identical to the file" : "not identical to the file (an older version)");
    const LONG modes[][3] = {{0, 0, 0}, {1, 1, 0}, {1, 1, 1}, {0, 0, 1}, {1, 1, 2}, {1, 1, 3}, {1, 1, 5}, {1, 1, 11}, {1, 1, 15}, {1, 1, 0}, {1, 1, 1}};
    for (const auto& m : modes) {
        double best = 1e9, sum = 0; bool same = true;
        for (int i = 0; i < 6; ++i) {
            EndHitch();
            Set(m[0], m[1], m[2], 0);
            const double ms = Save(obj, &out);
            if (i) { best = ms < best ? ms : best; sum += ms; }  // the first one only warms up
            same = same && out.num == ref.num && !memcmp(out.data, ref.data, static_cast<size_t>(ref.num));
            Free(&out);
        }
        Log("[bench]   names %ld reserve %ld parallel %ld: best %.1f ms, average %.1f ms, %s", m[0], m[1], m[2], best, sum / 5, same ? "bytes identical" : "BYTES DIFFER");
    }
    // Many times over, for faults that depend on timing.
    int wrong = 0; double worst = 0;
    for (int i = 0; i < 100; ++i) {
        EndHitch();
        Set(1, 1, i % 4 == 3 ? 15 : 1, 0);
        const double ms = Save(obj, &out);
        if (ms > worst) worst = ms;
        wrong += out.num != ref.num || memcmp(out.data, ref.data, static_cast<size_t>(ref.num));
        Free(&out);
    }
    Log("[bench]   100 more in parallel: %d differ, slowest %.1f ms, broken %ld", wrong, worst, g_broken);
    // Faults put in on purpose: whatever happens, the game must get the right bytes.
    for (LONG fault = 1; fault <= 3; ++fault) {
        EndHitch();
        Set(1, 1, 1, fault == 2 ? 2 : 0);
        g_testFault = fault;
        Save(obj, &out);
        g_testFault = 0;
        Log("[bench]   fault %ld: %s, fixes switched off: %ld", fault, out.num == ref.num && !memcmp(out.data, ref.data, static_cast<size_t>(ref.num)) ? "the game got the right bytes" : "WRONG BYTES", g_broken);
        g_broken = 0;
        Free(&out);
    }
    Set(1, 1, 1, 2);  // as released, with the built-in check
    Save(obj, &out);
    Log("[bench]   built-in check: %lld passed, %lld failed so far", static_cast<long long>(g_stats.verified), static_cast<long long>(g_stats.mismatched));
    Free(&out); Free(&ref); Free(&file);
    EndHitch();
}
}  // namespace

void BenchTick()
{
    static int64_t start = 0; static bool done = false;
    if (done) return;
    if (!start) start = Now();
    char delay[16];
    static double wait = 0;
    if (wait == 0) wait = GetEnvironmentVariableA("LPF_BENCH_DELAY", delay, sizeof delay) ? atof(delay) * 1000 : 30000;
    if (TicksToMs(Now() - start) < wait) return;
    done = true;
    static char list[8 * MAX_PATH];
    if (!GetEnvironmentVariableA("LPF_BENCH_SAVE", list, sizeof list)) { Log("[bench] LPF_BENCH_SAVE is not set"); return; }
    for (char* p = list; p && *p;) {
        char* e = strchr(p, '|');
        if (e) *e = 0;
        One(p);
        p = e ? e + 1 : nullptr;
    }
    Log("[bench] done");
    Sleep(1200);
    TerminateProcess(GetCurrentProcess(), 0);
}
}  // namespace lpf
