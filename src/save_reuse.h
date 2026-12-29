// SaveReuse: what is kept of a record between two saves, and the comparison that decides whether its bytes may be used again.
// No engine code in here: tests/reuse_test.cpp runs all of it without the game.
//
// The rule: the bytes the game's code makes of a record depend on the record's content and on nothing else that changes while the
// game runs (the text of an engine name never changes; the state of the archives is compared separately, see save_parallel.cpp).
// So a record whose content is the same as when its bytes were made gets those bytes again. "The same" is decided byte by byte
// over everything the game's code reads from a record, and over a little more (the cached object of the class reference, bytes
// between the numbers of the transform). What it does not read (the room of an array, its address, gaps between fields) is left
// out. Whatever this code is not sure about makes a record "not kept": the game's code writes it at every save, as before.
#pragma once
#include <emmintrin.h>
#include <stdint.h>
#include <string.h>
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

namespace lpf::reuse {
// FNarrativeActorRecord, the value of a pair of the records map, in this game version. CheckLayout (save_parallel.cpp) compares
// this with the game's own description of the struct before anything is reused.
constexpr int kValueSize = 0xE0;
constexpr int kHead = 0x18;                     // +00 ActorGuid, +10 ActorName
constexpr int kMidAt = 0x20, kMid = 0x63;       // +20 Transform, +80 bDestroyed, +81 bNetStartup, +82 bNeedsDynamicSpawn
constexpr int kMapName = 0x88;                  // SavedMapName, a string of 16-bit characters
constexpr int kClassAt = 0x98, kClass = 0x18;   // ActorSoftClass: the object it found last, the package's name, the asset's name ...
constexpr int kSubPath = 0xB0;                  // ... and a sub path (a string): only records with an empty one are kept
constexpr int kComps = 0xC0, kCompSize = 0x18;  // SavedComponents: TArray<{+0 ComponentName, +8 ByteData}>
constexpr int kData = 0xD0;                     // ByteData: TArray<uint8>
constexpr int kKeySize = 16;                    // the key of the pair: a GUID
constexpr int32_t kMaxBytes = 1 << 26, kMaxComps = 1 << 16, kMaxName = 1 << 12;

struct Arr { const uint8_t* data; int32_t num, max; };  // TArray, FString
inline const Arr& ArrAt(const uint8_t* p, int off) { return *reinterpret_cast<const Arr*>(p + off); }

struct Comp { uint64_t name; int32_t num; uint32_t at; };  // a component: its name, the number of its bytes, where they are in `Bytes()`

// One record: what its bytes were made from, then the side part (the map name's characters, then a Comp per component), then the bytes.
struct Kept {
    uint32_t len;                  // of the bytes
    uint32_t room;                 // of the block behind this header
    uint32_t side;                 // length of the side part
    uint32_t dataAt;               // where ByteData's bytes are in `Bytes()`
    int32_t mapName, comps, data;  // numbers of elements
    uint32_t nameBytes;            // the map name's part of the side part
    uint8_t key[kKeySize], head[kHead], mid[kMid + 5], cls[kClass];
    uint8_t* Side() { return reinterpret_cast<uint8_t*>(this + 1); }
    const uint8_t* Side() const { return reinterpret_cast<const uint8_t*>(this + 1); }
    uint8_t* Bytes() { return Side() + side; }
    const uint8_t* Bytes() const { return Side() + side; }
};
static_assert(sizeof(Kept) % 8 == 0 && sizeof(Comp) == 16, "layout");

inline bool Same(const uint8_t* a, const uint8_t* b, size_t n)
{
    size_t i = 0;
    for (; i + 64 <= n; i += 64) {
        const __m128i x0 = _mm_cmpeq_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(a + i)), _mm_loadu_si128(reinterpret_cast<const __m128i*>(b + i)));
        const __m128i x1 = _mm_cmpeq_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(a + i + 16)), _mm_loadu_si128(reinterpret_cast<const __m128i*>(b + i + 16)));
        const __m128i x2 = _mm_cmpeq_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(a + i + 32)), _mm_loadu_si128(reinterpret_cast<const __m128i*>(b + i + 32)));
        const __m128i x3 = _mm_cmpeq_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(a + i + 48)), _mm_loadu_si128(reinterpret_cast<const __m128i*>(b + i + 48)));
        if (_mm_movemask_epi8(_mm_and_si128(_mm_and_si128(x0, x1), _mm_and_si128(x2, x3))) != 0xFFFF) return false;
    }
    return !memcmp(a + i, b + i, n - i);
}

// Where in the `len` bytes at `hay` the `n` bytes at `p` are: looked for from `from` on, then before it. -1 = nowhere, or the
// search would take too long. Any place with these bytes will do: all that is used later is that the bytes there are these bytes.
inline int64_t Locate(const uint8_t* hay, uint32_t len, const uint8_t* p, uint32_t n, uint32_t from)
{
    if (!n || n > len) return -1;
    const uint32_t places = len - n + 1, lead = n < 16 ? n : 16;
    if (from > places) from = places;
    int64_t budget = 16 * (static_cast<int64_t>(len) + 4096);
    for (int round = 0; round < 2; ++round) {
        uint32_t i = round ? 0 : from;
        const uint32_t stop = round ? from : places;
        while (i < stop) {
            const void* q = memchr(hay + i, p[0], stop - i);
            if (!q) break;
            i = static_cast<uint32_t>(static_cast<const uint8_t*>(q) - hay);
            if (hay[i + n - 1] == p[n - 1] && !memcmp(hay + i, p, lead)) {
                if (Same(hay + i, p, n)) return i;
                budget -= n;
            }
            budget -= 16;
            if (budget < 0) return -1;
            ++i;
        }
    }
    return -1;
}

inline bool Sane(const Arr& a, int32_t most) { return a.num >= 0 && a.num <= most && a.max >= a.num && (a.data || !a.num); }

// Is the pair (`key`: its GUID, `v`: its record) what `k`'s bytes were made from?
inline bool Unchanged(const Kept* k, const uint8_t* key, const uint8_t* v)
{
    if (memcmp(k->key, key, kKeySize) || memcmp(k->head, v, kHead) || memcmp(k->mid, v + kMidAt, kMid) || memcmp(k->cls, v + kClassAt, kClass)) return false;
    const Arr &name = ArrAt(v, kMapName), &sub = ArrAt(v, kSubPath), &comps = ArrAt(v, kComps), &data = ArrAt(v, kData);
    if (name.num != k->mapName || sub.num != 0 || comps.num != k->comps || data.num != k->data) return false;
    if ((name.num && !name.data) || (comps.num && !comps.data) || (data.num && !data.data)) return false;
    const uint8_t *side = k->Side(), *bytes = k->Bytes();
    if (name.num && memcmp(side, name.data, static_cast<size_t>(name.num) * 2)) return false;
    const Comp* c = reinterpret_cast<const Comp*>(side + k->nameBytes);
    for (int32_t i = 0; i < comps.num; ++i, ++c) {
        const uint8_t* e = comps.data + static_cast<size_t>(i) * kCompSize;
        const Arr& b = ArrAt(e, 8);
        if (*reinterpret_cast<const uint64_t*>(e) != c->name || b.num != c->num || (b.num && !b.data)) return false;
        if (b.num && !Same(b.data, bytes + c->at, static_cast<size_t>(b.num))) return false;
    }
    return !data.num || Same(data.data, bytes + k->dataAt, static_cast<size_t>(data.num));
}

inline void Drop(HANDLE heap, Kept* k) { if (k) HeapFree(heap, 0, k); }

// Keeps the `len` bytes the game's code has just made of the pair, and what they were made from. `old`: the pair's block so far.
// Returns the block to keep from now on, or nullptr: this record is not kept (then `old` is gone too).
inline Kept* Keep(HANDLE heap, Kept* old, const uint8_t* key, const uint8_t* v, const uint8_t* made, uint32_t len)
{
    const Arr &name = ArrAt(v, kMapName), &sub = ArrAt(v, kSubPath), &comps = ArrAt(v, kComps), &data = ArrAt(v, kData);
    if (len > static_cast<uint32_t>(kMaxBytes) || !Sane(name, kMaxName) || sub.num != 0 || !Sane(comps, kMaxComps) || !Sane(data, kMaxBytes)) { Drop(heap, old); return nullptr; }
    const uint32_t nameBytes = (static_cast<uint32_t>(name.num) * 2 + 7) & ~7u;
    const uint32_t side = nameBytes + static_cast<uint32_t>(comps.num) * sizeof(Comp), need = side + len;
    Kept* k = old;
    if (!k || k->room < need) {
        Drop(heap, old);
        const uint32_t room = (need + need / 8 + 63) & ~63u;  // some room: most records that change keep their size or grow a little
        k = static_cast<Kept*>(HeapAlloc(heap, 0, sizeof(Kept) + room));
        if (!k) return nullptr;
        k->room = room;
    }
    k->len = len; k->side = side; k->nameBytes = nameBytes;
    k->mapName = name.num; k->comps = comps.num; k->data = data.num; k->dataAt = 0;
    memcpy(k->key, key, kKeySize); memcpy(k->head, v, kHead); memcpy(k->mid, v + kMidAt, kMid); memset(k->mid + kMid, 0, sizeof k->mid - kMid); memcpy(k->cls, v + kClassAt, kClass);
    uint8_t* bytes = k->Bytes();
    memcpy(bytes, made, len);
    memset(k->Side(), 0, nameBytes);
    if (name.num) memcpy(k->Side(), name.data, static_cast<size_t>(name.num) * 2);
    // Every block of bytes in the record must be somewhere in what was made of it, as it is. (The game's code writes them so.)
    Comp* c = reinterpret_cast<Comp*>(k->Side() + nameBytes);
    uint32_t from = 0;
    for (int32_t i = 0; i < comps.num; ++i, ++c) {
        const uint8_t* e = comps.data + static_cast<size_t>(i) * kCompSize;
        const Arr& b = ArrAt(e, 8);
        if (!Sane(b, kMaxBytes)) { Drop(heap, k); return nullptr; }
        c->name = *reinterpret_cast<const uint64_t*>(e); c->num = b.num; c->at = 0;
        if (!b.num) continue;
        const int64_t at = Locate(bytes, len, b.data, static_cast<uint32_t>(b.num), from);
        if (at < 0) { Drop(heap, k); return nullptr; }
        c->at = static_cast<uint32_t>(at); from = c->at + static_cast<uint32_t>(b.num);
    }
    if (data.num) {
        const int64_t at = Locate(bytes, len, data.data, static_cast<uint32_t>(data.num), from);
        if (at < 0) { Drop(heap, k); return nullptr; }
        k->dataAt = static_cast<uint32_t>(at);
    }
    return k;
}
}  // namespace lpf::reuse
