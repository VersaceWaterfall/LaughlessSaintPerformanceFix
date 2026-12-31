// Lumen (the game's indirect light) keeps lists of everything it lights. Two of its jobs make long frames while travelling.
//
// LumenUpload. Whenever a map cell or a field of plants arrives or leaves, Lumen writes a small table for the graphics card: for
//   every copy of every mesh concerned, which piece of its light cache belongs to it. The game writes it one copy at a time, reads
//   everything anew for each, and waits for main memory at nearly every step; the render thread waits for the result, 2-4 ms in one
//   frame. The fix writes the same table in the same order, asks for the memory of the next meshes ahead of time, shares big tables
//   between up to four threads, and writes only the entries that changed where the game says which.
// LumenListRoom. The list of all copies grows as the world streams in. When it is full the game asks for a bigger one and moves
//   everything over, while the render thread waits: 18 ms in one frame of a ride. The fix asks for a big one while the list is still
//   short, usually during the loading screen. Memory that is not used yet costs nothing but the promise of it.
#include "patch.h"
#include <string.h>
#include <xmmintrin.h>

namespace lpf {
namespace {
#ifdef LPF_RIG
#define NOTE(...) Log("[lumen] " __VA_ARGS__)
#else
#define NOTE(...) ((void)0)
#endif

// ---- LumenUpload ----
struct Task { uint8_t* lumen; uint8_t* scene; int32_t capacity; };
struct Upload { uint32_t* index; int32_t* value; int32_t num, max, stride; };
using FillFn = void (*)(Task*, Upload*);
FillFn g_fill;

constexpr int kPerChunk = 43690;  // card groups are kept in chunks of this many, 48 bytes each
inline const int32_t* Card(uint8_t** chunks, int32_t group)
{
    return reinterpret_cast<const int32_t*>(chunks[group / kPerChunk] + static_cast<int64_t>(group % kPerChunk) * 48 + 0x14);
}
inline void Ask(const void* p) { _mm_prefetch(static_cast<const char*>(p), _MM_HINT_T0); }
struct Groups { const int32_t* at; int32_t num; };
inline Groups GroupsOf(uint8_t* prim)
{
    const int32_t* heap = At<const int32_t*>(prim, 0x128);
    return {heap ? heap : &At<int32_t>(prim, 0x120), At<int32_t>(prim, 0x130)};
}

// Writes the entries of `left` copies from copy i of entry k of the list on; the first one goes to place n. Returns the place after
// the last.
int FillPart(const Task* t, const int32_t* list, int count, uint32_t* index, int32_t* value, int k, int i, int n, int64_t left)
{
    const int prims = At<int32_t>(t->scene, 0x2A70), capacity = t->capacity;
    uint8_t** const prim = At<uint8_t**>(t->scene, 0x2A68);
    uint8_t** const chunks = At<uint8_t**>(t->lumen, 0x2A0);
    const auto ahead = [&](int at) -> uint8_t* { return at < count && list[at] < prims ? prim[list[at]] : nullptr; };
    for (; k < count && left > 0; ++k, i = 0) {
        // Each step needs what the one before it brought: the mesh's address, the mesh, its groups, the first of them.
        if (k + 24 < count) Ask(prim + list[k + 24]);
        if (uint8_t* p = ahead(k + 16)) { Ask(p + 0x120); Ask(p + 0x130); Ask(p + 0x244); Ask(p + 0x248); }
        if (uint8_t* p = ahead(k + 9)) if (const Groups g = GroupsOf(p); g.num > 0) { Ask(g.at); if (g.num > 16) Ask(g.at + 16); }
        if (uint8_t* p = ahead(k + 4); p && At<int32_t>(p, 0x248) > 0) if (const Groups g = GroupsOf(p); g.num > 0) Ask(Card(chunks, g.at[0]));
        uint8_t* const p = ahead(k);
        if (!p) continue;
        int copies = At<int32_t>(p, 0x248);
        const int first = At<int32_t>(p, 0x244);
        if (copies <= 0) continue;
        if (copies - i > left) copies = i + static_cast<int>(left);
        left -= copies - i;
        const Groups g = GroupsOf(p);
        for (const int own = copies < g.num ? copies : g.num; i < own; ++i) {
            if (i + 12 < own) Ask(Card(chunks, g.at[i + 12]));
            const int32_t v = *Card(chunks, g.at[i]);
            if (first + i < capacity) { index[n] = static_cast<uint32_t>(first + i); value[n++] = v; }
        }
        if (i < copies)  // copies without a group of their own share the last one
            for (const int32_t v = g.num > 0 ? *Card(chunks, g.at[g.num - 1]) : -1; i < copies; ++i)
                if (first + i < capacity) { index[n] = static_cast<uint32_t>(first + i); value[n++] = v; }
    }
    return n;
}

// One change in a wood or a meadow writes the entries of all its copies, up to a million and more: 3-5 ms. Such a table is written in
// pieces by this thread and up to three helpers. The place of every entry is known beforehand, so the table is the same.
constexpr int kThreadsFrom = 65536, kPieces = 512, kMaxHelpers = 3;
struct Piece { int k, i, n; };
struct { const Task* t; const int32_t* list; int count; uint32_t* index; int32_t* value; int size, pieces; Piece piece[kPieces + 1]; } g_job;
volatile LONG g_open = 0, g_inside = 0, g_next = 0, g_busy = 0;  // helpers read g_job only while they are inside and it is open
HANDLE g_wake; int g_helpers = -1;

void Pieces()
{
    for (LONG j; (j = InterlockedIncrement(&g_next) - 1) < g_job.pieces;)
        FillPart(g_job.t, g_job.list, g_job.count, g_job.index, g_job.value, g_job.piece[j].k, g_job.piece[j].i, g_job.piece[j].n, g_job.size);
}
DWORD WINAPI Helper(void*)
{
    for (;;) {
        WaitForSingleObject(g_wake, INFINITE);
        InterlockedIncrement(&g_inside);
        if (InterlockedCompareExchange(&g_open, 0, 0)) Pieces();
        InterlockedDecrement(&g_inside);
    }
}
void StartHelpers()
{
    SYSTEM_INFO si; GetSystemInfo(&si);
    const int want = static_cast<int>(si.dwNumberOfProcessors) / 4;
    g_helpers = 0;
    g_wake = CreateSemaphoreW(nullptr, 0, 64, nullptr);
    while (g_wake && g_helpers < want && g_helpers < kMaxHelpers) {
        HANDLE t = CreateThread(nullptr, 64 << 10, Helper, nullptr, STACK_SIZE_PARAM_IS_A_RESERVATION, nullptr);
        if (!t) break;
        SetThreadPriority(t, THREAD_PRIORITY_ABOVE_NORMAL);
        CloseHandle(t); ++g_helpers;
    }
}

// False: too little to share, or the helpers are taken.
bool FillShared(const Task* t, const int32_t* list, int count, Upload* u)
{
    const int prims = At<int32_t>(t->scene, 0x2A70);
    uint8_t** const prim = At<uint8_t**>(t->scene, 0x2A68);
    int64_t total = 0;
    for (int k = 0; k < count; ++k) if (list[k] < prims) if (const int c = At<int32_t>(prim[list[k]], 0x248); c > 0) total += c;
    if (total < kThreadsFrom || total > INT32_MAX || InterlockedExchange(&g_busy, 1)) return false;
    if (g_helpers < 0) StartHelpers();
    if (!g_helpers) { InterlockedExchange(&g_busy, 0); return false; }
    const int size = total / kPieces < 8192 ? 8192 : static_cast<int>(total / kPieces) + 1;
    int n = u->num, pieces = 0; int64_t before = 0;
    for (int k = 0; k < count; ++k) {
        if (list[k] >= prims) continue;
        const int copies = At<int32_t>(prim[list[k]], 0x248);
        if (copies <= 0) continue;
        const int room = t->capacity - At<int32_t>(prim[list[k]], 0x244), written = room < 0 ? 0 : room < copies ? room : copies;
        for (; static_cast<int64_t>(pieces) * size < before + copies; ++pieces) {  // a piece begins in this mesh
            const int i = static_cast<int>(static_cast<int64_t>(pieces) * size - before);
            g_job.piece[pieces] = {k, i, n + (i < written ? i : written)};
        }
        before += copies; n += written;
    }
    g_job.t = t; g_job.list = list; g_job.count = count; g_job.index = u->index; g_job.value = u->value; g_job.size = size; g_job.pieces = pieces;
    g_next = 0;
    InterlockedExchange(&g_open, 1);
    ReleaseSemaphore(g_wake, g_helpers, nullptr);
    Pieces();
    InterlockedExchange(&g_open, 0);
    for (int spin = 0; InterlockedCompareExchange(&g_inside, 0, 0);) if (++spin < 2000) _mm_pause(); else SwitchToThread();
    u->num = n;
    InterlockedExchange(&g_busy, 0);
    return true;
}

// A wood is one mesh with up to a million copies, and each copy has its own light card. As the player travels, cards of near copies come
// and those of far ones go, a few in a frame, and for each the game puts the whole mesh on the list: a million entries are written
// again of which a few are new. The fix notes which card came or went (Added, Removed) and for which mesh, and the fill writes the
// entries of those cards only. A mesh that is on the list for any other reason, or whose table was not yet written in full at this
// place, is written in full.
//   A mesh is noted by its address. The game marks the place in the scene's list that the mesh had when the card came; by the time the
// card goes another mesh may be there, and the right one is not marked. The game repairs that by writing everything the next time.
// A change is noted even if the mesh is on the list already: the list may be one that has been used and is about to be emptied.
//   To be safe a mesh written by card also gets a stretch of its other entries each time, so that all are renewed in
// time; each mesh keeps its own count of where it is.
constexpr int kBig = 4096, kPairs = 4096, kKnown = 64, kList = 8192, kStretch = 1024;
struct Pair { uint8_t* p; int32_t mesh, card; };  // mesh: its place in the scene's list, -1 = gone
struct Known { uint8_t* p; const int32_t* groups; int32_t first, copies, group0, groupN; };
struct Notes { uint8_t* lumen; int num, marks; Pair pair[kPairs]; int32_t mark[kPairs]; } g_held, g_now;   // since the last upload; for the fill of this one
int g_from, g_count;                    // the list entries [g_from, g_count) are on the list for g_now only
volatile int64_t g_armed = 0;           // since when g_now waits for its fill
volatile LONG g_heldLock = 0, g_partLock = 0, g_forget = 0;
LONG g_knownMode = 0;
int32_t g_knownAt[kKnown]; uint32_t g_knownTurn[kKnown];  // its place in the scene's list; which stretch is next
Known g_known[kKnown]; int g_knownNum = 0; uint32_t g_knownNext = 0; int g_knownCapacity = 0; uint8_t* g_knownLumen = nullptr;
using AddFn = void (*)(void* list, int32_t mesh);
AddFn g_add;
using CardsFn = uint64_t (*)(uint8_t* lumen, int32_t card, uint8_t flag);
using UploadFn = void (*)(void* graph, void* uploads, uint8_t* scene, void* a, void* b, uint8_t* lumen);
CardsFn g_added, g_removed; UploadFn g_upload;
inline bool Parts() { return g_cfg.lumenUpload == 1 || g_cfg.lumenUpload == 3; }
struct Lock {
    volatile LONG* l;
    explicit Lock(volatile LONG* at) : l(at) { while (InterlockedExchange(l, 1)) _mm_pause(); }
    ~Lock() { InterlockedExchange(l, 0); }
};

#ifdef LPF_RIG
constexpr int kEvents = 1 << 23;
uint8_t g_event[kEvents];  // what was seen of a card: 1 came, 2 went, 4 the game marked another mesh, 8 its mesh was on the list already
volatile LONG g_partMeshes = 0, g_wrong = 0, g_strays = 0, g_listed = 0; volatile LONG64 g_saved = 0;
volatile LONG g_hookUs = 0, g_hookWorst = 0;  // our own part of the hooks on the render thread
void Took(int64_t since)
{
    const LONG us = static_cast<LONG>(TicksToMs(Now() - since) * 1000);
    InterlockedExchangeAdd(&g_hookUs, us); if (us > g_hookWorst) g_hookWorst = us;
}
#endif

uint64_t Note(CardsFn fn, uint8_t* lumen, int32_t card, uint8_t flag)
{
    if (!Parts() || !g_upload || card < 0) return fn(lumen, card, flag);
    const auto group = [&] { return At<uint8_t**>(lumen, 0x2A0)[card / kPerChunk] + static_cast<int64_t>(card % kPerChunk) * 48; };
    // The meshes of this card group: one in place, or a list.
    constexpr int kMeshes = 64;
    uint8_t* mesh[kMeshes]; int meshes = 0;
    const auto take = [&] {
        uint8_t* g = group();
        meshes = static_cast<int>(At<uint32_t>(g, 8) & 0xFFFFFF);
        uint8_t** from = meshes <= 1 ? reinterpret_cast<uint8_t**>(g) : At<uint8_t**>(g, 0);
        for (int i = 0; i < meshes && i < kMeshes; ++i) mesh[i] = from[i];
    };
    const int32_t was = At<int32_t>(group(), 0x14);
    if (was >= 0) take();
    const int before = At<int32_t>(lumen, 0x888);
    const uint64_t r = fn(lumen, card, flag);
    const int after = At<int32_t>(lumen, 0x888);
    const int32_t is = At<int32_t>(group(), 0x14);
    if (is == was && after == before) return r;
    if (was < 0) take();
    Lock lock(&g_heldLock);
    if ((g_held.lumen != lumen && (g_held.num || g_held.marks)) || meshes > kMeshes || after < before ||
        g_held.num + meshes > kPairs || g_held.marks + after - before > kPairs) {
        g_forget = 1;  // the game's list stays as it is, and what it holds next is written in full
        return r;
    }
    g_held.lumen = lumen;
#ifdef LPF_RIG
    if (card < kEvents) g_event[card] |= (is >= 0 ? 1 : 2) | (after == before ? 8 : 0);
    if (after == before) InterlockedIncrement(&g_listed);
#endif
    const int32_t* list = At<const int32_t*>(lumen, 0x880);
    uint32_t* bits = At<uint32_t*>(lumen, 0x8A0);
    if (!bits) bits = &At<uint32_t>(lumen, 0x890);
    for (int i = 0; i < meshes; ++i) g_held.pair[g_held.num++] = {mesh[i], after - before == meshes ? list[before + i] : -1, card};
    for (int k = before; k < after; ++k) {
        g_held.mark[g_held.marks++] = list[k];
        bits[list[k] >> 5] &= ~(1u << (list[k] & 31));
    }
    At<int32_t>(lumen, 0x888) = before;
    return r;
}
uint64_t Added(uint8_t* lumen, int32_t card, uint8_t flag) { return Note(g_added, lumen, card, flag); }
uint64_t Removed(uint8_t* lumen, int32_t card, uint8_t flag) { return Note(g_removed, lumen, card, flag); }

// Finds the present place of every noted mesh. Most are where the game marked them; one look through the scene's list finds the others.
void Find(uint8_t* scene, int known)
{
    uint8_t** const prim = At<uint8_t**>(scene, 0x2A68);
    const int prims = At<int32_t>(scene, 0x2A70);
    constexpr uint32_t kTableSize = 4 * kPairs;
    static uint8_t* gone[kTableSize]; static int32_t at[kTableSize]; static int32_t lost[kPairs];
    // The entry of p in the table of lost meshes, or the free one where it belongs.
    const auto slot = [](uint8_t* p) {
        uint32_t h = static_cast<uint32_t>(((reinterpret_cast<uint64_t>(p) >> 4) * 0x9E3779B97F4A7C15ull) >> 50);
        while (gone[h] && gone[h] != p) h = (h + 1) % kTableSize;
        return h;
    };
    static_assert(kTableSize == 1 << 14);
    int n = 0;
    uint8_t* last = nullptr; int32_t lastAt = -1;
    for (int i = 0; i < g_held.num; ++i) {
        Pair& w = g_held.pair[i];
        if (w.p == last && lastAt >= 0) { w.mesh = lastAt; continue; }
        if (w.mesh < 0 || w.mesh >= prims || prim[w.mesh] != w.p) {
#ifdef LPF_RIG
            if (w.mesh >= 0) { InterlockedIncrement(&g_strays); if (w.card < kEvents) g_event[w.card] |= 4; }
#endif
            w.mesh = -1;
            for (int k = 0; k < known && w.mesh < 0; ++k)
                if (g_known[k].p == w.p) { const int at = g_knownAt[k]; if (at >= 0 && at < prims && prim[at] == w.p) w.mesh = at; }
        }
        if (w.mesh < 0) lost[n++] = i;
        else { last = w.p; lastAt = w.mesh; }
    }
    if (!n) return;
    memset(gone, 0, sizeof gone);
    for (int i = 0; i < n; ++i) if (uint8_t* p = g_held.pair[lost[i]].p) { const uint32_t h = slot(p); gone[h] = p; at[h] = -1; }
    for (int k = 0; k < prims; ++k) if (prim[k]) if (const uint32_t h = slot(prim[k]); gone[h]) at[h] = k;
    for (int i = 0; i < n; ++i) if (uint8_t* p = g_held.pair[lost[i]].p) g_held.pair[lost[i]].mesh = at[slot(p)];
}

void Uploads(void* graph, void* uploads, uint8_t* scene, void* a, void* b, uint8_t* lumen)
{
#ifdef LPF_RIG
    const int64_t t0 = Now();
#endif
    // An upload before this one still waits for its fill, or never got one: its notes must not be used for this one.
    if (g_armed && g_now.lumen == lumen) g_forget = 1;
    {
        Lock lock(&g_heldLock);
        if ((g_held.num || g_held.marks) && g_held.lumen == lumen) {
            const int from = At<int32_t>(lumen, 0x888), prims = At<int32_t>(scene, 0x2A70);
            const bool mine = !InterlockedExchange(&g_partLock, 1);  // no waiting: a fill may want the notes
            Find(scene, mine ? g_knownNum : 0);
            if (mine) InterlockedExchange(&g_partLock, 0);
            for (int i = 0; i < g_held.num; ++i) if (g_held.pair[i].mesh >= 0) g_add(lumen + 0x880, g_held.pair[i].mesh);
            for (int i = 0; i < g_held.marks; ++i) g_add(lumen + 0x880, g_held.mark[i]);
            const int count = At<int32_t>(lumen, 0x888);
            const int32_t* list = At<const int32_t*>(lumen, 0x880);
            bool big = false;
            for (int k = from; k < count && !big; ++k) big = list[k] < prims && At<int32_t>(At<uint8_t**>(scene, 0x2A68)[list[k]], 0x248) >= kBig;
            // The flag at 3 asks for everything anew. A fill that has not come yet keeps its notes (after 2 s it will not come).
            if (big && !At<uint8_t>(lumen, 3) && Parts() && (!g_armed || TicksToMs(Now() - g_armed) > 2000)) {
                g_now.lumen = lumen; g_now.num = g_held.num;
                memcpy(g_now.pair, g_held.pair, sizeof(Pair) * g_held.num);
                g_from = from; g_count = count;
                InterlockedExchange64(&g_armed, Now());
            }
            g_held.num = g_held.marks = 0;
        }
    }
#ifdef LPF_RIG
    Took(t0);
#endif
    g_upload(graph, uploads, scene, a, b, lumen);
}

Known KeyOf(uint8_t* p)
{
    const Groups g = GroupsOf(p);
    const int copies = At<int32_t>(p, 0x248);
    if (copies < kBig || g.num < copies) return {};
    return {p, g.at, At<int32_t>(p, 0x244), copies, g.at[0], g.at[copies - 1]};
}
int Knows(const Known& w)
{
    for (int i = 0; i < g_knownNum; ++i) if (!memcmp(&g_known[i], &w, sizeof w)) return i;
    return -1;
}
// The copies [first, first + copies) of the mesh at place `at` of the scene's list are about to be written in full.
void Written(uint8_t* p, int32_t at, int capacity)
{
    const int first = At<int32_t>(p, 0x244), copies = At<int32_t>(p, 0x248);
    if (copies <= 0) return;
    for (int i = 0; i < g_knownNum;)
        if (g_known[i].first < first + copies && first < g_known[i].first + g_known[i].copies) { g_known[i] = g_known[--g_knownNum]; g_knownAt[i] = g_knownAt[g_knownNum]; g_knownTurn[i] = g_knownTurn[g_knownNum]; }
        else ++i;
    const Known w = KeyOf(p);
    if (!w.p || first < 0 || first > capacity - copies) return;
    const int i = g_knownNum < kKnown ? g_knownNum++ : static_cast<int>(g_knownNext++ % kKnown);
    g_known[i] = w; g_knownAt[i] = at; g_knownTurn[i] = 0;
}

// The entries of the cards noted for this mesh. False: not all of them are its own.
bool FillCards(const Task* t, Upload* u, int32_t mesh, uint8_t* p, uint32_t& turn)
{
    constexpr int kMax = 128;
    int32_t card[kMax]; bool found[kMax] = {}; int cards = 0, lo = INT32_MAX, hi = INT32_MIN;
    for (int i = 0; i < g_now.num; ++i) {
        if (g_now.pair[i].mesh != mesh) continue;
        const int32_t c = g_now.pair[i].card; int j = 0;
        while (j < cards && card[j] != c) ++j;
        if (j < cards) continue;
        if (cards == kMax) return false;
        card[cards++] = c;
        if (c < lo) lo = c;
        if (c > hi) hi = c;
    }
    const Groups g = GroupsOf(p);
    const int copies = At<int32_t>(p, 0x248), first = At<int32_t>(p, 0x244), n0 = u->num;
    int n = n0;
    uint8_t** const chunks = At<uint8_t**>(t->lumen, 0x2A0);
    const __m128i below = _mm_set1_epi32(lo), above = _mm_set1_epi32(hi);
    for (int i = 0; i < copies; i += 4) {
        const int end = i + 4 < copies ? i + 4 : copies;
        if (end - i == 4) {
            const __m128i x = _mm_loadu_si128(reinterpret_cast<const __m128i*>(g.at + i));
            if (_mm_movemask_epi8(_mm_or_si128(_mm_cmplt_epi32(x, below), _mm_cmpgt_epi32(x, above))) == 0xFFFF) continue;
        }
        for (int k = i; k < end; ++k)
            for (int j = 0; j < cards; ++j)
                if (g.at[k] == card[j]) { found[j] = true; u->index[n] = static_cast<uint32_t>(first + k); u->value[n++] = *Card(chunks, card[j]); break; }
    }
    for (int j = 0; j < cards; ++j) if (!found[j]) return false;
    const int stretch = g_cfg.lumenUpload == 3 ? 1 : kStretch;  // the check wants to see what the notes alone do
    const int parts = (copies + stretch - 1) / stretch, k0 = static_cast<int>(turn++ % parts) * stretch;
    for (int k = k0; k < copies && k < k0 + stretch && n - n0 < copies; ++k) {
        if (k + 12 < copies) Ask(Card(chunks, g.at[k + 12]));
        u->index[n] = static_cast<uint32_t>(first + k); u->value[n++] = *Card(chunks, g.at[k]);
    }
    u->num = n;
    return true;
}

#ifdef LPF_RIG
int32_t* g_table = nullptr; constexpr int kTable = 1 << 26;  // LumenUpload=3: what the graphics card's table holds by now
#endif

// Fills the table from the list; `one`: on this thread only.
void FillAll(const Task* t, const int32_t* list, int count, Upload* u, bool one)
{
    if (one || !FillShared(t, list, count, u)) u->num = FillPart(t, list, count, u->index, u->value, 0, 0, u->num, INT64_MAX);
}
void FillChanged(const Task* t, Upload* u)
{
    const int32_t* list = At<const int32_t*>(t->lumen, 0x880);
    const int count = At<int32_t>(t->lumen, 0x888), prims = At<int32_t>(t->scene, 0x2A70), n0 = u->num;
    static int32_t full[kList];
    if (InterlockedExchange(&g_partLock, 1)) { g_forget = 1; FillAll(t, list, count, u, false); return; }
    if (InterlockedExchange(&g_forget, 0) || g_knownLumen != t->lumen || t->capacity < g_knownCapacity || g_knownMode != g_cfg.lumenUpload) g_knownNum = 0;
    g_knownMode = g_cfg.lumenUpload;
    g_knownLumen = t->lumen; g_knownCapacity = t->capacity;
    const bool mine = g_armed && g_now.lumen == t->lumen;
    const bool part = mine && count == g_count && count < prims && count <= kList;
    uint8_t** const prim = At<uint8_t**>(t->scene, 0x2A68);
    int fulls = 0;
    for (int pass = 0; pass < 2; ++pass)  // first what is written in full: it may take the place of a mesh known so far
        for (int k = 0; k < count; ++k) {
            if (list[k] >= prims) continue;
            uint8_t* const p = prim[list[k]];
            const bool some = part && k >= g_from && At<int32_t>(p, 0x248) >= kBig;
            if (pass == 0) { if (!some) { Written(p, list[k], t->capacity); if (part) full[fulls++] = list[k]; } continue; }
            if (!some) continue;
            const Known w = KeyOf(p);
            if (const int at = w.p ? Knows(w) : -1; at >= 0 && FillCards(t, u, list[k], p, g_knownTurn[at])) {
                g_knownAt[at] = list[k];
#ifdef LPF_RIG
                InterlockedIncrement(&g_partMeshes); InterlockedExchangeAdd64(&g_saved, w.copies);
#endif
                continue;
            }
            Written(p, list[k], t->capacity); full[fulls++] = list[k];
        }
    FillAll(t, part ? full : list, part ? fulls : count, u, false);
#ifdef LPF_RIG
    if (g_cfg.lumenUpload == 3) {
        if (!g_table) g_table = static_cast<int32_t*>(VirtualAlloc(nullptr, sizeof(int32_t) * kTable, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
        for (int i = n0; g_table && i < u->num; ++i) if (u->index[i] < kTable) g_table[u->index[i]] = u->value[i];
        uint8_t** const chunks = At<uint8_t**>(t->lumen, 0x2A0);
        for (int k = 0; g_table && k < count; ++k) {
            const Known w = list[k] < prims ? KeyOf(prim[list[k]]) : Known{};
            for (int i = 0; w.p && i < w.copies && w.first + i < t->capacity && w.first + i < kTable; ++i) {
                const int32_t card = w.groups[i];
                const volatile int32_t* is = Card(chunks, card);
                int32_t& had = g_table[w.first + i];
                if (had == *is) continue;
                bool noted = false;  // changed since the fill: the note is there or comes in a moment
                for (const int64_t t0 = Now(); !noted && had != *is && TicksToMs(Now() - t0) < 3;) {
                    Lock lock(&g_heldLock);
                    for (int j = 0; j < g_held.num && !noted; ++j) noted = g_held.pair[j].card == card;
                }
                if (noted || had == *is) continue;
                if (InterlockedIncrement(&g_wrong) <= 20)
                    NOTE("WRONG: mesh %d (%s) copy %d of %d, card group %d, table %d, should be %d, seen %d (1 came, 2 went, 4 other mesh marked, 8 on the list already)",
                        list[k], part && k >= g_from ? "by card" : "in full", i, w.copies, card, had, *is, card < kEvents ? g_event[card] : -1);
                had = *is;  // each wrong entry counts once
            }
        }
    }
#endif
    (void)n0;
    if (mine) InterlockedExchange64(&g_armed, 0);
    InterlockedExchange(&g_partLock, 0);
}

#ifdef LPF_RIG
volatile LONG g_fills, g_meshes, g_copies, g_us, g_worst;
void Report()
{
    static int64_t last = 0;
    const int64_t now = Now();
    if (last && TicksToMs(now - last) < 5000) return;
    last = now;
    const LONG fills = InterlockedExchange(&g_fills, 0), meshes = InterlockedExchange(&g_meshes, 0), copies = InterlockedExchange(&g_copies, 0);
    const LONG us = InterlockedExchange(&g_us, 0), worst = InterlockedExchange(&g_worst, 0);
    if (fills) NOTE("LumenUpload %ld: %ld uploads, %ld meshes, %ld copies, %.2f ms, longest %.2f ms; %ld meshes by card, %lld copies not written again, %ld WRONG; %ld times another mesh was marked, %ld times on the list already; hooks %.2f ms, longest %.2f ms",
        g_cfg.lumenUpload, fills, meshes, copies, us / 1000.0, worst / 1000.0, InterlockedExchange(&g_partMeshes, 0), InterlockedExchange64(&g_saved, 0), g_wrong,
        InterlockedExchange(&g_strays, 0), InterlockedExchange(&g_listed, 0),
        InterlockedExchange(&g_hookUs, 0) / 1000.0, InterlockedExchange(&g_hookWorst, 0) / 1000.0);
}
#endif

void Fill(Task* t, Upload* u)
{
#ifdef LPF_RIG
    const int before = u->num; const int64_t t0 = Now();
#endif
    if (!g_cfg.lumenUpload || u->stride != 4) { g_fill(t, u); g_forget = 1; }
    else if (Parts() && g_upload) FillChanged(t, u);
    else FillAll(t, At<const int32_t*>(t->lumen, 0x880), At<int32_t>(t->lumen, 0x888), u, g_cfg.lumenUpload == 2);
    if (!Parts()) g_forget = 1;  // from now on nobody notes what the table holds
#ifdef LPF_RIG
    const LONG us = static_cast<LONG>(TicksToMs(Now() - t0) * 1000);
    InterlockedIncrement(&g_fills); InterlockedExchangeAdd(&g_meshes, At<int32_t>(t->lumen, 0x888)); InterlockedExchangeAdd(&g_copies, u->num - before);
    InterlockedExchangeAdd(&g_us, us); if (us > g_worst) g_worst = us;
#endif
}

// ---- LumenListRoom ----
constexpr int kSize = 32;            // bytes per entry
constexpr int kFrom = 16384;         // shorter lists grow as they do
constexpr int kRoom = 1 << 20;       // first room, in entries: 32 MB, used only as far as the list reaches
constexpr int kBigRoom = 8 << 20;    // for a list that outgrows it: 256 MB. Moving a million entries takes about 4 ms
struct List { void* data; int32_t num, max; };
using GrowFn = int (*)(uint32_t size, uint32_t align, int count, List* list, int32_t* num, int32_t* max);
using ResizeFn = void (*)(List* list, int64_t unused, int max, uint64_t size, uint32_t align);
GrowFn g_grow; ResizeFn g_resize;

int Grow(uint32_t size, uint32_t align, int count, List* l, int32_t* num, int32_t* max)
{
    const int64_t need = static_cast<int64_t>(l->num) + count;
    if (need <= l->max || need < kFrom || need > (1 << 28) || size != kSize) return g_grow(size, align, count, l, num, max);
    const int64_t t0 = Now(); const int had = l->max;
    if (g_cfg.lumenListRoom) {
        const int room = need <= kRoom ? kRoom : need <= kBigRoom ? kBigRoom : static_cast<int>(need * 2);
        g_resize(l, 0, room, kSize, align);
        l->max = room;
    }
    const int at = g_grow(size, align, count, l, num, max);
    NOTE("LumenListRoom %ld: list %p with %d entries had room for %d, now %d, %.2f ms", g_cfg.lumenListRoom, static_cast<void*>(l), at, had, l->max, TicksToMs(Now() - t0));
    (void)t0; (void)had;
    return at;
}
}  // namespace

bool InstallLumenFix()
{
    uint8_t* fill = FindCode("Lumen upload", 0x36BA200,
        "40 56 57 41 55 41 57 48 83 EC 28 48 8B 01 48 8B FA 48 8B F1 4C 8B B8 80 08 00 00 48 63 80 88 08 00 00 4D 8D 2C 87 4D 3B FD 0F 84 ?? ?? ?? ?? "
        "48 89 5C 24 58 48 89 6C 24 60 4C 89 64 24 68 4C 89 74 24 20 48 8B 56 08 49 63 07 3B 82 70 2A 00 00 0F 8D ?? ?? ?? ?? 48 8B C8 33 DB "
        "48 8B 82 68 2A 00 00 48 8B 2C C8 44 8B B5 48 02 00 00 44 8B A5 44 02 00 00 45 85 F6 0F 8E ?? ?? ?? ?? 44 8B 4E 10 8B 95 30 01 00 00 "
        "4C 8B 16 85 D2 7E 5A FF CA 48 8D 8D 20 01 00 00 48 8B 41 08 3B DA 0F 4C D3 48 85 C0 48 0F 45 C8 48 63 C2 44 8B 04 81 B8 01 60 00 60 "
        "41 F7 E8 C1 FA 0E 8B C2 C1 E8 1F 03 D0 69 C2 AA AA 00 00 48 63 CA 44 2B C0 49 63 C0 4C 8D 04 40 49 8B 82 A0 02 00 00 4D 03 C0 "
        "48 8B 0C C8 42 8B 44 C1 14 EB 05");
    uint8_t* tail = fill ? FindCode("Lumen upload, end", 0x36BA2ED,
        "42 8D 14 23 89 44 24 50 41 3B D1 7D 2D 8B 4F 10 48 8B 07 89 14 88 8B 4F 10 8B 57 18 44 8B C2 8D 41 01 0F AF CA 48 8D 54 24 50 89 47 10 48 03 4F 08 E8 ?? ?? ?? ?? "
        "44 8B 4E 10 FF C3 41 3B DE 0F 8C ?? ?? ?? ?? 49 83 C7 04 4D 3B FD") : nullptr;
    g_fill = tail == fill + 0xED && tail ? reinterpret_cast<FillFn>(Detour(fill, 7, reinterpret_cast<void*>(Fill))) : nullptr;
    uint8_t* added = g_fill ? FindCode("Lumen card added", 0x36BC160, "4C 8B DC 55 57 41 54 41 56 49 8D AB 58 FF FF FF 48 81 EC 88 01 00 00 48 8B 05 ?? ?? ?? ?? 48 33 C4 48 89 45 60 4C 8B E1 8B FA B8 01 60 00 60 F7 EA") : nullptr;
    uint8_t* mark = added ? FindCode("Lumen card added, mesh", 0x36BC493, "49 8D 8C 24 80 08 00 00 44 89 2C 82 41 8B 96 88 01 00 00 E8 ?? ?? ?? ?? 48 83 C3 08") : nullptr;
    uint8_t* removed = mark ? FindCode("Lumen card removed", 0x36D4E60, "4C 8B DC 55 53 41 54 41 55 49 8D AB 98 FD FF FF 48 81 EC 48 03 00 00 48 8B 05 ?? ?? ?? ?? 48 33 C4 48 89 85 F0 01 00 00 44 8B D2") : nullptr;
    uint8_t* upload = removed ? FindCode("Lumen uploads", 0x36E1FB0, "48 89 5C 24 20 55 56 57 41 54 41 55 41 56 41 57 48 8D 6C 24 E9 48 81 EC C0 00 00 00 48 8B 05 ?? ?? ?? ?? 48 33 C4 48 89 45 07 48 8B 5D 7F 33 F6 4C 8B 7D 77 4C 8B E2 4C 89 45 B7") : nullptr;
    uint8_t* list = upload ? FindCode("Lumen uploads, list", 0x36E2A45, "48 8B 93 80 08 00 00 48 63 83 88 08 00 00 4C 8D 0C 82") : nullptr;
    if (list) {
        g_add = reinterpret_cast<AddFn>(Rip(mark + 0x13, 1, 5));
        g_added = reinterpret_cast<CardsFn>(Detour(added, 16, reinterpret_cast<void*>(Added)));
        g_removed = reinterpret_cast<CardsFn>(Detour(removed, 16, reinterpret_cast<void*>(Removed)));
        if (g_added && g_removed) g_upload = reinterpret_cast<UploadFn>(Detour(upload, 16, reinterpret_cast<void*>(Uploads)));
    }
    if (g_fill && !g_upload) Log("[lumen] LumenUpload: writes whole meshes (the place where cards come and go was not found)");
    Log(g_fill ? "[lumen] installed: LumenUpload %ld" : "[lumen] LumenUpload NOT installed", g_cfg.lumenUpload);
#ifdef LPF_RIG
    if (g_fill) AddFrameCallback(Report);
#endif

    // The places in one function where these lists grow.
    static const struct { uint32_t rva; int call; const char* code; } kSites[] = {
        {0x3798771, 0x25, "48 8D 4B 08 4C 8B CB 48 8D 43 0C BA 04 00 00 00 48 89 44 24 28 41 B8 01 00 00 00 48 89 4C 24 20 B9 20 00 00 00 E8 ?? ?? ?? ?? 48 8D 4B 10 33 D2"},
        {0x3798E09, 0x25, "49 8D 4E 08 4D 8B CE 49 8D 46 0C BA 04 00 00 00 48 89 44 24 28 41 B8 01 00 00 00 48 89 4C 24 20 B9 20 00 00 00 E8 ?? ?? ?? ?? 49 8D 4E 10 33 D2"},
        {0x3798F3F, 0x26, "BA 04 00 00 00 4C 8B CE 48 0F 44 D9 B9 20 00 00 00 8B 1B 2B D8 48 8D 46 0C 48 89 44 24 28 4C 89 44 24 20 44 8B C3 E8 ?? ?? ?? ?? 48 63 C8 8B D3 48 C1 E1 05"},
        {0x379904F, 0x25, "48 8D 4B 08 4C 8B CB 48 8D 43 0C BA 04 00 00 00 48 89 44 24 28 41 B8 01 00 00 00 48 89 4C 24 20 B9 20 00 00 00 E8 ?? ?? ?? ?? 48 8D 4B 10 89 85"},
    };
    uint8_t* call[4]; bool ok = true;
    for (int i = 0; i < 4 && ok; ++i) {
        uint8_t* p = FindCode("Lumen list", kSites[i].rva, kSites[i].code);
        call[i] = p ? p + kSites[i].call : nullptr;
        ok = p && Rip(call[i], 1, 5) == Rip(call[0], 1, 5);
    }
    uint8_t* resize = ok ? FindCode("list resize", 0x12C8770,
        "40 53 48 83 EC 20 48 8B D9 48 8B 09 48 85 C9 75 05 45 85 C0 74 25 45 85 C0 78 26 49 8D 41 FF 48 3D FE FF FF 7F 77 1A 49 63 D0 44 8B 44 24 50 49 0F AF D1 E8 ?? ?? ?? ?? 48 89 03") : nullptr;
    uint8_t* grow = ok ? Rip(call[0], 1, 5) : nullptr;
    ok = resize && grow[0xA0] == 0xE8 && Rip(grow + 0xA0, 1, 5) == resize;  // the engine's growing ends in this resize
    if (ok) {
        g_grow = reinterpret_cast<GrowFn>(grow); g_resize = reinterpret_cast<ResizeFn>(resize);
        for (uint8_t* c : call) ok = RedirectCall(c, reinterpret_cast<void*>(Grow)) && ok;
    }
    Log(ok ? "[lumen] installed: LumenListRoom %ld" : "[lumen] LumenListRoom NOT installed", g_cfg.lumenListRoom);
    return g_fill && ok;
}
}  // namespace lpf
