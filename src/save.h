// Shared between the save fixes (save_hooks.cpp) and the parallel part (save_parallel.cpp).
#pragma once
#include "patch.h"
#include <stdlib.h>
#include <string.h>

namespace lpf {
// Offsets in this build (UE 5.8); the byte patterns of FindSites and InstallParallelSave contain them.
constexpr int kArFlags0 = 0x28, kArFlags2 = 0x2A;
constexpr uint8_t kLoading = 0x01, kSaving = 0x04;  // flags0
constexpr int kInnerArchive = 0x90;                 // proxy archive
constexpr int kMemOffset = 0x90, kMemArray = 0x98;  // FMemoryWriter

inline void** Vt(void* p) { return *static_cast<void***>(p); }

// The text of engine names as the writer puts it into a save. One thread at a time.
struct Memo {
    struct Entry { uint64_t key; uint32_t off, len; };
    Entry* table = nullptr; uint32_t cap = 0, used = 0;
    uint8_t* arena = nullptr; uint32_t arenaLen = 0, arenaCap = 0;
    bool haveFlags = false; uint8_t f0 = 0, f2 = 0;
    int64_t hits = 0, misses = 0;

    static uint32_t Hash(uint64_t k) { k *= 0x9E3779B97F4A7C15ull; return static_cast<uint32_t>(k >> 32); }
    void Reset()
    {
        if (table) memset(table, 0, cap * sizeof(Entry));
        used = arenaLen = 0; haveFlags = false; hits = misses = 0;
    }
    const Entry* Find(uint64_t key) const
    {
        if (!table) return nullptr;
        for (uint32_t i = Hash(key) & (cap - 1);; i = (i + 1) & (cap - 1)) {
            if (!table[i].len) return nullptr;
            if (table[i].key == key) return &table[i];
        }
    }
    bool Rehash(uint32_t n)
    {
        Entry* t = static_cast<Entry*>(calloc(n, sizeof(Entry)));
        if (!t) return false;
        for (uint32_t j = 0; j < cap; ++j)
            if (table[j].len) {
                uint32_t i = Hash(table[j].key) & (n - 1);
                while (t[i].len) i = (i + 1) & (n - 1);
                t[i] = table[j];
            }
        free(table); table = t; cap = n;
        return true;
    }
    void Add(uint64_t key, const uint8_t* bytes, uint32_t len)
    {
        if ((!table || used * 2 >= cap) && !Rehash(cap ? cap * 2 : 1u << 13)) return;
        if (arenaLen + len > arenaCap) {
            const uint32_t n = arenaCap ? arenaCap * 2 : 1u << 18;
            uint8_t* a = static_cast<uint8_t*>(realloc(arena, n));
            if (!a) return;
            arena = a; arenaCap = n;
        }
        memcpy(arena + arenaLen, bytes, len);
        uint32_t i = Hash(key) & (cap - 1);
        while (table[i].len) i = (i + 1) & (cap - 1);
        table[i] = {key, arenaLen, len};
        arenaLen += len; ++used;
    }
};

extern volatile LONG g_active;   // thread id of the save being sped up (0 = none)
extern volatile LONG g_broken;   // a check failed: everything stays off
void NoteMismatch(const char* what);

// The parallel part.
bool InstallParallelSave();
void BeginParallelSave();        // before SaveGameToMemory, on its thread
// A helper's own archive? Then its name memo; `raw` = write names the game's own way.
bool WorkerArchive(void* mem, Memo** memo, bool* raw);
struct ParallelStats {  // of the last save; threads 0 = not used
    int threads, chunks, pieces; double ms, checkMs; int64_t hits, misses;
    bool reuse; int64_t reused, made, lost, checked;  // SaveReuse: on in this save; records that got their kept bytes / were written anew / of those, not kept / kept ones checked
};
const ParallelStats& LastParallel();
// SaveWarmup (fix_save_warmup.cpp): makes the bytes SaveReuse keeps, for a save object that was just loaded, `ms` at a time.
// Game thread, between two frames. `save`: a UNarrativeSave that is alive.
struct WarmState { void* save = nullptr; const void* cls = nullptr; void* prop = nullptr; int place = 0, turn = 0, made = 0, same = 0; const char* why = ""; };
enum class WarmResult { later, more, done, stopped };
WarmResult WarmRecords(void* save, double ms, WarmState& s);
#ifdef LPF_SELFTEST
bool WarmArchivesMatch(void* mem, void* proxy);  // the archives of the warm-up are in the state of a save's own
#endif
void DropKeptRecords();          // SaveReuse: frees what is kept. Only while holding g_active (SaveWarmup uses it outside a save).
const void* RecordMapProperty(); // the game's description of the records map, once a save has shown it to be what save_reuse.h takes it for

// The helper threads and their archives, for save_gather.cpp. 0 = the thread of the save itself. Only for the thread in g_active.
uint8_t* HelperMem(int h);       // room for a memory writer (100h bytes)
uint8_t* HelperProxy(int h);     // room for the archive that writes names and objects as text (100h bytes)
Memo& HelperMemo(int h);
int RunHelpers(void (*task)(int h));  // task(0) here and task(1..) on the helpers at the same time; the number of threads, 0 = no helpers, nothing ran

// SaveGatherParallel (save_gather.cpp).
struct GatherStats {  // of the last collecting
    int threads, jobs;        // 0 = not used
    int moved;                // objects turned into bytes by this code, after the game went through all actors
    int equal, differ;        // objects done both ways: same bytes / other bytes (the game's are used)
    int dropped, early;       // records the game did not keep; objects done at once because the game needed the bytes
    int misplaced;            // records that were not as expected (see CheckPlaces): must stay 0
    double ms;                // of the collecting: the time for all that at its end ...
    double waitMs, putMs;     // ... of which the threads' work, and putting the bytes in place
    int mine;                 // objects the game thread did itself in that time
};
bool GatherIsOff();              // an earlier session, or this one, found a reason to leave SaveGatherParallel off on this PC (kept in the state file)
void GatherOffForGood(bool now = true);  // `now`: from this moment; otherwise from the next start of the game
#ifdef LPF_SELFTEST
void GatherOffResetForTest();
#endif
bool SaveCheckPending();         // VerifySaves=1 and the first big saves on this game build are not yet all compared as a whole
void BeginGather();              // around the game's collecting function, on its thread, while it holds g_active
void EndGather();
void StopGather();               // another collecting or save starts inside this one: what was left for later is done now
const GatherStats& LastGather();
#ifdef LPF_RIG
void GatherReport();             // every class seen so far, to the log
#endif
}  // namespace lpf
