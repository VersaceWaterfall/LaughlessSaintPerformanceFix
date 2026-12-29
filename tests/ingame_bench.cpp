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

void Set(LONG names, LONG reserve, LONG parallel, LONG verify, LONG reuse = 0) { g_cfg.saveNameCache = names; g_cfg.saveReserve = reserve; g_cfg.saveParallel = parallel; g_cfg.verifySaves = verify; g_cfg.saveReuse = reuse; }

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

// ---- SaveReuse: on the save object the game made of the file. Layout of this game build: the records map at +38 of the object,
// a pair every 100h bytes: the key (a GUID), then at +10 the record (see src/save_reuse.h).
constexpr int kRecordMap = 0x38, kPair = 0x100, kValue = 0x10;
struct Arr { uint8_t* data; int32_t num, max; };
bool Same(const Array& a, const Array& b) { return a.num == b.num && !memcmp(a.data, b.data, static_cast<size_t>(a.num)); }

// The game's own way, for whatever the object is now.
void Own(void* obj, Array* out) { Set(0, 0, 0, 0); Save(obj, out); }

void Reuse(void* obj, const Array& ref)
{
    uint8_t* map = static_cast<uint8_t*>(obj) + kRecordMap;
    uint8_t* data = At<uint8_t*>(map, 0);
    const int slots = At<int32_t>(map, 8), count = slots - At<int32_t>(map, 0x34);
    const uint32_t* bits = At<uint32_t*>(map, 0x20) ? At<uint32_t*>(map, 0x20) : reinterpret_cast<uint32_t*>(map + 0x10);
    auto valid = [&](int i) { return i >= 0 && i < slots && (bits[i >> 5] >> (i & 31) & 1); };
    Array out = {}, own = {};
    // Speed: the first save fills the memory, the next ones use it.
    Set(1, 1, 1, 0, 0); Save(obj, &out); Free(&out);  // lets go of what an earlier part of the benchmark kept
    Set(1, 1, 1, 0, 1);
    const double first = Save(obj, &out);
    ParallelStats st = LastParallel();
    Log("[bench]   SaveReuse, first save: %.1f ms, records %.1f ms (%lld as kept, %lld written anew, %lld cannot be kept), %s", first, st.ms, static_cast<long long>(st.reused),
        static_cast<long long>(st.made), static_cast<long long>(st.lost), Same(out, ref) ? "bytes identical" : "BYTES DIFFER");
    Free(&out);
    if (!st.reuse || st.reused + st.made != count) { Log("[bench]   SaveReuse is not active here (on %d, map %d records, saw %lld): nothing more to test", st.reuse, count, static_cast<long long>(st.reused + st.made)); return; }
    double best = 1e9, sum = 0, bestRec = 1e9; bool same = true; int64_t reused = 0, checked = 0;
    for (int i = 0; i < 10; ++i) {
        EndHitch();
        const double ms = Save(obj, &out);
        st = LastParallel();
        best = ms < best ? ms : best; sum += ms; bestRec = st.ms < bestRec ? st.ms : bestRec;
        same = same && Same(out, ref) && st.made == 0;
        reused = st.reused; checked = st.checked;
        Free(&out);
    }
    Log("[bench]   SaveReuse, 10 more: best %.1f ms, average %.1f ms, records best %.1f ms; %lld as kept, %lld of them checked; %s", best, sum / 10, bestRec,
        static_cast<long long>(reused), static_cast<long long>(checked), same ? "bytes identical, nothing written anew" : "BYTES DIFFER or something was written anew");

    // Two records to change: one with components and bytes, and another one of another class with another name.
    int a = -1, b = -1;
    for (int i = 0; i < slots && a < 0; ++i) {
        if (!valid(i)) continue;
        uint8_t* v = data + static_cast<int64_t>(i) * kPair + kValue;
        const Arr &comps = At<Arr>(v, 0xC0), &bytes = At<Arr>(v, 0xD0), &name = At<Arr>(v, 0x88);
        if (comps.num >= 2 && bytes.num >= 64 && name.num >= 4 && At<Arr>(comps.data, 8).num >= 8 && At<uint64_t>(comps.data, 0) != At<uint64_t>(comps.data, 0x18)) a = i;
    }
    for (int i = 0; i < slots && a >= 0 && b < 0; ++i) {
        if (!valid(i) || i == a) continue;
        uint8_t *v = data + static_cast<int64_t>(i) * kPair + kValue, *va = data + static_cast<int64_t>(a) * kPair + kValue;
        if (memcmp(v + 0x10, va + 0x10, 8) && memcmp(v + 0xA0, va + 0xA0, 8) && memcmp(v + 0xA8, va + 0xA8, 8)) b = i;
    }
    if (a < 0 || b < 0) { Log("[bench]   no record found to change"); return; }
    uint8_t *pa = data + static_cast<int64_t>(a) * kPair, *va = pa + kValue, *vb = data + static_cast<int64_t>(b) * kPair + kValue;
    Arr &comps = At<Arr>(va, 0xC0), &bytes = At<Arr>(va, 0xD0), &cb = At<Arr>(comps.data, 8);
    Log("[bench]   changing record %d of %d (%d components, %d + %d bytes, key %s its GUID)", a, count, comps.num, cb.num, bytes.num, memcmp(pa, va, 16) ? "is not" : "is");
    // matters: the game's own bytes change with it. made: how many records SaveReuse must write anew (it may be more careful than needed).
    struct Change { const char* what; bool matters; int made; void (*doIt)(uint8_t* pa, uint8_t* va, uint8_t* vb, bool undo); };
    static uint8_t keep[16];
    static const Change changes[] = {
        {"a number of the position", true, 1, [](uint8_t*, uint8_t* v, uint8_t*, bool) { v[0x20 + 0x25] ^= 0x04; }},
        {"a number of the rotation", true, 1, [](uint8_t*, uint8_t* v, uint8_t*, bool) { v[0x20 + 3] ^= 0x01; }},
        {"a number of the scale", true, 1, [](uint8_t*, uint8_t* v, uint8_t*, bool) { v[0x20 + 0x56] ^= 0x10; }},
        {"bDestroyed", true, 1, [](uint8_t*, uint8_t* v, uint8_t*, bool) { v[0x80] ^= 1; }},
        {"bNetStartup", true, 1, [](uint8_t*, uint8_t* v, uint8_t*, bool) { v[0x81] ^= 1; }},
        {"bNeedsDynamicSpawn", true, 1, [](uint8_t*, uint8_t* v, uint8_t*, bool) { v[0x82] ^= 1; }},
        {"the actor's name", true, 1, [](uint8_t*, uint8_t* v, uint8_t* o, bool undo) { if (!undo) { memcpy(keep, v + 0x10, 8); memcpy(v + 0x10, o + 0x10, 8); } else memcpy(v + 0x10, keep, 8); }},
        {"the GUID in the record", true, 1, [](uint8_t*, uint8_t* v, uint8_t*, bool) { v[5] ^= 0x20; }},
        {"the key", true, 1, [](uint8_t* p, uint8_t*, uint8_t*, bool) { p[9] ^= 0x02; }},
        {"a character of the map name", true, 1, [](uint8_t*, uint8_t* v, uint8_t*, bool) { At<Arr>(v, 0x88).data[2] ^= 1; }},
        {"the last character of the map name", true, 1, [](uint8_t*, uint8_t* v, uint8_t*, bool) { Arr& n = At<Arr>(v, 0x88); n.data[(n.num - 2) * 2] ^= 1; }},
        {"the class: its package", true, 1, [](uint8_t*, uint8_t* v, uint8_t* o, bool undo) { if (!undo) { memcpy(keep, v + 0xA0, 8); memcpy(v + 0xA0, o + 0xA0, 8); } else memcpy(v + 0xA0, keep, 8); }},
        {"the class: its name", true, 1, [](uint8_t*, uint8_t* v, uint8_t* o, bool undo) { if (!undo) { memcpy(keep, v + 0xA8, 8); memcpy(v + 0xA8, o + 0xA8, 8); } else memcpy(v + 0xA8, keep, 8); }},
        {"a component's name", true, 1, [](uint8_t*, uint8_t* v, uint8_t*, bool undo) { uint8_t* c = At<Arr>(v, 0xC0).data; if (!undo) { memcpy(keep, c, 8); memcpy(c, c + 0x18, 8); } else memcpy(c, keep, 8); }},
        {"the first byte of a component", true, 1, [](uint8_t*, uint8_t* v, uint8_t*, bool) { At<Arr>(At<Arr>(v, 0xC0).data, 8).data[0] ^= 0x80; }},
        {"the last byte of a component", true, 1, [](uint8_t*, uint8_t* v, uint8_t*, bool) { Arr& c = At<Arr>(At<Arr>(v, 0xC0).data, 8); c.data[c.num - 1] ^= 0x01; }},
        {"a byte of the second component", true, 1, [](uint8_t*, uint8_t* v, uint8_t*, bool) { Arr& c = At<Arr>(At<Arr>(v, 0xC0).data, 0x18 + 8); if (c.num) c.data[c.num / 2] ^= 0x08; else At<Arr>(At<Arr>(v, 0xC0).data, 8).data[1] ^= 0x08; }},
        {"the first byte of the actor's bytes", true, 1, [](uint8_t*, uint8_t* v, uint8_t*, bool) { At<Arr>(v, 0xD0).data[0] ^= 0x40; }},
        {"a byte in the middle of them", true, 1, [](uint8_t*, uint8_t* v, uint8_t*, bool) { Arr& d = At<Arr>(v, 0xD0); d.data[d.num / 2] ^= 0x02; }},
        {"their last byte", true, 1, [](uint8_t*, uint8_t* v, uint8_t*, bool) { Arr& d = At<Arr>(v, 0xD0); d.data[d.num - 1] ^= 0x01; }},
        {"one byte fewer of them", true, 1, [](uint8_t*, uint8_t* v, uint8_t*, bool undo) { At<Arr>(v, 0xD0).num += undo ? 1 : -1; }},
        {"one byte fewer in a component", true, 1, [](uint8_t*, uint8_t* v, uint8_t*, bool undo) { At<Arr>(At<Arr>(v, 0xC0).data, 8).num += undo ? 1 : -1; }},
        {"one component fewer", true, 1, [](uint8_t*, uint8_t* v, uint8_t*, bool undo) { At<Arr>(v, 0xC0).num += undo ? 1 : -1; }},
        {"one character fewer in the map name", true, 1, [](uint8_t*, uint8_t* v, uint8_t*, bool undo) { Arr& n = At<Arr>(v, 0x88); if (!undo) { n.num -= 1; memcpy(keep, n.data + (n.num - 1) * 2, 2); memset(n.data + (n.num - 1) * 2, 0, 2); }
                                                                                                             else { memcpy(n.data + (n.num - 1) * 2, keep, 2); n.num += 1; } }},
        {"only the unused fourth number of the position", false, 1, [](uint8_t*, uint8_t* v, uint8_t*, bool) { v[0x20 + 0x3A] ^= 0x01; }},
        {"only a gap between two fields", false, 0, [](uint8_t*, uint8_t* v, uint8_t*, bool) { v[0x19] ^= 0xFF; v[0x85] ^= 0xFF; }},
        {"only the room of the arrays", false, 0, [](uint8_t*, uint8_t* v, uint8_t*, bool undo) { const int d = undo ? -8 : 8; At<Arr>(v, 0xD0).max += d; At<Arr>(v, 0xC0).max += d; At<Arr>(v, 0x88).max += d; }},
    };
    int good = 0, total = 0;
    for (const Change& c : changes) {
        ++total;
        c.doIt(pa, va, vb, false);
        Set(1, 1, 1, 0, 1); Save(obj, &out);
        const ParallelStats s1 = LastParallel();
        Own(obj, &own);
        const bool right1 = Same(out, own), differs = !Same(own, ref);
        Free(&out); Free(&own);
        c.doIt(pa, va, vb, true);
        Set(1, 1, 1, 0, 1); Save(obj, &out);
        const ParallelStats s2 = LastParallel();
        const bool right2 = Same(out, ref);
        Free(&out);
        const bool ok = right1 && right2 && differs == c.matters && s1.made == c.made && s2.made == s1.made && !g_broken;
        good += ok;
        Log("[bench]   changed %s: %s; %lld written anew, the game's own bytes %s; changed back: %s, %lld written anew%s", c.what, right1 ? "right bytes" : "WRONG BYTES",
            static_cast<long long>(s1.made), differs ? "differ from before" : "are as before", right2 ? "right bytes" : "WRONG BYTES", static_cast<long long>(s2.made), ok ? "" : "  <-- NOT AS EXPECTED");
        if (g_broken) { Log("[bench]   a check failed during this: stopping here"); return; }
    }
    Log("[bench]   SaveReuse, records changed on purpose: %d of %d as expected", good, total);

    // Many in a row, with the built-in comparison of the whole save every time.
    int wrong = 0; double worst = 0; best = 1e9;
    for (int i = 0; i < 60; ++i) {
        EndHitch();
        if (i % 20 == 7) { va[0x20 + 0x45] ^= 0x04; cb.data[0] ^= 1; }  // now and then a record changes, as in the game
        Set(1, 1, i % 4 == 3 ? 15 : 1, 0, 1);
        const double ms = Save(obj, &out);
        worst = ms > worst ? ms : worst; best = ms < best ? ms : best;
        if (i % 20 == 7) { Own(obj, &own); wrong += !Same(out, own); Free(&own); va[0x20 + 0x45] ^= 0x04; cb.data[0] ^= 1; }
        else wrong += !Same(out, ref);
        Free(&out);
    }
    Log("[bench]   SaveReuse, 60 more: %d differ, fastest %.1f ms, slowest %.1f ms, broken %ld", wrong, best, worst, g_broken);
    const int64_t before = g_stats.verified;
    Set(1, 1, 1, 2, 1);
    for (int i = 0; i < 3; ++i) { Save(obj, &out); wrong += !Same(out, ref); Free(&out); }
    Log("[bench]   SaveReuse with the built-in comparison of the whole save: %lld of 3 passed, broken %ld", static_cast<long long>(g_stats.verified - before), g_broken);

    // Faults put in on purpose: kept bytes that are not what the game's code makes. Whatever happens, the game must get the right bytes.
    // 4: every kept record is wrong. The check of one record in every 64 must notice at once.
    Set(1, 1, 1, 0, 0); Save(obj, &out); Free(&out);
    Set(1, 1, 1, 0, 1); g_testFault = 4; Save(obj, &out); g_testFault = 0;
    const bool filled = Same(out, ref);
    Free(&out);
    Save(obj, &out);
    Log("[bench]   fault 4 (all kept records wrong): filling %s; next save: %s, fixes switched off: %ld", filled ? "right bytes" : "WRONG BYTES", Same(out, ref) ? "the game got the right bytes" : "WRONG BYTES", g_broken);
    Free(&out); g_broken = 0;
    // 5: one kept record is wrong. With the comparison of the whole save: noticed at once. Without: when its turn to be checked comes.
    Set(1, 1, 1, 0, 0); Save(obj, &out); Free(&out);
    Set(1, 1, 1, 0, 1); g_testFault = 5; Save(obj, &out); g_testFault = 0; Free(&out);
    Set(1, 1, 1, 2, 1); Save(obj, &out);
    Log("[bench]   fault 5 (one kept record wrong) with the comparison of the whole save: %s, fixes switched off: %ld", Same(out, ref) ? "the game got the right bytes" : "WRONG BYTES", g_broken);
    Free(&out); g_broken = 0;
    Set(1, 1, 1, 0, 0); Save(obj, &out); Free(&out);
    Set(1, 1, 1, 0, 1); g_testFault = 5; Save(obj, &out); g_testFault = 0; Free(&out);
    int saves = 0, bad = 0;
    while (!g_broken && saves < 200) { Save(obj, &out); ++saves; bad += !Same(out, ref); Free(&out); }
    Log("[bench]   fault 5 without it: noticed at save %d (%s), %d saves before that had the wrong byte: the reason the first saves of every game version are compared as a whole",
        saves, g_broken ? "fixes switched off, right bytes from then on" : "NOT NOTICED in 200 saves", bad);
    g_broken = 0;
    Set(1, 1, 1, 0, 0); Save(obj, &out); Free(&out);  // lets go of the wrong record
    Set(1, 1, 1, 0, 1); Save(obj, &out); Free(&out); Save(obj, &out);
    Log("[bench]   SaveReuse after the faults: %s", Same(out, ref) ? "bytes identical" : "BYTES DIFFER");
    Free(&out);
}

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
    Free(&out);
    Reuse(obj, ref);
    Free(&ref); Free(&file);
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
