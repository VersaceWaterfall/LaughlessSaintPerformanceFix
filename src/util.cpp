// Log file and clock.
#include "fix.h"
#include <stdarg.h>
#include <stdio.h>

namespace lpf {
namespace {
HANDLE g_log = INVALID_HANDLE_VALUE;
SRWLOCK g_lock = SRWLOCK_INIT;
int64_t g_freq = 1;

#ifdef LPF_RIG
// Test rig: the game thread's lines are written by a thread of their own. A single WriteFile can take 15 ms while the disk is busy,
// and the rig would then measure its own log.
struct Line { int n; char text[1200]; };
Line g_queue[256];
volatile LONG g_head = 0, g_tail = 0;  // the game thread fills at head, the writer empties at tail
HANDLE g_wake = nullptr;
DWORD WINAPI Writer(void*)
{
    for (;;) {
        WaitForSingleObject(g_wake, INFINITE);
        for (; g_tail != g_head; InterlockedIncrement(&g_tail)) {
            const Line& l = g_queue[g_tail & 255];
            AcquireSRWLockExclusive(&g_lock);
            DWORD w; WriteFile(g_log, l.text, static_cast<DWORD>(l.n), &w, nullptr);
            ReleaseSRWLockExclusive(&g_lock);
        }
    }
}
bool Queue(const char* text, int n)
{
    if (GetCurrentThreadId() != g_gameThread) return false;
    if (!g_wake) {
        g_wake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        if (HANDLE t = g_wake ? CreateThread(nullptr, 0, Writer, nullptr, 0, nullptr) : nullptr) CloseHandle(t);
    }
    if (!g_wake || g_head - g_tail >= 256) return false;
    Line& l = g_queue[g_head & 255];
    for (int i = 0; i < n; ++i) l.text[i] = text[i];
    l.n = n;
    InterlockedIncrement(&g_head);
    SetEvent(g_wake);
    return true;
}
#endif
}

void LogOpen(const wchar_t* path)
{
    LARGE_INTEGER f; QueryPerformanceFrequency(&f); g_freq = f.QuadPart;
    if (!path) { g_log = GetStdHandle(STD_OUTPUT_HANDLE); return; }
    wchar_t prev[MAX_PATH + 8];
    swprintf(prev, MAX_PATH + 8, L"%ls.old", path);
    MoveFileExW(path, prev, MOVEFILE_REPLACE_EXISTING);  // the previous session's log is kept
    g_log = CreateFileW(path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
}

void Log(const char* fmt, ...)
{
    if (g_log == INVALID_HANDLE_VALUE) return;
    char line[1200];
    SYSTEMTIME t; GetLocalTime(&t);
    int n = snprintf(line, sizeof line, "%02d:%02d:%02d.%03d ", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds);
    va_list a; va_start(a, fmt);
    const int m = vsnprintf(line + n, sizeof line - static_cast<size_t>(n) - 2, fmt, a);
    va_end(a);
    if (m < 0) return;
    n = n + m < static_cast<int>(sizeof line) - 2 ? n + m : static_cast<int>(sizeof line) - 3;
    line[n++] = '\r'; line[n++] = '\n';
#ifdef LPF_RIG
    if (Queue(line, n)) return;
#endif
    AcquireSRWLockExclusive(&g_lock);
    DWORD w; WriteFile(g_log, line, static_cast<DWORD>(n), &w, nullptr);
    ReleaseSRWLockExclusive(&g_lock);
}

int64_t Now() { LARGE_INTEGER t; QueryPerformanceCounter(&t); return t.QuadPart; }
double TicksToMs(int64_t ticks) { return static_cast<double>(ticks) * 1000.0 / static_cast<double>(g_freq); }
}  // namespace lpf
