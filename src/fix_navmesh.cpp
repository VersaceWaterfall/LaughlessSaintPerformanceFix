// Navmesh streaming. When a streamed cell brings a piece of navmesh, the game adds its tiles (up to 4,600) one by one, and each is
// linked to the tiles around it (Detour's dtNavMesh::addTile / connectExtLinks). A place on the map holds up to a hundred tiles on
// top of each other, so that is up to 440,000 pairs of tiles. For each pair, in both directions, the game walks all polygons for
// edges on the tile border, and for each such edge all polygons of the other tile for a matching one: 20-175 ms in one frame.
// Hardly any of the pairs touch. The fix keeps, for each tile, a list of its border edges and where they lie, and does the game's
// comparison only for pairs whose borders can meet. The order of tiles and edges, every comparison and every calculation are the
// game's own, so the links come out bit for bit the same. Removing a tile skips the same pairs.
// What is left is spread over several frames (NavmeshSpread).
#include "patch.h"
#include <string.h>

namespace lpf {
namespace {
constexpr int kTile = 0xA8;  // sizeof(dtMeshTile)
struct Point { double v[3]; };
struct Edge { double pos, lo, loY, hi, hiY; uint16_t poly; uint8_t edge, side; bool up; };  // side 0, 2, 4, 6: x+, z+, x-, z-
struct Box { float posMin, posMax, lo, hi, yMin, yMax; };           // where the edges of one side lie
struct Border { int first, num; int sideFirst[4], sideNum[4]; Box box[4]; bool odd, jumps; };
struct Item { void* tile; uint32_t salt; int border; Box box[4]; bool jumps; };
struct Column { int x, y; uint32_t batch; bool jumps; int num, max; Item* items; Box box[4]; };  // the tiles of one place, newest last

using ConnectFn = void (*)(void* nav, void* tile, void* target, int side, bool clusters);
using HeightFn = double (*)(void* tile, int poly, const double* at);
using ResizeFn = void (*)(void* array, int num);
using ClusterFn = void (*)(void* nav, void* tile, uint32_t cluster, void* target, uint32_t targetCluster, uint8_t flags, uint8_t once);
using UnlinkFn = void (*)(void* nav, void* tile, void* target);
using ChunkFn = void (*)(void* navmesh, void* chunk);
ConnectFn g_connect, g_jumpLinks;
HeightFn g_height;
ResizeFn g_resizeLinks;
ClusterFn g_clusterLink;
UnlinkFn g_unlink;
ChunkFn g_attachChunk, g_detachChunk;
void* (*g_get)(const void* weak);
void (*g_make)(void* weak, void* const* object);

template <class T> struct Pool {  // grows, never shrinks; items are addressed by index
    T* data = nullptr; int num = 0, max = 0;
    T* Add()
    {
        if (num == max) {
            const int m = max * 2 + 1024;
            void* p = data ? HeapReAlloc(GetProcessHeap(), 0, data, sizeof(T) * static_cast<size_t>(m))
                           : HeapAlloc(GetProcessHeap(), 0, sizeof(T) * static_cast<size_t>(m));
            if (!p) return nullptr;
            data = static_cast<T*>(p); max = m;
        }
        return data + num++;
    }
};
// What the fix remembers about the navmesh. All of it can be thrown away at any time; that happens when tiles were added or removed
// without the fix (switched off, or by another thread), for another navmesh, and when the lists have grown too long.
Pool<Edge> g_edges;
Pool<int> g_bySide;                   // indices into g_edges, grouped by side
Pool<Border> g_borders;
int* g_slots; int g_numSlots; void* g_tiles;  // the border of each tile of the navmesh, -1: not known
constexpr int kColumns = 32768;
Column g_columns[kColumns]; int g_numColumns = 0;
volatile LONG g_stale = 1; int g_resets = 0;
float g_reach;                        // twice the climbing height, plus a little
uint32_t g_batch = 0;                 // within a batch nobody else touches the navmesh; a column is checked once per batch
int g_depth = 0;

bool Prepare(void* nav)               // at the start of each use
{
    auto* tiles = At<void*>(nav, 0xE8); const int max = At<int>(nav, 0x88);
    g_reach = static_cast<float>(At<double>(nav, 0x10) * 2) + 0.5f;
    if (!InterlockedExchange(&g_stale, 0) && tiles == g_tiles && max == g_numSlots && g_edges.num < 300000 && g_numColumns < kColumns / 2) return true;
    if (max != g_numSlots || !g_slots) {
        if (g_slots) VirtualFree(g_slots, 0, MEM_RELEASE);
        g_slots = static_cast<int*>(VirtualAlloc(nullptr, 4 * static_cast<size_t>(max), MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    }
    g_numSlots = g_slots ? max : 0; g_tiles = tiles;
    if (g_slots) memset(g_slots, 0xFF, 4 * static_cast<size_t>(max));
    ++g_resets;
    g_edges.num = g_bySide.num = g_borders.num = g_numColumns = 0;
    for (Column& c : g_columns) { c.num = 0; c.batch = 0; c.x = INT32_MIN; }
    return g_slots != nullptr;
}

constexpr float kFar = 1e30f;
Box None() { return {kFar, -kFar, kFar, -kFar, kFar, -kFar}; }
void Include(Box& b, const Box& a)
{
    if (a.posMin < b.posMin) b.posMin = a.posMin;
    if (a.posMax > b.posMax) b.posMax = a.posMax;
    if (a.lo < b.lo) b.lo = a.lo;
    if (a.hi > b.hi) b.hi = a.hi;
    if (a.yMin < b.yMin) b.yMin = a.yMin;
    if (a.yMax > b.yMax) b.yMax = a.yMax;
}
// Can edges in these two places be linked? Generous: the game's tolerance along the ground is 0.01, the rest is for rounding to
// float. In height the game links edges that cross or are within twice the climbing height (g_reach) at one end.
bool Meet(const Box& a, const Box& b)
{
    return a.posMin - b.posMax < 0.5f && b.posMin - a.posMax < 0.5f && a.lo - b.hi < 0.5f && b.lo - a.hi < 0.5f
           && a.yMin - b.yMax < g_reach && b.yMin - a.yMax < g_reach;
}

void Build(void* tile, Border& b)
{
    auto* header = At<uint8_t*>(tile, 8); auto* polys = At<uint8_t*>(tile, 0x10); auto* verts = At<float*>(tile, 0x18);
    b = {g_edges.num, 0, {}, {}, {None(), None(), None(), None()}, false, At<uint16_t>(header, 0x1A) || At<uint16_t>(header, 0x1E)};
    const double* org = &At<double>(header, 0x28);
    auto point = [&](void* p, int j) {
        const float* f = verts + At<uint16_t>(p, 4 + j * 2) * 3;
        return Point{{f[0] + org[0], f[1] + org[1], f[2] + org[2]}};
    };
    for (int i = 0, n = At<uint16_t>(header, 4); i < n; ++i) {
        uint8_t* p = polys + i * 0x20;
        for (int j = 0, nv = p[0x1E]; j < nv; ++j) {
            const uint16_t nei = At<uint16_t>(p, 0x10 + j * 2);
            if (!(nei & 0x8000)) continue;
            Edge* e = nei & 0x7FF9 ? nullptr : g_edges.Add();        // other sides do not occur
            if (!e) { b.odd = true; continue; }
            ++b.num;
            const Point a = point(p, j), c = point(p, (j + 1) % nv);
            const int along = nei & 2 ? 0 : 2;                       // the axis the border runs along
            const bool up = a.v[along] < c.v[along];
            const Point &lo = up ? a : c, &hi = up ? c : a;
            *e = {a.v[2 - along], lo.v[along], lo.v[1], hi.v[along], hi.v[1], static_cast<uint16_t>(i), static_cast<uint8_t>(j), static_cast<uint8_t>(nei), up};
            if (!(e->pos - e->pos == 0 && e->hi - e->lo >= 0 && e->loY - e->hiY < 1e20)) b.odd = true;  // not a number
        }
    }
    for (int s = 0; s < 4; ++s) {
        b.sideFirst[s] = g_bySide.num;
        for (int i = b.first; i < b.first + b.num; ++i) {
            const Edge& e = g_edges.data[i];
            if (e.side != s * 2) continue;
            int* k = g_bySide.Add();
            if (!k) { b.odd = true; break; }
            *k = i; ++b.sideNum[s];
            const float pos = static_cast<float>(e.pos), y0 = static_cast<float>(e.loY), y1 = static_cast<float>(e.hiY);
            Include(b.box[s], {pos, pos, static_cast<float>(e.lo), static_cast<float>(e.hi), y0 < y1 ? y0 : y1, y0 < y1 ? y1 : y0});
        }
    }
    if (b.odd) for (Box& x : b.box) x = {-kFar, kFar, -kFar, kFar, -kFar, kFar};  // meets everything, and the game's own code does the rest
}

int& SlotOf(void* tile) { return g_slots[(static_cast<uint8_t*>(tile) - static_cast<uint8_t*>(g_tiles)) / kTile]; }

int BorderOf(void* tile, bool fresh)
{
    int& slot = SlotOf(tile);
    if (slot >= 0 && !fresh) return slot;
    if (!g_borders.Add()) return slot = -1;
    Build(tile, g_borders.data[g_borders.num - 1]);
    return slot = g_borders.num - 1;
}

bool Put(Column& c, void* tile, bool fresh)
{
    if (c.num == c.max) {
        const int m = c.max * 2 + 4;
        void* p = c.items ? HeapReAlloc(GetProcessHeap(), 0, c.items, sizeof(Item) * static_cast<size_t>(m)) : HeapAlloc(GetProcessHeap(), 0, sizeof(Item) * static_cast<size_t>(m));
        if (!p) return false;
        c.items = static_cast<Item*>(p); c.max = m;
    }
    const int k = BorderOf(tile, fresh);
    if (k < 0) return false;
    const Border& b = g_borders.data[k];
    Item& it = c.items[c.num++];
    it = {tile, At<uint32_t>(tile, 0), k, {b.box[0], b.box[1], b.box[2], b.box[3]}, b.jumps};
    c.jumps |= b.jumps;
    for (int s = 0; s < 4; ++s) Include(c.box[s], b.box[s]);
    return true;
}

// The tiles at one place, as the game's getTilesAt finds them (it goes from the newest to the oldest). nullptr: out of memory.
Column* Place(void* nav, int x, int y)
{
    const uint32_t h = static_cast<uint32_t>(x) * 0x8DA6B343u + static_cast<uint32_t>(y) * 0xD8163841u;
    Column* c = &g_columns[(h ^ h >> 15) & (kColumns - 1)];
    while (c->x != INT32_MIN && (c->x != x || c->y != y)) c = c == g_columns + kColumns - 1 ? g_columns : c + 1;
    if (c->x == INT32_MIN) { if (g_numColumns >= kColumns - 1) return nullptr; ++g_numColumns; c->x = x; c->y = y; c->num = 0; c->batch = 0; }
    if (c->batch == g_batch) return c;
    void* head = At<void**>(nav, 0xD8)[static_cast<int>(h) & At<int>(nav, 0x90)];
    auto here = [&](void* t) { void* hd = At<void*>(t, 8); return hd && At<int>(hd, 8) == x && At<int>(hd, 0xC) == y; };
    // The border is compared too: another navmesh (a save loaded later) can lie at the same addresses, and its salts start again.
    auto known = [&](const Item& i, void* t) { return i.tile == t && i.salt == At<uint32_t>(t, 0) && i.border == SlotOf(t); };
    int k = c->num; bool same = true;
    for (void* t = head; t && same; t = At<void*>(t, 0x60)) if (here(t)) { --k; same = k >= 0 && known(c->items[k], t); }
    if (!same || k) {  // tiles came or went since the last time
        static void* list[2048]; int n = 0;
        for (void* t = head; t; t = At<void*>(t, 0x60)) if (here(t)) { if (n == 2048) return nullptr; list[n++] = t; }
        c->num = 0; c->jumps = false;
        for (Box& b : c->box) b = None();
        while (n) if (!Put(*c, list[--n], false)) return nullptr;
    }
    c->batch = g_batch;
    return c;
}

// The game's test (dtNavMesh::findConnectingPolys): do two border edges touch, and are they close enough in height?
bool Touch(const Edge& a, const Edge& b, double climb, double& from, double& to, void* tileA, void* tileB)
{
    const double lo = b.lo > a.lo ? b.lo : a.lo, hi = b.hi < a.hi ? b.hi : a.hi;
    if (!(hi - lo >= 0.01f)) return false;
    const double ad = (a.hiY - a.loY) / (a.hi - a.lo), ak = a.loY - a.lo * ad;
    const double bd = (b.hiY - b.loY) / (b.hi - b.lo), bk = b.loY - b.lo * bd;
    const double dLo = (lo * bd + bk) - (lo * ad + ak), dHi = (hi * bd + bk) - (hi * ad + ak);
    from = lo; to = hi;
    if (!(dHi * dLo >= 0)) return true;                              // the edges cross
    const double limit = (climb + climb) * (climb + climb);
    const bool nearLo = limit >= dLo * dLo, nearHi = limit >= dHi * dHi;
    if (nearLo == nearHi) return nearLo;
    auto start = [&](const Edge& e) {                                // only one end is near: ask the detailed surface there
        const double u = nearLo ? lo : hi, y = e.up ? e.loY : e.hiY;
        return e.side & 2 ? Point{{u, y, e.pos}} : Point{{e.pos, y, u}};
    };
    const double h = g_height(tileA, a.poly, start(a).v) - g_height(tileB, b.poly, start(b).v);
    return !((h < 0 ? -h : h) > climb);
}

struct Link { uint64_t ref; uint32_t next; uint8_t edge, side, bmin, bmax; };

uint8_t Portion(double t) { return static_cast<uint8_t>(static_cast<int>((t >= 0 ? (t < 1 ? t : 1) : 0) * 255.0)); }

void AddLink(void* tile, const Edge& e, uint64_t ref, double from, double to)
{
    const uint32_t fixedNum = At<uint16_t>(At<void*>(tile, 8), 0x10);
    Link* fixedLinks = At<Link*>(tile, 0x20);
    uint32_t i = At<uint32_t>(tile, 4);  // free links of the tile's own block, then the growing array
    Link* l;
    if (i != ~0u) { l = fixedLinks + i; At<uint32_t>(tile, 4) = l->next; if (i >= fixedNum) l = At<Link*>(tile, 0x90) + (i - fixedNum); }
    else {
        if (At<int>(tile, 0xA0) == -1) {
            const int n = At<int>(tile, 0x98);
            At<int>(tile, 0xA0) = n;
            g_resizeLinks(&At<uint8_t>(tile, 0x90), n + 1);
            At<Link*>(tile, 0x90)[n] = {0, ~0u, 0, 0, 0, 0};
        }
        const int n = At<int>(tile, 0xA0);
        l = At<Link*>(tile, 0x90) + n;
        At<uint32_t>(tile, 0xA0) = l->next;
        i = static_cast<uint32_t>(n) + fixedNum;
    }
    uint32_t& first = At<uint32_t>(At<uint8_t*>(tile, 0x10), e.poly * 0x20);
    const double start = e.up ? e.lo : e.hi, inv = 1.0 / ((e.up ? e.hi : e.lo) - start);
    const double t0 = (from - start) * inv, t1 = (to - start) * inv;
    *l = {ref, first, e.edge, e.side, Portion(t1 < t0 ? t1 : t0), Portion(t1 > t0 ? t1 : t0)};
    first = i;
}

// dtNavMesh::connectExtLinks: links from `tile` to `target`. side -1: any.
void Connect(void* nav, void* tile, const Border& A, void* target, const Border& B, int side, bool clusters)
{
    if (A.odd || B.odd) return g_connect(nav, tile, target, side, clusters);
    const double climb = At<double>(nav, 0x10);
    const uint32_t polyBits = At<uint32_t>(nav, 0xF8), tileBits = At<uint32_t>(nav, 0xF4);
    const uint64_t base = static_cast<uint64_t>(At<uint32_t>(target, 0)) << (polyBits + tileBits)
                          | static_cast<uint64_t>((static_cast<uint8_t*>(target) - static_cast<uint8_t*>(g_tiles)) / kTile) << polyBits;
    for (int i = A.first; i < A.first + A.num; ++i) {
        const Edge& a = g_edges.data[i];
        if (side != -1 && a.side != side) continue;
        const int s = a.side >> 1 ^ 2;
        int done = -1;  // the game takes at most one edge of each polygon
        for (int k = B.sideFirst[s]; k < B.sideFirst[s] + B.sideNum[s]; ++k) {
            const Edge& b = g_edges.data[g_bySide.data[k]];
            const double gap = a.pos - b.pos;
            if (gap > 0.01f || gap < -0.01f || b.poly == done) continue;
            double from, to;
            if (!Touch(a, b, climb, from, to, tile, target)) continue;
            done = b.poly;
            AddLink(tile, a, base | b.poly, from, to);
            if (!clusters) continue;
            const auto *ca = At<uint16_t*>(tile, 0x78), *cb = At<uint16_t*>(target, 0x78);
            if (!ca || !cb || a.poly >= At<uint16_t>(At<void*>(tile, 8), 0x1C) || b.poly >= At<uint16_t>(At<void*>(target, 8), 0x1C)) continue;
            g_clusterLink(nav, tile, ca[a.poly], target, cb[b.poly], 1, 1);
            g_clusterLink(nav, target, cb[b.poly], tile, ca[a.poly], 2, 1);
        }
    }
}

bool Ours(void* nav)  // may the fix handle this call? If not, what it remembers is out of date from here on.
{
    if (g_cfg.navmeshLinks && GetCurrentThreadId() == g_gameThread && Prepare(nav)) { if (!g_depth) ++g_batch; return true; }
    InterlockedExchange(&g_stale, 1);
    return false;
}

const int kDx[8] = {1, 1, 0, -1, -1, -1, 0, 1}, kDy[8] = {0, 1, 1, 1, 0, -1, -1, -1};

bool MeetAny(const Box* a, const Box* b) { return Meet(a[0], b[2]) || Meet(a[1], b[3]) || Meet(a[2], b[0]) || Meet(a[3], b[1]); }
// Streamed pieces with tiles still to attach (see "spreading" below).
struct Weak { int32_t index, serial; };
struct Piece { Weak nav, chunk; int next; };
Piece g_queue[64]; int g_numQueued = 0;

#ifdef LPF_NAVCHECK  // test build: compares everything with the game's own code
#include "../tests/rig/nav_check.inc"
#else
#define CHECKING false
#define HOLD false
#define CheckPlace(...) (void)0
#define CheckPair(...) (void)0
#define CheckUnlink(...) (void)0
#define STAT(chunk, what)
#endif

}  // namespace

// The part of dtNavMesh::addTile that links the new tile (already the first at its place) with all others. false: the game does it.
extern "C" bool LpfNavLinkTile(void* nav, void* tile)
{
    if (!Ours(nav)) return false;
    void* header = At<void*>(tile, 8);
    const int x = At<int>(header, 8), y = At<int>(header, 0xC);
    const bool clusters = At<uint16_t>(header, 0x24) != 0, noJumps = At<uint8_t>(nav, 0xD4) != 0;
    const int own = BorderOf(tile, true);
    Column* at[9]; int num[9];
    for (int i = -1; i < 8; ++i) {  // first everything that can fail
        Column* c = own < 0 ? nullptr : Place(nav, i < 0 ? x : x + kDx[i], i < 0 ? y : y + kDy[i]);
        if (i < 0 && c && !(c->num && c->items[c->num - 1].tile == tile) && !Put(*c, tile, false)) c = nullptr;
        if (!c) { InterlockedExchange(&g_stale, 1); return false; }
        at[i + 1] = c; num[i + 1] = c->num;
        if (CHECKING) CheckPlace(nav, *c);
    }
    const Border& A = g_borders.data[own];
    for (int i = -1; i < 8; ++i) {
        const Column& c = *at[i + 1];
        const int s = i >> 1, back = (i - 4) & 7;
        const bool edges = i < 0 ? MeetAny(A.box, c.box) : !(i & 1) && Meet(A.box[s], c.box[s ^ 2]);
        if (!CHECKING && !edges && (noJumps || (!A.jumps && !c.jumps))) continue;
        for (int k = num[i + 1]; k-- > 0;) {
            const Item& n = c.items[k];
            const bool meet = edges && n.tile != tile && (i < 0 ? MeetAny(A.box, n.box) : Meet(A.box[s], n.box[s ^ 2]));
            if (CHECKING && n.tile != tile && !(i > 0 && i & 1)) CheckPair(nav, tile, A, n.tile, g_borders.data[n.border], i < 0 ? -1 : i, i < 0 ? -1 : back, clusters, meet);
            else if (meet) {
                const Border& B = g_borders.data[n.border];
                Connect(nav, tile, A, n.tile, B, i < 0 ? -1 : i, clusters);
                Connect(nav, n.tile, B, tile, A, i < 0 ? -1 : back, clusters);
            }
            if (noJumps) continue;
            if (n.jumps && n.tile != tile) g_jumpLinks(nav, tile, n.tile, i < 0 ? -1 : i, clusters);
            if (A.jumps) g_jumpLinks(nav, n.tile, tile, i < 0 ? -1 : back, clusters);
        }
    }
    return true;
}

// The part of dtNavMesh::removeTile that drops all links to the tile (no longer in the list of its place). The game walks every link
// of every tile around; links only exist between tiles whose borders can meet, or which have jump links (off-mesh connections).
extern "C" bool LpfNavUnlinkTile(void* nav, void* tile)
{
    if (!Ours(nav)) return false;
    void* header = At<void*>(tile, 8);
    const int x = At<int>(header, 8), y = At<int>(header, 0xC), own = BorderOf(tile, false);
    Column* at[9];
    for (int i = -1; i < 8; ++i)
        if (!(at[i + 1] = own < 0 ? nullptr : Place(nav, i < 0 ? x : x + kDx[i], i < 0 ? y : y + kDy[i]))) { InterlockedExchange(&g_stale, 1); return false; }
    Column& c0 = *at[0];
    for (int k = c0.num; k-- > 0;) if (c0.items[k].tile == tile) { memmove(c0.items + k, c0.items + k + 1, sizeof(Item) * static_cast<size_t>(--c0.num - k)); break; }
    const Border& A = g_borders.data[own];
    for (int i = -1; i < 8; ++i) {
        const Column& c = *at[i + 1];
        for (int k = c.num; k-- > 0;) {
            const Item& n = c.items[k];
            if (A.jumps || n.jumps || (i < 0 ? MeetAny(A.box, n.box) : !(i & 1) && Meet(A.box[i >> 1], n.box[i >> 1 ^ 2]))) g_unlink(nav, n.tile, tile);
            else if (CHECKING) CheckUnlink(nav, n.tile, tile);
        }
    }
    SlotOf(tile) = -1;
    return true;
}

// Both are entered by a jump out of the middle of the game's function, where no volatile register is in use, and go back either to
// the replaced instructions or, when the work is done, behind the game's loops, with the state those would have left.
// (.seh_*: the frame of the game's function, for stack traces.)
extern "C" { void *LpfNavAddOn, *LpfNavAddDone, *LpfNavRemoveOn, *LpfNavRemoveDone; void LpfNavAdd(); void LpfNavRemove(); }
__asm__(R"(
.text
.seh_proc LpfNavAdd
LpfNavAdd:
    .seh_pushreg %rbp
    .seh_pushreg %r13
    .seh_stackalloc 0x168
    .seh_savereg %rbx, 0x180
    .seh_savereg %rsi, 0x160
    .seh_savereg %rdi, 0x158
    .seh_savereg %r12, 0x150
    .seh_savereg %r14, 0x148
    .seh_savereg %r15, 0x140
    .seh_endprologue
    mov %rbp, %rcx
    mov %rbx, %rdx
    call LpfNavLinkTile
    test %al, %al
    je 1f
    movq $0, 0x138(%rsp)
    jmp *LpfNavAddDone(%rip)
1:  jmp *LpfNavAddOn(%rip)
.seh_endproc
.seh_proc LpfNavRemove
LpfNavRemove:
    .seh_pushreg %rbx
    .seh_pushreg %rsi
    .seh_pushreg %rdi
    .seh_pushreg %r12
    .seh_pushreg %r13
    .seh_stackalloc 0x140
    .seh_savereg %r14, 0x178
    .seh_savereg %r15, 0x180
    .seh_endprologue
    mov %rsi, %rcx
    mov %rdi, %rdx
    call LpfNavUnlinkTile
    test %al, %al
    je 1f
    movq $0, 0x138(%rsp)
    mov %rbp, 0x170(%rsp)
    xor %ecx, %ecx
    jmp *LpfNavRemoveDone(%rip)
1:  jmp *LpfNavRemoveOn(%rip)
.seh_endproc
)");

namespace {
// A batch: one tile, all tiles of a streamed piece, or one frame's share of it. Only on the game thread.
struct Batch {
    const bool ours = GetCurrentThreadId() == g_gameThread;
    Batch() { if (ours && !g_depth++) ++g_batch; }
    ~Batch() { if (ours) --g_depth; }
};

// ---- spreading a streamed piece over frames ----
// A piece has up to 4,600 tiles. The game's AttachTiles handles the tile array of the piece from start to end; the fix shows it a
// few tiles at a time. The first share is done at once, the rest in the next frames, in the order in which the pieces came in.
int64_t g_lastFrame = 0;

void Attach(void* nav, void* chunk, int& next, int64_t until)
{
    uint8_t* const tiles = At<uint8_t*>(chunk, 0x30); const int num = At<int>(chunk, 0x38);
    while (next < num) {
        const int n = num - next < 16 ? num - next : 16;
        At<uint8_t*>(chunk, 0x30) = tiles + next * 0x48; At<int>(chunk, 0x38) = n;
        g_attachChunk(nav, chunk);
        At<uint8_t*>(chunk, 0x30) = tiles; At<int>(chunk, 0x38) = num;
        next += n;
        if (Now() >= until) break;
    }
}

int64_t Ticks(double ms) { return static_cast<int64_t>(ms / TicksToMs(1000000) * 1000000); }

void Drop(int i) { memmove(g_queue + i, g_queue + i + 1, sizeof(Piece) * static_cast<size_t>(--g_numQueued - i)); }

void Forget(void* chunk)
{
    for (int i = g_numQueued; i-- > 0;) if (g_get(&g_queue[i].chunk) == chunk) Drop(i);
}

void AttachChunkHook(void* nav, void* chunk)
{
    Batch b;
    if (!b.ours) return g_attachChunk(nav, chunk);
    Forget(chunk);
    STAT(chunk, "attach");
    // While a world is loading (its navmesh is new) the pieces are attached at once, as the game does it: characters that start moving
    // must find their navmesh. The same in a frame that is long already.
    static Weak known; static int64_t since;
    const int64_t now = Now();
    if (g_get(&known) != nav) { g_make(&known, &nav); since = now; }
    if (!g_cfg.navmeshSpread || g_numQueued >= 64 || now - since < Ticks(15000) || now - g_lastFrame > Ticks(100)) return g_attachChunk(nav, chunk);
    int next = 0;
    if (!g_numQueued) Attach(nav, chunk, next, now + Ticks(1));
    if (next >= At<int>(chunk, 0x38)) return;
    Piece& p = g_queue[g_numQueued++];
    p.next = next;
    g_make(&p.nav, &nav); g_make(&p.chunk, &chunk);
}

void DetachChunkHook(void* nav, void* chunk)
{
    Batch b;
    if (b.ours) Forget(chunk);  // tiles that were not attached yet are skipped by the game's code
    STAT(chunk, "detach");
    g_detachChunk(nav, chunk);
}

// ---- the same for a piece that leaves: see fix_areas.cpp, which calls this before it ends the first actor of the cell ----
// The game takes a piece out in the EndPlay of its actor (321B0C0 > navigation system 53D05B0 > navmesh 53FB490 > DetachTiles),
// up to 8 ms. DetachTiles skips tiles that are not attached, so what is taken out here before is simply not there any more then.
uint8_t *g_actorEnd, *g_systemRemove, *g_meshRemove, *g_detachCode;
uint8_t* (*g_worldOf)(void* actor);
uint8_t* (*g_chunkOf)(void* nav, void* chunksOfActor);
template <class T> T Virtual(void* object, int slot) { return At<T>(At<void*>(object, 0), slot); }

void EachFrame()
{
    g_lastFrame = Now();
    if (HOLD || !g_numQueued) return;
    Batch b;
    int left = 0;
    for (int i = 0; i < g_numQueued; ++i) if (void* c = g_get(&g_queue[i].chunk)) left += At<int>(c, 0x38) - g_queue[i].next;
    // At least 1 ms per frame, more when much is waiting (after a teleport), so that it never takes more than a fraction of a second.
    const int64_t until = g_cfg.navmeshSpread ? g_lastFrame + Ticks(1 + left / 4000.0) : INT64_MAX;
    while (g_numQueued && Now() < until) {
        Piece& p = g_queue[0];
        void *nav = g_get(&p.nav), *chunk = g_get(&p.chunk);
        if (nav && chunk) {
            STAT(chunk, "share");
            Attach(nav, chunk, p.next, until);
            if (p.next < At<int>(chunk, 0x38)) break;
        }
        Drop(0);
    }
}

// The code the fix calls, and the code it replaces: every offset, constant and formula used above is in these bytes.
struct Code { const char* name; uint32_t rva; const char* bytes; };
const Code kCode[] = {
    {"navmesh: addTile", 0x5385980,
     "44 89 4C 24 20 44 89 44 24 18 55 41 55 48 81 EC 68 01 00 00 66 83 3A 08 4C 8B EA"},
    {"navmesh: tile layout", 0x5385B63,
     "48 89 1C D0 49 8D 55 58 45 0F B7 45 04 45 0F B7 75 18 41 0F B7 4D 06 45 0F B7 4D 10 45 0F B7 55 12 45 0F B7 5D 14 41 "
     "0F B7 7D 16 48 8D 0C 49 41 0F B7 75 1A 48 8D 0C 8D 07 00 00 00 45 0F B7 65 1E 48 83 E1 F8 41 0F B7 45 24 48 89 53 18 "
     "48 03 D1 41 8B C8 48 89 53 10 48 C1 E1 05 48 03 CA 41 C1 E6 04 48 89 4B 20 41 8B D1 48 C1 E2 04 48 03 D1 4B 8D 0C 52 "
     "4C 8D 04 4D 07 00 00 00 48 89 53 28 49 83 E0 F8 4B 8D 0C 5B 4C 03 C2 48 8D 14 8D 07 00 00 00 48 83 E2 F8 4C 89 43 30 "
     "49 03 D0 48 8D 0C BD 07 00 00 00 48 83 E1 F8 48 89 53 38 48 03 CA 4C 8D 04 B6 49 C1 E0 04 48 89 4B 40 49 8D 14 0E 4C "
     "03 C2 48 89 53 48 45 85 F6 75 04 4C 89 7B 40"},
    {"navmesh: link the new tile", 0x5385D54,
     "45 8B 45 0C 45 8B F7 45 8B 4D 08 41 69 C0 BF C7 E9 27 41 69 C9 43 B3 A6 8D 44 89 BC 24 30 01 00 00 4C 89 BC 24 38 01 "
     "00 00 2B C8 48 63 85 90 00 00 00 48 63 D1 48 23 D0 48 8B 85 D8 00 00 00 48 8B 0C D0 48 85 C9"},
    {"navmesh: same place", 0x5385E60,
     "4E 8B 04 F7 4C 3B C3 74 53 41 B9 FF FF FF FF 40 88 74 24 20 48 8B D3 48 8B CD E8 ?? ?? ?? ?? 4A 8B 14 F7 41 B9 FF FF "
     "FF FF 4C 8B C3 40 88 74 24 20 48 8B CD E8 ?? ?? ?? ?? 80 BD D4 00 00 00 00 75 3D 4E 8B 04 F7 41 B9 FF FF FF FF 48 8B "
     "D3 40 88 74 24 20 48 8B CD E8 ?? ?? ?? ?? 80 BD D4 00 00 00 00 75 1A 4A 8B 14 F7 41 B9 FF FF FF FF 4C 8B C3 40 88 74 "
     "24 20 48 8B CD E8 ?? ?? ?? ??"},
    {"navmesh: sides", 0x5386012,
     "41 F6 C6 01 0F 85 81 00 00 00 45 8D 66 FC 44 8B F8 41 83 E4 07 66 0F 1F 84 00 00 00 00 00 4C 8B 07 45 8B CE 48 8B D3 "
     "40 88 74 24 20 48 8B CD E8 ?? ?? ?? ?? 48 8B 17 45 8B CC 4C 8B C3 40 88 74 24 20 48 8B CD E8 ?? ?? ?? ?? 80 BD D4 00 "
     "00 00 00 75 2C 4C 8B 07 45 8B CE 48 8B D3 40 88 74 24 20 48 8B CD E8 ?? ?? ?? ?? 48 8B 17 45 8B CC 4C 8B C3 40 88 74 "
     "24 20 48 8B CD E8 ?? ?? ?? ?? 48 83 C7 08 49 83 EF 01 75 95"},
    {"navmesh: new tile linked", 0x5386102,
     "4C 8B 94 24 A8 01 00 00 4D 85 D2 74 4C 44 8B 8D F8 00 00 00 48 8B CB 48 2B 8D E8 00 00 00 48 B8 0D C3 30 0C C3 30 0C "
     "C3 48 F7 E9 8B 03 48 03 D1 41 8B C9 48 C1 FA 07 4C 8B C2 49 C1 E8 3F 4C 03 C2 45 8B C0 49 D3 E0 8B 8D F4 00 00 00 41 "
     "03 C9 48 D3 E0 4C 0B C0 4D 89 02 48 8B BC 24 38 01 00 00 BB 00 00 00 40 E9 90 FC FF FF"},
    {"navmesh: connectExtLinks", 0x53891E0,
     "48 85 D2 0F 84 35 06 00 00 48 8B C4 44 89 48 20 48 89 48 08 57 41 56 41 57 48 81 EC 40 01 00 00 48 89 58 18 48 8B FA "
     "4C 8B F9"},
    {"navmesh: constants", 0x538927D,
     "F2 0F 10 3D ?? ?? ?? ?? 44 0F 29 84 24 F0 00 00 00 F2 44 0F 10 05 ?? ?? ?? ??"},
    {"navmesh: border edges", 0x53892D0,
     "4C 8B 67 10 45 8B E9 4D 03 E0 41 0F B6 44 24 1E 89 84 24 68 01 00 00 85 C0 0F 84 81 04 00 00 8B 8C 24 68 01 00 00 49 "
     "8D 44 24 04 48 89 44 24 68 0F B7 40 0C 66 85 C0 0F 89 3B 04 00 00"},
    {"navmesh: edge points", 0x5389324,
     "4C 8B 47 18 48 8B 44 24 68 0F B7 00 48 8D 0C 40 48 8B 47 08 F3 41 0F 10 44 88 04 F3 45 0F 10 0C 88 F3 45 0F 10 54 88 "
     "08 F2 0F 10 58 28 F2 0F 10 50 30 F2 0F 10 48 38 41 8D 45 01 99 F7 BC 24 68 01 00 00 0F 5A C0 48 63 C2"},
    {"navmesh: match call", 0x538945E,
     "8D 45 FC 44 89 4C 24 50 83 E0 07 48 8D 4C 24 48 48 89 4C 24 38 4C 8D 44 24 78 89 44 24 30 48 8D 94 24 90 00 00 00 8B "
     "44 24 40 4C 8B CF 4C 89 74 24 28 49 8B CF 89 44 24 20 E8 ?? ?? ?? ??"},
    {"navmesh: free link", 0x53894C0,
     "44 8B 47 04 48 8D 9F 90 00 00 00 41 83 F8 FF 74 13 48 8B 47 20 41 8B C8 48 03 C9 8B 4C C8 08 89 4F 04 EB 76"},
    {"navmesh: new link", 0x53894E4,
     "83 BF A0 00 00 00 FF 75 3D 8B 97 98 00 00 00 0F 57 C0 89 97 A0 00 00 00 48 8B CB 0F 11 44 24 78 FF C2 C7 84 24 80 00 "
     "00 00 FF FF FF FF E8 ?? ?? ?? ??"},
    {"navmesh: link", 0x538951A,
     "48 8B 03 48 03 C9 0F 10 44 24 78 0F 11 44 C8 F0 48 63 97 A0 00 00 00 48 8B 03 48 8B CA 48 03 C9 8B 4C C8 08 48 8B 47 "
     "08 89 8F A0 00 00 00 44 0F B7 40 10 44 03 C2 41 83 F8 FF 0F 84 08 01 00 00 48 8B 47 08 0F B7 48 10 44 3B C1 73 0D 41 "
     "8B C8 48 C1 E1 04 48 03 4F 20 EB 0F 41 8B C0 2B C1 48 63 C8 48 C1 E1 04 48 03 0B 48 8B 06 48 89 01 44 88 69 0C 40 88 "
     "69 0D 41 8B 04 24 89 41 08 45 89 04 24"},
    {"navmesh: link part", 0x53895F5,
     "F2 0F 10 56 F0 41 0F 28 C4 F2 41 0F 5C C2 0F 28 CF F2 41 0F 5C D2 F2 0F 5E C8 F2 0F 10 46 F8 F2 41 0F 5C C2 F2 0F 59 "
     "D1 F2 0F 59 C1 0F 28 D8 F2 0F 5D C2 F2 0F 5F DA 66 0F 2F C6 73 05 0F 28 C6 EB 04 F2 0F 5D C7 66 0F 2F DE F2 41 0F 59 "
     "C0 F2 0F 2C C0 88 41 0E 73 05 0F 28 DE EB 04 F2 0F 5D DF F2 41 0F 59 D8 F2 0F 2C C3 88 41 0F"},
    {"navmesh: cluster links", 0x5389662,
     "80 BC 24 80 01 00 00 00 0F 84 AF 00 00 00 4C 8B 94 24 60 01 00 00 BA 01 00 00 00 4C 8B 4F 78 41 8B 8A F8 00 00 00 48 "
     "D3 E2 FF CA 23 16 4D 85 C9 0F 84 87 00 00 00 4D 8B 46 78 4D 85 C0 74 7E 48 8B 47 08 0F B7 48 1C 39 4C 24 40 7D 70 49 "
     "8B 46 08 0F B7 48 1C 3B D1 73 64 41 0F B7 04 50 48 8B 4C 24 60 8B DA 48 8B D7 C6 44 24 30 01 C6 44 24 28 01 45 0F B7 "
     "04 09 4D 8B CE 49 8B CA 89 44 24 20 E8 ?? ?? ?? ??"},
    {"navmesh: cluster links back", 0x53896E8,
     "48 8B 47 78 4C 8B CF 48 8B 4C 24 60 49 8B D6 C6 44 24 30 01 C6 44 24 28 02 0F B7 0C 08 49 8B 46 78 89 4C 24 20 48 8B "
     "8C 24 60 01 00 00 44 0F B7 04 58 E8 ?? ?? ?? ??"},
    {"navmesh: jump links", 0x5389820,
     "48 85 D2 0F 84 66 04 00 00 44 89 4C 24 20 48 89 4C 24 08 56 41 55 41 56 48 81 EC B0 00 00 00 4D 8B F0 4C 8B EA 48 8B "
     "F1 41 83 F9 FF 75 04 B0 80 EB 06 41 8D 41 FC 24 07 49 8B 50 08 33 C9 88 84 24 D8 00 00 00 89 4C 24 44 66 3B 4A 1A 0F "
     "83 10 04 00 00"},
    {"navmesh: findConnectingPolys", 0x538E606,
     "F2 0F 10 42 10 F2 41 0F 10 48 10 66 0F 2F C1 73 19 F2 0F 10 5A 08 44 0F 28 D8 0F 28 C1 0F 11 44 24 58 F2 41 0F 10 40 "
     "08 EB 14 F2 41 0F 10 58 08 44 0F 28 D9 0F 11 44 24 58 F2 0F 10 42 08"},
    {"navmesh: tile reference", 0x538E68C,
     "44 8B 81 F8 00 00 00 33 F6 49 8B CE 89 74 24 24 49 2B 8F E8 00 00 00 48 B8 0D C3 30 0C C3 30 0C C3 0F 11 84 24 B0 00 "
     "00 00 44 0F B7 DB 8B FE F2 0F 10 42 10 66 41 81 CB 00 80 48 F7 E9 F2 0F 11 84 24 C0 00 00 00 45 0F 57 F6 0F 57 FF 45 "
     "0F 57 E4 45 0F 57 ED 66 44 89 5C 24 20 44 8B E6 48 03 D1 41 8B C8 48 C1 FA 07 48 8B C2 48 C1 E8 3F 48 03 D0 41 8B 06 "
     "8B D2 48 D3 E2 41 8B 8F F4 00 00 00 41 03 C8 48 D3 E0 48 0B D0 49 8B 46 08 48 89 94 24 A8 00 00 00"},
    {"navmesh: edge test", 0x538E780,
     "4D 03 4E 10 4C 89 8C 24 98 00 00 00 45 0F B6 51 1E 45 85 D2 0F 84 D2 03 00 00 45 8B EA 49 8D 79 04 BD 01 00 00 00 66 "
     "66 0F 1F 84 00 00 00 00 00 66 44 39 5F 0C 0F 85 48 03 00 00 4D 8B 46 18 0F B7 07 48 8D 0C 40 49 8B 46 08 F3 41 0F 10 "
     "24 88 F3 41 0F 10 6C 88 04 F3 41 0F 10 4C 88 08 F2 0F 10 70 28 F2 44 0F 10 40 30 F2 44 0F 10 48 38 0F 5A E4 0F 5A ED "
     "F2 0F 58 E6 F2 41 0F 58 E8 0F 5A C9 F2 0F 11 A4 24 C8 00 00 00 F2 0F 11 AC 24 D0 00 00 00 F2 41 0F 58 C9 F2 0F 11 8C "
     "24 D8 00 00 00 F7 C3 FB FF FF FF 74 15 8D 43 FE A9 FB FF FF FF 74 06 41 0F 28 D7 EB 08 0F 28 D1 EB 03 0F 28 D4 F2 0F "
     "10 44 24 30 F2 0F 5C C2 41 0F 54 C2 66 0F 2F C3"},
    {"navmesh: overlap", 0x538E91E,
     "0F 10 54 24 58 32 C0 F2 0F 10 1D ?? ?? ?? ?? 44 0F 28 D7 F2 45 0F 10 47 10 F2 44 0F 5D D2 45 0F 28 CE F2 45 0F 5F CB "
     "41 0F 28 C2 F2 41 0F 5C C1 66 0F 2F C3 0F 82 A2 01 00 00 0F 28 9C 24 80 00 00 00 0F 28 C2 F2 0F 10 6C 24 70 F2 41 0F "
     "5C C3 F2 0F 5C EB 41 0F 28 CB 0F 28 E3 45 0F 28 DA 41 0F 28 DD 41 0F 28 D4 F2 41 0F 5C DC F2 0F 5E E8 0F 28 C7 F2 41 "
     "0F 5C C6 F2 0F 59 CD F2 0F 5E D8 F2 0F 5C E1 41 0F 28 C1 F2 0F 59 C5 41 0F 28 CE F2 0F 59 CB F2 44 0F 59 DB F2 0F 58 "
     "C4 F2 0F 5C D1 41 0F 28 C9 F2 0F 59 CB F2 44 0F 58 DA"},
    {"navmesh: height test", 0x538E9CC,
     "F2 0F 58 CA F2 0F 5C C8 41 0F 28 C2 F2 0F 59 C5 F2 0F 58 C4 F2 44 0F 5C D8 41 0F 28 C3 F2 0F 59 C1 66 41 0F 2F C7 0F "
     "82 24 01 00 00 0F B6 C8 F2 45 0F 58 C0 B8 02 00 00 00 F2 0F 59 C9 F2 45 0F 59 DB F2 45 0F 59 C0 66 44 0F 2F C1 0F 43 "
     "C8 0F B6 C1 0C 04 66 45 0F 2F C3 0F B6 D0 0F B6 C1 0F 42 D0 84 D2 0F 84 BC 00 00 00 8D 42 FE A8 FD 0F 85 DB 00 00 00"},
    {"navmesh: detailed height", 0x538EA41,
     "F2 0F 10 84 24 D8 00 00 00 F2 0F 11 84 24 F0 00 00 00 0F 11 B4 24 E0 00 00 00 F7 C3 FB FF FF FF 74 12 48 8D 84 24 B0 "
     "00 00 00 48 8D 8C 24 E0 00 00 00 EB 10 48 8D 84 24 C0 00 00 00 48 8D 8C 24 F0 00 00 00 80 FA 02 75 06 41 0F 28 C1 EB "
     "04 41 0F 28 C2 8B 94 24 F0 01 00 00 4C 8D 84 24 B0 00 00 00 F2 0F 11 01 48 8B 8C 24 90 00 00 00 F2 0F 11 00 E8 ?? ?? "
     "?? ?? 4C 8D 84 24 E0 00 00 00 41 8B D4 49 8B CE 0F 28 F0 E8 ?? ?? ?? ?? F2 0F 5C F0 0F 54 35 ?? ?? ?? ?? 66 41 0F 2F "
     "77 10 76 3B 4C 8B 8C 24 98 00 00 00 45 8B D5"},
    {"navmesh: result", 0x538EB1C,
     "48 8B BC 24 A0 00 00 00 48 8B CF 8B 57 08 FF C2 E8 ?? ?? ?? ?? 48 63 47 08 48 8B 17 8B 7C 24 24 48 8B 8C 24 A8 00 00 "
     "00 48 0B 4C 24 38 4C 8D 04 40 F2 46 0F 11 4C C2 E8 FF C7 F2 46 0F 11 54 C2 F0 4A 89 4C C2 F8 89 7C 24 24"},
    {"navmesh: tiles of a place", 0x53986BF,
     "41 69 C0 BF C7 E9 27 33 DB 44 69 D2 43 B3 A6 8D 41 8B F8 8B F2 44 2B D0 48 63 81 90 00 00 00 48 8B 89 D8 00 00 00 4D "
     "63 DA 4C 23 D8 4A 8B 0C D9 48 85 C9 74 36 4C 63 44 24 28 8B D3 0F 1F 44 00 00 48 8B 41 08 48 85 C0 74 18 39 70 08 75 "
     "13 39 78 0C 75 0E 49 3B D0 7D 09 FF C3 49 89 0C D1 48 FF C2 48 8B 49 60 48 85 C9 75 D6"},
    {"navmesh: removeTile", 0x53A0680,
     "40 53 56 57 41 54 41 55 48 81 EC 40 01 00 00"},
    {"navmesh: unlink the tile", 0x53A0774,
     "44 89 BC 24 30 01 00 00 48 8B CE 4C 89 BC 24 38 01 00 00 48 8B 57 08 48 89 AC 24 70 01 00 00 44 8B 42 0C 8B 52 08 E8 "
     "?? ?? ?? ??"},
    {"navmesh: unlink, same place", 0x53A07E0,
     "49 8B 14 DE 48 3B D7 74 0B 4C 8B C7 48 8B CE E8 ?? ?? ?? ??"},
    {"navmesh: unlink, sides", 0x53A08B0,
     "49 8B 14 DE 4C 8B C7 48 8B CE E8 ?? ?? ?? ??"},
    {"navmesh: tile unlinked", 0x53A08D6,
     "4D 85 E4 74 09 4D 85 ED 74 04 B0 01 EB 02 32 C0 F6 47 5C 01 74 35 84 C0 75 31 48 8B 4F 50 48 85 C9 74 0B BA 0B 00 00 "
     "00 FF 15 ?? ?? ?? ?? 33 C9 48 89 4F 50 89 4F 58 4D 85 E4 74 04 49 89 0C 24 4D 85 ED 74 1F 41 89 4D 00 EB 19"},
    {"navmesh: removeTile, end", 0x53A0993,
     "48 8B 8C 24 38 01 00 00 48 89 BE E0 00 00 00 EB 0D 48 8B 8C 24 38 01 00 00 BB 04 00 00 80 4C 8B BC 24 80 01 00 00 4C "
     "8B B4 24 78 01 00 00 48 8B AC 24 70 01 00 00 48 85 C9 74 08 33 D2 FF 15 ?? ?? ?? ??"},
    {"navmesh: unconnectLinks", 0x53A22B0,
     "48 85 D2 0F 84 59 02 00 00 55 41 55 48 83 EC 38 4D 8B E8 4C 8B D2 48 8B E9 4D 85 C0 0F 84 39 02 00 00 44 8B 89 F8 00 "
     "00 00"},
    {"navmesh: attach a piece", 0x53E1CF0,
     "40 53 48 83 EC 30 48 8B C2 48 8B D9 4C 8B C1 48 8D 54 24 20 48 8B C8 E8 ?? ?? ?? ?? 83 7C 24 28 00 7E 0D 48 8D 54 24 "
     "20 48 8B CB E8 ?? ?? ?? ??"},
    {"navmesh: detach a piece", 0x53E8160,
     "40 53 48 83 EC 30 48 8B C2 48 8B D9 4C 8B C1 48 8D 54 24 20 48 8B C8 E8 ?? ?? ?? ?? 83 7C 24 28 00"},
    {"navmesh: tiles of a piece", 0x540DC94,
     "48 63 46 38 48 8B 5E 30 48 8D 0C C0 48 8D 34 CB 48 89 75 90 48 3B DE 0F 84 54 04 00 00 80 7B 40 00 0F 85 3D 04 00 00"},
    {"navmesh: weak reference: get", 0x1660FA0,
     "44 8B 49 04 45 85 C9 74 48 8B 01 85 C0 78 42 3B 05 ?? ?? ?? ?? 7D 3A 8B C8 0F B7 C0 48 C1 E9 10 48 8D 14 40 48 8B 05 "
     "?? ?? ?? ?? 48 8B 0C C8 4C 8D 04 D1 4D 85 C0 74 19 45 39 48 10 75 13 49 8B 00 48 C1 F8 20 A9 00 00 20 10 75 05 49 8B "
     "40 08"},
    {"navmesh: weak reference: make", 0x165F2F0,
     "40 53 48 83 EC 20 48 8B 12 48 8B D9 48 85 D2 74 1A 8B 52 0C 89 11 48 8D 0D ?? ?? ?? ?? E8 ?? ?? ?? ??"}};
enum Site { kAdd, kLayout, kAddLoops, kSame, kSides, kAddDone, kConnect, kConst, kEdges, kPoints, kMatch, kFree, kNew, 
            kLink, kPart, kCluster, kClusterBack, kJump, kFind, kRef, kTest, kOverlap, kHeight, kDetail, kResult, kList, 
            kRemove, kRemoveLoops, kRemoveSame, kRemoveSides, kRemoveDone, kRemoveEnd, kUnlink, kAttachChunk, kDetachChunk, 
            kTiles, kWeakGet, kWeakMake, kCount };
}  // namespace

bool DetachNavmeshPart(void* actor)
{
    if (!g_actorEnd || !g_cfg.navmeshSpread || Virtual<uint8_t*>(actor, 0x380) != g_actorEnd) return false;
    uint8_t* world = g_worldOf(actor);
    void* system = world ? At<void*>(world, 0x1A0) : nullptr;
    if (!system || Virtual<uint8_t*>(system, 0x310) != g_systemRemove) return false;
    void** navs = At<void**>(system, 0xE0);
    for (int i = 0, all = At<int>(system, 0xE8); i < all; ++i) {
        void* nav = navs[i];
        if (!nav || Virtual<uint8_t*>(nav, 0x788) != g_meshRemove || Virtual<uint8_t*>(nav, 0x8E0) != g_detachCode
            || !Virtual<bool (*)(void*)>(nav, 0x768)(nav) || !At<void*>(nav, 0x750)) continue;
        uint8_t* chunk = g_chunkOf(nav, static_cast<uint8_t*>(actor) + 0x2A8);
        if (!chunk) continue;
        uint8_t* const tiles = At<uint8_t*>(chunk, 0x30); const int num = At<int>(chunk, 0x38);
        auto attached = [&](int from) { while (from < num && !tiles[from * 0x48 + 0x40]) ++from; return from; };
        const int first = attached(0);
        if (first == num) continue;
        const int n = num - first < 64 ? num - first : 64;
        At<uint8_t*>(chunk, 0x30) = tiles + first * 0x48; At<int>(chunk, 0x38) = n;
        DetachChunkHook(nav, chunk);
        At<uint8_t*>(chunk, 0x30) = tiles; At<int>(chunk, 0x38) = num;
        // More to do only if this call has done something: without a Detour mesh the game's code leaves every tile as it is.
        const int next = attached(0);
        if (next > first && next < num) return true;
    }
    return false;
}

bool InstallNavmeshFix()
{
    uint8_t* at[kCount];
    for (int i = 0; i < kCount; ++i)
        if (!(at[i] = FindCode(kCode[i].name, kCode[i].rva, kCode[i].bytes))) return false;
    auto call = [&](Site s, int offset) { return Rip(at[s] + offset, 1, 5); };
    auto number = [](uint8_t* p) { double d; memcpy(&d, p, 8); return d; };
    uint8_t *connect = at[kConnect], *jump = at[kJump], *unlink = at[kUnlink];
    if (call(kSame, 26) != connect || call(kSame, 52) != connect || call(kSame, 87) != jump || call(kSame, 122) != jump
        || call(kSides, 47) != connect || call(kSides, 69) != connect || call(kSides, 100) != jump || call(kSides, 122) != jump
        || call(kRemoveSame, 15) != unlink || call(kRemoveSides, 10) != unlink || number(Rip(at[kOverlap] + 7, 4, 8)) != 0.01f
        || number(Rip(at[kConst], 4, 8)) != 1.0 || number(Rip(at[kConst] + 17, 5, 9)) != 255.0) {
        Log("[navmesh] the code is not connected as expected");
        return false;
    }
    g_connect = reinterpret_cast<ConnectFn>(connect);
    g_jumpLinks = reinterpret_cast<ConnectFn>(jump);
    g_unlink = reinterpret_cast<UnlinkFn>(unlink);
    g_height = reinterpret_cast<HeightFn>(call(kDetail, 114));
    g_resizeLinks = reinterpret_cast<ResizeFn>(call(kNew, 45));
    g_clusterLink = reinterpret_cast<ClusterFn>(call(kCluster, 129));
    g_get = reinterpret_cast<void* (*)(const void*)>(at[kWeakGet]);
    g_make = reinterpret_cast<void (*)(void*, void* const*)>(at[kWeakMake]);
    LpfNavAddDone = at[kAddDone];
    LpfNavRemoveDone = at[kRemoveDone];
    if (!AddFrameCallback(EachFrame)) return false;
    g_attachChunk = reinterpret_cast<ChunkFn>(Detour(at[kAttachChunk], 6, reinterpret_cast<void*>(AttachChunkHook)));
    g_detachChunk = reinterpret_cast<ChunkFn>(Detour(at[kDetachChunk], 6, reinterpret_cast<void*>(DetachChunkHook)));
    LpfNavAddOn = Detour(at[kAddLoops], 7, reinterpret_cast<void*>(LpfNavAdd));
    LpfNavRemoveOn = Detour(at[kRemoveLoops], 8, reinterpret_cast<void*>(LpfNavRemove));
    // The way from an actor that leaves to its piece; without it a piece leaves in one frame, as in the game.
    uint8_t* actorEnd = FindCode("navmesh: piece leaves, actor", 0x321B11F, "48 8B CB E8 ?? ?? ?? ?? 48 85 C0 74 18 48 8B 88 A0 01 00 00 48 85 C9 74 0C 48 8B 01 48 8B D3 FF 90 10 03 00 00 8B D7");
    uint8_t* system = FindCode("navmesh: piece leaves, system", 0x53D05B0, "48 89 5C 24 08 48 89 74 24 10 57 48 83 EC 20 48 8B 99 E0 00 00 00 48 8B F2 48 63 81 E8 00 00 00 48 8D 3C C3 48 3B DF 74 24 "
        "0F 1F 80 00 00 00 00 48 8B 0B 48 85 C9 74 0C 48 8B 01 48 8B D6 FF 90 88 07 00 00");
    uint8_t* mesh = FindCode("navmesh: piece leaves, navmesh", 0x53FB490, "48 89 5C 24 08 57 48 83 EC 20 48 8B 01 48 8B FA 48 8B D9 FF 90 68 07 00 00 84 C0 74 31 48 83 BB 50 07 00 00 00 74 27 48 8D 97 A8 02 00 00 "
        "48 8B CB E8 ?? ?? ?? ?? 48 85 C0 74 13 48 8B 0B 48 8B D0 4C 8B 81 E0 08 00 00 48 8B CB 41 FF D0");
    uint8_t* loop = FindCode("navmesh: piece leaves, tiles", 0x54109B2, "48 63 47 38 48 8B 5F 30 48 8D 0C C0 48 8D 3C CB 48 89 7C 24 68 48 3B DF 0F 84 ?? ?? ?? ?? 80 7B 40 00 0F 84");
    uint8_t* done = FindCode("navmesh: piece leaves, tile done", 0x5410CAB, "C6 43 40 00 48 C7 43 08 00 00 00 00 44 89 63 10 48 83 C3 48 48 3B DF");
    if (g_detachChunk && actorEnd && system && mesh && loop && done) {
        g_worldOf = reinterpret_cast<uint8_t* (*)(void*)>(Rip(actorEnd + 3, 1, 5));
        g_chunkOf = reinterpret_cast<uint8_t* (*)(void*, void*)>(Rip(mesh + 49, 1, 5));
        g_systemRemove = system; g_meshRemove = mesh; g_detachCode = at[kDetachChunk];
        g_actorEnd = actorEnd - 0x5F;
    } else Log("[navmesh] a piece that leaves is not spread");
    Log("[navmesh] installed: NavmeshLinks %ld, NavmeshSpread %ld", g_cfg.navmeshLinks, g_cfg.navmeshSpread);
    return g_attachChunk && g_detachChunk && LpfNavAddOn && LpfNavRemoveOn;
}
}  // namespace lpf
