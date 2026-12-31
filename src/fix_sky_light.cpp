// CalmSkyLight: the sun and the moon stay in the scene while nothing visible changes.
// About ten times a second the game's sky hands the sun or the moon new values for its light shafts (bloom scale, threshold, highest
// brightness) that differ from the last ones by 0.01 %. For these the engine has one answer to any difference: take the light out of
// the scene, build it again and test it against every object of the scene, 2.5-4.5 ms on the render thread each time.
//
// Here the component gets every value as before, but it is only rebuilt once a value is more than 1 % away from the one the light
// in the scene was built with. So a slow drift arrives in steps of 1 %, one every 10 s or so, and a rebuild for any other reason brings
// all values up to date.
// Only the setters listed below and only directional lights are touched; every other reason to rebuild a light goes through.
#include "patch.h"
#include <math.h>
#include <string.h>
#ifdef LPF_RIG
void LightProbeInstall();
void LightProbeBuilt(uint8_t* light);
void LightProbeDirty(uint8_t* light, const uint8_t* caller, int offset, float built, bool skipped);
#endif

namespace lpf {
namespace {
constexpr float kBand = 0.01f, kNothing = 1e-4f;  // relative, and a difference that is nothing for any of these values

struct Setter { const char* name; uint32_t rva; int offset; const char* tail; const uint8_t* back; };  // back: where its call returns to
Setter g_setters[] = {
    {"SetBloomScale", 0x28CB88E, 0x334, "", nullptr},
    {"SetBloomThreshold", 0x28CB94E, 0x338, "", nullptr},
    {"SetBloomMaxBrightness", 0x28CB7CE, 0x33C, "", nullptr},
    {"SetSpecularScale", 0x28D5262, 0x2BC, " ?? ?? ?? ?? 48 8B 5C 24 50 0F 28 74 24 30 0F 28 7C 24 20", nullptr},  // the moon's changes at dawn and dusk
};
constexpr int kSetters = sizeof(g_setters) / sizeof(g_setters[0]);

using DirtyFn = void (*)(uint8_t* component);
using BuildFn = void* (*)(uint8_t* light);
DirtyFn g_dirty;
BuildFn g_build;

// The values a light in the scene was built with. Several lights can be built at the same time, on different threads.
struct Built { uint8_t* light; void* vtable; float value[kSetters]; };
Built g_built[8]; int g_next = 0;
SRWLOCK g_lock = SRWLOCK_INIT;

void* Build(uint8_t* light)  // UDirectionalLightComponent::CreateSceneProxy: every way into the scene leads through here
{
    AcquireSRWLockExclusive(&g_lock);
    int i = 0;
    while (i < 8 && g_built[i].light != light) ++i;
    if (i == 8) { i = g_next; g_next = (g_next + 1) & 7; }
    g_built[i].light = light; g_built[i].vtable = At<void*>(light, 0);
    for (int k = 0; k < kSetters; ++k) g_built[i].value[k] = At<float>(light, g_setters[k].offset);
    ReleaseSRWLockExclusive(&g_lock);
#ifdef LPF_RIG
    LightProbeBuilt(light);
#endif
    return g_build(light);
}

void Dirty(uint8_t* component)  // UActorComponent::MarkRenderStateDirty
{
    const auto* caller = static_cast<const uint8_t*>(__builtin_return_address(0));
    int k = 0;
    while (k < kSetters && g_setters[k].back != caller) ++k;
    bool same = false; float built = 0;
    if (k < kSetters) {
        AcquireSRWLockShared(&g_lock);
        for (const Built& b : g_built) {
            // A point light at the address of a sun that is gone has another vtable; a new sun there was built anew.
            if (b.light != component || b.vtable != At<void*>(component, 0)) continue;
            built = b.value[k];
            const float now = At<float>(component, g_setters[k].offset), most = fmaxf(fabsf(now), fabsf(built)) * kBand;
            same = fabsf(now - built) <= (most > kNothing ? most : kNothing);
            break;
        }
        ReleaseSRWLockShared(&g_lock);
    }
    const bool skip = same && g_cfg.calmSkyLight;
#ifdef LPF_RIG
    LightProbeDirty(component, caller, k < kSetters ? g_setters[k].offset : -1, built, skip);
#endif
    if (!skip) g_dirty(component);
}
}  // namespace

bool InstallSkyLightFix()
{
    uint8_t* dirty = FindCode("render state dirty", 0x282BBA0, "40 56 48 83 EC 30 0F B6 81 98 00 00 00 48 8B F1 24 03 3C 03 0F 85 ?? ?? ?? ?? F6 81 99 00 00 00 01 74 0E E8 ?? ?? ?? ?? 48 85 C0 0F 85 ?? ?? ?? ?? "
        "80 8E 99 00 00 00 01");
    // The first two fields it reads count the light's rebuilds that are still under way; 310h is the size of a directional light in the scene.
    uint8_t* build = FindCode("directional light", 0x289D020, "40 53 48 83 EC 20 8B 91 C0 03 00 00 48 8B D9 90 8B 81 AC 03 00 00 C1 E0 04 C1 F8 04 3B D0 75 1F B9 10 03 00 00 E8 ?? ?? ?? ?? 48 85 C0 74 10 "
        "48 8B D3 48 8B C8 48 83 C4 20 5B E9");
    if (!dirty || !build) return false;
    for (Setter& s : g_setters) {
        // ucomiss xmm6,[rbx+offset]; je; mov rcx,rbx; movss [rbx+offset],xmm6; call MarkRenderStateDirty
        char pattern[160]; const uint32_t o = static_cast<uint32_t>(s.offset);
        wsprintfA(pattern, "0F 2E B3 %02X %02X 00 00 74 10 48 8B CB F3 0F 11 B3 %02X %02X 00 00 E8%s", o & 255, o >> 8, o & 255, o >> 8, s.tail);
        uint8_t* at = FindCode(s.name, s.rva, pattern);
        if (!at || Rip(at + 20, 1, 5) != dirty) return false;
        s.back = at + 25;
    }
    if (!(g_build = reinterpret_cast<BuildFn>(Detour(build, 12, reinterpret_cast<void*>(&Build))))) return false;
    if (!(g_dirty = reinterpret_cast<DirtyFn>(Detour(dirty, 6, reinterpret_cast<void*>(&Dirty))))) return false;
#ifdef LPF_RIG
    LightProbeInstall();
#endif
    Log("[sky] installed: CalmSkyLight %ld", g_cfg.calmSkyLight);
    return true;
}
}  // namespace lpf
