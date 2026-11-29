#pragma once

// Plain text log next to WoW.exe (wowatmos.log). Thread-safe, flushed per line
// so it survives a game crash.
namespace wa::log {

void open(const char* path);
void close();
void write(const char* fmt, ...);

}  // namespace wa::log

#define WA_LOG(...) ::wa::log::write(__VA_ARGS__)
