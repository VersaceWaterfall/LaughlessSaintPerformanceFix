#include "ue.h"
#include <stdio.h>
#include <stdlib.h>

namespace ue {
uint8_t* base;
namespace {
// UObject / UStruct / UFunction / FField / FProperty of this build
constexpr size_t kClass = 0x10, kName = 0x18, kOuter = 0x20;
constexpr size_t kSuper = 0x40, kChildren = 0x48, kProps = 0x50, kSize = 0x58, kFieldNext = 0x28;
constexpr size_t fNext = 0x18, fName = 0x20;
constexpr size_t pElem = 0x34, pFlags = 0x38, pOffset = 0x44;

bool Peek(const void* p, void* out, size_t n)
{
    SIZE_T got = 0;
    return p && ReadProcessMemory(GetCurrentProcess(), p, out, n, &got) && got == n;
}
void Utf8(const wchar_t* w, int n, char* out, int cap) { const int r = WideCharToMultiByte(CP_UTF8, 0, w, n, out, cap - 1, nullptr, nullptr); out[r > 0 ? r : 0] = 0; }
}  // namespace

int NumObjects() { return At<int32_t>(base, rva::kObjects + 8); }
Object* Obj(int i)
{
    uint8_t* chunk = At<uint8_t**>(base, rva::kObjects)[i >> 16];
    return chunk ? At<Object*>(chunk, static_cast<size_t>(i & 0xFFFF) * 24 + 8) : nullptr;
}

void Name(uint64_t n, char* out, int cap)
{
    const uint32_t id = static_cast<uint32_t>(n), num = static_cast<uint32_t>(n >> 32);
    out[0] = 0;
    const uint8_t* block = At<uint8_t*>(base, rva::kNames + 0x10 + (id >> 16) * 8ull);
    if (!block) { snprintf(out, static_cast<size_t>(cap), "<bad name %X>", id); return; }
    const uint8_t* e = block + (id & 0xFFFF) * 2;
    const uint16_t h = At<uint16_t>(e, 0);
    const int len = h >> 6;
    if (h & 1) Utf8(reinterpret_cast<const wchar_t*>(e + 2), len, out, cap);
    else { const int k = len < cap - 1 ? len : cap - 1; memcpy(out, e + 2, static_cast<size_t>(k)); out[k] = 0; }
    if (num) { const size_t l = strlen(out); snprintf(out + l, static_cast<size_t>(cap) - l, "_%u", num - 1); }
}
void NameOf(const Object* o, char* out, int cap) { if (o) Name(At<uint64_t>(o, kName), out, cap); else snprintf(out, static_cast<size_t>(cap), "None"); }
Object* ClassOf(const Object* o) { return At<Object*>(o, kClass); }
void PathOf(const Object* o, char* out, int cap)
{
    const Object* chain[16]; int n = 0;
    for (; o && n < 16; o = At<Object*>(o, kOuter)) chain[n++] = o;
    int len = 0; out[0] = 0;
    while (n-- && len < cap - 2) { char t[512]; NameOf(chain[n], t, sizeof t); len += snprintf(out + len, static_cast<size_t>(cap - len), "%s%s", t, n ? "." : ""); if (len >= cap) break; }
}
bool ChildOf(const Object* c, const Object* b) { for (int i = 0; c && i < 64; ++i, c = At<Object*>(c, kSuper)) if (c == b) return true; return false; }
bool IsA(const Object* o, const char* cls)
{
    char t[256]; int i = 0;
    for (const Object* c = o ? ClassOf(o) : nullptr; c && i < 64; ++i, c = At<Object*>(c, kSuper)) { NameOf(c, t, sizeof t); if (!strcmp(t, cls)) return true; }
    return false;
}
Object* Find(const char* cls, const char* name)
{
    char t[512];
    const int n = NumObjects();
    for (int i = 0; i < n; ++i) {
        Object* o = Obj(i);
        if (!o) continue;
        NameOf(o, t, sizeof t);
        if (strcmp(t, name)) continue;
        NameOf(ClassOf(o), t, sizeof t);
        if (!cls || !strcmp(t, cls)) return o;
    }
    return nullptr;
}
Object* FindClass(const char* name)
{
    char t[512];
    const int n = NumObjects();
    for (int i = 0; i < n; ++i) {
        Object* o = Obj(i);
        if (!o) continue;
        NameOf(o, t, sizeof t);
        if (strcmp(t, name)) continue;
        NameOf(ClassOf(o), t, sizeof t);
        const size_t l = strlen(t);
        if (l >= 5 && !strcmp(t + l - 5, "Class")) return o;  // Class, BlueprintGeneratedClass ends with it too
        if (strstr(t, "GeneratedClass")) return o;
    }
    return nullptr;
}
Object* Cdo(const Object* cls) { char t[512] = "Default__"; NameOf(cls, t + 9, 500); return Find(nullptr, t); }
Object* FindFunction(const Object* cls, const char* name)
{
    char t[512];
    for (int d = 0; cls && d < 64; ++d, cls = At<Object*>(cls, kSuper))
        for (Object* f = At<Object*>(cls, kChildren); f; f = At<Object*>(f, kFieldNext)) { NameOf(f, t, sizeof t); if (!strcmp(t, name)) return f; }
    return nullptr;
}
int Property(const Object* s, const char* name, const uint8_t** prop)
{
    char t[512];
    for (int d = 0; s && d < 64; ++d, s = At<Object*>(s, kSuper))
        for (const uint8_t* p = At<const uint8_t*>(s, kProps); p; p = At<const uint8_t*>(p, fNext)) {
            Name(At<uint64_t>(p, fName), t, sizeof t);
            if (!_stricmp(t, name)) { if (prop) *prop = p; return At<int32_t>(p, pOffset); }
        }
    return -1;
}

bool SetBool(Object* o, const char* name, bool v)
{
    const uint8_t* p = nullptr;
    const int off = o ? Property(ClassOf(o), name, &p) : -1;
    if (off < 0) { Log("[rig] no property %s", name); return false; }
    const uint8_t byteOff = p[0x71], mask = p[0x72];  // FBoolProperty: FieldSize, ByteOffset, ByteMask, FieldMask
    uint8_t& b = At<uint8_t>(o, static_cast<size_t>(off) + byteOff);
    b = static_cast<uint8_t>(v ? b | mask : b & ~mask);
    return true;
}

Call::Call(Object* o, const char* name) : self(o), fn(o ? FindFunction(ClassOf(o), name) : nullptr)
{
    memset(parms, 0, sizeof parms);
    if (!fn) { char t[256] = "null"; if (o) NameOf(ClassOf(o), t, sizeof t); Log("[rig] no function %s on %s", name, t); }
    else if (At<int32_t>(fn, kSize) > static_cast<int>(sizeof parms)) { Log("[rig] %s: parameters too big", name); fn = nullptr; }
}
void Call::Miss(const char* p) const { char t[256] = "?"; if (fn) NameOf(fn, t, sizeof t); Log("[rig] %s has no parameter %s", t, p); }
bool Call::Run()
{
    if (!self || !fn) return false;
    using Fn = void (*)(Object*, Object*, void*);
    At<Fn>(*reinterpret_cast<void**>(self), kProcessEvent)(self, fn, parms);
    return true;
}

// ---- console variables ----
namespace {
struct CvarMap { uint8_t* data; int32_t num, max; uint32_t inlineBits[4]; uint32_t* bits; };
template <class F> void EachCvar(F f)
{
    void* cm = At<void*>(base, rva::kConsole);
    if (!cm) return;
    const CvarMap& m = At<CvarMap>(cm, 8);
    const uint32_t* bits = m.bits ? m.bits : m.inlineBits;
    for (int i = 0; i < m.num; ++i)
        if (bits[i >> 5] >> (i & 31) & 1) { const uint8_t* e = m.data + i * 32; f(At<const wchar_t*>(e, 0), At<Object*>(e, 16)); }
}
template <class R> R V(Object* c, size_t slot) { return reinterpret_cast<R (*)(Object*)>(At<void*>(*reinterpret_cast<void**>(c), slot))(c); }
void CvarString(Object* c, char* out, int cap)
{
    Str s = {};
    reinterpret_cast<Str* (*)(Object*, Str*)>(At<void*>(*reinterpret_cast<void**>(c), 0xD8))(c, &s);
    if (s.data && s.num > 0) { Utf8(s.data, s.num - 1, out, cap); reinterpret_cast<void (*)(void*)>(lpf::g_sites.free)(s.data); } else out[0] = 0;
    for (char* p = out; *p; ++p) if (*p == '\t' || *p == '\n' || *p == '\r') *p = ' ';
}
// Kind by vtable; ref = the value lives in a C++ global the variable points to.
struct Kind { uint32_t vt; const char* name; bool ref; };
const Kind kKinds[] = {{0x861C3F8, "int", true}, {0x861C518, "float", true}, {0x861C2D8, "bool", true}, {0x861C638, "string", true}, {0x861C758, "name", true},
                       {0x861BC20, "int", false}, {0x861C0A0, "string", false}};
}  // namespace
Object* FindCvar(const char* name)
{
    wchar_t w[256]; MultiByteToWideChar(CP_UTF8, 0, name, -1, w, 256);
    Object* r = nullptr;
    EachCvar([&](const wchar_t* n, Object* c) { if (n && !r && !lstrcmpiW(n, w)) r = c; });
    return r;
}
bool CvarText(const char* name, char* out, int cap)
{
    Object* c = FindCvar(name);
    if (!c || !V<void*>(c, 0x38)) { snprintf(out, static_cast<size_t>(cap), "<none>"); return false; }
    CvarString(c, out, cap);
    return true;
}
bool SetCvar(const char* name, const char* value)
{
    Object* c = FindCvar(name);
    if (!c || !V<void*>(c, 0x38)) { Log("[rig] no console variable %s", name); return false; }
    wchar_t w[256]; MultiByteToWideChar(CP_UTF8, 0, value, -1, w, 256);
    char before[256], after[256];
    CvarString(c, before, sizeof before);
    struct { uint32_t flags; uint32_t tag[2]; } ctx = {0x0E000000, {0, 0}};
    reinterpret_cast<void (*)(Object*, const wchar_t*, const void*)>(At<void*>(*reinterpret_cast<void**>(c), 0xB0))(c, w, &ctx);
    CvarString(c, after, sizeof after);
    Log("[rig] cvar %s: %s -> %s", name, before, after);
    return true;
}
void DumpCvars(const char* path)
{
    FILE* f = fopen(path, "wb");
    if (!f) return;
    static const char* setBy[] = {"Constructor", "Scalability", "GameSetting", "ProjectSetting", "SystemSettingsIni", "PluginLow", "DeviceProfile", "PluginHigh",
                                  "GameOverride", "ConsoleVariablesIni", "Hotfix", "Preview", "Commandline", "Code", "Console", "?"};
    fprintf(f, "name\tvalue\tset_by\tflags\ttype\tvalue_rva\tdefault\tobject\thelp\n");
    int n = 0;
    EachCvar([&](const wchar_t* name, Object* c) {
        if (!name || !c) return;
        char nm[300], val[400] = "", help[600] = "", def[128] = "";
        Utf8(name, -1, nm, sizeof nm);
        const uint32_t fl = V<uint32_t>(c, 0x20);
        const bool var = V<void*>(c, 0x38) != nullptr;
        const wchar_t* h = V<const wchar_t*>(c, 8);
        if (h) { const int l = static_cast<int>(lstrlenW(h)); Utf8(h, l < 180 ? l : 180, help, sizeof help); }
        for (char* p = help; *p; ++p) if (*p == '\t' || *p == '\n' || *p == '\r') *p = ' ';
        const uint32_t vt = static_cast<uint32_t>(At<uint8_t*>(c, 0) - base);
        const char* type = var ? V<bool>(c, 0x40) ? "bool" : V<bool>(c, 0x48) ? "int" : V<bool>(c, 0x50) ? "float" : V<bool>(c, 0x58) ? "string" : "other" : "command";
        char where[32] = "";
        if (var) {
            CvarString(c, val, sizeof val);
            bool ref = false;
            for (const Kind& k : kKinds) if (k.vt == vt) ref = k.ref;
            uint8_t* at = ref ? At<uint8_t*>(c, 0x50) : reinterpret_cast<uint8_t*>(c) + 0x50;
            if (ref && at >= base && at < base + lpf::g_sites.imageSize) snprintf(where, sizeof where, "%X", static_cast<uint32_t>(at - base));
            else snprintf(where, sizeof where, "obj+50");  // the variable's own storage (heap)
        }
        fprintf(f, "%s\t%s\t%s\t%06X\t%s\t%s\t%s\t%p\t%s\n", nm, val, setBy[fl >> 24 & 15], fl & 0xFFFFFF, type, where, def, static_cast<void*>(c), help);
        ++n;
    });
    fclose(f);
    Log("[rig] %d console objects -> %s", n, path);
}

// ---- dumps ----
namespace {
void PropLine(FILE* f, const uint8_t* p, const char* lead)
{
    char n[256], cls[128] = "?", inner[256] = "";
    Name(At<uint64_t>(p, fName), n, sizeof n);
    const uint8_t* fc = At<const uint8_t*>(p, 8);
    uint64_t cn; if (Peek(fc + 8, &cn, 8)) Name(cn, cls, sizeof cls);
    if (!strcmp(cls, "ObjectProperty") || !strcmp(cls, "StructProperty") || !strcmp(cls, "ClassProperty") || !strcmp(cls, "WeakObjectProperty") || !strcmp(cls, "SoftObjectProperty")) {
        Object* o = At<Object*>(p, 0x70); uint8_t probe[0x28];
        if (Peek(o, probe, sizeof probe)) NameOf(o, inner, sizeof inner);
    }
    fprintf(f, "%s%04X %-5d %s %s%s%s  flags %llX\n", lead, At<int32_t>(p, pOffset), At<int32_t>(p, pElem), cls, n, *inner ? " : " : "", inner, static_cast<unsigned long long>(At<uint64_t>(p, pFlags)));
}
}  // namespace
void DumpSdk(const char* path)
{
    FILE* f = fopen(path, "wb");
    if (!f) return;
    const int n = NumObjects();
    for (int i = 0; i < n; ++i) {
        Object* o = Obj(i);
        if (!o) continue;
        char cls[128], p[1024], sup[256];
        NameOf(ClassOf(o), cls, sizeof cls);
        const bool fn = !strcmp(cls, "Function"), isClass = strstr(cls, "Class") != nullptr && IsA(o, "Class");
        if (fn || !(isClass || !strcmp(cls, "ScriptStruct"))) continue;
        PathOf(o, p, sizeof p);
        Object* s = At<Object*>(o, kSuper);
        NameOf(s, sup, sizeof sup);
        fprintf(f, "\n%s %s : %s  size %X\n", isClass ? "class" : "struct", p, sup, At<int32_t>(o, kSize));
        for (const uint8_t* q = At<const uint8_t*>(o, kProps); q; q = At<const uint8_t*>(q, fNext)) PropLine(f, q, "  ");
        if (isClass) for (Object* c = At<Object*>(o, kChildren); c; c = At<Object*>(c, kFieldNext)) {
            char nm[256]; NameOf(c, nm, sizeof nm);
            uint8_t* native = At<uint8_t*>(c, 0xD8);
            fprintf(f, "  fn %s  flags %X native %X\n", nm, At<uint32_t>(c, 0xB0), native > base && native < base + lpf::g_sites.imageSize ? static_cast<uint32_t>(native - base) : 0);
            for (const uint8_t* q = At<const uint8_t*>(c, kProps); q; q = At<const uint8_t*>(q, fNext)) if (At<uint64_t>(q, pFlags) & 0x80) PropLine(f, q, "      ");
        }
    }
    fclose(f);
    Log("[rig] classes -> %s", path);
}
void DumpObjects(const char* path)
{
    FILE* f = fopen(path, "wb");
    if (!f) return;
    const int n = NumObjects();
    for (int i = 0; i < n; ++i) {
        Object* o = Obj(i);
        if (!o) continue;
        char cls[256], p[1200];
        NameOf(ClassOf(o), cls, sizeof cls);
        if (!strcmp(cls, "Function") || !strcmp(cls, "Package")) continue;
        PathOf(o, p, sizeof p);
        fprintf(f, "%s\t%s\n", cls, p);
    }
    fclose(f);
    Log("[rig] %d object slots -> %s", n, path);
}

bool Check(char* why, size_t len)
{
    base = lpf::g_sites.base;
    if (lpf::g_sites.stamp != 0x1FCE7DD2) { snprintf(why, len, "another game build"); return false; }
    char t[256];
    Name(0, t, sizeof t);
    if (strcmp(t, "None")) { snprintf(why, len, "name 0 is '%s'", t); return false; }
    Object* c = FindClass("Actor");
    if (!c) { snprintf(why, len, "no class Actor among %d objects", NumObjects()); return false; }
    NameOf(At<Object*>(c, kSuper), t, sizeof t);
    if (strcmp(t, "Object")) {
        // print the class so that the layout can be corrected
        char hex[2000]; int l = 0; for (int i = 0; i < 0x120; i += 8) l += snprintf(hex + l, sizeof hex - static_cast<size_t>(l), " %llX", static_cast<unsigned long long>(At<uint64_t>(c, static_cast<size_t>(i))));
        Log("[rig] class Actor:%s", hex);
        snprintf(why, len, "UStruct layout differs"); return false;
    }
    return true;
}
}  // namespace ue
