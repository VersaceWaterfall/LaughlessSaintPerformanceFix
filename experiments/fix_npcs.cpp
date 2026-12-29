// NPCs come one step at a time (SpreadNPCs).
// Near a town the game puts up to two waiting NPC spawners to work in every frame. Each new character costs the game thread
// twice: 3-5 ms for the actor itself, then 4-6 ms for its body, clothes and first pose, as soon as its data is there. With the
// data already in memory that is the same or the next frame, so several of these pieces pile up in one frame (10-20 ms), for
// several frames in a row.
// The fix lets one spawner work, then leaves three frames for the pieces that follow from it, then the next one. While the
// spawner works, "your data is there" messages are set to arrive one frame later than usual, so the body comes in the frame
// after the actor instead of the same one. The queue stays the game's own (nearest first, checked again before each spawn),
// so the same NPCs appear, the last ones of a town up to about 0.4 s later.
#include "patch.h"

namespace lpf {
namespace {
using QueueFn = void (*)(uint8_t* manager);
QueueFn g_run;
volatile LONG* g_delay;  // s.StreamableDelegateDelayFrames, read once when such a message is put in line
constexpr const char* kPerFrame = "hf.PerfManager.MaxSpawnsPerFrame";

void SpawnQueue(uint8_t* manager)
{
    static int rest = 0; static LONG was = 0;
    const LONG on = g_cfg.spreadNpcs;
    if (on != was) { was = on; rest = 0; SetCvar(kPerFrame, on ? "1" : "2"); }
    const int32_t waiting = At<int32_t>(manager, 0xF0);
    if (on && rest > 0) { --rest; return; }
    const LONG delay = *g_delay;
    if (on && waiting) *g_delay = delay + 1;
    g_run(manager);
    if (on && waiting) *g_delay = delay;
    // Many at once (after a jump across the map): one in every frame, so that nobody comes late.
    if (At<int32_t>(manager, 0xF0) < waiting) rest = waiting > 12 ? 0 : 3;
}
}  // namespace

bool InstallNpcFix()
{
    // The performance manager's tick, once per frame, and the start of the queue function it calls: nothing to do while the count at +F0h is 0.
    uint8_t* tick = FindCode("NPC manager tick", 0x6128AF0, "48 89 5C 24 08 57 48 83 EC 30 80 79 70 00 48 8B D9 0F 29 74 24 20 0F 28 F1 74 4B 48 83 C1 C8 E8 ?? ?? ?? ?? 48 8D 4B C8 E8 ?? ?? ?? ??");
    uint8_t* queue = FindCode("NPC spawn queue", 0x6115240, "40 57 48 83 EC 50 83 B9 F0 00 00 00 00 48 8B F9 0F 84");
    uint8_t* message = FindCode("message delay", 0x30DA166, "48 89 5E 48 8B 05 ?? ?? ?? ?? 89 46 50 E8");
    if (!tick || !queue || !message || Rip(tick + 40, 1, 5) != queue) return false;
    g_delay = reinterpret_cast<volatile LONG*>(Rip(message + 4, 2, 6));
    g_run = reinterpret_cast<QueueFn>(queue);
    return RedirectCall(tick + 40, reinterpret_cast<void*>(&SpawnQueue));
}
}  // namespace lpf
