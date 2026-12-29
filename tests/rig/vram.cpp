// Once a second: video memory (local), system memory used by the GPU (non-local), private memory of the process -> vram.csv
#include "rig.h"
#include <dxgi1_4.h>
#include <psapi.h>
#include <stdio.h>
namespace {
DWORD WINAPI Vram(void*)
{
    Sleep(4000);
    char p[MAX_PATH]; GetEnvironmentVariableA("LPF_OUT", p, sizeof p - 12); strcat(p, "\\vram.csv");
    FILE* f = fopen(p, "wb"); if (!f) return 0;
    using Make = HRESULT(WINAPI*)(REFIID, void**);
    auto make = reinterpret_cast<Make>(GetProcAddress(LoadLibraryW(L"dxgi.dll"), "CreateDXGIFactory1"));
    IDXGIFactory1* fac = nullptr; if (!make || FAILED(make(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(&fac)))) return 0;
    IDXGIAdapter3* ad[8]; int n = 0; IDXGIAdapter1* a;
    for (UINT i = 0; n < 8 && fac->EnumAdapters1(i, &a) == S_OK; ++i) { if (a->QueryInterface(__uuidof(IDXGIAdapter3), reinterpret_cast<void**>(&ad[n])) == S_OK) ++n; a->Release(); }
    using Mem = BOOL(WINAPI*)(HANDLE, PROCESS_MEMORY_COUNTERS*, DWORD);
    auto mem = reinterpret_cast<Mem>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "K32GetProcessMemoryInfo"));
    fprintf(f, "frame,local_mb,budget_mb,nonlocal_mb,private_mb\n");
    for (;; Sleep(1000)) {
        DXGI_QUERY_VIDEO_MEMORY_INFO l = {}, m = {}, x;
        for (int i = 0; i < n; ++i) {
            if (ad[i]->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &x) == S_OK && x.CurrentUsage > l.CurrentUsage) { l = x; ad[i]->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_NON_LOCAL, &m); }
        }
        PROCESS_MEMORY_COUNTERS_EX c = {}; if (mem) mem(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&c), sizeof c);
        fprintf(f, "%ld,%llu,%llu,%llu,%llu\n", rig::g_frame, l.CurrentUsage >> 20, l.Budget >> 20, m.CurrentUsage >> 20, static_cast<unsigned long long>(c.PrivateUsage) >> 20); fflush(f);
    }
}
struct Auto { Auto() { wchar_t e[MAX_PATH]; GetModuleFileNameW(nullptr, e, MAX_PATH); if (wcsstr(e, L"Win64-Shipping")) CloseHandle(CreateThread(nullptr, 0, Vram, nullptr, 0, nullptr)); } } g_auto;
}
