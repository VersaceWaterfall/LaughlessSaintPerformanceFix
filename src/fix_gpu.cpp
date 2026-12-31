// Less GPU work for the same picture, through switches the engine and the game already have.
//
// SunShadowCache: the game turns the sun a tiny bit every frame and therefore throws the sun's whole shadow map away and draws it
//   again every frame. With this on, the sun turns in steps of 0.05 degrees (the soft edge of its shadows is 1.2 degrees wide) and
//   between two steps the engine only draws the parts of the shadow map in which something moved.
// GpuBatching: hands the command lists of a frame to the GPU in a few batches instead of many small ones, and does two more jobs
//   (tracing Lumen's reflections, building the ray tracing structures) on the GPU's compute queue next to other work, as the game
//   already does for Lumen's other passes. The same work with fewer gaps.
// KeepMemoryPools: memory for buffers, textures and uploads comes in large pools. The game gives a pool back to Windows once it has
//   been empty for 20 frames and often fetches a new one a moment later: about 20 ms for the fetching and 14 ms for the giving back,
//   again and again while travelling. With this on an empty pool stays (for a million frames) and is used again. Only while at
//   least 1 GB of the video memory Windows grants the game is free: closer to the limit empty pools go back as before.
// KeepFrameMemory: the renderer's scratch memory grows by a block of 128 MB when a frame needs a little more, and the block goes back after
//   16 frames without use: about once in 15 seconds of travelling, in turns. With this on a block only goes back after 100,000 frames
//   without use, whatever the video memory. The engine reads this number once, when it makes the cache of these blocks at start-up, so
//   it is put into the code that reads it, and a change in the ini counts from the next start.
// GpuBatching without kept pools makes more long frames than the plain game, so it is only on together with them.
// SmallLookChanges (off by default): the upscaler keeps its history at the resolution of the screen instead of twice that, and the
//   sun's shadow map is a little coarser. Only changes the values that belong to the highest quality in the menu.
//
// A switch is only touched while it has the value the game gives it: any other value, from the menu or from Engine.ini, stays.
#include "patch.h"
#include <dxgi1_4.h>
#include <math.h>
#include <stdio.h>

namespace lpf {
namespace {
struct Swap { volatile LONG* on; const char* name; double game, ours; const char* menu; void* cvar; bool set; };  // menu: the quality group that owns it
Swap g_swaps[] = {
    {&g_cfg.sunShadowCache, "HF.Sky.ForceUncachedSunVSM", 1, 0, nullptr, nullptr, false},
    {&g_cfg.sunShadowCache, "HF.Sky.SunUpdateDegreeThreshold", 0, 0.05, nullptr, nullptr, false},
    {&g_cfg.gpuBatching, "r.RHICmd.ParallelTranslate.BatchSubmissions", 0, 1, nullptr, nullptr, false},
    {&g_cfg.gpuBatching, "r.RHICmd.ParallelTranslate.MaxCommandsPerTranslate", 256, 1024, nullptr, nullptr, false},
    {&g_cfg.gpuBatching, "r.Lumen.Reflections.AsyncCompute", 0, 1, nullptr, nullptr, false},
    {&g_cfg.gpuBatching, "r.RayTracing.AsyncBuild", 0, 1, nullptr, nullptr, false},
    {&g_cfg.smallLookChanges, "r.TSR.History.ScreenPercentage", 200, 100, "sg.AntiAliasingQuality", nullptr, false},
    {&g_cfg.smallLookChanges, "r.Shadow.Virtual.ResolutionLodBiasDirectional", -1.5, -1, "sg.ShadowQuality", nullptr, false},
};

double Value(void* cvar) { return static_cast<double>(reinterpret_cast<float (*)(void*)>(At<void*>(At<void*>(cvar, 0), 0xD0))(cvar)); }  // GetFloat
volatile LONG g_keepPools = 0;          // KeepMemoryPools is on and there is room
IDXGIAdapter* volatile g_adapter;       // the graphics card the engine draws with; it lives as long as the engine

// Is there room for empty pools? Asked once a second. Yes from 2 GB free on, no below 1 GB, and a no holds for a minute: giving pools back
// can free more than 1 GB at once.
void CheckMemory()
{
    static IDXGIAdapter3* card = nullptr; static int64_t last = 0, full = 0; static bool room = false, asked = false;
    if (const int64_t now = Now(); g_adapter && (!last || TicksToMs(now - last) > 1000)) {
        last = now;
        if (!asked) { asked = true; if (FAILED(g_adapter->QueryInterface(__uuidof(IDXGIAdapter3), reinterpret_cast<void**>(&card)))) card = nullptr; }
        DXGI_QUERY_VIDEO_MEMORY_INFO m = {};
        const bool known = card && SUCCEEDED(card->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &m)) && m.Budget;
        const bool was = room;
        room = known && m.CurrentUsage + ((was ? 1ull : 2ull) << 30) < m.Budget && (was || !full || TicksToMs(now - full) > 60000);
        if (was && !room) full = now;
        static bool first = true;
        if (room != was || first) Log("[gpu] video memory: %llu of %llu MB in use, empty pools %s", m.CurrentUsage >> 20, m.Budget >> 20, room ? "can stay" : "go back at once, GpuBatching rests");
        first = false;
    }
    g_keepPools = room && g_cfg.keepMemoryPools;
}

bool Is(double a, double b) { return fabs(a - b) < 1e-4; }

void Set(Swap& s, double value)
{
    wchar_t text[32]; swprintf(text, 32, L"%g", value);
    // With the priority it has now, at least "game setting", so that the menu and the game can still change it afterwards.
    uint32_t now = reinterpret_cast<uint32_t (*)(void*)>(At<void*>(At<void*>(s.cvar, 0), 0x20))(s.cvar) & 0xFF000000;
    const struct { uint32_t flags, tag[2]; } by = {now > 0x02000000 ? now : 0x02000000, {0, 0}};
    reinterpret_cast<void (*)(void*, const wchar_t*, const void*)>(At<void*>(At<void*>(s.cvar, 0), 0xB0))(s.cvar, text, &by);
    Log("[gpu] %s = %g", s.name, Value(s.cvar));
}

void OnFrame()
{
    static bool looked = false;
    if (!looked) {
        looked = true;
        for (Swap& s : g_swaps) if (!(s.cvar = FindCvar(s.name))) Log("[gpu] %s does not exist in this game version", s.name);
    }
    CheckMemory();
    for (Swap& s : g_swaps) {
        const bool on = *s.on && (s.on != &g_cfg.gpuBatching || g_keepPools);
        if (!s.cvar || (!on && !s.set)) continue;
        const double v = Value(s.cvar);
        if (s.set && !Is(v, s.ours)) s.set = false;  // somebody else changed it: that value stands
        if (on && !s.set && Is(v, s.game)) { Set(s, s.ours); s.set = Is(Value(s.cvar), s.ours); if (!s.set) s.cvar = nullptr; }
        else if (!on && s.set) {
            // The menu may have set the same value for a lower quality in the meantime: then it stays.
            void* group = s.menu ? FindCvar(s.menu) : nullptr;
            if (!group || Is(Value(group), 3)) Set(s, s.game);
            s.set = false;
        }
    }
}

// FD3D12PoolAllocator::CleanUpAllocations: once per frame for every allocator, not on the game thread; frees the pools empty for
// `frames` or longer. The engine asks with 20 during the game and with 0 when it shuts an allocator down.
using CleanUpFn = void (*)(void* allocator, uint64_t frames, bool all);
CleanUpFn g_cleanUp;
void CleanUp(void* allocator, uint64_t frames, bool all)
{
    if (!g_adapter) g_adapter = At<IDXGIAdapter*>(At<void*>(At<void*>(allocator, 0xA8), 0x10), 0x228);  // device, engine adapter, Windows' adapter
    g_cleanUp(allocator, g_keepPools && frames == 20 ? 1000000 : frames, all);
}

void KeepFrameMemory()
{
    // The start values of the cache: four settings are read one after the other, the last one is the number of frames (+14h).
    uint8_t* fn = FindCode("scratch memory cache", 0x3EA1AF0, "8B 05 ?? ?? ?? ?? C1 E0 14 48 98 48 89 41 08 8B 05 ?? ?? ?? ?? 89 41 1C 8B 05 ?? ?? ?? ?? 89 41 18 "
        "8B 05 ?? ?? ?? ?? 89 41 14 48 8B C1 48 C7 01 00 00 00 00 66 C7 41 20 01 00 C7 41 10 00 00 01 00 C3");
    static const uint8_t code[9] = {0xC7, 0x41, 0x14, 0xA0, 0x86, 0x01, 0x00, 0x66, 0x90};  // mov dword [rcx+14h],100000; nop
    Log(fn && WriteCode(fn + 0x21, code, sizeof code) ? "[gpu] installed: KeepFrameMemory, scratch blocks stay for 100000 frames" : "[gpu] KeepFrameMemory NOT installed");
}
}  // namespace

bool InstallGpuFix()
{
    if (g_cfg.keepFrameMemory) KeepFrameMemory();  // independent of the rest
    // All or nothing: see GpuBatching. The first pattern holds the offsets of device, adapter and frame fence, the second the one of Windows' adapter.
    uint8_t* fn = FindCode("video memory clean-up", 0x4457B90, "48 8B C4 48 89 50 10 53 48 83 EC 50 48 89 68 18 48 8D 59 28 48 89 70 F0 48 8B F1 48 89 78 E8 48 8B CB 4C 89 60 E0 45 0F B6 E0 "
        "4C 89 68 D8 4C 89 70 D0 4C 89 78 C8 FF 15 ?? ?? ?? ?? 48 8B 86 A8 00 00 00 33 ED 45 33 ED 4C 8B 48 10 4D 8B B1 40 05 00 00");
    uint8_t* info = FindCode("video memory budget", 0x4430470, "48 89 5C 24 10 48 89 74 24 18 57 48 83 EC 20 48 8B 81 40 05 00 00 33 F6 48 8B F9 48 85 C0 74 0B 8B 40 58 90 FF C0 48 63 C8 EB 03 48 8B CE "
        "48 8D 9F 60 07 00 00 48 39 8F A0 07 00 00 0F 84 A8 00 00 00 48 89 8F A0 07 00 00 48 8B D3 48 8B 8F 28 02 00 00 E8 ?? ?? ?? ?? 85 C0");
    if (!fn || !info || !(g_cleanUp = reinterpret_cast<CleanUpFn>(Detour(fn, 12, reinterpret_cast<void*>(CleanUp)))) || !AddFrameCallback(OnFrame)) return false;
    Log("[gpu] installed: SunShadowCache %ld, GpuBatching %ld, KeepMemoryPools %ld, SmallLookChanges %ld", g_cfg.sunShadowCache, g_cfg.gpuBatching, g_cfg.keepMemoryPools, g_cfg.smallLookChanges);
    return true;
}
}  // namespace lpf
