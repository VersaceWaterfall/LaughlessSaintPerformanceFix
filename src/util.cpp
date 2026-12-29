// Log file and clock.
#include "fix.h"
#include <stdarg.h>
#include <stdio.h>

namespace lpf {
namespace {
HANDLE g_log = INVALID_HANDLE_VALUE;
SRWLOCK g_lock = SRWLOCK_INIT;
int64_t g_freq = 1;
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
    AcquireSRWLockExclusive(&g_lock);
    DWORD w; WriteFile(g_log, line, static_cast<DWORD>(n), &w, nullptr);
    ReleaseSRWLockExclusive(&g_lock);
}

int64_t Now() { LARGE_INTEGER t; QueryPerformanceCounter(&t); return t.QuadPart; }
double TicksToMs(int64_t ticks) { return static_cast<double>(ticks) * 1000.0 / static_cast<double>(g_freq); }
}  // namespace lpf
