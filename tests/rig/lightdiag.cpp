// Test rig: who rebuilds the sun and the moon, how often, and what that costs the render thread. Called from src/fix_sky_light.cpp.
// Counts between two calls of LightStats (the script's `begin` and `end`).
#include "rig.h"
#include "../../src/patch.h"
#include <math.h>
#include <stdio.h>
using lpf::Log;

namespace {
constexpr int kFrom = 0x250, kSize = 0x498;       // the part of a UDirectionalLightComponent with its own properties
struct Known { uint8_t* light; void* vtable; uint8_t was[kSize]; char name[64]; double at[2]; double turned; volatile LONG turns; };
Known g_known[8]; volatile LONG g_numKnown = 0;
SRWLOCK g_lock = SRWLOCK_INIT;

struct Line { uint8_t* light; const uint8_t* caller; int offset, calls, skipped, turns; float first, last, low, high, most, way; };
Line g_lines[48]; int g_numLines = 0, g_shown = 0, g_otherThreads = 0;
int64_t g_since = 0;
volatile LONG g_built = 0, g_walks = 0, g_local = 0; volatile LONG64 g_walkTicks = 0, g_walkMost = 0;

using AddFn = void (*)(uint8_t* info);
AddFn g_add;
// FLightSceneInfo::AddToScene, render thread. A light without a place (bits 0 and 1 of its compact record) walks all primitives.
void Add(uint8_t* info)
{
    using lpf::At;
    const uint8_t* compact = At<uint8_t*>(At<uint8_t*>(info, 0x100), 0x2CC8) + (static_cast<int64_t>(At<int32_t>(info, 0x34)) << 6);
    const bool walk = !(compact[0x38] & 3);
    const int64_t t = lpf::Now();
    g_add(info);
    const int64_t d = lpf::Now() - t;
    if (!walk) { InterlockedIncrement(&g_local); return; }
    InterlockedIncrement(&g_walks); InterlockedAdd64(&g_walkTicks, d);
    if (d > g_walkMost) InterlockedExchange64(&g_walkMost, d);
}
Known* Find(uint8_t* light);
AddFn g_turn;
// ULightComponent::SendRenderTransform: a light of the scene turns. With SunShadowCache every turn draws the whole shadow map again.
void Turn(uint8_t* light)
{
    if (Known* k = Find(light); k && k->vtable == *reinterpret_cast<void**>(light)) {
        const double pitch = lpf::At<double>(light, 0x160), yaw = lpf::At<double>(light, 0x168);
        double d = yaw - k->at[1]; while (d > 180) d -= 360; while (d < -180) d += 360;
        d *= cos(pitch / 57.29577951);
        if (InterlockedIncrement(&k->turns) > 1) k->turned += sqrt(d * d + (pitch - k->at[0]) * (pitch - k->at[0]));
        k->at[0] = pitch; k->at[1] = yaw;
    }
    g_turn(light);
}
unsigned Rva(const void* p) { const auto d = static_cast<const uint8_t*>(p) - lpf::g_sites.base; return d >= 0 && d < static_cast<int64_t>(lpf::g_sites.imageSize) ? static_cast<unsigned>(d) : 0; }
Known* Find(uint8_t* light) { for (LONG i = 0; i < g_numKnown && i < 8; ++i) if (g_known[i].light == light) return &g_known[i]; return nullptr; }
}  // namespace

void LightProbeInstall()
{
    uint8_t* add = lpf::FindCode("light into the scene", 0x36BDBA0, "48 89 5C 24 18 55 56 57 48 8D AC 24 E0 FB FF FF 48 81 EC 20 05 00 00");
    if (add) g_add = reinterpret_cast<AddFn>(lpf::Detour(add, 5, reinterpret_cast<void*>(&Add)));
    uint8_t* turn = lpf::FindCode("light turns", 0x28B6F70, "40 53 48 83 EC 20 48 8B 81 B0 00 00 00 48 8B D9 48 85 C0 75 05 E8 ?? ?? ?? ?? 48 8B 88 50 02 00 00 48 8B D3 48 8B 01 FF 90 58 02 00 00");
    if (turn) g_turn = reinterpret_cast<AddFn>(lpf::Detour(turn, 6, reinterpret_cast<void*>(&Turn)));
    Log("[light] probe %s", g_add && g_turn ? "ready" : "NOT ready");
}

void LightProbeBuilt(uint8_t* light)
{
    InterlockedIncrement(&g_built);
    AcquireSRWLockExclusive(&g_lock);
    Known* k = Find(light);
    if (!k && g_numKnown < 8) { k = &g_known[g_numKnown]; k->light = light; InterlockedIncrement(&g_numKnown); }
    if (k) { k->vtable = *reinterpret_cast<void**>(light); memcpy(k->was, light, kSize); }
    ReleaseSRWLockExclusive(&g_lock);
}

void LightProbeDirty(uint8_t* light, const uint8_t* caller, int offset, float built, bool skipped)
{
    Known* k = Find(light);
    if (!k || k->vtable != *reinterpret_cast<void**>(light)) return;  // not a directional light that was ever in the scene
    if (GetCurrentThreadId() != lpf::g_gameThread) { ++g_otherThreads; return; }
    if (!k->name[0]) { ue::NameOf(reinterpret_cast<ue::Object*>(light), k->name, sizeof k->name); }
    const float now = offset >= 0 ? lpf::At<float>(light, offset) : 0;
    Line* l = nullptr;
    for (int i = 0; i < g_numLines && !l; ++i) if (g_lines[i].light == light && g_lines[i].caller == caller) l = &g_lines[i];
    if (!l && g_numLines < 48) { l = &g_lines[g_numLines++]; *l = {light, caller, offset, 0, 0, 0, now, now, now, now, 0, 0}; }
    if (l) {
        const float step = now - l->last;
        if (step * l->way < 0) ++l->turns;
        if (step != 0) l->way = step;
        if (fabsf(step) > l->most) l->most = fabsf(step);
        l->low = fminf(l->low, now); l->high = fmaxf(l->high, now); l->last = now;
        ++l->calls; l->skipped += skipped;
    }
    if (g_shown >= 30) return;
    ++g_shown;
    char what[300]; int n = 0; what[0] = 0;  // everything that differs from the light in the scene
    int left = 8;
    for (int o = kFrom; o < kSize && left; o += 4) {
        const float a = lpf::At<float>(k->was, o), b = lpf::At<float>(light, o);
        if (!memcmp(&a, &b, 4)) continue;
        n += snprintf(what + n, sizeof what - static_cast<size_t>(n), " +%X %.6g>%.6g", o, static_cast<double>(a), static_cast<double>(b)); --left;
        if (n > 260) break;
    }
    void* st[8] = {}; const int depth = RtlCaptureStackBackTrace(2, 8, st, nullptr);
    char stack[100]; int m = 0; stack[0] = 0;
    for (int i = 0; i < depth; ++i) m += snprintf(stack + m, sizeof stack - static_cast<size_t>(m), " %X", Rva(st[i]));
    Log("[light] frame %ld %s from %X offset %X built %.6g now %.6g%s; stack%s; differs%s", static_cast<long>(rig::g_frame), k->name, Rva(caller), offset, static_cast<double>(built),
        static_cast<double>(now), skipped ? " SKIPPED" : "", stack, what);
}

// lights FACTOR: builds the lights of this world anew with their three bloom values times FACTOR (the component keeps its own), for
// pictures of a step. lights face: the light that shines and where to look to see it.
bool LightsScale(float factor, bool first)
{
    static float keep[8][3]; static bool changed[8];
    const int offsets[3] = {0x334, 0x338, 0x33C};
    for (LONG i = 0; i < g_numKnown && i < 8; ++i) {
        uint8_t* light = g_known[i].light;
        if (first) {
            changed[i] = false;
            for (int o = 0, n = ue::NumObjects(); o < n && !changed[i]; ++o) changed[i] = reinterpret_cast<uint8_t*>(ue::Obj(o)) == light;
            if (!changed[i]) continue;
            for (int k = 0; k < 3; ++k) { float& v = lpf::At<float>(light, offsets[k]); keep[i][k] = v; v *= factor; }
            reinterpret_cast<void (*)(uint8_t*)>(lpf::g_sites.base + 0x282BBA0)(light);
        } else if (changed[i]) for (int k = 0; k < 3; ++k) lpf::At<float>(light, offsets[k]) = keep[i][k];
    }
    if (first) Log("[light] built anew with bloom values x %g", static_cast<double>(factor));
    return true;
}
bool LightsFace(double& yaw, double& pitch)
{
    uint8_t* best = nullptr; float most = 0;
    for (LONG i = 0; i < g_numKnown && i < 8; ++i) for (int o = 0, n = ue::NumObjects(); o < n; ++o) if (reinterpret_cast<uint8_t*>(ue::Obj(o)) == g_known[i].light) {
        const float v = lpf::At<float>(g_known[i].light, 0x274);
        if (v > most) { most = v; best = g_known[i].light; }
        break;
    }
    if (!best) { Log("[light] no light shines"); return false; }
    ue::Call c(reinterpret_cast<ue::Object*>(best), "K2_GetComponentRotation"); c.Run();
    const ue::Vec r = c.Get<ue::Vec>("ReturnValue");  // pitch, yaw, roll of the light's rays
    char name[64]; ue::NameOf(reinterpret_cast<ue::Object*>(best), name, sizeof name);
    yaw = r.y + 180; pitch = -r.x - 10; if (pitch < -8) pitch = -8; if (pitch > 70) pitch = 70;
    Log("[light] %s shines with %g from %.1f degrees above the horizon, bloom scale %g threshold %g most %g", name, static_cast<double>(most), -r.x, static_cast<double>(lpf::At<float>(best, 0x334)),
        static_cast<double>(lpf::At<float>(best, 0x338)), static_cast<double>(lpf::At<float>(best, 0x33C)));
    return true;
}

namespace lpf {
void LightStats(const char* section)  // section: report what was counted since the last call; nullptr: only start afresh
{
    const int64_t now = Now(); const double secs = TicksToMs(now - g_since) / 1000;
    const LONG built = InterlockedExchange(&g_built, 0), walks = InterlockedExchange(&g_walks, 0), local = InterlockedExchange(&g_local, 0);
    const int64_t ticks = InterlockedExchange64(&g_walkTicks, 0), most = InterlockedExchange64(&g_walkMost, 0);
    if (section && secs > 0) {
        Log("[light] %s: %.1f s, CalmSkyLight %ld: sun or moon built %ld times, walks over all primitives %ld = %.2f per s, %.2f ms each, longest %.2f ms; other lights added %ld; calls off the game thread %d", section, secs,
            g_cfg.calmSkyLight, built, walks, walks / secs, walks ? TicksToMs(ticks) / walks : 0, TicksToMs(most), local, g_otherThreads);
        for (int i = 0; i < g_numLines; ++i) {
            const Line& l = g_lines[i]; const Known* k = Find(l.light);
            Log("[light]   %s from %X offset %X: %d calls (%.2f per s), %d skipped; value %.6g to %.6g, low %.6g high %.6g, biggest step %.3g, turned round %d times", k ? k->name : "?", Rva(l.caller), l.offset, l.calls,
                l.calls / secs, l.skipped, static_cast<double>(l.first), static_cast<double>(l.last), static_cast<double>(l.low), static_cast<double>(l.high), static_cast<double>(l.most), l.turns);
        }
    }
    for (LONG i = 0; i < g_numKnown && i < 8; ++i) {
        Known& k = g_known[i];
        if (section && secs > 0 && k.turns) Log("[light]   %s turned %ld times (%.2f per s), %.3f degrees each", k.name[0] ? k.name : "a light", k.turns, k.turns / secs, k.turns > 1 ? k.turned / (k.turns - 1) : 0);
        k.turned = 0; InterlockedExchange(&k.turns, 0);
    }
    g_numLines = 0; g_shown = 0; g_otherThreads = 0; g_since = now;
}
}  // namespace lpf
