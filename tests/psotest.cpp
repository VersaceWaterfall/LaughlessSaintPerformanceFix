// Offline test of InstallPsoFix on the real exe's bytes: right build, unknown build (search), damaged code, disagreeing switches, setting off.
// Usage: psotest.exe game.exe
#include "../src/patch.h"
#include <stdio.h>
#include <string.h>
using namespace lpf;
namespace lpf { Config g_cfg; Sites g_sites; }
static int bad = 0;
static uint8_t* B;
static uint8_t &Low() { return B[0xB08C798]; } static uint8_t& Used() { return B[0xB08C799]; }
static void Case(const char* what, bool expect)
{
    Low() = Used() = 0;
    const int64_t t = Now(); const bool ok = InstallPsoFix(); const double ms = TicksToMs(Now() - t);
    const bool right = ok == expect && Low() == (expect ? 1 : 0) && Used() == (expect ? 1 : 0);
    printf("%s %-48s installed %d, switches %d %d, %.1f ms\n", right ? "ok  " : "FAIL", what, ok, Low(), Used(), ms); fflush(stdout);
    if (!right) ++bad;
}
static void Poke(uint32_t rva, uint8_t v) { WriteCode(B + rva, &v, 1); }
int main(int, char** argv)
{
    LogOpen(nullptr);
    HMODULE h = LoadLibraryExA(argv[1], nullptr, DONT_RESOLVE_DLL_REFERENCES);
    if (!h) { printf("cannot map: %lu\n", GetLastError()); return 1; }
    B = reinterpret_cast<uint8_t*>(h);
    const auto* nt = reinterpret_cast<IMAGE_NT_HEADERS64*>(B + *reinterpret_cast<int32_t*>(B + 0x3C));
    g_sites.base = B; g_sites.stamp = nt->FileHeader.TimeDateStamp; g_sites.imageSize = nt->OptionalHeader.SizeOfImage;
    const uint32_t stamp = g_sites.stamp;
    Case("known build", true);
    g_sites.stamp = 1; Case("unknown build, code the same (search)", true); g_sites.stamp = stamp;
    const uint32_t code[] = {0x44551FC, 0x445504E, 0x446D41A, 0x446D66C};
    for (uint32_t a : code) { const uint8_t o = B[a]; Poke(a, o ^ 0x55); Case("one code byte damaged", false); g_sites.stamp = 1; Case("  the same, unknown build", false); g_sites.stamp = stamp; Poke(a, o); }
    const uint32_t disp[] = {0x4455208, 0x4455211, 0x445503F, 0x4455048, 0x446D428, 0x446D431, 0x446D67A, 0x446D683};
    for (uint32_t a : disp) { const uint8_t o = B[a]; Poke(a, static_cast<uint8_t>(o + 1)); Case("one site names another address", false); Poke(a, o); }
    Low() = 7; { const bool ok = InstallPsoFix(); if (ok || Low() != 7) { printf("FAIL odd value accepted\n"); ++bad; } else printf("ok   odd value in the switch refused\n"); }
    g_cfg.keepPipelines = 0; Case("setting off", false); g_cfg.keepPipelines = 1;
    Case("known build again", true);
    printf("%d failures\n", bad);
    return bad;
}
