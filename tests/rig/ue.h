// Access to the running game's engine objects for the test rig (never part of the released DLL).
// Addresses and layouts: game build 27517935, ++UE5+Release-5.8-CL-58902052. Checked at start-up by ue::Check().
#pragma once
#include "../../src/fix.h"
#include <string.h>

namespace ue {
using lpf::Log;
extern uint8_t* base;
template <class T> T& At(const void* p, size_t off) { return *reinterpret_cast<T*>(const_cast<uint8_t*>(static_cast<const uint8_t*>(p)) + off); }

namespace rva {
constexpr uint32_t kObjects = 0xAEE1140;       // FUObjectItem** chunks; +8: number of objects
constexpr uint32_t kNames = 0xAE13140;         // FNamePool; blocks at +0x10
constexpr uint32_t kConsole = 0xADCDA18;       // IConsoleManager* singleton; its name->object map at +8
constexpr uint32_t kGameCycles = 0xAF7A3D4;    // GGameThreadTime      (all uint32, in QPC ticks), see FStatUnitData::DrawStat 315ae80
constexpr uint32_t kGameCrit = 0xAF7A3E0;      // GGameThreadTimeCriticalPath
constexpr uint32_t kRenderCycles = 0xAF7A3C8;  // GRenderThreadTime
constexpr uint32_t kRenderCrit = 0xAF7A3E4;    // GRenderThreadTimeCriticalPath
constexpr uint32_t kRhiCycles = 0xAF7A3D0;     // GRHIThreadTime
constexpr uint32_t kFrameCounter = 0xAE08470;  // GFrameCounter (uint64), increased once in FEngineLoop::Tick (46b7f10)
constexpr uint32_t kGpuCycles = 0xAF87A4C;     // what RHIGetGPUFrameCycles returns
}
constexpr size_t kProcessEvent = 0x250;        // vtable offset

struct Object;
struct Vec { double x, y, z; };
struct Str { wchar_t* data; int32_t num, max; };

int NumObjects();
Object* Obj(int i);                                   // null for free slots
void Name(uint64_t fname, char* out, int cap);        // UTF-8, with _N suffix
void NameOf(const Object* o, char* out, int cap);
void PathOf(const Object* o, char* out, int cap);     // Outer.Outer.Name
Object* ClassOf(const Object* o);
bool IsA(const Object* o, const char* cls);           // by class name, base classes included
bool ChildOf(const Object* cls, const Object* base);
Object* Find(const char* cls, const char* name);      // any object of exactly this class name and object name
Object* FindClass(const char* name);
Object* FindFunction(const Object* cls, const char* name);  // base classes included
Object* Cdo(const Object* cls);
int Property(const Object* structOrClass, const char* name, const uint8_t** prop = nullptr);  // offset or -1
template <class T> T Get(const Object* o, const char* prop, T none = T())
{
    if (!o) return none;
    const int off = Property(ClassOf(o), prop);
    return off < 0 ? none : At<T>(o, static_cast<size_t>(off));
}

// A call through ProcessEvent: Call c(obj, "Fn"); c.Set("Param", v); c.Run(); c.Get<T>("ReturnValue");
struct Call {
    Object *self, *fn; alignas(16) uint8_t parms[2048];
    Call() : self(nullptr), fn(nullptr) {}
    Call(Object* o, const char* name);
    explicit operator bool() const { return self && fn; }
    int Off(const char* p) const { return Property(fn, p); }
    template <class T> Call& Set(const char* p, const T& v) { const int o = fn ? Off(p) : -1; if (o >= 0) At<T>(parms, static_cast<size_t>(o)) = v; else Miss(p); return *this; }
    template <class T> T Get(const char* p) const { const int o = fn ? Off(p) : -1; return o >= 0 ? At<T>(parms, static_cast<size_t>(o)) : T(); }
    bool Run();
    void Miss(const char* p) const;
};

Object* FindCvar(const char* name);                   // IConsoleObject*
bool SetCvar(const char* name, const char* value);    // with console priority, so game code cannot change it back
bool CvarText(const char* name, char* out, int cap);
bool SetBool(Object* o, const char* prop, bool v);     // a bool property, bitfields included
void DumpCvars(const char* path);
void DumpSdk(const char* path);                       // every class/struct: properties with offsets, functions with parameters
void DumpObjects(const char* path);
bool Check(char* why, size_t len);
}  // namespace ue
