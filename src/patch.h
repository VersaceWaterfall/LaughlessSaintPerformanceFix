// Shared helpers for the fixes: finding engine code, patching it, console variables, a once-per-frame callback.
#pragma once
#include "fix.h"

namespace lpf {
template <class T> T& At(void* p, int64_t off) { return *reinterpret_cast<T*>(static_cast<uint8_t*>(p) + off); }

// Engine code by bytes ("48 8B ?? 05"; wildcards only for displacements and call targets). On the known game build the bytes
// must be at `rva`; on another build the pattern must match exactly once. Otherwise nullptr, with a log line naming `name`.
uint8_t* FindCode(const char* name, uint32_t rva, const char* pattern);
uint8_t* Rip(uint8_t* insn, int dispAt, int len);  // target of a RIP-relative instruction

// Patching. Only during start-up (from an Install function), before the game's own code runs.
bool WriteCode(void* at, const void* bytes, size_t n);  // code or read-only data
bool WritePointer(void** at, void* value);              // vtable slot
// `fn` jumps to `hook`; returns what to call to run the original. `len` >= 5 bytes of whole, position-independent instructions at
// the start of fn (no RIP-relative operand, no jump or call; the caller checks that with its FindCode pattern).
void* Detour(uint8_t* fn, int len, void* hook);
bool RedirectCall(uint8_t* call, void* hook);           // an E8 call goes to `hook` instead

// Console variables. Game thread, from the first frame on.
void* FindCvar(const char* name);
bool CvarText(void* cvar, char* out, int cap);
bool SetCvar(const char* name, const char* value);      // with console priority: later ini or game code values do not replace it

using FrameFn = void (*)();
bool AddFrameCallback(FrameFn fn);                      // once per frame on the game thread, between two frames; at most 16
void RunFrameCallbacks();
}  // namespace lpf
