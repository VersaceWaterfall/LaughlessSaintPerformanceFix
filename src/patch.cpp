#include "patch.h"
#include <stdio.h>
#include <string.h>

namespace lpf {
namespace {
constexpr uint32_t kKnownStamp = 0x1FCE7DD2;
FrameFn g_frame[16];
int g_numFrame = 0;

uint8_t* Near(size_t n)  // executable memory within reach of a 32-bit jump from the game's code
{
    static uint8_t* page = nullptr; static size_t used = 0;
    if (!page) {
        uint8_t* end = g_sites.base + g_sites.imageSize;
        for (uint8_t* p = end + 0x10000; p < g_sites.base + 0x7FF00000 && !page; p += 0x10000) {
            p = reinterpret_cast<uint8_t*>((reinterpret_cast<uintptr_t>(p) + 0xFFFF) & ~static_cast<uintptr_t>(0xFFFF));
            page = static_cast<uint8_t*>(VirtualAlloc(p, 0x4000, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READ));
        }
    }
    if (!page || used + n > 0x4000) return nullptr;
    uint8_t* r = page + used;
    used += (n + 15) & ~static_cast<size_t>(15);
    return r;
}
void Jump(uint8_t* at, const void* to) { memcpy(at, "\xFF\x25\0\0\0\0", 6); memcpy(at + 6, &to, 8); }
int Hex(char c) { return c <= '9' ? c - '0' : (c | 32) - 'a' + 10; }
}  // namespace

bool KnownBuild() { return g_sites.stamp == kKnownStamp; }
uint8_t* Rip(uint8_t* insn, int dispAt, int len) { int32_t d; memcpy(&d, insn + dispAt, 4); return insn + len + d; }

uint8_t* FindCode(const char* name, uint32_t rva, const char* pattern)
{
    uint8_t b[256]; bool care[256]; int n = 0;
    for (const char* c = pattern; *c && n < 256;) {
        if (*c == ' ') { ++c; continue; }
        care[n] = *c != '?'; b[n++] = *c == '?' ? 0 : static_cast<uint8_t>(Hex(c[0]) << 4 | Hex(c[1])); c += 2;
    }
    auto match = [&](const uint8_t* p) { for (int i = 0; i < n; ++i) if (care[i] && p[i] != b[i]) return false; return true; };
    const auto* nt = reinterpret_cast<IMAGE_NT_HEADERS64*>(g_sites.base + *reinterpret_cast<int32_t*>(g_sites.base + 0x3C));
    const IMAGE_SECTION_HEADER* s = IMAGE_FIRST_SECTION(nt);  // .text is the first section
    uint8_t *text = g_sites.base + s->VirtualAddress, *end = text + s->Misc.VirtualSize - n;
    if (g_sites.stamp == kKnownStamp) {
        uint8_t* p = g_sites.base + rva;
        if (p >= text && p < end && match(p)) return p;
        Log("[scan] %s: the code is not as expected", name);
        return nullptr;
    }
    uint8_t* hit = nullptr; int hits = 0;
    for (uint8_t* p = text; p < end && hits < 2; ++p) {
        p = static_cast<uint8_t*>(memchr(p, b[0], static_cast<size_t>(end - p)));
        if (!p) break;
        if (match(p)) { hit = p; ++hits; }
    }
    if (hits != 1) { Log("[scan] %s: %d matches (1 expected)", name, hits); return nullptr; }
    return hit;
}

bool WriteCode(void* at, const void* bytes, size_t n)
{
    DWORD old;
    if (!VirtualProtect(at, n, PAGE_EXECUTE_READWRITE, &old)) return false;
    memcpy(at, bytes, n);
    VirtualProtect(at, n, old, &old);
    FlushInstructionCache(GetCurrentProcess(), at, n);
    return true;
}

bool WritePointer(void** at, void* value)
{
    DWORD old;
    if (!VirtualProtect(at, 8, PAGE_READWRITE, &old)) return false;
    InterlockedExchangePointer(at, value);
    VirtualProtect(at, 8, old, &old);
    return true;
}

void* Detour(uint8_t* fn, int len, void* hook)
{
    uint8_t* stub = Near(static_cast<size_t>(14 + len + 14));
    if (!stub || len < 5 || len > 32) return nullptr;
    uint8_t code[14 + 32 + 14];
    Jump(code, hook);
    memcpy(code + 14, fn, static_cast<size_t>(len));
    Jump(code + 14 + len, fn + len);
    if (!WriteCode(stub, code, static_cast<size_t>(14 + len + 14))) return nullptr;
    uint8_t jmp[5] = {0xE9};
    const int32_t rel = static_cast<int32_t>(stub - (fn + 5));
    memcpy(jmp + 1, &rel, 4);
    return WriteCode(fn, jmp, 5) ? stub + 14 : nullptr;
}

bool RedirectCall(uint8_t* call, void* hook)
{
    uint8_t* stub = *call == 0xE8 || *call == 0xE9 ? Near(14) : nullptr;
    if (!stub) return false;
    uint8_t code[14]; Jump(code, hook);
    const int32_t rel = static_cast<int32_t>(stub - (call + 5));
    return WriteCode(stub, code, 14) && WriteCode(call + 1, &rel, 4);
}

bool RedirectIndirect(uint8_t* call, const uint8_t* pre, int n, void* hook)
{
    // FF /2 with a 32-bit displacement and no SIB byte: FF 90..97 except 94
    if (call[0] != 0xFF || (call[1] & 0xF8) != 0x90 || call[1] == 0x94 || n < 0 || n > 16) return false;
    uint8_t* stub = Near(static_cast<size_t>(n + 14));
    if (!stub) return false;
    uint8_t code[16 + 14];
    memcpy(code, pre, static_cast<size_t>(n));
    Jump(code + n, hook);
    uint8_t insn[6] = {0xE8, 0, 0, 0, 0, 0x90};  // call stub; nop
    const int32_t rel = static_cast<int32_t>(stub - (call + 5));
    memcpy(insn + 1, &rel, 4);
    return WriteCode(stub, code, static_cast<size_t>(n + 14)) && WriteCode(call, insn, 6);
}

// ---- console variables: IConsoleManager's name -> object map ----
void* FindCvar(const char* name)
{
    // IConsoleManager::Get: mov rax,[singleton]; test rax,rax; jne; ... mov ecx,1F0h (the size of the manager)
    static uint8_t* get = FindCode("IConsoleManager::Get", 0x12E4490, "48 83 EC 28 48 8B 05 ?? ?? ?? ?? 48 85 C0 0F 85 ?? ?? ?? ?? 48 89 5C 24 30 B9 F0 01 00 00");
    void* manager = get ? *reinterpret_cast<void**>(Rip(get + 4, 3, 7)) : nullptr;
    if (!manager) return nullptr;
    struct Map { uint8_t* data; int32_t num, max; uint32_t inlineBits[4]; uint32_t* bits; };
    const Map& m = At<Map>(manager, 8);
    const uint32_t* bits = m.bits ? m.bits : m.inlineBits;
    wchar_t w[200]; MultiByteToWideChar(CP_UTF8, 0, name, -1, w, 200);
    for (int i = 0; i < m.num; ++i) {
        if (!(bits[i >> 5] >> (i & 31) & 1)) continue;
        const wchar_t* key = At<const wchar_t*>(m.data, i * 32);
        void* c = At<void*>(m.data, i * 32 + 16);
        if (key && c && !lstrcmpiW(key, w)) return reinterpret_cast<void* (*)(void*)>(At<void*>(At<void*>(c, 0), 0x38))(c) ? c : nullptr;  // AsVariable
    }
    return nullptr;
}

bool CvarText(void* cvar, char* out, int cap)
{
    struct { wchar_t* data; int32_t num, max; } s = {};
    reinterpret_cast<void* (*)(void*, void*)>(At<void*>(At<void*>(cvar, 0), 0xD8))(cvar, &s);  // GetString
    const int n = s.data && s.num > 1 ? WideCharToMultiByte(CP_UTF8, 0, s.data, s.num - 1, out, cap - 1, nullptr, nullptr) : 0;
    out[n] = 0;
    if (s.data) reinterpret_cast<void (*)(void*)>(g_sites.free)(s.data);
    return n > 0;
}

bool SetCvar(const char* name, const char* value)
{
    void* c = FindCvar(name);
    if (!c) { Log("[cvar] %s does not exist in this game version", name); return false; }
    char before[64] = "", after[64] = "";
    CvarText(c, before, sizeof before);
    wchar_t w[64]; MultiByteToWideChar(CP_UTF8, 0, value, -1, w, 64);
    const struct { uint32_t flags, tag[2]; } by = {0x0E000000, {0, 0}};  // ECVF_SetByConsole
    reinterpret_cast<void (*)(void*, const wchar_t*, const void*)>(At<void*>(At<void*>(c, 0), 0xB0))(c, w, &by);
    CvarText(c, after, sizeof after);
    Log("[cvar] %s = %s (was %s)", name, after, before);
    return true;
}

bool AddFrameCallback(FrameFn fn) { if (g_numFrame == 16) return false; g_frame[g_numFrame++] = fn; return true; }
void RunFrameCallbacks() { for (int i = 0; i < g_numFrame; ++i) g_frame[i](); }
}  // namespace lpf
