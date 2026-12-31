// The save fixes.
//
// The game serialises its whole world record (15,000+ actors, ~59 MB) with UGameplayStatics::SaveGameToMemory on the game
// thread, inside one frame. Measured inside the game on such a save, most of that time is not the data but the way there:
//
// SaveNameCache: every property and type name (~800,000 per save, ~15,000 different ones) is converted from the engine's name
//   table to text each time. The text of a name does not change, so its bytes are kept for the length of the save and written
//   again. The same goes for the step before, where the state of the actors near the player is collected.
//   (The game has a cache of its own for some of its saves; the usual autosaves and manual saves do not use it.)
// SaveReserve: the output array grows step by step, copying itself each time. It starts at the size the same kind of save
//   had last time instead.
// SaveParallel, SaveReuse: see save_parallel.cpp and save_reuse.h.
//
// Ideas: OblivionPerfFix by LTSharpe (SaveDataBulk; MIT). This is a new implementation for UE 5.8.
#include "save.h"
#include <stdio.h>

namespace lpf {
#ifdef LPF_RIG
void ProbeSave(int32_t bytes);  // tests/rig/saveprobe.cpp
#endif
Config g_cfg;
SaveStats g_stats;
DWORD g_gameThread;
volatile LONG g_active = 0;
volatile LONG g_broken = 0;

namespace {
constexpr int kNameSlot = 0x168 / 8;

using NameFn = void* (*)(void* ar, uint64_t* name);
using SaveFn = bool (*)(void* saveGame, Array* out);
using CollectFn = bool (*)(void* subsystem, uint8_t onlyCreate);
using SerializeFn = void (*)(void* ar, const void* data, int64_t len);
using GrowFn = int32_t (*)(uint32_t size, uint32_t align, int32_t count, void* alloc, int32_t* num, int32_t* max);
using FreeFn = void (*)(void*);

NameFn g_nameOrig;
SaveFn g_saveOrig;
CollectFn g_collectOrig;
void (*g_beforeSave)() = nullptr;
wchar_t g_verifyPath[MAX_PATH];
volatile LONG g_verifiedOk = 0;
constexpr LONG kVerifyCount = 3;
bool g_gatherOff = false, g_gatherOffKept = false;  // SaveGatherParallel is off on this PC: now / written to the state file
constexpr int32_t kBigSave = 1 << 20;
Memo g_memo;                    // only touched by the thread in g_active
bool g_checkNames = false;      // compare every remembered name with a fresh conversion (while a save is verified)
double g_collectMs = 0; int64_t g_collectHits = 0;

// The last size per kind of save object (its UClass), for SaveReserve.
struct LastSize { void* cls; int32_t bytes; } g_last[8];

bool VerifyDue() { return g_cfg.verifySaves == 2 || (g_cfg.verifySaves == 1 && g_verifiedOk < kVerifyCount); }

void* HookName(void* ar, uint64_t* name)
{
    const LONG active = g_active;
    if (!active || !g_cfg.saveNameCache || g_broken || (At<uint8_t>(ar, kArFlags0) & (kLoading | kSaving)) != kSaving) return g_nameOrig(ar, name);
    void* mem = At<void*>(ar, kInnerArchive);
    if (!mem || Vt(mem) != g_sites.writerVt) return g_nameOrig(ar, name);
    Memo* memo = &g_memo; bool raw = false;
    if (!WorkerArchive(mem, &memo, &raw) && static_cast<DWORD>(active) != GetCurrentThreadId()) return g_nameOrig(ar, name);
    if (raw) return g_nameOrig(ar, name);
    const uint8_t f0 = At<uint8_t>(mem, kArFlags0), f2 = At<uint8_t>(mem, kArFlags2);
    if (!memo->haveFlags) { memo->haveFlags = true; memo->f0 = f0; memo->f2 = f2; }
    if (f0 != memo->f0 || f2 != memo->f2) return g_nameOrig(ar, name);  // another text format
    const uint64_t key = *name;
    const Memo::Entry* e = memo->Find(key);
    if (e && !g_checkNames) {
        reinterpret_cast<SerializeFn>(g_sites.writerSerialize)(mem, memo->arena + e->off, e->len);
        ++memo->hits;
        return ar;
    }
    const Array* out = At<Array*>(mem, kMemArray);
    const int32_t before = out->num;
    const bool atEnd = At<int64_t>(mem, kMemOffset) == before;
    void* r = g_nameOrig(ar, name);
    const int32_t len = out->num - before;
    const bool whole = atEnd && len >= 4 && len <= 4096 && At<int64_t>(mem, kMemOffset) == out->num;
    if (e) {
        if (whole && (static_cast<uint32_t>(len) != e->len || memcmp(out->data + before, memo->arena + e->off, e->len))) NoteMismatch("a remembered name");
        ++memo->hits;
        return r;
    }
    if (whole) memo->Add(key, out->data + before, static_cast<uint32_t>(len));
    ++memo->misses;
    return r;
}

// Room in the game's own array, from the game's own allocator.
void Reserve(Array* a, int32_t bytes)
{
    reinterpret_cast<GrowFn>(g_sites.grow)(1, 1, bytes, a, &a->num, &a->max);
    a->num = 0;
}

LastSize* SizeOf(void* cls)
{
    for (auto& l : g_last) if (l.cls == cls) return &l;
    for (auto& l : g_last) if (!l.cls) { l.cls = cls; return &l; }
    return nullptr;
}

void SaveVerifyCount()
{
    HANDLE f = CreateFileW(g_verifyPath, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return;
    char t[96]; DWORD w;
    const int n = snprintf(t, sizeof t, "%08X %08X %s %ld %d\n", g_sites.stamp, g_sites.imageSize, LPF_VERSION, static_cast<long>(g_verifiedOk), g_gatherOffKept ? 1 : 0);
    WriteFile(f, t, static_cast<DWORD>(n), &w, nullptr);
    CloseHandle(f);
}

// UNarrativeSaveSubsystem: collects the state of the live actors into the save object, right before it is serialised.
// It runs the actors' own "prepare for save" events, so it stays on the game thread and is not repeated for a check.
bool HookCollect(void* subsystem, uint8_t onlyCreate)
{
    if (g_beforeSave && !onlyCreate) g_beforeSave();
    const LONG tid = static_cast<LONG>(GetCurrentThreadId());
    if (onlyCreate || g_broken || InterlockedCompareExchange(&g_active, tid, 0) != 0) { StopGather(); return g_collectOrig(subsystem, onlyCreate); }
    const int64_t t0 = Now();
    g_memo.Reset();
    g_checkNames = VerifyDue();
    BeginGather();
    const bool ok = g_collectOrig(subsystem, onlyCreate);
    EndGather();
    g_checkNames = false;
    InterlockedExchange(&g_active, 0);
    const int64_t dt = Now() - t0;
    g_collectMs = TicksToMs(dt); g_collectHits = g_memo.hits;
    if (static_cast<DWORD>(tid) == g_gameThread) InterlockedExchangeAdd64(&g_stats.ticks, dt);
    return ok;
}

bool HookSave(void* saveGame, Array* out)
{
    if (g_beforeSave) g_beforeSave();  // for a save without a collecting step before it
    const LONG tid = static_cast<LONG>(GetCurrentThreadId());
    if (!saveGame || !out || g_broken || InterlockedCompareExchange(&g_active, tid, 0) != 0) { StopGather(); return g_saveOrig(saveGame, out); }
    const int64_t t0 = Now();
    LastSize* last = SizeOf(At<void*>(saveGame, 0x10));  // UObject::ClassPrivate
    g_memo.Reset();
    BeginParallelSave();
    if (g_cfg.saveReserve && last && last->bytes > 65536 && last->bytes < 1 << 30 && !out->data && !out->num && !out->max)
        Reserve(out, last->bytes + last->bytes / 32);
    bool ok = g_saveOrig(saveGame, out);
    if (g_broken) { DropKeptRecords(); InterlockedExchange(&g_active, 0); out->num = 0; ok = g_saveOrig(saveGame, out); }  // a check failed: all of it the game's own way
    const int64_t t1 = Now();
    const ParallelStats& p = LastParallel();
    const int64_t hits = g_memo.hits + p.hits, misses = g_memo.misses + p.misses;
    InterlockedExchange(&g_active, 0);
    if (last) last->bytes = out->num;

    const bool any = g_cfg.saveNameCache || g_cfg.saveReserve || p.threads;
    char verify[96] = "";
    if (ok && any && !g_broken && out->num >= kBigSave && VerifyDue()) {
        // The same object once more, the game's own way (g_active is 0 now), and compared byte for byte.
        Array stock = {};
        const int64_t v0 = Now();
        const bool ok2 = g_saveOrig(saveGame, &stock);
        const double ms = TicksToMs(Now() - v0);
        if (ok2 && stock.num == out->num && !memcmp(stock.data, out->data, static_cast<size_t>(stock.num))) {
            InterlockedIncrement64(&g_stats.verified);
            // A save in which SaveReuse had nothing kept yet (the first one after the game started) says nothing about it: two of
            // those per session at most are compared without being counted.
            static int notCounted = 0;
            if (!p.reuse || p.reused || ++notCounted > 2) { InterlockedIncrement(&g_verifiedOk); SaveVerifyCount(); }
            snprintf(verify, sizeof verify, "; the game's own way: %.1f ms, bytes identical", ms);
        } else {
            InterlockedIncrement64(&g_stats.mismatched);
            InterlockedExchange(&g_broken, 1);
            if (ok2) { const Array t = *out; *out = stock; stock = t; }  // the game gets its own bytes
            // Only while holding g_active: SaveWarmup may be at work on the game thread, or another save. Then they stay; g_broken
            // is set, so nobody uses them again.
            if (InterlockedCompareExchange(&g_active, tid, 0) == 0) { DropKeptRecords(); InterlockedExchange(&g_active, 0); }
            snprintf(verify, sizeof verify, "; DIFFERS from the game's own way: its bytes were kept, save fixes are now OFF");
        }
        if (stock.data) reinterpret_cast<FreeFn>(g_sites.free)(stock.data);
    }
    InterlockedIncrement64(&g_stats.saves);
    if (GetCurrentThreadId() == g_gameThread) InterlockedExchangeAdd64(&g_stats.ticks, Now() - t0);
    if (out->num >= kBigSave || *verify) {
        char par[224] = "", kept[112] = "";
        if (p.reuse) snprintf(kept, sizeof kept, " (%lld as kept of which %lld checked, %lld written anew of which %lld cannot be kept)", static_cast<long long>(p.reused),
                              static_cast<long long>(p.checked), static_cast<long long>(p.made), static_cast<long long>(p.lost));
        if (p.threads) snprintf(par, sizeof par, ", records %.1f ms by %d threads%s, %d buffers + check %.1f ms", p.ms - p.checkMs, p.threads, kept, p.pieces, p.checkMs);
        char gather[260] = "";
        const GatherStats& g = LastGather();
        if (g_collectMs > 0 && g.jobs)
            snprintf(gather, sizeof gather, "; of %d objects %d turned into bytes by %d threads, %d done both ways (%d differ), %.1f ms of it (threads %.1f, of which %d objects here; in place %.1f)", g.jobs, g.moved, g.threads,
                     g.equal + g.differ, g.differ, g.ms, g.waitMs, g.mine, g.putMs);
        Log("[save] %.1f MB in %.1f ms (names: %lld reused, %lld converted%s)%s%s; collected before in %.1f ms (names: %lld reused%s)", out->num / 1e6, TicksToMs(t1 - t0),
            static_cast<long long>(hits), static_cast<long long>(misses), par,
            GetCurrentThreadId() == g_gameThread ? "" : " on a background thread", verify, g_collectMs, static_cast<long long>(g_collectHits), gather);
    }
    g_collectMs = 0; g_collectHits = 0;
#ifdef LPF_RIG
    ProbeSave(out->num);
#endif
    return ok;
}

}  // namespace

bool CallBeforeSaves(void (*fn)())
{
    if (!g_saveOrig || !g_collectOrig) return false;
    g_beforeSave = fn;
    return true;
}

void NoteMismatch(const char* what)
{
    if (InterlockedExchange(&g_broken, 1)) return;
    InterlockedIncrement64(&g_stats.mismatched);
    Log("[save] CHECK FAILED: %s differs from the game's own way. The game's own bytes are used, the save fixes are now OFF.", what);
}

bool SaveCheckPending() { return g_cfg.verifySaves == 1 && g_verifiedOk < kVerifyCount; }

bool GatherIsOff() { return g_gatherOff; }
#ifdef LPF_SELFTEST
void GatherOffResetForTest() { g_gatherOff = g_gatherOffKept = false; }
#endif
void GatherOffForGood(bool now)
{
    if (now) g_gatherOff = true;
    if (g_gatherOffKept) return;
    g_gatherOffKept = true;
    SaveVerifyCount();
    if (!now) Log("[save] SaveGatherParallel will stay off on this PC from the next start of the game (LaughlessPerfFix.state remembers it); please report this.");
}

void SetVerifyState(const wchar_t* path)
{
    lstrcpynW(g_verifyPath, path, MAX_PATH);
    HANDLE f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return;
    char t[128] = {}, ver[32] = {}; DWORD r = 0; unsigned stamp = 0, size = 0; long n = 0; int off = 0;
    ReadFile(f, t, sizeof t - 1, &r, nullptr);
    CloseHandle(f);
    if (sscanf(t, "%x %x %31s %ld %d", &stamp, &size, ver, &n, &off) >= 4 && stamp == g_sites.stamp && size == g_sites.imageSize && !strcmp(ver, LPF_VERSION)) {
        g_verifiedOk = n;
        g_gatherOff = g_gatherOffKept = off != 0;
        if (off) Log("[save] SaveGatherParallel stays off on this PC: an earlier session found an object that gave other bytes, or a record that was not as expected (delete LaughlessPerfFix.state to try again)");
    }
}

bool InstallSaveHooks(const Sites& s, char* why, size_t whyLen)
{
    // SaveGameToMemory starts with mov [rsp+10h],rbx (5 bytes, checked by its pattern).
    g_nameOrig = reinterpret_cast<NameFn>(s.nameWrite);
    g_saveOrig = reinterpret_cast<SaveFn>(Detour(s.saveToMemory, 5, reinterpret_cast<void*>(&HookSave)));
    if (!g_saveOrig) { snprintf(why, whyLen, "SaveGameToMemory could not be hooked"); return false; }
    const bool ok = WritePointer(&s.proxyVt[kNameSlot], reinterpret_cast<void*>(&HookName));
    if (!ok) { snprintf(why, whyLen, "a vtable slot could not be written"); g_broken = 1; return false; }  // hooks pass through
    // The two additions; each may be missing on its own. Collecting: push rbp,rbx,rdi,r13,r15 ...; mov rbx,[rcx+130h] (the save object); mov edi,dl
    if (uint8_t* c = FindCode("collect", 0x5A3F6A0,
            "40 55 53 57 41 55 41 57 48 8D AC 24 00 FB FF FF 48 81 EC 00 06 00 00 48 8B 05 ?? ?? ?? ?? 48 33 C4 48 89 85 F0 04 00 00 "
            "48 8B 99 30 01 00 00 45 33 ED 0F B6 FA 4C 8B F9 48 85 DB 75 7C"))
        g_collectOrig = reinterpret_cast<CollectFn>(Detour(c, 6, reinterpret_cast<void*>(&HookCollect)));
    if (!g_collectOrig) Log("[save] collecting the actors' state is not sped up");
    if (!InstallParallelSave()) Log("[save] SaveParallel is not available");
    return true;
}
}  // namespace lpf
