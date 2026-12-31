// The test rig: runs a small script inside the game (load a save, fly a route, change console variables) and records every
// frame. Built only by tests/rig/build.sh, together with the fix; never part of the released version.dll. See HOWTO.md.
// Environment: LPF_SCRIPT = script file, LPF_OUT = output folder (set by run.ps1).
#include "rig.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
namespace lpf { int CollisionWaiting(); int CollisionBiggest(double*, double*); void CollisionStats(); void* CollisionWaitingComponent(); void GatherReport(); int AreaActorsLeft(); void ProbeFrame(void* world, void* pc); void ProbeArm(); void LightStats(const char*); void ProbeMay(void* autosave); bool AskAutosave(void* autosave, uint8_t reason); void EndActorAsLeaving(void* actor); void* FishZoneWaiting(int* left); }
bool LightsScale(float factor, bool first); bool LightsFace(double& yaw, double& pitch);
using namespace ue;

namespace rig {
char g_out[MAX_PATH];
volatile LONG g_frame = 0;
namespace {
using PeekFn = BOOL(WINAPI*)(LPMSG, HWND, UINT, UINT, UINT);
PeekFn g_next;

// ---- the script ----
struct Line { char cmd[24]; char arg[1000]; };
Line g_lines[4000]; int g_count = 0, g_at = 0;
int g_stopAt = 0;
int64_t g_lineStart = 0; int g_step = 0;   // per line: when it began, how far it is
bool Parse(char* t, Line& l)
{
    if (char* c = strchr(t, '#')) *c = 0;
    l = {};
    char* p = t; while (*p == ' ' || *p == '\t') ++p;
    int n = 0; while (*p && !strchr(" \t\r\n", *p) && n < 23) l.cmd[n++] = *p++;
    while (*p == ' ' || *p == '\t') ++p;
    size_t e = strlen(p); while (e && strchr(" \t\r\n", p[e - 1])) p[--e] = 0;
    snprintf(l.arg, sizeof l.arg, "%s", p);
    return n > 0;
}
void ReadScript()
{
    char path[MAX_PATH];
    if (!GetEnvironmentVariableA("LPF_SCRIPT", path, sizeof path)) { Log("[rig] LPF_SCRIPT is not set: nothing to do"); return; }
    FILE* f = fopen(path, "rb");
    if (!f) { Log("[rig] cannot open %s", path); return; }
    char t[1100];
    while (g_count < 4000 && fgets(t, sizeof t, f)) if (Parse(t, g_lines[g_count])) ++g_count;
    fclose(f);
    Log("[rig] script %s: %d commands", path, g_count);
}

// ---- the game's objects ----
struct Game { Object *viewport, *world, *instance, *player, *controller, *pawn; };
Game g_game;
Object* g_engine;
int g_worlds = 0;  // counts world changes: a new world can sit at the address of an old one
int FastProp(Object* o, const char* name, int& cache) { if (cache < 0) cache = Property(ClassOf(o), name); return cache; }
void FindGame()
{
    static int oView = -1, oWorld = -1, oInst = -1, oPlayers = -1, oCtl = -1, oPawn = -1;
    g_game = {};
    if (!g_engine) {
        for (int i = 0, n = NumObjects(); i < n && !g_engine; ++i) {
            Object* o = Obj(i); char t[128];
            if (!o) continue;
            NameOf(ClassOf(o), t, sizeof t);
            if (!strstr(t, "GameEngine") || !IsA(o, "GameEngine")) continue;
            NameOf(o, t, sizeof t);
            if (strncmp(t, "Default__", 9)) g_engine = o;
        }
        if (!g_engine) return;
    }
    auto get = [](Object* o, const char* n, int& c) -> Object* { if (!o) return nullptr; const int off = FastProp(o, n, c); return off < 0 ? nullptr : At<Object*>(o, static_cast<size_t>(off)); };
    g_game.viewport = get(g_engine, "GameViewport", oView);
    g_game.world = get(g_game.viewport, "World", oWorld);
    g_game.instance = get(g_engine, "GameInstance", oInst);
    if (g_game.instance && FastProp(g_game.instance, "LocalPlayers", oPlayers) >= 0) {
        const Str& a = At<Str>(g_game.instance, static_cast<size_t>(oPlayers));
        if (a.num > 0) g_game.player = *reinterpret_cast<Object**>(a.data);
    }
    g_game.controller = get(g_game.player, "PlayerController", oCtl);
    g_game.pawn = get(g_game.controller, "Pawn", oPawn);
}
Object* Subsystem(const char* cls)  // the one that belongs to the current world or the game instance
{
    Object* any = nullptr;
    for (int i = 0, n = NumObjects(); i < n; ++i) {
        Object* o = Obj(i); char t[256];
        if (!o) continue;
        NameOf(ClassOf(o), t, sizeof t);
        if (strcmp(t, cls)) continue;
        NameOf(o, t, sizeof t);
        if (!strncmp(t, "Default__", 9)) continue;
        if (At<Object*>(o, 0x20) == g_game.world) return o;
        any = o;
    }
    return any;
}
Vec PawnAt()
{
    // RootComponent->RelativeLocation; the pawn's root has no parent
    static int oRoot = -1, oLoc = -1;
    if (!g_game.pawn) return {};
    if (oRoot < 0) oRoot = Property(ClassOf(g_game.pawn), "RootComponent");
    Object* r = At<Object*>(g_game.pawn, static_cast<size_t>(oRoot));
    if (!r) return {};
    if (oLoc < 0) oLoc = Property(ClassOf(r), "RelativeLocation");
    return At<Vec>(r, static_cast<size_t>(oLoc));
}
Str MakeStr(const char* s) { static wchar_t w[8][256]; static int k; k = (k + 1) & 7; MultiByteToWideChar(CP_UTF8, 0, s, -1, w[k], 256); return {w[k], static_cast<int32_t>(lstrlenW(w[k])) + 1, 256}; }

// ---- frames ----
struct Frame { int64_t end; float ms, gt, gtCrit, rt, rtCrit, rhi, gpu; float x, y, z; int32_t levels, objects; int16_t section; uint8_t profiled, busy; };
constexpr int kMaxFrames = 1 << 18;
Frame* g_frames;
volatile LONG g_written = 0;
char g_sections[1024][64]; int g_numSections = 0; int g_section = -1;
bool g_recording = false;
HANDLE g_flushNow;

float CyclesMs(uint32_t r) { return static_cast<float>(lpf::TicksToMs(At<uint32_t>(base, r))); }
void RecordFrame(int64_t now, int64_t last)
{
    const LONG k = g_written;
    if (!g_recording || k >= kMaxFrames) return;
    Frame& f = g_frames[k];
    f = {};
    f.end = now; f.ms = static_cast<float>(lpf::TicksToMs(now - last));
    f.gt = CyclesMs(rva::kGameCycles); f.gtCrit = CyclesMs(rva::kGameCrit); f.rt = CyclesMs(rva::kRenderCycles); f.rtCrit = CyclesMs(rva::kRenderCrit);
    f.rhi = CyclesMs(rva::kRhiCycles); f.gpu = CyclesMs(rva::kGpuCycles);
    const Vec p = PawnAt();
    f.x = static_cast<float>(p.x); f.y = static_cast<float>(p.y); f.z = static_cast<float>(p.z);
    static int oLevels = -1;
    if (g_game.world) {
        if (oLevels < 0) oLevels = Property(ClassOf(g_game.world), "Levels");
        if (oLevels >= 0) f.levels = At<Str>(g_game.world, static_cast<size_t>(oLevels)).num;
    }
    f.objects = NumObjects();
    f.section = static_cast<int16_t>(g_section);
    f.profiled = ProfilerOn();
    InterlockedExchange(&g_written, k + 1);
}
DWORD WINAPI Writer(void*)
{
    char p[MAX_PATH];
    snprintf(p, sizeof p, "%s\\frames.csv", g_out);
    FILE* f = fopen(p, "wb");
    if (!f) return 0;
    fprintf(f, "frame,t,ms,gt,gt_crit,rt,rt_crit,rhi,gpu,x,y,z,levels,objects,section,profiled,qpc\n");
    LONG done = 0; int64_t t0 = 0;
    for (;;) {
        WaitForSingleObject(g_flushNow, 2000);
        const LONG n = g_written;
        for (; done < n; ++done) {
            const Frame& r = g_frames[done];
            if (!t0) t0 = r.end;
            fprintf(f, "%ld,%.4f,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%.0f,%.0f,%.0f,%d,%d,%s,%d,%lld\n", static_cast<long>(done), lpf::TicksToMs(r.end - t0) / 1000, r.ms, r.gt, r.gtCrit,
                    r.rt, r.rtCrit, r.rhi, r.gpu, r.x, r.y, r.z, r.levels, r.objects, r.section >= 0 ? g_sections[r.section] : "", r.profiled, static_cast<long long>(r.end));
        }
        fflush(f);
    }
}

// ---- moving the player ----
struct Flight { Vec pts[64]; int n = 0, at = 0; double speed = 0; Vec pos = {}; double line = 0; double yaw = 0; bool on = false; } g_fly;
bool g_ghost = false; double g_pitch = -8;

void MovePawn(const Vec& p, double yaw, const Vec& vel)
{
    static Object* owner = nullptr; static Call loc, rot; static Object* move = nullptr; static int oVel = -1, world = -1;
    if (owner != g_game.pawn || world != g_worlds) {
        owner = g_game.pawn; world = g_worlds;
        loc = Call(g_game.pawn, "K2_SetActorLocation"); rot = Call(g_game.controller, "SetControlRotation");
        move = Get<Object*>(g_game.pawn, "CharacterMovement");
        oVel = move ? Property(ClassOf(move), "Velocity") : -1;
    }
    loc.Set("NewLocation", p).Set("bSweep", false).Set("bTeleport", false).Run();
    const Vec r = {g_pitch, yaw, 0};  // pitch, yaw, roll
    rot.Set("NewRotation", r).Run();
    if (oVel >= 0) At<Vec>(move, static_cast<size_t>(oVel)) = vel;
}

// Ground below (x, y), looking from a little above the height we are at.
bool Ground(const Vec& from, double up, double down, double& z)
{
    static Object* lib = Find(nullptr, "Default__KismetSystemLibrary");
    static Call c(lib, "LineTraceSingle");
    static int oActors = c.Off("ActorsToIgnore"), oHit = c.Off("OutHit"), oRet = c.Off("ReturnValue");
    static const uint8_t* hitProp = nullptr; static int oImpact = -1;
    if (!hitProp) { Property(c.fn, "OutHit", &hitProp); Object* s = At<Object*>(hitProp, 0x70); oImpact = Property(s, "ImpactPoint"); Log("[rig] trace: hit %d impact +%d ret %d", oHit, oImpact, oRet); }
    Vec a = from, b = from; a.z += up; b.z -= down;
    memset(c.parms + oHit, 0, 256 < oRet - oHit ? 256 : static_cast<size_t>(oRet - oHit));
    c.Set("WorldContextObject", g_game.pawn).Set("Start", a).Set("End", b).Set("TraceChannel", static_cast<uint8_t>(0)).Set("bIgnoreSelf", true);
    At<Str>(c.parms, static_cast<size_t>(oActors)) = {};
    c.Run();
    if (!At<bool>(c.parms, static_cast<size_t>(oRet))) return false;
    // FHitResult.ImpactPoint is a FVector_NetQuantize (three doubles)
    z = At<Vec>(c.parms, static_cast<size_t>(oHit + oImpact)).z;
    return true;
}

void Ghost()  // no collision, no damage, no physics: the rig moves the pawn
{
    if (!g_game.pawn) return;
    Call(g_game.pawn, "SetActorEnableCollision").Set("bNewActorEnableCollision", false).Run();
    SetBool(g_game.pawn, "bCanBeDamaged", false);
    if (Object* m = Get<Object*>(g_game.pawn, "CharacterMovement")) Call(m, "DisableMovement").Run();
    g_ghost = true;
}

void StepFlight(double dt)
{
    Flight& f = g_fly;
    if (!f.on) return;
    if (dt > 0.1) dt = 0.1;  // a long frame does not jump ahead further than this
    double left = f.speed * dt;
    Vec d = {};
    while (f.at < f.n) {
        d = {f.pts[f.at].x - f.pos.x, f.pts[f.at].y - f.pos.y, 0};
        const double len = sqrt(d.x * d.x + d.y * d.y);
        if (len > left) { d.x /= len; d.y /= len; f.pos.x += d.x * left; f.pos.y += d.y * left; f.line += (f.pts[f.at].z - f.line) * left / len; break; }
        f.pos.x = f.pts[f.at].x; f.pos.y = f.pts[f.at].y; f.line = f.pts[f.at].z; left -= len; ++f.at;
    }
    if (f.at >= f.n) { f.on = false; return; }
    double z;
    const double kHalf = 220;  // about where a rider sits
    // Not loaded yet, or something far under the world: stay near the straight line between the waypoints.
    const double want0 = Ground(f.pos, 400, 6000, z) && z > f.line - 2500 ? z + kHalf : f.pos.z > f.line ? f.pos.z : f.line;
    f.pos.z += (want0 - f.pos.z) * (1 - exp(-dt * 8));
    double want = atan2(d.y, d.x) * 57.29577951, turn = want - f.yaw;
    while (turn > 180) turn -= 360;
    while (turn < -180) turn += 360;
    f.yaw += turn * (1 - exp(-dt * 4));
    MovePawn(f.pos, f.yaw, {d.x * f.speed, d.y * f.speed, 0});
}

const char* kRoute = "112891,41840,4617 110450,72644,6330 115978,69295,5444 115483,76805,4683 114565,92443,5122";
int ReadPoints(const char* s, Vec* out, int cap)
{
    if (!strncmp(s, "route", 5)) s = kRoute;
    int n = 0; char* e;
    while (n < cap && *s) {
        Vec v; v.x = strtod(s, &e); if (e == s) break; s = e + (*e == ',');
        v.y = strtod(s, &e); s = e + (*e == ',');
        v.z = strtod(s, &e); s = e;
        while (*s == ' ') ++s;
        out[n++] = v;
    }
    return n;
}

// Average of N pictures of the window, as raw 16-bit RGB (value * 256): tests/rig/pics.py compares them.
struct Shot { char path[MAX_PATH]; int n; double film; HWND wnd; volatile LONG done; } g_shot;
DWORD WINAPI TakeShot(void*)
{
    SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    RECT r; GetClientRect(g_shot.wnd, &r);
    const int w = r.right, h = r.bottom;
    BITMAPINFO bi = {}; bi.bmiHeader = {sizeof(BITMAPINFOHEADER), w, -h, 1, 32, BI_RGB, 0, 0, 0, 0, 0};
    void* bits = nullptr;
    HDC screen = GetDC(nullptr), dc = CreateCompatibleDC(screen);
    HBITMAP bmp = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    HGDIOBJ old = SelectObject(dc, bmp);
    const size_t px = static_cast<size_t>(w) * static_cast<size_t>(h);
    auto* sum = static_cast<uint32_t*>(VirtualAlloc(nullptr, px * 12, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    int got = 0;
    if (g_shot.film > 0 && sum && bits) {  // a film: per picture the time in ms and the mean colour of every 10 x 10 pixels
        const int W = w / 10, H = h / 10;
        FILE* f = fopen(g_shot.path, "wb");
        auto* o = reinterpret_cast<uint16_t*>(sum);
        const ULONGLONG t0 = GetTickCount64();
        for (double ms = 0; f && ms < g_shot.film * 1000; Sleep(80)) {
            ms = static_cast<double>(GetTickCount64() - t0);
            if (!PrintWindow(g_shot.wnd, dc, 3)) continue;
            GdiFlush();
            const auto* s = static_cast<const uint8_t*>(bits);
            for (int y = 0; y < H; ++y) for (int x = 0; x < W; ++x) for (int c = 0; c < 3; ++c) {
                uint32_t v = 0;
                for (int j = 0; j < 10; ++j) for (int i = 0; i < 10; ++i) v += s[(static_cast<size_t>(y * 10 + j) * static_cast<size_t>(w) + static_cast<size_t>(x * 10 + i)) * 4 + static_cast<size_t>(2 - c)];
                o[(static_cast<size_t>(y) * static_cast<size_t>(W) + static_cast<size_t>(x)) * 3 + static_cast<size_t>(c)] = static_cast<uint16_t>(v * 256 / 100);
            }
            if (!got++) { const int32_t head[2] = {W, H}; fwrite(head, 4, 2, f); }
            const float at = static_cast<float>(ms); fwrite(&at, 4, 1, f); fwrite(o, 6, static_cast<size_t>(W) * static_cast<size_t>(H), f);
        }
        if (f) fclose(f);
    }
    else for (int k = 0; k < g_shot.n && sum && bits; ++k) {
        if (!PrintWindow(g_shot.wnd, dc, 3)) continue;
        GdiFlush(); ++got;
        const auto* s = static_cast<const uint8_t*>(bits);
        for (size_t i = 0; i < px; ++i) { sum[i * 3] += s[i * 4 + 2]; sum[i * 3 + 1] += s[i * 4 + 1]; sum[i * 3 + 2] += s[i * 4]; }
        Sleep(20);
    }
    if (got && g_shot.film <= 0) {
        auto* o = reinterpret_cast<uint16_t*>(sum);
        for (size_t i = 0; i < px * 3; ++i) o[i] = static_cast<uint16_t>(sum[i] * 256ull / static_cast<unsigned>(got));
        if (FILE* f = fopen(g_shot.path, "wb")) { const int32_t head[2] = {w, h}; fwrite(head, 4, 2, f); fwrite(o, 6, px, f); fclose(f); }
    }
    Log("[rig] shot %s: %d pictures of %d x %d", g_shot.path, got, w, h);
    if (sum) VirtualFree(sum, 0, MEM_RELEASE);
    SelectObject(dc, old); DeleteObject(bmp); DeleteDC(dc); ReleaseDC(nullptr, screen);
    InterlockedExchange(&g_shot.done, 1);
    return 0;
}

// ---- commands; each returns true when it is finished ----
bool Loading()
{
    static int world = -1; static Object* save = nullptr;
    if (!g_game.world || !g_game.pawn) return true;
    if (world != g_worlds) { world = g_worlds; save = Subsystem("NarrativeSaveSubsystem"); }
    if (!save) return true;
    Call c(save, "IsLoading");
    return c.Run() && c.Get<bool>("ReturnValue");
}
bool StreamingDone()
{
    static int world = -1; static Object* wp = nullptr;
    if (world != g_worlds) { world = g_worlds; wp = Subsystem("WorldPartitionSubsystem"); }
    if (!wp) return true;
    Call c(wp, "IsAllStreamingCompleted");
    return c.Run() && c.Get<bool>("ReturnValue");
}
void WorldName(char* t, int cap) { NameOf(g_game.world, t, cap); }

void ShowWindowSize()
{
    EnumThreadWindows(GetCurrentThreadId(), [](HWND w, LPARAM) -> BOOL {
        RECT r;
        if (IsWindowVisible(w) && GetClientRect(w, &r) && r.right > 300) {
            char pc[32], res[64]; CvarText("r.ScreenPercentage", pc, sizeof pc); CvarText("r.SetRes", res, sizeof res);
            Log("[rig] window %ld x %ld (r.SetRes %s, r.ScreenPercentage %s), %s", r.right, r.bottom, res, pc, GetForegroundWindow() == w ? "in front" : "NOT in front");
        }
        return TRUE; }, 0);
    if (Call c(g_game.controller, "GetViewportSize"); c.Run()) Log("[rig] the game draws %d x %d", c.Get<int32_t>("SizeX"), c.Get<int32_t>("SizeY"));
}
double g_every = 0; int64_t g_asked = 0; int g_saveHalf = 0, g_fishGone = 0;

// Areas on their way out: the streaming levels (World +90h) in the state "being made invisible" (+120h = 7). The engine takes out one at a time.
struct Leaving {
    struct One { Object* level; int64_t since; bool seen; } all[256];
    int n = 0, most = 0, left = 0; double longest = 0, sum = 0; Object* world = nullptr;
    void Reset() { most = left = 0; longest = sum = 0; }
    void Report(const char* what) { Log("[rig] areas leaving, %s: %d left, longest queue %d, longest time %.0f ms, average %.0f ms; %d still on their way", what, left, most, longest, left ? sum / left : 0, n); }
    void Frame(int64_t now)
    {
        if (world != g_game.world) { world = g_game.world; n = 0; }
        if (!world) return;
        for (int i = 0; i < n; ++i) all[i].seen = false;
        Object** levels = At<Object**>(world, 0x90);
        for (int i = 0, num = At<int32_t>(world, 0x98); i < num; ++i) {
            Object* l = levels[i];
            if (!l || At<uint8_t>(l, 0x120) != 7) continue;
            int k = 0; while (k < n && all[k].level != l) ++k;
            if (k == n) { if (n == 256) continue; all[n++] = {l, now, true}; }
            all[k].seen = true;
        }
        for (int i = n; i-- > 0;) if (!all[i].seen) {
            const double ms = lpf::TicksToMs(now - all[i].since);
            ++left; sum += ms; if (ms > longest) longest = ms;
            all[i] = all[--n];
        }
        if (n > most) most = n;
    }
} g_leaving;

// fishgone: a fishing area ends while fish still wait for it. Half a second later it must have none (the game's list of its fish, +380h, number +388h).
void FishGone(int64_t now)
{
    static Object* ended = nullptr; static int index = 0; static int64_t at = 0;
    if (ended) {
        if (lpf::TicksToMs(now - at) < 500) return;
        int left; lpf::FishZoneWaiting(&left);
        if (Obj(index) == ended) Log("[rig] fishgone: half a second later the area has %d fish: %s", At<int32_t>(ended, 0x388), At<int32_t>(ended, 0x388) ? "FAILED" : "ok");
        else Log("[rig] fishgone: the area is gone already, says nothing");
        ended = nullptr;
    }
    if (g_fishGone <= 0) return;
    int left; Object* zone = static_cast<Object*>(lpf::FishZoneWaiting(&left));
    if (!zone || left < 2) return;
    --g_fishGone; ended = zone; index = At<int32_t>(zone, 0xC); at = now;
    const int had = At<int32_t>(zone, 0x388);
    lpf::EndActorAsLeaving(zone);
    int after; void* next = lpf::FishZoneWaiting(&after);
    Log("[rig] fishgone: an area ended with %d fish, %d still to come; now %d, still waiting for it: %s", had, left, At<int32_t>(zone, 0x388), next == zone ? "yes, FAILED" : "no");
}

bool Do(const Line& l, double secs, double dt)
{
    char t[300];
    auto is = [&](const char* s) { return !_stricmp(l.cmd, s); };
    if (is("menu")) {  // wait for the main menu
        if (g_step == 0 && secs > 1 && fmod(secs, 0.5) < dt) { if (Subsystem("W_NarrativeMenu_MainMenu_C")) { Log("[rig] main menu is up"); g_step = 1; } }
        return g_step == 1 && StreamingDone();
    }
    if (is("load")) {
        static Object* old = nullptr; static double ready = 0;
        if (g_step == 0) {
            Object* menu = Subsystem("W_NarrativeMenu_MainMenu_C");
            if (!menu) { if (secs > 60) { Log("[rig] load: no main menu"); return true; } return false; }
            old = g_game.world; ready = 0;
            Call c(menu, "SaveGameSelected_Event");
            c.Set("Save Name", MakeStr(l.arg)); c.Run();
            Log("[rig] load %s asked", l.arg);
            g_step = 1; return false;
        }
        if (g_step == 1) { if (g_game.world && g_game.world != old) { WorldName(t, sizeof t); Log("[rig] world is now %s after %.1f s", t, secs); g_step = 2; } return false; }
        if (Loading()) { ready = 0; return false; }
        if (!StreamingDone()) return false;
        if (!ready) { ready = secs; NameOf(g_game.pawn, t, sizeof t); const Vec p = PawnAt(); Log("[rig] loaded after %.1f s: pawn %s at %.0f %.0f %.0f", secs, t, p.x, p.y, p.z); }
        if (secs - ready <= 1) return false;
        ShowWindowSize();
        return true;
    }
    if (is("window")) { ShowWindowSize(); return true; }
    if (is("reload")) {  // reload NAME: the save system's own Load from inside the world; waits for the new world
        static Object* old = nullptr;
        if (g_step == 0) {
            Object* o = Subsystem("NarrativeSaveSubsystem"); if (!o) { Log("[rig] reload: no save subsystem"); return true; }
            old = g_game.world; Call c(o, "Load"); c.Set("SaveName", MakeStr(l.arg)).Set("Slot", static_cast<int32_t>(0));
            const bool ran = c.Run(); Log("[rig] reload %s: ran %d, answer %d", l.arg, ran, c.Get<bool>("ReturnValue")); g_step = 1; return false;
        }
        if (g_step == 1) { if (g_game.world && g_game.world != old) { Log("[rig] reload: new world after %.1f s", secs); g_step = 2; } else if (secs > 15) { Log("[rig] reload: the world stayed the same"); return true; } return false; }
        if (Loading() || !StreamingDone()) return false;
        g_ghost = false; Log("[rig] reloaded after %.1f s", secs);
        return true;
    }
    if (is("probe")) { ProbeCreations(_strnicmp(l.arg, "off", 3) != 0); return true; }
    if (is("exec")) {  // a console command, e.g. disconnect (back to the main menu)
        Object* lib = Find(nullptr, "Default__KismetSystemLibrary");
        Call c(lib, "ExecuteConsoleCommand");
        c.Set("WorldContextObject", g_game.pawn ? g_game.pawn : g_game.controller).Set("Command", MakeStr(l.arg)).Set("SpecificPlayer", g_game.controller);
        Log("[rig] exec %s: %s", l.arg, c.Run() ? "done" : "failed");
        return true;
    }
    if (is("close")) {  // the window's close button: the game's own way out
        if (g_step == 0) {
            g_step = 1; g_recording = false; SetEvent(g_flushNow);
            Log("[rig] closing the window");
            EnumThreadWindows(GetCurrentThreadId(), [](HWND w, LPARAM) -> BOOL { RECT r; if (IsWindowVisible(w) && GetClientRect(w, &r) && r.right > 300) PostMessageW(w, WM_CLOSE, 0, 0); return TRUE; }, 0);
        }
        return false;
    }
    if (is("slow")) { SlowFirstUse(atoi(l.arg)); return true; }  // every first creation of a pipeline takes at least that long (0 = off)
    if (is("keep")) { KeepPipelinesNow(); return true; }  // KeepPipelines off -> on in a running game (the other way is not safe)
    if (is("wait")) return secs >= atof(l.arg);
    if (is("ghost")) { Ghost(); return true; }
    if (is("go")) {  // teleport, then wait until the place is streamed in: go X,Y,Z [seconds to settle]
        Vec v;
        if (!g_ghost) Ghost();
        if (g_step == 0) {
            if (!ReadPoints(l.arg, &v, 1)) return true;
            g_fly.pos = v; g_fly.yaw = 90; g_step = 1;
            Vec two[2]; if (ReadPoints(l.arg, two, 2) == 2) g_fly.yaw = atan2(two[1].y - two[0].y, two[1].x - two[0].x) * 57.29577951;
        }
        double z;
        if (Ground(g_fly.pos, 1500, 6000, z)) g_fly.pos.z = z + 220;
        MovePawn(g_fly.pos, g_fly.yaw, {});
        if (secs < 2 || (!StreamingDone() && secs < 40)) return false;
        if (g_step == 1) { g_step = 2; Log("[rig] at %.0f %.0f %.0f, streamed in after %.1f s", g_fly.pos.x, g_fly.pos.y, g_fly.pos.z, secs); }
        return true;
    }
    if (is("fly")) {  // fly SPEED route|X,Y,Z X,Y,Z ...
        if (g_step == 0) {
            if (!g_ghost) Ghost();
            char* rest; g_fly.speed = strtod(l.arg, &rest); while (*rest == ' ') ++rest;
            g_fly.n = ReadPoints(rest, g_fly.pts, 64); g_fly.at = 0; g_fly.pos = PawnAt(); g_fly.line = g_fly.pos.z; g_fly.on = true;
            g_step = 1;
        }
        StepFlight(dt);
        if (const int n = lpf::CollisionWaiting(); g_stopAt && n >= g_stopAt) { Log("[rig] flight stopped at %.0f %.0f: %d bodies waiting", g_fly.pos.x, g_fly.pos.y, n); g_fly.on = false; }
        return !g_fly.on;
    }
    if (is("still")) {
        if (g_ghost) MovePawn(g_fly.pos, g_fly.yaw, {});
        return secs >= atof(l.arg);
    }
    if (is("untilwaiting")) { if (g_ghost) MovePawn(g_fly.pos, g_fly.yaw, {}); const int n = lpf::CollisionWaiting(); if (n < atoi(l.arg) && secs < 20) return false; Log("[rig] %d bodies waiting after %.2f s", n, secs); return true; }  // collision bodies still to be made
    if (is("probemesh")) {  // rays down over the bounds of the biggest mesh with collision
        double lo[3], hi[3]; const int copies = lpf::CollisionBiggest(lo, hi); if (!copies) { Log("[rig] probemesh: none"); return true; }
        int hits = 0; double sum = 0; uint32_t h = 2166136261u; const int N = 120; static double first[N * N]; static int of = 0; int differ = 0;
        for (int i = 0; i < N; ++i) for (int j = 0; j < N; ++j) {
            double z; Vec q = {lo[0] + (hi[0] - lo[0]) * i / (N - 1), lo[1] + (hi[1] - lo[1]) * j / (N - 1), hi[2]};
            const bool hit = Ground(q, 1500, hi[2] - lo[2] + 6000, z); const double was = first[i * N + j]; if (!hit) z = -1e6;
            if (copies != of) first[i * N + j] = z; else if (fabs(z - was) > 0.5 && ++differ <= 6) Log("[rig]   ray %d at %.0f %.0f: %.1f, the first time %.1f", i * N + j, q.x, q.y, z, was);
            if (!hit) { h = (h ^ 7) * 16777619u; continue; }
            ++hits; sum += z; h = (h ^ static_cast<uint32_t>(static_cast<int64_t>(z * 10))) * 16777619u;
        }
        Log("[rig] probemesh %d copies, x %.0f..%.0f y %.0f..%.0f: %d rays, %d hits, mean height %.3f, hash %08x; %d rays differ from the first time", copies, lo[0], hi[0], lo[1], hi[1], N * N, hits, hits ? sum / hits : 0, h, differ); of = copies;
        return true;
    }
    if (is("stopat")) { g_stopAt = atoi(l.arg); return true; }  // end the next flights when this many collision bodies wait
    if (is("jump")) { Vec v; if (!g_ghost) Ghost(); if (ReadPoints(l.arg, &v, 1)) { g_fly.pos = v; MovePawn(v, g_fly.yaw, {}); } return true; }  // teleport without waiting
    if (is("console")) {  // a console command; "disconnect" goes back to the main menu
        WorldName(t, sizeof t); Log("[rig] in %s: %s", t, l.arg);
        Call c(Find(nullptr, "Default__KismetSystemLibrary"), "ExecuteConsoleCommand");
        c.Set("WorldContextObject", g_game.pawn ? g_game.pawn : g_game.controller).Set("Command", MakeStr(l.arg)).Set("SpecificPlayer", g_game.controller).Run();
        return true;
    }
    if (is("probe")) {  // probe X,Y,Z HALF STEP: what lies on the ground there? One ray down per grid point; hits, sum and hash of the heights
        Vec v; ReadPoints(l.arg, &v, 1);
        const char* sp = strchr(l.arg, ' '); double half = 8000, step = 250; if (sp) sscanf(sp, "%lf %lf", &half, &step);
        int hits = 0, n = 0; double sum = 0; uint32_t h = 2166136261u;
        for (double x = -half; x <= half; x += step) for (double y = -half; y <= half; y += step, ++n) {
            double z; Vec q = {v.x + x, v.y + y, v.z};
            if (!Ground(q, 6000, 12000, z)) { h = (h ^ 7) * 16777619u; continue; }
            ++hits; sum += z; h = (h ^ static_cast<uint32_t>(static_cast<int64_t>(z * 10))) * 16777619u;
        }
        Log("[rig] probe %.0f %.0f: %d rays, %d hits, mean height %.3f, hash %08x", v.x, v.y, n, hits, hits ? sum / hits : 0, h);
        return true;
    }
    if (is("cvar")) {
        snprintf(t, sizeof t, "%s", l.arg);
        char* eq = strchr(t, '='); if (!eq) return true;
        *eq = 0; SetCvar(t, eq + 1);
        return true;
    }
    if (is("res")) {  // res 2880x1620f (f = full screen, w = window, wf = borderless)
        if (g_step == 0) { SetCvar("r.SetRes", l.arg); g_step = 1; }
        return secs > 3;
    }
    if (is("fix")) {  // a setting of the fix, through its ini (it reads it within a second)
        snprintf(t, sizeof t, "%s", l.arg);  // Section.Name=Value
        char* eq = strchr(t, '='); char* dot = strchr(t, '.'); if (!eq || !dot || dot > eq) return true;
        if (g_step == 0) {
            *eq = 0; *dot = 0; char ini[MAX_PATH + 32]; GetModuleFileNameA(nullptr, ini, MAX_PATH); strcpy(strrchr(ini, '\\'), "\\LaughlessPerfFix.ini");
            WritePrivateProfileStringA(t, dot + 1, eq + 1, ini); g_step = 1; Log("[rig] fix %s", l.arg);
        }
        return secs > 1.5;
    }
    if (is("begin")) {
        if (g_numSections < 1024) { snprintf(g_sections[g_numSections], 64, "%s", l.arg); g_section = g_numSections++; }
        Log("[rig] begin %s", l.arg); lpf::LightStats(nullptr); g_leaving.Reset();
        if (Object* o = Get<Object*>(g_game.world, "GameState")) Log("[rig] time of day %.1f", static_cast<double>(Get<float>(o, "TimeOfDay", -1)));
        return true;
    }
    if (is("end")) { lpf::LightStats(g_section >= 0 ? g_sections[g_section] : "?"); if (g_section >= 0) g_leaving.Report(g_sections[g_section]); g_section = -1; Log("[rig] end"); lpf::CollisionStats(); return true; }
    if (is("now")) {  // now 0|1: CollisionInSteps at once, in this frame (the ini takes up to a second)
        lpf::g_cfg.collisionInSteps = atoi(l.arg); Log("[rig] now %s with %d bodies waiting", l.arg, lpf::CollisionWaiting()); return true;
    }
    if (is("kill")) {  // kill FUNCTION [actor]: calls it on the component (or its actor) with the most bodies still to be made
        char fn[64] = "", who[16] = ""; sscanf(l.arg, "%63s %15s", fn, who);
        Object* o = static_cast<Object*>(lpf::CollisionWaitingComponent()); if (!o) { Log("[rig] kill: nothing waits"); return true; }
        const int before = lpf::CollisionWaiting();
        if (*who) { Call c(o, "GetOwner"); c.Run(); o = c.Get<Object*>("ReturnValue"); }
        PathOf(o, t, sizeof t); Call k(o, fn); if (k && k.Off("Object") >= 0) k.Set("Object", o);
        const bool ok = k.Run();
        Log("[rig] kill %s on %s: %s; waiting %d -> %d", fn, t, ok ? "done" : "failed", before, lpf::CollisionWaiting());
        return true;
    }
    if (is("profile")) { if (!_strnicmp(l.arg, "off", 3)) ProfilerStop(); else ProfilerStart(l.arg); return true; }
    if (is("dump")) {
        char p[MAX_PATH]; char what[32] = "", name[64] = "";
        sscanf(l.arg, "%31s %63s", what, name);
        snprintf(p, sizeof p, "%s\\%s_%s.%s", g_out, what, name, !strcmp(what, "sdk") ? "txt" : "tsv");
        if (!strcmp(what, "cvars")) DumpCvars(p); else if (!strcmp(what, "objects")) DumpObjects(p); else if (!strcmp(what, "sdk")) DumpSdk(p);
        return true;
    }
    if (is("gather")) { lpf::GatherReport(); return true; }  // SaveGatherParallel: every class seen so far, with what was found
    if (is("nosave")) {  // no autosaves from here on (they would land at a different place in every run)
        if (Object* o = Subsystem("HFAutoSaveSubsystem")) Call(o, "BeginAutosaveSuppression").Run();
        return true;
    }
    if (is("time")) { if (Object* o = Get<Object*>(g_game.world, "GameState")) Call(o, "AdvanceToTimeOfDay").Set("DesiredTime", static_cast<float>(atof(l.arg))).Run(); return true; }
    if (is("calm")) {  // the weather stays as it is
        int n = 0;
        for (int i = 0, all = NumObjects(); i < all; ++i) {
            Object* o = Obj(i);
            if (!o) continue;
            NameOf(ClassOf(o), t, sizeof t);
            if (!strcmp(t, "Random_Weather_Variation_C") && strncmp((NameOf(o, t, sizeof t), t), "Default__", 9)) { Call(o, "SetComponentTickEnabled").Set("bEnabled", false).Run(); ++n; }
        }
        Log("[rig] calm: %d weather changers stopped", n);
        return true;
    }
    if (is("every")) { g_every = atof(l.arg); g_asked = lpf::Now(); return true; }  // autosave every SEC seconds from now on (0 = stop)
    if (is("savehalf")) { g_saveHalf = atoi(l.arg); return true; }  // the next N times an area is half gone (SpreadAreaUnload): autosave, at most one a second
    if (is("askautosave")) {  // askautosave REASON: a request like the game's own (0 timer, 1 fight, 2 dialogue); its shortest gap of 30 s stays as it is
        if (Object* o = Subsystem("HFAutoSaveSubsystem")) lpf::AskAutosave(o, static_cast<uint8_t>(atoi(l.arg)));
        return true;
    }
    if (is("scriptautosave")) {  // the same request (reason 0) the way the game's scripts make it
        if (Object* o = Subsystem("HFAutoSaveSubsystem")) { At<float>(o, 0x114) = 0; Call k(o, "RequestAutosave"); k.parms[0] = 0; k.Run(); Log("[rig] script autosave asked"); }
        return true;
    }
    if (is("infight")) { lpf::g_cfg.testFight = atoi(l.arg); return true; }  // 1: the fix is told that a fight is on
    if (is("failsave")) { lpf::g_cfg.testFail = 1; return true; }              // the fix's next request starts no save
    if (is("autosavegap")) { if (Object* o = Subsystem("HFAutoSaveSubsystem")) At<float>(o, 0x114) = static_cast<float>(atof(l.arg)); return true; }  // the game's shortest gap (30)
    if (is("mayautosave")) { if (Object* o = Subsystem("HFAutoSaveSubsystem")) lpf::ProbeMay(o); else Log("[rig] no autosave subsystem"); return true; }
    if (is("autosavetimer")) {  // autosavetimer SEC: the game's timer, from its next start on (it starts anew after every save)
        if (Object* o = Subsystem("HFAutoSaveSubsystem")) At<float>(o, 0x104) = static_cast<float>(atof(l.arg));
        return true;
    }
    if (is("unfocus")) { lpf::g_cfg.testUnfocused = atoi(l.arg); return true; }  // 1: the fix is told that the game's window is not in front, 2: that it is, 0: the truth
    if (is("savewithmenu")) { lpf::ProbeArm(); return true; }  // one autosave in the first frame in which a menu is seen open
    if (is("fishgone")) { g_fishGone = atoi(l.arg); return true; }  // the next N fishing areas end, as if their cell left, while fish still wait for them
    if (is("autosave")) {  // the game's own periodic autosave, now (its minimum distance of 30 s between saves is set to 0)
        Object* o = Subsystem("HFAutoSaveSubsystem");
        if (!o) { Log("[rig] no autosave subsystem"); return true; }
        At<float>(o, 0x114) = 0;
        Log("[rig] autosave asked: returned %d", lpf::AskAutosave(o, 0));
        return true;
    }
    if (is("call")) {  // call CLASS FUNCTION [float or bool argument written to the first parameter]
        char c[128] = "", fn[128] = ""; char a[64] = "";
        sscanf(l.arg, "%127s %127s %63s", c, fn, a);
        Object* o = Subsystem(c);
        if (!o) { Log("[rig] call: no %s", c); return true; }
        Call k(o, fn);
        if (*a && k) { const uint8_t* p = At<const uint8_t*>(k.fn, 0x50); if (p) { const int size = At<int32_t>(p, 0x34); if (size == 1) k.parms[0] = static_cast<uint8_t>(atoi(a)); else if (size == 4 && *a == 'i') At<int32_t>(k.parms, 0) = atoi(a + 1); else if (size == 4) At<float>(k.parms, 0) = static_cast<float>(atof(a)); else At<double>(k.parms, 0) = atof(a); } }
        Log("[rig] call %s %s", l.arg, k.Run() ? "done" : "failed");
        return true;
    }
    if (is("shot") || is("film")) {  // shot NAME [N]: average of N pictures; film NAME SECONDS: small pictures, ten a second
        if (g_step == 0) {
            char name[64] = ""; g_shot = {}; g_shot.n = 1;
            if (is("film")) sscanf(l.arg, "%63s %lf", name, &g_shot.film); else sscanf(l.arg, "%63s %d", name, &g_shot.n);
            snprintf(g_shot.path, sizeof g_shot.path, "%s\\%s.raw", g_out, name);
            EnumThreadWindows(GetCurrentThreadId(), [](HWND w, LPARAM) -> BOOL { RECT r; if (IsWindowVisible(w) && GetClientRect(w, &r) && r.right > 300) { g_shot.wnd = w; return FALSE; } return TRUE; }, 0);
            if (HANDLE h = CreateThread(nullptr, 0, TakeShot, nullptr, 0, nullptr)) CloseHandle(h);
            g_step = 1; return false;
        }
        if (g_ghost) MovePawn(g_fly.pos, g_fly.yaw, {});
        return g_shot.done || secs > 20 + g_shot.film;
    }
    if (is("dilate")) {  // speed of the game's time, 0.0001 = as good as standing still
        Call(Find(nullptr, "Default__GameplayStatics"), "SetGlobalTimeDilation").Set("WorldContextObject", g_game.pawn).Set("TimeDilation", static_cast<float>(atof(l.arg))).Run();
        return true;
    }
    if (is("lights")) {  // lights face: look at the sun or the moon; lights FACTOR: build them anew with their bloom values times FACTOR
        if (!strcmp(l.arg, "face")) { LightsFace(g_fly.yaw, g_pitch); if (g_ghost) MovePawn(g_fly.pos, g_fly.yaw, {}); return true; }
        if (g_ghost) MovePawn(g_fly.pos, g_fly.yaw, {});
        if (g_step == 0) { LightsScale(static_cast<float>(atof(l.arg)), true); g_step = 1; return false; }
        if (g_step == 1 && secs > 0.3) { LightsScale(1, false); g_step = 2; }
        return secs > 2;
    }
    if (is("yaw")) { g_fly.yaw = atof(l.arg); if (g_ghost) MovePawn(g_fly.pos, g_fly.yaw, {}); return true; }
    if (is("prop")) {  // prop CLASS PROPERTY VALUE: on every object of exactly this class, the class default included (float, int, bool)
        char c[128] = "", n[128] = ""; double v = 0; int hits = 0;
        sscanf(l.arg, "%127s %127s %lf", c, n, &v);
        for (int i = 0, all = NumObjects(); i < all; ++i) {
            Object* o = Obj(i); const uint8_t* p = nullptr;
            if (!o) continue;
            NameOf(ClassOf(o), t, sizeof t);
            if (strcmp(t, c)) continue;
            const int off = Property(ClassOf(o), n, &p);
            if (off < 0) break;
            const int size = At<int32_t>(p, 0x34);
            if (size == 1) SetBool(o, n, v != 0); else if (size == 4) At<float>(o, static_cast<size_t>(off)) = static_cast<float>(v); else At<double>(o, static_cast<size_t>(off)) = v;
            ++hits;
        }
        Log("[rig] prop %s: %d objects", l.arg, hits);
        return true;
    }
    if (is("read")) {  // read CLASS PROPERTY: a float, or an array of floats, of the class default
        char c[128] = "", n[128] = ""; const uint8_t* p = nullptr;
        sscanf(l.arg, "%127s %127s", c, n);
        snprintf(t, sizeof t, "Default__%s", c);
        Object* o = Find(nullptr, t);
        const int off = o ? Property(ClassOf(o), n, &p) : -1;
        if (off < 0) { Log("[rig] read: no property %s", l.arg); return true; }
        const Str& a = At<Str>(o, static_cast<size_t>(off));
        const bool list = At<int32_t>(p, 0x34) == 16;
        char out[200]; int k = 0;
        for (int i = 0; i < (list ? a.num : 1) && k < 180; ++i) k += snprintf(out + k, sizeof out - static_cast<size_t>(k), " %g", static_cast<double>(list ? reinterpret_cast<float*>(a.data)[i] : At<float>(o, static_cast<size_t>(off))));
        out[k] = 0; Log("[rig] read %s:%s", l.arg, out);
        return true;
    }
    if (is("reload")) {  // reload NAME: the save system's own Load from inside the world; waits for the new world
        static Object* old = nullptr;
        if (g_step == 0) {
            Object* o = Subsystem("NarrativeSaveSubsystem"); if (!o) { Log("[rig] reload: no save subsystem"); return true; }
            old = g_game.world; Call c(o, "Load"); c.Set("SaveName", MakeStr(l.arg)).Set("Slot", static_cast<int32_t>(0));
            const bool ran = c.Run(); Log("[rig] reload %s: ran %d, answer %d", l.arg, ran, c.Get<bool>("ReturnValue")); g_step = 1; return false;
        }
        if (g_step == 1) { if (g_game.world && g_game.world != old) { Log("[rig] reload: new world after %.1f s", secs); g_step = 2; } else if (secs > 15) { Log("[rig] reload: the world stayed the same"); return true; } return false; }
        if (Loading() || !StreamingDone()) return false;
        g_ghost = false; Log("[rig] reloaded after %.1f s", secs);
        return true;
    }
    if (is("close")) {  // the window's close button: the engine's own way out, unlike quit
        if (g_step == 0) { g_recording = false; SetEvent(g_flushNow); g_step = 1; Log("[rig] close"); EnumThreadWindows(GetCurrentThreadId(), [](HWND w, LPARAM) -> BOOL { RECT r; if (IsWindowVisible(w) && GetClientRect(w, &r) && r.right > 300) PostMessageW(w, WM_CLOSE, 0, 0); return TRUE; }, 0); }
        return secs > 30;
    }
    if (is("quit")) {
        if (g_step == 0) { g_recording = false; ProfilerStop(); g_step = 1; SetEvent(g_flushNow); return false; }
        if (secs < 0.7) return false;
        ProfilerWrite();
        Log("[rig] done");
        TerminateProcess(GetCurrentProcess(), 0);
    }
    if (bool done; PlayDo(l.cmd, l.arg, secs, dt, g_step, done)) return done;
    Log("[rig] unknown command: %s %s", l.cmd, l.arg);
    return true;
}

void NewFrame()
{
    static int64_t last = 0; static int state = 0;
    const int64_t now = lpf::Now();
    if (!last) last = now;
    const double dt = lpf::TicksToMs(now - last) / 1000;
    if (state == 0) {
        static int64_t first = now;
        if (lpf::TicksToMs(now - first) > 3000) {
            char why[200] = "";
            const bool ok = Check(why, sizeof why);
            Log("[rig] engine check: %s (%d objects)", ok ? "ok" : why, NumObjects());
            state = ok ? 1 : 2;
            if (ok) { g_recording = true; g_lineStart = now; }
        }
    }
    if (state == 1) {
        FindGame();
        static Object* was = nullptr; if (g_game.world != was) { was = g_game.world; ++g_worlds; g_ghost = false; }
        RecordFrame(now, last);
        InterlockedExchange(&g_frame, g_written);
        lpf::ProbeFrame(g_game.world, g_game.controller);
        PlayFrame(g_game.world, g_game.controller, g_game.pawn, g_worlds, dt);
        if (g_at < g_count && !_stricmp(g_lines[g_at].cmd, "live") && g_step == 1) {  // commands typed while the game runs
            static Line live; static bool on = false; static int step = 0; static int64_t start = 0;
            for (int guard = 0; guard < 32; ++guard) {
                if (!on) {
                    const char* s = PlayLive(); if (!s) break;
                    char t[1100]; snprintf(t, sizeof t, "%s", s); if (!Parse(t, live)) continue;
                    if (!_stricmp(live.cmd, "endlive")) { ++g_at; g_step = 0; g_lineStart = now; break; }
                    on = true; step = 0; start = now;
                }
                const int keep = g_step; g_step = step;
                const bool fin = Do(live, lpf::TicksToMs(now - start) / 1000, guard ? 0 : dt);
                step = g_step; g_step = keep;
                if (!fin) break;
                on = false;
            }
        }
        for (int guard = 0; g_at < g_count && guard < 32; ++guard) {
            if (!Do(g_lines[g_at], lpf::TicksToMs(now - g_lineStart) / 1000, guard ? 0 : dt)) break;
            ++g_at; g_step = 0; g_lineStart = now;
        }
        g_leaving.Frame(now); FishGone(now);
        if (static int64_t asked = 0; g_saveHalf > 0 && lpf::AreaActorsLeft() > 0 && lpf::TicksToMs(now - asked) > 1000) {
            asked = now; --g_saveHalf;
            Log("[rig] an area is half gone, %d actors left: save", lpf::AreaActorsLeft());
            static const Line save = {"autosave", ""}; Do(save, 0, 0);
            Log("[rig] after the save: %d actors left", lpf::AreaActorsLeft());
        }
        if (g_every > 0 && lpf::TicksToMs(now - g_asked) > g_every * 1000) { g_asked = now; static const Line save = {"autosave", ""}; Do(save, 0, 0); }
    }
    last = now;
}

BOOL WINAPI Hook(LPMSG msg, HWND wnd, UINT lo, UINT hi, UINT remove)
{
    static uint64_t seen = 0;  // several calls a frame; the first one after the engine's frame counter moved is the frame's mark
    if (GetCurrentThreadId() == lpf::g_gameThread) {
        const uint64_t n = At<uint64_t>(base, rva::kFrameCounter);
        if (n != seen) { seen = n; NewFrame(); }
    }
    return g_next(msg, wnd, lo, hi, remove);
}
DWORD WINAPI Late(void*)
{
    GetEnvironmentVariableA("LPF_OUT", g_out, sizeof g_out);
    base = lpf::g_sites.base;
    ReadScript();
    if (!g_count) return 0;
    g_frames = static_cast<Frame*>(VirtualAlloc(nullptr, sizeof(Frame) * kMaxFrames, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    g_flushNow = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    CloseHandle(CreateThread(nullptr, 0, Writer, nullptr, 0, nullptr));
    auto* b = base;
    const auto* nt = reinterpret_cast<IMAGE_NT_HEADERS64*>(b + *reinterpret_cast<int32_t*>(b + 0x3C));
    const auto& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    for (auto* d = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>(b + dir.VirtualAddress); d->Name; ++d) {
        if (lstrcmpiA(reinterpret_cast<char*>(b + d->Name), "USER32.dll")) continue;
        auto* names = reinterpret_cast<IMAGE_THUNK_DATA64*>(b + d->OriginalFirstThunk);
        auto* iat = reinterpret_cast<IMAGE_THUNK_DATA64*>(b + d->FirstThunk);
        for (; names->u1.AddressOfData; ++names, ++iat)
            if (!(names->u1.Ordinal & IMAGE_ORDINAL_FLAG64) && !strcmp(reinterpret_cast<IMAGE_IMPORT_BY_NAME*>(b + names->u1.AddressOfData)->Name, "PeekMessageW")) {
                DWORD old; VirtualProtect(&iat->u1.Function, 8, PAGE_READWRITE, &old);
                g_next = reinterpret_cast<PeekFn>(iat->u1.Function);
                InterlockedExchange64(reinterpret_cast<volatile LONG64*>(&iat->u1.Function), reinterpret_cast<LONG64>(&Hook));
                VirtualProtect(&iat->u1.Function, 8, old, &old);
                Log("[rig] ready");
            }
    }
    return 0;
}
// Runs before DllMain; the thread itself starts after DllMain has returned, when the fix is installed.
struct Auto { Auto() { wchar_t e[MAX_PATH]; GetModuleFileNameW(nullptr, e, MAX_PATH); if (wcsstr(e, L"Win64-Shipping")) CloseHandle(CreateThread(nullptr, 0, Late, nullptr, 0, nullptr)); } } g_auto;
}  // namespace

void EndScript(const char* why)
{
    Log("[rig] THE SCRIPT ENDS HERE: %s", why);
    for (int i = g_count - 1; i > g_at; --i) if (!_stricmp(g_lines[i].cmd, "quit")) { g_at = i - 1; return; }
}
}  // namespace rig
