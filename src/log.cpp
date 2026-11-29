#include "log.h"

#include <windows.h>

#include <cstdarg>
#include <cstdio>

namespace wa::log {

static FILE* g_file = nullptr;
static CRITICAL_SECTION g_lock;
static bool g_lockInit = false;

void open(const char* path) {
  if (!g_lockInit) {
    InitializeCriticalSection(&g_lock);
    g_lockInit = true;
  }
  EnterCriticalSection(&g_lock);
  if (!g_file) g_file = std::fopen(path, "w");
  LeaveCriticalSection(&g_lock);
}

void close() {
  if (!g_lockInit) return;
  EnterCriticalSection(&g_lock);
  if (g_file) {
    std::fclose(g_file);
    g_file = nullptr;
  }
  LeaveCriticalSection(&g_lock);
}

void write(const char* fmt, ...) {
  if (!g_lockInit) return;
  EnterCriticalSection(&g_lock);
  if (g_file) {
    SYSTEMTIME t;
    GetLocalTime(&t);
    std::fprintf(g_file, "[%02d:%02d:%02d.%03d] ", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds);
    va_list ap;
    va_start(ap, fmt);
    std::vfprintf(g_file, fmt, ap);
    va_end(ap);
    std::fputc('\n', g_file);
    std::fflush(g_file);
  }
  LeaveCriticalSection(&g_lock);
}

}  // namespace wa::log
