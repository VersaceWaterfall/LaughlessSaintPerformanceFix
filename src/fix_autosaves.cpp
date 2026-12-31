// AutosaveMode: WHEN the game makes its automatic saves. The save itself is the game's own, untouched: this file only decides at
// which moment the game's own request function is called, or that it is not called.
//
// The game saves 5 minutes after the last save, when a fight ends and after dialogue, also in the middle of a ride: one frame of
// 25-70 ms. In mode 1 a request the game would grant waits until the player stands still and does not turn the camera, or has just
// left the game's window; after AutosaveMaxWaitSec it is made in any case, also in a fight, as the game does. In mode 2 these requests are dropped. The safety net
// makes one save when the window is left and the last save is more than two minutes old.
//
// A save is only made in a state in which the game itself saves: the world's clock runs, no menu is open, the player has control
// and the camera, and the game's own check allows it (it knows dialogue, death, loading, the 30 s since the last save, a save that
// is still being written, and the maps without autosaves: main menu, character creator, intro). That check does not ask about a
// fight; only the time limit saves during one. Menus stop the world's clock, and with it the game's own autosaves: AutosaveInMenus is off by default.
//
// Never touched: saves at level changes, manual saves, quick saves, co-op saves, those a script of the game asks for, and those
// of the story. A request ends with the world it was made in; the game saves by itself before it leaves a world.
#include "patch.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

namespace lpf {
#ifdef LPF_RIG
void ProbeRequest(void* autosave, uint8_t reason, bool returned, int64_t saves, float lastBefore, double ms);
void ProbePoll(void* autosave);
void ProbeRefused(void* autosave);
#endif
namespace {
using RequestFn = bool (*)(void* autosave, uint8_t reason);
using PollFn = void (*)(void* autosave);
using GateFn = bool (*)(void* autosave, bool manual);         // may the game save now?
using WorldFn = void* (*)(void* object);
using ControllersFn = void (*)(void* world, void* iterator);  // UWorld::GetPlayerControllerIterator
using WeakSetFn = void (*)(uint64_t* weak, void** object);
using WeakGetFn = void* (*)(const void* weak);                // nullptr once the object is gone
using ClassFn = void* (*)(bool);
using NameFn = void* (*)(const void* name, void* text);
using PumpFn = void (*)(bool fromMainLoop);
using SettingsFn = void* (*)(void* world, bool streamed, bool checked);  // UWorld::GetWorldSettings
constexpr uint8_t kTimer = 0, kFight = 1, kDialogue = 2;      // 3 and up are never held
constexpr double kStillMs = 1000, kFocusMs = 2000, kRefusedMs = 250, kFailedMs = 30000, kNetAge = 120;

RequestFn g_requestOrig; PollFn g_pollOrig; GateFn g_gate; WorldFn g_getWorld; ControllersFn g_controllers;
WeakSetFn g_weakSet; WeakGetFn g_weakGet; SettingsFn g_worldSettings; PumpFn g_pump;
ClassFn g_pawnClass; NameFn g_nameText;

uint64_t g_autosave;  // weak: the autosave subsystem of the current world, as last seen
struct Held {
    bool on, net;         // net: from the safety net, given up when its moment is over
    bool told;            // the log has the refusal
    uint8_t reason;
    uint64_t autosave;    // weak: the subsystem that was asked
    int64_t since, nextTry;
    double worldTime;
} g_held;                 // one at most
struct {
    void* world;
    double x, y, z, pitch, yaw, worldTime;
    int64_t frame, stillSince, playsSince, focusLost;
    int stopped, menu;    // frames in a row
    bool paused, focus, scene;  // scene: the player does not have the controls or the camera
    void *pawnClass, *targetClass; bool noInput;  // for the log
} g_seen;

int64_t MsToTicks(double ms) { LARGE_INTEGER f; QueryPerformanceFrequency(&f); return static_cast<int64_t>(ms * static_cast<double>(f.QuadPart) / 1000); }

LONG Mode()
{
    const LONG m = g_cfg.autosaveMode;
    return m == 0 || m == 2 ? m : 1;
}
double WorldTime(void* world) { return At<double>(world, 0x858); }
double LastSave(void* autosave) { return static_cast<double>(At<float>(autosave, 0xB4)); }  // world time; 0 = none since the world was loaded

void* Controller(void* world)
{
    struct { struct { void* data; int32_t num, max; }* list; int32_t at, pad; } it = {};
    g_controllers(world, &it);
    return it.list && it.at >= 0 && it.at < it.list->num ? g_weakGet(static_cast<uint8_t*>(it.list->data) + it.at * 8) : nullptr;
}
bool WindowInFront()
{
#ifdef LPF_RIG
    if (g_cfg.testUnfocused) return g_cfg.testUnfocused == 2;
#endif
    DWORD pid = 0;
    if (HWND w = GetForegroundWindow()) GetWindowThreadProcessId(w, &pid);
    return pid == GetCurrentProcessId();
}
bool Request(void* autosave, uint8_t reason)
{
#ifdef LPF_RIG
    if (g_cfg.testFail) { g_cfg.testFail = 0; return false; }  // as if the game had started no save
    const int64_t saves = g_stats.saves, t0 = Now(); const float last = At<float>(autosave, 0xB4);
    const bool r = g_requestOrig(autosave, reason);
    ProbeRequest(autosave, reason, r, g_stats.saves - saves, last, TicksToMs(Now() - t0));
    return r;
#else
    return g_requestOrig(autosave, reason);
#endif
}

// Is the game's script the caller? Its way in stores the answer: mov rbx,[rsp+30h]; mov rsi,[rsp+40h]; mov [rdi],al
bool FromScript(const void* caller) { return !memcmp(caller, "\x48\x8B\x5C\x24\x30\x48\x8B\x74\x24\x40\x88\x07", 12); }

bool HookRequest(void* autosave, uint8_t reason)
{
    if (GetCurrentThreadId() != g_gameThread || FromScript(__builtin_return_address(0))) return g_requestOrig(autosave, reason);
    g_weakSet(&g_autosave, &autosave);
    if (reason > kDialogue || !At<uint8_t>(autosave, 0xE8)) return Request(autosave, reason);  // +E8: autosaves are on in the game's own settings
    const bool wanted = reason == kTimer ? g_cfg.autosaveTimer : reason == kFight ? g_cfg.autosaveFight : g_cfg.autosaveDialogue;
    const LONG mode = Mode();
    if (wanted && mode == 0) return Request(autosave, reason);
    void* world = g_getWorld(autosave);
    if (!wanted || mode == 2) { Log("[autosave] left out (reason %d)", reason); return false; }
#ifdef LPF_RIG
    if (world && !g_gate(autosave, false)) ProbeRefused(autosave);
#endif
    if (!world || !g_gate(autosave, false)) return Request(autosave, reason);  // the game refuses it by itself: never more saves than without the fix
    if (!g_held.on || g_held.net || g_held.autosave != g_autosave) {
        g_held = {true, false, false, reason, g_autosave, Now(), 0, WorldTime(world)};
        Log("[autosave] waits for a hidden moment (reason %d)", reason);
    }
    return false;  // what the game returns for these as well
}
void HookPoll(void* autosave)
{
    if (GetCurrentThreadId() == g_gameThread) g_weakSet(&g_autosave, &autosave);
#ifdef LPF_RIG
    ProbePoll(autosave);
#endif
    g_pollOrig(autosave);
}

void* ClassOf(void* object) { return object ? At<void*>(object, 0x10) : nullptr; }
// The game's own type check: a class knows its bases, +30, and how many, +38
bool IsPawn(void* actor)
{
    void* pawn = g_pawnClass(false);
    void* cls = ClassOf(actor);
    if (!cls || !pawn) return false;
    const int32_t depth = At<int32_t>(pawn, 0x38);
    return depth <= At<int32_t>(cls, 0x38) && At<void**>(cls, 0x30)[depth] == static_cast<uint8_t*>(pawn) + 0x30;
}
void ClassName(void* cls, char* out, int cap)
{
    struct { wchar_t* data; int32_t num, max; } s = {};
    out[0] = 0;
    if (cls) g_nameText(static_cast<uint8_t*>(cls) + 0x18, &s);
    if (s.data && s.num > 1) out[WideCharToMultiByte(CP_UTF8, 0, s.data, s.num - 1, out, cap - 1, nullptr, nullptr)] = 0;
    if (s.data) reinterpret_cast<void (*)(void*)>(g_sites.free)(s.data);
    if (!out[0]) snprintf(out, static_cast<size_t>(cap), "nothing");
}
// Who the player moves and what the camera looks at when a waiting save is decided on: each combination once a session.
void NoteView(const char* what)
{
    static struct { void *pawn, *target; bool noInput, scene; } seen[8]; static int n;
    for (int i = 0; i < n; ++i)
        if (seen[i].pawn == g_seen.pawnClass && seen[i].target == g_seen.targetClass && seen[i].noInput == g_seen.noInput && seen[i].scene == g_seen.scene) return;
    if (n == 8) return;
    seen[n++] = {g_seen.pawnClass, g_seen.targetClass, g_seen.noInput, g_seen.scene};
    char pawn[96], target[96]; ClassName(g_seen.pawnClass, pawn, sizeof pawn); ClassName(g_seen.targetClass, target, sizeof target);
    Log("[autosave] %s: the player moves %s, the camera is on %s%s", what, pawn, target, g_seen.noInput ? ", move input is off" : "");
}

// What the player sees, once a frame. Returns true in the frame in which the game's window was left (or, with AutosaveInMenus, the game was paused).
bool Look(void* world, int64_t now)
{
    if (g_seen.world != world) { const bool focus = g_seen.focus; g_seen = {}; g_seen.world = world; g_seen.focus = focus; g_seen.frame = g_seen.stillSince = g_seen.playsSince = now; g_seen.worldTime = WorldTime(world); }
    const double time = WorldTime(world), real = TicksToMs(now - g_seen.frame) / 1000;
    // The map and the inventory stop the world's clock without pausing the game.
    g_seen.stopped = real > 0 && time - g_seen.worldTime < real * 0.05 ? g_seen.stopped + 1 : 0;
    g_seen.worldTime = time; g_seen.frame = now;

    void* pc = Controller(world);
    void* pawn = pc ? At<void*>(pc, 0x2E8) : nullptr;
    void* root = pawn ? At<void*>(pawn, 0x1B8) : nullptr;
    const bool cursor = pc && At<uint8_t>(pc, 0x54C) & 1;  // bShowMouseCursor
    g_seen.menu = cursor || g_seen.stopped >= 2 ? g_seen.menu + 1 : 0;
    // AController::IgnoreMoveInput; the camera's next or current view target
    void* camera = pc ? At<void*>(pc, 0x360) : nullptr;
    void* target = camera ? At<void*>(camera, 0xC70) : nullptr;
    if (camera && !target) target = At<void*>(camera, 0x340);
    // On foot the camera is on the player's own pawn. A rider sits on a pawn: possessed or not, the camera is then on the one or
    // the other. In a film it is on a camera actor, which is no pawn.
    g_seen.noInput = pc && At<uint8_t>(pc, 0x339);
    g_seen.scene = !pawn || g_seen.noInput || !(target == pawn || IsPawn(target));
    g_seen.pawnClass = ClassOf(pawn); g_seen.targetClass = ClassOf(target);
    void* settings = g_worldSettings(world, false, false);
    const bool paused = settings && At<void*>(settings, 0x4A8), focus = WindowInFront();
    if (g_seen.menu || g_seen.stopped || paused || g_seen.scene) g_seen.playsSince = now;  // a second of standing after it, not the frame in which it closes
    if (!root) g_seen.stillSince = now;
    else {
        const double x = At<double>(root, 0x210), y = At<double>(root, 0x218), z = At<double>(root, 0x220), pitch = At<double>(pc, 0x320), yaw = At<double>(pc, 0x328);
        // Compared with where it stood when the time began, so that slow movement counts as well.
        if (fabs(x - g_seen.x) + fabs(y - g_seen.y) + fabs(z - g_seen.z) > 10 || fabs(pitch - g_seen.pitch) + fabs(yaw - g_seen.yaw) > 0.3) {
            g_seen.x = x; g_seen.y = y; g_seen.z = z; g_seen.pitch = pitch; g_seen.yaw = yaw; g_seen.stillSince = now;
        }
    }
    const bool edge = (g_cfg.autosaveInMenus && paused && !g_seen.paused) || (!focus && g_seen.focus);
    if (!focus && g_seen.focus) g_seen.focusLost = now;
    if (focus) g_seen.focusLost = 0;
    g_seen.paused = paused; g_seen.focus = focus;
    return edge;
}

void OnFrame()
{
    const LONG mode = Mode();
    if ((!mode && !g_held.on) || !g_autosave || !g_requestOrig) return;
    void* autosave = g_weakGet(&g_autosave);
    void* world = autosave ? g_getWorld(autosave) : nullptr;
    if (g_held.on && (!world || g_held.autosave != g_autosave)) {
        Log("[autosave] no longer waits: its world has ended (%.0f s)", TicksToMs(Now() - g_held.since) / 1000);
        g_held = {};
    }
    if (!world) { g_seen.world = nullptr; g_autosave = 0; return; }
    const int64_t now = Now();
    const bool edge = Look(world, now), menus = g_cfg.autosaveInMenus != 0;
    const double lastSave = LastSave(autosave);
    if (g_held.on && !g_held.net && (mode == 2 || lastSave > g_held.worldTime + 3)) {
        Log("[autosave] no longer waits: %s", mode == 2 ? "AutosaveMode is 2" : "another save was made");
        g_held = {};
    }
    double netAge = kNetAge;
#ifdef LPF_RIG
    netAge = g_cfg.testNetAge;
#endif
    if (edge && mode && !g_held.on && g_cfg.autosaveNet && At<uint8_t>(autosave, 0xE8) && WorldTime(world) - lastSave > netAge)
        g_held = {true, true, false, kTimer, g_autosave, now, 0, WorldTime(world)};
    if (!g_held.on) return;

    // In the two frames after the one in which the map came up the render thread is busy with it for 50 ms and more: a save beside
    // that adds least (measured: 0 frames later 29 ms, 1 frame 12 ms, 2 frames 7 ms).
    LONG delay = 2;
#ifdef LPF_RIG
    delay = g_cfg.testMenuDelay;
#endif
    const bool menu = menus && g_seen.menu > delay, left = g_seen.focusLost && TicksToMs(now - g_seen.focusLost) < kFocusMs;
    if (g_held.net && !left && !(menus && g_seen.paused)) {
        Log("[autosave] safety net: no save, the game or the moment did not allow one");
        g_held = {};
        return;
    }
    if (now < g_held.nextTry && !(menu && g_seen.menu == delay + 1)) return;
    bool fight = At<uint8_t>(autosave, 0xB0);  // the fight music plays, as the game's own look every 1.5 s saw it
#ifdef LPF_RIG
    fight = fight || g_cfg.testFight;
#endif
    const bool runs = !g_seen.menu && !g_seen.stopped && !g_seen.paused, plays = runs && !g_seen.scene;  // the player has the controls
    const bool stands = TicksToMs(now - g_seen.stillSince) >= kStillMs, still = stands && TicksToMs(now - g_seen.playsSince) >= kStillMs;
    if (runs && stands && g_seen.scene) NoteView("the player stands still, but this is no moment to save");
    const LONG limit = g_cfg.autosaveMaxWait;
    const bool late = limit > 0 && TicksToMs(now - g_held.since) > limit * 1000.0;
    // The game's timer saves during fights too, so the time limit does; the other moments wait for the end of the fight.
    const char* why = menu && !fight ? "a menu is open" : plays && left && !fight ? "the window was left" : g_held.net ? nullptr
                    : plays && still && !fight ? "the player stands still" : runs && late ? "the time limit" : runs && !mode ? "AutosaveMode is 0" : nullptr;
    if (!why) return;
    NoteView(why);
    if (!g_gate(autosave, false)) {
        if (!g_held.told) {
            Log("[autosave] the game does not allow a save now (%s): kept", why);
#ifdef LPF_RIG
            ProbeRefused(autosave);
#endif
        }
        g_held.told = true;
        g_held.nextTry = now + MsToTicks(kRefusedMs);
        return;
    }
    Request(autosave, g_held.reason);  // its return value is false even when it has saved
    // A save has started if the game's check now refuses another one because of it, or it has finished already.
    const bool started = LastSave(autosave) != lastSave || !g_gate(autosave, false);
    Log("[autosave] %s after %.1f s, %.0f ms: %s%s", g_held.net ? "safety net" : "made", TicksToMs(now - g_held.since) / 1000, TicksToMs(Now() - now), why,
        started ? "" : "; NO SAVE WAS STARTED, asked for again in 30 s");
    if (started) g_held = {};
    else g_held.nextTry = now + MsToTicks(kFailedMs);
}

// The main loop's own call for the window's messages, once a frame between two frames. (The engine also looks for messages inside
// a frame and while a film plays; nothing may be saved there.)
void HookPump(bool fromMainLoop)
{
    if (GetCurrentThreadId() == g_gameThread) OnFrame();
    g_pump(fromMainLoop);
}
}  // namespace

bool InstallAutosaveFix()
{
    uint8_t* request = FindCode("RequestAutosave", 0x61CFB70, "40 55 57 41 57 48 8D 6C 24 B9 48 81 EC F0 00 00 00 80 B9 E8 00 00 00 00 44 0F B6 FA 48 8B F9 0F 84");
    uint8_t* poll = FindCode("autosave: end of a fight", 0x61CF430, "40 53 48 83 EC 20 48 8B D9 E8 ?? ?? ?? ?? 48 85 C0 74 68 48 8B 88 28 02 00 00 48 85 C9 74 5C E8");
    uint8_t* gate = FindCode("autosave: may the game save", 0x61CFBB4, "41 80 FF 04 48 8B CF 0F 94 C2 E8 ?? ?? ?? ?? 84 C0 0F 84");
    // The world's time +858 is noted as the time of the last save, +B4
    uint8_t* last = FindCode("autosave: last save", 0x61CD498, "F2 0F 10 80 58 08 00 00 66 0F 5A C0 F3 0F 11 87 B4 00 00 00");
    // The game's own check before an autosave: walks the player controllers, pawn +2E8, root component +1B8, place at +210
    uint8_t* walk = FindCode("autosave: players", 0x61CB786, "48 8D 54 24 38 48 8B CD 45 32 F6 40 32 F6 E8 ?? ?? ?? ?? 8B 44 24 40 F2 0F 10 35 ?? ?? ?? ?? 85 C0 0F 88 ?? ?? ?? ?? "
        "48 8B 54 24 38 3B 42 08 0F 8D ?? ?? ?? ?? 48 63 C8 48 8B 02 48 8D 0C C8 E8 ?? ?? ?? ?? 48 8B D8 48 85 C0");
    uint8_t* pawn = FindCode("autosave: pawn", 0x61CB7E0, "0F B6 0D ?? ?? ?? ?? 48 8B B8 E8 02 00 00 84 C9 74 18 48 85 FF 0F 84");
    uint8_t* root = FindCode("autosave: place", 0x61CFF3A, "48 8B 83 B8 01 00 00 48 85 C0 74 10 0F 10 90 10 02 00 00 0F 10 80 20 02 00 00 EB 0F "
        "0F 10 15 ?? ?? ?? ?? F2 0F 10 05 ?? ?? ?? ?? 0F 28 DA F2 0F 11 44 24 20 66 0F 15 DA 48 8D 15");
    uint8_t* weak = FindCode("autosave: weak pointer", 0x61CFD14, "48 8D 55 77 48 8D 4D 67 E8 ?? ?? ?? ?? 4C 63 75 CF 48 8B 45 67");
    // UWorld::IsPaused: the world settings' PauserPlayerState, +4A8
    uint8_t* paused = FindCode("UWorld::IsPaused", 0x2C06C06, "45 33 C0 33 D2 48 8B D9 E8 ?? ?? ?? ?? 48 85 C0 74 1C 48 83 B8 A8 04 00 00 00 74 12 F2 0F 10 83 80 08 00 00");
    uint8_t* cursor = FindCode("ShouldShowMouseCursor", 0x2E9D6C0, "0F B6 81 4C 05 00 00 24 01 C3");
    uint8_t* turn = FindCode("GetControlRotation", 0x294D420, "0F 10 81 20 03 00 00 48 8B C2 F2 0F 10 89 30 03 00 00 0F 11 02");
    uint8_t* ignored = FindCode("IsMoveInputIgnored", 0x29582E0, "80 B9 39 03 00 00 00 0F 97 C0 C3");
    // APlayerController::GetViewTarget: the camera manager +360, its pending target +C70, its target +340
    uint8_t* camera = FindCode("GetViewTarget", 0x2E8995A, "48 8B 99 60 03 00 00 48 8B F9 48 85 DB 74 59 48 83 BB 70 0C 00 00 00");
    uint8_t* target = FindCode("GetViewTarget: target", 0x2E8999C, "48 8B 93 A8 02 00 00 48 8D 8B 40 03 00 00 E8 ?? ?? ?? ?? 48 8B 83 40 03 00 00 4C 8B 74 24 38");
    // "Is this a pawn", as the engine asks it: class +10 of an object, bases +30 and their number +38 of a class
    uint8_t* isPawn = FindCode("is it a pawn", 0x25F75B2, "0F 84 83 00 00 00 33 C9 E8 ?? ?? ?? ?? 48 8B 53 10 4C 8D 40 30 48 63 40 38 3B 42 38 7F 24 48 8B C8 48 8B 42 30 4C 39 04 C8 75 17");
    uint8_t* name = FindCode("FName::ToString", 0x1465360, "48 89 5C 24 10 48 89 74 24 18 57 48 83 EC 30 83 79 04 00 48 8B FA 8B 19 48 8B F1 75 66 80 3D ?? ?? ?? ?? 00 74 09 4C 8D 05");
    // The way in from the game's scripts: FromScript knows it by the bytes after its call
    uint8_t* script = FindCode("RequestAutosave: scripts", 0x5DD024E, "0F B6 54 24 38 48 85 C0 0F 95 C1 48 03 C8 48 89 4B 20 48 8B CE E8 ?? ?? ?? ?? 48 8B 5C 24 30 48 8B 74 24 40 88 07");
    uint8_t* pump = FindCode("FEngineLoop::Tick: messages", 0x46B856E, "48 8B 4C 24 60 E8 ?? ?? ?? ?? B1 01 E8 ?? ?? ?? ?? 8B 15");
    if (!request || !poll || !gate || !last || !walk || !pawn || !root || !weak || !paused || !cursor || !turn || !ignored || !camera || !target || !isPawn || !name || !script || !pump) return false;
    if (Rip(script + 21, 1, 5) != request) { Log("[scan] RequestAutosave: scripts call something else"); return false; }
    g_gate = reinterpret_cast<GateFn>(Rip(gate + 10, 1, 5));
    g_getWorld = reinterpret_cast<WorldFn>(Rip(poll + 9, 1, 5));
    g_controllers = reinterpret_cast<ControllersFn>(Rip(walk + 14, 1, 5));
    g_weakGet = reinterpret_cast<WeakGetFn>(Rip(walk + 63, 1, 5));
    g_weakSet = reinterpret_cast<WeakSetFn>(Rip(weak + 8, 1, 5));
    g_worldSettings = reinterpret_cast<SettingsFn>(Rip(paused + 8, 1, 5));
    g_pawnClass = reinterpret_cast<ClassFn>(Rip(isPawn + 8, 1, 5));
    g_nameText = reinterpret_cast<NameFn>(name);
    g_pump = reinterpret_cast<PumpFn>(Rip(pump + 12, 1, 5));
    if (!RedirectCall(pump + 12, reinterpret_cast<void*>(&HookPump))) return false;
    g_pollOrig = reinterpret_cast<PollFn>(Detour(poll, 6, reinterpret_cast<void*>(&HookPoll)));
    if (g_pollOrig) g_requestOrig = reinterpret_cast<RequestFn>(Detour(request, 5, reinterpret_cast<void*>(&HookRequest)));
    if (!g_requestOrig) { g_autosave = 0; return false; }
    return true;
}
}  // namespace lpf
