// Windows' shader cache without NTFS compression (ShaderCachePlain, off by default).
// The graphics driver looks every new pipeline up in Windows' shader cache (D3DSCache.dll, one SQLite file *.dxcache per program). Every
// 10-70 s a background thread writes that database's journal back, about 200 pages of 4 KB, and holds a lock meanwhile: 150-240 ms in
// which a frame that needs a pipeline for the first time waits. D3DSCache.dll switches NTFS compression on for the file, and then a
// small write costs many times more. The compression saves next to nothing, the shaders in the file are packed already.
// With this on, in this process only:
//  * the request to compress a *.dxcache file is answered with "done" and not passed on;
//  * a cache file of this game that is compressed already is unpacked once, by a thread of ours, as soon as Windows opens it (that is
//    while the game starts). Only files that D3DSCache.dll opens in this process are touched, and only this property of them.
// D3DSCache.dll itself is not changed: three entries of its import table lead here instead of to Windows. If the DLL does not look as
// expected, nothing is done. Read at the start. After switching it off, Windows compresses the file again the next time it opens it.
#include "patch.h"
#include <string.h>

namespace lpf {
namespace {
constexpr DWORD kSetCompression = 0x9C040;  // FSCTL_SET_COMPRESSION, followed by a 16-bit format: 0 = none
bool g_on;
using OpenW = HANDLE(WINAPI*)(LPCWSTR, DWORD, DWORD, LPSECURITY_ATTRIBUTES, DWORD, DWORD, HANDLE);
using Open2 = HANDLE(WINAPI*)(LPCWSTR, DWORD, DWORD, DWORD, LPCREATEFILE2_EXTENDED_PARAMETERS);
using ControlFn = BOOL(WINAPI*)(HANDLE, DWORD, LPVOID, DWORD, LPVOID, DWORD, LPDWORD, LPOVERLAPPED);
OpenW g_openW; Open2 g_open2; ControlFn g_control;

bool IsCacheFile(const wchar_t* name, size_t n)  // ...\D3DSCache\<program>\<device>.dxcache, not its -wal and -shm
{
    constexpr wchar_t end[] = L".dxcache", folder[] = L"\\D3DSCache\\";
    if (n < 20 || CompareStringOrdinal(name + n - 8, 8, end, 8, TRUE) != CSTR_EQUAL) return false;
    for (size_t i = 0; i + 11 <= n; ++i) if (CompareStringOrdinal(name + i, 11, folder, 11, TRUE) == CSTR_EQUAL) return true;
    return false;
}
const wchar_t* Short(const wchar_t* name)  // the program's folder in the cache and the file, for the log
{
    const wchar_t* cut = name; int n = 0;
    for (const wchar_t* c = name + lstrlenW(name); c > name; --c) if (c[-1] == L'\\' && ++n == 2) { cut = c; break; }
    return cut;
}

struct Job { wchar_t name[MAX_PATH * 2]; } g_jobs[4];
LONG g_numJobs = 0;  // g_jobLock
SRWLOCK g_jobLock = SRWLOCK_INIT;

DWORD WINAPI Unpack(void* p)
{
    const wchar_t* name = static_cast<Job*>(p)->name;
    HANDLE h = CreateFileW(name, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) { Log("[shader cache] %ls stays compressed: cannot open it (%lu)", Short(name), GetLastError()); return 0; }
    LARGE_INTEGER size = {}; ULARGE_INTEGER onDisk = {}, room = {};
    onDisk.LowPart = GetCompressedFileSizeW(name, &onDisk.HighPart);
    wchar_t folder[MAX_PATH * 2]; lstrcpynW(folder, name, MAX_PATH * 2);
    if (wchar_t* c = wcsrchr(folder, L'\\')) c[1] = 0;
    // It grows to its full size, usually by 1-3 %.
    const uint64_t reserve = 2ull << 30;
    if (!GetFileSizeEx(h, &size) || !GetDiskFreeSpaceExW(folder, &room, nullptr, nullptr) || room.QuadPart < static_cast<uint64_t>(size.QuadPart) + reserve)
        Log("[shader cache] %ls stays compressed: not enough free disk space", Short(name));
    else {
        USHORT none = 0; DWORD got = 0; const int64_t t = Now();
        const BOOL ok = DeviceIoControl(h, kSetCompression, &none, sizeof none, nullptr, 0, &got, nullptr);
        const DWORD e = ok ? 0 : GetLastError();
        Log("[shader cache] %ls: compression %s after %.0f ms (error %lu), %llu MB, %llu MB on disk before", Short(name), ok ? "taken off" : "NOT taken off",
            TicksToMs(Now() - t), e, static_cast<unsigned long long>(size.QuadPart) >> 20, static_cast<unsigned long long>(onDisk.QuadPart) >> 20);
    }
    CloseHandle(h);
    return 0;
}

void Opened(const wchar_t* name, HANDLE h, DWORD flags)
{
    const DWORD e = GetLastError();
    const int len = name ? lstrlenW(name) : 0;
    if (len && len < MAX_PATH * 2 && IsCacheFile(name, static_cast<size_t>(len))) {
        BY_HANDLE_FILE_INFORMATION i = {};
        const bool open = h != INVALID_HANDLE_VALUE && GetFileInformationByHandle(h, &i), packed = i.dwFileAttributes & FILE_ATTRIBUTE_COMPRESSED;
        static volatile LONG logged = 0;
        if (InterlockedIncrement(&logged) <= 8)
            Log("[shader cache] Windows opens %ls: %s, compressed %d, flags %08lX, write-through %d", Short(name), open ? "ok" : "failed", packed, flags, (flags & FILE_FLAG_WRITE_THROUGH) != 0);
        if (g_on && open && packed) {
            AcquireSRWLockExclusive(&g_jobLock);
            bool fresh = g_numJobs < 4;
            for (LONG k = 0; k < g_numJobs; ++k) if (!lstrcmpiW(g_jobs[k].name, name)) fresh = false;
            Job* j = fresh ? &g_jobs[g_numJobs++] : nullptr;
            if (j) lstrcpyW(j->name, name);
            ReleaseSRWLockExclusive(&g_jobLock);
            if (HANDLE t = j ? CreateThread(nullptr, 0, Unpack, j, CREATE_SUSPENDED, nullptr) : nullptr) { SetThreadPriority(t, THREAD_PRIORITY_BELOW_NORMAL); ResumeThread(t); CloseHandle(t); }
        }
    }
    SetLastError(e);
}
HANDLE WINAPI HookOpenW(LPCWSTR name, DWORD access, DWORD share, LPSECURITY_ATTRIBUTES sec, DWORD how, DWORD flags, HANDLE like)
{
    HANDLE h = g_openW(name, access, share, sec, how, flags, like);
    Opened(name, h, flags);
    return h;
}
HANDLE WINAPI HookOpen2(LPCWSTR name, DWORD access, DWORD share, DWORD how, LPCREATEFILE2_EXTENDED_PARAMETERS more)
{
    HANDLE h = g_open2(name, access, share, how, more);
    Opened(name, h, more ? more->dwFileFlags | more->dwFileAttributes : 0);
    return h;
}
BOOL WINAPI HookControl(HANDLE h, DWORD code, LPVOID in, DWORD inSize, LPVOID out, DWORD outSize, LPDWORD got, LPOVERLAPPED o)
{
    if (code == kSetCompression && g_on && !o && in && inSize >= 2 && *static_cast<USHORT*>(in)) {
        const DWORD e = GetLastError();
        struct { FILE_NAME_INFO i; wchar_t more[MAX_PATH * 2]; } n;
        if (GetFileInformationByHandleEx(h, FileNameInfo, &n, sizeof n) && IsCacheFile(n.i.FileName, n.i.FileNameLength / 2)) {
            static volatile LONG logged = 0;
            if (InterlockedIncrement(&logged) <= 4) Log("[shader cache] Windows' request to compress the file was not passed on");
            if (got) *got = 0;
            SetLastError(e);
            return TRUE;
        }
        SetLastError(e);
    }
    return g_control(h, code, in, inSize, out, outSize, got, o);
}

void** Import(uint8_t* b, const char* name)  // the one entry of the import table for this function, or nullptr
{
    const auto& dir = reinterpret_cast<IMAGE_NT_HEADERS64*>(b + *reinterpret_cast<int32_t*>(b + 0x3C))->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    void** hit = nullptr; int hits = 0;
    if (dir.VirtualAddress) for (auto* d = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>(b + dir.VirtualAddress); d->Name; ++d) {
        if (!d->OriginalFirstThunk) return nullptr;
        auto* names = reinterpret_cast<IMAGE_THUNK_DATA64*>(b + d->OriginalFirstThunk); auto* iat = reinterpret_cast<void**>(b + d->FirstThunk);
        for (; names->u1.AddressOfData; ++names, ++iat)
            if (!IMAGE_SNAP_BY_ORDINAL64(names->u1.Ordinal) && !strcmp(reinterpret_cast<IMAGE_IMPORT_BY_NAME*>(b + names->u1.AddressOfData)->Name, name)) { hit = iat; ++hits; }
    }
    return hits == 1 && *hit ? hit : nullptr;
}
bool AsksForCompression(uint8_t* b)  // mov edx,9C040h somewhere in its code
{
    const auto* nt = reinterpret_cast<IMAGE_NT_HEADERS64*>(b + *reinterpret_cast<int32_t*>(b + 0x3C));
    const IMAGE_SECTION_HEADER* s = IMAGE_FIRST_SECTION(nt);
    if (memcmp(s->Name, ".text", 6) || s->Misc.VirtualSize < 16) return false;
    const uint8_t *p = b + s->VirtualAddress, *end = p + s->Misc.VirtualSize - 5;
    while (p < end && (p = static_cast<const uint8_t*>(memchr(p, 0xBA, static_cast<size_t>(end - p))))) { if (!memcmp(p, "\xBA\x40\xC0\x09\x00", 5)) return true; ++p; }
    return false;
}
void Attach(uint8_t* b)
{
    static volatile LONG once = 0;
    if (InterlockedExchange(&once, 1)) return;
    void **openW = Import(b, "CreateFileW"), **open2 = Import(b, "CreateFile2"), **control = Import(b, "DeviceIoControl");
    if (!openW || !open2 || !control || !AsksForCompression(b)) { Log("[shader cache] NOT installed: this version of D3DSCache.dll does not look as expected"); return; }
    g_openW = reinterpret_cast<OpenW>(*openW); g_open2 = reinterpret_cast<Open2>(*open2); g_control = reinterpret_cast<ControlFn>(*control);
    // The compression request first: if a later entry cannot be written, nothing is unpacked, and nothing is packed either.
    const bool ok = WritePointer(control, reinterpret_cast<void*>(&HookControl)) && WritePointer(openW, reinterpret_cast<void*>(&HookOpenW)) && WritePointer(open2, reinterpret_cast<void*>(&HookOpen2));
    Log(ok ? "[shader cache] installed: ShaderCachePlain %d" : "[shader cache] NOT complete (%d)", g_on);
}

struct Text { USHORT length, max; const wchar_t* text; };  // UNICODE_STRING
struct Loaded { ULONG flags; const Text *path, *name; void* base; ULONG size; };
void CALLBACK OnDll(ULONG reason, const Loaded* d, void*)  // right after a DLL's imports are filled in, before its own code runs
{
    if (reason == 1 && d->name && d->name->length == 26 && CompareStringOrdinal(d->name->text, 13, L"D3DSCache.dll", 13, TRUE) == CSTR_EQUAL) Attach(static_cast<uint8_t*>(d->base));
}
}  // namespace

bool InstallShaderCacheFix()
{
    g_on = g_cfg.shaderCachePlain != 0;
#ifndef LPF_RIG  // the test rig also logs how the file is opened while the setting is off
    if (!g_on) { Log("[shader cache] off"); return false; }
#endif
    using Register = LONG(NTAPI*)(ULONG, void(CALLBACK*)(ULONG, const Loaded*, void*), void*, void**);
    HMODULE nt = GetModuleHandleW(L"ntdll.dll"); static void* cookie;
    auto reg = nt ? reinterpret_cast<Register>(GetProcAddress(nt, "LdrRegisterDllNotification")) : nullptr;
    if (!reg || reg(0, OnDll, nullptr, &cookie) < 0) { Log("[shader cache] NOT installed: Windows does not say when a DLL is loaded"); return false; }
    if (HMODULE m = GetModuleHandleW(L"D3DSCache.dll")) Attach(reinterpret_cast<uint8_t*>(m));
    return true;
}
}  // namespace lpf
