// Offline test: maps the game's exe (its start-up code never runs) and replays a real save file through the game's own
// SaveGameToMemory, name writer and memory writer, first untouched, then with the fix. The bytes must be equal.
// The times here are not the game's (it does more per property); tests/ingame_bench.cpp measures those.
// Usage: selftest.exe <The_Holy_Fool-Win64-Shipping.exe> <save.sav> <save.marks from tools/marks.py>
#include "../src/save.h"
#include <intrin.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
using namespace lpf;
namespace lpf {  // test entries of save_gather.cpp and save_parallel.cpp (LPF_SELFTEST)
extern bool (*g_gatherAdmit)(void* cls, void* fn);
extern void* g_gatherTest[8];
extern void (*g_helperInit)();
bool QuietFreeIdle();      // fix_quiet_free.cpp
void HoldQuietFree(bool hold);
}

namespace {
uint8_t* B;
int g_fail = 0;
#define CHECK(c, ...) do { const bool ok_ = (c); printf("%s  ", ok_ ? "  ok  " : " FAIL "); printf(__VA_ARGS__); puts(""); g_fail += !ok_; } while (0)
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
    static volatile LONG once = 0;
    if (InterlockedExchange(&once, 1)) { Sleep(2000); ExitProcess(2); }
    const CONTEXT& c = *e->ContextRecord;
    printf("crash %08lX at %p (rva %llX), address %p, on %s thread\n", e->ExceptionRecord->ExceptionCode, e->ExceptionRecord->ExceptionAddress,
           static_cast<unsigned long long>(static_cast<uint8_t*>(e->ExceptionRecord->ExceptionAddress) - B),
           reinterpret_cast<void*>(e->ExceptionRecord->ExceptionInformation[1]), GetCurrentThreadId() == g_gameThread ? "the main" : "a helper");
    printf(" rax %llX rbx %llX rcx %llX rdx %llX rsi %llX rdi %llX r8 %llX r9 %llX r10 %llX r11 %llX\n", c.Rax, c.Rbx, c.Rcx, c.Rdx, c.Rsi, c.Rdi, c.R8, c.R9, c.R10, c.R11);
    for (int i = 0, n = 0; i < 600 && n < 16; ++i) {
        uint64_t v = 0; SIZE_T got = 0;
        if (!ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<void*>(c.Rsp + 8ull * static_cast<unsigned>(i)), &v, 8, &got)) break;
        if (v - reinterpret_cast<uint64_t>(B) - 0x1000 < 0x85C0000) { printf(" stack+%X: rva %llX\n", i * 8, static_cast<unsigned long long>(v - reinterpret_cast<uint64_t>(B))); ++n; }
    }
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

// ---- SaveGatherParallel: the test plays the game's part with stand-in actors and components. The archives, the records, the
// map and its add and find are the game's own code; what the stand-ins write is made up. ----
namespace gt {
using CaptureFn = uint8_t (*)(void*, void*, uint8_t*);
using AddFn = void* (*)(void*, void*, void**, void*);
using MergeFn = void* (*)(uint8_t*, uint8_t*, void*);
using ObjHook = void (*)(void* object, void* archive, uint8_t* third);

struct Obj {                       // an actor or a component: +0 vtable, +10h class, as the game's objects
    void** vt; void* pad; void* cls;
    uint32_t seed, state;          // what it writes
    Obj* comps[3]; int numComps;
    Obj* meddles; int meddleFrom;  // its "prepare for save" event changes another object, from that round on
    Obj* other;                    // an actor saved twice: the second time this component stands where comps[0] stood
    uint8_t guid[16];
    bool skip, giveUp, twice, merge, empty; int stopIn, ghostIn;
    bool filters;                  // an actor of a game that leaves out a component which has no bytes (the real one does not)
    volatile LONG later;           // the last collecting in which it was turned into bytes outside its turn
};
// classes: 0 actor, 1 component, 2 not admitted, 3 always changed later, 4 sometimes changed later, 5 writes nothing, 6 as 3 but new in round 5,
// 7 unloaded after three rounds, with another class at its address from then on. As far as the fix looks at a class it is a UObject:
// +0Ch its place in the object table, +18h its name, +20h its outer.
void* g_vt[64]; alignas(8) char g_cls[8][0x30];
uint64_t g_names[48]; int g_numNames;
volatile LONG g_calls, g_laterTwice, g_compsLater;
int g_roundNo; bool g_mergeOk; int g_merges;
bool g_mergeOldOk = true; int g_mergeOldChecked;  // the records made shortly before a merge: were they whole?
volatile LONG g_offThread, g_late; bool g_inGame; LONG g_mode;  // class 2 (not admitted) turned into bytes on a helper / after its turn with setting 1
uint8_t* g_map; bool g_stopOk = true; int g_stopChecked;  // the map being filled; were its records whole when another save started?
bool Holds(const Array& a, Obj* o);
uint8_t* Lookup(uint8_t* map, const uint8_t* guid);
Obj** g_all; int g_numAll;
Obj* g_actors[4096];

void Serialize(void* self, void* ar)
{
    Obj* o = static_cast<Obj*>(self);
    InterlockedIncrement(&g_calls);
    if (o->cls == g_cls[2]) { if (GetCurrentThreadId() != g_gameThread) InterlockedIncrement(&g_offThread); else if (!g_inGame && g_mode == 1) InterlockedIncrement(&g_late); }
    if (!g_inGame && InterlockedExchange(&o->later, g_roundNo + 1) == g_roundNo + 1) InterlockedIncrement(&g_laterTwice);  // (in whatever order the threads come)
    if (!g_inGame && g_mode == 1 && o->cls == g_cls[1]) InterlockedIncrement(&g_compsLater);
    if (o->empty) return;
    uint8_t buf[200];
    uint32_t x = o->seed * 2654435761u ^ o->state * 40503u;
    const int n = 8 + static_cast<int>(o->seed % 180);
    for (int i = 0; i < n; ++i) { x = x * 1664525u + 1013904223u; buf[i] = static_cast<uint8_t>(x >> 24); }
    Write(ar, &o->state, 4);
    for (int k = 0; k < 3; ++k) { uint64_t nm = g_names[(o->seed + static_cast<uint32_t>(k) * 7 + o->state) % static_cast<uint32_t>(g_numNames)]; Name(ar, &nm); }
    Write(ar, buf, n);
}

// The game's two archives for one object, as at 59fe671: on stack memory that is not empty.
void Open(Archive& mem, Archive& px, Array* bytes)
{
    memset(&mem, 0xCC, sizeof mem); memset(&px, 0xCC, sizeof px);
    Fn<void (*)(void*)>(0x143EC80)(&mem);
    At<void*>(&mem, 0) = B + 0x86258D0;
    At<int64_t>(&mem, 0x90) = 0; At<Array*>(&mem, 0x98) = bytes; At<int64_t>(&mem, 0xA0) = 0;
    Fn<void (*)(void*, uint8_t)>(0x1441A20)(&mem, 1);
    (*reinterpret_cast<void (***)(void*, uint8_t)>(&mem))[0xF8 / 8](&mem, 0);
    Fn<void (*)(void*, void*, uint8_t)>(0x1510D70)(&px, &mem, 1);
    At<uint8_t>(&px, 0x2B) |= 0x40; At<uint8_t>(&px, 0x2A) |= 4;
}
void Close(Archive& mem, Archive& px) { Fn<void (*)(void*)>(0x1511430)(&px); Fn<void (*)(void*)>(0x143EFC0)(&mem); }
void Alloc(Array* a, int32_t bytes) { reinterpret_cast<int32_t (*)(uint32_t, uint32_t, int32_t, void*, int32_t*, int32_t*)>(g_sites.grow)(1, 1, bytes, a, &a->num, &a->max); }

// Stands in for the game's function that fills a record (59fe3e0); the two calls it leaves to the hooks are the ones the fix redirects.
uint8_t Capture(void*, void* actor, uint8_t* rec)
{
    Obj* a = static_cast<Obj*>(actor);
    if (a->giveUp) return 0;
    const bool was = g_inGame; g_inGame = true;
    memcpy(rec, a->guid, 16);
    if (a->meddles && g_roundNo >= a->meddleFrom) ++a->meddles->state;  // the actor's event
    if (a->stopIn == g_roundNo) {                                       // ... or it starts another save, which reads the records
        StopGather();
        for (int i = 0; g_actors[i] != a; ++i) {  // the actors before this one: their records are in the map by now
            Obj* o = g_actors[i];
            uint8_t* r = o->cls == g_cls[0] ? Lookup(g_map, o->guid) : nullptr;  // (class 0: nothing changes them in between)
            if (!r) continue;
            ++g_stopChecked;
            const Array& comps = At<Array>(r, 0xC0);
            bool ok = Holds(At<Array>(r, 0xD0), o) && comps.num == o->numComps;
            for (int k = 0; ok && k < o->numComps; ++k) ok = Holds(At<Array>(comps.data + k * 0x18, 8), !k && o->other ? o->other : o->comps[k]);  // (other: see Collect)
            g_stopOk = g_stopOk && ok;
        }
    }
    Archive mem, px;
    Open(mem, px, &At<Array>(rec, 0xD0));
    reinterpret_cast<ObjHook>(g_gatherTest[3])(a, &px, rec);
    Array* comps = &At<Array>(rec, 0xC0);
    if (a->numComps) { Alloc(comps, a->numComps * 0x18); comps->num = 0; comps->max = a->numComps; }
    for (int i = 0; i < a->numComps; ++i) {
        Obj* c = a->comps[i];
        if (c->meddles && g_roundNo >= c->meddleFrom) ++c->meddles->state;
        if (c->stopIn == g_roundNo) StopGather();                       // (the actor's own bytes may have been left for later by now)
        Array temp = {};
        Archive m2, p2;
        Open(m2, p2, &temp);
        reinterpret_cast<ObjHook>(g_gatherTest[4])(c, &p2, reinterpret_cast<uint8_t*>(comps));
        uint8_t* el = comps->data + static_cast<int64_t>(comps->num++) * 0x18;  // the new element, as at 59fea23
        At<uint64_t>(el, 0) = g_names[c->seed % static_cast<uint32_t>(g_numNames)];
        if (a->filters && !temp.num) { --comps->num; Close(m2, p2); continue; }
        Array* to = &At<Array>(el, 8); *to = {};
        if (temp.num) { Alloc(to, temp.num); memcpy(to->data, temp.data, static_cast<size_t>(temp.num)); }
        Close(m2, p2);
        if (temp.data) reinterpret_cast<void (*)(void*)>(g_sites.free)(temp.data);
    }
    Close(mem, px);
    g_inGame = was;
    return 1;
}

bool Holds(const Array& a, Obj* o)  // the bytes are what the object writes right now
{
    Array now = {}; Archive mem, px;
    Open(mem, px, &now);
    const bool was = g_inGame; g_inGame = true;
    Serialize(o, &px); InterlockedDecrement(&g_calls);
    g_inGame = was;
    Close(mem, px);
    const bool same = now.num == a.num && (!now.num || !memcmp(now.data, a.data, static_cast<size_t>(now.num)));
    if (now.data) reinterpret_cast<void (*)(void*)>(g_sites.free)(now.data);
    return same;
}
void* Merge(uint8_t*, uint8_t* rec, void* actor)  // stands in for 5a1b670: it reads the new record, which must be whole by now
{
    Obj* a = static_cast<Obj*>(actor);
    const Array& comps = At<Array>(rec, 0xC0);
    bool ok = Holds(At<Array>(rec, 0xD0), a) && comps.num == a->numComps;
    for (int i = 0; ok && i < a->numComps; ++i) ok = Holds(At<Array>(comps.data + i * 0x18, 8), a->comps[i]);
    g_mergeOk = g_mergeOk && ok; ++g_merges;
    // ... and it may read the record this actor had before, which can be one of this round (here: the 16 actors before it).
    int at = 0;
    while (at < 4096 && g_actors[at] != a) ++at;
    for (int i = at < 4096 ? (at > 16 ? at - 16 : 0) : 0; at < 4096 && i < at; ++i) {
        Obj* o = g_actors[i];
        uint8_t* r = o->cls == g_cls[0] && !o->twice ? Lookup(g_map, o->guid) : nullptr;
        if (!r) continue;
        ++g_mergeOldChecked;
        const Array& oc = At<Array>(r, 0xC0);
        bool whole = Holds(At<Array>(r, 0xD0), o) && oc.num == o->numComps;
        for (int k = 0; whole && k < o->numComps; ++k) whole = Holds(At<Array>(oc.data + k * 0x18, 8), o->comps[k]);
        g_mergeOldOk = g_mergeOldOk && whole;
    }
    return nullptr;
}

uint8_t* Lookup(uint8_t* map, const uint8_t* guid)
{
    const int32_t i = Fn<int32_t (*)(void*, uint32_t, const void*)>(0x59E54F0)(map, Fn<uint32_t (*)(const void*, uint32_t)>(0x130D020)(guid, 16), guid);
    return i < 0 ? nullptr : At<uint8_t*>(map, 0) + static_cast<int64_t>(i) * 0x100 + 0x10;
}
bool SameBytes(const Array& x, const Array& y) { return x.num == y.num && (!x.num || !memcmp(x.data, y.data, static_cast<size_t>(x.num))); }
bool SameRecord(uint8_t* x, uint8_t* y)
{
    if (!x || !y) return x == y;
    const Array &cx = At<Array>(x, 0xC0), &cy = At<Array>(y, 0xC0);
    bool same = SameBytes(At<Array>(x, 0xD0), At<Array>(y, 0xD0)) && cx.num == cy.num;
    for (int i = 0; same && i < cx.num; ++i) same = At<uint64_t>(cx.data + i * 0x18, 0) == At<uint64_t>(cy.data + i * 0x18, 0) && SameBytes(At<Array>(cx.data + i * 0x18, 8), At<Array>(cy.data + i * 0x18, 8));
    return same;
}

// Stands in for the loop of the game's collecting function (5a40816 and on): a new record, fill, maybe merge, add, the record goes.
// `actsAs`: the setting the fix must behave as, if that is not `mode`.
void Collect(uint8_t* map, Obj** actors, int n, LONG mode, LONG actsAs = -1)
{
    g_cfg.saveGather = mode; g_map = map; g_mode = actsAs < 0 ? mode : actsAs;
    InterlockedExchange(&g_active, static_cast<LONG>(GetCurrentThreadId()));  // as the hook of the collecting function does
    BeginGather();
    for (int i = 0; i < n; ++i) {
        Obj* a = actors[i];
        const uint32_t was = a->state;
        for (int rep = 0; rep < (a->twice ? 2 : 1); ++rep) {
            if (rep) a->state += 7;
            Obj* first = nullptr;
            if (rep && a->other) { first = a->comps[0]; a->comps[0] = a->other; }
            alignas(16) uint8_t rec[0xE0];
            Fn<void* (*)(void*)>(0x59E93E0)(rec);
            const uint8_t ok = reinterpret_cast<CaptureFn>(g_gatherTest[0])(nullptr, a, rec);
            if (ok && !a->skip) {
                if (a->merge) reinterpret_cast<MergeFn>(g_gatherTest[1])(nullptr, rec, a);
                void* args[2] = {a->guid, rec}; alignas(16) uint8_t result[32];
                reinterpret_cast<AddFn>(g_gatherTest[2])(map, result, args, nullptr);
                if (a->ghostIn == g_roundNo) {
                    // Something the hooks do not see puts another record in its place, made when the actor was in another state.
                    alignas(16) uint8_t other[0xE0];
                    Fn<void* (*)(void*)>(0x59E93E0)(other);
                    a->state += 3; Capture(nullptr, a, other); a->state -= 3;
                    void* args2[2] = {a->guid, other};
                    Fn<AddFn>(0x59E4510)(map, result, args2, nullptr);
                    Fn<void (*)(void*)>(0x59EAC50)(other);
                }
            }
            Fn<void (*)(void*)>(0x59EAC50)(rec);
            if (first) a->comps[0] = first;
        }
        if (a->twice) a->state = was + 7;
    }
    EndGather();
    InterlockedExchange(&g_active, 0);
}

uint32_t g_rng = 12345;
uint32_t Rnd() { g_rng = g_rng * 1664525u + 1013904223u; return g_rng >> 8; }
Obj* New(int cls)
{
    static uint32_t count = 0;
    Obj* o = static_cast<Obj*>(calloc(1, sizeof(Obj)));
    o->vt = g_vt; o->cls = g_cls[cls]; o->seed = Rnd(); o->state = Rnd() & 0xFFFF; o->stopIn = o->ghostIn = -1; o->empty = cls == 5;
    ++count; memcpy(o->guid, &count, 4); memcpy(o->guid + 4, &o->seed, 4); memcpy(o->guid + 8, "LPFtest!", 8);
    g_all = static_cast<Obj**>(realloc(g_all, (static_cast<size_t>(g_numAll) + 1) * sizeof(Obj*))); g_all[g_numAll++] = o;
    return o;
}

void Test()
{
    puts("-- collecting on several threads (SaveGatherParallel), with stand-in objects");
    g_cfg.verifySaves = 0;  // (1, as released, holds setting 1 back at first: tested below)
    static wchar_t statePath[MAX_PATH + 16];  // the state file, next to this program: nothing in it yet
    GetModuleFileNameW(nullptr, statePath, MAX_PATH); lstrcatW(statePath, L".state");
    DeleteFileW(statePath); SetVerifyState(statePath);
    CHECK(InstallGather(), "the five places in the game's code are found and redirected");
    {   // what was written there
        uint8_t* call = static_cast<uint8_t*>(g_gatherTest[7]);
        uint8_t* stub = Rip(call, 1, 5);
        void* to; memcpy(&to, stub + 9, 8);
        CHECK(call[0] == 0xE8 && call[5] == 0x90 && !memcmp(stub, "\x4C\x8B\xC7\xFF\x25\0\0\0\0", 9) && to == g_gatherTest[3], "the actor's Serialize call goes through mov r8,rdi to the hook");
    }
    {   // the redirect of an indirect call, run for real on made-up code near the game's
        static const uint8_t viaRdi[] = {0x57, 0x48, 0x83, 0xEC, 0x20, 0x49, 0x8B, 0xF8, 0x48, 0x8B, 0x01, 0xFF, 0x90, 0xC8, 0, 0, 0, 0x48, 0x83, 0xC4, 0x20, 0x5F, 0xC3};
        static const uint8_t viaR14[] = {0x41, 0x56, 0x48, 0x83, 0xEC, 0x20, 0x4D, 0x8B, 0xF0, 0x48, 0x8B, 0x01, 0xFF, 0x90, 0xC8, 0, 0, 0, 0x48, 0x83, 0xC4, 0x20, 0x41, 0x5E, 0xC3};
        uint8_t* page = nullptr;
        // (a wide search: where Windows maps the exe low, this program's own buffers sit right behind it)
        for (uint8_t* p = B + g_sites.imageSize + 0x400000; !page && p < B + g_sites.imageSize + 0x40000000; p += 0x10000)
            page = static_cast<uint8_t*>(VirtualAlloc(reinterpret_cast<void*>(reinterpret_cast<uintptr_t>(p) & ~static_cast<uintptr_t>(0xFFFF)), 0x1000, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE));
        static void* got[4]; static int plain;
        using Three = void (*)(void*, void*, void*);
        bool ok = page != nullptr;
        if (ok) {
            memcpy(page, viaRdi, sizeof viaRdi); memcpy(page + 64, viaR14, sizeof viaR14);
            static void* vt[64]; vt[0xC8 / 8] = reinterpret_cast<void*>(+[](void*, void*) { ++plain; });
            void* obj[1] = {vt}; int ar = 0, third = 0;
            reinterpret_cast<Three>(page)(obj, &ar, &third); reinterpret_cast<Three>(page + 64)(obj, &ar, &third);
            const Three hook = +[](void* o, void* a, void* t) { got[0] = o; got[1] = a; got[2] = t; got[3] = reinterpret_cast<void*>(reinterpret_cast<uintptr_t>(got[3]) + 1); };
            static const uint8_t rdi[] = {0x4C, 0x8B, 0xC7}, r14[] = {0x4D, 0x8B, 0xC6};
            ok = plain == 2 && RedirectIndirect(page + 11, rdi, 3, reinterpret_cast<void*>(hook));
            reinterpret_cast<Three>(page)(obj, &ar, &third);
            ok = ok && got[0] == obj && got[1] == &ar && got[2] == &third && got[3] == reinterpret_cast<void*>(1);
            got[2] = nullptr;
            ok = ok && RedirectIndirect(page + 64 + 12, r14, 3, reinterpret_cast<void*>(hook));
            reinterpret_cast<Three>(page + 64)(obj, &ar, &third);
            ok = ok && got[0] == obj && got[1] == &ar && got[2] == &third && got[3] == reinterpret_cast<void*>(2) && plain == 2;
        }
        if (!ok) printf("        (made-up code at %p, plain calls %d, hook calls %d, it got %p %p %p)\n", static_cast<void*>(page), plain, static_cast<int>(reinterpret_cast<uintptr_t>(got[3])), got[0], got[1], got[2]);
        CHECK(ok, "a redirected call hands over the object, the archive and the record (from rdi and from r14)");
    }
    *static_cast<CaptureFn*>(g_gatherTest[5]) = &Capture; *static_cast<MergeFn*>(g_gatherTest[6]) = &Merge;
    g_gatherAdmit = +[](void* cls, void*) { return cls != static_cast<void*>(g_cls[2]); };
    for (int i = 0; i < 8; ++i) { At<int32_t>(g_cls[i], 0xC) = 100 + i; At<uint64_t>(g_cls[i], 0x18) = 0x5000 + static_cast<uint64_t>(i); }
    static void** tls = reinterpret_cast<void**>(__readgsqword(0x58));
    g_helperInit = +[] { __writegsqword(0x58, reinterpret_cast<uint64_t>(tls)); };
    for (auto& v : g_vt) v = reinterpret_cast<void*>(&Trap);
    g_vt[0xC8 / 8] = reinterpret_cast<void*>(&Serialize);
    for (int i = 0; i < g_numMarks && g_numNames < 48; ++i) if (g_marks[i].kind == 1) {
        bool have = false; for (int k = 0; k < g_numNames; ++k) have = have || g_names[k] == g_marks[i].name;
        if (!have) g_names[g_numNames++] = g_marks[i].name;
    }

    // The world: 3,000 actors with up to three components. Some objects are changed by the event of an actor that comes later.
    Obj** actors = g_actors; int n = 0;
    auto add = [&](int cls) { Obj* a = New(cls); a->numComps = static_cast<int>(Rnd() % 4); for (int i = 0; i < a->numComps; ++i) a->comps[i] = New(Rnd() % 9 ? 1 : 5); return actors[n++] = a; };
    for (int i = 0; i < 3000; ++i) {
        const uint32_t r = Rnd() % 100;
        Obj* a = add(r < 60 ? 0 : r < 75 ? 2 : r < 85 ? 3 : r < 97 ? 4 : 5);
        if (i > 50 && Rnd() % 10 == 0) {  // its event changes an actor from before: every round for class 3, from round 9 on for some of class 4
            Obj* x = actors[Rnd() % static_cast<uint32_t>(n - 1)];
            if (x->cls == g_cls[3]) { a->meddles = x; a->meddleFrom = 0; }
            // (Which objects are still done both ways is one in 32 picked afresh in every round, so whether a rare effect is met
            // in the few rounds of this test is a matter of how many objects it touches. Four in five of the candidates here.)
            if (x->cls == g_cls[4] && Rnd() % 5 < 4) { a->meddles = x; a->meddleFrom = 9; }
        }
        if (i % 97 == 5) a->skip = true;
        if (i % 97 == 6) a->giveUp = true;
        if (i % 97 == 7) a->twice = true;
        if (i % 211 == 8) a->merge = true;
    }
    for (int i = 0; i < n; ++i) if (actors[i]->cls == g_cls[3] && !actors[i]->twice) {  // every actor of class 3 is changed by a later one
        const int k = i + 1 + static_cast<int>(Rnd() % 20);
        Obj* y = actors[k < n ? k : n - 1];
        if (y != actors[i] && !y->meddles) { y->meddles = actors[i]; y->meddleFrom = 0; }
    }
    actors[1500]->stopIn = 6;  // in round 6 an actor starts another save in the middle of this one; in 7 and 8 a component does
    for (int round = 7, i = 1200; round <= 8; ++round, i += 400) {
        while (actors[i]->cls != g_cls[0] || actors[i]->numComps < 2 || actors[i]->twice || actors[i]->merge || actors[i]->skip) ++i;
        actors[i]->comps[1]->stopIn = round;
    }
    for (int i = 100, k = 0; k < 30; ++i) if (actors[i]->cls == g_cls[0] && !actors[i]->twice && !actors[i]->merge && !actors[i]->skip && !actors[i]->giveUp) { actors[i]->ghostIn = 15; ++k; }

    // Some of the actors that are saved twice have another component in the first place the second time: what was left for later
    // for the first record must not land in the second, which lies at the same place of the map.
    int swapped = 0;
    for (int i = 0; i < n; ++i) if (actors[i]->twice && actors[i]->cls != g_cls[2] && actors[i]->numComps && actors[i]->comps[0]->cls == g_cls[1]) { actors[i]->other = New(1); ++swapped; }

    // Twenty components that belong to two actors at once. The game has none such as far as was seen; the fix must still never
    // take one object twice in a collecting, because one of the game's Serialize functions writes to its object while it runs.
    int shared = 0;
    for (int i = 300; shared < 20 && i + 1 < n; i += 3) {
        Obj *x = actors[i], *y = actors[i + 1];
        const auto usual = [](const Obj* a) { return !a->skip && !a->giveUp && !a->twice && !a->merge && a->stopIn < 0 && a->ghostIn < 0; };
        if (!usual(x) || !usual(y) || x->numComps < 1 || y->numComps > 2 || x->comps[0]->stopIn >= 0 || x->comps[0]->cls != g_cls[1]) continue;
        y->comps[y->numComps++] = x->comps[0]; ++shared;
    }

    alignas(16) static uint8_t maps[2][0x50];
    for (auto& m : maps) { At<int32_t>(m, 0x2C) = 0x80; At<int32_t>(m, 0x30) = -1; }
    uint32_t* saved = nullptr;
    int wrongEarly = 0, wrongLate = 0, wrongOther = 0, caughtIn = -1, moved = 0, threads = 0, both = 0, differ = 0, dropped = 0, early = 0, stoppedMoved = -1;
    bool sameAlways = true, compareOnlyOk = true;
    double ms[2] = {};
    g_mergeOk = true;
    for (g_roundNo = 0; g_roundNo < 16; ++g_roundNo) {
        const LONG mode = g_roundNo < 2 ? 2 : 1;  // two rounds that only compare, then for real
        for (int k = 0; k < 40; ++k) g_all[Rnd() % static_cast<uint32_t>(g_numAll)]->state += 1 + Rnd() % 5;  // the world goes on
        for (int k = 0; k < 25 && n < 4096; ++k) add(Rnd() % 3 ? 0 : 4);
        if (g_roundNo == 4) for (int k = 0; k < 40; ++k) { Obj* x = add(6); Obj* y = add(0); y->meddles = x; y->meddleFrom = 0; }
        saved = static_cast<uint32_t*>(realloc(saved, static_cast<size_t>(g_numAll) * 4));
        for (int i = 0; i < g_numAll; ++i) saved[i] = g_all[i]->state;
        int64_t t = Now();
        Collect(maps[0], actors, n, 0);                    // the game's own way
        ms[0] += TicksToMs(Now() - t);
        for (int i = 0; i < g_numAll; ++i) g_all[i]->state = saved[i];
        t = Now();
        Collect(maps[1], actors, n, mode);                 // the same world again, with the fix
        ms[1] += TicksToMs(Now() - t);
        const GatherStats& g = LastGather();
        int wrong = 0, wrong4 = 0;
        for (int i = 0; i < n; ++i) {
            uint8_t *x = Lookup(maps[0], actors[i]->guid), *y = Lookup(maps[1], actors[i]->guid);
            const bool expected = !actors[i]->skip && !actors[i]->giveUp;
            if ((x != nullptr) != expected || !SameRecord(x, y)) { ++wrong; wrong4 += actors[i]->cls == g_cls[4] && x && y; }
        }
        both += g.equal + g.differ; differ += g.differ;
        if (mode == 2) compareOnlyOk = compareOnlyOk && !wrong && !g.moved && g.equal > 5000 && g.differ > 100;
        else {
            if (g_roundNo < 9) wrongEarly += wrong; else { wrongLate += wrong4; wrongOther += wrong - wrong4; }
            if (g_roundNo >= 9 && caughtIn < 0 && wrong4 == 0 && wrongLate) caughtIn = g_roundNo;
            if (caughtIn >= 0 && wrong) sameAlways = false;
            moved += g.moved; dropped += g.dropped; early += g.early;
            if (g.threads > threads) threads = g.threads;
            if (g_roundNo == 6) stoppedMoved = g.moved;
        }
    }
    int pendingMoved = -1, pendingBoth = 0, pendingWrong = 0;
    {   // as released (VerifySaves=1), before the first big saves were compared as a whole
        for (int i = 0; i < g_numAll; ++i) saved[i] = g_all[i]->state;
        Collect(maps[0], actors, n, 0);
        for (int i = 0; i < g_numAll; ++i) g_all[i]->state = saved[i];
        g_cfg.verifySaves = 1;
        Collect(maps[1], actors, n, 1);  // (as setting 1 for the stand-ins too: a class that is not admitted must not be touched)
        g_cfg.verifySaves = 0;
        const GatherStats& g = LastGather();
        pendingMoved = g.moved; pendingBoth = g.equal + g.differ;
        for (int i = 0; i < n; ++i) {
            uint8_t *x = Lookup(maps[0], actors[i]->guid), *y = Lookup(maps[1], actors[i]->guid);
            if ((x != nullptr) != (!actors[i]->skip && !actors[i]->giveUp) || !SameRecord(x, y)) ++pendingWrong;
        }
    }
    CHECK(compareOnlyOk, "setting 2: everything done both ways and compared, nothing moved, records as the game's own");
    CHECK(wrongEarly == 0 && moved > 20000 && threads > 1, "setting 1, rounds 3-9, with a new class in round 5 that a later event always changes: every record as the game's own; %d objects turned into bytes by up to %d threads", moved, threads);
    CHECK(pendingMoved == 0 && pendingBoth > 2000 && pendingWrong == 0, "as released, while the first big saves are still compared as a whole: setting 1 moves nothing and does every object it would move both ways (%d)", pendingBoth);
    CHECK(differ > 0 && both > 0, "objects that a later event changes are noticed (%d of %d done both ways) and their class stays with the game", differ, both);
    CHECK(g_mergeOk && g_merges > 0 && early > 0, "a record the game merges is whole at that moment (%d merges, %d objects done at once for them)", g_merges, early);
    CHECK(g_mergeOldOk && g_mergeOldChecked > 1000, "and so are the records made just before it (%d looked at)", g_mergeOldChecked);
    CHECK(!g_offThread && !g_late, "a class that is not admitted never leaves the game thread, and with setting 1 never its turn (%ld, %ld)", g_offThread, g_late);
    CHECK(shared == 20 && g_laterTwice == 0, "no object is taken twice in one collecting, also when two actors share a component (%d such pairs; %ld times)", shared, g_laterTwice);
    CHECK(swapped >= 5 && g_compsLater > 10000, "among the actors saved twice, %d have another component the second time; what was left of the first record is not compared with the second "
          "either: the components' class is still moved (%ld times)", swapped, g_compsLater);
    CHECK(dropped > 0, "records the game did not keep, or replaced in the same round, are left alone (%d jobs)", dropped);
    CHECK(stoppedMoved > 0 && g_stopOk && g_stopChecked > 1000, "another save starting in the middle (rounds 7-9) finds every record whole (%d records looked at)", g_stopChecked);
    CHECK(wrongOther == 0 && sameAlways && caughtIn >= 0, "an effect that only starts in round 10, on some objects of one class, is caught; no other record differs, also not the 30 that something else replaced in round 16");
    printf("        ... it went unnoticed for %d record(s) of that class until the one-in-32 check met it%s\n", wrongLate,
           caughtIn < 0 ? " (NOT caught within these rounds)" : "; from then on that class stays with the game");
    printf("        16 rounds of %d actors: the game's own way %.0f ms, with the fix %.0f ms (stand-in objects: says nothing about the game)\n", n, ms[0], ms[1]);
    {   // The game unloads a class and loads another one to the same address. The fix had moved objects of the old class for three
        // rounds; every object of the new one is changed by a later actor's event, so not one of them may be moved.
        static Obj* pair[600]; int m = 0;
        for (int i = 0; i < 300; ++i) { Obj* x = New(7); Obj* y = New(0); y->meddles = x; y->meddleFrom = 1 << 30; pair[m++] = x; pair[m++] = y; }
        int wrongOld = 0, wrongNew = 0, movedOld = 0, bothNew = 0, differNew = 0, movedNew = 0, jobsAgain = 0, wrongAgain = 0;
        for (g_roundNo = 100; g_roundNo < 108; ++g_roundNo) {
            if (g_roundNo == 103) { At<uint64_t>(g_cls[7], 0x18) = 0x7777; for (int i = 1; i < m; i += 2) pair[i]->meddleFrom = 0; }
            if (g_roundNo == 106) At<int32_t>(g_cls[7], 0xC) = 999;  // the class that differed is unloaded and loaded again (same name, another place in the object table)
            saved = static_cast<uint32_t*>(realloc(saved, static_cast<size_t>(g_numAll) * 4));
            for (int i = 0; i < g_numAll; ++i) saved[i] = g_all[i]->state;
            Collect(maps[0], pair, m, 0);
            for (int i = 0; i < g_numAll; ++i) g_all[i]->state = saved[i];
            Collect(maps[1], pair, m, 1);
            const GatherStats& g = LastGather();
            int wrong = 0;
            for (int i = 0; i < m; ++i) wrong += !SameRecord(Lookup(maps[0], pair[i]->guid), Lookup(maps[1], pair[i]->guid));
            if (g_roundNo < 103) { wrongOld += wrong; movedOld += g.moved; }
            else if (g_roundNo < 106) { wrongNew += wrong; bothNew += g.equal + g.differ; differNew += g.differ; movedNew += g.moved; }
            else { wrongAgain += wrong; jobsAgain += g.jobs; }
        }
        // (The 300 actors of class 0 between them are not moved in either half: class 0 is out since the replaced records of round 16.)
        CHECK(wrongOld == 0 && movedOld > 500 && wrongNew == 0 && bothNew == 300 && differNew == 300 && movedNew == 0,
              "another class at the address of one that was moved before starts from nothing: %d objects of the old class were moved; of the new one all %d are done both ways first, %d differ, none is moved (%d), and no record differs",
              movedOld, bothNew, differNew, movedNew);
        CHECK(wrongAgain == 0 && jobsAgain == 0, "a class that ever gave other bytes stays with the game for good, also when it is unloaded and loaded again (%d objects of it taken)", jobsAgain);
    }
    {   // What the state file remembers of all that: classes gave other bytes with setting 1, so the next start leaves the step off.
        char t[128] = {}, ver[32] = {}; DWORD got = 0; unsigned a = 0, b = 0; long count = -1; int off = -1;
        HANDLE f = CreateFileW(statePath, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
        if (f != INVALID_HANDLE_VALUE) { ReadFile(f, t, sizeof t - 1, &got, nullptr); CloseHandle(f); }
        const bool written = sscanf(t, "%x %x %31s %ld %d", &a, &b, ver, &count, &off) == 5 && off == 1;
        const bool onNow = !GatherIsOff();
        SetVerifyState(statePath);  // as the next start of the game does
        const bool offThen = GatherIsOff();
        Collect(maps[1], actors, n, 1);
        const int taken = LastGather().jobs;
        GatherOffResetForTest();
        CHECK(written && onNow && offThen && taken == 0, "a class that gave other bytes is remembered in the state file: the step goes on in this session and stays off from the next start (%d objects taken then)", taken);
    }
    {   // A game that leaves out a component which has no bytes yet (this one adds it either way). The bytes made later would have
        // no place: the fix must notice that before the record goes into the map, and stay off from then on.
        static Obj* odd[128]; int m = 0;
        for (int i = 0; i < 64; ++i) { Obj* x = New(2); x->comps[0] = New(1); x->numComps = 1; x->filters = true; odd[m++] = x; }
        Collect(maps[0], odd, m, 0);
        Collect(maps[1], odd, m, 1);
        const GatherStats g = LastGather();
        int wrong = 0;
        for (int i = 0; i < m; ++i) wrong += !SameRecord(Lookup(maps[0], odd[i]->guid), Lookup(maps[1], odd[i]->guid));
        Collect(maps[1], odd, m, 1);
        CHECK(g.misplaced == 1 && wrong == 1 && GatherIsOff() && LastGather().jobs == 0,
              "a record whose place for an object's bytes is missing is noticed when it goes into the map: %d record lacks one component, then the step is off for good (%d objects taken afterwards)", wrong, LastGather().jobs);
    }
    g_cfg.saveGather = 0;
}
}  // namespace gt

}  // namespace

// SaveQuietFinish, with the allocator's own function for big blocks (12e3a40) and real memory from Windows.
void QuietFree()
{
    puts("-- big blocks go back to Windows on a thread of ours (SaveQuietFinish)");
    CHECK(InstallQuietFree(), "the two places in the allocator are found and redirected");
    struct { struct { void* at; size_t size; } block[64]; int32_t n; size_t total; } cache = {};
    auto give = [&](void* p, size_t size) {
        Fn<void (*)(void*, void*, size_t, uint32_t, uint32_t, void*, int32_t*, size_t*, bool)>(0x12E3A40)(nullptr, p, size, 64, 64u << 20, cache.block, &cache.n, &cache.total, false);
    };
    auto make = [](size_t size) { return VirtualAlloc(nullptr, size, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE); };
    auto there = [](void* p) { MEMORY_BASIC_INFORMATION m; return VirtualQuery(p, &m, sizeof m) && m.State != MEM_FREE; };
    auto idle = [] { for (int i = 0; i < 5000 && !QuietFreeIdle(); ++i) Sleep(1); return QuietFreeIdle(); };
    const size_t big = 60u << 20, small = 12u << 20;
    g_cfg.saveQuietFinish = 0;
    void* a = make(big); give(a, big);
    CHECK(!there(a), "switched off: a block of 60 MB is gone when the allocator's function returns, as in the game");
    g_cfg.saveQuietFinish = 1;
    HoldQuietFree(true);
    void* b[6]; for (void*& p : b) { p = make(big); memset(p, 1, 1 << 20); }
    for (void* p : b) give(p, big);
    int waiting = 0; for (void* p : b) waiting += there(p);
    CHECK(waiting == 4 && there(b[0]) && !there(b[4]) && !there(b[5]), "switched on: 4 of 6 such blocks wait (at most 256 MB), their addresses stay taken; the others go at once");
    HoldQuietFree(false);
    bool gone = idle(); for (void* p : b) gone = gone && !there(p);
    CHECK(gone, "... and a moment later all are gone");
    void* c[8]; for (void*& p : c) { p = make(small); give(p, small); }
    const bool emptied = idle(); int left = 0; for (void* p : c) left += there(p);
    CHECK(emptied && left == 5 && cache.n == 5 && cache.total == 5 * small && !there(c[0]) && !there(c[2]) && there(c[3]) && cache.block[0].at == c[3],
          "blocks of 12 MB: the allocator keeps the newest 5 (64 MB), those it pushes out are gone");
    HoldQuietFree(true);
    void* d = make(big); give(d, big);
    void* e = make(big);
    CHECK(there(d) && e != d, "a block that waits is not handed out again by Windows");
    // No memory: the allocator's own function asks for more than Windows can give, while d waits and our thread is held for 50 ms.
    HANDLE go = CreateThread(nullptr, 0, [](void*) -> DWORD { Sleep(50); HoldQuietFree(false); return 0; }, nullptr, 0, nullptr);
    int32_t none = 0; size_t nothing = 0;
    void* f = Fn<void* (*)(void*, size_t, uint32_t, void*, void*, int32_t*, size_t*)>(0x12DBD60)(nullptr, static_cast<size_t>(1) << 50, 64u << 20, cache.block, cache.block, &none, &nothing);
    CHECK(!f && !there(d), "when Windows has no memory left, the waiting blocks are gone before the allocator gives up");
    WaitForSingleObject(go, INFINITE); CloseHandle(go);
    HoldQuietFree(false); idle();
    VirtualFree(e, 0, MEM_RELEASE);
    for (int i = 0; i < cache.n; ++i) VirtualFree(cache.block[i].at, 0, MEM_RELEASE);
}

int main(int argc, char** argv)
{
    setvbuf(stdout, nullptr, _IONBF, 0);
    if (argc < 4) { puts("usage: selftest <game exe> <save> <marks> [elsewhere]"); return 1; }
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
    if (h && argc > 4 && !strcmp(argv[4], "elsewhere")) {  // have Windows map the exe at another place than it gives it by itself
        const uint8_t* m = reinterpret_cast<const uint8_t*>(h);
        int32_t pe; memcpy(&pe, m + 0x3C, 4);
        uint32_t size; memcpy(&size, m + pe + 0x50, 4);  // SizeOfImage
        FreeLibrary(h);
        const void* held = VirtualAlloc(h, size, MEM_RESERVE, PAGE_NOACCESS);
        h = LoadLibraryExA(argv[1], nullptr, DONT_RESOLVE_DLL_REFERENCES);
        printf("exe moved away from %p (%s)\n", static_cast<const void*>(m), held ? "that place is held" : "could not hold that place");
    }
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
    {   // with SaveReserve the buffers of the pieces are kept from save to save and made big enough in one step: also without that
        Set(1, 1, 0); g_cfg.saveKeepBuffers = 0;
        Array out = {}; const double ms = Best(6, &out);
        const bool same = Same(out, stock);
        CHECK(same, "%-19s %.1f ms (%.1fx), %s", "buffers not kept", ms, stockMs / ms, same ? "bytes identical" : "BYTES DIFFER");
        _aligned_free(out.data);
        g_cfg.saveKeepBuffers = 1;
        Array out2 = {}; Best(3, &out2);
        CHECK(Same(out2, stock), "and kept again: bytes identical");
        _aligned_free(out2.data);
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
    {   // SaveWarmup makes the archives of a save by itself. Compared here with those the game's SaveGameToMemory has just made.
        static int match; match = -1;
        g_objVt[0xC8 / 8] = reinterpret_cast<void*>(+[](void*, void* ar) { match = WarmArchivesMatch(At<void*>(ar, 0x90), ar); });
        Run r = Save(); Release(r);
        CHECK(match == 1, "the archives of SaveWarmup are in the state of the save's own (%d)", match);
        g_objVt[0xC8 / 8] = reinterpret_cast<void*>(&ReplaySerialize);
    }
    QuietFree();
    gt::Test();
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
