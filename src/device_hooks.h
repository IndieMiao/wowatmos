#pragma once

#include <d3d9.h>

#include <cstdint>

namespace wa {

// What the game told the device while it drew the 3D world this frame.
// Filled by the vtable hooks below, only between RenderWorld start and end.
struct WorldCapture {
  bool haveView = false;
  bool haveProj = false;
  D3DMATRIX view{};        // last D3DTS_VIEW set during the world
  D3DMATRIX proj{};        // last perspective D3DTS_PROJECTION set during the world
  bool haveViewport = false;
  D3DVIEWPORT9 viewport{}; // viewport of the last perspective draw setup
  bool haveSun = false;
  D3DVECTOR sunDirection{}; // direction the light travels (D3DLIGHT9::Direction)
  D3DCOLORVALUE sunDiffuse{};
  D3DCOLORVALUE sunAmbient{};
  bool haveFog = false;
  D3DCOLOR fogColor = 0;
  float fogStart = 0.f, fogEnd = 0.f;

  void beginFrame() {
    // keep last frame's values as a fallback; only the flags say "fresh"
    haveView = haveProj = haveViewport = haveSun = haveFog = false;
  }
};

extern WorldCapture g_capture;

// True while the game is inside RenderWorld (set by dllmain's detour).
extern bool g_inWorld;
// True while our own renderer issues device calls: the hooks pass them through untouched.
extern bool g_internal;

// Depth swap: while set, every SetDepthStencilSurface(from) becomes SetDepthStencilSurface(to).
void setDepthSubstitute(IDirect3DSurface9* from, IDirect3DSurface9* to);
// Calls the real SetDepthStencilSurface (bypassing the substitution).
HRESULT setDepthStencilRaw(IDirect3DDevice9* dev, IDirect3DSurface9* s);

// Hooks the device's vtable (idempotent; call every frame with the current device).
void hookDevice(IDirect3DDevice9* dev);

// Frame log: when armed, the next world frame logs every draw call with its state.
void armFrameLog();
bool frameLogActive();
void frameLogBegin();
void frameLogEnd();

// Renderer callbacks around IDirect3DDevice9::Reset.
using ResetCallback = void (*)(IDirect3DDevice9* dev, bool after, HRESULT result);
void setResetCallback(ResetCallback cb);

bool isPerspective(const D3DMATRIX& m);

}  // namespace wa
