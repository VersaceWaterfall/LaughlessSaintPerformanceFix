// SaveParallel: 98.6 % of a save is one map, RecordMap: 15,000+ records that have nothing to do with each other. The game writes
// them one after the other on the game thread. This lets several threads write them at the same time.
//
// How the bytes stay the same: the game's own FMapProperty::SerializeItem still writes the start of the map (for an empty map);
// only the number of records is then put in. Each thread has its own set of the game's archive objects, made by the game's own
// constructors and in the same state as the one of the save, and calls the game's own code for each key and value, in the order
// of the map, 64 records at a time. A record says how long its parts are, never where in the file it is, so the pieces can be put
// one after another. The game thread works along and waits, so nothing can change the records meanwhile, as before.
//
// Checks: anything that is not exactly as expected (kind and state of the archives, an error flag) = the map is written again the
// game's own way. After every save two pieces, others each time, are made once more through the save's own archives, without the name
// memo, and compared; the first big saves are compared as a whole (VerifySaves).
//
// SaveReuse: between two saves nearly all records stay as they are (15,229 of 15,250 between two saves of a real game). The bytes
// the game's code made of each record are kept, and with them what they were made from. At the next save a record whose content
// compares equal, byte for byte, gets its kept bytes; only the others go through the game's code again. See save_reuse.h for the
// comparison. Here: the game's own description of the record must be the one the comparison knows (CheckLayout), the archives
// must be in the state they were in when the bytes were made, the save must run on the game thread, and in every 64 records one
// that compared equal is written by the game's code all the same and must give the kept bytes.
#include "save.h"
#include "save_reuse.h"
#include <stdio.h>

namespace lpf {
#ifdef LPF_SELFTEST
void (*g_helperInit)() = nullptr;  // tests/selftest.cpp: a helper thread gets the game's thread-local block
#endif
#ifdef LPF_BENCH
volatile LONG g_testFault = 0;  // tests/ingame_bench.cpp: 1 = a wrong byte in every piece, 2 = in one piece, 3 = an archive error
#endif
namespace {
using MapFn = void (*)(void* prop, void* slot, void* value, const void* defaults);
using CtorFn = void* (*)(void* self);
using ProxyFn = void* (*)(void* self, void* inner, uint8_t loadIfFindFails);
using WrapFn = void* (*)(void* self, void* archive);
using BoolFn = void (*)(void* self, uint8_t v);
struct PropScope { void* ar; void* prop; };  // FSerializedPropertyScope
using ScopeFn = void (*)(PropScope*);
using GrowFn = int32_t (*)(uint32_t size, uint32_t align, int32_t count, void* alloc, int32_t* num, int32_t* max);
using FreeFn = void (*)(void*);

constexpr int kKeyProp = 0x70, kValueProp = 0x78, kValueOffset = 0x80, kStride = 0x94, kMapFlags = 0x98, kPropFlags = 0x38;
constexpr int kSerializeItem = 0xC0;
constexpr int kState = 0x28, kStateLen = 0x30;       // the plain part of FArchiveState: flags, limits, versions
constexpr int kGuard = 0x2C;                         // bit 0: cleared while a map is written, by the game's own code too
constexpr uint64_t kOverridable = 0x0200000000000000;
constexpr int kMinPairs = 2000, kPairs = 64, kMaxHelpers = 15;
// FField, FProperty, FStructProperty / FArrayProperty, UStruct (the patterns of InstallParallelSave contain +70 and +78 for a map)
constexpr size_t kFieldClass = 8, kFieldNext = 0x18, kElemSize = 0x34, kPropOffset = 0x44, kStructOf = 0x70, kArrayInner = 0x78;
constexpr size_t kClassName = 8, kObjectName = 0x18, kSuper = 0x40, kChildProps = 0x50, kStructSize = 0x58;
constexpr int kNameSlot = 0x168 / 8;
constexpr int kRecordMap = 0x38;                     // UNarrativeSave::RecordMap

MapFn g_mapOrig;
CtorFn g_archiveCtor, g_archiveDtor, g_proxyDtor, g_fastDtor;
ProxyFn g_fastCtor;
WrapFn g_wrapCtor;
BoolFn g_setSaving;
ScopeFn g_push, g_pop;
void** g_fastVt;     // the game's own archive around the engine's, made by UNarrativeSave::Serialize
ParallelStats g_last;
bool g_busy = false;  // the thread in g_active is in WriteMap: a big map inside a record must not start a second round on g_job
const char* volatile g_why = "";  // why the last map went the game's own way

struct Piece { Array bytes = {}; Piece* next = nullptr; };

// One thread's archives: memory writer <- names as text <- the game's own, and the memo.
struct Worker {
    alignas(16) uint8_t mem[0x100], proxy[0x100], fast[0x180], wrap[0x40];
    uint8_t memState[8], proxyState[8], fastState[8];
    Memo memo; void* slot = nullptr;
    Array one = {};  // SaveReuse: a single record, for the check
};
constexpr int kWarm = kMaxHelpers + 1;
Worker g_worker[kMaxHelpers + 2];  // 0 = the game thread, kWarm = SaveWarmup

struct Job {
    void *prop, *slot, *mainMem, *mainProxy, *mainFast;
    uint8_t* data; int32_t stride, valueOffset;
    const int32_t* index; int count, chunks;
    Array* out;
    volatile LONG next, failed; volatile LONG64 hits, misses;
    // Putting the pieces in order: under `lock`.
    SRWLOCK lock; int placed; int64_t total; volatile LONG copying;
    Piece** ready; int32_t* at;  // at[chunks] = the end
    Piece* spare;
    const int32_t* size;         // SaveKeepBuffers: what each chunk took in the save before (0 = not known); nullptr = off
    // SaveReuse
    bool reuse; int turn;
    volatile LONG wrong;  // a kept record's bytes are not what the game's code makes of it
    volatile LONG64 reused, made, lost, checked;
} g_job;

// ---- SaveReuse: one block per place in the map (see save_reuse.h); only touched during a save, each place by one thread ----
reuse::Kept** g_kept = nullptr; int g_keptRoom = 0;
HANDLE g_heap = nullptr;
void* g_layoutOf = nullptr; bool g_layoutOk = false;  // the map property CheckLayout looked at last, and what it found
struct KeptFor { void* prop; int32_t stride, valueOffset; uint8_t state[3][kStateLen]; } g_keptFor;  // what the kept bytes were made with
int g_saveTurn = 0;

void DropKept()
{
    if (g_heap) HeapDestroy(g_heap);
    g_heap = nullptr;
    free(g_kept); g_kept = nullptr; g_keptRoom = 0;
}

void* BoolSlot(void* o, int off) { return At<void*>(Vt(o), off); }

// Flags, limits and versions. The constructor sets only bits 0-2 of +2C (and [rcx+2Ch],0F8h) and nothing up to +30: the rest is
// whatever was on the stack. Bit 0 is the guard, cleared here already.
bool SameState(const void* a, const void* b)
{
    uint8_t x[kStateLen], y[kStateLen];
    memcpy(x, static_cast<const uint8_t*>(a) + kState, kStateLen); memcpy(y, static_cast<const uint8_t*>(b) + kState, kStateLen);
    x[4] &= 6; y[4] &= 6;
    memset(x + 5, 0, 3); memset(y + 5, 0, 3);
    return !memcmp(x, y, kStateLen);
}

bool Open(Worker& w)
{
    memset(w.mem, 0, sizeof w.mem + sizeof w.proxy + sizeof w.fast + sizeof w.wrap);
    // As SaveGameToMemory does it.
    g_archiveCtor(w.mem);
    At<void**>(w.mem, 0) = g_sites.writerVt;
    g_setSaving(w.mem, 1);
    reinterpret_cast<BoolFn>(BoolSlot(w.mem, 0xF8))(w.mem, 1);  // SetIsPersistent
    const bool warm = &w == &g_worker[kWarm];  // SaveWarmup: there is no save whose state could be taken over; see Warm
    if (!warm) memcpy(w.mem + kState, static_cast<uint8_t*>(g_job.mainMem) + kState, kStateLen);
    reinterpret_cast<ProxyFn>(g_sites.proxyCtor)(w.proxy, w.mem, warm ? 0 : At<uint8_t>(g_job.mainProxy, 0x98));
    // As UNarrativeSave::Serialize does it. Its own name cache (+A0, +A8) stays off: the memo does the same.
    g_fastCtor(w.fast, w.proxy, 0);
    At<void**>(w.fast, 0) = g_fastVt;
    At<int32_t>(w.fast, 0xD4) = 0x80; At<int32_t>(w.fast, 0xD8) = -1;
    g_wrapCtor(w.wrap, w.fast);
    w.slot = At<void*>(w.wrap, 0x18);
    if (!warm) w.memo.Reset();
    At<uint8_t>(w.fast, kGuard) &= 0xFE;
    memcpy(w.memState, w.mem + kState, 8); memcpy(w.proxyState, w.proxy + kState, 8); memcpy(w.fastState, w.fast + kState, 8);
    // The state must be the one of the save's own archives.
    const bool same = warm || (SameState(w.proxy, g_job.mainProxy) && SameState(w.fast, g_job.mainFast));
    if (!same) g_why = "the state of the archives";
    PropScope map = {w.fast, g_job.prop};
    g_push(&map);
    return same;
}
bool Close(Worker& w)
{
    PropScope map = {w.fast, g_job.prop};
    g_pop(&map);
    // Flags as they were? (an error sets one)
    const bool clean = !memcmp(w.memState, w.mem + kState, 8) && !memcmp(w.proxyState, w.proxy + kState, 8) && !memcmp(w.fastState, w.fast + kState, 8);
    if (!clean) g_why = "an archive reported an error";
    g_fastDtor(w.fast); g_proxyDtor(w.proxy); g_archiveDtor(w.mem);
    memset(w.mem, 0, sizeof w.mem);
    return clean;
}

void WriteItem(void* ar, void* slot, void* prop, uint8_t* item)
{
    PropScope s = {ar, prop};
    g_push(&s);
    reinterpret_cast<MapFn>(BoolSlot(prop, kSerializeItem))(prop, slot, item, nullptr);
    g_pop(&s);
}
// SaveReuse: as WriteChunk, on a helper's archives. A record that is as it was when its bytes were made gets those bytes.
void WriteChunkReuse(Worker& w, int chunk, Array* out)
{
    Job& j = g_job;
    out->num = 0;
    At<Array*>(w.mem, kMemArray) = out;
    At<int64_t>(w.mem, kMemOffset) = 0;
    void *key = At<void*>(j.prop, kKeyProp), *value = At<void*>(j.prop, kValueProp);
    const int first = chunk * kPairs, end = first + kPairs < j.count ? first + kPairs : j.count;
    int check = first + (j.turn + chunk * 7) % kPairs;  // from here on, the first one that compares equal is checked
    int64_t reused = 0, made = 0, lost = 0, checked = 0;
    for (int i = first; i < end; ++i) {
        const int32_t place = j.index[i];
        uint8_t* pair = j.data + static_cast<int64_t>(place) * j.stride;
        uint8_t* record = pair + j.valueOffset;
        reuse::Kept*& k = g_kept[place];
        if (k && reuse::Unchanged(k, pair, record)) {
            if (i >= check) {
                check = j.count;
                w.one.num = 0;
                At<Array*>(w.mem, kMemArray) = &w.one; At<int64_t>(w.mem, kMemOffset) = 0;
                WriteItem(w.fast, w.slot, key, pair);
                WriteItem(w.fast, w.slot, value, record);
                const bool same = static_cast<uint32_t>(w.one.num) == k->len && !memcmp(w.one.data, k->Bytes(), k->len);
                At<Array*>(w.mem, kMemArray) = out; At<int64_t>(w.mem, kMemOffset) = out->num;
                if (!same) { InterlockedExchange(&j.wrong, 1); InterlockedExchange(&j.failed, 1); return; }
                ++checked;
            }
            reinterpret_cast<void (*)(void*, const void*, int64_t)>(g_sites.writerSerialize)(w.mem, k->Bytes(), k->len);
            ++reused;
            continue;
        }
        const int32_t at = out->num;
        WriteItem(w.fast, w.slot, key, pair);
        WriteItem(w.fast, w.slot, value, record);
        k = reuse::Keep(g_heap, k, pair, record, out->data + at, static_cast<uint32_t>(out->num - at));
        ++made;
        if (!k) ++lost;
#ifdef LPF_BENCH
        // 4: every kept record is wrong (the check in each chunk must notice); 5: one is, and not where the pieces are checked
        if (k && (g_testFault == 4 || (g_testFault == 5 && i == 100 * kPairs + 5))) k->Bytes()[0] ^= 1;
#endif
    }
    InterlockedExchangeAdd64(&j.reused, reused); InterlockedExchangeAdd64(&j.made, made);
    InterlockedExchangeAdd64(&j.lost, lost); InterlockedExchangeAdd64(&j.checked, checked);
}

void WriteChunk(void* mem, void* ar, void* slot, int chunk, Array* out)
{
    out->num = 0;
    At<Array*>(mem, kMemArray) = out;
    At<int64_t>(mem, kMemOffset) = 0;
    void *key = At<void*>(g_job.prop, kKeyProp), *value = At<void*>(g_job.prop, kValueProp);
    const int end = chunk * kPairs + kPairs < g_job.count ? chunk * kPairs + kPairs : g_job.count;
    for (int i = chunk * kPairs; i < end; ++i) {
        uint8_t* pair = g_job.data + static_cast<int64_t>(g_job.index[i]) * g_job.stride;
        WriteItem(ar, slot, key, pair);
        WriteItem(ar, slot, value, pair + g_job.valueOffset);
    }
}

Piece* TakePiece()
{
    AcquireSRWLockExclusive(&g_job.lock);
    Piece* p = g_job.spare;
    if (p) g_job.spare = p->next;
    ReleaseSRWLockExclusive(&g_job.lock);
    return p ? p : static_cast<Piece*>(calloc(1, sizeof(Piece)));
}

// A finished piece: it, and those that waited for it, get their place in the save and are copied there.
void Place(int chunk, Piece* p)
{
    Job& j = g_job;
    AcquireSRWLockExclusive(&j.lock);
    j.ready[chunk] = p;
    const int first = j.placed;
    while (j.placed < j.chunks && j.ready[j.placed]) { j.at[j.placed] = static_cast<int32_t>(j.total); j.total += j.ready[j.placed]->bytes.num; ++j.placed; }
    const int last = j.placed;
    if (j.total > 0x70000000) InterlockedExchange(&j.failed, 1);
    else if (j.total > j.out->max) {
        // Not enough room (the first save since the start, or many new actors): guess the size from what is done.
        while (j.copying) YieldProcessor();
        const int64_t guess = j.total + j.total / j.placed * (j.chunks - j.placed + 4);
        j.out->num = j.at[first];
        reinterpret_cast<GrowFn>(g_sites.grow)(1, 1, static_cast<int32_t>((guess > 0x70000000 ? j.total : guess) - j.out->num), j.out, &j.out->num, &j.out->max);
    }
    const bool copy = !j.failed && last > first;
    if (copy) InterlockedIncrement(&j.copying);
    ReleaseSRWLockExclusive(&j.lock);
    if (!copy) return;
    for (int c = first; c < last; ++c) memcpy(j.out->data + j.at[c], j.ready[c]->bytes.data, static_cast<size_t>(j.ready[c]->bytes.num));
    InterlockedDecrement(&j.copying);
    AcquireSRWLockExclusive(&j.lock);
    for (int c = first; c < last; ++c) { j.ready[c]->next = j.spare; j.spare = j.ready[c]; j.ready[c] = nullptr; }
    ReleaseSRWLockExclusive(&j.lock);
}

// SaveKeepBuffers: the piece gets room for what this chunk took in the save before, in one step and with nothing to move. (A
// buffer that has to grow while it is written moves what is in it each time, and a fresh one is fresh memory from Windows.)
void Reserve(Piece* p, int chunk)
{
    const int32_t want = g_job.size ? g_job.size[chunk] : 0;
    if (want <= 0 || p->bytes.max >= want) return;
    if (p->bytes.data) reinterpret_cast<FreeFn>(g_sites.free)(p->bytes.data);
    p->bytes = {};
    reinterpret_cast<GrowFn>(g_sites.grow)(1, 1, want + want / 16 + 1024, &p->bytes, &p->bytes.num, &p->bytes.max);
    p->bytes.num = 0;
}

void Work(Worker& w)
{
    if (!Open(w)) InterlockedExchange(&g_job.failed, 1);
    while (!g_job.failed) {
        const int c = InterlockedIncrement(&g_job.next) - 1;
        if (c >= g_job.chunks) break;
        Piece* p = TakePiece();
        if (!p) { InterlockedExchange(&g_job.failed, 1); break; }
        Reserve(p, c);
        if (g_job.reuse) WriteChunkReuse(w, c, &p->bytes);
        else WriteChunk(w.mem, w.fast, w.slot, c, &p->bytes);
#ifdef LPF_BENCH
        if (g_testFault == 1 || (g_testFault == 2 && c == 100)) p->bytes.data[p->bytes.num / 2] ^= 1;
        if (g_testFault == 3 && c == 100) w.mem[kState + 1] |= 2;
#endif
        Place(c, p);
    }
    if (!Close(w)) InterlockedExchange(&g_job.failed, 1);
    InterlockedExchangeAdd64(&g_job.hits, w.memo.hits); InterlockedExchangeAdd64(&g_job.misses, w.memo.misses);
}

// ---- helper threads: asleep except during a save. g_seats = helpers still wanted | helpers at work << 16 ----
HANDLE g_wake; int g_helpers = 0;
volatile LONG g_seats = 0;
void (*volatile g_task)(int) = nullptr;  // what the helpers do instead of Work (RunHelpers); set while no seat is free or taken
DWORD WINAPI Helper(void* arg)
{
    Worker& w = *static_cast<Worker*>(arg);
#ifdef LPF_SELFTEST
    if (g_helperInit) g_helperInit();
#endif
    for (;;) {
        WaitForSingleObject(g_wake, INFINITE);
        LONG s = g_seats;
        while (s & 0xFFFF) {
            const LONG was = InterlockedCompareExchange(&g_seats, s - 1 + 0x10000, s);
            if (was == s) {
                if (void (*task)(int) = g_task) task(static_cast<int>(&w - g_worker)); else Work(w);
                InterlockedExchangeAdd(&g_seats, -0x10000);
                break;
            }
            s = was;
        }
    }
}
int WantedHelpers()
{
    SYSTEM_INFO si; GetSystemInfo(&si);
    const int cpus = static_cast<int>(si.dwNumberOfProcessors), set = g_cfg.saveParallel;
    const int n = set > 1 ? set : cpus / 2 - 1;  // one per real core, without the game thread's
    return n > kMaxHelpers ? kMaxHelpers : n < 0 ? 0 : n;
}
bool StartHelpers(int n)
{
    if (!g_wake && !(g_wake = CreateSemaphoreW(nullptr, 0, 1 << 20, nullptr))) return false;
    using NameFn = HRESULT(WINAPI*)(HANDLE, PCWSTR);
    static NameFn name = reinterpret_cast<NameFn>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "SetThreadDescription"));
    while (g_helpers < n) {
        HANDLE t = CreateThread(nullptr, 2 << 20, Helper, &g_worker[g_helpers + 1], STACK_SIZE_PARAM_IS_A_RESERVATION, nullptr);
        if (!t) break;
        SetThreadPriority(t, THREAD_PRIORITY_ABOVE_NORMAL);
        if (name) name(t, L"LPF save helper");
        CloseHandle(t);
        ++g_helpers;
    }
    return g_helpers > 0;
}

// ---- SaveReuse: is the record what save_reuse.h takes it for? Asked of the game's own description of it, once per map property.
bool Peek(const void* p, void* out, size_t n)
{
    SIZE_T got = 0;
    return p && ReadProcessMemory(GetCurrentProcess(), p, out, n, &got) && got == n;
}
template <class T> T Read(const void* p, size_t off) { T v = T(); Peek(static_cast<const uint8_t*>(p) + off, &v, sizeof v); return v; }

// The text of an engine name, by the game's own code through this worker's archives.
bool NameText(Worker& w, uint64_t name, char* out, int cap)
{
    w.one.num = 0;
    At<Array*>(w.mem, kMemArray) = &w.one; At<int64_t>(w.mem, kMemOffset) = 0;
    reinterpret_cast<void* (*)(void*, uint64_t*)>(Vt(w.proxy)[kNameSlot])(w.proxy, &name);
    const int32_t len = w.one.num >= 5 ? At<int32_t>(w.one.data, 0) : 0;  // with the 0 at the end; 16-bit characters have a negative one
    if (len < 1 || len >= cap || w.one.num != 4 + len) return false;
    memcpy(out, w.one.data + 4, static_cast<size_t>(len));
    return !out[len - 1];
}
bool IsClass(Worker& w, const void* field, const char* cls)
{
    char t[64];
    const void* c = Read<void*>(field, kFieldClass);
    return c && NameText(w, Read<uint64_t>(c, kClassName), t, sizeof t) && !strcmp(t, cls);
}
bool IsNamed(Worker& w, const void* object, const char* name)
{
    char t[64];
    return object && NameText(w, Read<uint64_t>(object, kObjectName), t, sizeof t) && !strcmp(t, name);
}
bool IsBytes(Worker& w, const void* inner) { return inner && IsClass(w, inner, "ByteProperty") && Read<int32_t>(inner, kElemSize) == 1 && !Read<void*>(inner, kStructOf); }  // no enum

struct Want { int32_t offset, size; const char* cls; };
// The fields of the struct must be exactly `want`; `found` gets them in that order.
bool Fields(Worker& w, const void* strukt, int32_t size, const Want* want, int n, const void** found)
{
    if (Read<int32_t>(strukt, kStructSize) != size || Read<void*>(strukt, kSuper)) return false;
    int seen = 0;
    for (int i = 0; i < n; ++i) found[i] = nullptr;
    for (const void* f = Read<void*>(strukt, kChildProps); f; f = Read<void*>(f, kFieldNext)) {
        if (++seen > n) return false;
        const int32_t off = Read<int32_t>(f, kPropOffset), sz = Read<int32_t>(f, kElemSize);
        int i = 0;
        while (i < n && (want[i].offset != off || found[i])) ++i;
        if (i == n || want[i].size != sz || !IsClass(w, f, want[i].cls)) return false;
        found[i] = f;
    }
    return seen == n;
}
bool CheckLayout(Worker& w)
{
    using namespace reuse;
    static const Want record[] = {{0x00, 16, "StructProperty"}, {0x10, 8, "NameProperty"}, {kMidAt, 0x60, "StructProperty"}, {0x80, 1, "BoolProperty"}, {0x81, 1, "BoolProperty"},
                                  {0x82, 1, "BoolProperty"}, {kMapName, 16, "StrProperty"}, {kClassAt, 0x28, "SoftClassProperty"}, {kComps, 16, "ArrayProperty"}, {kData, 16, "ArrayProperty"}};
    static const Want comp[] = {{0, 8, "NameProperty"}, {8, 16, "ArrayProperty"}};
    const Job& j = g_job;
    const void *key = At<void*>(j.prop, kKeyProp), *value = At<void*>(j.prop, kValueProp), *f[10], *c[2];
    if (j.valueOffset < kKeySize || j.stride < j.valueOffset + kValueSize) return false;
    if (!IsClass(w, key, "StructProperty") || Read<int32_t>(key, kElemSize) != kKeySize || !IsNamed(w, Read<void*>(key, kStructOf), "Guid")) return false;
    if (!IsClass(w, value, "StructProperty") || Read<int32_t>(value, kElemSize) != kValueSize) return false;
    const void* rec = Read<void*>(value, kStructOf);
    if (!rec || !Fields(w, rec, kValueSize, record, 10, f)) return false;
    if (Read<void*>(f[0], kStructOf) != Read<void*>(key, kStructOf) || !IsNamed(w, Read<void*>(f[2], kStructOf), "Transform")) return false;
    const void* inner = Read<void*>(f[8], kArrayInner);
    if (!inner || !IsClass(w, inner, "StructProperty") || Read<int32_t>(inner, kElemSize) != kCompSize) return false;
    const void* cs = Read<void*>(inner, kStructOf);
    if (!cs || !Fields(w, cs, kCompSize, comp, 2, c)) return false;
    return IsBytes(w, Read<void*>(c[1], kArrayInner)) && IsBytes(w, Read<void*>(f[9], kArrayInner));
}

void StateOf(const void* archive, uint8_t* out)  // as SameState compares it
{
    memcpy(out, static_cast<const uint8_t*>(archive) + kState, kStateLen);
    out[4] &= 6; memset(out + 5, 0, 3);
}

// SaveReuse in this save? Also lets go of what cannot be used any more. g_job is set up; `bits`: the map's places in use.
bool ReadyToReuse(int slots, const uint32_t* bits)
{
    Job& j = g_job;
    if (GetCurrentThreadId() != g_gameThread) return false;  // only where nothing else can change a record meanwhile
    if (!g_cfg.saveReuse || !KnownBuild()) { DropKept(); return false; }
    if (g_layoutOf != j.prop) {
        g_layoutOf = j.prop;
        Worker& w = g_worker[0];
        g_layoutOk = Open(w) && CheckLayout(w);
        g_layoutOk = Close(w) && g_layoutOk;
        Log("[save] SaveReuse: the game's description of a record is %s", g_layoutOk ? "as expected" : "NOT as expected; every record is written anew at each save, as before");
    }
    if (!g_layoutOk) { DropKept(); return false; }
    KeptFor now = {};
    now.prop = j.prop; now.stride = j.stride; now.valueOffset = j.valueOffset;
    StateOf(j.mainMem, now.state[0]); StateOf(j.mainProxy, now.state[1]); StateOf(j.mainFast, now.state[2]);
    if (g_kept && memcmp(&now, &g_keptFor, sizeof now)) {
        static int said = 0;
        if (said++ < 5) Log("[save] SaveReuse: this save is written with other settings than the one before; the kept records are let go");
        DropKept();
    }
    g_keptFor = now;
    if (!g_heap && !(g_heap = HeapCreate(0, 0, 0))) return false;
    if (slots > g_keptRoom) {
        const int room = slots + slots / 4 + 64;
        auto** t = static_cast<reuse::Kept**>(realloc(g_kept, static_cast<size_t>(room) * sizeof(void*)));
        if (!t) { DropKept(); return false; }
        memset(t + g_keptRoom, 0, static_cast<size_t>(room - g_keptRoom) * sizeof(void*));
        g_kept = t; g_keptRoom = room;
    }
    for (int i = 0; i < g_keptRoom; ++i)  // places that are empty now
        if (g_kept[i] && (i >= slots || !(bits[i >> 5] >> (i & 31) & 1))) { reuse::Drop(g_heap, g_kept[i]); g_kept[i] = nullptr; }
    return true;
}

// ---- SaveWarmup ----
// The class's map property at the place of UNarrativeSave::RecordMap. What is in the map is checked by CheckLayout.
void* RecordMapOf(Worker& w, const void* cls)
{
    for (int depth = 0; cls && depth < 8; ++depth, cls = Read<void*>(cls, kSuper)) {
        int n = 0;
        for (void* f = Read<void*>(cls, kChildProps); f && n < 500; f = Read<void*>(f, kFieldNext), ++n)
            if (Read<int32_t>(f, kPropOffset) == kRecordMap && Read<int32_t>(f, kElemSize) == 0x50 && IsClass(w, f, "MapProperty")) return f;
    }
    return nullptr;
}

// Fills g_kept as a save does, with the same code on the same kind of archives, one record after the other. No save is under way,
// so nothing is copied from its archives: they are made as SaveGameToMemory and UNarrativeSave::Serialize make theirs, and their
// state is noted with the kept bytes. A save whose own archives are in another state lets go of all of it (ReadyToReuse).
WarmResult Warm(void* save, double ms, WarmState& s)
{
    const int64_t end = Now() + static_cast<int64_t>(ms / TicksToMs(1));
    Worker& w = g_worker[kWarm];
    Job& j = g_job;
    const void* cls = At<void*>(save, 0x10);
    if (s.save != save || s.cls != cls) { s = WarmState(); s.save = save; s.cls = cls; s.turn = g_saveTurn; }
    // A save whose map went through WriteMap has done the rest. (One written the game's own way does not count; the warm-up goes on.)
    if (s.turn != g_saveTurn) { s.why = "a save was made meanwhile"; return WarmResult::stopped; }
    if (!s.prop) {
        j.prop = nullptr;
        w.memo.Reset();  // from here on it is kept from frame to frame: the text of a name never changes
        Open(w);
        s.prop = RecordMapOf(w, cls);
        if (!Close(w) || !s.prop) { s.why = "no map of records"; return WarmResult::stopped; }
    }
    uint8_t* map = static_cast<uint8_t*>(save) + kRecordMap;
    const int slots = At<int32_t>(map, 8);
    // The same conditions as in HookMap and WriteMap.
    if (slots - At<int32_t>(map, 0x34) < kMinPairs) { s.why = "a small save"; return WarmResult::stopped; }
    if ((At<uint8_t>(s.prop, kMapFlags) & 1) || (At<uint64_t>(s.prop, kPropFlags) & kOverridable) || slots > At<int32_t>(map, 0x28)) { s.why = "the map is not as expected"; return WarmResult::stopped; }
    const uint32_t* bits = At<uint32_t*>(map, 0x20) ? At<uint32_t*>(map, 0x20) : reinterpret_cast<uint32_t*>(map + 0x10);
    j.prop = s.prop; j.data = At<uint8_t*>(map, 0); j.stride = At<int32_t>(s.prop, kStride); j.valueOffset = At<int32_t>(s.prop, kValueOffset);
    Open(w);
    j.mainMem = w.mem; j.mainProxy = w.proxy; j.mainFast = w.fast;
    const bool ready = ReadyToReuse(slots, bits);
    void *key = At<void*>(j.prop, kKeyProp), *value = At<void*>(j.prop, kValueProp);
    int at = s.place;
    for (; ready && at < slots; ++at) {
        if (!(bits[at >> 5] >> (at & 31) & 1)) continue;
        if (Now() >= end) break;
        uint8_t *pair = j.data + static_cast<int64_t>(at) * j.stride, *record = pair + j.valueOffset;
        reuse::Kept*& k = g_kept[at];
        if (k && reuse::Unchanged(k, pair, record)) { ++s.same; continue; }
        w.one.num = 0;
        At<Array*>(w.mem, kMemArray) = &w.one; At<int64_t>(w.mem, kMemOffset) = 0;
        WriteItem(w.fast, w.slot, key, pair);
        WriteItem(w.fast, w.slot, value, record);
        k = reuse::Keep(g_heap, k, pair, record, w.one.data, static_cast<uint32_t>(w.one.num));
        ++s.made;
    }
    s.place = at;
    const bool clean = Close(w);
    j.mainMem = j.mainProxy = j.mainFast = nullptr;
    if (!clean) { DropKept(); s.why = g_why; return WarmResult::stopped; }
    if (!ready) { s.why = "SaveReuse cannot be used"; return WarmResult::stopped; }
    if (at < slots) return WarmResult::more;
    if (w.one.data) reinterpret_cast<FreeFn>(g_sites.free)(w.one.data);
    w.one = {};
    return WarmResult::done;
}

// Two pieces once more, on this thread, through the save's own archives (writing into a spare array meanwhile) and with every
// name converted the game's own way: what the game would have written there.
void* volatile g_rawMem = nullptr;
bool SpotCheck()
{
    static int turn = 0;
    Job& j = g_job;
    Piece* p = TakePiece();
    if (!p) return true;
    uint8_t before[8]; memcpy(before, static_cast<uint8_t*>(j.mainMem) + kState, 8);
    const int64_t offset = At<int64_t>(j.mainMem, kMemOffset);
    const uint8_t guard = At<uint8_t>(j.mainFast, kGuard);
    At<uint8_t>(j.mainFast, kGuard) = guard & 0xFE;
    g_rawMem = j.mainMem;
    PropScope map = {j.mainFast, j.prop};
    g_push(&map);
    bool same = true;
    for (int k = 0; k < 2 && same; ++k) {
        turn = (turn + 37) % j.chunks;  // 37: neighbours in time are far apart in the save
        const int c = k ? turn : j.chunks - 1 - turn;
        WriteChunk(j.mainMem, j.mainFast, j.slot, c, &p->bytes);
        same = p->bytes.num == j.at[c + 1] - j.at[c] && !memcmp(p->bytes.data, j.out->data + j.at[c], static_cast<size_t>(p->bytes.num));
    }
    g_pop(&map);
    g_rawMem = nullptr;
    At<uint8_t>(j.mainFast, kGuard) = guard;
    At<Array*>(j.mainMem, kMemArray) = j.out; At<int64_t>(j.mainMem, kMemOffset) = offset;
    same = same && !memcmp(before, static_cast<uint8_t*>(j.mainMem) + kState, 8);
    p->next = j.spare; j.spare = p;
    return same;
}

bool WriteMap(void* prop, void* slot, uint8_t* map, const void* defaults, void* fast, void* proxy, void* mem, int count)
{
    // The valid entries, in the map's order.
    static int32_t *index = nullptr, *at = nullptr, *size = nullptr; static Piece** ready = nullptr; static int room = 0;
    if (count > room) {
        free(index); free(at); free(ready);
        room = count + count / 4;
        index = static_cast<int32_t*>(malloc(static_cast<size_t>(room) * 4));
        at = static_cast<int32_t*>(malloc((static_cast<size_t>(room) / kPairs + 2) * 4));
        free(size); size = static_cast<int32_t*>(calloc(static_cast<size_t>(room) / kPairs + 2, 4));  // (nullptr: nothing is reserved)
        ready = static_cast<Piece**>(malloc((static_cast<size_t>(room) / kPairs + 2) * 8));
        if (!index || !at || !ready) { free(index); free(at); free(ready); index = at = nullptr; ready = nullptr; room = 0; return false; }
    }
    const int slots = At<int32_t>(map, 8);
    const uint32_t* bits = At<uint32_t*>(map, 0x20) ? At<uint32_t*>(map, 0x20) : reinterpret_cast<uint32_t*>(map + 0x10);
    g_why = "the map's list of entries";
    if (slots > At<int32_t>(map, 0x28)) return false;
    int n = 0;
    for (int i = 0; i < slots; ++i) if (bits[i >> 5] >> (i & 31) & 1) { if (n == count) return false; index[n++] = i; }
    if (n != count) return false;
    g_why = "no helper threads";
    const int helpers = WantedHelpers();
    if (!helpers || !StartHelpers(helpers)) return false;

    Array* out = At<Array*>(mem, kMemArray);
    const int32_t before = out->num;
    // The start of the map by the game itself, for an empty map: keys to remove, then the number of records.
    alignas(8) uint8_t none[0x50] = {};
    At<int32_t>(none, 0x2C) = 0x80; At<int32_t>(none, 0x30) = -1;
    g_mapOrig(prop, slot, none, defaults);
    auto undo = [&] { out->num = before; At<int64_t>(mem, kMemOffset) = before; return false; };
    g_why = "the start of the map";
    if (out->num != before + 8 || At<int64_t>(mem, kMemOffset) != out->num || At<int32_t>(out->data + before, 4) != 0) return undo();
    At<int32_t>(out->data + before, 4) = count;

    g_why = "out of memory";
    Job& j = g_job;
    j.prop = prop; j.slot = slot; j.mainMem = mem; j.mainProxy = proxy; j.mainFast = fast;
    j.data = At<uint8_t*>(map, 0); j.stride = At<int32_t>(prop, kStride); j.valueOffset = At<int32_t>(prop, kValueOffset);
    j.index = index; j.count = count; j.chunks = (count + kPairs - 1) / kPairs;
    j.out = out; j.next = 0; j.failed = 0; j.hits = 0; j.misses = 0;
    j.placed = 0; j.total = out->num; j.copying = 0; j.ready = ready; j.at = at;
    const bool keepBuffers = g_cfg.saveReserve && g_cfg.saveKeepBuffers;  // (the second: the test rig's switch)
    j.size = keepBuffers ? size : nullptr;
    memset(ready, 0, static_cast<size_t>(j.chunks) * 8);
    j.reuse = ReadyToReuse(slots, bits);
    j.turn = g_saveTurn++; j.wrong = 0; j.reused = 0; j.made = 0; j.lost = 0; j.checked = 0;
    MemoryBarrier();
    const int seats = helpers < g_helpers ? helpers : g_helpers;
    InterlockedExchange(&g_seats, seats);
    ReleaseSemaphore(g_wake, seats, nullptr);
    Work(g_worker[0]);
    // Nobody new; wait for those at work. A helper that has not woken up yet finds no seat and sleeps on.
    InterlockedAnd(&g_seats, static_cast<LONG>(0xFFFF0000));
    for (int spin = 0; g_seats; ++spin) if (spin < 2000) YieldProcessor(); else SwitchToThread();
    // Pieces left over after a failure go back to the spare ones.
    for (int c = 0; c < j.chunks; ++c) if (ready[c]) { ready[c]->next = j.spare; j.spare = ready[c]; ready[c] = nullptr; }
    // A few buffers are kept for the next save. (If Windows takes the processor from a thread, the pieces behind its one pile up.)
    // SaveKeepBuffers: all of them up to 64 and 48 MB, so that a save finds its buffers made and big enough.
    int kept = 0; int64_t keptBytes = 0;
    for (Piece** link = &j.spare; *link;) {
        Piece* p = *link;
        keptBytes += p->bytes.max;
        if (keepBuffers ? ++kept <= 64 && keptBytes <= (48ll << 20) : ++kept <= 3 * (seats + 1)) { link = &p->next; continue; }
        *link = p->next;
        if (p->bytes.data) reinterpret_cast<FreeFn>(g_sites.free)(p->bytes.data);
        free(p);
    }
    if (j.wrong) { g_why = "a check failed"; NoteMismatch("a record kept from the save before"); DropKept(); return undo(); }
    if (j.failed || j.placed != j.chunks) return undo();
    at[j.chunks] = static_cast<int32_t>(j.total);
    if (size) for (int c = 0; c < j.chunks; ++c) size[c] = at[c + 1] - at[c];
    out->num = static_cast<int32_t>(j.total);
    At<int64_t>(mem, kMemOffset) = j.total;
    g_last.threads = seats + 1; g_last.chunks = j.chunks;
    g_last.hits = j.hits; g_last.misses = j.misses;
    g_last.pieces = kept;
    g_last.reuse = j.reuse; g_last.reused = j.reused; g_last.made = j.made; g_last.lost = j.lost; g_last.checked = j.checked;
    const int64_t t = Now();
    if (!SpotCheck()) { g_why = "a check failed"; NoteMismatch("a piece of the save written in parallel"); g_last.threads = 0; DropKept(); return undo(); }
    g_last.checkMs = TicksToMs(Now() - t);
    return true;
}

void HookMap(void* prop, void* slot, void* value, const void* defaults)
{
    const LONG active = g_active;
    if (!active || static_cast<DWORD>(active) != GetCurrentThreadId() || g_busy || !g_cfg.saveParallel || g_broken) return g_mapOrig(prop, slot, value, defaults);
    // Only the big map of a save going into memory, at the end of it, through exactly the three archives known here.
    auto* map = static_cast<uint8_t*>(value);
    const int count = map ? At<int32_t>(map, 8) - At<int32_t>(map, 0x34) : 0;
    void* fast = At<void*>(At<void*>(slot, 0), 8);
    void* proxy = Vt(fast) == g_fastVt ? At<void*>(fast, kInnerArchive) : nullptr;
    void* mem = proxy && Vt(proxy) == g_sites.proxyVt ? At<void*>(proxy, kInnerArchive) : nullptr;
    const Array* out = mem && Vt(mem) == g_sites.writerVt ? At<Array*>(mem, kMemArray) : nullptr;
    const bool ours = out && count >= kMinPairs && !(At<uint8_t>(prop, kMapFlags) & 1) && !(At<uint64_t>(prop, kPropFlags) & kOverridable) &&
                      (!defaults || At<int32_t>(const_cast<void*>(defaults), 8) == At<int32_t>(const_cast<void*>(defaults), 0x34)) &&
                      (At<uint8_t>(fast, kArFlags0) & (kLoading | kSaving)) == kSaving && At<int64_t>(mem, kMemOffset) == out->num;
    const int64_t t = Now();
    g_busy = ours;
    const bool done = ours && WriteMap(prop, slot, map, defaults, fast, proxy, mem, count);
    g_busy = false;
    if (done) { g_last.ms = TicksToMs(Now() - t); return; }
    if (ours && !g_last.threads) Log("[save] the records were written the game's own way (%s)", g_why);
    g_mapOrig(prop, slot, value, defaults);
}
}  // namespace

void BeginParallelSave() { g_last = ParallelStats(); }
uint8_t* HelperMem(int h) { return g_worker[h].mem; }
uint8_t* HelperProxy(int h) { return g_worker[h].proxy; }
Memo& HelperMemo(int h) { return g_worker[h].memo; }
int RunHelpers(void (*task)(int))
{
    const int helpers = WantedHelpers();
    if (!helpers || !StartHelpers(helpers)) return 0;
    const int seats = helpers < g_helpers ? helpers : g_helpers;
    g_task = task;
    MemoryBarrier();
    InterlockedExchange(&g_seats, seats);
    ReleaseSemaphore(g_wake, seats, nullptr);
    task(0);
    // As in WriteMap: nobody new, then wait for those at work.
    InterlockedAnd(&g_seats, static_cast<LONG>(0xFFFF0000));
    for (int spin = 0; g_seats; ++spin) if (spin < 2000) YieldProcessor(); else SwitchToThread();
    g_task = nullptr;
    return seats + 1;
}
WarmResult WarmRecords(void* save, double ms, WarmState& s)
{
    const LONG tid = static_cast<LONG>(GetCurrentThreadId());
    if (static_cast<DWORD>(tid) != g_gameThread || !g_mapOrig || !g_cfg.saveParallel || !g_cfg.saveReuse || g_broken) return WarmResult::later;
    if (InterlockedCompareExchange(&g_active, tid, 0) != 0) return WarmResult::later;  // a save holds it, or a collecting
    if (g_broken) { InterlockedExchange(&g_active, 0); return WarmResult::later; }  // set by another thread since the look above
    g_busy = true;  // a map inside a record is written the game's own way, as in a save
    const WarmResult r = Warm(save, ms, s);
    g_busy = false;
    InterlockedExchange(&g_active, 0);
    return r;
}
#ifdef LPF_SELFTEST
bool WarmArchivesMatch(void* mem, void* proxy)
{
    Worker& w = g_worker[kWarm];
    g_job.prop = nullptr;
    Open(w);
    const bool same = SameState(w.mem, mem) && SameState(w.proxy, proxy);
    return Close(w) && same;
}
#endif
void DropKeptRecords() { DropKept(); }
const void* RecordMapProperty() { return g_layoutOk ? g_layoutOf : nullptr; }
const ParallelStats& LastParallel() { return g_last; }

bool WorkerArchive(void* mem, Memo** memo, bool* raw)
{
    if (mem == g_rawMem) { *raw = true; return true; }
    const size_t off = static_cast<size_t>(static_cast<uint8_t*>(mem) - reinterpret_cast<uint8_t*>(g_worker));
    if (off >= sizeof g_worker) return false;
    Worker& w = g_worker[off / sizeof(Worker)];
    *memo = &w.memo; *raw = false;
    return true;
}

bool InstallParallelSave()
{
    // FMapProperty::SerializeItem: starts with mov [rsp+10h],rdx (5 bytes); archive = [[slot]+8]; the overridable flag; the guard bit.
    uint8_t* map = FindCode("FMapProperty::SerializeItem", 0x15F2B60,
        "48 89 54 24 10 55 53 56 57 41 54 41 55 41 56 41 57 48 8D AC 24 38 FE FF FF 48 81 EC C8 02 00 00 48 8B 05 ?? ?? ?? ?? 48 33 C4 "
        "48 89 85 B0 01 00 00 48 8B F9 4C 89 4C 24 38 48 8D 8D 18 02 00 00 4C 89 44 24 30 4D 8B E1 E8 ?? ?? ?? ?? 48 8B 4F 38 4C 8B F8 "
        "48 8B 9D 18 02 00 00 48 89 45 A0 0F B6 70 28 48 B8 00 00 00 00 00 00 00 02 48 23 C8 41 0F B6 47 2C 88 45 A8 41 0F 95 C6 24 FE 41 88 47 2C");
    // ... its copy of the map's layout (+70, +78, +80, +90, +98)
    uint8_t* layout = FindCode("map layout", 0x15F2C1F,
        "F2 0F 10 8F 90 00 00 00 48 8B 54 24 30 0F 10 87 80 00 00 00 4C 8B 68 58 48 8B 47 70 48 89 45 40 48 8B 47 78 48 89 45 48 0F B6 87 98 00 00 00 "
        "88 45 70 F2 0F 11 4D 68 48 89 55 50 0F 11 45 58 40 F6 C6 40");
    // ... and its loop: the number of records (+8 less +34, 4 bytes), then per record the address and the two calls at vtable +C0
    uint8_t* count = FindCode("map count", 0x15F4B69, "F6 45 70 01 48 8B 45 50 8B 48 08 74 05 2B 48 24 EB 03 2B 48 34 89 4C 24 30 48 8B 03 4C 8B 48 08 49 8B 49 08");
    uint8_t* loop = FindCode("map loop", 0x15F4C10,
        "F6 45 70 01 74 21 48 8B 45 50 48 8B 08 F6 C1 01 74 07 48 C1 F9 18 48 03 C8 8B 45 6C 0F AF C6 4C 63 F0 4C 03 F1 EB 10 8B 45 6C 0F AF C6 4C 63 F0 "
        "48 8B 45 50 4C 03 30 48 8B 47 70 48 89 44 24 50 4C 89 7C 24 48 49 39 7F 70 74 0A 45 33 E4 4C 89 64 24 50 EB 0D 48 8D 4C 24 48 E8 ?? ?? ?? ?? "
        "45 33 E4 48 8B 4F 70 45 33 C9 4D 8B C6 48 8B D3 48 8B 01 FF 90 C0 00 00 00 48 8D 4C 24 48 E8 ?? ?? ?? ?? 48 8B 47 78 48 89 44 24 78 4C 89 7C 24 70 "
        "49 39 7F 70 74 07 4C 89 64 24 78 EB 0A 48 8D 4C 24 70 E8 ?? ?? ?? ?? 48 8B 4F 78 45 33 C9 4C 63 87 80 00 00 00 48 8B D3 4D 03 C6 48 8B 01 FF 90 C0 00 00 00");
    // The map's valid entries: number of bits +28, bits in the map (+10) or at the pointer +20.
    uint8_t* valid = FindCode("map valid index", 0x14F89C0, "F6 41 30 01 44 8B 12 48 8B 41 10 74 40");
    uint8_t* valid2 = FindCode("map valid index (2)", 0x14F8A12, "44 3B 50 28 7D 2E 4C 8B 40 20 48 83 C0 10 4D 85 C0 4C 0F 44 C0");
    // FSerializedPropertyScope: {archive, property}
    uint8_t* push = FindCode("push property", 0x151A9A0, "48 8B 51 08 48 85 D2 74 19 48 8B 09 4C 8B 42 38 49 C1 E8 23 41 80 E0 01 48 8B 01 48 FF A0 30 02 00 00 C3");
    uint8_t* pop = FindCode("pop property", 0x151A560, "48 8B 51 08 48 85 D2 74 19 48 8B 09 4C 8B 42 38 49 C1 E8 23 41 80 E0 01 48 8B 01 48 FF A0 38 02 00 00 C3");
    // FStructuredArchiveFromArchive: +8 archive, +10 the archive's address holder, +18 slot
    uint8_t* wrap = FindCode("archive wrapper", 0x14456A0, "48 8D 05 ?? ?? ?? ?? 48 89 49 10 48 89 01 48 8D 41 10 48 89 41 18 48 8B C1 48 89 51 08 C3");
    // SaveGameToMemory: constructor, vtable, offset 0, array, name; saving; persistent
    uint8_t* make = FindCode("save: archive", 0x2AA35EF,
        "E8 ?? ?? ?? ?? 48 8D 05 ?? ?? ?? ?? 48 C7 45 10 00 00 00 00 48 89 45 80 48 8D 4D 80 48 8B 85 E0 00 00 00 B2 01 48 89 45 20 48 89 7D 18 E8 ?? ?? ?? ?? "
        "48 8B 45 80 48 8D 4D 80 B2 01 FF 90 F8 00 00 00");
    uint8_t* drop = FindCode("save: end", 0x2AA36F6, "48 8D 4D 30 E8 ?? ?? ?? ?? 48 8B 4C 24 68 48 85 C9 74 05 E8 ?? ?? ?? ?? 48 8B 4C 24 58 48 85 C9 74 05 E8 ?? ?? ?? ?? "
        "48 8B 4C 24 40 48 85 C9 74 05 E8 ?? ?? ?? ?? 48 8D 4D 80 E8");
    // UNarrativeSave::Serialize: its archive at rsp+30 (rbp-D0): +98 = 0, +A0 name cache, +A8 the cache
    uint8_t* own = FindCode("NarrativeSave archive", 0x5A3D149,
        "E8 ?? ?? ?? ?? 66 0F 6F 05 ?? ?? ?? ?? 48 8D 05 ?? ?? ?? ?? 33 F6 48 89 44 24 30 48 3B DF 48 89 75 C8 48 8D 54 24 30 48 89 75 D8 48 8B CF 48 89 75 E0 "
        "0F 94 45 D0 48 89 75 F8 66 0F 7F 45 00 48 89 75 18 89 75 20 E8");
    uint8_t* ownEnd = FindCode("NarrativeSave archive end", 0x5A3D233, "48 8D 4C 24 30 E8 ?? ?? ?? ?? EB 08 48 8B CF E8");
    if (!map || !layout || !count || !loop || !valid || !valid2 || !push || !pop || !wrap || !make || !drop || !own || !ownEnd) return false;
    g_archiveCtor = reinterpret_cast<CtorFn>(Rip(make, 1, 5));
    g_setSaving = reinterpret_cast<BoolFn>(Rip(make + 0x2D, 1, 5));
    g_proxyDtor = reinterpret_cast<CtorFn>(Rip(drop + 4, 1, 5));
    g_archiveDtor = reinterpret_cast<CtorFn>(Rip(drop + 0x3A, 1, 5));
    g_fastCtor = reinterpret_cast<ProxyFn>(Rip(own, 1, 5));
    g_fastVt = reinterpret_cast<void**>(Rip(own + 13, 3, 7));
    g_fastDtor = reinterpret_cast<CtorFn>(Rip(ownEnd + 5, 1, 5));
    g_wrapCtor = reinterpret_cast<WrapFn>(wrap);
    g_push = reinterpret_cast<ScopeFn>(push); g_pop = reinterpret_cast<ScopeFn>(pop);
    // Cross-checks: the writer's vtable, and the functions the loop calls.
    if (reinterpret_cast<void**>(Rip(make + 5, 3, 7)) != g_sites.writerVt || Rip(loop + 0x5A, 1, 5) != push) { Log("[save] parallel: the code is not as expected"); return false; }
    InitializeSRWLock(&g_job.lock);
    g_mapOrig = reinterpret_cast<MapFn>(Detour(map, 5, reinterpret_cast<void*>(&HookMap)));
    return g_mapOrig != nullptr;
}
}  // namespace lpf
