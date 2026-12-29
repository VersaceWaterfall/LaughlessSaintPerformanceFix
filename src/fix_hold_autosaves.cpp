// HoldAutosaves (off by default, because it changes when the game saves): no automatic save while the player is moving fast.
//
// The game saves every 5 minutes, when a fight ends and after dialogue, also in the middle of a ride. With this on, such a request
// waits until the player has slowed down, at most 60 s; then the game's own request runs, with all its own conditions. Level changes,
// manual and quick saves and co-op saves are never held. If the game ends while a request waits, that save has not been made.
//
// Both hooks are on the game's autosave subsystem: the request itself, and its check for the end of a fight, which it runs
// every 1.5 s. Everything happens inside that check, so a request never outlives the world it was made in.
#include "patch.h"
#include <math.h>

namespace lpf {
namespace {
using RequestFn = bool (*)(void* autosave, uint8_t reason);
using PollFn = void (*)(void* autosave);
using WorldFn = void* (*)(void* object);
using ControllersFn = void (*)(void* world, void* iterator);  // UWorld::GetPlayerControllerIterator
using WeakFn = void* (*)(void* weak);
constexpr uint8_t kPeriodic = 0, kDialogue = 2;               // 1: a fight ended; 3 and up are never held
constexpr double kFast = 400, kSlow = 250, kLongestMs = 60000;  // cm/s: running is about 500, a mount 850

RequestFn g_requestOrig; PollFn g_pollOrig; WorldFn g_getWorld; ControllersFn g_controllers; WeakFn g_weakGet;
struct { void* autosave; void* world; double x, y; int64_t when; double speed; } g_seen;
struct { void* autosave; void* world; uint8_t reason; int64_t since; } g_held;

bool PlayerAt(void* world, double& x, double& y)
{
    struct { struct { void* data; int32_t num, max; }* list; int32_t at, pad; } it = {};
    g_controllers(world, &it);
    if (!it.list || it.at < 0 || it.at >= it.list->num) return false;
    void* controller = g_weakGet(static_cast<uint8_t*>(it.list->data) + it.at * 8);
    void* pawn = controller ? At<void*>(controller, 0x2E8) : nullptr;
    void* root = pawn ? At<void*>(pawn, 0x1B8) : nullptr;
    if (!root) return false;
    x = At<double>(root, 0x210); y = At<double>(root, 0x218);
    return true;
}
void Look(void* autosave, void* world)
{
    double x = 0, y = 0;
    const int64_t now = Now();
    const bool there = world && PlayerAt(world, x, y);
    const double ms = TicksToMs(now - g_seen.when), way = sqrt((x - g_seen.x) * (x - g_seen.x) + (y - g_seen.y) * (y - g_seen.y));
    const bool known = there && g_seen.autosave == autosave && g_seen.world == world && ms > 50 && ms < 5000;
    double speed = known ? way / ms * 1000 : 0;
    if (speed > 10000) speed = 0;  // a teleport
    g_seen = {autosave, world, x, y, now, speed};
}
bool HookRequest(void* autosave, uint8_t reason)
{
    if (GetCurrentThreadId() != g_gameThread) return g_requestOrig(autosave, reason);
    if (g_cfg.holdAutosaves && reason >= kPeriodic && reason <= kDialogue && g_seen.autosave == autosave && g_seen.world == g_getWorld(autosave) && g_seen.speed > kFast) {
        if (!g_held.autosave) { g_held = {autosave, g_seen.world, reason, Now()}; Log("[autosave] held while the player moves (%.0f cm/s, reason %d)", g_seen.speed, reason); }
        return false;
    }
    g_held = {};  // a save is asked for now: it replaces a waiting one
    return g_requestOrig(autosave, reason);
}
void HookPoll(void* autosave)
{
    void* world = g_getWorld(autosave);
    if (GetCurrentThreadId() == g_gameThread && (g_cfg.holdAutosaves || g_held.autosave)) {
        Look(autosave, world);
        if (g_held.autosave && (g_held.autosave != autosave || g_held.world != world)) g_held = {};
        const double waited = TicksToMs(Now() - g_held.since);
        if (g_held.autosave && (!g_cfg.holdAutosaves || g_seen.speed < kSlow || waited > kLongestMs)) {
            const uint8_t reason = g_held.reason;
            g_held = {};
            const int64_t saves = g_stats.saves;
            g_requestOrig(autosave, reason);  // its return value is false even when it has saved
            Log("[autosave] asked for again after waiting %.0f s: %s", waited / 1000, g_stats.saves != saves ? "saved" : "the game did not save now");
        }
    }
    g_pollOrig(autosave);
}
}  // namespace

bool InstallHoldAutosaves()
{
    uint8_t* request = FindCode("RequestAutosave", 0x61CFB70, "40 55 57 41 57 48 8D 6C 24 B9 48 81 EC F0 00 00 00 80 B9 E8 00 00 00 00 44 0F B6 FA 48 8B F9 0F 84");
    uint8_t* poll = FindCode("autosave: end of a fight", 0x61CF430, "40 53 48 83 EC 20 48 8B D9 E8 ?? ?? ?? ?? 48 85 C0 74 68 48 8B 88 28 02 00 00 48 85 C9 74 5C E8");
    // The game's own check before an autosave: walks the player controllers, pawn +2E8, root component +1B8, height at +220
    uint8_t* walk = FindCode("autosave: players", 0x61CB786, "48 8D 54 24 38 48 8B CD 45 32 F6 40 32 F6 E8 ?? ?? ?? ?? 8B 44 24 40 F2 0F 10 35 ?? ?? ?? ?? 85 C0 0F 88 ?? ?? ?? ?? "
        "48 8B 54 24 38 3B 42 08 0F 8D ?? ?? ?? ?? 48 63 C8 48 8B 02 48 8D 0C C8 E8 ?? ?? ?? ?? 48 8B D8 48 85 C0");
    uint8_t* pawn = FindCode("autosave: pawn", 0x61CB7E0, "0F B6 0D ?? ?? ?? ?? 48 8B B8 E8 02 00 00");
    uint8_t* root = FindCode("autosave: place", 0x61CB813, "48 8B 87 B8 01 00 00 48 85 C0 74 1F 0F 10 80 20 02 00 00 F2 0F 11 44 24 58");
    if (!request || !poll || !walk || !pawn || !root) return false;
    g_getWorld = reinterpret_cast<WorldFn>(Rip(poll + 9, 1, 5));
    g_controllers = reinterpret_cast<ControllersFn>(Rip(walk + 14, 1, 5));
    g_weakGet = reinterpret_cast<WeakFn>(Rip(walk + 63, 1, 5));
    g_requestOrig = reinterpret_cast<RequestFn>(Detour(request, 5, reinterpret_cast<void*>(&HookRequest)));
    if (g_requestOrig) g_pollOrig = reinterpret_cast<PollFn>(Detour(poll, 6, reinterpret_cast<void*>(&HookPoll)));
    if (!g_pollOrig) { g_cfg.holdAutosaves = 0; return false; }
    return true;
}
}  // namespace lpf
