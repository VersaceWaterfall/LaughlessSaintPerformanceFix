// The hitch log: how long the game thread went without looking at its window messages (it does so once a frame), and how much
// of that time went into saving. With ProfileHitches = 1 the thread's call stack is sampled while a hitch lasts, and the log
// names the engine functions (by RVA) it was in, which is what is needed to find the cause of a hitch that is not a save.
#include "patch.h"
#include <stdio.h>
#include <string.h>

namespace lpf {
namespace {
using PeekFn = BOOL(WINAPI*)(LPMSG, HWND, UINT, UINT, UINT);
PeekFn g_peek;
HANDLE g_mainHandle;
volatile LONG64 g_lastPeek = 0;
int64_t g_lastSaveTicks = 0;  // main thread only

struct Hitch { double ms, saveMs; };
Hitch g_ring[256];
volatile LONG g_head = 0;   // written by the main thread
LONG g_tail = 0;            // read by the monitor thread
LONG g_count = 0, g_big = 0;
double g_worst = 0;
int64_t g_lastSummary = 0;

#ifdef LPF_BENCH
}  // namespace
void BenchTick();
namespace {
#endif
BOOL WINAPI HookPeek(LPMSG msg, HWND wnd, UINT lo, UINT hi, UINT remove)
{
    if (GetCurrentThreadId() == g_gameThread) {
        const int64_t now = Now(), last = g_lastPeek, save = g_stats.ticks;
        const LONG limit = g_cfg.hitchLogMs;
        if (last && limit > 0) {
            const double ms = TicksToMs(now - last);
            if (ms >= limit) {
                const LONG h = g_head;
                g_ring[h & 255] = {ms, TicksToMs(save - g_lastSaveTicks)};
                InterlockedExchange(&g_head, h + 1);
            }
        }
        g_lastSaveTicks = save;
        InterlockedExchange64(&g_lastPeek, now);
        // The engine empties the message queue in a loop; the first call of a frame is the one that comes a while after the last.
        static int64_t cb = 0;
        if ((remove & PM_REMOVE) && TicksToMs(now - cb) > 0.5) { RunFrameCallbacks(); cb = Now(); }  // PM_REMOVE: not the peeks while it waits
#ifdef LPF_BENCH
        BenchTick();
#endif
    }
    return g_peek(msg, wnd, lo, hi, remove);
}

// ---- the sampler (ProfileHitches) ----
constexpr size_t kStackCopy = 96 * 1024;
constexpr int kFrames = 48, kSamples = 400;
uint8_t* g_stack;

// One frame up, from the unwind data every x64 function has. Reads only the copied stack (bounds-checked) and the module's own
// tables, so a stack it does not understand ends the walk instead of crashing (Windows' RtlVirtualUnwind trusts its input).
struct Regs { uint64_t r[16]; uint64_t rip; };  // r[4] = rsp; all in the thread's own addresses
bool Up(Regs& g, uint64_t lo, uint64_t hi)
{
    auto read = [&](uint64_t at, uint64_t& v) {
        if (at < lo || at > hi - 8 || at & 7) return false;
        memcpy(&v, g_stack + (at - lo), 8);
        return true;
    };
    DWORD64 image = 0;
    const RUNTIME_FUNCTION* f = RtlLookupFunctionEntry(g.rip, &image, nullptr);
    if (f) {
        uint32_t inFunc = static_cast<uint32_t>(g.rip - image) - f->BeginAddress;
        for (int chain = 0; chain < 8; ++chain) {
            const uint8_t* u = reinterpret_cast<const uint8_t*>(image + f->UnwindData);
            const int count = u[2], frameReg = u[3] & 15, frameOff = (u[3] >> 4) * 16;
            const auto* code = reinterpret_cast<const uint16_t*>(u + 4);
            bool frameSet = false;  // was the frame register set up yet at this instruction?
            for (int i = 0; i < count; ++i) {
                const int op = code[i] >> 8 & 15, info = code[i] >> 12;
                if (op == 3 && (code[i] & 255) <= inFunc) frameSet = true;
                i += op == 1 ? (info ? 2 : 1) : op == 4 || op == 8 ? 1 : op == 5 || op == 9 ? 2 : 0;
            }
            const uint64_t base = frameReg && frameSet ? g.r[frameReg] - static_cast<uint64_t>(frameOff) : g.r[4];
            for (int i = 0; i < count; ++i) {
                const int op = code[i] >> 8 & 15, info = code[i] >> 12;
                const bool done = (code[i] & 255) <= inFunc;
                switch (op) {
                case 0: if (done) { if (!read(g.r[4], g.r[info])) return false; g.r[4] += 8; } break;
                case 1: {
                    const uint32_t n = info ? code[i + 1] | static_cast<uint32_t>(code[i + 2]) << 16 : code[i + 1] * 8u;
                    if (done) g.r[4] += n;
                    i += info ? 2 : 1; break;
                }
                case 2: if (done) g.r[4] += static_cast<uint64_t>(info) * 8 + 8; break;
                case 3: if (done) g.r[4] = base; break;
                case 4: if (done && !read(base + code[i + 1] * 8ull, g.r[info])) return false; ++i; break;
                case 5: if (done && !read(base + (code[i + 1] | static_cast<uint64_t>(code[i + 2]) << 16), g.r[info])) return false; i += 2; break;
                case 8: ++i; break;
                case 9: i += 2; break;
                case 6: break;
                default: return false;  // interrupt frames
                }
            }
            if (!(u[0] >> 3 & 4)) break;
            f = reinterpret_cast<const RUNTIME_FUNCTION*>(code + ((count + 1) & ~1));
            inFunc = 0xFFFFFFFF;  // the parent's prologue is complete
        }
    }
    if (!read(g.r[4], g.rip)) return false;
    g.r[4] += 8;
    return g.rip != 0;
}

// Copies the thread's stack while it is suspended (nothing here allocates or locks) and walks the copy after it runs again.
int Sample(uint32_t* rva)
{
    alignas(16) CONTEXT c; c.ContextFlags = CONTEXT_CONTROL | CONTEXT_INTEGER;
    if (SuspendThread(g_mainHandle) == static_cast<DWORD>(-1)) return 0;
    SIZE_T got = 0;
    if (GetThreadContext(g_mainHandle, &c)) {
        size_t want = kStackCopy;
        while (want >= 4096 && !ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<void*>(c.Rsp), g_stack, want, &got)) { got = 0; want /= 2; }
    }
    ResumeThread(g_mainHandle);
    if (got < 4096) return 0;
    Regs g = {{c.Rax, c.Rcx, c.Rdx, c.Rbx, c.Rsp, c.Rbp, c.Rsi, c.Rdi, c.R8, c.R9, c.R10, c.R11, c.R12, c.R13, c.R14, c.R15}, c.Rip};
    int n = 0;
    do {
        const uint64_t at = g.rip - reinterpret_cast<uint64_t>(g_sites.base);
        if (at < g_sites.imageSize) {
            DWORD64 image = 0;
            const RUNTIME_FUNCTION* f = RtlLookupFunctionEntry(g.rip, &image, nullptr);
            rva[n++] = f ? f->BeginAddress : static_cast<uint32_t>(at);
        } else rva[n++] = 0xFFFFFFFF;  // another module
    } while (n < kFrames && Up(g, c.Rsp, c.Rsp + got));
    return n;
}

struct Tally { uint32_t rva; int samples, top; };

DWORD WINAPI Sampler(void*)
{
    g_stack = static_cast<uint8_t*>(VirtualAlloc(nullptr, kStackCopy + 4096, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    auto* tally = static_cast<Tally*>(VirtualAlloc(nullptr, sizeof(Tally) * 4096, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    if (!g_stack || !tally) return 0;
    for (;;) {
        Sleep(5);
        const int64_t mark = g_lastPeek;
        const LONG limit = g_cfg.hitchLogMs > 0 ? g_cfg.hitchLogMs : 40;
        if (!mark || TicksToMs(Now() - mark) < limit * 0.6) continue;
        int used = 0, samples = 0;
        while (g_lastPeek == mark && samples < kSamples) {
            uint32_t f[kFrames];
            const int n = Sample(f);
            for (int i = 0; i < n; ++i) {
                bool seen = false;
                for (int j = 0; j < i; ++j) seen |= f[j] == f[i];
                if (seen) continue;
                int k = 0;
                while (k < used && tally[k].rva != f[i]) ++k;
                if (k == used) { if (used == 4096) continue; tally[used++] = {f[i], 0, 0}; }
                ++tally[k].samples;
                tally[k].top += i == 0;
            }
            samples += n > 0;
            Sleep(2);
        }
        if (samples < 5) continue;
        char line[1000]; int len = 0;
        for (int top = 0; top < 40 && len < 940; ++top) {  // inclusive counts: callers first, then where they branch
            int best = -1;
            for (int k = 0; k < used; ++k) if (tally[k].samples > 0 && (best < 0 || tally[k].samples > tally[best].samples)) best = k;
            if (best < 0 || tally[best].samples * 20 < samples) break;
            len += snprintf(line + len, sizeof line - static_cast<size_t>(len), " %X:%d/%d", tally[best].rva, tally[best].samples, tally[best].top);
            tally[best].samples = 0;
        }
        Log("[profile] %d samples of a hitch, function:in it or below/in it itself:%s", samples, line);
    }
}
}  // namespace

bool InstallFrameWatch(HMODULE exe)
{
    auto* base = reinterpret_cast<uint8_t*>(exe);
    const auto* nt = reinterpret_cast<IMAGE_NT_HEADERS64*>(base + *reinterpret_cast<int32_t*>(base + 0x3C));
    const auto& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!dir.VirtualAddress) return false;
    for (auto* d = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>(base + dir.VirtualAddress); d->Name; ++d) {
        if (lstrcmpiA(reinterpret_cast<char*>(base + d->Name), "USER32.dll")) continue;
        auto* names = reinterpret_cast<IMAGE_THUNK_DATA64*>(base + d->OriginalFirstThunk);
        auto* iat = reinterpret_cast<IMAGE_THUNK_DATA64*>(base + d->FirstThunk);
        for (; names->u1.AddressOfData; ++names, ++iat) {
            if (names->u1.Ordinal & IMAGE_ORDINAL_FLAG64) continue;
            if (strcmp(reinterpret_cast<IMAGE_IMPORT_BY_NAME*>(base + names->u1.AddressOfData)->Name, "PeekMessageW")) continue;
            // The loader has bound the exe's imports before any DllMain runs, so this is the real function (or another hook).
            g_peek = reinterpret_cast<PeekFn>(iat->u1.Function);
            if (!g_peek) return false;
            DWORD old;
            if (!VirtualProtect(&iat->u1.Function, 8, PAGE_READWRITE, &old)) return false;
            InterlockedExchange64(reinterpret_cast<volatile LONG64*>(&iat->u1.Function), reinterpret_cast<LONG64>(&HookPeek));
            VirtualProtect(&iat->u1.Function, 8, old, &old);
            if (g_cfg.profileHitches) {
                g_mainHandle = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, g_gameThread);
                if (g_mainHandle) if (HANDLE t = CreateThread(nullptr, 0, Sampler, nullptr, 0, nullptr)) { SetThreadPriority(t, THREAD_PRIORITY_HIGHEST); CloseHandle(t); }
            }
            return true;
        }
    }
    return false;
}

void EndHitch() { InterlockedExchange64(&g_lastPeek, Now()); }

void DrainFrameWatch()
{
    const LONG head = g_head;
    if (head - g_tail > 256) g_tail = head - 256;
    for (; g_tail != head; ++g_tail) {
        const Hitch h = g_ring[g_tail & 255];
        ++g_count;
        if (h.ms >= 100) ++g_big;
        if (h.ms > g_worst) g_worst = h.ms;
        if (h.saveMs >= 1) Log("[hitch] %.0f ms, %.0f ms of it saving", h.ms, h.saveMs);
        else Log("[hitch] %.0f ms", h.ms);
    }
    const int64_t now = Now();
    if (!g_lastSummary) g_lastSummary = now;
    if (TicksToMs(now - g_lastSummary) >= 600000) {
        g_lastSummary = now;
        if (g_count) Log("[hitch] so far: %ld of %ld ms or more, %ld of 100 ms or more, longest %.0f ms (loading screens included)",
                         static_cast<long>(g_count), static_cast<long>(g_cfg.hitchLogMs), static_cast<long>(g_big), g_worst);
    }
}
}  // namespace lpf
