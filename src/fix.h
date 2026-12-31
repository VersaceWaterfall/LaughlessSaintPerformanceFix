// LaughlessPerfFix - shared declarations. See README.md for what each fix does and why the save bytes stay identical.
#pragma once
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <stdint.h>

#define LPF_VERSION "2.4.0"

namespace lpf {

struct Config {
    volatile LONG saveNameCache = 1;    // convert each engine name to text once per save
    volatile LONG saveReserve = 1;      // size the output buffer up front
    volatile LONG saveParallel = 1;     // write the records of a save on several threads (2 or more = that many helpers)
    volatile LONG saveReuse = 1;        // records that did not change since the last save get the bytes they got then
    volatile LONG saveKeepBuffers = 1;  // with SaveReserve: the buffers the save is written into piece by piece are kept between saves
    volatile LONG saveGather = 1;       // the objects of a save are turned into bytes on several threads (2 = only compare)
    volatile LONG autosaveMode = 1;     // automatic saves: 0 when the game wants, 1 when a long frame does not show, 2 none
    volatile LONG autosaveTimer = 1, autosaveFight = 1, autosaveDialogue = 1;  // 0 = this trigger is dropped, in every mode
    volatile LONG autosaveMaxWait = 300;  // seconds until a waiting save is made in any case (0 = no limit)
    volatile LONG autosaveNet = 1;      // modes 1 and 2: a save when the window is left, if the last one is old
    volatile LONG autosaveInMenus = 0;  // a waiting save may also be made while a menu is open
#ifdef LPF_RIG
    volatile LONG testMenuDelay = 2, testUnfocused = 0, testNetAge = 120, testFight = 0, testFail = 0;
#endif
    volatile LONG saveQuietFinish = 1;  // big blocks of memory go back to Windows on a thread of ours
    volatile LONG saveWarmup = 1;       // with SaveReuse: the records are made ready for the first save after a load
    volatile LONG navmeshLinks = 1;     // link streamed navmesh tiles through lists of their border edges
    volatile LONG navmeshSpread = 1;    // attach a streamed piece of navmesh over several frames
    volatile LONG spreadAreaUnload = 1; // the actors of a leaving map cell are ended over several frames
    volatile LONG spreadFish = 1;       // add and remove the fish of a water over many frames
    volatile LONG collisionInSteps = 1; // bodies of big instanced meshes made and removed over several frames
    volatile LONG collisionTreeInSteps = 1;  // changes to the physics' new search tree applied over several physics steps
    volatile LONG loadingInSteps = 1;   // what the loading threads bring is finished over a few frames
    volatile LONG spreadNpcs = 1;       // new NPCs one step at a time
    volatile LONG keepPipelines = 1;    // finished graphics pipelines are never dropped (read at start-up)
    volatile LONG sunShadowCache = 1;   // the sun turns in small steps and keeps its shadow map in between
    volatile LONG calmSkyLight = 1;     // sun and moon are not rebuilt for changes too small to see
    volatile LONG gpuBatching = 1;      // command lists in larger batches, part of the ray tracing work on the compute queue
    volatile LONG keepFrameMemory = 1;  // the renderer's 128 MB scratch block stays instead of going and coming (read at start-up)
    volatile LONG sceneUpload = 1;      // the places of many copies are written for the graphics card by several threads
    volatile LONG keepMemoryPools = 1;  // empty pools of video memory are kept for later instead of freed after 20 frames
    volatile LONG shaderCachePlain = 0; // Windows' shader cache file of this game is not NTFS-compressed (read at start-up)
    volatile LONG skipDraw = 0;         // an object whose pipeline is still being made is left out instead of waited for
    volatile LONG lumenUpload = 1;      // Lumen's table of which copy uses which piece of light cache, written faster
    volatile LONG lumenListRoom = 1;    // Lumen's list of all copies gets its room early instead of moving while the world streams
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
bool InstallAutosaveFix();
bool InstallQuietFree();                   // SaveQuietFinish
bool InstallSaveWarmup();                  // after InstallSaveHooks
bool InstallNavmeshFix();
bool DetachNavmeshPart(void* actor);       // takes some tiles of a leaving actor's navmesh out; true = there are more
bool InstallFishFix();
bool InstallAreaFix();                     // SpreadAreaUnload; after InstallSaveHooks, which its safeguard needs
bool CallBeforeSaves(void (*fn)());        // fn runs first whenever the game begins to save; false = that is not hooked
bool InstallCollisionFix();
bool InstallSearchTreeFix();
bool InstallLoadingFix();
bool InstallNpcFix();
bool InstallPsoFix();
bool InstallShaderCacheFix();
bool InstallSkipDrawFix();
bool InstallGpuFix();
bool InstallSceneUploadFix();
bool InstallSkyLightFix();
bool InstallLumenFix();                    // two independent parts, each logs for itself
bool InstallStreamingCrashGuard();
bool InstallFrameWatch(HMODULE exe);
void EndHitch();                           // starts a new measuring window (benchmark)
void DrainFrameWatch();                    // monitor thread: write what the frame watch recorded

}  // namespace lpf
