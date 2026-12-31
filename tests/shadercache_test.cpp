// Offline test of ShaderCachePlain with this PC's own D3DSCache.dll: no game, no graphics card, no real cache file. Works on a file it makes
// in the folder given, which must be on an NTFS drive: <folder>\D3DSCache\test\x.dxcache. Usage: shadercache_test.exe <empty folder>
#include "../src/patch.h"
#include <stdio.h>
#include <string.h>
using namespace lpf;
namespace lpf { Config g_cfg; Sites g_sites; }
static int bad = 0;
static void Check(bool ok, const char* what) { printf("%s %s\n", ok ? "ok  " : "FAIL", what); fflush(stdout); bad += !ok; }
static void* Entry(HMODULE m, const char* name)
{
    auto* b = reinterpret_cast<uint8_t*>(m);
    const auto& dir = reinterpret_cast<IMAGE_NT_HEADERS64*>(b + *reinterpret_cast<int32_t*>(b + 0x3C))->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    for (auto* d = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>(b + dir.VirtualAddress); d->Name; ++d) {
        auto* n = reinterpret_cast<IMAGE_THUNK_DATA64*>(b + d->OriginalFirstThunk); auto* iat = reinterpret_cast<void**>(b + d->FirstThunk);
        for (; n->u1.AddressOfData; ++n, ++iat)
            if (!IMAGE_SNAP_BY_ORDINAL64(n->u1.Ordinal) && !strcmp(reinterpret_cast<IMAGE_IMPORT_BY_NAME*>(b + n->u1.AddressOfData)->Name, name)) return *iat;
    }
    return nullptr;
}
static bool Packed(const wchar_t* f) { const DWORD a = GetFileAttributesW(f); return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_COMPRESSED); }
static bool Plain(const wchar_t* f, int ms) { for (int i = 0; i < ms / 10 && Packed(f); ++i) Sleep(10); return !Packed(f); }
static BOOL Pack(HANDLE h) { USHORT v = 1; DWORD n; return DeviceIoControl(h, 0x9C040, &v, 2, nullptr, 0, &n, nullptr); }
constexpr int kSize = 16 << 20;
static char g_data[1 << 16];
static HANDLE Make(const wchar_t* f)
{
    HANDLE h = CreateFileW(f, GENERIC_READ | GENERIC_WRITE, 3, nullptr, CREATE_NEW, 0, nullptr);
    Pack(h);
    for (int i = 0; i < kSize; i += sizeof g_data) { memset(g_data, 'a' + (i >> 16) % 26, sizeof g_data); DWORD n; WriteFile(h, g_data, sizeof g_data, &n, nullptr); }
    return h;
}
static bool Same(const wchar_t* f)
{
    HANDLE h = CreateFileW(f, GENERIC_READ, 7, nullptr, OPEN_EXISTING, 0, nullptr); bool ok = h != INVALID_HANDLE_VALUE;
    for (int i = 0; ok && i < kSize; i += sizeof g_data) {
        DWORD n = 0; ok = ReadFile(h, g_data, sizeof g_data, &n, nullptr) && n == sizeof g_data;
        for (char c : g_data) ok = ok && c == 'a' + (i >> 16) % 26;
    }
    CloseHandle(h); return ok;
}
int wmain(int argc, wchar_t** argv)
{
    if (argc < 2) return 2;
    LogOpen(nullptr);
    wchar_t dir[400], f[400], wal[400], other[400];
    swprintf(dir, 400, L"%ls\\D3DSCache", argv[1]); CreateDirectoryW(dir, nullptr); lstrcatW(dir, L"\\test"); CreateDirectoryW(dir, nullptr);
    swprintf(f, 400, L"%ls\\x.dxcache", dir); swprintf(wal, 400, L"%ls\\x.dxcache-wal", dir); swprintf(other, 400, L"%ls\\x.dxcache", argv[1]);
    const wchar_t* const files[] = {f, wal, other};
    for (const wchar_t* n : files) CloseHandle(Make(n));
    if (!Packed(f)) { puts("this drive cannot compress files, or the folder was not empty"); return 2; }
    const bool on = argc < 3;  // any second argument: with the setting off
    g_cfg.shaderCachePlain = on;
    Check(!GetModuleHandleW(L"D3DSCache.dll"), "D3DSCache.dll is not loaded yet");
    Check(InstallShaderCacheFix() == on, on ? "installed" : "off");
    HMODULE m = LoadLibraryW(L"D3DSCache.dll");
    auto openW = reinterpret_cast<decltype(&CreateFileW)>(Entry(m, "CreateFileW")); auto control = reinterpret_cast<decltype(&DeviceIoControl)>(Entry(m, "DeviceIoControl"));
    auto open2 = reinterpret_cast<HANDLE(WINAPI*)(LPCWSTR, DWORD, DWORD, DWORD, void*)>(Entry(m, "CreateFile2"));
    if (!on) {
        HANDLE h = openW(f, GENERIC_READ | GENERIC_WRITE, 3, nullptr, OPEN_EXISTING, 0x80, nullptr);
        Sleep(500); Check(Packed(f), "off: the file stays compressed"); CloseHandle(h); return bad;
    }
    for (int i = 1; i < 3; ++i) { HANDLE h = openW(files[i], GENERIC_READ | GENERIC_WRITE, 3, nullptr, OPEN_EXISTING, 0x80, nullptr); CloseHandle(h); }
    Sleep(500); Check(Packed(wal) && Packed(other), "other files keep their compression");
    HANDLE h = openW(f, GENERIC_READ | GENERIC_WRITE, 3, nullptr, OPEN_EXISTING, 0x80, nullptr);
    Check(h != INVALID_HANDLE_VALUE && Plain(f, 20000), "the cache file is unpacked while it is open");
    USHORT v = 1; DWORD n = 77;
    Check(control(h, 0x9C040, &v, 2, nullptr, 0, &n, nullptr) && !n && !Packed(f), "a request to compress it is answered, not done");
    v = 9; Check(control(h, 0x9003C, nullptr, 0, &v, 2, &n, nullptr) && n == 2 && v == 0, "other requests get through");
    HANDLE h2 = open2(wal, GENERIC_READ | GENERIC_WRITE, 3, OPEN_EXISTING, nullptr);
    v = 0; Check(h2 != INVALID_HANDLE_VALUE && control(h2, 0x9C040, &v, 2, nullptr, 0, &n, nullptr) && !Packed(wal), "a request for another file gets through");
    CloseHandle(h2); CloseHandle(h);
    Check(Same(f), "its content is the same");
    SetLastError(0); h = openW(L"C:\\no such folder\\D3DSCache\\test\\y.dxcache", GENERIC_READ, 3, nullptr, OPEN_EXISTING, 0, nullptr);
    Check(h == INVALID_HANDLE_VALUE && GetLastError() == ERROR_PATH_NOT_FOUND, "a failed open keeps its error code");
    Sleep(200); printf(bad ? "%d FAILED\n" : "all ok (%d)\n", bad);
    return bad;
}
