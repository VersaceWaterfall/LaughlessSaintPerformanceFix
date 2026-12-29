// SaveReuse without the game: records made up here, and a stand-in for the game's code that turns one into bytes.
// The rule under test: whenever Unchanged() says yes, the stand-in must give exactly the kept bytes. And it must say yes when
// only things changed that the bytes do not depend on (where an array is, how much room it has, the gaps between fields).
#include "../src/save_reuse.h"
#include <stdio.h>
#include <stdlib.h>
#include <vector>

using namespace lpf::reuse;
namespace {
uint64_t g_seed = 0x243F6A8885A308D3ull;
uint32_t Rnd() { g_seed ^= g_seed << 13; g_seed ^= g_seed >> 7; g_seed ^= g_seed << 17; return static_cast<uint32_t>(g_seed >> 16); }
uint32_t Rnd(uint32_t n) { return n ? Rnd() % n : 0; }
int g_failed = 0;
#define CHECK(x) do { if (!(x)) { if (g_failed++ < 20) printf("FAILED line %d: %s\n", __LINE__, #x); } } while (0)

struct MArr { uint8_t* data; int32_t num, max; };
MArr& M(uint8_t* p, int off) { return *reinterpret_cast<MArr*>(p + off); }
// kind 0: anything, 1: mostly zero, 2: a short pattern over and over (hard cases for finding the bytes again)
void Fill(uint8_t* p, size_t n, int kind) { for (size_t i = 0; i < n; ++i) p[i] = kind == 0 ? static_cast<uint8_t>(Rnd()) : kind == 1 ? static_cast<uint8_t>(Rnd(40) ? 0 : Rnd()) : static_cast<uint8_t>("abcab"[i % 5]); }
void NewArr(MArr& a, int32_t num, size_t elem, int kind)
{
    a.num = num; a.max = num + static_cast<int32_t>(Rnd(4));
    a.data = a.max ? static_cast<uint8_t*>(malloc(static_cast<size_t>(a.max) * elem + 1)) : nullptr;
    if (a.data) Fill(a.data, static_cast<size_t>(a.max) * elem, kind);
}

struct Rec { uint8_t key[16]; alignas(16) uint8_t v[kValueSize]; };
void Make(Rec& r, int kind)
{
    Fill(r.key, 16, 0); Fill(r.v, kValueSize, 0);
    NewArr(M(r.v, kMapName), static_cast<int32_t>(Rnd(4) ? 1 + Rnd(30) : 0), 2, 0);
    M(r.v, kSubPath) = {nullptr, 0, 0};
    MArr& comps = M(r.v, kComps);
    NewArr(comps, static_cast<int32_t>(Rnd(6)), kCompSize, 0);
    for (int i = 0; i < comps.num; ++i) NewArr(M(comps.data + i * kCompSize, 8), static_cast<int32_t>(Rnd(5) ? Rnd(300) : 0), 1, Rnd(3) ? kind : static_cast<int>(Rnd(3)));
    NewArr(M(r.v, kData), static_cast<int32_t>(Rnd(8) ? Rnd(3000) : 0), 1, kind);
}
void Free(Rec& r)
{
    MArr& comps = M(r.v, kComps);
    for (int i = 0; i < comps.num; ++i) free(M(comps.data + i * kCompSize, 8).data);
    free(comps.data); free(M(r.v, kMapName).data); free(M(r.v, kData).data); free(M(r.v, kSubPath).data);
}
// The same content somewhere else: other addresses, other room, other bytes in the gaps.
void Copy(const Rec& a, Rec& b)
{
    b = a;
    Fill(b.v + kHead, kMidAt - kHead, 0); Fill(b.v + kMidAt + kMid, kMapName - kMidAt - kMid, 0);
    auto again = [](MArr& d, const MArr& s, size_t elem) { d.num = s.num; d.max = s.num + static_cast<int32_t>(Rnd(5)); d.data = d.max ? static_cast<uint8_t*>(malloc(static_cast<size_t>(d.max) * elem + 1)) : nullptr;
                                                         if (d.data) { Fill(d.data, static_cast<size_t>(d.max) * elem, 0); memcpy(d.data, s.data, static_cast<size_t>(s.num) * elem); } };
    const uint8_t* av = a.v;
    again(M(b.v, kMapName), M(const_cast<uint8_t*>(av), kMapName), 2);
    again(M(b.v, kSubPath), M(const_cast<uint8_t*>(av), kSubPath), 2);
    again(M(b.v, kData), M(const_cast<uint8_t*>(av), kData), 1);
    const MArr& ac = M(const_cast<uint8_t*>(av), kComps);
    MArr& bc = M(b.v, kComps);
    again(bc, ac, kCompSize);
    for (int i = 0; i < ac.num; ++i) {
        Fill(bc.data + i * kCompSize + 8, 16, 0);
        again(M(bc.data + i * kCompSize, 8), M(ac.data + i * kCompSize, 8), 1);
    }
}

// The stand-in for the game's code. It reads what the game's code reads; `twist` = it does not write byte blocks as they are.
void Put(std::vector<uint8_t>& o, const void* p, size_t n) { const auto* b = static_cast<const uint8_t*>(p); o.insert(o.end(), b, b + n); }
void PutBytes(std::vector<uint8_t>& o, const MArr& a, bool twist)
{
    Put(o, &a.num, 4);
    for (int i = 0; i < a.num; ++i) o.push_back(static_cast<uint8_t>(a.data[i] ^ (twist ? 0x5A : 0)));
}
std::vector<uint8_t> Bytes(const Rec& r, bool twist = false)
{
    std::vector<uint8_t> o;
    uint8_t* v = const_cast<uint8_t*>(r.v);
    Put(o, r.key, 16); Put(o, "ActorGuid", 10); Put(o, v, 16); Put(o, "ActorName", 10); Put(o, v + 16, 8);
    Put(o, "Transform", 10); Put(o, v + kMidAt, 0x60); Put(o, v + 0x80, 3);
    const MArr& name = M(v, kMapName);
    Put(o, &name.num, 4); Put(o, name.data, static_cast<size_t>(name.num) * 2);
    Put(o, v + kClassAt + 8, 16);  // the two names; not the object found last
    const MArr& sub = M(v, kSubPath);
    Put(o, &sub.num, 4); Put(o, sub.data, static_cast<size_t>(sub.num) * 2);
    const MArr& comps = M(v, kComps);
    Put(o, &comps.num, 4);
    for (int i = 0; i < comps.num; ++i) { Put(o, comps.data + i * kCompSize, 8); PutBytes(o, M(comps.data + i * kCompSize, 8), twist); Put(o, "None", 5); }
    PutBytes(o, M(v, kData), twist);
    Put(o, "None", 5);
    return o;
}

HANDLE g_heap;
bool Holds(const Kept* k, const Rec& r)  // the rule
{
    if (!Unchanged(k, r.key, r.v)) return true;
    const std::vector<uint8_t> b = Bytes(r);
    return b.size() == k->len && !memcmp(b.data(), k->Bytes(), k->len);
}

// One change of the kind the game makes; returns what to call to take it back.
int g_said[16];
void Mutate(Rec& r, int how, bool* matters)
{
    uint8_t* v = r.v;
    MArr& comps = M(v, kComps);
    MArr* cb = comps.num ? &M(comps.data + Rnd(static_cast<uint32_t>(comps.num)) * kCompSize, 8) : nullptr;
    *matters = true;
    ++g_said[how];
    switch (how) {
    case 0: r.key[Rnd(16)] ^= static_cast<uint8_t>(1 << Rnd(8)); break;
    case 1: v[Rnd(kHead)] ^= static_cast<uint8_t>(1 << Rnd(8)); break;
    case 2: v[kMidAt + Rnd(kMid)] ^= static_cast<uint8_t>(1 << Rnd(8)); break;
    case 3: v[kClassAt + 8 + Rnd(16)] ^= static_cast<uint8_t>(1 << Rnd(8)); break;
    case 4: { MArr& n = M(v, kMapName); if (n.num) n.data[Rnd(static_cast<uint32_t>(n.num) * 2)] ^= static_cast<uint8_t>(1 << Rnd(8)); else *matters = false; } break;
    case 5: { MArr& d = M(v, kData); if (d.num) d.data[Rnd(3) == 0 ? 0 : Rnd(3) == 0 ? static_cast<uint32_t>(d.num) - 1 : Rnd(static_cast<uint32_t>(d.num))] ^= static_cast<uint8_t>(1 << Rnd(8)); else *matters = false; } break;
    case 6: if (cb && cb->num) cb->data[Rnd(static_cast<uint32_t>(cb->num))] ^= static_cast<uint8_t>(1 << Rnd(8)); else *matters = false; break;
    case 7: if (comps.num) comps.data[Rnd(static_cast<uint32_t>(comps.num)) * kCompSize + Rnd(8)] ^= static_cast<uint8_t>(1 << Rnd(8)); else *matters = false; break;
    case 8: { MArr& d = M(v, kData); if (d.num) --d.num; else *matters = false; } break;                       // shorter
    case 9: { MArr& d = M(v, kData); if (d.num < d.max) ++d.num; else *matters = false; } break;               // longer, within its room
    case 10: if (cb && cb->num) --cb->num; else *matters = false; break;
    case 11: if (comps.num) --comps.num; else *matters = false; break;
    case 12: { MArr& n = M(v, kMapName); if (n.num) --n.num; else *matters = false; } break;
    case 13: { MArr& s = M(v, kSubPath); s.num = 1; s.max = 1; s.data = static_cast<uint8_t*>(calloc(1, 4)); } break;  // a sub path appears
    case 14: v[kClassAt + Rnd(8)] ^= static_cast<uint8_t>(1 << Rnd(8)); *matters = false; break;               // only the object found last
    default: v[kHead + Rnd(kMidAt - kHead)] ^= 0xFF; *matters = false; break;                                  // a gap between fields (room and addresses: see Copy)
    }
}
}  // namespace

int main()
{
    g_heap = HeapCreate(0, 0, 0);
    int kept = 0, notKept = 0, yes = 0, no = 0, wrongYes = 0, sameAgain = 0;
    for (int n = 0; n < 4000; ++n) {
        Rec a; Make(a, static_cast<int>(Rnd(3)));
        const std::vector<uint8_t> made = Bytes(a);
        Kept* k = Keep(g_heap, nullptr, a.key, a.v, made.data(), static_cast<uint32_t>(made.size()));
        if (!k) { ++notKept; Free(a); continue; }
        ++kept;
        CHECK(k->len == made.size() && !memcmp(k->Bytes(), made.data(), made.size()));
        CHECK(Unchanged(k, a.key, a.v));
        // The same content elsewhere: yes.
        Rec b; Copy(a, b);
        CHECK(Bytes(b) == made);
        CHECK(Unchanged(k, b.key, b.v));
        // Changes, one to three at a time.
        for (int t = 0; t < 40; ++t) {
            Rec c; Copy(a, c);
            bool any = false;
            const int changes = 1 + static_cast<int>(Rnd(3));
            for (int m = changes; m > 0; --m) { bool matters; Mutate(c, static_cast<int>(Rnd(16)), &matters); any = any || matters; }
            const bool same = Bytes(c) == made, says = Unchanged(k, c.key, c.v);
            if (says && !same) ++wrongYes;
            CHECK(Holds(k, c));
            if (any && changes == 1) CHECK(!same);  // the stand-in really depends on what was changed (two changes can undo each other)
            if (!any) CHECK(same);
            if (same && says) ++sameAgain;
            says ? ++yes : ++no;
            Free(c);
        }
        // Kept again in the same block, after a change: then the changed one is the one that compares equal.
        Rec d; Copy(a, d);
        bool matters; Mutate(d, 5, &matters); Mutate(d, 2, &matters);
        const std::vector<uint8_t> made2 = Bytes(d);
        Kept* k2 = Keep(g_heap, k, d.key, d.v, made2.data(), static_cast<uint32_t>(made2.size()));
        CHECK(k2 != nullptr);
        if (k2) { CHECK(Unchanged(k2, d.key, d.v)); CHECK(!Unchanged(k2, a.key, a.v) || Bytes(a) == made2); CHECK(Holds(k2, a) && Holds(k2, b)); }
        Drop(g_heap, k2);
        Free(a); Free(b); Free(d);
    }
    CHECK(kept > 3900 && wrongYes == 0 && yes > 1000 && no > 100000 && sameAgain > 1000);
    printf("records kept %d, not kept %d; after changes: %d times 'changed', %d times 'the same' (%d of them rightly, %d wrongly)\n", kept, notKept, no, yes, sameAgain, wrongYes);

    // Every single byte the bytes depend on, one record, all positions.
    {
        Rec a; Make(a, 0);
        while (M(a.v, kComps).num < 3 || M(a.v, kData).num < 500 || M(a.v, kMapName).num < 5) { Free(a); Make(a, 0); }
        const std::vector<uint8_t> made = Bytes(a);
        Kept* k = Keep(g_heap, nullptr, a.key, a.v, made.data(), static_cast<uint32_t>(made.size()));
        CHECK(k != nullptr);
        int flips = 0, missed = 0;
        auto flip = [&](uint8_t* p) { *p ^= 0x10; ++flips; const bool same = Bytes(a) == made; if (Unchanged(k, a.key, a.v) && !same) ++missed; *p ^= 0x10; };
        if (k) {
            for (int i = 0; i < 16; ++i) flip(a.key + i);
            for (int i = 0; i < kValueSize; ++i) if (!(i >= kMapName && i < kClassAt) && i < kSubPath) flip(a.v + i);  // not the addresses, numbers and room of the arrays
            MArr& name = M(a.v, kMapName);
            for (int i = 0; i < name.num * 2; ++i) flip(name.data + i);
            MArr& comps = M(a.v, kComps);
            for (int c = 0; c < comps.num; ++c) {
                for (int i = 0; i < 8; ++i) flip(comps.data + c * kCompSize + i);
                MArr& b = M(comps.data + c * kCompSize, 8);
                for (int i = 0; i < b.num; ++i) flip(b.data + i);
                ++b.num; ++flips; if (Unchanged(k, a.key, a.v)) ++missed; b.num -= 2; if (b.num >= 0 && Unchanged(k, a.key, a.v)) ++missed; ++b.num;
            }
            MArr& data = M(a.v, kData);
            for (int i = 0; i < data.num; ++i) flip(data.data + i);
            for (int d = -1; d <= 1; d += 2) { data.num += d; if (Unchanged(k, a.key, a.v)) ++missed; data.num -= d; name.num += d; if (Unchanged(k, a.key, a.v)) ++missed; name.num -= d;
                                               comps.num += d; if (Unchanged(k, a.key, a.v)) ++missed; comps.num -= d; }
            CHECK(Unchanged(k, a.key, a.v));
        }
        CHECK(flips > 600 && missed == 0);
        printf("every byte of one record changed in turn: %d changes, %d not noticed\n", flips, missed);
        Drop(g_heap, k); Free(a);
    }

    // Records this code must refuse to keep.
    {
        int refused = 0, tried = 0;
        for (int n = 0; n < 300; ++n) {
            Rec a; Make(a, 0);
            MArr& data = M(a.v, kData);
            const int how = n % 6;
            bool must = true;
            std::vector<uint8_t> made = Bytes(a, how == 0);
            if (how == 0) must = data.num >= 16;                                // blocks not written as they are
            if (how == 1) { M(a.v, kSubPath).num = 2; }                         // a sub path
            if (how == 2) { data.num = -1; }                                    // numbers that cannot be
            if (how == 3) { data.max = data.num - 1; must = data.num > 0; if (!must) data.max = data.num; }
            if (how == 4) { if (data.num) { free(data.data); data.data = nullptr; } else must = false; }
            if (how == 5) { made.resize(made.size() / 2); must = data.num >= 16; }  // bytes cut short: the last block is not in them
            Kept* k = Keep(g_heap, nullptr, a.key, a.v, made.data(), static_cast<uint32_t>(made.size()));
            if (must) { ++tried; if (!k) ++refused; }
            Drop(g_heap, k);
            if (how == 1) M(a.v, kSubPath).num = 0;
            if (how == 2) data.num = 0;
            if (how == 4 && !data.data) data.num = 0;
            Free(a);
        }
        CHECK(tried > 180 && refused == tried);
        printf("records that must not be kept: %d of %d refused\n", refused, tried);
    }

    // Finding a block again: any place, bounded work.
    {
        std::vector<uint8_t> hay(40000, 0), pin(20000, 0);
        hay[39999] = 1; pin[19999] = 1;
        CHECK(Locate(hay.data(), 40000, pin.data(), 20000, 0) == 20000 || Locate(hay.data(), 40000, pin.data(), 20000, 0) == -1);  // found, or given up: never wrong
        CHECK(Locate(hay.data(), 40000, pin.data(), 20000, 20000) == 20000);
        const uint8_t t[] = "xxabcabcabdxx";
        CHECK(Locate(t, 13, reinterpret_cast<const uint8_t*>("abcabd"), 6, 0) == 5);
        CHECK(Locate(t, 13, reinterpret_cast<const uint8_t*>("abcabd"), 6, 9) == 5);   // before `from` too
        CHECK(Locate(t, 13, reinterpret_cast<const uint8_t*>("abcabe"), 6, 0) == -1);
        CHECK(Locate(t, 13, t, 13, 0) == 0 && Locate(t, 13, t, 14, 0) == -1 && Locate(t, 13, t, 0, 0) == -1);
        CHECK(Locate(t, 13, reinterpret_cast<const uint8_t*>("xx"), 2, 5) == 11 && Locate(t, 13, reinterpret_cast<const uint8_t*>("x"), 1, 100) == 0);
        uint8_t big[4096 + 70]; for (size_t i = 0; i < sizeof big; ++i) big[i] = static_cast<uint8_t>(Rnd());
        int bad = 0;
        for (size_t n = 0; n < 200; ++n) for (size_t off = 0; off < 3; ++off) {
            uint8_t other[300]; memcpy(other, big + off, n);
            if (!Same(big + off, other, n)) ++bad;
            if (n) { other[Rnd(static_cast<uint32_t>(n))] ^= 0x80; if (Same(big + off, other, n)) ++bad; }
        }
        CHECK(bad == 0);
    }
    for (int i = 0; i < 16; ++i) CHECK(g_said[i] > 1000);
    printf(g_failed ? "REUSE TEST FAILED (%d)\n" : "reuse test: all passed\n", g_failed);
    return g_failed ? 1 : 0;
}
