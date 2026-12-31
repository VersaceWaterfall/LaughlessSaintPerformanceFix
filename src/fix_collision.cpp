// Collision of big instanced meshes (woods, rock fields: one mesh with thousands of copies), spread over frames.
//
// What the game does. When a map cell streams in, the engine registers its components a few at a time inside a time limit, but
// the collision bodies of ONE instanced mesh are made in one call: about 5 us of game thread per copy, then as much again in the
// next physics step, which the game thread waits for. When a cell streams out they are taken apart the same way. And while the
// physics keeps its search tree up to date in the background, every change made meanwhile is applied to the finished new tree in
// one go. Three 50-60 ms frames for one field of rocks.
//
// What the fix does.
// 1. Making (CollisionInSteps): the engine's own InitStaticBodies is called for a part of the copies per frame. Until all are
//    made the level is held where it is, in the middle of registering its components: it is not visible yet, its actors have not
//    begun play, and the engine moves on only after the last body. That is the state a level is in anyway while the time limit
//    spreads its registration over frames, so nothing can walk on a cell before its collision is complete, same as without the fix.
//    A cell with copies close to the player, and every load without a time limit (loading screens), is done at once as before.
// 2. Taking apart (same setting): the same for a level that is being removed: it is hidden and its actors have ended play. The
//    bodies are ended and deleted a part per frame before the engine unregisters the components.
#include "patch.h"
#include <string.h>

namespace lpf {
namespace {
constexpr int kMin = 256;            // bodies per frame at least: about 1.3 ms
constexpr double kSpreadMs = 350;    // a big mesh is finished after about this time
constexpr double kNear = 4000;       // cm; copies closer to the player than this: everything at once

struct Transform { double rot[4], pos[4], scale[4]; };
template <class T> struct TArr { T* data; int32_t num, max; };
using Bodies = TArr<uint8_t*>;       // FBodyInstance*
using Transforms = TArr<Transform>;
struct Instances { uint8_t* component; Bodies bodies; };  // what the component keeps: one body per copy, null = scaled to nothing
struct Context { void* world; int64_t start, limit; };    // of an incremental (un)registration; limit -1 = none

// ---- 1 and 2: making and taking apart ----
using InitFn = void (*)(Bodies*, Transforms*, void* setup, uint8_t* component, void* scene, void* source);
using UpdateFn = void (*)(uint8_t* level, int granularity, bool rerun, Context*);
using UnregisterFn = bool (*)(uint8_t* level, int granularity, Context*);
using ClearFn = void (*)(Instances*);
using GrowFn = int (*)(uint32_t size, uint32_t align, int count, void* data, int32_t* num, int32_t* max);
using ControllerFn = uint8_t* (*)(void* context, int index);
using PawnFn = uint8_t* (*)(uint8_t* controller);
InitFn g_init; UpdateFn g_update; ClearFn g_clear; GrowFn g_grow; ControllerFn g_controller; PawnFn g_pawn;
extern "C" UnregisterFn LpfUnregister;
UnregisterFn LpfUnregister;

struct Waiting { Instances* of; uint8_t* level; void* setup; void* scene; Bodies bodies; Transforms at; int64_t due; };
struct Big { Instances* of; uint8_t* level; int left; double lo[3], hi[3]; };  // made while its level streamed in, for part 2
Waiting g_wait[64]; int g_waiting = 0;
Big g_big[2048]; int g_bigs = 0;
SRWLOCK g_lock = SRWLOCK_INIT;       // g_big and g_wait: changed on the game thread; a component may be deleted on another one
uint8_t* g_level = nullptr;          // the level whose components are being registered now
bool g_timed = false;                // ... under a time limit, so that it can be held
int g_making = 0, g_ending = 0;      // bodies that may still be made / ended in this frame
int g_again = 0;                     // asked again in the same frame: somebody waits for the level in a loop, so go on
double g_frameMs = 7;
struct { uint8_t* level; int64_t due; int from; } g_end;
#ifdef LPF_RIG
#define NOTE(...) Log("[collision] " __VA_ARGS__)
#else
#define NOTE(...) ((void)0)
#endif

int Share(int left, int64_t due)     // how many of `left` this frame, to be done at `due`
{
    const double frames = TicksToMs(due - Now()) / g_frameMs;
    const int n = frames < 1 ? left : static_cast<int>(left / frames) + 1;
    return n > kMin ? n : kMin;
}
int64_t Due() { static LARGE_INTEGER f; if (!f.QuadPart) QueryPerformanceFrequency(&f); return Now() + static_cast<int64_t>(f.QuadPart * (kSpreadMs / 1000)); }

const double* Player(void* context)  // where the player's pawn is; null without one
{
    uint8_t* c = g_controller(context, 0);
    uint8_t* p = c ? g_pawn(c) : nullptr;
    uint8_t* root = p ? At<uint8_t*>(p, 0x1B8) : nullptr;
    return root ? &At<double>(root, 0x210) : nullptr;
}

bool Holds(uint8_t* level) { for (int i = 0; i < g_waiting; ++i) if (g_wait[i].level == level) return true; return false; }

void Drop(int i)                     // the lock is held
{
    auto release = reinterpret_cast<void (*)(void*)>(g_sites.free);
    if (g_wait[i].bodies.data) release(g_wait[i].bodies.data);
    if (g_wait[i].at.data) release(g_wait[i].at.data);
    memmove(&g_wait[i], &g_wait[i + 1], sizeof(Waiting) * static_cast<size_t>(--g_waiting - i));
}

// Makes the last n of the waiting bodies (the engine itself goes from the last to the first).
void Make(int i, int n)
{
    Waiting w = g_wait[i];
    if (n > w.bodies.num) n = w.bodies.num;
    const int first = w.bodies.num - n;
    Bodies b = {}; Transforms t = {};
    g_grow(8, 8, n, &b.data, &b.num, &b.max);
    g_grow(sizeof(Transform), 16, n, &t.data, &t.num, &t.max);
    // Only bodies the component still has: something may have taken copies away since.
    const Bodies& have = w.of->bodies;
    int m = 0, j = have.num - 1;
    for (int k = n - 1; k >= 0; --k) {
        uint8_t* body = w.bodies.data[first + k];
        int s = j;
        while (s >= 0 && have.data[s] != body) --s;
        if (s < 0) { for (s = have.num - 1; s > j && have.data[s] != body; --s) {} if (s <= j) continue; }
        j = s - 1;
        b.data[n - 1 - m] = body; t.data[n - 1 - m] = w.at.data[first + k]; ++m;
    }
    if (m < n) {
        memmove(b.data, b.data + (n - m), static_cast<size_t>(m) * sizeof *b.data);
        memmove(t.data, t.data + (n - m), static_cast<size_t>(m) * sizeof *t.data);
        b.num = t.num = m;
    }
    g_wait[i].bodies.num = g_wait[i].at.num = first;
    if (m) g_init(&b, &t, w.setup, w.of->component, w.scene, nullptr);  // takes the two arrays over and frees them
    else { reinterpret_cast<void (*)(void*)>(g_sites.free)(b.data); reinterpret_cast<void (*)(void*)>(g_sites.free)(t.data); }
}

void MakeWaiting(uint8_t* level, bool all)
{
    for (int i = 0; i < g_waiting;) {
        if (g_wait[i].level != level) { ++i; continue; }
        const int left = g_wait[i].bodies.num;
        if (!all && g_making <= 0) { if (++g_again < 50) return; g_making = kMin; }
        const int n = all ? left : left < g_making ? left : g_making;
        Make(i, n);
        g_making -= n;
        if (g_wait[i].bodies.num) return;
        NOTE("made the last of a waiting mesh");
        AcquireSRWLockExclusive(&g_lock); Drop(i); ReleaseSRWLockExclusive(&g_lock);
    }
}

// The engine's InitStaticBodies, called for all copies of one mesh.
void HookInit(Bodies* bodies, Transforms* at, void* setup, uint8_t* component, void* scene, void* source)
{
    const int n = bodies->num;
    if (!g_level || GetCurrentThreadId() != g_gameThread || source || at->num != n || n < 32) return g_init(bodies, at, setup, component, scene, source);
    auto* of = At<Instances*>(component, 0x970);
    if (!of || of->component != component) return g_init(bodies, at, setup, component, scene, source);
    Big big = {of, g_level, n, {1e30, 1e30, 1e30}, {-1e30, -1e30, -1e30}};
    const double* player = g_timed ? Player(component) : nullptr;
    bool close = false;
    for (int i = 0; i < n; ++i) {
        const double* p = at->data[i].pos;
        double d2 = 0;
        for (int a = 0; a < 3; ++a) {
            if (p[a] < big.lo[a]) big.lo[a] = p[a];
            if (p[a] > big.hi[a]) big.hi[a] = p[a];
            if (player) d2 += (p[a] - player[a]) * (p[a] - player[a]);
        }
        close |= player && d2 < kNear * kNear;
    }
    AcquireSRWLockExclusive(&g_lock);
    if (n >= kMin && g_bigs < 2048) g_big[g_bigs++] = big;
    const bool wait = g_timed && !close && n > g_making && g_waiting < 64;
    if (wait) {
        g_wait[g_waiting++] = {of, g_level, setup, scene, *bodies, *at, Due()};
        *bodies = {}; *at = {};
    }
    ReleaseSRWLockExclusive(&g_lock);
    if (n >= kMin) NOTE("%d copies: %s", n, wait ? "spread" : !g_timed ? "at once (no time limit)" : close ? "at once (close)" : "at once");
    if (wait) return;                // the first part is made right after this step of the registration
    g_making -= n;
    g_init(bodies, at, setup, component, scene, source);
}

#ifdef LPF_RIG
struct { uint8_t* level; int64_t start; int levels, calls; double ms, most; } g_held;  // how long levels take from the first component to the last
void Check(uint8_t* level)           // test only: when a level is complete, does every copy have its body in the physics?
{
    int meshes = 0, copies = 0, missing = 0;
    ++g_held.levels; const double ms = TicksToMs(Now() - g_held.start); g_held.ms += ms; if (ms > g_held.most) g_held.most = ms;
    g_held.level = nullptr;
    for (int i = 0; i < g_bigs; ++i) {
        if (g_big[i].level != level) continue;
        ++meshes;
        const Bodies& b = g_big[i].of->bodies;
        for (int k = 0; k < b.num; ++k) if (b.data[k]) { ++copies; missing += !At<void*>(b.data[k], 0x158); }
    }
    if (meshes) Log("[collision] level complete: %d big meshes, %d copies, %d without a body, %d waiting, %.0f ms", meshes, copies, missing, g_waiting, ms);
}
#endif

// AddToWorld calls this in a loop until the level's components are registered or the time is up.
void HookUpdate(uint8_t* level, int granularity, bool rerun, Context* c)
{
#ifdef LPF_RIG
    if (g_held.level != level) { g_held.level = level; g_held.start = Now(); }
#endif
    // The caller's own copy of the time limit; setting it to 0 is "time is up". Checked against the one it passed on.
    int64_t* limit = &At<int64_t>(c, -0x28);
    const bool timed = g_cfg.collisionInSteps && granularity && c->limit != -1 && *limit == c->limit && limit[-1] == c->start;
    if (g_waiting && Holds(level)) {
        MakeWaiting(level, !timed);
        if (Holds(level)) { *limit = 0; return; }
    }
    g_level = level; g_timed = timed;
    g_update(level, granularity, rerun, c);
    g_level = nullptr; g_timed = false;
#ifdef LPF_RIG
    if (At<uint8_t>(level, 0x248) & 2) Check(level);
#endif
    if (g_waiting && Holds(level)) {
        MakeWaiting(level, !timed);
        if (g_making <= 0) *limit = 0;
    }
}

// The bodies of a component go away (its physics state is destroyed): nothing here may keep a pointer to it.
void HookClear(Instances* of)
{
    AcquireSRWLockExclusive(&g_lock);
    for (int i = g_waiting; i-- > 0;) if (g_wait[i].of == of) { NOTE("cancelled with %d copies to go", g_wait[i].bodies.num); Drop(i); }
    for (int i = 0; i < g_bigs; ++i) if (g_big[i].of == of) { g_big[i] = g_big[--g_bigs]; break; }
    ReleaseSRWLockExclusive(&g_lock);
    g_clear(of);
}

// Ends a part of the bodies of a level that is being removed. True = there are more, come back next frame.
bool EndBodies(uint8_t* level)
{
    int left = 0;
    for (int i = 0; i < g_bigs; ++i) {
        Big& b = g_big[i];
        if (b.level != level) continue;
        if (b.left > b.of->bodies.num) b.left = b.of->bodies.num;
        left += b.left;
    }
    if (left <= kMin) return false;  // the engine does the rest
    if (g_end.level != level) {
        g_end = {level, Due(), left};
        if (const double* p = Player(level)) {
            for (int i = 0; i < g_bigs; ++i) {
                const Big& b = g_big[i];
                if (b.level != level) continue;
                double d2 = 0;
                for (int a = 0; a < 3; ++a) { const double d = p[a] < b.lo[a] ? b.lo[a] - p[a] : p[a] > b.hi[a] ? p[a] - b.hi[a] : 0; d2 += d * d; }
                if (d2 < kNear * kNear) g_end.due = 0;
            }
        }
        NOTE("removing a level with %d copies: %s", left, g_end.due ? "spread" : "at once (close)");
    }
    if (!g_end.due) return false;
    const int share = Share(left, g_end.due);
    if (g_ending == -1 || (g_ending == 0 && ++g_again > 50)) g_ending = share;
    for (int i = 0; i < g_bigs && g_ending > 0; ++i) {
        Big& b = g_big[i];
        if (b.level != level) continue;
        for (; b.left > 0 && g_ending > 0; --b.left) {
            uint8_t*& place = b.of->bodies.data[b.left - 1];
            uint8_t* body = place;
            if (!body) continue;
            // The engine's own clearing, for a list of this one body: ends it and deletes it. Null is what a copy without a body has.
            // Deleting them all when the component goes took 6 ms for a field of 15,000. (Room 0: the list itself is not freed.)
            place = nullptr;
            Instances one = {b.of->component, {&body, 1, 0}};
            g_clear(&one);
            --g_ending; --left;
        }
    }
    return left > kMin;
}

// RemoveFromWorld calls this in a loop until it returns true or the time is up. 2 = "time is up" (see the stub below).
extern "C" int LpfHookUnregister(uint8_t* level, int granularity, Context* c)
{
    if (g_cfg.collisionInSteps && granularity && c && c->limit != -1) {
        AcquireSRWLockExclusive(&g_lock);  // the list may be changed by another thread that deletes a component
        const bool more = EndBodies(level);
        ReleaseSRWLockExclusive(&g_lock);
        if (more) return 2;
    }
    if (g_end.level == level) g_end.level = nullptr;
    return LpfUnregister(level, granularity, c);
}
// RemoveFromWorld keeps its time limit in rdi during that loop; 0 is "time is up".
extern "C" void LpfUnregisterStub();
__asm__(".text\n.globl LpfUnregisterStub\n.seh_proc LpfUnregisterStub\nLpfUnregisterStub:\n subq $40, %rsp\n .seh_stackalloc 40\n .seh_endprologue\n"
        " callq LpfHookUnregister\n cmpl $2, %eax\n jne 1f\n xorl %edi, %edi\n xorl %eax, %eax\n1: addq $40, %rsp\n retq\n.seh_endproc\n");

void Frame()
{
    static int64_t last = 0;
    const int64_t now = Now();
    const double ms = TicksToMs(now - last);
    last = now;
    if (ms > 1 && ms < 100) g_frameMs += (ms - g_frameMs) * 0.1;
    g_ending = -1; g_again = 0;
    int most = kMin;
    for (int i = 0, sum = 0; i < g_waiting; ++i) { sum += g_wait[i].bodies.num; const int n = Share(sum, g_wait[i].due); if (n > most) most = n; }
    g_making = most;
}

}  // namespace
#ifdef LPF_RIG
int CollisionWaiting() { int n = 0; for (int i = 0; i < g_waiting; ++i) n += g_wait[i].bodies.num; return n; }  // for the test rig
void* CollisionWaitingComponent() { int k = -1; for (int i = 0; i < g_waiting; ++i) if (k < 0 || g_wait[i].bodies.num > g_wait[k].bodies.num) k = i; return k < 0 ? nullptr : g_wait[k].of->component; }
void CollisionStats()                                                             // and what was counted since the last call
{
    Log("[collision] %d levels made, %.0f ms on average, %.0f at most, %.0f in all | known meshes %d", g_held.levels, g_held.levels ? g_held.ms / g_held.levels : 0, g_held.most, g_held.ms, g_bigs);
    g_held.levels = 0; g_held.ms = g_held.most = 0;
}
int CollisionBiggest(double* lo, double* hi)                                                              // and the bounds of the biggest mesh
{
    int k = -1;
    for (int i = 0; i < g_bigs; ++i) if (k < 0 || g_big[i].of->bodies.num > g_big[k].of->bodies.num) k = i;
    if (k < 0) return 0;
    memcpy(lo, g_big[k].lo, 24); memcpy(hi, g_big[k].hi, 24);
    return g_big[k].of->bodies.num;
}
#endif
namespace {
template <class F> F To(uint8_t* p) { return reinterpret_cast<F>(p); }
}  // namespace

bool InstallCollisionFix()
{
    // Everything this relies on, checked before anything is changed.
    auto find = FindCode;
    uint8_t* init = find("InitStaticBodies call", 0x2B2D92C, "48 8B 45 AF 48 8D 55 D7 4C 8B 0E 48 8D 4D C7 48 89 5C 24 28 4D 8B C7 48 89 44 24 20 E8");
    uint8_t* initFn = find("InitStaticBodies", 0x2DC15CA, "49 8B 06 4D 89 26 0F 95 45 E7 48 89 45 EF 41 8B 46 08 89 45 F7 41 8B 46 0C 4D 89 66 08 89 45 FB 48 8B 06 48 89 45 FF 4C 89 26 8B 46 08 89 45 07 8B 46 0C");
    uint8_t* made = find("CreateActors", 0x2DAA387, "48 83 BB 58 01 00 00 00 0F 84 ?? ?? ?? ?? 33 F6 48 8D 55 DF");
    uint8_t* comp = find("ISM OnDestroyPhysicsState", 0x2B3E6F0, "40 53 48 83 EC 20 48 8B D9 E8 ?? ?? ?? ?? 48 8B 8B 70 09 00 00 E8 ?? ?? ?? ?? 48 8B 03 48 8B CB");
    uint8_t* clear = find("ISM bodies clear", 0x2B2C6E0, "41 56 48 83 EC 30 48 63 41 10 4C 8D 71 08 48 89 5C 24 40 49 8B 1E 48 89 74 24 48 48 8D 34 C3");
    uint8_t* term = find("TermBody call", 0x2B2C710, "48 8B 0B 48 85 C9 74 24 33 D2 E8 ?? ?? ?? ?? 48 8B 3B 48 85 FF 74 15 48 8B CF E8");
    uint8_t* add = find("AddToWorld loop", 0x31C7000, "4C 8D 4C 24 70 45 33 C0 8B D7 48 8B CE E8 ?? ?? ?? ?? F6 86 48 02 00 00 02 75 3C 8B 86 50 03 00 00 2B 86 7C 03 00 00 85 C0 7F 2C 48 8B 44 24 48 48 83 F8 FF 74 CA 48 85 C0 74 1C");
    uint8_t* ctx = find("AddToWorld context", 0x31C6EDF, "48 8D 54 24 40 48 8B C8 E8 ?? ?? ?? ?? 8B 15 ?? ?? ?? ?? 48 8B C8 85 D2 41 0F 48 D5 E8 ?? ?? ?? ?? 4C 8B F8 48 8B 08 48 89 4C 24 70 0F 10 40 08 0F 11 44 24 78");
    uint8_t* rem = find("RemoveFromWorld loop", 0x31DF2A8, "F2 0F 11 74 24 50 66 90 4C 8D 44 24 40 8B D3 48 8B CE E8 ?? ?? ?? ?? 84 C0 75 31 8B 86 00 03 00 00 2B 86 2C 03 00 00 85 C0 7F 7B 48 83 FF FF 74 D7 48 85 FF 74 70");
    uint8_t* grow = find("TArray grow", 0x128E3C0, "48 89 74 24 18 48 89 7C 24 20 41 54 41 56 41 57 48 83 EC 30 48 8B 44 24 70 4D 8B E1 4C 8B 74 24 78 44 8B FA 8B 30 45 8B 16 42 8D 3C 06 89 38");
    uint8_t* pawn = find("GetPlayerPawn", 0x2AB318E, "48 8B 4C 24 40 E8 ?? ?? ?? ?? 48 85 C0 74 16 48 8B C8 E8 ?? ?? ?? ?? 48 89 07 48 8B 5C 24 30");
    uint8_t* loc = find("GetActorLocation", 0x260F199, "48 8B 81 B8 01 00 00 48 85 C0 74 1A 0F 10 80 10 02 00 00 0F 10 88 20 02 00 00");
    const bool spread = init && initFn && made && comp && clear && term && add && ctx && rem && grow && pawn && loc && Rip(init + 28, 1, 5) == initFn - 0x13A && Rip(comp + 21, 1, 5) == clear;

    if (spread) {
        g_grow = To<GrowFn>(grow);
        g_controller = To<ControllerFn>(Rip(pawn + 5, 1, 5)); g_pawn = To<PawnFn>(Rip(pawn + 18, 1, 5));
        g_init = To<InitFn>(Rip(init + 28, 1, 5)); g_update = To<UpdateFn>(Rip(add + 13, 1, 5)); LpfUnregister = To<UnregisterFn>(Rip(rem + 18, 1, 5));
        g_clear = reinterpret_cast<ClearFn>(Detour(clear, 6, reinterpret_cast<void*>(&HookClear)));  // first: it forgets what the others remember
        if (!g_clear || !AddFrameCallback(Frame) || !RedirectCall(init + 28, reinterpret_cast<void*>(&HookInit)) || !RedirectCall(add + 13, reinterpret_cast<void*>(&HookUpdate))
            || !RedirectCall(rem + 18, reinterpret_cast<void*>(&LpfUnregisterStub))) Log("[collision] could not patch the game; the rest of this fix stays off");
    }
    Log("[collision] %s", spread ? "installed" : "NOT installed");
    return spread;
}
}  // namespace lpf
