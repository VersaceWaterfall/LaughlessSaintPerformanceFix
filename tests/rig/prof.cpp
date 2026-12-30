// The rig's sampling profiler: stops one thread at a time for some microseconds, copies its stack, and walks the copy after
// the thread runs again. Reads only the copy (bounds-checked) and the modules' own unwind tables.
// Output: profile.bin (records) and profile_meta.txt (threads, modules). Format: see tests/rig/analyse.py.
#include "rig.h"
#include <mmsystem.h>
#include <stdio.h>
#include <stdlib.h>
#include <tlhelp32.h>
using lpf::Log;

namespace rig {
namespace {
constexpr size_t kStack = 96 * 1024;
constexpr int kFrames = 80;
constexpr size_t kBuffer = 1536ull << 20;
struct Thread { HANDLE h; DWORD id; uint8_t every; char name[48]; uint64_t stackBase; uint64_t lastRip, lastRsp, lastHash; };
Thread g_threads[250]; int g_numThreads = 0;
struct Module { uint64_t base; uint32_t size; char path[MAX_PATH]; };
Module g_modules[64]; int g_numModules = 0;   // number 0 is the game
uint8_t* g_buf; size_t g_used = 0, g_committed = 0;
volatile LONG g_on = 0, g_quit = 0, g_onlyStalls = 0;
uint32_t g_period = 1000; int g_workersEvery = 4;
uint8_t* g_stack;
int64_t g_spent = 0, g_samples = 0, g_wall = 0;

struct Record { int64_t qpc; uint32_t frame; uint8_t thread, n; uint16_t flags; uint32_t exact; };  // then n * uint32
static_assert(sizeof(Record) == 24);

// ---- unwinding ----
struct Regs { uint64_t r[16]; uint64_t rip; };  // r[4] = rsp; all in the thread's own addresses
const RUNTIME_FUNCTION* Entry(uint64_t rip, uint64_t& image)
{
    DWORD64 b = 0;
    const RUNTIME_FUNCTION* f = RtlLookupFunctionEntry(rip, &b, nullptr);
    image = b;
    return f;
}
bool Up(Regs& g, uint64_t lo, uint64_t hi, uint64_t& start)
{
    auto read = [&](uint64_t at, uint64_t& v) {
        if (at < lo || at > hi - 8 || at & 7) return false;
        memcpy(&v, g_stack + (at - lo), 8);
        return true;
    };
    uint64_t image = 0;
    const RUNTIME_FUNCTION* f = Entry(g.rip, image);
    start = f ? image + f->BeginAddress : g.rip;
    if (f) {
        uint32_t inFunc = static_cast<uint32_t>(g.rip - image) - f->BeginAddress;
        for (int chain = 0; chain < 8; ++chain) {
            start = image + f->BeginAddress;
            const uint8_t* u = reinterpret_cast<const uint8_t*>(image + f->UnwindData);
            const int count = u[2], frameReg = u[3] & 15, frameOff = (u[3] >> 4) * 16;
            const auto* code = reinterpret_cast<const uint16_t*>(u + 4);
            bool frameSet = false;
            for (int i = 0; i < count; ++i) {
                const int op = code[i] >> 8 & 15, info = code[i] >> 12;
                if (op == 3 && (code[i] & 255) <= inFunc) frameSet = true;
                i += op == 1 ? (info ? 2 : 1) : op == 4 || op == 8 ? 1 : op == 5 || op == 9 ? 2 : 0;
            }
            const uint64_t fb = frameReg && frameSet ? g.r[frameReg] - static_cast<uint64_t>(frameOff) : g.r[4];
            for (int i = 0; i < count; ++i) {
                const int op = code[i] >> 8 & 15, info = code[i] >> 12;
                const bool done = (code[i] & 255) <= inFunc;
                switch (op) {
                case 0: if (done) { if (!read(g.r[4], g.r[info])) return false; g.r[4] += 8; } break;
                case 1: { const uint32_t n = info ? code[i + 1] | static_cast<uint32_t>(code[i + 2]) << 16 : code[i + 1] * 8u; if (done) g.r[4] += n; i += info ? 2 : 1; break; }
                case 2: if (done) g.r[4] += static_cast<uint64_t>(info) * 8 + 8; break;
                case 3: if (done) g.r[4] = fb; break;
                case 4: if (done && !read(fb + code[i + 1] * 8ull, g.r[info])) return false; ++i; break;
                case 5: if (done && !read(fb + (code[i + 1] | static_cast<uint64_t>(code[i + 2]) << 16), g.r[info])) return false; i += 2; break;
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

// The game: RVA. Another module: 0xC0000000 | module << 24 | RVA >> 4. Unknown: 0xFFFFFFFF.
uint32_t Encode(uint64_t at)
{
    for (int i = 0; i < g_numModules; ++i) {
        const uint64_t off = at - g_modules[i].base;
        if (off < g_modules[i].size) return i ? 0xC0000000u | static_cast<uint32_t>(i & 63) << 24 | (static_cast<uint32_t>(off) >> 4 & 0xFFFFFF) : static_cast<uint32_t>(off);
    }
    return 0xFFFFFFFF;
}

void Sample(int idx)
{
    Thread& t = g_threads[idx];
    if (g_used + 4096 > g_committed) {
        if (g_committed + (16u << 20) > kBuffer || !VirtualAlloc(g_buf + g_committed, 16u << 20, MEM_COMMIT, PAGE_READWRITE)) return;
        g_committed += 16u << 20;
    }
    auto* rec = reinterpret_cast<Record*>(g_buf + g_used);
    auto* out = reinterpret_cast<uint32_t*>(rec + 1);
    alignas(16) CONTEXT c; c.ContextFlags = CONTEXT_CONTROL | CONTEXT_INTEGER;
    if (SuspendThread(t.h) == static_cast<DWORD>(-1)) return;
    // Nothing between here and ResumeThread may allocate or take a lock.
    SIZE_T got = 0; bool same = false;
    const uint32_t frame = static_cast<uint32_t>(g_frame);
    LARGE_INTEGER now; QueryPerformanceCounter(&now);
    if (GetThreadContext(t.h, &c)) {
        size_t want = t.stackBase > c.Rsp ? static_cast<size_t>(t.stackBase - c.Rsp) : 0;
        if (want > kStack) want = kStack;
        const size_t head = want < 768 ? want : 768;
        if (head >= 16 && ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<void*>(c.Rsp), g_stack, head, &got)) {
            uint64_t h = 1469598103934665603ull;
            for (size_t i = 0; i + 8 <= head; i += 8) h = (h ^ *reinterpret_cast<uint64_t*>(g_stack + i)) * 1099511628211ull;
            same = c.Rip == t.lastRip && c.Rsp == t.lastRsp && h == t.lastHash;
            t.lastRip = c.Rip; t.lastRsp = c.Rsp; t.lastHash = h;
            if (!same && want > head) { SIZE_T more = 0; if (ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<void*>(c.Rsp + head), g_stack + head, want - head, &more)) got += more; }
        }
    }
    ResumeThread(t.h);
    if (got < 16) return;
    rec->qpc = now.QuadPart; rec->frame = frame; rec->thread = static_cast<uint8_t>(idx); rec->n = 0; rec->flags = same; rec->exact = Encode(c.Rip);
    if (!same) {
        Regs g = {{c.Rax, c.Rcx, c.Rdx, c.Rbx, c.Rsp, c.Rbp, c.Rsi, c.Rdi, c.R8, c.R9, c.R10, c.R11, c.R12, c.R13, c.R14, c.R15}, c.Rip};
        int n = 0; uint64_t start;
        for (;;) {
            const uint64_t rip = g.rip;
            const bool more = Up(g, c.Rsp, c.Rsp + got, start);
            const uint32_t e = Encode(start);
            out[n++] = e == 0xFFFFFFFF ? Encode(rip) : e;
            if (!more || n >= kFrames) break;
        }
        rec->n = static_cast<uint8_t>(n);
    }
    g_used += sizeof(Record) + rec->n * 4u;
    ++g_samples;
}

void FindThreads()
{
    using DescFn = HRESULT(WINAPI*)(HANDLE, PWSTR*);
    using InfoFn = LONG(NTAPI*)(HANDLE, int, void*, ULONG, ULONG*);
    static auto desc = reinterpret_cast<DescFn>(GetProcAddress(GetModuleHandleW(L"kernelbase.dll"), "GetThreadDescription"));
    static auto info = reinterpret_cast<InfoFn>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQueryInformationThread"));
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    THREADENTRY32 e = {}; e.dwSize = sizeof e;
    int others = 0;
    for (BOOL ok = Thread32First(snap, &e); ok && g_numThreads < 250; ok = Thread32Next(snap, &e)) {
        if (e.th32OwnerProcessID != GetCurrentProcessId()) continue;
        bool known = false; for (int i = 0; i < g_numThreads; ++i) known |= g_threads[i].id == e.th32ThreadID;
        if (known) continue;
        HANDLE h = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, e.th32ThreadID);
        if (!h) continue;
        char name[48] = "";
        PWSTR w = nullptr;
        if (desc && SUCCEEDED(desc(h, &w)) && w) { WideCharToMultiByte(CP_UTF8, 0, w, -1, name, sizeof name, nullptr, nullptr); LocalFree(w); }
        if (e.th32ThreadID == lpf::g_gameThread) strcpy(name, "GameThread");
        int every = 0;
        if (!strcmp(name, "GameThread") || (strstr(name, "RenderThread") && !strstr(name, "Audio")) || strstr(name, "RHIThread") || strstr(name, "RHISubmission")) every = 1;
        else if (strstr(name, "Worker") || strstr(name, "TaskGraph") || strstr(name, "AsyncLoading") || strstr(name, "IoDispatcher") || strstr(name, "RHIInterrupt") || strstr(name, "LPF save helper")) every = 2;
        if (!every && g_onlyStalls) every = 3;
        if (!every) { CloseHandle(h); ++others; continue; }
        Thread& t = g_threads[g_numThreads]; t = {};
        t.h = h; t.id = e.th32ThreadID; t.every = static_cast<uint8_t>(every); strcpy(t.name, name);
        struct { LONG status; void* teb; void* a; void* b; void* m; LONG p, bp; } basic = {}; ULONG len;
        if (info && info(h, 0, &basic, sizeof basic, &len) >= 0 && basic.teb) t.stackBase = *reinterpret_cast<uint64_t*>(static_cast<uint8_t*>(basic.teb) + 8);
        if (!t.stackBase) { CloseHandle(h); continue; }
        ++g_numThreads;
    }
    CloseHandle(snap);
    snap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE, 0);
    MODULEENTRY32W m = {}; m.dwSize = sizeof m;
    for (BOOL ok = Module32FirstW(snap, &m); ok && g_numModules < 63; ok = Module32NextW(snap, &m)) {
        const uint64_t b = reinterpret_cast<uint64_t>(m.modBaseAddr);
        bool known = false; for (int i = 0; i < g_numModules; ++i) known |= g_modules[i].base == b;
        // the ones worth a name: the game, the system core, graphics
        if (known || (g_numModules && g_numModules >= 40 && !wcsstr(m.szExePath, L"nv") && !wcsstr(m.szExePath, L"D3D") && !wcsstr(m.szExePath, L"d3d"))) continue;
        Module& x = g_modules[g_numModules++];
        x.base = b; x.size = m.modBaseSize; WideCharToMultiByte(CP_UTF8, 0, m.szExePath, -1, x.path, MAX_PATH, nullptr, nullptr);
    }
    CloseHandle(snap);
    Log("[profile] %d threads sampled, %d others left alone, %d modules, period %u us, workers every %d", g_numThreads, others, g_numModules, g_period, g_workersEvery);
}

DWORD WINAPI Loop(void*)
{
    HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, 2 /* CREATE_WAITABLE_TIMER_HIGH_RESOLUTION */, TIMER_ALL_ACCESS);
    timeBeginPeriod(1);
    int64_t was = 0;
    for (uint32_t tick = 0; !g_quit; ++tick) {
        if (!g_on) { was = 0; Sleep(5); continue; }
        if (timer) { LARGE_INTEGER due; due.QuadPart = -static_cast<int64_t>(g_period) * 10; SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE); WaitForSingleObject(timer, 100); } else Sleep(1);
        if (g_onlyStalls) {  // every thread, but only while a pipeline is stuck
            static bool in = false;
            const bool now = Stalled();
            if (!now) { in = false; continue; }
            if (!in) { in = true; FindThreads(); }
            for (int i = 0; i < g_numThreads && g_on; ++i) if (g_threads[i].id != GetCurrentThreadId()) Sample(i);  // never itself
            continue;
        }
        const int64_t t0 = lpf::Now();
        if (was) g_wall += t0 - was;
        was = t0;
        for (int i = 0; i < g_numThreads && g_on; ++i)
            if (g_threads[i].every == 1 || (g_workersEvery && tick % static_cast<uint32_t>(g_workersEvery) == 0)) Sample(i);
        g_spent += lpf::Now() - t0;
    }
    return 0;
}
}  // namespace

bool ProfilerOn() { return g_on != 0; }
void ProfilerStart(const char* options)
{
    unsigned period = 0; int every = -1;
    char word[16] = "";
    if (!strncmp(options, "stall", 5)) InterlockedExchange(&g_onlyStalls, 1);
    if (sscanf(options, "%15s %u %d", word, &period, &every) >= 2 && period >= 100) g_period = period;
    if (every >= 0) g_workersEvery = every;
    if (!g_buf) {
        g_buf = static_cast<uint8_t*>(VirtualAlloc(nullptr, kBuffer, MEM_RESERVE, PAGE_READWRITE));
        g_stack = static_cast<uint8_t*>(VirtualAlloc(nullptr, kStack + 4096, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
        FindThreads();
        if (HANDLE t = CreateThread(nullptr, 0, Loop, nullptr, 0, nullptr)) { SetThreadPriority(t, THREAD_PRIORITY_TIME_CRITICAL); CloseHandle(t); }
    } else FindThreads();
    InterlockedExchange(&g_on, 1);
}
void ProfilerStop() { InterlockedExchange(&g_on, 0); }
void ProfilerWrite()
{
    if (!g_buf) return;
    ProfilerStop(); InterlockedExchange(&g_quit, 1);
    Sleep(20);
    char p[MAX_PATH];
    snprintf(p, sizeof p, "%s\\profile_meta.txt", g_out);
    if (FILE* f = fopen(p, "wb")) {
        LARGE_INTEGER q; QueryPerformanceFrequency(&q);
        fprintf(f, "freq\t%lld\nperiod_us\t%u\nworkers_every\t%d\n", static_cast<long long>(q.QuadPart), g_period, g_workersEvery);
        for (int i = 0; i < g_numThreads; ++i) fprintf(f, "thread\t%d\t%lu\t%d\t%s\n", i, g_threads[i].id, g_threads[i].every, g_threads[i].name);
        for (int i = 0; i < g_numModules; ++i) fprintf(f, "module\t%d\t%llX\t%X\t%s\n", i, static_cast<unsigned long long>(g_modules[i].base), g_modules[i].size, g_modules[i].path);
        fclose(f);
    }
    snprintf(p, sizeof p, "%s\\profile.bin", g_out);
    HANDLE f = CreateFileA(p, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    for (size_t at = 0; at < g_used;) { DWORD w = 0; const DWORD n = g_used - at > (64u << 20) ? 64u << 20 : static_cast<DWORD>(g_used - at); if (!WriteFile(f, g_buf + at, n, &w, nullptr) || !w) break; at += w; }
    CloseHandle(f);
    Log("[profile] %lld samples, %.1f MB, sampler busy %.1f %% of the time", static_cast<long long>(g_samples), g_used / 1e6, g_wall ? 100.0 * g_spent / g_wall : 0.0);
}
}  // namespace rig
