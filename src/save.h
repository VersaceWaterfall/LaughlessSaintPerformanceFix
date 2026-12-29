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
struct ParallelStats { int threads, chunks, pieces; double ms, checkMs; int64_t hits, misses; };  // of the last save; threads 0 = not used
const ParallelStats& LastParallel();
}  // namespace lpf
