// Finds the engine functions the fix needs in the game's exe. Each one is found by a byte pattern that must match exactly
// once, then cross-checked against the others (vtable slots, call targets). Anything unexpected = nothing is installed.
#include "patch.h"
#include <stdio.h>
#include <string.h>

namespace lpf {
Sites g_sites;

namespace {
struct Pat {
    const char* name;
    uint32_t hint;  // RVA in game build 27517935 (++UE5+Release-5.8-CL-58902052); only a shortcut, always verified
    const char* text;
    uint8_t bytes[128]; bool care[128]; int len; uint8_t* hit; int hits;
};

// Wildcards are RIP displacements and call targets only; everything the fix relies on is literal.
Pat g_pats[] = {
    // UGameplayStatics::SaveGameToMemory(USaveGame*, TArray<uint8>&)
    {"SaveGameToMemory", 0x2AA3590,
     "48 89 5C 24 10 48 89 7C 24 18 55 48 8D AC 24 30 FF FF FF 48 81 EC D0 01 00 00 48 8B FA 48 8B D9 48 85 C9 0F 84 ?? ?? ?? ?? "
     "0F 57 C0 48 C7 85 E0 00 00 00 00 00 00 00 48 8D 4D 80 0F 11 45 80", {}, {}, 0, nullptr, 0},
    // FNameAsStringProxyArchive::operator<<(FName&): inner archive at +0x90
    {"name writer", 0x143F410,
     "48 89 5C 24 10 57 48 83 EC 30 F6 41 28 01 48 8B FA 48 8D 54 24 20 48 8B D9 74 3C 48 8B 89 90 00 00 00 33 C0 48 89 44 24 20 "
     "48 89 44 24 28 E8", {}, {}, 0, nullptr, 0},
    // FMemoryWriter::Serialize: Offset at +0x90, TArray<uint8>* at +0x98
    {"FMemoryWriter::Serialize", 0x1361A80,
     "48 89 5C 24 08 48 89 6C 24 10 48 89 74 24 18 57 48 83 EC 40 48 8B 81 98 00 00 00 48 8B D9 49 8B F8 48 8B EA 48 63 48 08 "
     "48 8B B3 90 00 00 00 48 2B F1 49 03 F0 48 85 F6", {}, {}, 0, nullptr, 0},
    // FObjectAndNameAsStringProxyArchive's constructor
    {"proxy archive", 0x1510D70,
     "48 89 5C 24 08 57 48 83 EC 20 41 0F B6 D8 48 8B F9 E8 ?? ?? ?? ?? 48 8D 05 ?? ?? ?? ?? 88 9F 98 00 00 00 48 8B 5C 24 30 48 89 07 "
     "48 8B C7 66 C7 87 99 00 00 00 00 00", {}, {}, 0, nullptr, 0},
};
constexpr int kNumPats = sizeof(g_pats) / sizeof(g_pats[0]);

int Hex(char c) { return c <= '9' ? c - '0' : (c | 32) - 'a' + 10; }

void Parse(Pat& p)
{
    p.len = 0; p.hit = nullptr; p.hits = 0;
    for (const char* c = p.text; *c;) {
        if (*c == ' ') { ++c; continue; }
        p.care[p.len] = *c != '?';
        p.bytes[p.len++] = *c == '?' ? 0 : static_cast<uint8_t>(Hex(c[0]) << 4 | Hex(c[1]));
        c += 2;
    }
}

bool Matches(const Pat& p, const uint8_t* at)
{
    for (int i = 0; i < p.len; ++i)
        if (p.care[i] && at[i] != p.bytes[i]) return false;
    return true;
}

}  // namespace

bool FindSites(HMODULE exe, Sites& s, char* why, size_t whyLen)
{
    s = Sites();
    s.base = reinterpret_cast<uint8_t*>(exe);
    const auto* nt = reinterpret_cast<IMAGE_NT_HEADERS64*>(s.base + *reinterpret_cast<int32_t*>(s.base + 0x3C));
    s.stamp = nt->FileHeader.TimeDateStamp;
    s.imageSize = nt->OptionalHeader.SizeOfImage;
    uint8_t *text = nullptr, *textEnd = nullptr;
    const IMAGE_SECTION_HEADER* sec = IMAGE_FIRST_SECTION(nt);
    for (int i = 0; i < nt->FileHeader.NumberOfSections; ++i) {
        uint8_t* b = s.base + sec[i].VirtualAddress;
        if (!memcmp(sec[i].Name, ".text\0", 6)) { text = b; textEnd = b + sec[i].Misc.VirtualSize; }
    }
    if (!text) { snprintf(why, whyLen, "no .text section"); return false; }

    // The known build: the patterns only have to match where they are known to be (once each, checked when this was made).
    bool known = s.stamp == 0x1FCE7DD2;
    for (Pat& p : g_pats) {
        Parse(p);
        known = known && s.base + p.hint > text && s.base + p.hint < textEnd - 128 && Matches(p, s.base + p.hint);
    }
    if (known) for (Pat& p : g_pats) { p.hit = s.base + p.hint; p.hits = 1; }
    // Another build: all patterns in one pass over the code.
    uint64_t head[kNumPats];
    for (int k = 0; k < kNumPats; ++k) memcpy(&head[k], g_pats[k].bytes, 8);
    for (uint8_t* p = text; !known && p < textEnd - 128; ++p) {
        if (*p != 0x48) continue;
        uint64_t v; memcpy(&v, p, 8);
        for (int k = 0; k < kNumPats; ++k)
            if (v == head[k] && Matches(g_pats[k], p)) { g_pats[k].hit = p; ++g_pats[k].hits; }
    }
    for (int k = 0; k < kNumPats; ++k)
        if (g_pats[k].hits != 1) { snprintf(why, whyLen, "%s: %d matches (1 expected)", g_pats[k].name, g_pats[k].hits); return false; }
    s.saveToMemory = g_pats[0].hit; s.nameWrite = g_pats[1].hit; s.writerSerialize = g_pats[2].hit; s.proxyCtor = g_pats[3].hit;

    // The writer's vtable: lea rax,[vt] in SaveGameToMemory; its Serialize slot must be the function found above.
    uint8_t* lea = s.saveToMemory + 0x64;
    if (memcmp(lea, "\x48\x8D\x05", 3)) { snprintf(why, whyLen, "SaveGameToMemory: writer vtable not where expected"); return false; }
    s.writerVt = reinterpret_cast<void**>(Rip(lea, 3, 7));
    if (s.writerVt[0x178 / 8] != s.writerSerialize) { snprintf(why, whyLen, "FMemoryWriter vtable differs"); return false; }
    // The proxy's vtable: lea rax,[vt] in its constructor; its name slot must be the function found above.
    s.proxyVt = reinterpret_cast<void**>(Rip(s.proxyCtor + 0x16, 3, 7));
    if (s.proxyVt[0x168 / 8] != s.nameWrite) { snprintf(why, whyLen, "proxy vtable: name slot differs"); return false; }
    // The array-grow helper: mov edx,1 ... mov ecx,edx; call, inside FMemoryWriter::Serialize.
    uint8_t* g = s.writerSerialize + 0xC9;
    if (memcmp(g, "\x8B\xCA\xE8", 3)) { snprintf(why, whyLen, "array-grow call not where expected"); return false; }
    s.grow = Rip(g + 2, 1, 5);
    // FMemory::Free: mov rcx,[rsp+68h]; test rcx,rcx; je +5; call, at the end of SaveGameToMemory.
    uint8_t* f = s.saveToMemory + 0x16F;
    if (memcmp(f, "\x48\x8B\x4C\x24\x68\x48\x85\xC9\x74\x05\xE8", 11)) { snprintf(why, whyLen, "FMemory::Free call not where expected"); return false; }
    s.free = Rip(f + 10, 1, 5);
    return true;
}
}  // namespace lpf
