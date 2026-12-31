// version.dll: Windows' own version.dll passed through, plus the fix. The game imports version.dll, so Windows loads this file
// from the game's folder before the game's own code starts.
#include "fix.h"
#include <stdio.h>
#include <wchar.h>

namespace {
HMODULE RealVersionDll()
{
    static HMODULE volatile real = nullptr;
    if (HMODULE m = real) return m;
    wchar_t p[MAX_PATH + 16];
    const UINT n = GetSystemDirectoryW(p, MAX_PATH);
    wcscpy(p + n, L"\\version.dll");
    HMODULE m = LoadLibraryExW(p, nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    real = m;
    return m;
}
using Any = uintptr_t (*)(uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t);
}  // namespace

// Every function of version.dll takes at most 8 pointer-sized arguments, so one shape forwards them all.
#define FORWARD(name)                                                                                                              \
    extern "C" __declspec(dllexport) uintptr_t P_##name(uintptr_t a, uintptr_t b, uintptr_t c, uintptr_t d, uintptr_t e,          \
                                                        uintptr_t f, uintptr_t g, uintptr_t h) __asm__(#name);                   \
    extern "C" uintptr_t P_##name(uintptr_t a, uintptr_t b, uintptr_t c, uintptr_t d, uintptr_t e, uintptr_t f, uintptr_t g,      \
                                  uintptr_t h)                                                                                    \
    {                                                                                                                              \
        static Any volatile fn = nullptr;                                                                                          \
        Any p = fn;                                                                                                                \
        if (!p) { HMODULE m = RealVersionDll(); p = m ? reinterpret_cast<Any>(GetProcAddress(m, #name)) : nullptr; fn = p; }       \
        return p ? p(a, b, c, d, e, f, g, h) : 0;                                                                                  \
    }
FORWARD(GetFileVersionInfoA)
FORWARD(GetFileVersionInfoByHandle)
FORWARD(GetFileVersionInfoExA)
FORWARD(GetFileVersionInfoExW)
FORWARD(GetFileVersionInfoSizeA)
FORWARD(GetFileVersionInfoSizeExA)
FORWARD(GetFileVersionInfoSizeExW)
FORWARD(GetFileVersionInfoSizeW)
FORWARD(GetFileVersionInfoW)
FORWARD(VerFindFileA)
FORWARD(VerFindFileW)
FORWARD(VerInstallFileA)
FORWARD(VerInstallFileW)
FORWARD(VerLanguageNameA)
FORWARD(VerLanguageNameW)
FORWARD(VerQueryValueA)
FORWARD(VerQueryValueW)

using namespace lpf;
#ifdef LPF_RIG
namespace lpf { void InstallSaveProbe(); }
#endif

namespace {
wchar_t g_dir[MAX_PATH], g_ini[MAX_PATH + 32];

struct Setting { const wchar_t* section; const wchar_t* name; volatile LONG* value; };
const Setting g_settings[] = {
    {L"Fixes", L"SaveNameCache", &g_cfg.saveNameCache},   {L"Fixes", L"SaveReserve", &g_cfg.saveReserve},
    {L"Fixes", L"SaveParallel", &g_cfg.saveParallel},     {L"Fixes", L"NavmeshLinks", &g_cfg.navmeshLinks},
    {L"Fixes", L"SaveReuse", &g_cfg.saveReuse},             {L"Fixes", L"SaveGatherParallel", &g_cfg.saveGather},
    {L"Fixes", L"SaveQuietFinish", &g_cfg.saveQuietFinish}, {L"Fixes", L"SaveWarmup", &g_cfg.saveWarmup},
#ifdef LPF_RIG
    // Test rig only: the name the test scripts use, and things that were tried and are not in a release.
    {L"Experimental", L"SaveGatherParallel", &g_cfg.saveGather},
    {L"Experimental", L"SaveKeepBuffers", &g_cfg.saveKeepBuffers},
    {L"Experimental", L"MenuDelay", &g_cfg.testMenuDelay}, {L"Experimental", L"NetAge", &g_cfg.testNetAge},
#endif
    {L"Fixes", L"NavmeshSpread", &g_cfg.navmeshSpread},   {L"Fixes", L"SpreadFish", &g_cfg.spreadFish},
    {L"Fixes", L"SpreadAreaUnload", &g_cfg.spreadAreaUnload},
    {L"Fixes", L"CollisionInSteps", &g_cfg.collisionInSteps}, {L"Fixes", L"KeepPipelines", &g_cfg.keepPipelines},
    {L"Fixes", L"SunShadowCache", &g_cfg.sunShadowCache}, {L"Fixes", L"GpuBatching", &g_cfg.gpuBatching},
    {L"Fixes", L"KeepFrameMemory", &g_cfg.keepFrameMemory}, {L"Fixes", L"SceneUploadThreads", &g_cfg.sceneUpload},
    {L"Fixes", L"KeepMemoryPools", &g_cfg.keepMemoryPools}, {L"Fixes", L"SpreadNPCs", &g_cfg.spreadNpcs},
    {L"Autosaves", L"AutosaveMode", &g_cfg.autosaveMode}, {L"Autosaves", L"AutosaveOnTimer", &g_cfg.autosaveTimer},
    {L"Autosaves", L"AutosaveAfterFight", &g_cfg.autosaveFight}, {L"Autosaves", L"AutosaveAfterDialogue", &g_cfg.autosaveDialogue},
    {L"Autosaves", L"AutosaveMaxWaitSec", &g_cfg.autosaveMaxWait}, {L"Autosaves", L"AutosaveSafetyNet", &g_cfg.autosaveNet},
    {L"Fixes", L"CalmSkyLight", &g_cfg.calmSkyLight},
    {L"Fixes", L"CollisionTreeInSteps", &g_cfg.collisionTreeInSteps}, {L"Fixes", L"LoadingInSteps", &g_cfg.loadingInSteps},
    {L"Fixes", L"LumenUpload", &g_cfg.lumenUpload},       {L"Fixes", L"LumenListRoom", &g_cfg.lumenListRoom},
    {L"Autosaves", L"AutosaveInMenus", &g_cfg.autosaveInMenus}, {L"Optional", L"SmallLookChanges", &g_cfg.smallLookChanges},
    {L"Optional", L"ShaderCachePlain", &g_cfg.shaderCachePlain}, {L"Optional", L"SkipDrawWhileCompiling", &g_cfg.skipDraw},
    {L"Safety", L"StreamingCrashGuard", &g_cfg.streamingCrashGuard},
    {L"Safety", L"VerifySaves", &g_cfg.verifySaves},      {L"Log", L"HitchLogMs", &g_cfg.hitchLogMs},
    {L"Log", L"ProfileHitches", &g_cfg.profileHitches},
};

void ReadSettings(bool first)
{
    for (const auto& s : g_settings) {
        const LONG was = *s.value, now = static_cast<LONG>(GetPrivateProfileIntW(s.section, s.name, was, g_ini));
        if (now == was) continue;
        InterlockedExchange(s.value, now);
        if (!first) Log("[ini] %ls = %ld (was %ld)", s.name, now, was);
    }
}

DWORD WINAPI Monitor(void*)
{
    WIN32_FILE_ATTRIBUTE_DATA a = {};
    GetFileAttributesExW(g_ini, GetFileExInfoStandard, &a);
    FILETIME seen = a.ftLastWriteTime;
    for (;;) {
        Sleep(1000);
        if (GetFileAttributesExW(g_ini, GetFileExInfoStandard, &a) && CompareFileTime(&seen, &a.ftLastWriteTime)) {
            seen = a.ftLastWriteTime;
            ReadSettings(false);
        }
        DrainFrameWatch();
    }
}

void Start(HMODULE self)
{
    wchar_t exe[MAX_PATH];
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    const wchar_t* name = wcsrchr(exe, L'\\');
    if (!name || lstrcmpiW(name + 1, L"The_Holy_Fool-Win64-Shipping.exe")) return;  // some other program: only a version.dll
    DWORD n = GetModuleFileNameW(self, g_dir, MAX_PATH);
    if (!n || n >= MAX_PATH) return;
    *wcsrchr(g_dir, L'\\') = 0;
    wchar_t path[MAX_PATH + 32];
    swprintf(g_ini, MAX_PATH + 32, L"%ls\\LaughlessPerfFix.ini", g_dir);
    swprintf(path, MAX_PATH + 32, L"%ls\\LaughlessPerfFix.log", g_dir);
    LogOpen(path);
    g_gameThread = GetCurrentThreadId();  // the process's first thread, which Unreal makes its game thread
    ReadSettings(true);
    char why[160] = "";
    const int64_t t0 = Now();
    HMODULE game = GetModuleHandleW(nullptr);
    const bool found = FindSites(game, g_sites, why, sizeof why);
    Log("LaughlessPerfFix " LPF_VERSION " - game exe %08X, scan %.0f ms", g_sites.stamp, TicksToMs(Now() - t0));
    swprintf(path, MAX_PATH + 32, L"%ls\\LaughlessPerfFix.state", g_dir);
    SetVerifyState(path);
    if (!found) Log("[save] NOT installed, the game runs as it is: %s. (Was the game updated? The fix then needs an update too.)", why);
    else if (!InstallSaveHooks(g_sites, why, sizeof why)) Log("[save] NOT installed: %s", why);
    else {
        Log("[save] installed: SaveNameCache %ld, SaveReserve %ld, SaveParallel %ld, SaveReuse %ld, VerifySaves %ld",
            g_cfg.saveNameCache, g_cfg.saveReserve, g_cfg.saveParallel, g_cfg.saveReuse, g_cfg.verifySaves);
        // See save_gather.cpp. The game's code for collecting is only touched if the setting is on when the game starts.
        if (g_cfg.saveGather)
            Log(InstallGather() ? "[save] installed: SaveGatherParallel %ld" : "[save] SaveGatherParallel NOT installed (%ld), the game collects as it does", g_cfg.saveGather);
        Log(InstallSaveWarmup() ? "[save] installed: SaveWarmup %ld" : "[save] SaveWarmup NOT installed (%ld)", g_cfg.saveWarmup);
    }
    InstallShaderCacheFix();  // Windows' code, not the game's
    if (found) {
        // Independent of each other: one that does not recognise the game's code leaves it alone and says so.
        InstallPsoFix();
        Log(InstallQuietFree() ? "[free] installed: SaveQuietFinish %ld" : "[free] SaveQuietFinish NOT installed (%ld)", g_cfg.saveQuietFinish);
        if (!InstallSkipDrawFix()) Log("[skip draw] NOT installed");
        if (!InstallNavmeshFix()) Log("[navmesh] NOT installed");
        if (!InstallCollisionFix()) Log("[collision] NOT installed");
        Log(InstallFishFix() ? "[fish] installed: SpreadFish %ld" : "[fish] NOT installed", g_cfg.spreadFish);
        Log(InstallAreaFix() ? "[areas] installed: SpreadAreaUnload %ld" : "[areas] NOT installed (%ld), areas leave as in the game", g_cfg.spreadAreaUnload);
        if (!InstallSearchTreeFix()) Log("[tree] NOT installed");
        if (!InstallLoadingFix()) Log("[loading] NOT installed");
        if (!InstallNpcFix()) Log("[npc] NOT installed");
        if (!InstallGpuFix()) Log("[gpu] NOT installed");
        if (!InstallSkyLightFix()) Log("[sky] NOT installed");
        InstallLumenFix();
        if (!InstallSceneUploadFix()) Log("[scene] NOT installed");
        if (!InstallStreamingCrashGuard()) Log("[streaming] NOT installed");
        Log(InstallAutosaveFix() ? "[autosave] installed: AutosaveMode %ld" : "[autosave] NOT installed, the game saves when it wants (AutosaveMode %ld)", g_cfg.autosaveMode);
#ifdef LPF_RIG
        InstallSaveProbe();
#endif
    }
    if (!InstallFrameWatch(game)) Log("[hitch] log not available");
    if (HANDLE t = CreateThread(nullptr, 0, Monitor, nullptr, 0, nullptr)) CloseHandle(t);
}
}  // namespace

extern "C" BOOL WINAPI DllMain(HINSTANCE self, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH) { DisableThreadLibraryCalls(self); Start(self); }
    return TRUE;
}
