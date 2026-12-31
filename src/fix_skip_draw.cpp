// An object waits for its shader instead of the frame (SkipDrawWhileCompiling).
// The game asks for pipelines ahead of time, but sometimes an object is drawn while its pipeline is still being made on another
// thread, and then the frame waits for it: seen as single frames of 31-160 ms. The engine has a switch for this case,
// r.SkipDrawOnPSOPrecaching (off in this game): a draw whose pipeline is still being made is left out, and tried again in the next frame.
// Read in the code of the mesh draws (38b1980: shared by the instanced and the plain ones, all passes) and of Nanite's material passes
// (3915ab0, 3915fd0, 3916930, 3929010). Not covered: a pipeline that nobody asked for ahead of time (it is made on the spot), and
// full-screen passes, compute shaders and ray tracing, which do not go through these functions.
#include "patch.h"
#include <string.h>

namespace lpf {
namespace {
constexpr const char* kSwitch = "r.SkipDrawOnPSOPrecaching";
void OnFrame()
{
    static LONG was = 0; static bool ours = false;
    const LONG on = g_cfg.skipDraw != 0;
    if (on == was) return;
    was = on;
    // Only from the value the game gives it, and back only if it is still ours: anything else, from Engine.ini say, stays.
    char now[16] = ""; void* c = FindCvar(kSwitch);
    if (!c || !CvarText(c, now, sizeof now)) { Log("[skip draw] %s does not exist in this game version", kSwitch); return; }
    if (on && !strcmp(now, "0")) ours = SetCvar(kSwitch, "1");
    else if (!on && ours) { if (!strcmp(now, "1")) SetCvar(kSwitch, "0"); ours = false; }
    else Log("[skip draw] %s is %s already", kSwitch, now);
}
}  // namespace

bool InstallSkipDrawFix()
{
    if (!AddFrameCallback(OnFrame)) return false;
    Log("[skip draw] installed: SkipDrawWhileCompiling %ld", g_cfg.skipDraw);
    return true;
}
}  // namespace lpf
