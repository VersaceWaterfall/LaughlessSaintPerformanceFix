// Test only: times every pipeline creation (the engine functions that call ID3D12Device2::CreatePipelineState), the waits of the draw
// path for a pipeline that is still being made, and once a second the process's memory. Output: pso.csv, psowait.csv, mem.csv, and
// skipped.csv: mesh draws per frame that the engine left out because their pipeline was not ready (r.SkipDrawOnPSOPrecaching).
// While a creation takes longer than 6 ms, Stalled() is true and `profile stall` samples every thread of the process.
#include "rig.h"
#include "../../src/patch.h"
#include <dxgi1_4.h>
#include <psapi.h>
#include <stdio.h>
#include <tlhelp32.h>
namespace rig {
namespace {
struct Create { int64_t a, b; uint64_t key; uint32_t thread, frame; char kind; };
constexpr int kMax = 1 << 17;
Create* g_c; volatile LONG g_n = 0, g_waits = 0;
Create* g_w;
volatile LONG64 g_open[64];   // start times of the creations in progress
using Fn = void* (*)(void*, void*, void*, void*);
Fn g_gfx, g_cs; void* (*g_get)(void*);
// "slow MS": every first creation of a pipeline behaves as if it met a write-back of Windows' shader cache (all wait until the same
// moment), so that one flight shows every pipeline a frame would have to wait for.
volatile LONG g_slow = 0; volatile LONG64 g_until = 0, g_once[1 << 15];
bool First(uint64_t key)
{
    for (uint32_t i = static_cast<uint32_t>(key ^ key >> 32), n = 0; n < 1 << 15; ++n, ++i) {
        const LONG64 was = InterlockedCompareExchange64(&g_once[i & 32767], static_cast<LONG64>(key), 0);
        if (!was) return true;
        if (was == static_cast<LONG64>(key)) return false;
    }
    return false;
}
void SlowDown(uint64_t key)
{
    const bool first = First(key); const LONG ms = g_slow;
    if (!ms || !first) return;
    const int64_t per = 10000;  // QPC runs at 10 MHz here
    int64_t now = lpf::Now(), until = g_until;
    if (now >= until) {  // no write-back running: this one starts one, unless the last ended less than 100 ms ago
        if (now - until < 100 * per) return;
        const int64_t mine = now + ms * per;
        until = InterlockedCompareExchange64(&g_until, mine, until) == until ? mine : g_until;
    }
    while ((now = lpf::Now()) < until) Sleep(static_cast<DWORD>((until - now) / per) + 1);
}
// FMeshDrawCommand::SubmitDrawBegin: false only when it leaves the draw out.
using Begin = bool (*)(void*, void*, void*, void*, void*, void*, bool); Begin g_begin;
volatile LONG g_skipped[1 << 17];
bool SubmitBegin(void* a, void* b, void* c, void* d, void* e, void* f, bool g)
{
    if (g_begin(a, b, c, d, e, f, g)) return true;
    InterlockedIncrement(&g_skipped[g_frame & (kMax - 1)]);
    return false;
}

void* Timed(Fn f, char kind, uint64_t key, void* a, void* b, void* c, void* d)
{
    const int64_t t = lpf::Now(); int slot = -1;
    for (int i = 0; i < 63 && slot < 0; ++i) if (!g_open[i] && !InterlockedCompareExchange64(&g_open[i], t, 0)) slot = i;
    const uint32_t frame = static_cast<uint32_t>(g_frame);
    SlowDown(key);
    void* r = f(a, b, c, d);
    const int64_t e = lpf::Now();
    if (slot >= 0) InterlockedExchange64(&g_open[slot], 0);
    const LONG k = InterlockedIncrement(&g_n) - 1;
    if (k < kMax) g_c[k] = {t, e, key, GetCurrentThreadId(), frame, kind};
    return r;
}
// The probe: up to 64 of the game's compute pipelines, made again and released over and over by a thread of the test (nothing in the game
// uses or waits for them). Its times show when any creation in this process would have had to wait.
struct Known { void* root; void* code; uint64_t size, key; uint32_t node; } g_known[64]; volatile LONG g_numKnown = 0, g_probe = 0, g_probes = 0;
void* volatile g_device; Create* g_p;
volatile LONG64 g_seen[1 << 14];
void Learn(void* holder, void* args)  // only pipelines the game made before and has dropped since: making one again really asks the shader cache
{
    const uint64_t key = ue::At<uint64_t>(args, 0x50); bool again = false;
    for (uint32_t i = static_cast<uint32_t>(key ^ key >> 32), n = 0; n < 1 << 14; ++n, ++i) {
        const LONG64 was = InterlockedCompareExchange64(&g_seen[i & 16383], static_cast<LONG64>(key), 0);
        if (!was) break;
        if (was == static_cast<LONG64>(key)) { again = true; break; }
    }
    if (!again || g_frame < 1200) return;
    for (const Known& k : g_known) if (k.key == key) return;
    const uint64_t size = ue::At<uint64_t>(args, 0x18); void* root = ue::At<void*>(args, 8);
    if (g_numKnown >= 64 || !root || size > 400000 || size < 2000) return;
    const LONG k = InterlockedIncrement(&g_numKnown) - 1;
    if (k >= 64) return;
    void* code = VirtualAlloc(nullptr, size, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    if (!code) return;
    memcpy(code, ue::At<void*>(args, 0x10), size);
    reinterpret_cast<IUnknown*>(root)->AddRef();
    g_known[k].code = code; g_known[k].size = size; g_known[k].key = key; g_known[k].node = ue::At<uint32_t>(args, 0x20);
    InterlockedExchangePointer(&g_known[k].root, root);
    g_device = ue::At<void*>(holder, 0x18);
}
DWORD WINAPI Probe(void*)
{
    const GUID iid = {0x765a30f3, 0xf624, 0x4c6f, {0xa8, 0x28, 0xac, 0xe9, 0x48, 0x62, 0x24, 0x45}};
    struct Desc { void* root; void* code; uint64_t size; uint32_t node; void* blob; uint64_t blobSize; uint32_t flags; };
    int bad = 0;
    for (int i = 0; g_probe; ++i) {
        const Known& w = g_known[i & 63];
        if (!w.root || !g_device) { if (!(i & 63)) Sleep(1); continue; }
        Sleep(2);
        const Desc d = {w.root, w.code, w.size, w.node, nullptr, 0, 0};
        IUnknown* out = nullptr;
        const int64_t t = lpf::Now();
        InterlockedExchange64(&g_open[63], t);
        const HRESULT hr = reinterpret_cast<HRESULT(WINAPI*)(void*, const Desc*, REFIID, void**)>(ue::At<void*>(ue::At<void*>(g_device, 0), 0x58))(g_device, &d, iid, reinterpret_cast<void**>(&out));
        const int64_t e = lpf::Now();
        InterlockedExchange64(&g_open[63], 0);
        if (FAILED(hr)) { if (!bad++) lpf::Log("[probe] creation failed %08lX", static_cast<unsigned long>(hr)); continue; }
        out->Release();
        const LONG k = InterlockedIncrement(&g_probes) - 1;
        if (k < kMax) g_p[k] = {t, e, static_cast<uint64_t>(i & 63), GetCurrentThreadId(), static_cast<uint32_t>(g_frame), 'P'};
    }
    lpf::Log("[probe] %ld creations of %ld pipelines, %d failed", static_cast<long>(g_probes), static_cast<long>(g_numKnown), bad);
    return 0;
}
void* Gfx(void* a, void* b, void* c, void* d) { return Timed(g_gfx, 'G', ue::At<uint64_t>(c, 0x2D0), a, b, c, d); }
void* Cs(void* a, void* b, void* c, void* d) { Learn(b, c); return Timed(g_cs, 'C', ue::At<uint64_t>(c, 0x50), a, b, c, d); }
void* Get(void* p)  // FD3D12PipelineState::GetPipelineState: +28 the async task, +38 state (1 = being made by another thread)
{
    if (!ue::At<void*>(p, 0x28) && ue::At<int>(p, 0x38) != 1) return g_get(p);
    const int64_t t = lpf::Now();
    void* r = g_get(p);
    const int64_t e = lpf::Now();
    if (lpf::TicksToMs(e - t) > 0.2) { const LONG k = InterlockedIncrement(&g_waits) - 1; if (k < kMax) g_w[k] = {t, e, 0, GetCurrentThreadId(), static_cast<uint32_t>(g_frame), 'W'}; }
    return r;
}
// Windows' shader cache (D3DSCache.dll, SQLite): its file calls, timed through its import table. Cache files only.
Create* g_io; volatile LONG g_ios = 0;
void Io(int64_t t, char kind, uint64_t size) { const int64_t e = lpf::Now(); if (kind != 'r' || lpf::TicksToMs(e - t) > 0.5) { const LONG k = InterlockedIncrement(&g_ios) - 1; if (k < kMax) g_io[k] = {t, e, size, GetCurrentThreadId(), static_cast<uint32_t>(g_frame), kind}; } }
BOOL WINAPI Flush(HANDLE h) { const int64_t t = lpf::Now(); const BOOL r = FlushFileBuffers(h); const DWORD e = GetLastError(); Io(t, 'F', 0); SetLastError(e); return r; }
BOOL WINAPI WriteF(HANDLE h, LPCVOID b, DWORD n, LPDWORD w, LPOVERLAPPED o) { const int64_t t = lpf::Now(); const BOOL r = WriteFile(h, b, n, w, o); const DWORD e = GetLastError(); Io(t, 'w', n); SetLastError(e); return r; }
BOOL WINAPI ReadF(HANDLE h, LPVOID b, DWORD n, LPDWORD w, LPOVERLAPPED o) { const int64_t t = lpf::Now(); const BOOL r = ReadFile(h, b, n, w, o); const DWORD e = GetLastError(); Io(t, 'r', n); SetLastError(e); return r; }
int Import(uint8_t* b, const char* name, void* to)
{
    const auto& dir = reinterpret_cast<IMAGE_NT_HEADERS64*>(b + *reinterpret_cast<int32_t*>(b + 0x3C))->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    int n = 0;
    for (auto* d = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>(b + dir.VirtualAddress); d->Name; ++d) {
        auto* names = reinterpret_cast<IMAGE_THUNK_DATA64*>(b + d->OriginalFirstThunk); auto* iat = reinterpret_cast<void**>(b + d->FirstThunk);
        for (; names->u1.AddressOfData; ++names, ++iat)
            if (!(names->u1.Ordinal & IMAGE_ORDINAL_FLAG64) && !strcmp(reinterpret_cast<IMAGE_IMPORT_BY_NAME*>(b + names->u1.AddressOfData)->Name, name)) n += lpf::WritePointer(iat, to);
    }
    return n;
}
void ThreadName(DWORD id, char* out)
{
    static auto desc = reinterpret_cast<HRESULT(WINAPI*)(HANDLE, PWSTR*)>(GetProcAddress(GetModuleHandleW(L"kernelbase.dll"), "GetThreadDescription"));
    *out = 0; PWSTR w = nullptr;
    if (HANDLE h = OpenThread(THREAD_QUERY_LIMITED_INFORMATION, FALSE, id)) { if (desc && SUCCEEDED(desc(h, &w)) && w) { WideCharToMultiByte(CP_UTF8, 0, w, -1, out, 48, nullptr, nullptr); LocalFree(w); } CloseHandle(h); }
    for (char* c = out; *c; ++c) if (*c == ',') *c = ' ';
}
void Drain(FILE* f, Create* v, volatile LONG& n, LONG& done)
{
    static struct { DWORD id; char name[48]; } names[256]; static int count = 0;
    for (; done < n && done < kMax && v[done].b; ++done) {
        const Create& c = v[done]; int i = 0;
        while (i < count && names[i].id != c.thread) ++i;
        if (i == count) { if (count < 255) ++count; else i = 255; names[i].id = c.thread; ThreadName(c.thread, names[i].name); }
        fprintf(f, "%lld,%lld,%.3f,%c,%016llx,%u,%lu,%s\n", static_cast<long long>(c.a), static_cast<long long>(c.b), lpf::TicksToMs(c.b - c.a), c.kind, static_cast<unsigned long long>(c.key), c.frame, static_cast<unsigned long>(c.thread), names[i].name);
    }
    fflush(f);
}
DWORD WINAPI Writer(void*)
{
    char dir[MAX_PATH], p[MAX_PATH + 20];
    GetEnvironmentVariableA("LPF_OUT", dir, sizeof dir);
    auto open = [&](const char* n, const char* head) { snprintf(p, sizeof p, "%s\\%s", dir, n); FILE* f = fopen(p, "wb"); if (f) fputs(head, f); return f; };
    FILE *fc = open("pso.csv", "start,end,ms,kind,key,frame,thread,name\n"), *fw = open("psowait.csv", "start,end,ms,kind,key,frame,thread,name\n"), *fi = open("cacheio.csv", "start,end,ms,kind,key,frame,thread,name\n"), *fp = open("probe.csv", "start,end,ms,kind,key,frame,thread,name\n"), *fm = open("mem.csv", "qpc,frame,commitMB,workingMB,vramMB,sharedMB,created\n");
    FILE* fs = open("skipped.csv", "frame,draws\n");
    if (!fc || !fw || !fm || !fi || !fp || !fs) return 0;
    LONG ds = 0, dc = 0, dw = 0, di = 0, dp = 0; bool cache = false; IDXGIAdapter3* gpu = nullptr;
    for (int tick = 0;; ++tick) {
        Sleep(tick < 20 ? 50 : 500);
        if (tick == 40) {  // the game has its device by now
            IDXGIFactory1* f = nullptr; IDXGIAdapter1* a = nullptr;
            auto make = reinterpret_cast<HRESULT(WINAPI*)(REFIID, void**)>(GetProcAddress(GetModuleHandleW(L"dxgi.dll"), "CreateDXGIFactory1"));
            const GUID f1 = {0x770aae78, 0xf26f, 0x4dba, {0xa8, 0x29, 0x25, 0x3c, 0x83, 0xd1, 0xb3, 0x87}}, a3 = {0x645967A4, 0x1392, 0x4310, {0xA7, 0x98, 0x80, 0x53, 0xCE, 0x3E, 0x93, 0xFD}};
            if (make && SUCCEEDED(make(f1, reinterpret_cast<void**>(&f))) && SUCCEEDED(f->EnumAdapters1(0, &a))) a->QueryInterface(a3, reinterpret_cast<void**>(&gpu));
        }
        Drain(fc, g_c, g_n, dc); Drain(fw, g_w, g_waits, dw); Drain(fi, g_io, g_ios, di); Drain(fp, g_p, g_probes, dp);
        for (; ds < g_frame - 4 && ds < kMax; ++ds) if (g_skipped[ds]) fprintf(fs, "%ld,%ld\n", static_cast<long>(ds), static_cast<long>(g_skipped[ds]));
        fflush(fs);
        if (HMODULE m = cache ? nullptr : GetModuleHandleW(L"D3DSCache.dll")) {
            auto* b = reinterpret_cast<uint8_t*>(m); cache = true;
            const int f = Import(b, "FlushFileBuffers", reinterpret_cast<void*>(&Flush)), w = Import(b, "WriteFile", reinterpret_cast<void*>(&WriteF)), r = Import(b, "ReadFile", reinterpret_cast<void*>(&ReadF));
            lpf::Log("[psodiag] shader cache file calls timed: %d %d %d", f, w, r);
        }
        if (tick & 1) continue;
        PROCESS_MEMORY_COUNTERS_EX m = {}; m.cb = sizeof m;
        K32GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&m), sizeof m);
        DXGI_QUERY_VIDEO_MEMORY_INFO v[2] = {};
        if (gpu) { gpu->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &v[0]); gpu->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_NON_LOCAL, &v[1]); }
        fprintf(fm, "%lld,%ld,%.1f,%.1f,%.1f,%.1f,%ld\n", static_cast<long long>(lpf::Now()), static_cast<long>(g_frame), m.PrivateUsage / 1048576.0, m.WorkingSetSize / 1048576.0, v[0].CurrentUsage / 1048576.0, v[1].CurrentUsage / 1048576.0, static_cast<long>(g_n));
        fflush(fm);
    }
}
DWORD WINAPI Late(void*)  // runs when DllMain has returned; the engine makes no pipeline before that
{
    using namespace lpf;
    if (!g_sites.base) return 0;
    uint8_t* g = FindCode("create graphics", 0x44A9EF0, "48 89 5C 24 20 55 56 57 41 56 41 57 48 8D AC 24 A0 FD FF FF 48 81 EC 60 03 00 00");
    uint8_t* c = FindCode("create compute", 0x44A9D50, "48 89 5C 24 20 55 56 57 41 56 41 57 48 8D 6C 24 C9 48 81 EC D0 00 00 00");
    uint8_t* w = FindCode("GetPipelineState", 0x4466110, "48 89 5C 24 18 56 48 83 EC 20 48 8D 71 30 48 8B D9 48 8B CE");
    uint8_t* s = FindCode("SubmitDrawBegin", 0x38B1980, "40 55 53 56 57 41 55 41 56 41 57 48 8D AC 24 60 FF FF FF 48 81 EC A0 01 00 00");
    g_c = static_cast<Create*>(VirtualAlloc(nullptr, sizeof(Create) * kMax * 4, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    if (!g || !c || !w || !s || !g_c) return 0;
    g_w = g_c + kMax; g_io = g_w + kMax; g_p = g_io + kMax;
    // Detour's stub is reachable only after the pointers are set: write them from its return value before the jump can be taken
    // (no pipeline exists yet at this point, checked by the first row of pso.csv coming later than this log line).
    g_gfx = reinterpret_cast<Fn>(Detour(g, 5, reinterpret_cast<void*>(&Gfx)));
    g_cs = reinterpret_cast<Fn>(Detour(c, 5, reinterpret_cast<void*>(&Cs)));
    g_get = reinterpret_cast<void* (*)(void*)>(Detour(w, 5, reinterpret_cast<void*>(&Get)));
    g_begin = reinterpret_cast<Begin>(Detour(s, 5, reinterpret_cast<void*>(&SubmitBegin)));
    Log("[psodiag] installed");
    CloseHandle(CreateThread(nullptr, 0, Writer, nullptr, 0, nullptr));
    return 0;
}
struct Auto { Auto() { wchar_t e[MAX_PATH]; GetModuleFileNameW(nullptr, e, MAX_PATH); if (wcsstr(e, L"Win64-Shipping")) CloseHandle(CreateThread(nullptr, 0, Late, nullptr, 0, nullptr)); } } g_auto;
}  // namespace
void ProbeCreations(bool on)
{
    if (InterlockedExchange(&g_probe, on) == static_cast<LONG>(on) || !on) return;
    CloseHandle(CreateThread(nullptr, 0, Probe, nullptr, 0, nullptr));
}
void SlowFirstUse(int ms) { g_slow = ms; lpf::Log("[psodiag] slow %d ms", ms); }
void KeepPipelinesNow() { lpf::g_cfg.keepPipelines = 1; lpf::InstallPsoFix(); }
bool Stalled()
{
    const int64_t now = lpf::Now();
    for (int i = 0; i < 64; ++i) { const int64_t t = g_open[i]; if (t && lpf::TicksToMs(now - t) > 6) return true; }
    return false;
}
}  // namespace rig
