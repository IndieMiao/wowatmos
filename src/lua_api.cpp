// Lua API for the WowAtmos addon:
//   WowAtmos.Get("fog.density")           -> number, or nil for an unknown key
//   WowAtmos.Set("fog.density", 0.005)    -> true / nil; takes effect next frame
//   WowAtmos.Save()                        -> writes wowatmos.ini
//   WowAtmos.Reload()                      -> re-reads wowatmos.ini
//   WowAtmos.Defaults()                    -> built-in defaults (not saved)
//   WowAtmos.Version                       -> string
//
// Lua functions and addresses for the 1.12.1 client from UnitXP_SP3
// (Vanilla1121_functions.cpp). The client's Lua C functions are __fastcall(L).

#include "lua_api.h"

#include <windows.h>

#include <cstdint>

#include "MinHook.h"
#include "config.h"
#include "log.h"

namespace wa::lua {

namespace {

typedef int(__fastcall* LuaCFunction)(void* L);
struct LuaReg {
  const char* name;
  LuaCFunction func;
};

typedef void*(__fastcall* GetContextFn)();
typedef void(__fastcall* PushStringFn)(void* L, const char* s);
typedef void(__fastcall* PushNumberFn)(void* L, double n);
typedef void(__fastcall* PushNilFn)(void* L);
typedef void(__fastcall* PushBooleanFn)(void* L, int b);
typedef const char*(__fastcall* ToStringFn)(void* L, int idx);
typedef double(__fastcall* ToNumberFn)(void* L, int idx);
typedef int(__fastcall* GetTopFn)(void* L);
typedef void(__fastcall* SetTopFn)(void* L, int idx);
typedef int(__fastcall* TypeFn)(void* L, int idx);
typedef void(__fastcall* GetTableFn)(void* L, int idx);
typedef void(__fastcall* SetTableFn)(void* L, int idx);
typedef void(__fastcall* OpenLibFn)(void* L, const char* name, const LuaReg* l, int nup);
typedef void(__fastcall* AddressCheckFn)(uint32_t addr);

const auto pGetContext = reinterpret_cast<GetContextFn>(0x7040D0);
const auto pPushString = reinterpret_cast<PushStringFn>(0x6F3890);
const auto pPushNumber = reinterpret_cast<PushNumberFn>(0x6F3810);
const auto pPushNil = reinterpret_cast<PushNilFn>(0x6F37F0);
const auto pPushBoolean = reinterpret_cast<PushBooleanFn>(0x6F39F0);
const auto pToString = reinterpret_cast<ToStringFn>(0x6F3690);
const auto pToNumber = reinterpret_cast<ToNumberFn>(0x6F3620);
const auto pGetTop = reinterpret_cast<GetTopFn>(0x6F3070);
const auto pSetTop = reinterpret_cast<SetTopFn>(0x6F3080);
const auto pType = reinterpret_cast<TypeFn>(0x6F3400);
const auto pGetTable = reinterpret_cast<GetTableFn>(0x6F3A40);
const auto pSetTable = reinterpret_cast<SetTableFn>(0x6F3E20);
const auto pOpenLib = reinterpret_cast<OpenLibFn>(0x6F4DC0);
// The client rejects Lua C functions outside WoW.exe; UnitXP_SP3 and SuperWoW
// turn this check off the same way.
constexpr uintptr_t kAddressCheck = 0x42A320;

constexpr int kGlobalsIndex = -10001;  // LUA_GLOBALSINDEX (Lua 5.0)
constexpr int kTypeNil = 0;
constexpr int kTypeNumber = 3;
constexpr int kTypeString = 4;

AddressCheckFn oAddressCheck = nullptr;
void __fastcall hkAddressCheck(uint32_t) {}

std::string g_iniPath;
void* g_registeredIn = nullptr;

inline bool validPtr(void* p) { return p && (reinterpret_cast<uintptr_t>(p) & 1) == 0; }

int __fastcall luaGet(void* L) {
  if (pGetTop(L) < 1 || pType(L, 1) != kTypeString) {
    pPushNil(L);
    return 1;
  }
  double v;
  if (configGet(pToString(L, 1), v))
    pPushNumber(L, v);
  else
    pPushNil(L);
  return 1;
}

int __fastcall luaSet(void* L) {
  if (pGetTop(L) < 2 || pType(L, 1) != kTypeString ||
      (pType(L, 2) != kTypeNumber && pType(L, 2) != kTypeString)) {
    pPushNil(L);
    return 1;
  }
  if (configSet(pToString(L, 1), pToNumber(L, 2)))
    pPushBoolean(L, 1);
  else
    pPushNil(L);
  return 1;
}

int __fastcall luaSave(void* L) {
  pPushBoolean(L, saveConfig(g_iniPath.c_str()) ? 1 : 0);
  return 1;
}

int __fastcall luaReload(void* L) {
  pPushBoolean(L, loadConfig(g_iniPath.c_str()) ? 1 : 0);
  return 1;
}

int __fastcall luaDefaults(void* L) {
  resetConfig();
  pPushBoolean(L, 1);
  return 1;
}

const LuaReg kFunctions[] = {
    {"Get", &luaGet},       {"Set", &luaSet},           {"Save", &luaSave},
    {"Reload", &luaReload}, {"Defaults", &luaDefaults}, {nullptr, nullptr},
};

}  // namespace

bool installHooks() {
  if (MH_CreateHook(reinterpret_cast<void*>(kAddressCheck), reinterpret_cast<void*>(&hkAddressCheck),
                    reinterpret_cast<void**>(&oAddressCheck)) != MH_OK) {
    WA_LOG("lua: could not hook the function address check; the addon API stays off");
    return false;
  }
  return true;
}

void ensureRegistered(const std::string& iniPath) {
  if (!oAddressCheck) return;
  void* L = pGetContext();
  if (!validPtr(L)) return;
  if (L == g_registeredIn) {
    // same state: still there? (cheap global lookup)
    pPushString(L, "WowAtmos");
    pGetTable(L, kGlobalsIndex);
    bool present = pType(L, -1) != kTypeNil;
    pSetTop(L, -2);
    if (present) return;
  }
  g_iniPath = iniPath;
  int top = pGetTop(L);
  pOpenLib(L, "WowAtmos", kFunctions, 0);  // leaves the table on the stack
  pPushString(L, "Version");
  pPushString(L, "0.2");
  pSetTable(L, -3);
  pSetTop(L, top);
  g_registeredIn = L;
  WA_LOG("lua: WowAtmos API registered in Lua state %p", L);
}

}  // namespace wa::lua
