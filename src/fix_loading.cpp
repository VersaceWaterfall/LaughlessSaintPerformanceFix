// Finishing loaded packages a little at a time (LoadingInSteps).
// The game thread finishes what the loading threads have read: each object's own "I am loaded" work, and asking for its graphics
// pipelines. The game allows this 15 ms per frame (the engine's default is 5), so what arrives at once is finished at once: 6-8 ms
// in one frame, and nothing in the next.
// The fix allows 3 ms per frame, for at most four frames in a row. If there is still work after that, much is being loaded (after a
// jump, in a loading screen) and the game's own limit counts again, until a frame needs less than 3 ms. So nothing is finished more
// than four frames later than before. Limits the game raises itself, when the ground under the player is late, are never touched.
#include "patch.h"

namespace lpf {
namespace {
constexpr float kLimit = 0.003f;     // seconds
constexpr int kFrames = 4;
using TickFn = void (*)(float delta, bool full, float limit);
TickFn g_tick;

void Tick(float delta, bool full, float limit)
{
    static int row = 0;              // frames in a row that needed all of the small limit
    const bool small = g_cfg.loadingInSteps && !full && limit > kLimit && limit < 0.0155f && row < kFrames;
    const int64_t t0 = Now();
    g_tick(delta, full, small ? kLimit : limit);
    const double ms = TicksToMs(Now() - t0);
    row = ms < kLimit * 950 ? 0 : row < kFrames ? row + 1 : row;
#ifdef LPF_RIG
    static int64_t last = 0; static int frames = 0, shortened = 0, passed = 0; static double most = 0;
    if (ms > 1) ++frames;
    if (small && row) ++shortened;
    if (!small && ms > kLimit * 1000) ++passed;
    if (ms > most) most = ms;
    if (TicksToMs(t0 - last) > 5000) {
        if (frames) Log("[loading] LoadingInSteps %ld: %d frames with more than 1 ms, longest %.2f ms, %d ended by the small limit, %d longer ones let through", g_cfg.loadingInSteps, frames, most, shortened, passed);
        last = t0; frames = shortened = passed = 0; most = 0;
    }
#endif
}
}  // namespace

bool InstallLoadingFix()
{
    // In the engine's tick: limit = s.AsyncLoadingTimeLimit / 1000, full = s.AsyncLoadingUseFullTimeLimit.
    uint8_t* p = FindCode("loading tick", 0x2A60A4F, "F3 0F 10 15 ?? ?? ?? ?? 0F 28 C6 44 39 2D ?? ?? ?? ?? F3 0F 59 15 ?? ?? ?? ?? 0F 95 C2 E8 ?? ?? ?? ?? 48 8B 0D ?? ?? ?? ?? 0F 28 CE E8");
    if (!p) return false;
    g_tick = reinterpret_cast<TickFn>(Rip(p + 29, 1, 5));
    if (!RedirectCall(p + 29, reinterpret_cast<void*>(&Tick))) return false;
    Log("[loading] installed: LoadingInSteps %ld", g_cfg.loadingInSteps);
    return true;
}
}  // namespace lpf
