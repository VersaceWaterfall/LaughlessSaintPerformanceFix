// SpreadFish: the game puts all fish of a lake or river (50 to 500) into the water in the one frame in which that water streams
// in, removes them all in the one frame in which it goes, and adds up to 12 fish around the player once a second. A fish costs
// about 0.15 ms, so these frames took up to 77 ms.
//
// Here the game still decides how many fish it wants and rolls the dice for the places, in its own loops at the same moment. Only
// the call "try to put a fish here" is replaced: it writes the place down and says "no fish". From the next frame on the places
// are tried in the same order with the game's own function, for about half a millisecond a frame, until the wanted number is
// reached. The same species, sizes, limits and number of fish, a moment later.
// Fish that go: the list is copied and the game's own function gets it in small pieces. (The game expects such leftovers: a fish
// without its water removes itself after 5 seconds.)
//
// Nothing is kept as a pointer from one frame to the next, only weak references (index + serial number). Water that streams out
// loses its entry in the game's map, and with that its waiting fish are forgotten.
#include "patch.h"
#include <string.h>

namespace lpf {
namespace {
constexpr double kBudgetMs = 0.5;    // per frame, at least one try; 5 % of the frame if that is more, so that a slower PC fills as fast
constexpr double kLoadMs = 1000;     // a frame that is already this long is a loading screen: do everything at once, as the game does
constexpr double kNearLifeMs = 900;  // the once-a-second round for large water counts afresh, so what is left of the last one ends

struct Weak { int32_t index, serial; };
struct Place { double x, y; };
struct Fish { Weak* data; int32_t num, max; int32_t target; uint8_t aroundPlayer; };  // the game's record for one water

using TryFn = bool (*)(void* sub, void* water, const Place* at, Fish* fish);  // put one fish there if the place is good
using FindFn = int32_t (*)(void* map, uint32_t hash, const Weak* key);
using GetFn = void* (*)(const Weak*);
using MakeFn = void (*)(Weak* out, void* const* object);
using RemoveFn = void (*)(void* sub, Fish*);
FindFn g_find; GetFn g_get; MakeFn g_make; RemoveFn g_remove;
const uint64_t* g_frameCounter;
int64_t g_frameStart;

struct Job {  // the places for one water; free if `at` is null
    Place* at;
    int num, cap, next, want;
    Weak sub, water;
    bool aroundPlayer;
    int64_t made;
};
Job g_jobs[64];         // used from the front, oldest first
int g_numJobs = 0;
Weak g_gone[8192];      // fish to remove
int g_numGone = 0;

bool Same(const Weak& a, const Weak& b) { return a.index == b.index && a.serial == b.serial; }
void Drop(int i)
{
    HeapFree(GetProcessHeap(), 0, g_jobs[i].at);
    memmove(g_jobs + i, g_jobs + i + 1, sizeof(Job) * static_cast<size_t>(--g_numJobs - i));
}

enum Mode { Game, Record, Ignore };
// The game begins to look for places for `need` fish (6 tries for each).
Mode Begin(void* sub, const Fish* fish, int need, int most)
{
    Weak me; g_make(&me, &sub);
    const Weak water = *reinterpret_cast<const Weak*>(reinterpret_cast<const uint8_t*>(fish) - 8);  // the map's key, before the record
    const bool direct = !g_cfg.spreadFish || need <= 0 || need > 10000 || TicksToMs(Now() - g_frameStart) > kLoadMs;
    for (int i = 0; i < g_numJobs; ++i) {
        Job& j = g_jobs[i];
        if (!Same(j.water, water) || !Same(j.sub, me)) continue;
        // The refill every 20 seconds, while the first fill still goes on: it wants the same missing fish, so there is nothing to add
        // (fewer, if a fish was caught or is held by a fishing area since).
        if (!direct && !j.aroundPlayer && need <= j.want && j.next < j.num) { j.want = need; return Ignore; }
        Drop(i);  // the game has just counted the fish that are there: this replaces what was still waiting
        break;
    }
    if (direct || g_numJobs == 64) return Game;
    Place* at = static_cast<Place*>(HeapAlloc(GetProcessHeap(), 0, sizeof(Place) * 6 * static_cast<size_t>(need)));
    if (!at) return Game;
    g_jobs[g_numJobs++] = {at, 0, need * 6, 0, need < most ? need : most, me, water, fish->aroundPlayer != 0, Now()};
    return Record;
}

extern "C" {
TryFn LpfFishTry;  // the game's function
__attribute__((used)) bool LpfFishPlace(void* sub, void* water, const Place* at, Fish* fish, int need, int tryNo, int most)
{
    static Mode mode = Game;  // decided at the first try of a loop, so that a setting changed in the middle of it does no harm
    if (tryNo == 1) mode = Begin(sub, fish, need, most);
    if (mode == Game) return LpfFishTry(sub, water, at, fish);
    if (mode == Record) { Job& j = g_jobs[g_numJobs - 1]; if (j.num < j.cap) j.at[j.num++] = *at; }
    return false;
}
void LpfFishFill();   // called instead of the game's function from the loop for a whole water (5fd2a20) ...
void LpfFishNear();   // ... and from the loop for the surroundings of the players (5fdc380)
}
// Both loops keep "how many" and "which try" in registers. The second one runs once per player and counts the fish near him
// first, so only the last player's fish may wait (nobody counts after him); in a single-player game that is everything.
asm(R"(
    .text
    .globl LpfFishFill
    .def LpfFishFill; .scl 2; .type 32; .endef
    .seh_proc LpfFishFill
LpfFishFill:
    subq $0x48, %rsp
    .seh_stackalloc 0x48
    .seh_endprologue
    movl %ebx, 0x20(%rsp)
    movl %r14d, 0x28(%rsp)
    movl $0x7fffffff, 0x30(%rsp)
    callq LpfFishPlace
    addq $0x48, %rsp
    retq
    .seh_endproc
    .globl LpfFishNear
    .def LpfFishNear; .scl 2; .type 32; .endef
    .seh_proc LpfFishNear
LpfFishNear:
    subq $0x48, %rsp
    .seh_stackalloc 0x48
    .seh_endprologue
    leaq 0x18(%rsi), %rax
    cmpq 0xA8(%rsp), %rax
    jne 1f
    movl %ebx, 0x20(%rsp)
    movl %edi, 0x28(%rsp)
    movl %r12d, 0x30(%rsp)
    callq LpfFishPlace
    addq $0x48, %rsp
    retq
1:  callq *LpfFishTry(%rip)
    addq $0x48, %rsp
    retq
    .seh_endproc
)");

void HookRemove(void* sub, Fish* fish)  // the water goes; the caller deletes the record afterwards
{
    if (g_cfg.spreadFish && fish->num > 0 && fish->num <= 8192 - g_numGone) {
        memcpy(g_gone + g_numGone, fish->data, sizeof(Weak) * static_cast<size_t>(fish->num));
        g_numGone += fish->num;
        fish->num = 0;
    }
    g_remove(sub, fish);  // also frees the list
}

// One try for one water. False = the job is finished or its water is gone.
bool Step(Job& j)
{
    if (j.next >= j.num || j.want <= 0 || (j.aroundPlayer && TicksToMs(Now() - j.made) > kNearLifeMs)) return false;
    void *sub = g_get(&j.sub), *water = g_get(&j.water);
    if (!sub || !water) return false;
    const int32_t at = g_find(static_cast<uint8_t*>(sub) + 0x68, static_cast<uint32_t>(j.water.index ^ j.water.serial), &j.water);
    if (at < 0) return false;
    Fish* fish = reinterpret_cast<Fish*>(At<uint8_t*>(sub, 0x68) + at * 40ll + 8);
    if (!j.aroundPlayer && fish->num >= fish->target) return false;
    const Place p = j.at[j.next++];
    if (LpfFishTry(sub, water, &p, fish)) --j.want;
    return true;
}

void FishFrame()
{
    static uint64_t frame = 0;
    if (*g_frameCounter == frame) return;  // window messages are also handled inside a frame (loading screens): not then
    frame = *g_frameCounter;
    const int64_t t0 = Now();
    const double share = TicksToMs(t0 - g_frameStart) * 0.05, budget = share < kBudgetMs ? kBudgetMs : share > 2 ? 2 : share;
    g_frameStart = t0;
    double before = 0, now = 0;
    do {
        before = now;
        if (g_numGone) {
            const int n = g_numGone < 4 ? g_numGone : 4;
            Weak some[4]; memcpy(some, g_gone + (g_numGone -= n), sizeof(Weak) * static_cast<size_t>(n));
            Fish piece = {some, n, 0, 0, 0};  // max 0: a list that is not to be freed
            g_remove(nullptr, &piece);
        } else if (g_numJobs) {
            int i = 0;  // the few fish around the player first
            while (i < g_numJobs && !g_jobs[i].aroundPlayer) ++i;
            if (i == g_numJobs) i = 0;
            if (!Step(g_jobs[i])) Drop(i);
        } else return;
        now = TicksToMs(Now() - t0);
    } while (now + (now - before) < budget);  // one more of the same size still fits
}
}  // namespace

bool InstallFishFix()
{
    // The loop for a whole water: ebx = fish wanted, ebp = 6 * ebx tries, r14d = number of the try, r12 = the record.
    uint8_t* fillHead = FindCode("fish: fill", 0x5FD2AB9, "BB F4 01 00 00 4C 89 B4 24 C0 00 00 00 3B FB 0F 4C DF 33 FF 45 33 F6 8D 2C 5B 03 ED 85 ED 0F 8E");
    uint8_t* fill = FindCode("fish: fill loop", 0x5FD2B67, "4C 8D 44 24 28 4D 8B CC 48 8B D6 49 8B CF 41 FF C6 66 0F 6E C0 0F 5B C0 F3 41 0F 59 C1 0F 5A C8 F2 0F 59 CE F2 0F 58 CF "
                             "F2 0F 11 4C 24 28 E8 ?? ?? ?? ?? 84 C0 8D 4F 01 0F 44 CF 8B F9 44 3B F5 0F 8C");
    // The loop around the players: ebx = fish wanted, r14d = 6 * ebx tries, edi = number of the try, r12d = most fish per round,
    // rsi = this player's position, [rsp+58h] = end of the positions.
    uint8_t* nearHead = FindCode("fish: near", 0x5FDC8DE, "8B 5C 24 3C 2B DF 33 FF 44 8D 34 5B 45 03 F6 85 DB 0F 8E ?? ?? ?? ?? 45 85 E4 0F 8E ?? ?? ?? ?? 41 3B FE 0F 8D ?? ?? ?? ?? FF C7");
    uint8_t* close = FindCode("fish: near loop", 0x5FDC9A9, "48 8B 4C 24 40 4C 8D 44 24 48 4D 8B CF 49 8B D5 E8 ?? ?? ?? ?? 84 C0 8D 4B FF 0F 44 CB 8B D9 41 8D 4C 24 FF 41 0F 44 CC 44 8B E1 "
                              "85 DB 0F 8F ?? ?? ?? ?? 48 8D 1D ?? ?? ?? ?? 48 83 C6 18 48 3B 74 24 58 0F 85");
    // Water goes: map at subsystem+68h, elements of 40 bytes: key (weak reference), record at +8.
    uint8_t* gone = FindCode("fish: water removed", 0x5FC3FBA, "48 8B D0 48 89 44 24 60 48 C1 EA 20 48 8D 4D 68 33 D0 E8 ?? ?? ?? ?? 83 F8 FF 0F 84 ?? ?? ?? ?? 48 98 48 8D 0C 80 48 8B 45 68 4C 8D 04 C8 "
                             "4D 85 C0 49 8D 50 08 48 0F 44 D3 48 85 D2 0F 84 ?? ?? ?? ?? 48 8B CD E8");
    // Refill: record+10h = target, +8 = fish there; +14h = around the player.
    uint8_t* refill = FindCode("fish: refill", 0x5FBBC72, "45 8B 46 10 45 2B 46 08 44 2B C7 45 85 C0 7E 0E 4D 8B CE 49 8B D7 49 8B CD E8");
    uint8_t* kind = FindCode("fish: kind", 0x5FBBBEE, "41 80 7E 14 00 74 18 4C 8D 4C 24 20 4D 8B C6 49 8B D7 49 8B CD E8");
    // The fish function: the place is two doubles, a new fish goes to the end of the record's list.
    uint8_t* one = FindCode("fish: one", 0x5FD2C00, "48 8B C4 48 89 58 18 55 56 57 41 54 41 55 41 56 41 57 48 8D A8 28 FE FF FF 48 81 EC A0 02 00 00");
    uint8_t* list = FindCode("fish: list", 0x5FD3144, "8B 4E 08 4C 8D 46 0C 41 3B 08 75 0F B9 08 04 00 00 48 8B D6 E8 ?? ?? ?? ?? 8B C8 8D 41 01 48 63 D1 48 8B 0E B3 01 89 46 08 48 8B 44 24 30 48 89 04 D1");
    uint8_t* find = FindCode("fish: find water", 0x5E9F380, "48 89 5C 24 10 56 57 41 56 48 83 EC 20 8B 41 08 4D 8B F0 48 8B F9 3B 41 34 74 67 4C 8B 49 40 48 8D 41 38 8B 59 48 4D 85 C9 4C 0F 44 C8 FF CB 8B C2 "
                             "48 23 D8 41 8B 1C 99 83 FB FF 74 45 0F 1F 00 48 63 C3 48 8D 54 24 40 48 8D 0C 80 48 8B 07 48 8D 34 CD 00 00 00 00 49 8B 0E");
    uint8_t* get = FindCode("weak reference: get", 0x1660FA0, "44 8B 49 04 45 85 C9 74 48 8B 01 85 C0 78 42 3B 05 ?? ?? ?? ?? 7D 3A 8B C8 0F B7 C0 48 C1 E9 10 48 8D 14 40 48 8B 05 ?? ?? ?? ?? "
                            "48 8B 0C C8 4C 8D 04 D1 4D 85 C0 74 19 45 39 48 10 75 13 49 8B 00 48 C1 F8 20 A9 00 00 20 10 75 05 49 8B 40 08 C3");
    uint8_t* make = FindCode("weak reference: make", 0x165F2F0, "40 53 48 83 EC 20 48 8B 12 48 8B D9 48 85 D2 74 1A 8B 52 0C 89 11 48 8D 0D ?? ?? ?? ?? E8 ?? ?? ?? ?? 89 43 04 48 83 C4 20 5B C3 33 C0 48 89 01");
    // Removes the fish of a list (not those on a hook) and frees the list if its size (+0Ch) is not 0; does not use the subsystem.
    uint8_t* remove = FindCode("fish: remove", 0x5FB9EA0, "41 56 48 83 EC 30 48 63 42 08 4C 8B F2 48 89 5C 24 40 48 8B 1A 48 89 74 24 48 48 8D 34 C3 48 3B DE 74 3C 48 89 7C 24 50 48 8B CB E8 ?? ?? ?? ?? "
                               "48 8B F8 48 85 C0 74 19 48 8B C8 E8 ?? ?? ?? ?? 84 C0 75 0D 41 B0 01 33 D2 48 8B CF E8 ?? ?? ?? ?? 48 83 C3 08 48 3B DE 75 CE "
                               "48 8B 7C 24 50 48 8B 74 24 48 49 8D 46 0C 48 8B 5C 24 40 33 C9 41 89 4E 08 39 08 74 1E");
    uint8_t* counter = FindCode("frame counter", 0x5FCD735, "48 8B 05 ?? ?? ?? ?? 4D 8B F1 49 8B F0 4C 89 4C 24 38 4C 8B E2");
    if (!fillHead || !fill || !nearHead || !close || !gone || !refill || !kind || !one || !list || !find || !get || !make || !remove || !counter) return false;
    fill += 46; close += 16; gone += 69;
    if (Rip(fill, 1, 5) != one || Rip(close, 1, 5) != one || Rip(gone, 1, 5) != remove || Rip(gone - 51, 1, 5) != find) { Log("[fish] the calls do not go where expected"); return false; }
    LpfFishTry = reinterpret_cast<TryFn>(one); g_find = reinterpret_cast<FindFn>(find); g_get = reinterpret_cast<GetFn>(get);
    g_make = reinterpret_cast<MakeFn>(make); g_remove = reinterpret_cast<RemoveFn>(remove);
    g_frameCounter = reinterpret_cast<const uint64_t*>(Rip(counter, 3, 7));
    // Each of the three works without the others, and nothing is ever waiting without the frame callback.
    return AddFrameCallback(FishFrame) && RedirectCall(fill, reinterpret_cast<void*>(&LpfFishFill))
        && RedirectCall(close, reinterpret_cast<void*>(&LpfFishNear)) && RedirectCall(gone, reinterpret_cast<void*>(&HookRemove));
}
}  // namespace lpf
