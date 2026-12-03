// wowatmos: height fog / volumetric fog / sun shadows for WoW 1.12.1.
// Loaded by the VanillaFixes loader through dlls.txt, like nampower or UnitXP_SP3.

#include <windows.h>

#include <string>

#include "MinHook.h"
#include "config.h"
#include "device_hooks.h"
#include "game.h"
#include "log.h"
#include "lua_api.h"
#include "renderer.h"

namespace {

typedef int(__thiscall* RenderWorldFn)(void* self);
typedef void(__thiscall* ReleaseD3dResourcesFn)(void* self, int flag);

RenderWorldFn oRenderWorld = nullptr;
ReleaseD3dResourcesFn oReleaseD3dResources = nullptr;
// CGxDeviceD3d::ReleaseResources(flag): flag 0 before a Reset, 1 before the device is destroyed
constexpr uintptr_t kReleaseD3dResources = 0x599900;

std::string g_dir;            // WoW.exe folder, with trailing backslash
bool g_disabled = false;      // permanently off (unknown client, comfyatmos, crash)
bool g_checkedConflicts = false;

// ---------------------------------------------------------------- hotkeys
struct Key {
  int vk;
  bool down = false;
};

bool pressed(Key& k) {
  bool now = (GetAsyncKeyState(k.vk) & 0x8000) != 0;
  bool edge = now && !k.down;
  k.down = now;
  return edge;
}

void pollHotkeys() {
  static Key f11{VK_F11}, f12{VK_F12};
  bool e11 = pressed(f11);
  bool e12 = pressed(f12);
  if (!wa::g_cfg.hotkeys || !wa::game::inForeground()) return;
  bool ctrl = (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0;
  bool shift = (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0;

  if (e11) {
    if (ctrl) {
      wa::g_cfg.enabled = !wa::g_cfg.enabled;
      WA_LOG("hotkey: effects %s", wa::g_cfg.enabled ? "on" : "off");
    } else if (shift) {
      wa::g_cfg.debugView = (wa::g_cfg.debugView + 1) % 10;
      WA_LOG("hotkey: debug view %d", wa::g_cfg.debugView);
    } else {
      // keep the in-game toggles across a reload
      bool enabled = wa::g_cfg.enabled;
      wa::loadConfig((g_dir + "wowatmos.ini").c_str());
      wa::g_cfg.enabled = enabled && wa::g_cfg.enabled;
      WA_LOG("hotkey: ini reloaded");
    }
  }
  if (e12 && ctrl) {
    wa::armFrameLog();
    WA_LOG("hotkey: frame log armed for the next frame");
  }
}

// ---------------------------------------------------------------- render
// SEH around our own drawing: an access violation in our code turns the
// effects off for the session instead of taking the game down.
bool renderGuarded(IDirect3DDevice9* dev) {
  __try {
    wa::g_renderer.render(dev);
    return true;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    wa::g_internal = false;
    return false;
  }
}

int __fastcall hkRenderWorld(void* self, void* /*edx*/) {
  IDirect3DDevice9* dev = g_disabled ? nullptr : wa::game::d3dDevice();
  if (!dev) return oRenderWorld(self);

  if (!g_checkedConflicts) {
    g_checkedConflicts = true;
    if (GetModuleHandleA("comfyatmos.dll")) {
      WA_LOG("comfyatmos.dll is loaded: wowatmos turns itself off to avoid drawing the effects twice");
      g_disabled = true;
      return oRenderWorld(self);
    }
  }

  wa::hookDevice(dev);
  pollHotkeys();
  // the addon API; a /reload makes a new Lua state, so look about once a second
  static int s_luaCheck = 0;
  if (++s_luaCheck >= 60) {
    s_luaCheck = 0;
    wa::lua::ensureRegistered(g_dir + "wowatmos.ini");
  }

  // Login, character select and loading screens draw their 3D scenes through
  // RenderWorld too: no player there, so no effects (they hazed and glowed).
  {
    wa::game::Vec3 player;
    if (!wa::game::playerPosition(player)) {
      static bool s_logged = false;
      if (!s_logged) {
        s_logged = true;
        WA_LOG("no player in the world (login / character select): effects off until there is one");
      }
      return oRenderWorld(self);
    }
  }

  wa::checkDepthBinding(dev);
  wa::worldBegin();
  wa::g_inWorld = true;
  int result = oRenderWorld(self);
  wa::g_inWorld = false;
  wa::worldEnd();

  if (!renderGuarded(dev)) {
    WA_LOG("renderer: exception, effects disabled for this session");
    g_disabled = true;
  }
  return result;
}

void __fastcall hkReleaseD3dResources(void* self, void* /*edx*/, int flag) {
  if (flag == 1) wa::g_renderer.releaseAll();
  oReleaseD3dResources(self, flag);
}

void onReset(IDirect3DDevice9* dev, bool after, HRESULT hr) { wa::g_renderer.onReset(dev, after, hr); }
void onBeforeWater(IDirect3DDevice9* dev) { wa::g_renderer.captureBed(dev); }
void onCaster(IDirect3DDevice9* dev, D3DPRIMITIVETYPE t, INT base, UINT minIdx, UINT nv, UINT start, UINT prims,
              const float root[3], int rootState, int bones, const D3DMATRIX& view, const float proj[4][4]) {
  wa::g_renderer.drawCaster(dev, t, base, minIdx, nv, start, prims, root, rootState, bones, view, proj);
}
void onOpaqueDone(IDirect3DDevice9* dev) { wa::g_renderer.onOpaqueDone(dev); }
void onText(IDirect3DDevice9* dev, D3DPRIMITIVETYPE t, INT base, UINT minIdx, UINT nv, UINT start, UINT prims) {
  wa::g_renderer.drawTextMask(dev, t, base, minIdx, nv, start, prims);
}
void onWaterDone(IDirect3DDevice9* dev) { wa::g_renderer.onWaterDone(dev); }
float onBlob(const float center[3]) { return wa::g_renderer.blobKeep(center); }
void onWater(IDirect3DDevice9* dev, D3DPRIMITIVETYPE t, INT base, UINT minIdx, UINT nv, UINT start, UINT prims) {
  wa::g_renderer.drawWaterMask(dev, t, base, minIdx, nv, start, prims);
}

// ---------------------------------------------------------------- attach
std::string exeDir() {
  char path[MAX_PATH] = {};
  GetModuleFileNameA(nullptr, path, MAX_PATH);
  std::string s = path;
  size_t slash = s.find_last_of("\\/");
  return slash == std::string::npos ? std::string() : s.substr(0, slash + 1);
}

bool install() {
  g_dir = exeDir();
  wa::log::open((g_dir + "wowatmos.log").c_str());
  WA_LOG("wowatmos %s loaded", WOWATMOS_VERSION);
  wa::loadConfig((g_dir + "wowatmos.ini").c_str());

  if (!wa::game::isSupportedClient()) {
    WA_LOG("not WoW 1.12.1 (5875): staying inactive");
    return false;
  }
  MH_STATUS st = MH_Initialize();
  if (st != MH_OK && st != MH_ERROR_ALREADY_INITIALIZED) {
    WA_LOG("MH_Initialize failed");
    return false;
  }
  if (MH_CreateHook(reinterpret_cast<void*>(wa::game::kRenderWorld), reinterpret_cast<void*>(&hkRenderWorld),
                    reinterpret_cast<void**>(&oRenderWorld)) != MH_OK ||
      MH_CreateHook(reinterpret_cast<void*>(kReleaseD3dResources), reinterpret_cast<void*>(&hkReleaseD3dResources),
                    reinterpret_cast<void**>(&oReleaseD3dResources)) != MH_OK) {
    WA_LOG("MH_CreateHook failed");
    return false;
  }
  wa::lua::installHooks();  // optional: without it only the addon API is missing
  if (MH_EnableHook(MH_ALL_HOOKS) != MH_OK) {
    WA_LOG("MH_EnableHook failed");
    return false;
  }
  wa::setResetCallback(&onReset);
  wa::setWaterCallback(&onWater);
  wa::setBeforeWaterCallback(&onBeforeWater);
  wa::setCasterCallback(&onCaster);
  wa::setBlobCallback(&onBlob);
  wa::setTextCallback(&onText);
  wa::setWaterDoneCallback(&onWaterDone);
  wa::setOpaqueDoneCallback(&onOpaqueDone);
  WA_LOG("hooks installed (RenderWorld 0x%08X, ReleaseD3dResources 0x%08X)", (unsigned)wa::game::kRenderWorld,
         (unsigned)kReleaseD3dResources);
  return true;
}

}  // namespace

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID reserved) {
  switch (reason) {
    case DLL_PROCESS_ATTACH:
      DisableThreadLibraryCalls(module);
      // Hooks are only created here (MinHook allocates and patches; no other
      // DLL is loaded and no thread is waited on), so this is loader-lock safe.
      install();
      break;
    case DLL_PROCESS_DETACH:
      if (reserved == nullptr) {  // FreeLibrary, not process exit
        MH_DisableHook(MH_ALL_HOOKS);
        MH_Uninitialize();
      }
      wa::log::close();
      break;
  }
  return TRUE;
}
