// SpreadAreaUnload: areas that stay behind the player leave a few objects at a time.
//
// When a map cell leaves, the engine first unregisters its components, about 1 ms per frame, and then ends all its actors
// (EndPlay) in one frame: 5-10 ms, at the same places in every ride. The engine can end them in portions
// (s.LevelStreamingRouteActorEndPlayForRemoveFromWorldGranularity), with the clock checked after each portion, but the game
// leaves that off. Here the one call that does it gets the portion "one actor". The rest of the engine's loop stays as it is.
//
// Two safeguards, because a cell can now be half ended from one frame to the next:
// 1. Saves. An actor writes its state into the save's records when it ends, and the game does not collect the actors of a leaving
//    cell any more. So before a save begins, a cell that is half ended is ended to the last actor, with the engine's own function.
//    That is the state in which the game leaves a cell when its time for the frame is up, so a save never meets a new one.
// 2. The engine remembers how far it is as a position in the cell's list of actors. Should that list change in between, it starts
//    again at the front; an actor that has ended is not ended twice. (Unreal once had a bug here: actors could be skipped after
//    a garbage collection.)
//
// The navmesh of a cell belongs to one of its actors and goes in one piece with it, up to 8 ms. Its tiles are taken out first, a few
// at a time (DetachNavmeshPart in fix_navmesh.cpp); the actor then finds nothing left to do.
//
// The same setting lets the engine check the clock after every actor of an arriving cell, instead of after ten.
#include "patch.h"
#include <string.h>

namespace lpf {
namespace {
struct Weak { int32_t index, serial; };
using EndFn = void (*)(uint8_t* level, int portion);
using GetFn = uint8_t* (*)(const Weak*);
using MakeFn = void (*)(Weak* out, void* const* object);
EndFn g_end; void (*g_one)(void* actor, int reason); GetFn g_get; MakeFn g_make;

constexpr int kNavCalls = 512;  // most calls for the navmesh of one cell (32,768 tiles; the largest piece has 4,600)
struct Half { Weak level; int num, nav, navCalls; } g_half[4];  // cells that are half ended (the engine removes one at a time): number of actors, the next one to ask for navmesh
int g_halves = 0;
struct Ending { uint8_t* level; Ending* outer; };  // the cells whose actors are being ended right now, innermost first
Ending* g_ending = nullptr;
bool g_installed = false;

int Left(uint8_t* level) { return At<int32_t>(level, 0xA8) - At<int32_t>(level, 0x3D0); }  // actors to go
bool Leaving(uint8_t* level) { return (At<uint8_t>(level, 0x24B) >> 3 & 3) == 2; }
void Forget(int i) { g_half[i] = g_half[--g_halves]; }

int Find(const Weak& level)
{
    int i = 0;
    while (i < g_halves && (g_half[i].level.index != level.index || g_half[i].level.serial != level.serial)) ++i;
    return i;
}

void End(uint8_t* level, int portion)
{
    if (GetCurrentThreadId() != g_gameThread) return g_end(level, portion);
    Ending me = {level, g_ending};
    g_ending = &me;
    g_end(level, portion);
    g_ending = me.outer;
}
bool IsEnding(uint8_t* level)
{
    for (Ending* e = g_ending; e; e = e->outer) if (e->level == level) return true;
    return false;
}

#ifdef LPF_RIG
struct Call {  // test rig: what a leaving cell cost, and its longest single call (navmesh, actor)
    static inline int calls = 0, frames = 0; static inline double all = 0, nav = 0, actor = 0; static inline int64_t last = 0;
    const int64_t t0 = Now(); bool isNav = false; uint8_t* level;
    Call(uint8_t* l) : level(l) { if (TicksToMs(t0 - last) > 1.5) ++frames; }
    ~Call()
    {
        last = Now(); const double ms = TicksToMs(last - t0); double& most = isNav ? nav : actor;
        ++calls; all += ms; if (ms > most) most = ms;
        if (Left(level) > 0) return;
        Log("[areas] an area left: %d actors, %.1f ms in %d calls, about %d frames; longest call: navmesh %.1f, actor %.1f ms", At<int32_t>(level, 0xA8), all, calls, frames, nav, actor);
        calls = frames = 0; all = nav = actor = 0;
    }
};
#endif

// RemoveFromWorld calls this until no actor is left or the time is up.
void HookEnd(uint8_t* level, int portion)
{
    if (GetCurrentThreadId() != g_gameThread) return g_end(level, portion);
    Weak me; void* object = level; g_make(&me, &object);
    const int num = At<int32_t>(level, 0xA8);
    int32_t& next = At<int32_t>(level, 0x3D0);
    int i = Find(me);
    if (i == g_halves) for (int k = g_halves; k-- > 0;) if (!g_get(&g_half[k].level)) Forget(k);  // of a world that is gone
    if (i > g_halves) i = g_halves;
    if (i == g_halves && g_halves == 4) return End(level, 0);  // no room to remember it: all at once
    if (i == g_halves) g_half[g_halves++] = {me, num, next ? num : 0, 0};
    Half& h = g_half[i];
    if (h.num != num) {
        Log("[areas] the list of a leaving area changed (%d actors, now %d): it is gone through again", h.num, num);
        h.num = num; h.nav = 0; next = 0;  // navCalls stays: it is the limit for the whole cell
    }
#ifdef LPF_RIG
    Call call(level);
#endif
    if (g_cfg.spreadAreaUnload && !portion) {
        // The navmesh first, a few tiles per call: its actor would take all of it out at once.
        for (void** actors = At<void**>(level, 0xA0); h.nav < num && h.navCalls < kNavCalls; ++h.nav)
            if (actors[h.nav] && DetachNavmeshPart(actors[h.nav])) {
                ++h.navCalls;
#ifdef LPF_RIG
                call.isNav = true;
#endif
                return;
            }
        portion = 1;
    }
    End(level, portion);
    if (Left(level) <= 0 && (i = Find(me)) < g_halves) Forget(i);  // looked up again: an EndPlay may have made another cell leave
}

// Before a save, on the thread that saves.
void BeforeSave()
{
    if (GetCurrentThreadId() != g_gameThread) return;
    // A save asked for by an EndPlay: the cell of that actor stays as it is, as in the game itself. All others are completed.
    // Every round takes one cell off the list; what an EndPlay in here may add is looked at too, because the list is read afresh.
    for (;;) {
        int i = 0;
        uint8_t* level = nullptr;
        while (i < g_halves && (level = g_get(&g_half[i].level)) && IsEnding(level)) ++i;
        if (i >= g_halves) return;
        const Half h = g_half[i];
        Forget(i);
        if (!level || !Leaving(level)) continue;
        if (h.num != At<int32_t>(level, 0xA8)) At<int32_t>(level, 0x3D0) = 0;  // first, as in the hook: a list that changed is gone through from its start
        if (Left(level) <= 0) continue;
        const int left = Left(level);
        const int64_t t0 = Now();
        const uint8_t was = At<uint8_t>(level, 0x249) & 0x80;
        At<uint8_t>(level, 0x249) |= 0x80;               // "is being taken out right now", as RemoveFromWorld sets it around this
        End(level, 0);
        if (!was) At<uint8_t>(level, 0x249) &= 0x7F;
        Log("[areas] a save begins while an area is leaving: ended its last %d of %d actors first, %.1f ms", left, h.num, TicksToMs(Now() - t0));
    }
}

void Frame()
{
    constexpr const char* kArrive = "s.LevelStreamingRouteActorInitializationGranularity";
    static LONG was = 0; static char before[16] = "10";
    const LONG on = g_cfg.spreadAreaUnload != 0;
    if (!g_installed || on == was) return;
    was = on;  // also if there is no such variable: it is looked for once per change of the setting
    void* c = FindCvar(kArrive);
    if (!c) { Log("[areas] %s does not exist", kArrive); return; }
    char now[16];
    if (on && CvarText(c, now, sizeof now)) lstrcpyA(before, now);
    SetCvar(kArrive, on ? "1" : before);
}
}  // namespace

#ifdef LPF_RIG
int AreaActorsLeft()  // for the test rig: actors to go in cells that are half ended
{
    int n = 0;
    for (int i = 0; i < g_halves; ++i) if (uint8_t* level = g_get(&g_half[i].level)) n += Left(level);
    return n;
}
void EndActorAsLeaving(void* actor) { if (g_one) g_one(actor, 3); }  // for the test rig: what a leaving cell does to each of its actors
#endif

bool InstallAreaFix()
{
    // In RemoveFromWorld: all actors ended? If not: portion (ebx) = the console variable or 0, end, all ended?, clock, again.
    uint8_t* loop = FindCode("area leaves: EndPlay", 0x31DF3A8, "48 8B CE E8 ?? ?? ?? ?? 44 0F B6 7D 40 84 C0 75 5C 38 45 38 74 15 45 84 FF 74 10 38 05 ?? ?? ?? ?? 75 08 "
        "8B 1D ?? ?? ?? ?? EB 02 33 DB 8B D3 48 8B CE E8 ?? ?? ?? ?? 48 8B CE E8 ?? ?? ?? ?? 84 C0 75 2A 48 83 FF FF 74 E4 48 85 FF 0F 84 ?? ?? ?? ?? "
        "48 8D 4D 58 FF 15 ?? ?? ?? ?? 4A 8D 04 27 48 39 45 58 76 C7");
    // The function it calls: actors at level+A0h, their number +A8h, the next one +3D0h; reason 3 = removed from the world.
    uint8_t* end = FindCode("end the actors of a level", 0x2B84290, "48 89 5C 24 08 48 89 74 24 18 57 48 83 EC 20 8B 81 D0 03 00 00 8B FA 48 8B D9 8B F2 3B 81 A8 00 00 00 7D 48 0F 1F 40 00 0F 1F 84 00 00 00 00 00 "
        "48 63 C8 48 8B 83 A0 00 00 00 48 8B 0C C8 48 85 C9 74 0A BA 03 00 00 00 E8 ?? ?? ?? ?? 8B 83 D0 03 00 00 FF C0 89 83 D0 03 00 00 85 F6 7E 05 83 EF 01 74 08 3B 83 A8 00 00 00 7C C4");
    // Ending one actor does nothing if its bit "initialised" (+5Ch, 2) is gone, and takes that bit away for this reason.
    uint8_t* one = FindCode("end an actor", 0x25FF514, "F6 41 5C 02 8B DA 48 8B F9 74 6C 0F B6 41 5D 24 18 3C 10 75 09 48 8B 01 FF 90 80 03 00 00 83 FB 03 75 3B 48 8B CF E8 ?? ?? ?? ?? 80 67 5C FD");
    uint8_t* state = FindCode("state of a level", 0x31D83F2, "48 8B CF E8 ?? ?? ?? ?? 3C 02 75 05 40 B7 01 EB 03 40 32 FF");
    uint8_t* mark = FindCode("a level is taken out", 0x31DF0C3, "80 8E 49 02 00 00 80 48 8B 45 58 88 5D 40");
    uint8_t* get = FindCode("weak reference: get", 0x1660FA0, "44 8B 49 04 45 85 C9 74 48 8B 01 85 C0 78 42 3B 05 ?? ?? ?? ?? 7D 3A 8B C8 0F B7 C0 48 C1 E9 10 48 8D 14 40 48 8B 05 ?? ?? ?? ?? "
        "48 8B 0C C8 4C 8D 04 D1 4D 85 C0 74 19 45 39 48 10 75 13 49 8B 00 48 C1 F8 20 A9 00 00 20 10 75 05 49 8B 40 08 C3");
    uint8_t* make = FindCode("weak reference: make", 0x165F2F0, "40 53 48 83 EC 20 48 8B 12 48 8B D9 48 85 D2 74 1A 8B 52 0C 89 11 48 8D 0D ?? ?? ?? ?? E8 ?? ?? ?? ?? 89 43 04 48 83 C4 20 5B C3 33 C0 48 89 01");
    if (!loop || !end || !one || !state || !mark || !get || !make) return false;
    static const uint8_t kState[] = {0x0F, 0xB6, 0x81, 0x4B, 0x02, 0x00, 0x00, 0xC0, 0xE8, 0x03, 0x24, 0x03, 0xC3};  // (byte at +24Bh) >> 3 & 3
    if (Rip(loop + 50, 1, 5) != end || Rip(end + 72, 1, 5) != one - 0x24 || memcmp(Rip(state + 3, 1, 5), kState, sizeof kState)) { Log("[areas] the calls do not go where expected"); return false; }
    g_end = reinterpret_cast<EndFn>(end); g_get = reinterpret_cast<GetFn>(get); g_make = reinterpret_cast<MakeFn>(make);
    // The safeguard first: without it nothing is spread.
    if (!CallBeforeSaves(BeforeSave)) { Log("[areas] the start of a save is not hooked"); return false; }
    g_one = reinterpret_cast<void (*)(void*, int)>(one - 0x24);
    return AddFrameCallback(Frame) && (g_installed = RedirectCall(loop + 50, reinterpret_cast<void*>(&HookEnd)));
}
}  // namespace lpf
