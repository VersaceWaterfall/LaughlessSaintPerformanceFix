// Offline test: maps the game's exe (its start-up code never runs) and replays a real save file through the game's own
// SaveGameToMemory, name writer and memory writer, first untouched, then with the fix. The bytes must be equal.
// The times here are not the game's (it does more per property); tests/ingame_bench.cpp measures those.
// Usage: selftest.exe <The_Holy_Fool-Win64-Shipping.exe> <save.sav> <save.marks from tools/marks.py>
#include "../src/fix.h"
#include <intrin.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
using namespace lpf;

namespace {
uint8_t* B;
int g_fail = 0;
#define CHECK(c, ...) do { const bool ok_ = (c); printf("%s  ", ok_ ? "  ok  " : " FAIL "); printf(__VA_ARGS__); puts(""); g_fail += !ok_; } while (0)
template <class T> T& At(void* p, int64_t off) { return *reinterpret_cast<T*>(static_cast<uint8_t*>(p) + off); }
template <class F> F Fn(uint32_t rva) { return reinterpret_cast<F>(B + rva); }

// ---- a host for the game's code: imports, thread-local storage, an allocator ----
void Trap() { printf("the game called something the test does not provide, from %p (rva %llX)\n", __builtin_return_address(0),
                     static_cast<unsigned long long>(static_cast<uint8_t*>(__builtin_return_address(0)) - B)); fflush(stdout); ExitProcess(3); }
int NoExitHandler() { return 0; }
void* FakeMalloc(void*, size_t n, uint32_t) { return _aligned_malloc(n ? n : 1, 16); }
void* FakeRealloc(void*, void* p, size_t n, uint32_t) { if (!n) { _aligned_free(p); return nullptr; } return _aligned_realloc(p, n, 16); }
void FakeFree(void*, void* p) { _aligned_free(p); }
size_t FakeQuantize(void*, size_t n, uint32_t) { return (n + 15) & ~static_cast<size_t>(15); }

LONG WINAPI Crash(EXCEPTION_POINTERS* e)
{
    printf("crash %08lX at %p (rva %llX), address %p\n", e->ExceptionRecord->ExceptionCode, e->ExceptionRecord->ExceptionAddress,
           static_cast<unsigned long long>(static_cast<uint8_t*>(e->ExceptionRecord->ExceptionAddress) - B),
           reinterpret_cast<void*>(e->ExceptionRecord->ExceptionInformation[1]));
    auto* sp = reinterpret_cast<uint64_t*>(e->ContextRecord->Rsp);
    for (int i = 0, n = 0; i < 400 && n < 12; ++i) if (sp[i] - reinterpret_cast<uint64_t>(B) - 0x1000 < 0x85C0000) { printf(" stack: rva %llX\n", static_cast<unsigned long long>(sp[i] - reinterpret_cast<uint64_t>(B))); ++n; }
    fflush(stdout); ExitProcess(2);
}

void Host()
{
    const auto* nt = reinterpret_cast<IMAGE_NT_HEADERS64*>(B + *reinterpret_cast<int32_t*>(B + 0x3C));
    DWORD old;
    const auto& imp = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    for (auto* d = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>(B + imp.VirtualAddress); d->Name; ++d) {
        const char* dll = reinterpret_cast<char*>(B + d->Name);
        const bool use = !_stricmp(dll, "KERNEL32.dll") || !_strnicmp(dll, "api-ms-win-", 11) || !_strnicmp(dll, "VCRUNTIME", 9) || !_strnicmp(dll, "MSVCP", 5);
        HMODULE m = use ? LoadLibraryExA(dll, nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32) : nullptr;
        auto* n = reinterpret_cast<IMAGE_THUNK_DATA64*>(B + d->OriginalFirstThunk);
        auto* t = reinterpret_cast<IMAGE_THUNK_DATA64*>(B + d->FirstThunk);
        for (; n->u1.AddressOfData; ++n, ++t) {
            void* f = nullptr;
            if (m && !(n->u1.Ordinal & IMAGE_ORDINAL_FLAG64)) {
                const char* name = reinterpret_cast<IMAGE_IMPORT_BY_NAME*>(B + n->u1.AddressOfData)->Name;
                // The table behind atexit is set up by the game's start-up code, which does not run here.
                const bool onExit = !strcmp(name, "_register_onexit_function") || !strcmp(name, "_crt_atexit");
                f = onExit ? reinterpret_cast<void*>(&NoExitHandler) : reinterpret_cast<void*>(GetProcAddress(m, name));
            }
            VirtualProtect(t, 8, PAGE_READWRITE, &old);
            t->u1.Function = reinterpret_cast<uint64_t>(f ? f : reinterpret_cast<void*>(&Trap));
        }
    }
    const auto* tls = reinterpret_cast<IMAGE_TLS_DIRECTORY64*>(B + nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_TLS].VirtualAddress);
    static void* slots[64];
    void** mine = reinterpret_cast<void**>(__readgsqword(0x58));
    SIZE_T got;
    if (mine) for (int i = 0; i < 16; ++i) ReadProcessMemory(GetCurrentProcess(), mine + i, &slots[i], 8, &got);
    const size_t raw = tls->EndAddressOfRawData - tls->StartAddressOfRawData;
    slots[40] = _aligned_malloc(raw + tls->SizeOfZeroFill + 64, 64);
    memset(slots[40], 0, raw + tls->SizeOfZeroFill + 64);
    memcpy(slots[40], reinterpret_cast<void*>(tls->StartAddressOfRawData), raw);
    *reinterpret_cast<uint32_t*>(tls->AddressOfIndex) = 40;
    __writegsqword(0x58, reinterpret_cast<uint64_t>(slots));

    static void* vt[96];
    for (auto& v : vt) v = reinterpret_cast<void*>(&Trap);
    vt[0x28 / 8] = reinterpret_cast<void*>(&FakeMalloc); vt[0x30 / 8] = vt[0x28 / 8];
    vt[0x38 / 8] = reinterpret_cast<void*>(&FakeRealloc); vt[0x40 / 8] = vt[0x38 / 8];
    vt[0x48 / 8] = reinterpret_cast<void*>(&FakeFree);
    vt[0x60 / 8] = reinterpret_cast<void*>(&FakeQuantize);
    static void** obj = vt;
    At<void*>(B, 0xAE08490) = &obj;  // GMalloc
}

// ---- the save to replay ----
struct Mark { int64_t off; int32_t len, kind; uint64_t name; };
uint8_t* g_sav; int64_t g_savLen, g_body; Mark* g_marks; int g_numMarks;

uint8_t* ReadAll(const char* path, int64_t* len)
{
    FILE* f = fopen(path, "rb");
    if (!f) { printf("cannot open %s\n", path); exit(1); }
    _fseeki64(f, 0, SEEK_END); *len = _ftelli64(f); _fseeki64(f, 0, SEEK_SET);
    auto* p = static_cast<uint8_t*>(malloc(static_cast<size_t>(*len) + 16));
    if (fread(p, 1, static_cast<size_t>(*len), f) != static_cast<size_t>(*len)) exit(1);
    fclose(f);
    return p;
}

void Write(void* ar, const void* p, int64_t n) { using F = void (*)(void*, const void*, int64_t); (*reinterpret_cast<F**>(ar))[0x178 / 8](ar, p, n); }
void Name(void* ar, uint64_t* n) { using F = void* (*)(void*, uint64_t*); (*reinterpret_cast<F**>(ar))[0x168 / 8](ar, n); }

void ReplaySerialize(void*, void* ar)  // stands in for USaveGame::Serialize
{
    int64_t at = g_body;
    for (int i = 0; i < g_numMarks; ++i) {
        Mark& m = g_marks[i];
        if (m.off > at) Write(ar, g_sav + at, m.off - at);
        if (m.kind == 1) { uint64_t n = m.name; Name(ar, &n); }
        else { Write(ar, g_sav + m.off, 4); Write(ar, g_sav + m.off + 4, m.len - 4); }  // as the engine writes a byte array
        at = m.off + m.len;
    }
    if (g_savLen > at) Write(ar, g_sav + at, g_savLen - at);
}
void* g_objVt[64]; void* g_saveObj[16];

struct Run { Array out; double ms; };
Run Save()
{
    Run r = {}; const int64_t t = Now();
    const bool ok = Fn<bool (*)(void*, Array*)>(0x2AA3590)(g_saveObj, &r.out);
    r.ms = TicksToMs(Now() - t);
    if (!ok) { puts("SaveGameToMemory returned false"); exit(1); }
    return r;
}
bool Same(const Array& a, const Array& b) { return a.num == b.num && !memcmp(a.data, b.data, static_cast<size_t>(a.num)); }
void Release(Run& r) { _aligned_free(r.out.data); r = {}; }
double Best(int n, Array* keep)
{
    double best = 1e9;
    for (int i = 0; i < n; ++i) { Run r = Save(); if (r.ms < best) best = r.ms; if (keep && !keep->data) *keep = r.out; else Release(r); }
    return best;
}
void Set(LONG names, LONG reserve, LONG verify) { g_cfg.saveNameCache = names; g_cfg.saveReserve = reserve; g_cfg.verifySaves = verify; }

struct Archive { alignas(16) uint8_t b[0x120]; };
void MakeMemory(Archive& a, Array* arr, bool loading)
{
    memset(&a, 0, sizeof a);
    Fn<void (*)(void*)>(0x143EC80)(&a);
    At<void*>(&a, 0) = B + (loading ? 0x8625658 : 0x86258D0);
    At<uint8_t>(&a, 0x28) |= loading ? 1 : 4;
    At<int64_t>(&a, 0x90) = 0; At<Array*>(&a, 0x98) = arr;
    if (loading) At<int64_t>(&a, 0xA0) = INT64_MAX;
}
void MakeProxy(Archive& p, Archive& inner) { memset(&p, 0, sizeof p); Fn<void (*)(void*, void*, bool)>(0x1510D70)(&p, &inner, false); At<void*>(&p, 0x90) = &inner; }

}  // namespace

int main(int argc, char** argv)
{
    setvbuf(stdout, nullptr, _IONBF, 0);
    if (argc < 4) { puts("usage: selftest <game exe> <save> <marks>"); return 1; }
    AddVectoredExceptionHandler(1, Crash);
    LogOpen(nullptr);
    g_gameThread = GetCurrentThreadId();
    {   // full CPU speed, whatever window or service started this
        PROCESS_POWER_THROTTLING_STATE st = {1, 1, 0};
        SetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling, &st, sizeof st);
        SetPriorityClass(GetCurrentProcess(), HIGH_PRIORITY_CLASS);
        const int64_t t0 = Now(); const uint64_t c0 = __rdtsc(); volatile uint32_t x = 1;
        for (int i = 0; i < 100000000; ++i) x = x + 1;
        const double ms = TicksToMs(Now() - t0);
        printf("cpu check: %.0f ms for 100M dependent adds, tsc %.2f GHz\n", ms, static_cast<double>(__rdtsc() - c0) / ms / 1e6);
    }
    HMODULE h = LoadLibraryExA(argv[1], nullptr, DONT_RESOLVE_DLL_REFERENCES);
    if (!h) { printf("cannot map the exe (%lu)\n", GetLastError()); return 1; }
    B = reinterpret_cast<uint8_t*>(h);
    char why[160] = "";
    int64_t t = Now();
    if (!FindSites(h, g_sites, why, sizeof why)) { printf("scan failed: %s\n", why); return 1; }
    printf("exe %08X mapped at %p, scan %.0f ms\n", g_sites.stamp, static_cast<void*>(B), TicksToMs(Now() - t));
    {   // the full pattern scan (used for other builds) must find the same places
        auto* nt = reinterpret_cast<IMAGE_NT_HEADERS64*>(B + *reinterpret_cast<int32_t*>(B + 0x3C));
        DWORD old; VirtualProtect(&nt->FileHeader.TimeDateStamp, 4, PAGE_READWRITE, &old);
        const DWORD stamp = nt->FileHeader.TimeDateStamp; nt->FileHeader.TimeDateStamp = 1;
        Sites s; t = Now(); const bool ok = FindSites(h, s, why, sizeof why); nt->FileHeader.TimeDateStamp = stamp;
        CHECK(ok && s.saveToMemory == g_sites.saveToMemory && s.proxyVt == g_sites.proxyVt && s.nameWrite == g_sites.nameWrite && s.grow == g_sites.grow && s.free == g_sites.free,
              "full pattern scan agrees (%.0f ms) %s", TicksToMs(Now() - t), why);
        uint8_t* code = g_sites.nameWrite + 0x18; VirtualProtect(code, 1, PAGE_EXECUTE_READWRITE, &old);
        const uint8_t was = *code; *code = was ^ 0xFF;
        CHECK(!FindSites(h, s, why, sizeof why), "changed game code is refused: %s", why);
        *code = was; VirtualProtect(code, 1, old, &old);
    }
    Host();
    g_sav = ReadAll(argv[2], &g_savLen);
    int64_t n; uint8_t* mk = ReadAll(argv[3], &n);
    memcpy(&g_body, mk, 8); memcpy(&g_numMarks, mk + 8, 4);
    g_marks = static_cast<Mark*>(calloc(static_cast<size_t>(g_numMarks), sizeof(Mark)));
    for (int i = 0; i < g_numMarks; ++i) {
        Mark& m = g_marks[i];
        memcpy(&m, mk + 12 + 16 * static_cast<int64_t>(i), 16);
        if (m.kind != 1) continue;
        wchar_t w[1100]; int32_t c; memcpy(&c, g_sav + m.off, 4);
        if (c > 0) for (int k = 0; k < c && k < 1099; ++k) w[k] = g_sav[m.off + 4 + k];
        else if (c < 0) memcpy(w, g_sav + m.off + 4, static_cast<size_t>(-c) * 2);
        else w[0] = 0;
        Fn<void* (*)(uint64_t*, const wchar_t*)>(0x14573E0)(&m.name, w);
    }
    for (auto& v : g_objVt) v = reinterpret_cast<void*>(&Trap);
    g_objVt[0xC8 / 8] = reinterpret_cast<void*>(&ReplaySerialize);
    g_saveObj[0] = g_objVt;

    puts("-- the game's own code");
    Array stock = {};
    const double stockMs = Best(5, &stock);
    printf("        save: %.1f MB, best of 5: %.1f ms\n", stock.num / 1e6, stockMs);
    const int64_t bodyLen = g_savLen - g_body;
    int64_t diff = 0; if (stock.num > bodyLen) for (int64_t i = 0; i < bodyLen; ++i) diff += stock.data[stock.num - bodyLen + i] != g_sav[g_body + i];
    CHECK(stock.num > bodyLen && diff == 0, "the replay reproduces the real save file's body (%lld of %lld bytes differ)", static_cast<long long>(diff), static_cast<long long>(bodyLen));
    puts("-- with the fix");
    if (!InstallSaveHooks(g_sites, why, sizeof why)) { printf("install failed: %s\n", why); return 1; }
    struct { const char* what; LONG names, reserve; } modes[] = {{"both off", 0, 0}, {"SaveNameCache only", 1, 0}, {"SaveReserve only", 0, 1}, {"both on", 1, 1}};
    for (const auto& m : modes) {
        Set(m.names, m.reserve, 0);
        Array out = {}; const double ms = Best(5, &out);
        const bool same = Same(out, stock);
        CHECK(same, "%-19s %.1f ms (%.1fx), %s", m.what, ms, stockMs / ms, same ? "bytes identical" : "BYTES DIFFER");
        _aligned_free(out.data);
    }
    puts("-- the built-in check (VerifySaves)");
    Set(1, 1, 2);
    { Run r = Save(); CHECK(g_stats.verified == 1 && Same(r.out, stock), "a correct save passes"); Release(r); }
    Set(1, 1, 0);

    puts("-- two saves at the same time");
    {
        // Threads other than this one need the game's thread-local block too: share this one's (the test only reads it).
        static void** tls = reinterpret_cast<void**>(__readgsqword(0x58));
        static Run other; static volatile LONG go = 0;
        bool same = true;
        for (int i = 0; i < 4; ++i) {
            go = 0;
            HANDLE t2 = CreateThread(nullptr, 0, [](void*) -> DWORD {
                void* mine = reinterpret_cast<void*>(__readgsqword(0x58)); __writegsqword(0x58, reinterpret_cast<uint64_t>(tls));
                InterlockedExchange(&go, 1); other = Save();
                __writegsqword(0x58, reinterpret_cast<uint64_t>(mine)); return 0; }, nullptr, 0, nullptr);
            while (!go) YieldProcessor();
            Run r = Save();
            WaitForSingleObject(t2, INFINITE); CloseHandle(t2);
            same = same && Same(r.out, stock) && Same(other.out, stock);
            Release(r); Release(other);
        }
        CHECK(same, "both give the right bytes, 4 times");
    }
    puts("-- names in other formats are left to the game");
    {
        auto one = [&](const char* what, auto change) {
            // Inside a save: the first write of a name fills the cache, then the format changes and the same name is written again.
            static decltype(change)* ch; ch = &change; static Array* got; Array res[2] = {};
            g_objVt[0xC8 / 8] = reinterpret_cast<void*>(+[](void*, void* ar) {
                uint64_t n = 0; for (int i = 0; i < g_numMarks; ++i) if (g_marks[i].kind == 1 && g_marks[i].len > 8) { n = g_marks[i].name; break; }
                Name(ar, &n); Name(ar, &n);
                Archive w, px; MakeMemory(w, got, false); MakeProxy(px, w); At<uint8_t>(&px, 0x28) |= 4;
                (*ch)(w, px);
                Name(&px, &n); Name(&px, &n);
            });
            for (int k = 0; k < 2; ++k) { Set(k, 0, 0); got = &res[k]; Run r = Save(); Release(r); }
            CHECK(res[0].num > 0 && Same(res[0], res[1]), "%s: %d bytes, the same with and without the fix", what, res[1].num);
        };
        one("the usual format", [](Archive&, Archive&) {});
        one("byte-swapped", [](Archive& w, Archive&) { At<uint8_t>(&w, 0x2A) |= 1; });
        static void* otherVt[96]; memcpy(otherVt, g_sites.writerVt, sizeof otherVt);
        one("another kind of archive", [](Archive& w, Archive&) { At<void*>(&w, 0) = otherVt; });
        g_objVt[0xC8 / 8] = reinterpret_cast<void*>(&ReplaySerialize);
    }
    puts("-- a wrong save must be caught");
    {
        Set(1, 1, 2);
        // The object changes between the two passes (never happens in the game).
        static int pass; pass = 0;
        g_objVt[0xC8 / 8] = reinterpret_cast<void*>(+[](void*, void* ar) { static uint8_t big[1200000]; big[7] = static_cast<uint8_t>(++pass); Write(ar, big, sizeof big); });
        Run r = Save();
        CHECK(g_stats.mismatched == 1 && r.out.data[r.out.num - 1200000 + 7] == 2, "a difference is caught and the game's own bytes are used");
        g_objVt[0xC8 / 8] = reinterpret_cast<void*>(&ReplaySerialize);
        const int64_t saves = g_stats.saves;
        Run r2 = Save();
        CHECK(g_stats.saves == saves && Same(r2.out, stock), "after that the save fixes stay off");
    }
    printf("\n%s\n", g_fail ? "FAILED" : "ALL PASSED");
    return g_fail != 0;
}
