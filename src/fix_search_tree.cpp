// The search tree of the physics (CollisionTreeInSteps).
//
// What the game does. The physics finds things in the world through a search tree that is made anew all the time, on a background
// thread, about 1 ms of it per frame: one tree takes a second or more. Every body that comes, goes or moves meanwhile is put in a
// queue. When the new tree is finished, the whole queue is applied to it in one physics step, 5 us per change, and the game thread
// waits for that step. While map cells stream in, that is 1000-2000 changes: 5-8 ms in one frame.
//
// What the fix does. The queue is applied to the finished new tree a part per physics step, at least 256 changes, 40 steps at most.
// The old tree, which always gets every change at once, stays in use until the new one has them all, so nothing is ever missing.
#include "patch.h"

namespace lpf {
namespace {
constexpr int kMin = 256;            // changes per physics step at least: about 1.3 ms
template <class T> struct TArr { T* data; int32_t num, max; };
template <class F> F To(uint8_t* p) { return reinterpret_cast<F>(p); }
#ifdef LPF_RIG
volatile LONG g_swaps, g_parts, g_mostChanges, g_mostUs, g_partUs;
void Report()
{
    static int64_t last = 0;
    const int64_t now = Now();
    if (last && TicksToMs(now - last) < 5000) return;
    last = now;
    const LONG swaps = InterlockedExchange(&g_swaps, 0), parts = InterlockedExchange(&g_parts, 0), most = InterlockedExchange(&g_mostChanges, 0);
    const LONG us = InterlockedExchange(&g_mostUs, 0), part = InterlockedExchange(&g_partUs, 0);
    if (swaps) Log("[tree] CollisionTreeInSteps %ld: %ld new trees, most changes at once %ld, longest %.2f ms; %ld parts before, longest %.2f ms", g_cfg.collisionTreeInSteps, swaps, most, us / 1000.0, parts, part / 1000.0);
}
#endif

// Offsets in Chaos' FPBDRigidsEvolutionBase. The queue: array of changes (0x50 bytes each: +10 index of the particle) and, at +10,
// a table particle -> place in the array, so that a second change of the same particle replaces the first.
using TreeFn = void (*)(uint8_t* evolution, bool block);
using FlushFn = void (*)(uint8_t** evolution);
using ResetFn = void (*)(uint8_t* queue);
using WaitAllFn = void (*)(uint8_t* tasks);
using WaitFn = void (*)(void* task);
using GoneFn = void (*)(uint8_t* evolution);
using ShrinkFn = void (*)(uint32_t size, uint32_t align, void* array, int num, int32_t* max);
TreeFn g_tree; FlushFn g_flush; ResetFn g_reset; WaitAllFn g_waitAll; WaitFn g_waitTask; GoneFn g_gone; ShrinkFn g_shrink;
struct Change { uint8_t a[0x10]; int32_t id; uint8_t b[0x3C]; };
struct Place { int32_t at; bool used; };
struct Queue { TArr<Change> changes; TArr<Place> places; };

struct Progress { uint8_t* volatile evolution; int done, steps; bool part; Change* data; } g_progress[8];
Progress* ProgressOf(uint8_t* evolution)  // one per physics world; each is stepped by one thread at a time
{
    for (auto& p : g_progress) if (p.evolution == evolution) return &p;
    for (auto& p : g_progress)
        if (!p.evolution && !InterlockedCompareExchangePointer(reinterpret_cast<void* volatile*>(&p.evolution), evolution, nullptr)) return &p;
    return nullptr;
}

// The engine's flush of the queue into the new tree, on the part of the queue that is still to do.
void HookFlush(uint8_t** evolution)
{
    Progress* p = ProgressOf(*evolution);
    if (p && !p->part && p->done) {
        auto& q = At<Queue>(*evolution, 0x3C0);
        p->data = q.changes.data;
        q.changes.data += p->done; q.changes.num -= p->done;
    }
#ifdef LPF_RIG
    const int n = At<Queue>(*evolution, 0x3C0).changes.num; const int64_t t0 = Now(); const bool last = !p || !p->part;
    g_flush(evolution);
    const LONG us = static_cast<LONG>(TicksToMs(Now() - t0) * 1000);
    if (last) { InterlockedIncrement(&g_swaps); if (n > g_mostChanges) g_mostChanges = n; if (us > g_mostUs) g_mostUs = us; }
    else if (us > g_partUs) g_partUs = us;
#else
    g_flush(evolution);
#endif
}
// Its last act is to empty the queue. After a part: not yet. At the end: the whole array again first.
void HookReset(uint8_t* queue)
{
    Progress* p = ProgressOf(queue - 0x3C0);
    if (p && p->part) return;
    if (p && p->data) { reinterpret_cast<Queue*>(queue)->changes.data = p->data; p->data = nullptr; }
    if (p) p->done = p->steps = 0;
    g_reset(queue);
}

// The physics world is destroyed: its place is free again.
void HookGone(uint8_t* e)
{
    g_gone(e);
    for (auto& p : g_progress) if (p.evolution == e) { p.done = p.steps = 0; p.data = nullptr; InterlockedExchangePointer(reinterpret_cast<void* volatile*>(&p.evolution), nullptr); }
}

// Once per physics step: puts the new tree to use when it is finished, otherwise only updates the one in use.
void HookTree(uint8_t* e, bool block)
{
    Progress* p = ProgressOf(e);
    uint8_t* task = At<uint8_t*>(e, 0x4A0);
    auto& q = At<Queue>(e, 0x3C0);
    if (!p || !g_cfg.collisionTreeInSteps || block || !task || !At<volatile uint8_t>(task, 0xB8) || At<uint8_t>(e, 0x4D0) || !At<uint8_t>(At<uint8_t*>(e, 0x2E0), 0x11))
        return g_tree(e, block);
    // The new tree is finished. With 40 or more moving bodies this step's own changes are written to the queue by tasks started
    // earlier in the step. In every run the game had already waited for them here (+3F8 empty), but its own flush does not rely
    // on that, so neither does this.
    if (At<void*>(e, 0x3F8)) {
        g_waitAll(e + 0x3E0);
    }
    // Few changes left, or 40 steps used up: go on as the game does.
    const int left = q.changes.num - p->done, steps = 40 - p->steps, n = steps > 0 && left / steps > kMin ? left / steps : kMin;
    if (steps <= 0 || left <= n + kMin / 2) return g_tree(e, block);
    if (void* t = At<void*>(e, 0x3F0)) g_waitTask(t);  // a flush the engine started itself
    Change* data = q.changes.data; const int num = q.changes.num;
    auto& released = At<int32_t>(e, 0x368);  // particle numbers free for reuse once the new tree has every change: not yet
    const int wasReleased = released;
    q.changes.data = data + p->done; q.changes.num = n; released = 0;
    p->part = true; g_flush(&e); p->part = false;
    q.changes.data = data; q.changes.num = num; released = wasReleased;
    // What was applied is taken out of the table, so that a later change of the same particle is queued anew behind the rest.
    for (int i = p->done; i < p->done + n; ++i) {
        const int id = data[i].id;
        if (id >= 0 && id < q.places.num && q.places.data[id].used && q.places.data[id].at == i) q.places.data[id].used = false;
    }
    p->done += n; ++p->steps;
#ifdef LPF_RIG
    InterlockedIncrement(&g_parts);
#endif
    // The engine's own way of saying "do not swap now": it then only updates the tree in use.
    At<uint8_t>(e, 0x4D0) = 1;
    g_tree(e, block);
    At<uint8_t>(e, 0x4D0) = 0;
}

// The list gives memory back when it is half empty instead of after every 200 entries (each time a copy of the whole list).
void HookShrink(uint32_t size, uint32_t align, void* array, int num, int32_t* max)
{
    if (g_cfg.collisionTreeInSteps && num > *max / 2) return;
    g_shrink(size, align, array, num, max);
}
}  // namespace

bool InstallSearchTreeFix()
{
    // Everything this relies on, checked before anything is changed.
    auto find = FindCode;
    uint8_t* tree = find("ComputeIntermediateSpatialAcceleration", 0x1F4A2C0, "48 8B C4 55 48 8B EC 48 81 EC 80 00 00 00 48 89 58 18 48 89 70 F0 48 89 78 E8 48 8B F9");
    uint8_t* done = find("search tree finished", 0x1F4A3E4, "48 8B 87 A0 04 00 00 48 85 C0 74 17 0F B6 80 B8 00 00 00 90 84 C0 0F 84 ?? ?? ?? ?? 48 8D 9F F0 03 00 00 80 BF D0 04 00 00 00 0F 85 ?? ?? ?? ?? 40 32 F6 48 83 BF A0 04 00 00 00 0F 84 ?? ?? ?? ?? 48 8B 87 E0 02 00 00 40 38 70 11");
    uint8_t* old = find("search tree in use", 0x1F4A6C2, "48 8B CF E8 ?? ?? ?? ?? 48 8B 0B 48 85 C9 74 05 E8");
    uint8_t* tasks = find("search tree, step tasks", 0x1F4A480, "48 8D 8F E0 03 00 00 E8 ?? ?? ?? ?? 48 8D 8F 88 03 00 00 E8 ?? ?? ?? ?? 48 8B 8F F0 03 00 00");
    uint8_t* waitAll = find("wait for step tasks", 0x1F65760, "40 55 53 56 41 54 41 56 48 8B EC 48 83 EC 60 48 8B 41 18 48 8D 71 18");
    uint8_t* flush = find("search tree flush", 0x1F40740, "4C 8B DC 49 89 4B 08 55 41 56 49 8D 6B A1 48 81 EC D8 00 00 00 48 8B 01 4C 8B F1 49 89 5B E8 49 89 73 E0 49 89 7B D8 4D 89 7B C0 4C 8B B8 C0 03 00 00 48 63 80 C8 03 00 00 4C 89 7D 7F 48 8D 04 80 48 C1 E0 04");
    uint8_t* ids = find("search tree flush, particle", 0x1F40799, "49 8D 7F 40 4D 89 6B C8 80 7F 08 00 4D 8B 2E 4D 8B A5 E0 02 00 00 0F 85 ?? ?? ?? ?? 83 3D ?? ?? ?? ?? 00 74 13");
    uint8_t* rel = find("search tree flush, end", 0x1F40C93, "49 8B 06 48 8B B0 60 03 00 00 48 63 80 68 03 00 00 4C 8D 3C 86 49 3B F7 74 4A");
    uint8_t* reset = find("search tree queue reset", 0x1F40D54, "48 81 C1 C0 03 00 00 E8 ?? ?? ?? ?? 49 8B 06 48 8B 88 E0 02 00 00 8B 80 80 03 00 00 89 41 08");
    uint8_t* place = find("search tree queue table", 0x1CC8E67, "48 8D 79 18 4C 8B F1 85 D2 78 3A 3B 1F 7D 36 48 8B 41 10 48 8B EB 80 7C D8 04 00 48 8D 0C D8 74 27 48 85 C9 74 22 48 63 01 48 8D 04 80 48 C1 E0 04");
    uint8_t* put = find("search tree queue add", 0x1F445CC, "48 8B 8E 80 00 00 00 42 8B 14 B9 48 8D 4D D7 89 55 07");
    uint8_t* shrink = find("search tree list shrink", 0x1F4E3C0, "FF 4F 08 48 8D 47 0C 44 8B 4F 08 4C 8B C7 BA 08 00 00 00 48 89 44 24 20 B9 50 00 00 00 E8");
    uint8_t* gone = find("physics world destructor", 0x1F3E333, "48 8B CF E8 ?? ?? ?? ?? 48 8B 8F C0 04 00 00 48 85 C9 74 05 E8 ?? ?? ?? ?? 48 8B 8F B8 04 00 00");
    if (!gone || !tree || !done || !old || !tasks || !waitAll || Rip(tasks + 7, 1, 5) != waitAll || !flush || !ids || !rel || !reset || !place || !put || !shrink) return false;
    g_waitAll = To<WaitAllFn>(waitAll); g_waitTask = To<WaitFn>(Rip(old + 16, 1, 5)); g_reset = To<ResetFn>(Rip(reset + 7, 1, 5)); g_shrink = To<ShrinkFn>(Rip(shrink + 29, 1, 5));
    g_gone = To<GoneFn>(Rip(gone + 3, 1, 5));
    // HookTree last: without it the others only pass on.
    g_flush = reinterpret_cast<FlushFn>(Detour(flush, 7, reinterpret_cast<void*>(&HookFlush)));
    if (!g_flush || !RedirectCall(gone + 3, reinterpret_cast<void*>(&HookGone)) || !RedirectCall(reset + 7, reinterpret_cast<void*>(&HookReset)) || !RedirectCall(shrink + 29, reinterpret_cast<void*>(&HookShrink))) return false;
    g_tree = reinterpret_cast<TreeFn>(Detour(tree, 7, reinterpret_cast<void*>(&HookTree)));
    if (!g_tree) return false;
#ifdef LPF_RIG
    AddFrameCallback(Report);
#endif
    Log("[tree] installed: CollisionTreeInSteps %ld", g_cfg.collisionTreeInSteps);
    return true;
}
}  // namespace lpf
