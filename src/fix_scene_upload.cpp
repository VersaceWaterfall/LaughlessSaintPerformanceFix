// The places of a big instanced mesh are written for the graphics card by several threads (SceneUploadThreads).
// When meshes arrive, the engine writes the place of every copy into its table of the scene (FGPUScene). It can share that work between
// threads in portions of 64 copies, but asks for it only when more than 2048 meshes or more than 2048 rows of extra data are to be
// written (r.GPUScene.ParallelUpdate); the number of copies is not looked at. One mesh with tens of thousands of trees or flowers
// is therefore written by a single thread, and the render thread waits for it: seen as 5-7 ms in one frame.
// Now the number of copies decides instead of the number of meshes (nearly every mesh has at least one, so nothing is shared less).
#include "patch.h"
#include <string.h>

namespace lpf {
namespace {
uint8_t* g_which[2];  // the displacement byte of `cmp [upload+30h],eax`: 30h = meshes, 38h = copies

void OnFrame()
{
    static LONG was = 0;
    const LONG on = g_cfg.sceneUpload != 0;
    if (on == was) return;
    was = on;
    // One byte, so another thread runs either the old or the new comparison; both are right.
    const uint8_t field = on ? 0x38 : 0x30;
    bool ok = true;
    for (uint8_t* at : g_which) ok = WriteCode(at, &field, 1) && ok;
    Log("[scene] SceneUploadThreads %ld%s", on, ok ? "" : ": the code could not be changed");
}
}  // namespace

bool InstallSceneUploadFix()
{
    // Twice the same code: meshes of the world, and meshes that live for one frame. Up to the comparison: rows of extra data are counted
    // (3Ch), then the meshes (30h). Before it the sizes of the four parts are read, with the number of copies at 38h.
    static const uint32_t kAt[2] = {0x353C243, 0x353BBFF};
    static const uint32_t kCopies[2] = {0x353C1BB, 0};
    uint8_t* const base = g_sites.base;
    if (!KnownBuild() || !base) return false;
    static const uint8_t code[] = {0x39, 0x47, 0x3C, 0x7F, 0x05, 0x39, 0x47, 0x30, 0x7E, 0x04, 0xB0, 0x01, 0xEB, 0x02, 0x32, 0xC0};
    static const uint8_t copies[] = {0x8B, 0x77, 0x38, 0x85, 0xF6, 0x7E, 0x3D};  // mov esi,[rdi+38h]; test esi,esi; jle
    for (int i = 0; i < 2; i++) {
        if (memcmp(base + kAt[i], code, sizeof code) || (kCopies[i] && memcmp(base + kCopies[i], copies, sizeof copies))) return false;
        g_which[i] = base + kAt[i] + 7;
    }
    if (!AddFrameCallback(OnFrame)) return false;
    Log("[scene] installed: SceneUploadThreads %ld", g_cfg.sceneUpload);
    return true;
}
}  // namespace lpf
