// Pipelines stay (KeepPipelines).
// The game drops every graphics pipeline that was not drawn with for one to two minutes and asks the driver for it again when
// something needs it, in the middle of a frame. That takes about 1 ms, but the driver looks it up in Windows' shader cache, and
// while a background thread of the driver writes that cache back to disk (every 10-70 s during play) the lookup, and with it the
// frame, waits until that is done: 65-170 ms.
// The engine has two switches of its own that keep finished pipelines, D3D12.PSOPrecache.KeepLowLevel and
// D3D12.PSO.KeepUsedPSOsInLowLevelCache; the game ships with both off. This turns both on. The picture is the same. Cost: about
// 0.4 GB of memory; the number of different pipelines in a session is limited (about 7,000, most made while the game starts).
// While both are on the engine neither counts nor drops references to these pipelines, so they must be on before the first one is
// made and must never go back off while the game runs: the setting is read once, at the start.
// Not covered: a pipeline needed for the first time can meet the same write-back (seen in review with the fix on: 160 and 31 ms).
// Safe although entries now outlive their materials: the cache's key only follows a pointer to the vertex declaration's elements,
// and the engine keeps every vertex declaration until it quits (44b5040 is the only user of that map).
#include "patch.h"

namespace lpf {
bool InstallPsoFix()
{
    if (!g_cfg.keepPipelines) { Log("[pso] off"); return false; }
    // Cache hit of a graphics and of a compute pipeline: "if (!((!precaching || KeepLowLevel) && KeepUsed)) AddRef", and the two
    // functions that release: the same test, then a return. All four must name the same two switches.
    uint8_t* hitG = FindCode("graphics pipeline cache", 0x44551F6, "48 8B 00 48 89 03 E8 ?? ?? ?? ?? 84 C0 74 09 44 38 25 ?? ?? ?? ?? 74 09 44 38 25 ?? ?? ?? ?? 75 07 48 8B 03 F0 FF 40 08 49 8D 8E B0 00 00 00");
    uint8_t* hitC = FindCode("compute pipeline cache", 0x445502D, "48 8B 00 48 89 03 E8 ?? ?? ?? ?? 84 C0 74 09 44 38 25 ?? ?? ?? ?? 74 09 44 38 25 ?? ?? ?? ?? 75 07 48 8B 03 F0 FF 40 08 49 8D 8E B8 00 00 00");
    uint8_t* dropG = FindCode("graphics pipeline removal", 0x446D400, "48 89 6C 24 20 57 41 56 41 57 48 81 EC 30 06 00 00 49 8B E9 4D 8B F0 48 8B FA 4C 8B F9 E8 ?? ?? ?? ?? 84 C0 74 09 80 3D ?? ?? ?? ?? 00 74 0D 80 3D ?? ?? ?? ?? 00 0F 85");
    uint8_t* dropC = FindCode("compute pipeline removal", 0x446D66C, "4C 8B E9 E8 ?? ?? ?? ?? 84 C0 74 09 80 3D ?? ?? ?? ?? 00 74 0D 80 3D ?? ?? ?? ?? 00 0F 85");
    if (!hitG || !hitC || !dropG || !dropC) return false;
    uint8_t *keepLow = Rip(hitG + 15, 3, 7), *keepUsed = Rip(hitG + 24, 3, 7);
    const bool agree = keepLow == Rip(hitC + 15, 3, 7) && keepUsed == Rip(hitC + 24, 3, 7) && keepLow == Rip(dropG + 38, 2, 7) && keepUsed == Rip(dropG + 47, 2, 7) &&
                       keepLow == Rip(dropC + 12, 2, 7) && keepUsed == Rip(dropC + 21, 2, 7) && keepLow != keepUsed;
    MEMORY_BASIC_INFORMATION m = {};
    if (!agree || !VirtualQuery(keepLow, &m, sizeof m) || !(m.Protect & (PAGE_READWRITE | PAGE_WRITECOPY)) || *keepLow > 1 || *keepUsed > 1) {
        Log("[pso] NOT installed: the pipeline cache's switches are not where they should be");
        return false;
    }
    *keepLow = *keepUsed = 1;
    Log("[pso] installed: finished pipelines are kept");
    return true;
}
}  // namespace lpf
