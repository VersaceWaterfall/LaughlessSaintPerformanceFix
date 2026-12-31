// Who asks the game to save, and what a menu does to the world. Log lines "[probe]". Test rig only.
#include "rig.h"
#include "../../src/patch.h"
#include <stdio.h>

namespace lpf {
namespace {
using MilestoneFn = bool (*)(void* autosave, void* context);
using QuickFn = bool (*)(void* autosave);
using RequestFn = bool (*)(void* autosave, uint8_t reason);
using WorldFn = void* (*)(void* object);
using PausedFn = bool (*)(void* world);
MilestoneFn g_milestone; QuickFn g_quick;
void *g_autosave, *g_world, *g_pc;
int g_polls; bool g_armed;

// The callers of the hook that calls this, as addresses in the game's exe ("dll": the fix itself, left out)
void Stack(char* out, size_t cap)
{
    void* at[40]; const USHORT n = RtlCaptureStackBackTrace(2, 40, at, nullptr);
    size_t len = 0; *out = 0;
    for (USHORT i = 0; i < n && len + 12 < cap; ++i) {
        const uint64_t rva = static_cast<uint64_t>(static_cast<uint8_t*>(at[i]) - g_sites.base);
        if (rva < g_sites.imageSize) len += static_cast<size_t>(snprintf(out + len, cap - len, " %llX", static_cast<unsigned long long>(rva)));
    }
}
double WorldTime() { void* w = g_autosave ? reinterpret_cast<WorldFn>(g_sites.base + 0x312A5A0)(g_autosave) : nullptr; return w ? At<double>(w, 0x858) : -1; }

bool HookMilestone(void* autosave, void* context)
{
    const int64_t before = g_stats.saves; const wchar_t* text = At<wchar_t*>(context, 0);
    const bool r = g_milestone(autosave, context);
    char s[400]; Stack(s, sizeof s);
    Log("[probe] frame %ld milestone save '%ls': returned %d, %lld saves made |%s", rig::g_frame, text ? text : L"", r, static_cast<long long>(g_stats.saves - before), s);
    return r;
}
bool HookQuick(void* autosave)
{
    const int64_t before = g_stats.saves;
    const bool r = g_quick(autosave);
    char s[400]; Stack(s, sizeof s);
    Log("[probe] frame %ld quick save: returned %d, %lld saves made |%s", rig::g_frame, r, static_cast<long long>(g_stats.saves - before), s);
    return r;
}
}  // namespace

void ProbeRequest(void* autosave, uint8_t reason, bool returned, int64_t saves, float lastBefore, double ms)
{
    g_autosave = autosave;
    char s[400]; Stack(s, sizeof s);
    Log("[probe] frame %ld RequestAutosave reason %d: returned %d, %lld saves made, %.1f ms; world time %.1f, last save was at %.1f and is at %.1f, shortest gap %.0f, was in a fight %d |%s", rig::g_frame, reason, returned,
        static_cast<long long>(saves), ms, WorldTime(), static_cast<double>(lastBefore), static_cast<double>(At<float>(autosave, 0xB4)), static_cast<double>(At<float>(autosave, 0x114)), At<uint8_t>(autosave, 0xB0), s);
}
void ProbePoll(void* autosave) { g_autosave = autosave; ++g_polls; }
void ProbeSave(int32_t bytes)
{
    char s[400]; Stack(s, sizeof s);
    Log("[probe] frame %ld SaveGameToMemory gave %.1f MB on thread %s |%s", rig::g_frame, bytes / 1e6, GetCurrentThreadId() == g_gameThread ? "game" : "other", s);
}

bool AskAutosave(void* autosave, uint8_t reason) { return reinterpret_cast<RequestFn>(g_sites.base + 0x61CFB70)(autosave, reason); }  // as the timer does
// Why the game's own check said no: its fields, in the order it reads them
void ProbeRefused(void* autosave)
{
    void* world = reinterpret_cast<WorldFn>(g_sites.base + 0x312A5A0)(autosave);
    void* saves = world ? reinterpret_cast<WorldFn>(g_sites.base + 0x59E58E0)(world) : nullptr;
    if (!saves) { Log("[probe] refused: no save subsystem"); return; }
    void* scenes = reinterpret_cast<WorldFn>(g_sites.base + 0x60FD760)(autosave);
    const double clock = reinterpret_cast<double (*)()>(g_sites.base + 0x151BB40)();
    Log("[probe] refused: writing %d %d %d, busy %d, off %d, loading %d %d, world ending %d, suppressed %d, load window %.1f s, world time %.1f, last save %.1f + %.0f, +B0 of 60FD760's object %d (else: dead, dialogue, height)",
        At<void*>(saves, 0x100) != nullptr, At<uint8_t>(saves, 0x110), At<uint8_t>(saves, 0x111), At<void*>(saves, 0x118) != nullptr, At<uint8_t>(saves, 0x368), At<uint8_t>(saves, 0x318), At<uint8_t>(saves, 0x369),
        At<uint8_t>(world, 0x18D) >> 3 & 1, *reinterpret_cast<int32_t*>(g_sites.base + 0xB136220), *reinterpret_cast<double*>(g_sites.base + 0xB136228) - clock, At<double>(world, 0x858),
        static_cast<double>(At<float>(autosave, 0xB4)), static_cast<double>(At<float>(autosave, 0x114)), scenes ? At<uint8_t>(scenes, 0xB0) : -1);
}

void ProbeMay(void* autosave)  // the game's own check, asked and explained
{
    const bool may = reinterpret_cast<bool (*)(void*, bool)>(g_sites.base + 0x61CB530)(autosave, false);
    Log("[probe] may the game autosave here: %s (autosaves on: %d, maps without: %d in the list)", may ? "YES" : "no", At<uint8_t>(autosave, 0xE8), At<int32_t>(autosave, 0x120));
    ProbeRefused(autosave);
}

// Once a frame, before the script's commands: the signals that could say "a menu is open", logged when one changes
void ProbeFrame(void* world, void* pc)
{
    if (world != g_world) { g_autosave = nullptr; g_polls = 0; }
    g_world = world; g_pc = pc;
    if (!world || !pc) return;
    static int64_t since;
    void* settings = reinterpret_cast<void* (*)(void*, bool, bool)>(g_sites.base + 0x31D46A0)(world, false, false);
    const int paused = reinterpret_cast<PausedFn>(g_sites.base + 0x2C06C00)(world), pauser = settings && At<void*>(settings, 0x4A8), cursor = At<uint8_t>(pc, 0x54C);
    const int now = paused | pauser << 1 | (cursor & 1) << 2;
    static int was = -1;
    if (now == was && TicksToMs(Now() - since) < 5000) return;
    const bool opened = now != was && now && !was;
    Log("[probe] frame %ld %s: paused %d, pauser %d, cursor byte %02X; world time %.2f, real %.2f, %d polls, camera %.1f %.1f", rig::g_frame, now == was ? "still" : "CHANGE", paused, pauser, cursor,
        At<double>(world, 0x858), TicksToMs(Now()) / 1000, g_polls, At<double>(pc, 0x320), At<double>(pc, 0x328));
    was = now; since = Now();
    if (opened && g_armed && g_autosave) { g_armed = false; At<float>(g_autosave, 0x114) = 0; reinterpret_cast<RequestFn>(g_sites.base + 0x61CFB70)(g_autosave, 0); }
}
void ProbeArm() { g_armed = true; }  // rig command "savewithmenu": one autosave in the first frame in which a menu is seen open

void InstallSaveProbe()
{
    uint8_t* m = FindCode("probe: milestone", 0x61D0040, "48 89 5C 24 18 48 89 74 24 20 55 48 8D 6C 24 A9 48 81 EC A0 00 00 00 48 8B F2 48 8B D9");
    uint8_t* q = FindCode("probe: quick save", 0x61D0560, "40 55 53 57 48 8D 6C 24 B9 48 81 EC D0 00 00 00 48 8B F9");
    if (m) g_milestone = reinterpret_cast<MilestoneFn>(Detour(m, 5, reinterpret_cast<void*>(&HookMilestone)));
    if (q) g_quick = reinterpret_cast<QuickFn>(Detour(q, 9, reinterpret_cast<void*>(&HookQuick)));
    Log("[probe] installed: milestone %d, quick %d", g_milestone != nullptr, g_quick != nullptr);
}
}  // namespace lpf
