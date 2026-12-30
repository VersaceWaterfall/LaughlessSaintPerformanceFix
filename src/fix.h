// LaughlessPerfFix - shared declarations. See README.md for what each fix does and why the save bytes stay identical.
#pragma once
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <stdint.h>

#define LPF_VERSION "2.3.0"

namespace lpf {

struct Config {
    volatile LONG saveNameCache = 1;    // convert each engine name to text once per save
    volatile LONG saveReserve = 1;      // size the output buffer up front
    volatile LONG saveParallel = 1;     // write the records of a save on several threads (2 or more = that many helpers)
    volatile LONG saveReuse = 1;        // records that did not change since the last save get the bytes they got then
    volatile LONG saveKeepBuffers = 1;  // with SaveReserve: the buffers the save is written into piece by piece are kept between saves
    volatile LONG saveGather = 1;       // the objects of a save are turned into bytes on several threads (2 = only compare)
    volatile LONG holdAutosaves = 0;    // no automatic save while the player moves fast (changes when the game saves)
    volatile LONG navmeshLinks = 1;     // link streamed navmesh tiles through lists of their border edges
    volatile LONG navmeshSpread = 1;    // attach a streamed piece of navmesh over several frames
    volatile LONG spreadFish = 1;       // add and remove the fish of a water over many frames
    volatile LONG collisionInSteps = 1; // bodies of big instanced meshes made and removed over several frames
    volatile LONG spreadNpcs = 1;       // new NPCs one step at a time
    volatile LONG keepPipelines = 1;    // finished graphics pipelines are never dropped (read at start-up)
    volatile LONG sunShadowCache = 1;   // the sun turns in small steps and keeps its shadow map in between
    volatile LONG gpuBatching = 1;      // command lists in larger batches, part of the ray tracing work on the compute queue
    volatile LONG keepMemoryPools = 1;  // empty pools of video memory are kept for later instead of freed after 20 frames
    volatile LONG smallLookChanges = 0; // cheaper upscaler history and sun shadow map; looks almost the same
    volatile LONG streamingCrashGuard = 1;  // the texture streamer does not touch textures that were unloaded
    volatile LONG verifySaves = 1;      // 0 never, 1 the first three big saves on each game build, 2 every big save
    volatile LONG hitchLogMs = 40;      // log frames at least this long (0 = off)
    volatile LONG profileHitches = 0;   // sample the game thread's stack during hitches (read at start-up)
};
extern Config g_cfg;

struct Array { uint8_t* data; int32_t num, max; };  // TArray<uint8>

// What the scan found in the game's exe.
struct Sites {
    uint8_t* base = nullptr;
    uint32_t stamp = 0, imageSize = 0;
    uint8_t *saveToMemory = nullptr, *nameWrite = nullptr, *writerSerialize = nullptr, *proxyCtor = nullptr;
    void **writerVt = nullptr, **proxyVt = nullptr;
    uint8_t *grow = nullptr, *free = nullptr;
};
extern Sites g_sites;

struct SaveStats {
    volatile LONG64 saves, nameHits, nameMisses, verified, mismatched;
    volatile LONG64 ticks;  // QPC ticks the game thread spent in SaveGameToMemory
};
extern SaveStats g_stats;
extern DWORD g_gameThread;

void LogOpen(const wchar_t* path);
void Log(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
double TicksToMs(int64_t ticks);
int64_t Now();

bool FindSites(HMODULE exe, Sites& out, char* why, size_t whyLen);
bool InstallSaveHooks(const Sites& s, char* why, size_t whyLen);
void SetVerifyState(const wchar_t* path);  // where the count of verified saves for this game build is kept
// Each finds and checks all the code it needs before it changes anything; false = nothing of it is active.
bool InstallGather();                      // SaveGatherParallel; after InstallSaveHooks
bool InstallHoldAutosaves();
bool InstallNavmeshFix();
bool InstallFishFix();
bool InstallCollisionFix();
bool InstallNpcFix();
bool InstallPsoFix();
bool InstallGpuFix();
bool InstallStreamingCrashGuard();
bool InstallFrameWatch(HMODULE exe);
void EndHitch();                           // starts a new measuring window (benchmark)
void DrainFrameWatch();                    // monitor thread: write what the frame watch recorded

}  // namespace lpf
