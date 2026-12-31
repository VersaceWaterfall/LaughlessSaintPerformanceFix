// SaveQuietFinish: big blocks of memory go back to Windows beside the game instead of in its way.
//
// A quarter of a second after each autosave the game's background task lets go of several copies of the save, about 59 MB each.
// The engine's allocator (FMallocBinned3) gives a block of that size back with VirtualFree while it holds its one lock for big
// blocks, about 75 microseconds per MB, and the game, render and RHI threads wait for that lock: up to 3.9 ms in one frame.
//
// The allocator does this in one function (FCachedOSPageAllocator's Free), at two places: a block above 16 MB goes back at once,
// a smaller one when it falls out of the allocator's cache. Both call the same small function, which only calls
// VirtualFree(block, 0, MEM_RELEASE). Here both calls put the block into a short queue instead, and a thread of ours makes that call.
//
// Why this is safe: when one of the two calls is reached, the allocator has already forgotten the block, so nobody is given it
// again and nobody frees it again. Until our thread has released it, its addresses stay taken in Windows, so Windows cannot hand
// them out either. A block is in the queue or released on the spot, never both. The queue holds at most 64 blocks and 256 MB;
// with it full, or with little memory left, a block is released on the spot as before. The third caller, which empties the cache
// because an allocation has failed, is left alone: there the memory is needed at once. And if the allocator's last attempt to get
// memory from Windows fails while blocks wait, it is made again once they are gone.
#include "patch.h"

namespace lpf {
#ifdef LPF_SELFTEST
bool QuietFreeIdle();
void HoldQuietFree(bool hold);
#endif
namespace {
using ReleaseFn = void (*)(void* block, size_t size);
using GetFn = void* (*)(size_t size);
constexpr LONG kSlots = 64;
constexpr size_t kLeast = 1 << 20, kStep = 1 << 20;     // smaller blocks: not worth a thread switch
constexpr LONG64 kMost = 256ll << 20;
constexpr uint64_t kLeftOver = 2ull << 30;              // memory Windows can still give out; below this nothing waits

ReleaseFn g_release; GetFn g_get;
HANDLE g_wake;
struct Block { void* at; size_t size; } g_queue[kSlots];
volatile LONG g_put = 0, g_taken = 0;                   // how many were put in and taken out so far
volatile LONG64 g_waiting = 0;                          // bytes in the queue
volatile LONG g_putting = 0;                            // both calls are made under the allocator's lock; this is for the case that one is not
#ifdef LPF_SELFTEST
volatile LONG g_hold = 0;
#endif

bool MemoryIsShort()
{
    MEMORYSTATUSEX m; m.dwLength = sizeof m;
    return !GlobalMemoryStatusEx(&m) || m.ullAvailPageFile < kLeftOver;
}

// Instead of the release, on whatever thread frees memory, with the allocator's lock held: nothing here allocates or waits.
// (If the process ends in the middle of this, g_putting stays set and every later block is released on the spot.)
void HookRelease(void* block, size_t size)
{
    if (g_cfg.saveQuietFinish && block && size >= kLeast && !InterlockedExchange(&g_putting, 1)) {
        const LONG put = g_put;
        const bool room = put - g_taken < kSlots && g_waiting + static_cast<LONG64>(size) <= kMost && !MemoryIsShort();
        if (room) {
            g_queue[put & (kSlots - 1)] = {block, size};
            InterlockedExchangeAdd64(&g_waiting, static_cast<LONG64>(size));
            InterlockedExchange(&g_put, put + 1);
        }
        InterlockedExchange(&g_putting, 0);
        if (room) { SetEvent(g_wake); return; }
    }
    g_release(block, size);
}

// The allocator's last attempt. Our thread needs none of its locks, so it can be waited for here; the limit is for the case that
// the process is ending and that thread is gone.
void* HookGet(size_t size)
{
    void* p = g_get(size);
    if (p || g_taken == g_put) return p;
    for (int i = 0; i < 1000 && g_taken != g_put; ++i) Sleep(1);
    return g_get(size);
}

// In steps, because Windows holds a lock of its own on the process's memory during each call.
void Release(const Block& b)
{
    MEMORY_BASIC_INFORMATION m;
    if (VirtualQuery(b.at, &m, sizeof m) && m.AllocationBase == b.at && m.State == MEM_COMMIT && m.RegionSize >= b.size)
        for (size_t at = 0; at < b.size; at += kStep)
            if (!VirtualFree(static_cast<uint8_t*>(b.at) + at, b.size - at < kStep ? b.size - at : kStep, MEM_DECOMMIT)) break;
    g_release(b.at, b.size);
}

DWORD WINAPI Releaser(void*)
{
    for (;;) {
        WaitForSingleObject(g_wake, INFINITE);
#ifdef LPF_SELFTEST
        while (g_hold) Sleep(1);
#endif
#ifdef LPF_RIG
        const int64_t t = Now(); LONG64 bytes = 0; const LONG first = g_taken;
#endif
        while (g_taken != g_put) {
            const Block b = g_queue[g_taken & (kSlots - 1)];
            Release(b);
            InterlockedExchangeAdd64(&g_waiting, -static_cast<LONG64>(b.size));
            InterlockedIncrement(&g_taken);  // only now may the slot be used again
#ifdef LPF_RIG
            bytes += static_cast<LONG64>(b.size);
#endif
        }
#ifdef LPF_RIG
        if (bytes >= 32 << 20) Log("[free] %ld blocks, %.1f MB given back beside the game in %.1f ms", g_taken - first, static_cast<double>(bytes) / 1e6, TicksToMs(Now() - t));
#endif
    }
}
}  // namespace

#ifdef LPF_SELFTEST
bool QuietFreeIdle() { return g_taken == g_put && !g_waiting; }
void HoldQuietFree(bool hold) { InterlockedExchange(&g_hold, hold); }
#endif

bool InstallQuietFree()
{
    // The whole function from its third instruction on: over a quarter of the cache's limit -> release (a jump, at its end);
    // else push out the oldest blocks (a call, size in rdx, block in rcx) and keep this one.
    uint8_t* fn = FindCode("allocator: big blocks", 0x12E3A54,
        "4D 8B F0 41 8B C5 45 8B E1 48 C1 E8 02 4C 8B C2 4C 3B F0 0F 87 C1 00 00 00 48 89 5C 24 50 48 8B 9C 24 80 00 00 00 48 89 74 24 68 "
        "48 8B B4 24 88 00 00 00 48 89 7C 24 28 44 8B 13 48 8B 7C 24 78 45 85 D2 74 62 48 89 6C 24 60 4C 89 7C 24 20 45 3B D4 73 0B "
        "48 8B 0E 49 03 CE 49 3B CD 76 39 48 8B 6F 08 4C 8B 3F 48 29 2E 8B 03 83 E8 01 89 03 74 13 44 8B C0 48 8D 57 10 49 C1 E0 04 "
        "48 8B CF E8 ?? ?? ?? ?? 48 8B D5 49 8B CF E8 ?? ?? ?? ?? 44 8B 13 45 85 D2 75 B7 4C 8B 44 24 58 4C 8B 7C 24 20 48 8B 6C 24 60 "
        "41 8B C2 48 03 C0 4C 89 04 C7 8B 03 48 03 C0 4C 89 74 C7 08 4C 01 36 FF 03 48 8B 5C 24 50 48 8B 7C 24 28 48 8B 74 24 68 "
        "48 83 C4 30 41 5E 41 5D 41 5C C3 49 8B D6 49 8B C8 48 83 C4 30 41 5E 41 5D 41 5C E9 ?? ?? ?? ??");
    // xor edx,edx; mov r8d,8000h (MEM_RELEASE); jmp [VirtualFree]
    uint8_t* release = FindCode("allocator: release", 0x146A620, "33 D2 41 B8 00 80 00 00 48 FF 25 ?? ?? ?? ?? CC");
    // mov rdx,rcx; xor ecx,ecx; mov r8d,3000h (MEM_RESERVE | MEM_COMMIT); jmp [VirtualAlloc]
    uint8_t* get = FindCode("allocator: get", 0x146A600, "48 8B D1 41 B9 04 00 00 00 33 C9 41 B8 00 30 00 00 48 FF 25 ?? ?? ?? ?? CC");
    // Its Allocate: a first attempt; if that fails, the cache is emptied; the last attempt, also for blocks the cache never holds.
    uint8_t* retry = FindCode("allocator: last attempt", 0x12DBDA2,
        "48 8B CD E8 ?? ?? ?? ?? 48 85 C0 75 35 33 FF 48 8B 53 08 48 8B 0B E8 ?? ?? ?? ?? 48 89 3B 48 89 7B 08 48 83 C3 10 48 3B DE 75 E4 "
        "48 8B 44 24 58 89 38 48 8B 44 24 60 48 89 38 48 8B CD E8 ?? ?? ?? ??");
    if (!fn || !release || !get || !retry) return false;
    retry += 0x3D;
    uint8_t *evict = fn + 0x8B, *big = fn + 0xEA;
    if (*evict != 0xE8 || *big != 0xE9 || Rip(evict, 1, 5) != release || Rip(big, 1, 5) != release || *retry != 0xE8 || Rip(retry, 1, 5) != get) { Log("[free] the allocator's code is not as expected"); return false; }
    g_release = reinterpret_cast<ReleaseFn>(release); g_get = reinterpret_cast<GetFn>(get);
    g_wake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    HANDLE t = g_wake ? CreateThread(nullptr, 64 << 10, Releaser, nullptr, STACK_SIZE_PARAM_IS_A_RESERVATION, nullptr) : nullptr;
    if (!t) return false;
    SetThreadPriority(t, THREAD_PRIORITY_BELOW_NORMAL);
    CloseHandle(t);
    if (!RedirectCall(retry, reinterpret_cast<void*>(&HookGet))) return false;
    // Each works without the other.
    const bool one = RedirectCall(big, reinterpret_cast<void*>(&HookRelease)), two = RedirectCall(evict, reinterpret_cast<void*>(&HookRelease));
    return one || two;
}
}  // namespace lpf
