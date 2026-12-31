// The rig's player: walks, looks, presses keys, opens menus, talks, fights - through the game's own input actions, key messages
// and UFunctions, so that what is measured is what a player causes. Commands are listed in HOWTO.md ("Playing").
#include "rig.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
using namespace ue;
namespace ue { bool ChildOf(const Object* c, const Object* b); }

namespace rig {
namespace {
Object *g_world, *g_pc, *g_pawn, *g_sel, *g_ret;
int g_worldNo = -1;

bool ClassIs(const Object* o, const char* n) { char t[256]; NameOf(ClassOf(o), t, sizeof t); return !strcmp(t, n); }
bool IsDefault(const Object* o) { char t[256]; NameOf(o, t, sizeof t); return !strncmp(t, "Default__", 9); }
bool IsActor(const Object* o) { const Object* l = At<Object*>(o, 0x20); return l && ClassIs(l, "Level"); }
Object* Instance(const char* cls)  // an object of this class (or one derived from it), the one of the current world first
{
    Object* c = FindClass(cls); if (!c) return nullptr;
    Object* any = nullptr;
    for (int i = 0, n = NumObjects(); i < n; ++i) {
        Object* o = Obj(i);
        if (!o || !ChildOf(ClassOf(o), c) || IsDefault(o)) continue;
        for (Object* q = o; q; q = At<Object*>(q, 0x20)) if (q == g_world) return o;
        any = o;
    }
    return any;
}
Vec Where(Object* actor) { Call c(actor, "K2_GetActorLocation"); c.Run(); return c.Get<Vec>("ReturnValue"); }
double Dist(const Vec& a, const Vec& b) { return sqrt((a.x - b.x) * (a.x - b.x) + (a.y - b.y) * (a.y - b.y) + (a.z - b.z) * (a.z - b.z)); }

// A target: pc, pawn, sel (the chosen actor), ret (what the last call returned), world, class:NAME, cdo:NAME, obj:NAME or a class
// name (its instance); each may be followed by .Property.Property
Object* Target(const char* s)
{
    char t[300]; snprintf(t, sizeof t, "%s", s);
    char* dot = strchr(t, '.'); if (dot) *dot++ = 0;
    Object* o = nullptr;
    if (!strcmp(t, "pc")) o = g_pc; else if (!strcmp(t, "pawn")) o = g_pawn; else if (!strcmp(t, "sel")) o = g_sel; else if (!strcmp(t, "ret")) o = g_ret;
    else if (!strcmp(t, "world")) o = g_world; else if (!strcmp(t, "null")) o = nullptr;
    else if (!strncmp(t, "class:", 6)) o = FindClass(t + 6);
    else if (!strncmp(t, "cdo:", 4)) { char d[300]; snprintf(d, sizeof d, "Default__%s", t + 4); o = Find(nullptr, d); }
    else if (!strncmp(t, "obj:", 4)) o = Find(nullptr, t + 4);
    else if (!strncmp(t, "mine:", 5)) {  // an object of this class that belongs to the player's character
        Object* c = FindClass(t + 5);
        for (int i = 0, n = NumObjects(); c && i < n && !o; ++i) { Object* x = Obj(i); if (!x || !ChildOf(ClassOf(x), c)) continue; for (Object* q = x; q; q = At<Object*>(q, 0x20)) if (q == g_pawn) o = x; }
    }
    else o = Instance(t);
    while (o && dot && *dot) {
        char* next = strchr(dot, '.'); if (next) *next++ = 0;
        const int off = Property(ClassOf(o), dot);
        if (off < 0) { Log("[play] no property %s", dot); return nullptr; }
        o = At<Object*>(o, static_cast<size_t>(off)); dot = next;
    }
    return o;
}
uint64_t MakeName(const char* s)
{
    static Object* lib = Find(nullptr, "Default__KismetStringLibrary");
    static wchar_t w[256]; MultiByteToWideChar(CP_UTF8, 0, s, -1, w, 256);
    Call c(lib, "Conv_StringToName"); c.Set("InString", Str{w, static_cast<int32_t>(lstrlenW(w)) + 1, 256}).Run();
    return c.Get<uint64_t>("ReturnValue");
}
void KindOf(const uint8_t* p, char* t, int cap) { Name(At<uint64_t>(At<const uint8_t*>(p, 8), 8), t, cap); }
bool Vec3(const char* s, Vec& v) { return sscanf(s, "%lf,%lf,%lf", &v.x, &v.y, &v.z) == 3; }
void SetParm(Call& c, const char* name, const char* val)
{
    const uint8_t* p = nullptr; int off = Property(c.fn, name, &p);
    if (off < 0) { char b[200]; snprintf(b, sizeof b, "%s", name); for (char* q = b; *q; ++q) if (*q == '_') *q = ' '; off = Property(c.fn, b, &p); }
    if (off < 0) { Log("[play] no parameter %s", name); return; }
    char k[64]; KindOf(p, k, sizeof k); uint8_t* at = c.parms + off; const int size = At<int32_t>(p, 0x34);
    static wchar_t w[4][300]; static int wi = 0;
    if (!strcmp(k, "BoolProperty")) *at = static_cast<uint8_t>(atoi(val) != 0);
    else if (!strcmp(k, "FloatProperty")) At<float>(at, 0) = static_cast<float>(atof(val));
    else if (!strcmp(k, "DoubleProperty")) At<double>(at, 0) = atof(val);
    else if (!strcmp(k, "NameProperty")) At<uint64_t>(at, 0) = MakeName(val);
    else if (!strcmp(k, "StrProperty")) { wi = (wi + 1) & 3; MultiByteToWideChar(CP_UTF8, 0, val, -1, w[wi], 300); At<Str>(at, 0) = {w[wi], static_cast<int32_t>(lstrlenW(w[wi])) + 1, 300}; }
    else if (!strcmp(k, "ObjectProperty") || !strcmp(k, "ClassProperty")) At<Object*>(at, 0) = Target(val);
    else if (!strcmp(k, "StructProperty")) {
        Vec v;
        if (size == 8) At<uint64_t>(at, 0) = MakeName(val);  // a gameplay tag
        else if (size == 24 && Vec3(val, v)) At<Vec>(at, 0) = v;
        else if (size == 96 && Vec3(val, v)) { memset(at, 0, 96); At<double>(at, 24) = 1; At<Vec>(at, 32) = v; At<Vec>(at, 64) = {1, 1, 1}; }
        else Log("[play] cannot set the struct %s (%d bytes)", name, size);
    }
    else if (size == 1) *at = static_cast<uint8_t>(atoi(val)); else if (size == 4) At<int32_t>(at, 0) = atoi(val); else if (size == 8) At<int64_t>(at, 0) = _atoi64(val);
}
void ShowParm(const char* name, const uint8_t* p, const uint8_t* at)
{
    char k[64], t[400] = ""; KindOf(p, k, sizeof k); const int size = At<int32_t>(p, 0x34);
    if (!strcmp(k, "ObjectProperty") || !strcmp(k, "ClassProperty")) { Object* o = At<Object*>(at, 0); if (o) { PathOf(o, t, sizeof t); char c[128]; NameOf(ClassOf(o), c, sizeof c); Log("[play]   %s = %s (%s)", name, t, c); } else Log("[play]   %s = null", name); }
    else if (!strcmp(k, "BoolProperty")) Log("[play]   %s = %d", name, *at & 1);
    else if (!strcmp(k, "FloatProperty")) Log("[play]   %s = %g", name, static_cast<double>(At<float>(at, 0)));
    else if (!strcmp(k, "DoubleProperty")) Log("[play]   %s = %g", name, At<double>(at, 0));
    else if (!strcmp(k, "NameProperty") || (!strcmp(k, "StructProperty") && size == 8)) { Name(At<uint64_t>(at, 0), t, sizeof t); Log("[play]   %s = %s", name, t); }
    else if (!strcmp(k, "StrProperty")) { const Str& s = At<Str>(at, 0); WideCharToMultiByte(CP_UTF8, 0, s.data ? s.data : L"", -1, t, sizeof t, nullptr, nullptr); Log("[play]   %s = \"%s\"", name, t); }
    else if (!strcmp(k, "ArrayProperty")) {
        const Str& a = At<Str>(at, 0); Log("[play]   %s: %d elements", name, a.num);
        char ik[64] = ""; const uint8_t* in = At<const uint8_t*>(p, 0x70); if (reinterpret_cast<uintptr_t>(in) < 0x100000) in = At<const uint8_t*>(p, 0x78); if (in) KindOf(in, ik, sizeof ik);
        if (!strcmp(ik, "ObjectProperty")) for (int i = 0; i < a.num && i < 200; ++i) if (Object* o = reinterpret_cast<Object**>(a.data)[i]) { char c[128]; NameOf(o, t, sizeof t); NameOf(ClassOf(o), c, sizeof c); Log("[play]     %d %s (%s)", i, t, c); }
    }
    else if (!strcmp(k, "StructProperty") && size == 24) { const Vec& v = At<Vec>(at, 0); Log("[play]   %s = %.0f,%.0f,%.0f", name, v.x, v.y, v.z); }
    else if (size == 4) Log("[play]   %s = %d", name, At<int32_t>(at, 0)); else if (size == 1) Log("[play]   %s = %d", name, *at);
    else Log("[play]   %s: %s, %d bytes", name, k, size);
}
// do TARGET FUNCTION [Param=Value ...]; "_" in a function's name stands for a blank when it is not found as written
void DoCall(const char* arg, bool quiet)
{
    char s[1000]; snprintf(s, sizeof s, "%s", arg);
    char* ctx = nullptr; char* tgt = strtok_s(s, " ", &ctx); char* fn = strtok_s(nullptr, " ", &ctx);
    if (!tgt || !fn) return;
    Object* o = Target(tgt); if (!o) { Log("[play] do: no target %s", tgt); return; }
    char f[200]; snprintf(f, sizeof f, "%s", fn);
    if (!FindFunction(ClassOf(o), f)) for (char* p = f; *p; ++p) if (*p == '_') *p = ' ';
    Call c(o, f); if (!c) return;
    while (char* a = strtok_s(nullptr, " ", &ctx)) if (char* eq = strchr(a, '=')) { *eq = 0; for (char* p = eq + 1; *p; ++p) if (*p == '~') *p = ' '; SetParm(c, a, eq + 1); }
    const int64_t t0 = lpf::Now(); c.Run(); const double ms = lpf::TicksToMs(lpf::Now() - t0);
    Log("[play] do %s: %.2f ms", arg, ms);
    g_ret = nullptr;
    for (const uint8_t* p = At<const uint8_t*>(c.fn, 0x50); p; p = At<const uint8_t*>(p, 0x18)) {
        const uint64_t fl = At<uint64_t>(p, 0x38);
        if (!(fl & 0x100)) continue;  // CPF_OutParm
        char n[128], k[64]; Name(At<uint64_t>(p, 0x20), n, sizeof n); KindOf(p, k, sizeof k);
        const uint8_t* at = c.parms + At<int32_t>(p, 0x44);
        if (!strcmp(k, "ObjectProperty")) g_ret = At<Object*>(at, 0);
        if (!quiet) ShowParm(n, p, at);
    }
}
void ShowProps(const char* arg)  // show TARGET [part of a name]
{
    char tgt[300] = "", part[100] = ""; sscanf(arg, "%299s %99s", tgt, part);
    Object* o = Target(tgt); if (!o) { Log("[play] show: no %s", tgt); return; }
    char t[400], c[128]; PathOf(o, t, sizeof t); NameOf(ClassOf(o), c, sizeof c); Log("[play] %s (%s)", t, c);
    int shown = 0; for (Object* s = ClassOf(o); s; s = At<Object*>(s, 0x40)) for (const uint8_t* p = At<const uint8_t*>(s, 0x50); p; p = At<const uint8_t*>(p, 0x18)) {
        char n[128]; Name(At<uint64_t>(p, 0x20), n, sizeof n);
        char low[128], lp[100]; snprintf(low, sizeof low, "%s", n); snprintf(lp, sizeof lp, "%s", part); _strlwr(low); _strlwr(lp);
        if (*part && !strstr(low, lp)) continue;
        if (++shown > 60) return;
        ShowParm(n, p, reinterpret_cast<uint8_t*>(o) + At<int32_t>(p, 0x44));
    }
}

// ---- input ----
HWND Window()
{
    static HWND w;
    if (!w) EnumThreadWindows(GetCurrentThreadId(), [](HWND h, LPARAM) -> BOOL { RECT r; if (IsWindowVisible(h) && GetClientRect(h, &r) && r.right > 300) { w = h; return FALSE; } return TRUE; }, 0);
    return w;
}
UINT KeyCode(const char* n)
{
    if (n[1] == 0) return static_cast<UINT>(toupper(static_cast<unsigned char>(*n)));
    static const struct { const char* n; UINT vk; } k[] = {{"Escape", VK_ESCAPE}, {"Tab", VK_TAB}, {"Space", VK_SPACE}, {"SpaceBar", VK_SPACE}, {"Enter", VK_RETURN}, {"Up", VK_UP}, {"Down", VK_DOWN}, {"Left", VK_LEFT}, {"Right", VK_RIGHT},
        {"LeftShift", VK_SHIFT}, {"LeftControl", VK_CONTROL}, {"One", '1'}, {"Two", '2'}, {"Three", '3'}, {"Four", '4'}, {"Five", '5'}, {"F5", VK_F5}, {"F9", VK_F9}, {"BackSpace", VK_BACK}, {"PageDown", VK_NEXT}, {"PageUp", VK_PRIOR}};
    for (const auto& e : k) if (!_stricmp(e.n, n)) return e.vk;
    return 0;
}
void PostKey(UINT vk, bool down)
{
    const LPARAM scan = static_cast<LPARAM>(MapVirtualKeyW(vk, MAPVK_VK_TO_VSC)) << 16;
    const LPARAM ext = vk == VK_UP || vk == VK_DOWN || vk == VK_LEFT || vk == VK_RIGHT || vk == VK_NEXT || vk == VK_PRIOR ? 1 << 24 : 0;
    PostMessageW(Window(), down ? WM_KEYDOWN : WM_KEYUP, vk, 1 | scan | ext | (down ? 0 : static_cast<LPARAM>(0xC0000000)));
}
struct Held { char name[48]; Object* action; Vec v; int type; double until; };  // an input action that is held; until: seconds left, <0 = until released
Held g_held[16];
void Hold(const char* name, const Vec& v, double secs)
{
    Held* h = nullptr;
    for (auto& e : g_held) if (!strcmp(e.name, name)) h = &e;
    if (!h) for (auto& e : g_held) if (!*e.name) { h = &e; break; }
    if (!h) return;
    Object* a = Find("InputAction", name); if (!a) { Log("[play] no input action %s", name); return; }
    *h = {}; snprintf(h->name, sizeof h->name, "%s", name); h->action = a; h->v = v; h->until = secs; h->type = Get<uint8_t>(a, "ValueType");
}
void Release(const char* name) { for (auto& e : g_held) if (!strcmp(name, "all") || !strcmp(e.name, name)) e = {}; }
void Inject()
{
    static Object *sub, *fn; static int world = -1;
    bool any = false; for (auto& e : g_held) any |= *e.name != 0;
    if (!any) return;
    if (world != g_worldNo) { world = g_worldNo; sub = Instance("EnhancedInputLocalPlayerSubsystem"); fn = FindFunction(FindClass("EnhancedInputSubsystemInterface"), "InjectInputForAction"); if (!sub || !fn) Log("[play] no input subsystem"); }
    if (!sub || !fn) return;
    for (auto& e : g_held) if (*e.name) {
        static Call c; c.self = sub; c.fn = fn; memset(c.parms, 0, 256);
        const int o = c.Off("RawValue"); c.Set("Action", e.action); At<Vec>(c.parms, static_cast<size_t>(o)) = e.v; c.parms[o + 24] = static_cast<uint8_t>(e.type);
        c.Run();
    }
}

double g_yaw = 0, g_pitch = -8, g_spin = 0; bool g_steer = false, g_god = false;
void Look() { static Call c; static Object* of; static int w = -1; if (of != g_pc || w != g_worldNo) { of = g_pc; w = g_worldNo; c = Call(g_pc, "SetControlRotation"); } const Vec r = {g_pitch, g_yaw, 0}; c.Set("NewRotation", r).Run(); }
void Face(const Vec& p) { const Vec a = Where(g_pawn); g_yaw = atan2(p.y - a.y, p.x - a.x) * 57.29577951; g_pitch = atan2(p.z - a.z, sqrt((p.x - a.x) * (p.x - a.x) + (p.y - a.y) * (p.y - a.y))) * 57.29577951; Look(); }
void AimAt(const Vec& p)  // turns until the camera (it stands beside the character) points at p; to be called every frame
{
    Object* cm = Get<Object*>(g_pc, "PlayerCameraManager"); Call c(cm, "GetCameraLocation"); c.Run(); const Vec a = c.Get<Vec>("ReturnValue");
    g_yaw = atan2(p.y - a.y, p.x - a.x) * 57.29577951; g_pitch = atan2(p.z - a.z, sqrt((p.x - a.x) * (p.x - a.x) + (p.y - a.y) * (p.y - a.y))) * 57.29577951; Look();
}
Vec Centre(Object* a)  // the middle of what is seen of an actor (its own place is often at its foot)
{
    Call c(a, "GetActorBounds"); if (!c) return Where(a);
    c.Set("bOnlyCollidingComponents", false).Run();
    const Vec o = c.Get<Vec>("Origin"), e = c.Get<Vec>("BoxExtent"), w = Where(a);
    return e.x + e.y + e.z > 1 && Dist(o, w) < 1000 ? o : w;
}
bool GroundAt(const Vec& p, double up, double down, double& z)
{
    static Object* lib = Find(nullptr, "Default__KismetSystemLibrary");
    static Call c(lib, "LineTraceSingle"); static const uint8_t* hp = nullptr; static int oHit = -1, oImpact = -1;
    if (!hp) { oHit = Property(c.fn, "OutHit", &hp); oImpact = Property(At<Object*>(hp, 0x70), "ImpactPoint"); }
    memset(c.parms, 0, sizeof c.parms);
    Vec a = p, b = p; a.z += up; b.z -= down;
    c.Set("WorldContextObject", g_pawn).Set("Start", a).Set("End", b).Set("TraceChannel", static_cast<uint8_t>(0)).Set("bIgnoreSelf", true).Run();
    if (!c.Get<bool>("ReturnValue")) return false;
    z = At<Vec>(c.parms, static_cast<size_t>(oHit + oImpact)).z; return true;
}
void Put(const Vec& p, bool move)  // the real pawn at p; move = false: hangs there
{
    Call(g_pawn, "K2_SetActorLocation").Set("NewLocation", p).Set("bSweep", false).Set("bTeleport", true).Run();
    Object* m = Get<Object*>(g_pawn, "CharacterMovement"); if (!m) return;
    if (move) { Call(g_pawn, "SetActorEnableCollision").Set("bNewActorEnableCollision", true).Run(); Call(m, "SetMovementMode").Set("NewMovementMode", static_cast<uint8_t>(3)).Run(); }
    else { Call(m, "StopMovementImmediately").Run(); Call(m, "DisableMovement").Run(); }
}
bool Streamed() { static Object* wp; static int w = -1; if (w != g_worldNo) { w = g_worldNo; wp = Instance("WorldPartitionSubsystem"); } if (!wp) return true; Call c(wp, "IsAllStreamingCompleted"); return c.Run() && c.Get<bool>("ReturnValue"); }

void Actors(const char* cls, double within, const char* part, int nth, bool list, bool alive = false)
{
    struct Hit { Object* o; double d; }; static Hit h[4000]; int n = 0;
    Object* c = FindClass(cls); if (!c) { Log("[play] no class %s", cls); return; }
    const Vec me = Where(g_pawn);
    for (int i = 0, all = NumObjects(); i < all && n < 4000; ++i) {
        Object* o = Obj(i);
        if (!o || o == g_pawn || !ChildOf(ClassOf(o), c)) continue;
        if (IsDefault(o)) continue;
        Object* actor = o; while (actor && !IsActor(actor)) actor = At<Object*>(actor, 0x20);
        if (!actor) continue;
        char t[400]; PathOf(o, t, sizeof t); if (*part && !strstr(t, part)) continue;
        if (At<int32_t>(actor, 8) & 0x40000000) continue;
        if (alive) { Call al(actor, "IsAlive"); if (al && al.Run() && !al.Get<bool>("ReturnValue")) continue; }
        const double d = Dist(me, Where(actor)); if (d <= within) h[n++] = {o, d};
    }
    for (int i = 0; i < n && i < 40; ++i) { int b = i; for (int j = i + 1; j < n; ++j) if (h[j].d < h[b].d) b = j; const Hit x = h[i]; h[i] = h[b]; h[b] = x; }
    if (list) { Log("[play] %d x %s", n, cls); for (int i = 0; i < n && i < 40; ++i) { char t[128], k[128]; NameOf(h[i].o, t, sizeof t); NameOf(ClassOf(h[i].o), k, sizeof k); Object* a = h[i].o; while (!IsActor(a)) a = At<Object*>(a, 0x20); const Vec p = Where(a); Log("[play]   %.0f: %s (%s) at %.0f,%.0f,%.0f", h[i].d, t, k, p.x, p.y, p.z); } return; }
    g_sel = nth < n ? h[nth].o : nullptr;
    char t[300] = "none"; if (g_sel) PathOf(g_sel, t, sizeof t);
    Log("[play] selected %s: %s, %.0f away (%d there)", cls, t, g_sel ? h[nth].d : 0, n);
}
Object* SelActor() { Object* a = g_sel; while (a && !IsActor(a)) a = At<Object*>(a, 0x20); return a; }
int g_menus = 0; char g_menuName[128] = "";  // what the last look found open besides the game's own HUD
void Ui(bool quiet = false)  // the menus that are active
{
    g_menus = 0; g_menuName[0] = 0;
    Object* c = FindClass("CommonActivatableWidget"); static int off = -1; static uint8_t mask = 0; const uint8_t* p = nullptr;
    if (off < 0) { off = Property(c, "bIsActive", &p); if (off >= 0) { off += p[0x71]; mask = p[0x72]; } Log("[play] bIsActive at %X mask %X", off, mask); }
    int n = 0;
    for (int i = 0, all = NumObjects(); i < all; ++i) { Object* o = Obj(i); if (!o || !ChildOf(ClassOf(o), c) || IsDefault(o)) continue; ++n; if (off >= 0 && At<uint8_t>(o, static_cast<size_t>(off)) & mask) { char t[400]; PathOf(o, t, sizeof t); char k[128]; NameOf(ClassOf(o), k, sizeof k); const char* s = strstr(t, "GameInstance"); if (strcmp(k, "W_NarrativeMenu_GameHUD_C")) { ++g_menus; snprintf(g_menuName, sizeof g_menuName, "%s", k); } if (!quiet) Log("[play]   active: %s  %s", k, s ? s : t); } }
    if (!quiet) Log("[play] %d activatable widgets exist", n);
}
FILE* g_live; char g_liveLine[1000];
}  // namespace

void PlayFrame(Object* world, Object* pc, Object* pawn, int worldNo, double dt)
{
    g_world = world; g_pc = pc; g_pawn = pawn;
    if (worldNo != g_worldNo) { g_worldNo = worldNo; g_sel = g_ret = nullptr; Release("all"); g_steer = false; g_spin = 0; }
    if (!pawn || !pc) return;
    if (g_spin != 0) { g_yaw += g_spin * dt; if (g_yaw > 180) g_yaw -= 360; Look(); }
    Inject();
    for (auto& e : g_held) if (*e.name && e.until >= 0 && (e.until -= dt) < 0) e = {};
    if (g_god) { static Call c; static Object* of; if (of != pawn) { of = pawn; c = Call(pawn, "RestoreVitals"); } static double t = 0; if ((t += dt) > 0.5) { t = 0; c.Run(); } }
}

// Returns false when the command is not one of these; done = finished.
bool PlayDo(const char* cmd, const char* arg, double secs, double, int& step, bool& done)
{
    auto is = [&](const char* s) { return !_stricmp(cmd, s); };
    done = true;
    if (is("do")) { DoCall(arg, false); return true; }
    if (is("show")) { ShowProps(arg); return true; }
    if (is("keys")) {
        for (int i = 0, n = NumObjects(); i < n; ++i) { Object* o = Obj(i); if (!o || !ClassIs(o, "InputMappingContext") || IsDefault(o)) continue;
            char t[200]; NameOf(o, t, sizeof t); Log("[play] %s", t);
            Str a = At<Str>(o, 0x28); if (!a.num) a = At<Str>(o, 0x38);
            for (int k = 0; k < a.num; ++k) { uint8_t* m = reinterpret_cast<uint8_t*>(a.data) + k * 0x50; char x[128], y[128]; NameOf(At<Object*>(m, 0x20), x, sizeof x); Name(At<uint64_t>(m, 0x28), y, sizeof y); Log("[play]   %s = %s", x, y); } }
        return true;
    }
    if (is("key")) {  // key NAME [SECONDS]: a key press through the window's messages
        char n[32] = ""; double s = 0.06; sscanf(arg, "%31s %lf", n, &s); const UINT vk = KeyCode(n);
        if (!vk) { Log("[play] no key %s", n); return true; }
        if (step == 0) { PostKey(vk, true); step = 1; Log("[play] key %s", n); done = false; return true; }
        if (secs < s) { done = false; return true; }
        PostKey(vk, false); return true;
    }
    if (is("click")) {  // click X Y (0..1 of the window): a left click through the window's messages, the real cursor stays where it is
        double x = 0.5, y = 0.5; sscanf(arg, "%lf %lf", &x, &y); RECT r; GetClientRect(Window(), &r);
        const LPARAM at = MAKELPARAM(static_cast<int>(x * r.right), static_cast<int>(y * r.bottom));
        if (step == 0) { PostMessageW(Window(), WM_LBUTTONDOWN, MK_LBUTTON, at); step = 1; Log("[play] key click %.2f %.2f (window %ld x %ld)", x, y, r.right, r.bottom); done = false; return true; }
        if (secs < 0.06) { done = false; return true; }
        PostMessageW(Window(), WM_LBUTTONUP, 0, at); return true;
    }
    if (is("hold")) { char n[48] = ""; Vec v = {1, 0, 0}; sscanf(arg, "%47s %lf %lf %lf", n, &v.x, &v.y, &v.z); Hold(n, v, -1); return true; }
    if (is("release")) { Release(*arg ? arg : "all"); return true; }
    if (is("tap")) { char n[48] = ""; double s = 0.1; sscanf(arg, "%47s %lf", n, &s); if (step == 0) { step = 1; Log("[play] tap %s", arg); Hold(n, {1, 0, 0}, s); } done = secs > s; return true; }
    if (is("look")) { sscanf(arg, "%lf %lf", &g_yaw, &g_pitch); Look(); return true; }
    if (is("spin")) { double v = 90, s = 4; sscanf(arg, "%lf %lf", &v, &s); g_spin = v; if (secs < s) { done = false; return true; } g_spin = 0; return true; }
    if (is("god")) { g_god = atoi(arg) != 0; return true; }
    if (is("tele")) {  // tele X,Y,Z: puts the real character there and waits for the world
        static Vec p; double z;
        if (step == 0) {  // "tele sel [DISTANCE]": next to the selected actor
            if (!strncmp(arg, "sel", 3)) { Object* a = SelActor(); if (!a) { Log("[play] tele: nothing selected"); return true; } p = Where(a); p.x += arg[3] ? atof(arg + 3) : 400; }
            else if (!Vec3(arg, p)) return true;
            step = 1; p.z += 300;
        }
        if (secs < 1.5 || (!Streamed() && secs < 45)) { Put(p, false); done = false; return true; }
        if (GroundAt(p, 1500, 8000, z)) p.z = z + 120; else Log("[play] tele: no ground");
        Put(p, true); Log("[play] at %.0f,%.0f,%.0f after %.1f s", p.x, p.y, p.z, secs); return true;
    }
    if (is("settle")) {  // settle SECONDS: waits until the world around the character is loaded (at least 1 s, at most SECONDS)
        if (secs < 1 || (!Streamed() && secs < atof(arg))) { done = false; return true; }
        const Vec p = Where(g_pawn); Log("[play] settled after %.1f s at %.0f,%.0f,%.0f%s", secs, p.x, p.y, p.z, Streamed() ? "" : " (still loading)"); return true;
    }
    if (is("real")) { const Vec p = Where(g_pawn); Put(p, true); return true; }
    if (is("where")) { const Vec p = Where(g_pawn); Call c(g_pc, "GetControlRotation"); c.Run(); const Vec r = c.Get<Vec>("ReturnValue"); Log("[play] at %.0f,%.0f,%.0f looking %.0f %.0f", p.x, p.y, p.z, r.y, r.x); return true; }
    if (is("walk") || is("sprint")) {  // walk SECONDS X,Y,Z ...: on foot (or mounted) towards the points, jumps when stuck
        static Vec pts[32]; static int n, at; static double limit; static Vec last; static double lastAt; static double way;
        if (step == 0) { char* e; limit = strtod(arg, &e); n = at = 0; while (*e && n < 32) { while (*e == ' ') ++e; if (!Vec3(e, pts[n])) break; ++n; while (*e && *e != ' ') ++e; } step = 1; last = Where(g_pawn); lastAt = 0; way = 0; }
        const Vec p = Where(g_pawn);
        while (at < n && sqrt((pts[at].x - p.x) * (pts[at].x - p.x) + (pts[at].y - p.y) * (pts[at].y - p.y)) < 250) ++at;
        if (at >= n || secs > limit) { Release("IA_Move"); Release("IA_Sprint"); Log("[play] %s ended at %.0f,%.0f,%.0f after %.1f s, %.0f units, %s", cmd, p.x, p.y, p.z, secs, way, at >= n ? "arrived" : "time over"); return true; }
        double want = atan2(pts[at].y - p.y, pts[at].x - p.x) * 57.29577951, turn = want - g_yaw; while (turn > 180) turn -= 360; while (turn < -180) turn += 360;
        g_yaw += turn * 0.06; g_pitch = -8; Look();
        Hold("IA_Move", {0, 1, 0}, -1); if (is("sprint")) Hold("IA_Sprint", {1, 0, 0}, -1);
        if (secs - lastAt > 1) { const double d = Dist(p, last); way += d; if (d < 60) { Hold("IA_Jump", {1, 0, 0}, 0.2); g_yaw += 50; } last = p; lastAt = secs; }
        done = false; return true;
    }
    if (is("list") || is("nearest") || is("living")) {  // living CLASS [N]: as nearest, but only those the game calls alive
        char c[128] = "Actor", part[128] = ""; double r = is("list") ? 20000 : 1e9; int k = 0;
        if (is("list")) sscanf(arg, "%127s %lf %127s", c, &r, part); else sscanf(arg, "%127s %d %127s", c, &k, part);
        Actors(c, r, part, k, is("list"), is("living")); return true;
    }
    if (is("select")) { g_sel = Target(arg); char t[300] = "none"; if (g_sel) PathOf(g_sel, t, sizeof t); Log("[play] selected %s", t); return true; }
    if (is("approach")) {  // approach [DISTANCE [f|i]]: stand next to the selected actor and aim the camera at it. f: in front of it. i: tries up to four sides until the game offers something to interact with
        Object* a = SelActor(); if (!a) { Log("[play] approach: nothing selected"); return true; }
        double d = 150; char side = 0; sscanf(arg, "%lf %c", &d, &side); double z; static Vec dir0;
        const double per = 1.2; int k = side == 'i' ? static_cast<int>(secs / per) : 0; if (k > 3) k = 3;
        const Vec t = Centre(a);
        if (step != k + 1) {
            if (step == 0) {
                const Vec me = Where(g_pawn); dir0 = {me.x - t.x, me.y - t.y, 0}; const double l = sqrt(dir0.x * dir0.x + dir0.y * dir0.y);
                if (side == 'f' || l < d * 0.5) { Call c(a, "GetActorForwardVector"); c.Run(); dir0 = c.Get<Vec>("ReturnValue"); } else { dir0.x /= l; dir0.y /= l; }
            }
            step = k + 1;
            const double ang = k * 1.5707963; const Vec dir = {dir0.x * cos(ang) - dir0.y * sin(ang), dir0.x * sin(ang) + dir0.y * cos(ang), 0};
            Vec q = {t.x + dir.x * d, t.y + dir.y * d, t.z}; if (GroundAt(q, 150, 1500, z)) q.z = z + 100; Put(q, true); Face(t);
        }
        AimAt(t);
        char n[300] = "nothing"; bool seen = false; const double in = secs - k * per;
        if (in > 0.7) { Object* ic = Get<Object*>(g_pc, "InteractionComponent"); if (ic) { Call c(ic, "GetViewedInteractable"); c.Run(); if (Object* v = c.Get<Object*>("ReturnValue")) { PathOf(v, n, sizeof n); seen = true; } } }
        done = side == 'i' ? seen || secs > 4 * per : secs > 1.2;
        if (done) { const char* e = strstr(n, "PersistentLevel."); Log("[play] approached, %.0f away, side %d, looking at %s", Dist(Where(a), Where(g_pawn)), k, e ? e + 16 : n); }
        return true;
    }
    if (is("aim")) { Object* a = SelActor(); if (a) AimAt(Centre(a)); done = !a || secs > (*arg ? atof(arg) : 0.5); return true; }  // aim [SECONDS]: keep the camera on the selected actor
    if (is("hostile") || is("friendly")) {  // hostile [N] / friendly [N]: selects the N-th nearest living creature (hostile) or person (friendly). The game calls no creature hostile before it is struck, so it is told by kind: people are BP_NarrativeNPC_C itself, creatures are everything else
        Object* c = FindClass("NarrativeNPCCharacter"); const int nth = atoi(arg); const Vec me = Where(g_pawn); const bool want = is("hostile");
        struct Hit { Object* o; double d; }; static Hit h[512]; int n = 0;
        for (int i = 0, all = NumObjects(); c && i < all && n < 512; ++i) {
            Object* o = Obj(i);
            if (!o || !ChildOf(ClassOf(o), c) || IsDefault(o) || !IsActor(o) || At<int32_t>(o, 8) & 0x40000000) continue;
            if (ClassIs(o, "BP_NarrativeNPC_C") == want) continue;
            const double d = Dist(me, Where(o));
            if (want) {  // a creature within 90 m; the giant trees are of this kind too, and standing on one kills the character
                char kind[128] = ""; NameOf(ClassOf(o), kind, sizeof kind);
                if (d > 9000 || strstr(kind, "Tree")) continue;
            }
            Call al(o, "IsAlive"); if (al && al.Run() && !al.Get<bool>("ReturnValue")) continue;
            h[n++] = {o, d};
        }
        if (nth >= n && secs < 8) { done = false; return true; }  // creatures appear a moment after the place is reached
        for (int i = 0; i < n && i <= nth; ++i) { int b = i; for (int j = i + 1; j < n; ++j) if (h[j].d < h[b].d) b = j; const Hit x = h[i]; h[i] = h[b]; h[b] = x; }
        g_sel = nth < n ? h[nth].o : nullptr;
        char t[300] = "none", k[128] = ""; if (g_sel) { NameOf(g_sel, t, sizeof t); NameOf(ClassOf(g_sel), k, sizeof k); }
        Log("[play] selected %s: %s (%s), %.0f away (%d such and alive)", cmd, t, k, g_sel ? h[nth].d : 0, n);
        return true;
    }
    if (is("viewtarget")) {  // viewtarget sel|pc|pawn: the camera on the selected actor (as on a mount), on the controller (no pawn, as in a film), back on the player
        Object* to = !strcmp(arg, "sel") ? SelActor() : !strcmp(arg, "pc") ? g_pc : g_pawn;
        Call c(g_pc, "SetViewTargetWithBlend");
        const bool ran = to && c && c.Set("NewViewTarget", to).Set("BlendTime", 0.0f).Run();
        Log("[play] viewtarget %s: %s", arg, ran ? "ok" : "FAILED"); return true;
    }
    if (is("untilpeace")) {  // untilpeace SECONDS: waits until the game says that the fight is over (the autosave after a fight follows it)
        static Object* sub; static int w = -1; if (w != g_worldNo) { w = g_worldNo; sub = Instance("HFAutoSaveSubsystem"); }
        bool in = false; if (sub) { Call c(sub, "IsInCombat"); in = c && c.Run() && c.Get<bool>("ReturnValue"); }
        if (in && secs < atof(arg)) { done = false; return true; }
        Log("[play] %s after %.1f s", in ? "still in combat" : "combat is over", secs); return true;
    }
    if (is("fight")) {  // fight SECONDS: keeps facing the selected actor and strikes, until it is down or the time is over
        Object* a = SelActor();
        bool down = false; if (a && step != static_cast<int>(secs / 0.6)) { Call al(a, "IsAlive"); down = al && al.Run() && !al.Get<bool>("ReturnValue"); }
        if (!a || down || secs > atof(arg)) { Release("IA_Attack"); Log("[play] fight ended after %.1f s: %s", secs, !a ? "no target" : down ? "the target is down" : "time over"); return true; }
        const Vec t = Where(a), me = Where(g_pawn); AimAt(t);
        if (Dist(t, me) > 170) Hold("IA_Move", {0, 1, 0}, 0.1);
        if (static_cast<int>(secs / 0.6) != step) { step = static_cast<int>(secs / 0.6); Hold("IA_Attack", {1, 0, 0}, 0.15); }
        if (At<int32_t>(a, 8) & 0x40000000) g_sel = nullptr;
        done = false; return true;
    }
    if (is("face")) { if (Object* a = SelActor()) Face(Where(a)); return true; }
    if (is("travel")) {  // travel N: fast travel to the N-th nearest place that allows it
        Object* cls = FindClass("POIActor"); int skip = atoi(arg); const Vec me = Where(g_pawn); Object* best = nullptr;
        for (double from = 0;; ) {
            best = nullptr; double bd = 1e18;
            for (int i = 0, n = NumObjects(); i < n; ++i) { Object* o = Obj(i); if (!o || ClassOf(o) != cls || IsDefault(o) || !IsActor(o) || At<int32_t>(o, 8) & 0x40000000 || !Get<bool>(o, "bSupportsFastTravel")) continue; const double d = Dist(me, Where(o)); if (d > from && d < bd && d > 3000) { bd = d; best = o; } }
            if (!best) break;
            from = bd; if (skip-- > 0) continue;
            Call c(Find(nullptr, "Default__HFFastTravelLibrary"), "RequestFastTravelToPOI"); c.Set("Player", g_pc).Set("Destination", best).Run();
            const Vec p = Where(best); const bool ok = c.Get<bool>("ReturnValue"); Log("[play] key travel to %.0f,%.0f,%.0f (%.0f away): %s", p.x, p.y, p.z, bd, ok ? "accepted" : "refused"); if (ok) break;
        }
        if (!best) Log("[play] travel: no place"); return true;
    }
    if (is("ui")) { Ui(*arg == 'q'); return true; }  // ui [q]: looks which menus are open (q: without listing them)
    if (is("escif")) {  // escif: Escape, but only if the last "ui" or "back" saw a menu open (Escape with nothing open opens the pause menu)
        if (!g_menus) { Log("[play] escif: no menu was open, nothing pressed"); return true; }
        if (step == 0) { PostKey(VK_ESCAPE, true); step = 1; Log("[play] key Escape (%s)", g_menuName); done = false; return true; }
        if (secs < 0.06) { done = false; return true; }
        PostKey(VK_ESCAPE, false); g_menus = 0; return true;
    }
    if (is("back")) {  // back [N]: closes the menus that are open, with Escape, at most N times (3); presses nothing when none is open
        const int most = *arg ? atoi(arg) : 3, k = static_cast<int>(secs / 0.9); static bool held;
        if (step == 0) { step = 1; held = false; }
        if (held && secs - (step - 2) * 0.9 > 0.06) { PostKey(VK_ESCAPE, false); held = false; }
        if (k + 2 > step) {  // one look, and maybe one press, every 0.9 s
            step = k + 2; Ui(true);
            if (strstr(g_menuName, "Menu_Failed")) { EndScript("the character is dead (the game shows W_NarrativeMenu_Failed_C)"); return true; }
            if (!g_menus) { if (k) Log("[play] back: closed after %d x Escape", k); return true; }
            if (k >= most) { Log("[play] back: %s is STILL OPEN after %d x Escape", g_menuName, k); return true; }
            PostKey(VK_ESCAPE, true); held = true; Log("[play] back: Escape for %s", g_menuName);
        }
        done = false; return true;
    }
    if (is("live")) {  // live SECONDS: takes commands from OUT\live.txt as they are written, until "endlive"
        if (step == 0) { char p[MAX_PATH]; snprintf(p, sizeof p, "%s\\live.txt", g_out); fclose(fopen(p, "ab")); g_live = _fsopen(p, "rb", 0x40); step = 1; Log("[play] live, %s s", arg); }
        done = secs > atof(arg); return true;
    }
    return false;
}
// The next command of live.txt, or null. Whole lines only.
const char* PlayLive()
{
    if (!g_live) return nullptr;
    const long at = ftell(g_live); clearerr(g_live);
    if (!fgets(g_liveLine, sizeof g_liveLine, g_live) || !strchr(g_liveLine, '\n')) { fseek(g_live, at, SEEK_SET); return nullptr; }
    return g_liveLine;
}
}  // namespace rig
