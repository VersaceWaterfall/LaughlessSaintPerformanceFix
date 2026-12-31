// SaveWarmup: the first save after loading a game is as short as the later ones.
//
// SaveReuse (save_reuse.h) keeps the bytes of every record from one save to the next. The first save finds nothing kept and has to
// make all 15,000+ records anew: 34 ms instead of 4. This makes those bytes beforehand, once a save game has been loaded: between
// two frames, on the game thread, about 1 ms of it per frame for a second or two (WarmRecords in save_parallel.cpp).
//
// It writes no file, makes no save and changes nothing in the game's save object. What it keeps is looked at by the next save the
// way it looks at what an earlier save kept: a record is compared byte for byte before its kept bytes are used.
//
// The game's save subsystem tells when: its Load function (it has the save object afterwards) and its end, when the world goes away.
// Both are entries in its table of virtual functions. The work itself is done right before the main loop looks for the window's
// messages, once a frame. (The engine also looks for messages in the middle of its work and while a film plays; the records may be
// changing there, so the fix's usual callback, which sees those too, is not used.)
#include "save.h"

namespace lpf {
namespace {
using LoadFn = bool (*)(void* subsystem, void* name, int32_t slot);
using EndFn = void (*)(void* subsystem);
using PumpFn = void (*)(bool fromMainLoop);
constexpr uint32_t kVtable = 0x9783D80;
constexpr int kEnd = 0x2B0 / 8, kCollect = 0x2E8 / 8, kLoad = 0x2F8 / 8;
constexpr int kSaveObject = 0x130, kLoadingNow = 0x318, kSettling = 0x369;  // UNarrativeSaveSubsystem; the last: for a moment after a load
constexpr double kMs = 1.0;

LoadFn g_loadOrig; EndFn g_endOrig; PumpFn g_pump;
void* g_subsystem = nullptr;  // of the world whose save was loaded last; only touched on the game thread
WarmState g_warm;
bool g_done = false;
int g_frames = 0; double g_ms = 0;

void Restart() { g_warm = WarmState(); g_done = false; g_frames = 0; g_ms = 0; }

bool HookLoad(void* subsystem, void* name, int32_t slot)
{
    const bool main = GetCurrentThreadId() == g_gameThread;
    if (main) g_subsystem = nullptr;  // nothing while it loads
    const bool ok = g_loadOrig(subsystem, name, slot);
    if (main && ok) { g_subsystem = subsystem; Restart(); }
    return ok;
}
void HookEnd(void* subsystem)
{
    if (subsystem == g_subsystem) g_subsystem = nullptr;
    g_endOrig(subsystem);
}

void EachFrame()
{
    if (!g_subsystem) return;
    if (!g_cfg.saveWarmup) { if (g_frames || g_done) Restart(); return; }  // switched on again later: from the start
    if (g_done || At<uint8_t>(g_subsystem, kLoadingNow) || At<uint8_t>(g_subsystem, kSettling)) return;  // the game does not save then either
    void* save = At<void*>(g_subsystem, kSaveObject);
    if (!save) return;
    const int64_t t = Now();
    const WarmResult r = WarmRecords(save, kMs, g_warm);
    if (r == WarmResult::later) return;
    ++g_frames; g_ms += TicksToMs(Now() - t);
    if (r == WarmResult::more) return;
    g_done = true;
    if (r == WarmResult::done) Log("[save] SaveWarmup: %d records made ready for the next save, %d were (%.0f ms in %d frames)", g_warm.made, g_warm.same, g_ms, g_frames);
    else Log("[save] SaveWarmup: stopped after %d records (%s)", g_warm.made, g_warm.why);
}
void HookPump(bool fromMainLoop)
{
    if (GetCurrentThreadId() == g_gameThread) EachFrame();
    g_pump(fromMainLoop);
}
}  // namespace

bool InstallSaveWarmup()
{
    if (!KnownBuild()) return false;  // as SaveReuse
    uint8_t* load = FindCode("save subsystem: Load", 0x5A13210,
        "40 55 53 56 57 41 57 48 8D AC 24 60 FD FF FF 48 81 EC A0 03 00 00 48 8B 05 ?? ?? ?? ?? 48 33 C4 48 89 85 80 02 00 00 45 33 FF 48 89 55 A8 41 8B D8 48 8B F2 48 8B F9");
    uint8_t* loaded = FindCode("save subsystem: loaded", 0x5A14E6A, "48 8B CF C6 87 18 03 00 00 00 C6 87 69 03 00 00 01 E8");
    uint8_t* object = FindCode("save subsystem: save object", 0x5A10110, "48 8B 81 30 01 00 00 48 85 C0 74 0C 48 83 B8 80 01 00 00 00 0F 94 C0 C3");
    uint8_t* end = FindCode("save subsystem: end", 0x5A03860, "48 89 5C 24 08 48 89 74 24 10 57 48 83 EC 30 48 8B D9 E8 ?? ?? ?? ?? 48 8D 8B 18 01 00 00 33 F6");
    uint8_t* pump = FindCode("FEngineLoop::Tick: messages", 0x46B856E, "48 8B 4C 24 60 E8 ?? ?? ?? ?? B1 01 E8 ?? ?? ?? ?? 8B 15");
    if (!load || !loaded || !object || !end || !pump) return false;
    void** vt = reinterpret_cast<void**>(g_sites.base + kVtable);
    if (vt[kLoad] != load || vt[kEnd] != end || vt[kCollect] != g_sites.base + 0x5A3F6A0) { Log("[save] SaveWarmup: the save subsystem is not as expected"); return false; }
    g_loadOrig = reinterpret_cast<LoadFn>(load); g_endOrig = reinterpret_cast<EndFn>(end);
    // The end first: without it nothing may be remembered.
    // (AutosaveMode redirects the same call: whichever comes second calls the first.)
    g_pump = reinterpret_cast<PumpFn>(Rip(pump + 12, 1, 5));
    return RedirectCall(pump + 12, reinterpret_cast<void*>(&HookPump)) && WritePointer(&vt[kEnd], reinterpret_cast<void*>(&HookEnd)) && WritePointer(&vt[kLoad], reinterpret_cast<void*>(&HookLoad));
}
}  // namespace lpf
