// StreamingCrashGuard: a crash of the game, not a stutter.
// The texture streamer collects the textures of a newly loaded map cell over many frames, as plain pointers, and at the end asks
// each of them what kind it is. If one was unloaded in the meantime (seen after jumps across the map: cells arrive and leave
// quickly), it reads freed memory and the game ends with an access violation at 3116A56. The guard first looks whether the
// object still exists; one that does not is treated as "not a texture", which is what the engine does with an empty entry. The
// entry is never used again, because nothing asks the streamer about a texture that no longer exists.
#include "patch.h"

namespace lpf {
namespace {
uint8_t*** g_chunks; int32_t* g_num;   // the engine's table of all objects: blocks of 65536 entries of 24 bytes, the object at +8

extern "C" int LpfObjectExists(uint8_t* object)
{
    if (!g_cfg.streamingCrashGuard) return 1;
    // The memory may be gone altogether, so it is not read directly. Its number in the table at +0Ch, then: is it in that place?
    int32_t index; SIZE_T got = 0;
    if (!ReadProcessMemory(GetCurrentProcess(), object + 0xC, &index, 4, &got) || got != 4 || index < 0 || index >= *g_num) index = -1;
    const uint8_t* block = index < 0 ? nullptr : (*g_chunks)[index >> 16];
    if (block && *reinterpret_cast<uint8_t* const*>(block + (index & 0xFFFF) * 24 + 8) == object) return 1;
    static volatile LONG told = 0;
    if (InterlockedIncrement(&told) <= 20) Log("[streaming] an unloaded texture was skipped; the game would have crashed or read garbage here");
    return 0;
}
extern "C" { void* LpfTextureClass; void LpfClassStub(); }
// Stands in for "UTexture::StaticClass()" in "asset && asset->IsA<UTexture>()"; the asset is in rbp. If it is gone, returns to the
// place the engine jumps to for an empty entry (24h further on).
__asm__(".text\n.globl LpfClassStub\n.seh_proc LpfClassStub\nLpfClassStub:\n subq $40, %rsp\n .seh_stackalloc 40\n .seh_endprologue\n"
        " movq %rbp, %rcx\n callq LpfObjectExists\n testl %eax, %eax\n je 1f\n xorl %ecx, %ecx\n callq *LpfTextureClass(%rip)\n addq $40, %rsp\n retq\n"
        "1: addq $40, %rsp\n addq $0x24, (%rsp)\n retq\n.seh_endproc\n");
}  // namespace

bool InstallStreamingCrashGuard()
{
    uint8_t* is = FindCode("texture streamer, kind of asset", 0x3116A3A, "4B 8B 2C C8 48 85 ED 74 2B 33 C9 E8 ?? ?? ?? ?? 4C 8B 45 10 48 8D 50 30 48 63 40 38 41 3B 40 38 7F 0D 48 8B C8 49 8B 40 30 "
        "48 39 14 C8 74 05 41 B5 01 EB 03 45 32 ED 4D 8B 34 24 48 8B D5 49 8D 8E 88 00 00 00 E8");
    uint8_t* get = FindCode("weak reference: get", 0x1660FA0, "44 8B 49 04 45 85 C9 74 48 8B 01 85 C0 78 42 3B 05 ?? ?? ?? ?? 7D 3A 8B C8 0F B7 C0 48 C1 E9 10 48 8D 14 40 48 8B 05 ?? ?? ?? ??");
    if (!is || !get) return false;
    LpfTextureClass = Rip(is + 11, 1, 5);
    g_num = reinterpret_cast<int32_t*>(Rip(get + 15, 2, 6)); g_chunks = reinterpret_cast<uint8_t***>(Rip(get + 36, 3, 7));
    if (!RedirectCall(is + 11, reinterpret_cast<void*>(LpfClassStub))) return false;
    Log("[streaming] installed: StreamingCrashGuard %ld", g_cfg.streamingCrashGuard);
    return true;
}
}  // namespace lpf
