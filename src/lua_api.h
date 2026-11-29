#pragma once

#include <string>

namespace wa::lua {

// Hooks the client's "C function inside WoW.exe" check (needed so Lua may call
// functions that live in this DLL). Call once at load.
bool installHooks();

// Registers the global table WowAtmos in the current UI Lua state if it is not
// there yet (a /reload creates a new state). Call from the main thread
// outside of Lua, e.g. from the RenderWorld hook. Cheap when already registered.
void ensureRegistered(const std::string& iniPath);

}  // namespace wa::lua
