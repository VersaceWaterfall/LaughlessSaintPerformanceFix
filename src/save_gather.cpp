// SaveGatherParallel (released with 2.3; [Fixes] SaveGatherParallel in the ini).
// The table of classes below is keyed by a class's address, and the game unloads classes while you travel: another class can
// later live at the same address. An entry therefore also holds who the class is (its name, its package's name, its place in the
// object table) and is checked against the class once in every collecting; if it is another class now, the entry starts from
// nothing. (Until 2026-12-30 it was not checked, and such a class inherited the old verdict: found in the game on 2026-12-29.)
//
// Before each save the game collects the state of every actor
// near the player (1,300 on a road, 4,000 in a town). Per actor it runs the actor's "prepare for save" events and then turns the
// actor, and each of its components, into bytes with their own Serialize, one after the other on the game thread. That last step
// is about two thirds of the time.
//
// This leaves the events where they are and moves the Serialize calls: an object is only noted when the game would turn it into
// bytes, and when the game has gone through all actors, the noted objects are turned into bytes by several threads at once, with
// archives made the way the game makes them, while the game thread works along and waits. The bytes then go into the records the
// game has put into its map meanwhile. The save itself is written after that, as before.
//
// Two things are different from the game's own way, and neither can be shown harmless by reading the game's code alone:
//  1. an object is turned into bytes after the events of ALL actors have run, not right after its own;
//  2. it happens on another thread, next to other objects being turned into bytes.
// So this is what it takes for an object to be moved:
//  - its class has only plain data in a save (numbers, names, texts as strings, references by path, structs and lists of those),
//    asked of the game's own description of the class; everything else stays with the game;
//  - the Serialize function of its class is on the list of those that were read and found to touch only their own object
//    (kReviewed: the four the game uses);
//  - the first objects of the class were done both ways, the game's own and this one, and gave the same bytes, and one object in
//    every few dozen is still done both ways for as long as the game runs. A class that ever differs goes back for good.
// Only records the game fills through the one call it uses for ordinary actors are touched: the player's own records are not,
// and a record the game merges with an older one gets its bytes before the merge.
// What remains: a class whose bytes differ only in rare situations can go unnoticed until the one-in-N check meets it.
// Settings: 0 off, 1 on, 2 everything both ways and compared, nothing moved (the game's bytes are always used; classes that are
// not plain are compared on the game thread only).
#include "save.h"
#include <stdio.h>

#ifdef LPF_RIG
namespace ue { struct Object; void NameOf(const Object* o, char* out, int cap); }
#endif

namespace lpf {
#ifdef LPF_SELFTEST
bool (*g_gatherAdmit)(void* cls, void* fn) = nullptr;  // tests/selftest.cpp: stands in for the two lists (stand-in classes have no description)
void* g_gatherTest[8];                                 // and how it reaches the hooks, see InstallGather
#endif

namespace {
using SerializeFn = void (*)(void* object, void* archive);
using CaptureFn = uint8_t (*)(void* subsystem, void* actor, uint8_t* record);
using AddFn = void* (*)(void* map, void* result, void** args, void* r9);
using MergeFn = void* (*)(uint8_t* old, uint8_t* record, void* actor);
using FindFn = int32_t (*)(void* map, uint32_t hash, const void* guid);
using HashFn = uint32_t (*)(const void* data, uint32_t len);
using CtorFn = void* (*)(void* self);
using ProxyFn = void* (*)(void* self, void* inner, uint8_t loadIfFindFails);
using BoolFn = void (*)(void* self, uint8_t v);
using GrowFn = int32_t (*)(uint32_t size, uint32_t align, int32_t count, void* alloc, int32_t* num, int32_t* max);
using FreeFn = void (*)(void*);

constexpr int kSerializeSlot = 0xC8 / 8, kPersistentSlot = 0xF8 / 8, kNameSlot = 0x168 / 8;  // UObject::Serialize(FArchive&); FArchive::SetIsPersistent; operator<<(FName&)
constexpr int kState = 0x28, kStateLen = 0x30;                        // as in save_parallel.cpp
constexpr int kRecComps = 0xC0, kRecBytes = 0xD0, kCompSize = 0x18;   // FNarrativeActorRecord, see save_reuse.h
constexpr int kPair = 0x100, kValue = 0x10;                           // the records map: a pair every 100h bytes, the record at +10h
constexpr uint32_t kWarmUp = 8, kSample = 32;                         // equal results before a class is moved; then one in so many is still compared
constexpr int kClasses = 4096, kBatch = 16, kMaxHelpers = 16;
// The game's description of its classes (UE 5.8): FField, FProperty, UStruct, UScriptStruct.
constexpr size_t kFieldClass = 8, kFieldNext = 0x18, kPropFlags = 0x38, kInner0 = 0x70, kInner1 = 0x78;
constexpr size_t kFieldClassName = 8, kObjectName = 0x18, kSuper = 0x40, kChildProps = 0x50, kStructFlags = 0xB0;
constexpr uint64_t kSaveGame = 0x01000000;                            // CPF_SaveGame
constexpr uint32_t kOwnSerialize = 0x800 | 0x40000;                   // STRUCT_SerializeNative, STRUCT_PostSerializeNative
// Serialize functions (RVA in the known game build) that were read in the game's code on 2026-12-30 and, while saving, only read
// their own object and write to the archive they are given:
//   025FF8C0  AActor::Serialize: four UsingCustomVersion calls on the archive, UObject::Serialize (15B7320: the class's tagged
//             properties, the lazy-pointer GUID under the engine's own lock, CountBytes), one bool into the archive. Everything
//             else in it is for loading or for cooking.
//   02833D90  UActorComponent::Serialize: UObject::Serialize, two UsingCustomVersion calls, then the list of properties its
//             construction script changed, read from a global map under the engine's shared lock, into the archive.
//   052BA6F0  one jump to 02833D90.
//   05C8C4B0  UNarrativeInventoryComponent::Serialize: 02833D90, and for a vendor's inventory it first sets a number in its own
//             object to 1 (HFVendorRecordVersion, +348h, which is saved) and puts the old value back afterwards. That is the one
//             write to an object in these four, and the reason for FirstTime below: two jobs for one object at the same time
//             could leave the 1 behind, so an object is never in two jobs of one collecting.
constexpr uint32_t kReviewed[] = {0x025FF8C0, 0x02833D90, 0x052BA6F0, 0x05C8C4B0};

CaptureFn g_capture; AddFn g_add; MergeFn g_merge; FindFn g_find; HashFn g_hash;
CtorFn g_ctor, g_memDtor, g_proxyDtor; ProxyFn g_proxyCtor; BoolFn g_setSaving;
bool g_installed = false;

struct Job {
    void* object; void* cls;
    int32_t comp;       // -1: the actor's own bytes; else the component's place in the record's SavedComponents
    int32_t place;      // the record's place in the map; -1: not in the map
    int32_t record;     // number of the record in this round
    uint8_t check;      // the game's code has written the bytes already: only compare
    uint8_t here;       // only on the game thread (a class that is not known to be plain; with setting 2 it is still compared)
    uint8_t result;     // 0 to do, 1 done / equal, 2 differs, 3 not to do: its record is gone
    uint8_t guid[16];
    Array out;          // the bytes, in memory from the game's allocator
};
Job* g_jobs = nullptr; int g_numJobs = 0, g_roomJobs = 0;

struct Class {
    void* cls; void* fn;
    uint64_t name, package; int32_t index;  // who lives at that address: UObject::NamePrivate, its outer's, UObject::InternalIndex
    uint32_t round;                         // the collecting in which that was last checked
    uint32_t seen, equal, differ, moved; uint8_t screened, plain, reviewed;
    uint32_t warm;                          // equal results of objects that were turned into bytes the way moved ones are (not `here`)
};
Class g_class[kClasses];
int g_numClasses = 0;         // entries in use. The table only grows (a class that is unloaded and loaded again comes back at another address): see BeginGather
uint32_t g_roundNo = 0;       // counts the collectings; classes only go away between frames, so one check per collecting is enough
uint32_t g_replaced = 0;      // entries that turned out to be another class
struct Who { uint64_t name, package; } g_differed[256]; int g_numDiffered = 0;  // classes that ever gave other bytes: by name, for good
constexpr size_t kObjIndex = 0xC, kObjName = 0x18, kObjOuter = 0x20;            // UObjectBase

bool Differed(uint64_t name, uint64_t package)
{
    if (g_numDiffered >= 256) return true;  // the list is full: nothing new is trusted any more
    for (int i = 0; i < g_numDiffered; ++i) if (g_differed[i].name == name && g_differed[i].package == package) return true;
    return false;
}
// The entry of a class that is alive right now (an object of it is being saved). Game thread, inside a collecting.
Class* ClassOf(void* cls)
{
    uint32_t i = static_cast<uint32_t>((reinterpret_cast<uintptr_t>(cls) * 0x9E3779B97F4A7C15ull) >> 52);  // 12 bits
    for (int n = 0; n < kClasses; ++n, i = (i + 1) & (kClasses - 1)) {
        Class& c = g_class[i];
        if (c.cls && c.cls != cls) continue;
        if (c.cls && c.round == g_roundNo) return &c;
        void* outer = At<void*>(cls, kObjOuter);
        const uint64_t name = At<uint64_t>(cls, kObjName), package = outer ? At<uint64_t>(outer, kObjName) : 0;
        const int32_t index = At<int32_t>(cls, kObjIndex);
        if (!c.cls || c.name != name || c.package != package || c.index != index) {  // new, or another class lives there now
            if (c.cls) ++g_replaced; else ++g_numClasses;
            c = Class();
            c.cls = cls; c.name = name; c.package = package; c.index = index;
            c.differ = Differed(name, package) ? 1 : 0;
        }
        c.round = g_roundNo;
        return &c;
    }
    return nullptr;
}

// One round = one run of the game's collecting function, on the game thread.
struct Round {
    bool on = false; LONG mode = 0; DWORD thread = 0;
    bool checkAll = false;     // nothing is moved in this round: every object that would be is done both ways instead
    uint8_t* cur = nullptr;    // the record the game is filling right now, through the call this code watches
    uint8_t* last = nullptr;   // the record it has just filled (not in the map yet)
    int first = 0;             // its first job
    int records = 0;
    void* map = nullptr;
} g_round;
bool g_mineKnown = false, g_mineOk = false; uint8_t g_mineMem[kStateLen], g_mineProxy[kStateLen];  // the state of archives made here
GatherStats g_gather;
Array g_scratch[kMaxHelpers + 1];
volatile LONG g_next = 0;

void StateOf(const void* archive, uint8_t* out)
{
    memcpy(out, static_cast<const uint8_t*>(archive) + kState, kStateLen);
    out[4] &= 6; memset(out + 5, 0, 3);  // see SameState in save_parallel.cpp
}

// The game's archives for one object, made as the game makes them (59fe671 and on), on helper `h`'s memory.
void Open(int h, Array* bytes)
{
    uint8_t *mem = HelperMem(h), *proxy = HelperProxy(h);
    memset(mem, 0, 0x100); memset(proxy, 0, 0x100);
    g_ctor(mem);
    At<void**>(mem, 0) = g_sites.writerVt;
    At<int64_t>(mem, kMemOffset) = 0; At<Array*>(mem, kMemArray) = bytes;
    g_setSaving(mem, 1);
    reinterpret_cast<BoolFn>(Vt(mem)[kPersistentSlot])(mem, 0);
    g_proxyCtor(proxy, mem, 1);
    At<uint8_t>(proxy, 0x2B) |= 0x40;  // ArIsSaveGame
    At<uint8_t>(proxy, 0x2A) |= 4;     // ArNoDelta
}
void Close(int h) { g_proxyDtor(HelperProxy(h)); g_memDtor(HelperMem(h)); }

void Run(int h, const Job& j, Array* bytes)
{
    bytes->num = 0;
    Open(h, bytes);
    reinterpret_cast<SerializeFn>(Vt(j.object)[kSerializeSlot])(j.object, HelperProxy(h));
    Close(h);
}

Array Copy(const Array& bytes)  // exactly these bytes, in memory from the game's allocator
{
    Array a = {};
    if (bytes.num > 0) {
        reinterpret_cast<GrowFn>(g_sites.grow)(1, 1, bytes.num, &a, &a.num, &a.max);
        memcpy(a.data, bytes.data, static_cast<size_t>(bytes.num));
        a.num = bytes.num;
    }
    return a;
}
void Drop(Array& a) { if (a.data) reinterpret_cast<FreeFn>(g_sites.free)(a.data); a = {}; }
// Where a job's bytes belong in `record`; nullptr = there is no such component.
Array* Target(uint8_t* record, const Job& j)
{
    if (j.comp < 0) return &At<Array>(record, kRecBytes);
    const Array& comps = At<Array>(record, kRecComps);
    return j.comp < comps.num && comps.data ? &At<Array>(comps.data + static_cast<int64_t>(j.comp) * kCompSize, 8) : nullptr;
}
// The bytes go where the game left them out. Only there: if something is in that place, it is not this job's record any more.
bool Put(uint8_t* record, const Job& j, Array& bytes)
{
    Array* to = record ? Target(record, j) : nullptr;
    if (!to || to->num) { Drop(bytes); return false; }
    if (to->data) reinterpret_cast<FreeFn>(g_sites.free)(to->data);
    *to = bytes; bytes = {};
    return true;
}

// ---- may a class be moved at all? Asked of the game's own description of it ----
bool Peek(const void* p, void* out, size_t n)
{
    SIZE_T got = 0;
    return p && ReadProcessMemory(GetCurrentProcess(), p, out, n, &got) && got == n;
}
template <class T> T Read(const void* p, size_t off) { T v = T(); Peek(static_cast<const uint8_t*>(p) + off, &v, sizeof v); return v; }

// The text of an engine name, by the game's own code. Game thread, while no helper works.
bool NameText(uint64_t name, char* out, int cap)
{
    Array& a = g_scratch[0];
    a.num = 0;
    Open(0, &a);
    reinterpret_cast<void* (*)(void*, uint64_t*)>(Vt(HelperProxy(0))[kNameSlot])(HelperProxy(0), &name);
    Close(0);
    const int32_t len = a.num >= 5 ? At<int32_t>(a.data, 0) : 0;  // with the 0 at the end; 16-bit characters have a negative one
    if (len < 1 || len >= cap || a.num != 4 + len) return false;
    memcpy(out, a.data + 4, static_cast<size_t>(len));
    return !out[len - 1];
}

enum Kind : uint8_t { kUnknown, kLeaf, kStruct, kArray, kSet, kMap };
struct KindOf { const void* fieldClass; Kind kind; } g_kinds[64]; int g_numKinds = 0;
struct StructIs { const void* strukt; bool plain; } g_structs[256]; int g_numStructs = 0;
bool g_flagsKnown = false, g_flagsOk = false;  // is +B0 of a struct what this takes it for?
char g_whyNot[96];                             // the last thing that was not plain

Kind KindOfField(const void* field)
{
    const void* fc = Read<void*>(field, kFieldClass);
    for (int i = 0; i < g_numKinds; ++i) if (g_kinds[i].fieldClass == fc) return g_kinds[i].kind;
    static const char* const leaves[] = {"BoolProperty", "Int8Property", "Int16Property", "IntProperty", "Int64Property", "ByteProperty", "UInt16Property", "UInt32Property",
                                         "UInt64Property", "FloatProperty", "DoubleProperty", "EnumProperty", "NameProperty", "StrProperty",
                                         "ObjectProperty", "ClassProperty", "SoftObjectProperty", "SoftClassProperty", "WeakObjectProperty"};  // references: written as path texts
    char t[64] = "";
    Kind k = kUnknown;
    if (fc && NameText(Read<uint64_t>(fc, kFieldClassName), t, sizeof t)) {
        for (const char* l : leaves) if (!strcmp(t, l)) k = kLeaf;
        if (!strcmp(t, "StructProperty")) k = kStruct;
        if (!strcmp(t, "ArrayProperty")) k = kArray;
        if (!strcmp(t, "SetProperty")) k = kSet;
        if (!strcmp(t, "MapProperty")) k = kMap;
    }
    if (k == kUnknown) snprintf(g_whyNot, sizeof g_whyNot, "%s", *t ? t : "a field that cannot be read");
    if (fc && g_numKinds < 64) g_kinds[g_numKinds++] = {fc, k};
    return k;
}

bool PlainProp(const void* prop, int depth);
bool PlainStruct(const void* strukt, int depth)
{
    if (!strukt || depth > 8) return false;
    for (int i = 0; i < g_numStructs; ++i) if (g_structs[i].strukt == strukt) return g_structs[i].plain;
    // Structs with their own Serialize: only the ones known to write nothing but their own numbers and names.
    static const char* const known[] = {"Guid", "Vector", "Vector2D", "Vector4", "Rotator", "Quat", "Transform", "IntPoint", "IntVector", "LinearColor", "Color",
                                        "DateTime", "Timespan", "GameplayTag", "GameplayTagContainer"};
    char t[64] = "";
    bool plain = false, listed = false;
    if (NameText(Read<uint64_t>(strukt, kObjectName), t, sizeof t)) for (const char* k : known) listed |= !strcmp(t, k);
    if (listed) plain = true;
    else if (!(Read<uint32_t>(strukt, kStructFlags) & kOwnSerialize)) {
        int n = 0;
        plain = true;
        for (const void* s = strukt; s && plain; s = Read<void*>(s, kSuper))
            for (const void* f = Read<void*>(s, kChildProps); f && plain; f = Read<void*>(f, kFieldNext)) plain = ++n <= 256 && PlainProp(f, depth + 1);
        plain = plain && n > 0;  // nothing described = nothing known
    } else snprintf(g_whyNot, sizeof g_whyNot, "its own Serialize");
    if (!plain && !strstr(g_whyNot, " in struct ")) { char w[48]; snprintf(w, sizeof w, "%s", g_whyNot); snprintf(g_whyNot, sizeof g_whyNot, "%.40s in struct %.40s", w, t); }
    if (g_numStructs < 256) g_structs[g_numStructs++] = {strukt, plain};
    return plain;
}
bool PlainProp(const void* prop, int depth)
{
    switch (KindOfField(prop)) {
    case kLeaf: return true;
    case kStruct: return PlainStruct(Read<void*>(prop, kInner0), depth);
    case kArray: { const void* in = Read<void*>(prop, kInner1); return in && depth < 8 && PlainProp(in, depth + 1); }
    case kSet: { const void* in = Read<void*>(prop, kInner0); return in && depth < 8 && PlainProp(in, depth + 1); }
    case kMap: { const void *k = Read<void*>(prop, kInner0), *v = Read<void*>(prop, kInner1); return k && v && depth < 8 && PlainProp(k, depth + 1) && PlainProp(v, depth + 1); }
    default: return false;
    }
}
// Everything of the class that goes into a save is plain data.
bool PlainClass(const void* cls)
{
    int n = 0;
    g_whyNot[0] = 0;
    g_numStructs = 0;  // structs of Blueprints can be unloaded as classes can: what was found out about one holds for this screening only
    for (const void* c = cls; c; c = Read<void*>(c, kSuper))
        for (const void* f = Read<void*>(c, kChildProps); f; f = Read<void*>(f, kFieldNext)) {
            if (++n > 4096) { snprintf(g_whyNot, sizeof g_whyNot, "too many fields"); return false; }
            if ((Read<uint64_t>(f, kPropFlags) & kSaveGame) && !PlainProp(f, 0)) return false;
        }
    if (!n) snprintf(g_whyNot, sizeof g_whyNot, "no description");
    return n > 0;
}
// Once: the key of the records map is a Guid, which has its own Serialize, and the record struct has none. If +B0 does not say
// so, the description is not what this code takes it for, and no class is plain.
void CheckFlags()
{
    const void* map = RecordMapProperty();
    if (!map) return;  // no save with the records yet: asked again at the next one
    const void *key = Read<void*>(Read<void*>(map, kInner0), kInner0), *value = Read<void*>(Read<void*>(map, kInner1), kInner0);
    char t[64] = "";
    g_flagsOk = key && value && NameText(Read<uint64_t>(key, kObjectName), t, sizeof t) && !strcmp(t, "Guid") && (Read<uint32_t>(key, kStructFlags) & 0x800) &&
                !(Read<uint32_t>(value, kStructFlags) & kOwnSerialize);
    g_flagsKnown = true;
    if (!g_flagsOk) Log("[save] SaveGatherParallel: the game's description of its classes is not as expected; nothing is moved");
}

void Screen(Class& c)
{
#ifdef LPF_SELFTEST
    if (g_gatherAdmit) { c.screened = 1; c.plain = c.reviewed = g_gatherAdmit(c.cls, c.fn); return; }
#endif
    if (!g_flagsKnown) CheckFlags();
    if (!g_flagsKnown) return;
    c.screened = 1;
    c.plain = g_flagsOk && PlainClass(c.cls);
    const uint64_t rva = static_cast<uint64_t>(static_cast<uint8_t*>(c.fn) - g_sites.base);
    for (uint32_t r : kReviewed) c.reviewed |= r && r == rva && KnownBuild();
#ifdef LPF_RIG
    if (!c.plain) { char name[128] = "?"; ue::NameOf(static_cast<const ue::Object*>(c.cls), name, sizeof name); Log("[gather] %s is not plain: %s", name, g_flagsOk ? g_whyNot : "no check"); }
#endif
}

// An object is left for later, or compared, at most once in a collecting (see kReviewed). The game has no object in two records
// that both stay, as far as was seen; this makes sure of it.
struct Once { void* object; uint32_t round; };
Once g_once[1 << 16];
bool FirstTime(void* object)  // false: taken before in this collecting (or the table is crowded: then the game's own way, too)
{
    uint32_t i = static_cast<uint32_t>((reinterpret_cast<uintptr_t>(object) * 0x9E3779B97F4A7C15ull) >> 48);
    for (int n = 0; n < 24; ++n, i = (i + 1) & 0xFFFF) {
        Once& o = g_once[i];
        if (o.round != g_roundNo) { o.object = object; o.round = g_roundNo; return true; }
        if (o.object == object) return false;
    }
    return false;
}

// One in kSample of a class's objects is still done both ways. Which ones changes from one collecting to the next, also when the
// same objects come in the same order every time (a plain "every 32nd" would then always meet the same ones).
bool Sampled(uint32_t seen)
{
    uint64_t x = (static_cast<uint64_t>(g_roundNo) << 32 | seen) * 0x9E3779B97F4A7C15ull;
    x ^= x >> 29; x *= 0xBF58476D1CE4E5B9ull; x ^= x >> 32;
    return (x & (kSample - 1)) == 0;
}

// The game is about to turn `object` into bytes for `record`. 0: let it, 1: let it and compare later, 2: later, by this code.
int Decide(void* object, void* archive, uint8_t* record, Class** cls)
{
    Round& r = g_round;
    *cls = nullptr;
    if (!r.on || !record || record != r.cur || !object || GetCurrentThreadId() != r.thread) return 0;
    void* mem = At<void*>(archive, kInnerArchive);
    if (Vt(archive) != g_sites.proxyVt || !mem || Vt(mem) != g_sites.writerVt) return 0;
    if (!g_mineKnown) {
        Array none = {};
        Open(0, &none);
        StateOf(HelperMem(0), g_mineMem); StateOf(HelperProxy(0), g_mineProxy);
        Close(0);
        g_mineKnown = g_mineOk = true;
    }
    // Only if archives made here are in the state the game's are in right now.
    uint8_t m[kStateLen], p[kStateLen];
    StateOf(mem, m); StateOf(archive, p);
    const bool same = !memcmp(m, g_mineMem, kStateLen) && !memcmp(p, g_mineProxy, kStateLen);
    if (!same && g_mineOk) Log("[save] SaveGatherParallel: the game's archives are in another state than the ones made here; such objects stay with the game");
    g_mineOk = same;
    if (!same) return 0;
    Class* c = ClassOf(At<void*>(object, 0x10));  // UObject::ClassPrivate
    void* fn = Vt(object)[kSerializeSlot];
    if (!c) return 0;
    if (!c->fn) c->fn = fn;
    *cls = c;
    ++c->seen;
    if (c->fn != fn) return 0;
    if (!c->screened) Screen(*c);
    if (r.mode == 2) return FirstTime(object) ? 1 : 0;  // (also a class that differed before: the count is what this setting is for)
    if (c->differ || !c->plain || !(c->reviewed || r.mode == 3)) return 0;
    if (!FirstTime(object)) return 0;
    if (r.checkAll) return 1;
    return c->warm < kWarmUp || Sampled(c->seen) ? 1 : 2;
}

bool Room()
{
    if (g_numJobs < g_roomJobs) return true;
    const int room = g_roomJobs ? g_roomJobs * 2 : 16384;
    Job* t = static_cast<Job*>(realloc(g_jobs, static_cast<size_t>(room) * sizeof(Job)));
    if (!t) return false;
    g_jobs = t; g_roomJobs = room;
    return true;
}
void Note(void* object, Class* c, int comp, bool check)
{
    Job& j = g_jobs[g_numJobs++];
    j = Job();
    j.object = object; j.cls = c->cls; j.comp = comp; j.place = -1; j.record = g_round.records; j.check = check;
    j.here = !(c->plain && (c->reviewed || g_round.mode == 3));  // (only setting 2 in tests notes such a class at all: it never leaves the game thread)
}

// In place of `call [rax+C8h]` at the two places where the game turns an actor (59fe72b) and a component (59fea1d) into bytes.
void HookActor(void* object, void* archive, uint8_t* record)
{
    Class* c;
    int how = Decide(object, archive, record, &c);
    if (how && !Room()) how = 0;
    if (how != 2) reinterpret_cast<SerializeFn>(Vt(object)[kSerializeSlot])(object, archive);
    if (how) Note(object, c, -1, how == 1);
}
void HookComponent(void* object, void* archive, uint8_t* comps)  // comps: the record's SavedComponents; the component gets the next place in it
{
    Class* c;
    int how = Decide(object, archive, comps ? comps - kRecComps : nullptr, &c);
    if (how && !Room()) how = 0;
    if (how != 2) reinterpret_cast<SerializeFn>(Vt(object)[kSerializeSlot])(object, archive);
    if (how) Note(object, c, At<int32_t>(comps, 8), how == 1);
}

void Finish();

// The objects of `record` that were left for later are turned into bytes now, on this thread: something needs the record whole.
void Complete(uint8_t* record)
{
    Round& r = g_round;
    for (int i = r.first; i < g_numJobs; ++i) {
        const Job& j = g_jobs[i];
        if (j.check) continue;
        Run(0, j, &g_scratch[0]);
        Array bytes = Copy(g_scratch[0]);
        Put(record, j, bytes);
        ++g_gather.early;
    }
    g_numJobs = r.first;  // nothing of this record is left for later, and nothing of it is compared (what needs it may change it)
    r.cur = r.last = nullptr;
}

// The game's call that fills a record for an ordinary actor (5a4082f).
uint8_t HookCapture(void* subsystem, void* actor, uint8_t* record)
{
    Round& r = g_round;
    if (!r.on || r.cur || GetCurrentThreadId() != r.thread) return g_capture(subsystem, actor, record);  // (r.cur: a collecting inside this one)
    r.cur = record; r.last = nullptr; r.first = g_numJobs; ++r.records;
    const uint8_t ok = g_capture(subsystem, actor, record);
    if (r.cur != record) return ok;  // the round ended meanwhile (StopGather)
    r.cur = nullptr;
    if (ok) r.last = record; else g_numJobs = r.first;  // (the game gives up on an actor only before anything is turned into bytes)
    return ok;
}

// The game merges the new record with the one from before (5a40aad). At most one actor per round.
void* HookMerge(uint8_t* old, uint8_t* record, void* actor)
{
    Round& r = g_round;
    // The new record is made whole, and so is everything before it: `old` may be a record of this very round.
    if (r.on && record && record == r.last && GetCurrentThreadId() == r.thread) { Complete(record); Finish(); }
    return g_merge(old, record, actor);
}

// Before a record goes into the map: is every place this code is going to fill there, and still empty? The game adds a
// component's element whether or not it has bytes yet (as read in its code). If that were ever not so, the bytes made later
// would find no place and the object's state would be missing from the save, and no comparison would show it. So: the record's
// objects are done at once, the rest of the round goes the game's own way, and the step stays off for good on this PC.
void CheckPlaces(uint8_t* record)
{
    Round& r = g_round;
    for (int i = r.first; i < g_numJobs; ++i) {
        const Job& j = g_jobs[i];
        const Array* to = Target(record, j);
        if (to && (j.check || !to->num)) continue;
        ++g_gather.misplaced;
        Complete(record);
        r.on = false;
        Finish();
        g_numJobs = 0;
        Log("[save] SaveGatherParallel: a record is not as expected (the place for an object's bytes is %s). This save may lack that object's state. SaveGatherParallel is OFF from now on, also after a restart; "
            "please report this.", to ? "taken" : "missing");
        GatherOffForGood();
        return;
    }
}

// The game puts the record into its map (5a40adc): from now on its jobs know where their bytes go.
void* HookAdd(void* map, void* result, void** args, void* r9)
{
    Round& r = g_round;
    const bool ours = r.on && args && args[1] && args[1] == r.last && GetCurrentThreadId() == r.thread;
    uint8_t guid[16];
    if (ours) {
        memcpy(guid, args[0], 16);
        if (r.map && r.map != map) Complete(r.last);  // another map than before: not expected, so nothing of it is left for later
        else CheckPlaces(r.last);
    }
    void* ret = g_add(map, result, args, r9);
    if (ours && r.first < g_numJobs) {
        const int32_t place = g_find(map, g_hash(guid, 16), guid);
        r.map = map;
        for (int i = r.first; i < g_numJobs; ++i) { g_jobs[i].place = place; memcpy(g_jobs[i].guid, guid, 16); }
    }
    if (ours) r.last = nullptr;
    return ret;
}

uint8_t* RecordAt(void* map, const Job& j)  // the job's record in the map, if it is (still) there
{
    const int32_t slots = At<int32_t>(map, 8);
    if (j.place < 0 || j.place >= slots) return nullptr;
    const uint32_t* bits = At<uint32_t*>(map, 0x20) ? At<uint32_t*>(map, 0x20) : reinterpret_cast<uint32_t*>(static_cast<uint8_t*>(map) + 0x10);
    if (!(bits[j.place >> 5] >> (j.place & 31) & 1)) return nullptr;
    uint8_t* pair = At<uint8_t*>(map, 0) + static_cast<int64_t>(j.place) * kPair;
    return memcmp(pair, j.guid, 16) ? nullptr : pair + kValue;
}

void Do(int h, Job& j)
{
    Array& bytes = g_scratch[h];
    Run(h, j, &bytes);
    if (!j.check) { j.out = Copy(bytes); j.result = 1; return; }
    uint8_t* record = RecordAt(g_round.map, j);
    const Array* have = record ? Target(record, j) : nullptr;
    j.result = !have ? 3 : have->num == bytes.num && (!bytes.num || !memcmp(have->data, bytes.data, static_cast<size_t>(bytes.num))) ? 1 : 2;
}
void Work(int h)  // on every thread at once; the map and its records are only read here
{
    HelperMemo(h).Reset();
    for (;;) {
        const int from = InterlockedExchangeAdd(&g_next, kBatch);
        if (from >= g_numJobs) break;
        const int to = from + kBatch < g_numJobs ? from + kBatch : g_numJobs;
        for (int i = from; i < to; ++i) if (!g_jobs[i].result) { Do(h, g_jobs[i]); if (!h) ++g_gather.mine; }
    }
}

// Everything noted so far is done and put in place.
void Finish()
{
    Round& r = g_round;
    if (!g_numJobs) return;
    const int64_t t0 = Now();
    static int32_t* owner = nullptr; static int32_t ownerRoom = 0;
    const int32_t slots = r.map ? At<int32_t>(r.map, 8) : 0;
    if (slots > ownerRoom) {
        free(owner);
        ownerRoom = slots + slots / 4 + 64;
        owner = static_cast<int32_t*>(malloc(static_cast<size_t>(ownerRoom) * 4));
        if (!owner) ownerRoom = 0;
    }
    // A place in the map belongs to the last record that was put there. Jobs of records that were replaced, or that the game
    // did not keep, have nothing to do.
    const bool list = r.map && slots <= ownerRoom;
    if (list) for (int i = 0; i < g_numJobs; ++i) if (g_jobs[i].place >= 0 && g_jobs[i].place < slots) owner[g_jobs[i].place] = g_jobs[i].record;
    if (!list) {
        // Without that list (no memory): every record gets its bytes on this thread, one after the other; the newest job of a
        // place comes last, and Put leaves a place alone that has bytes.
        for (int i = g_numJobs - 1; i >= 0; --i) {
            Job& j = g_jobs[i];
            uint8_t* record = r.map ? RecordAt(r.map, j) : nullptr;
            if (j.check || !record) continue;
            Run(0, j, &g_scratch[0]);
            Array bytes = Copy(g_scratch[0]);
            Put(record, j, bytes);
            ++g_gather.early;
        }
        g_numJobs = 0;
        return;
    }
    for (int i = 0; i < g_numJobs; ++i) {
        Job& j = g_jobs[i];
        if (j.place < 0 || j.place >= slots || owner[j.place] != j.record || !RecordAt(r.map, j)) { j.result = 3; ++g_gather.dropped; }
    }
    // First what must stay on this thread, then the rest on all of them.
    HelperMemo(0).Reset();
    for (int i = 0; i < g_numJobs; ++i) if (g_jobs[i].here && !g_jobs[i].result) Do(0, g_jobs[i]);
    g_next = 0;
    MemoryBarrier();
    const int64_t t1 = Now();
    const int threads = RunHelpers(Work);
    if (!threads) Work(0);
    const int64_t t2 = Now();
    g_gather.threads = threads ? threads : 1;
    for (int i = 0; i < g_numJobs; ++i) {
        Job& j = g_jobs[i];
        Class* c = ClassOf(j.cls);
        if (!j.check) {
            if (j.result != 1) { Drop(j.out); continue; }
            if (Put(RecordAt(r.map, j), j, j.out)) { ++g_gather.moved; if (c) ++c->moved; }
            continue;
        }
        if (j.result == 1) { ++g_gather.equal; if (c) { ++c->equal; if (!j.here) ++c->warm; } }
        else if (j.result == 2) {
            ++g_gather.differ;
            if (c && !c->differ++) {
                if (!Differed(c->name, c->package) && g_numDiffered < 256) g_differed[g_numDiffered++] = {c->name, c->package};
                // The list above is gone when the game closes. A class that differs only now and then could pass its first
                // objects again in the next session, so from the next start on this step stays off on this PC.
                if (r.mode == 1) GatherOffForGood(false);
                const char* was = c->moved ? " Objects of it were moved before: their bytes may have been other than the game's own." : "";
#ifdef LPF_RIG
                char name[128] = "?"; ue::NameOf(static_cast<const ue::Object*>(j.cls), name, sizeof name);
                Log("[save] SaveGatherParallel: %s %s gives other bytes when it is turned into bytes later; its class stays with the game's own way.%s", j.comp < 0 ? "actor" : "component", name, was);
#else
                Log("[save] SaveGatherParallel: a class of %s gives other bytes when it is turned into bytes later; it stays with the game's own way.%s", j.comp < 0 ? "actors" : "components", was);
#endif
            }
        }
    }
    const int64_t t3 = Now();
    g_gather.ms += TicksToMs(t3 - t0); g_gather.waitMs += TicksToMs(t2 - t1); g_gather.putMs += TicksToMs(t3 - t2);
    g_gather.jobs += g_numJobs;
    g_numJobs = 0;
}
}  // namespace

void BeginGather()
{
    Round& r = g_round;
    r = Round();
    g_numJobs = 0;
    g_gather = GatherStats();
    LONG mode = g_cfg.saveGather;
    bool checkAll = false;
#if !defined(LPF_RIG) && !defined(LPF_SELFTEST)
    if (mode == 3) mode = 1;                       // 3 = "also classes whose Serialize was not read": tests only
    if (mode == 2) { mode = 1; checkAll = true; }  // 2 = "only compare": in a released build only what setting 1 would move
#endif
    // While the first big saves on a game build are still compared as a whole (VerifySaves=1, as released), every object that
    // would be moved is done both ways instead and none is moved: a class that gives other bytes in this game, on this PC, is
    // out before anything of it was moved. Classes that would not be moved are not touched in that time either: nobody has read
    // what their Serialize does. (VerifySaves=2, every save compared, is a test setting and leaves this alone.)
    if (mode == 1 && SaveCheckPending()) checkAll = true;
    r.mode = mode; r.checkAll = checkAll; r.thread = GetCurrentThreadId();
    // (SaveParallel=0, "no threads for saving", holds for this step too.)
    r.on = g_installed && mode >= 1 && mode <= 3 && g_cfg.saveParallel && !g_broken && !GatherIsOff() && r.thread == g_gameThread;
    if (!r.on) return;
    // Before the table of classes gets crowded it starts from nothing: one round in which the first objects of every class are
    // done both ways again. (Which classes ever differed is kept apart, by name.)
    if (g_numClasses > kClasses / 2) { memset(static_cast<void*>(g_class), 0, sizeof g_class); g_numClasses = 0; }
    ++g_roundNo;
}

void EndGather()
{
    Round& r = g_round;
    if (!r.on) return;
    r.on = false; r.cur = r.last = nullptr;
    Finish();
    g_numJobs = 0;
}

// Something else is about to look at the records (a collecting or a save inside this collecting, on the same thread): everything
// left for later is done now, and the rest of this round goes the game's own way.
void StopGather()
{
    Round& r = g_round;
    if (!r.on || GetCurrentThreadId() != r.thread) return;
    if (uint8_t* record = r.cur ? r.cur : r.last) Complete(record);
    EndGather();
}

const GatherStats& LastGather() { return g_gather; }

#ifdef LPF_RIG
void GatherReport()  // test rig: every class seen so far
{
    int n = 0;
    for (const Class& c : g_class) {
        if (!c.cls) continue;
        ++n;
        char name[128] = "?"; if (!NameText(c.name, name, sizeof name)) snprintf(name, sizeof name, "?");  // by its name: the class itself may be gone
        Log("[gather] %-48s Serialize %08llX %s%s: seen %u, equal %u, differ %u, moved %u", name, static_cast<unsigned long long>(static_cast<uint8_t*>(c.fn) - g_sites.base),
            !c.screened ? "not screened" : c.plain ? "plain" : "NOT plain", c.reviewed ? ", reviewed" : "", c.seen, c.equal, c.differ, c.moved);
    }
    Log("[gather] %d classes; %u entries were found to be another class than before and started anew; %d classes are out for good", n, g_replaced, g_numDiffered);
}
#endif

bool InstallGather()
{
    if (!KnownBuild()) { Log("[save] SaveGatherParallel is not available for this game version"); return false; }
    // The actor: make the archives (constructor, vtable, SetIsSaving, SetIsPersistent(false), the proxy), ArIsSaveGame and ArNoDelta,
    // mov rcx,rbx; call [rax+C8h]; lea r14,[rdi+C0h]   (rdi: the record)
    uint8_t* a = FindCode("gather: actor", 0x59FE6AB,
        "E8 ?? ?? ?? ?? 48 8D 05 ?? ?? ?? ?? 4C 89 BD D0 00 00 00 48 89 45 40 48 8D 4D 40 48 8D 87 D0 00 00 00 4C 89 BD E0 00 00 00 B2 01 48 89 85 D8 00 00 00 "
        "E8 ?? ?? ?? ?? 48 8B 45 40 48 8D 4D 40 33 D2 FF 90 F8 00 00 00 48 8D 05 ?? ?? ?? ?? 41 B0 01 48 8D 55 40 48 89 45 40 48 8D 8D 90 01 00 00 E8 ?? ?? ?? ?? "
        "48 8B 03 48 8D 95 90 01 00 00 80 8D BB 01 00 00 40 48 8B CB 80 8D BA 01 00 00 04 FF 90 C8 00 00 00 4C 8D B7 C0 00 00 00");
    // The component: the same with its own array at rsp+48h; then the new element of SavedComponents (r14) gets name and bytes.
    uint8_t* b = FindCode("gather: component", 0x59FE9A8,
        "E8 ?? ?? ?? ?? 48 8D 05 ?? ?? ?? ?? 48 89 5D 20 48 89 45 90 48 8D 4D 90 48 8D 44 24 48 48 89 5D 30 B2 01 48 89 45 28 E8 ?? ?? ?? ?? 48 8B 45 90 48 8D 4D 90 "
        "33 D2 FF 90 F8 00 00 00 48 8D 05 ?? ?? ?? ?? 41 B0 01 48 8D 55 90 48 89 45 90 48 8D 8D F0 00 00 00 E8 ?? ?? ?? ?? 48 8B 0F 48 8D 95 F0 00 00 00 "
        "80 8D 1B 01 00 00 40 80 8D 1A 01 00 00 04 48 8B 01 FF 90 C8 00 00 00 41 8B 4E 08 41 3B 0C 24");
    // The end of that function: the two archives go.
    uint8_t* end = FindCode("gather: end", 0x59FEB11, "48 8D 8D 90 01 00 00 E8 ?? ?? ?? ?? 48 8D 4D 40 E8 ?? ?? ?? ?? 4C 8B BC 24 30 03 00 00 B0 01");
    // In the collecting function: a new record at rbp+330h, filled for the actor in rbx; false = nothing was written.
    uint8_t* cap = FindCode("gather: capture", 0x5A40816,
        "48 8D 8D 30 03 00 00 E8 ?? ?? ?? ?? 4C 8D 85 30 03 00 00 48 8B D3 49 8B CF E8 ?? ?? ?? ?? 84 C0 75 25 49 8B 8F 30 01 00 00");
    // ... the record from before, by GUID (hash, find; a pair every 100h bytes, the record at +10h), merged into the new one;
    // then the new one goes into the map at +38h of the save object: add(map, result, {&guid, &record}, 0)
    uint8_t* add = FindCode("gather: merge and add", 0x5A40A6C,
        "BA 10 00 00 00 48 8D 4C 24 40 E8 ?? ?? ?? ?? 48 8B D0 4C 8D 44 24 40 48 8B CF E8 ?? ?? ?? ?? 83 F8 FF 74 0C 48 63 C8 48 C1 E1 08 48 03 0F EB 03 49 8B CD "
        "48 83 C1 10 48 8D 95 30 03 00 00 4C 8B C3 E8 ?? ?? ?? ?? 49 8B 8F 30 01 00 00 48 8D 44 24 40 48 89 45 E0 4C 8D 45 E0 48 8D 85 30 03 00 00 48 83 C1 38 "
        "45 33 C9 48 89 45 E8 48 8D 55 D8 E8 ?? ?? ?? ??");
    if (!a || !b || !end || !cap || !add) return false;
    // Where the calls are inside those: checked against the game's file when this was written, and by the cross-checks below.
    g_ctor = reinterpret_cast<CtorFn>(Rip(a, 1, 5));
    g_setSaving = reinterpret_cast<BoolFn>(Rip(a + 0x32, 1, 5));
    g_proxyCtor = reinterpret_cast<ProxyFn>(Rip(a + 0x60, 1, 5));
    g_proxyDtor = reinterpret_cast<CtorFn>(Rip(end + 7, 1, 5));
    g_memDtor = reinterpret_cast<CtorFn>(Rip(end + 0x10, 1, 5));
    g_hash = reinterpret_cast<HashFn>(Rip(add + 0x0A, 1, 5));
    g_find = reinterpret_cast<FindFn>(Rip(add + 0x1A, 1, 5));
    uint8_t *callA = a + 0x80, *callB = b + 0x75, *callCap = cap + 0x19, *callMerge = add + 0x41, *callAdd = add + 0x70;
    // Cross-checks: the same engine functions and vtable at both places and in the save itself; the calls where they are expected.
    const bool same = reinterpret_cast<void**>(Rip(a + 5, 3, 7)) == g_sites.writerVt && reinterpret_cast<void**>(Rip(b + 5, 3, 7)) == g_sites.writerVt &&
                      Rip(b, 1, 5) == reinterpret_cast<uint8_t*>(g_ctor) && Rip(b + 0x27, 1, 5) == reinterpret_cast<uint8_t*>(g_setSaving) &&
                      Rip(b + 0x55, 1, 5) == reinterpret_cast<uint8_t*>(g_proxyCtor) && reinterpret_cast<uint8_t*>(g_proxyCtor) == g_sites.proxyCtor &&
                      a[0x32] == 0xE8 && a[0x60] == 0xE8 && end[7] == 0xE8 && end[0x10] == 0xE8 && add[0x0A] == 0xE8 && add[0x1A] == 0xE8 &&
                      !memcmp(callA, "\xFF\x90\xC8\x00\x00\x00", 6) && !memcmp(callB, "\xFF\x90\xC8\x00\x00\x00", 6) && *callCap == 0xE8 && *callMerge == 0xE8 && *callAdd == 0xE8;
    if (!same) { Log("[save] SaveGatherParallel: the code is not as expected"); return false; }
    g_capture = reinterpret_cast<CaptureFn>(Rip(callCap, 1, 5));
    g_merge = reinterpret_cast<MergeFn>(Rip(callMerge, 1, 5));
    g_add = reinterpret_cast<AddFn>(Rip(callAdd, 1, 5));
    // The hooks pass everything through until a round is on, so the order of these five does not matter.
    static const uint8_t rdiToR8[] = {0x4C, 0x8B, 0xC7}, r14ToR8[] = {0x4D, 0x8B, 0xC6};  // mov r8,rdi (the record); mov r8,r14 (its SavedComponents)
    const bool ok = RedirectCall(callCap, reinterpret_cast<void*>(&HookCapture)) && RedirectCall(callMerge, reinterpret_cast<void*>(&HookMerge)) &&
                    RedirectCall(callAdd, reinterpret_cast<void*>(&HookAdd)) && RedirectIndirect(callA, rdiToR8, 3, reinterpret_cast<void*>(&HookActor)) &&
                    RedirectIndirect(callB, r14ToR8, 3, reinterpret_cast<void*>(&HookComponent));
    if (!ok) { Log("[save] SaveGatherParallel: a call could not be redirected"); return false; }  // what was redirected passes through
#ifdef LPF_SELFTEST
    // The test plays the game's part: it calls the hooks as the game's code would, and stands in for the functions they call on.
    g_gatherTest[0] = reinterpret_cast<void*>(&HookCapture); g_gatherTest[1] = reinterpret_cast<void*>(&HookMerge); g_gatherTest[2] = reinterpret_cast<void*>(&HookAdd);
    g_gatherTest[3] = reinterpret_cast<void*>(&HookActor); g_gatherTest[4] = reinterpret_cast<void*>(&HookComponent);
    g_gatherTest[5] = &g_capture; g_gatherTest[6] = &g_merge; g_gatherTest[7] = callA;
#endif
    g_installed = true;
    return true;
}
}  // namespace lpf
