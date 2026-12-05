#pragma once

#include <d3d9.h>

#include <cstdint>

namespace wa {

// The client draws the world in several depth bands, each with its own viewport
// depth range and projection (seen in a frame log, 1.12.1):
//   world        viewport z 0.00-0.94, near 0.3, far = farclip
//   far terrain  viewport z 0.95-0.96, near ~744, far ~2100 (the distant mountains)
//   sky          viewport z 0.98-0.98 (flat: not a band, read as sky)
// A band remembers the projection that was active when something was drawn into it.
struct DepthBand {
  float minZ = 0.f, maxZ = 0.f;
  D3DMATRIX proj{};
};

// What the game told the device while it drew the 3D world this frame.
// Filled by the vtable hooks below, only between RenderWorld start and end.
struct WorldCapture {
  // camera: the client renders camera-relative. VIEW matrices alternate between
  // identity, rotation-only and (for a few draws) the full camera transform.
  bool haveRotation = false;
  D3DMATRIX viewRotation{};  // last VIEW with a non-identity rotation
  bool haveFullView = false;
  D3DMATRIX fullView{};      // last VIEW with a real translation (absolute camera)

  static constexpr int kMaxBands = 6;
  DepthBand bands[kMaxBands];
  int bandCount = 0;

  bool haveViewport = false;
  D3DVIEWPORT9 viewport{};   // the world viewport (widest depth range seen)

  // Sun and moon sprites of the sky: each is drawn with its own VIEW matrix whose
  // rotation is a fixed axis swap and whose translation is the body's position
  // in camera space (frame log, 1.12.1).
  unsigned frameId = 0;  // increments every world frame (not reset by beginFrame)
  int skyDraws = 0;  // draws in the sky dome's depth range: none = indoors (the client skips the sky)
  static constexpr int kMaxBodies = 4;
  int bodyCount = 0;
  D3DVECTOR bodies[kMaxBodies]{};  // camera-space positions

  bool haveSun = false;      // first directional light of the frame (the day/night sun)
  D3DVECTOR sunDirection{};  // direction the light travels
  D3DCOLORVALUE sunDiffuse{};
  D3DCOLORVALUE sunAmbient{};

  bool haveFog = false;
  D3DCOLOR fogColor = 0;     // the fog colour used by most fogged draws this frame
  float fogStart = 0.f, fogEnd = 0.f;

  void beginFrame() {
    // keep last frame's values as a fallback; only the flags say "fresh"
    haveRotation = haveFullView = haveViewport = haveSun = haveFog = false;
    bodyCount = 0;
    skyDraws = 0;
    bandCount = 0;
  }
};

extern WorldCapture g_capture;

// True while the game is inside RenderWorld (set by dllmain's detour).
extern bool g_inWorld;
// True while our own renderer issues device calls: the hooks pass them through untouched.
extern bool g_internal;

// Depth swap: while set, every SetDepthStencilSurface(from) becomes SetDepthStencilSurface(to).
// `tex` is the readable depth texture behind `to` (must never stay bound for sampling while it is the depth buffer).
void setDepthSubstitute(IDirect3DSurface9* from, IDirect3DSurface9* to, IDirect3DBaseTexture9* tex = nullptr);
// Calls the real SetDepthStencilSurface (bypassing the substitution).
HRESULT setDepthStencilRaw(IDirect3DDevice9* dev, IDirect3DSurface9* s);

// Hooks the device's vtable (idempotent; call every frame with the current device).
void hookDevice(IDirect3DDevice9* dev);

// Called by dllmain at the start/end of RenderWorld.
void worldBegin();
void worldEnd();

// Frame log: when armed, the next world frame logs every draw call with its state.
void armFrameLog();
// True for the one world frame that was just written to the frame log.
bool frameLoggedThisFrame();
// True while the current world frame is being written to the frame log.
bool frameLogActiveNow();

// Renderer callbacks around IDirect3DDevice9::Reset.
// Called right after each water surface draw, with that draw's arguments, so the
// renderer can draw it again into its water mask.
using WaterCallback = void (*)(IDirect3DDevice9* dev, D3DPRIMITIVETYPE t, INT base, UINT minIdx, UINT nv,
                               UINT start, UINT prims);
void setWaterCallback(WaterCallback cb);
// Called once per frame right before the first water surface is drawn (the
// depth buffer then still holds the river / lake bed).
using BeforeWaterCallback = void (*)(IDirect3DDevice9* dev);
void setBeforeWaterCallback(BeforeWaterCallback cb);

// Called right after each opaque skinned-model draw (the game's M2 vertex
// shaders: bones at c31 + 3*i, projection in c2..c5, output in view space),
// with that draw's arguments, the root bone's view-space position, the camera
// VIEW rotation in use and the game's c2..c5 (to restore after a replay).
// rootState: 1 = the root bone (c31..c33) was uploaded for this draw, 0 = same
// model, next part (nothing, or only the batch constants c17..c30, changed),
// 2 = per-object constants c6..c16 changed but not the root: a new object whose
// root bone we can't see (the mirror holds the previous model's).
// bones: number of bones in the last upload that held the root.
using CasterCallback = void (*)(IDirect3DDevice9* dev, D3DPRIMITIVETYPE t, INT base, UINT minIdx, UINT nv,
                                UINT start, UINT prims, const float rootBone[3], int rootState, int bones,
                                const D3DMATRIX& cameraView, const float gameProj[4][4]);
void setCasterCallback(CasterCallback cb);
// The game's vertex shader constants as last written (mirror), and how many
// registers have been written at all (c0 .. count-1).
const float* vsConstants(int& count);
// The same mirror, plus the range [lo, hi) the game wrote since the previous
// call (empty: hi <= lo) and one past the highest constant ever written.
const float* vsConstantsTakeDirty(int& lo, int& hi, int& high);

// The game's round blob shadow under a unit is about to be drawn; `center` is
// its centre relative to the camera (world axes). Returns how much of it to
// keep: 1 = as the game draws it, 0 = not at all.
using BlobCallback = float (*)(const float center[3]);
// A unit's name text was just drawn (in the world, before our passes).
using TextCallback = void (*)(IDirect3DDevice9* dev, D3DPRIMITIVETYPE t, INT base, UINT minIdx, UINT nv,
                              UINT start, UINT prims);
void setTextCallback(TextCallback cb);
// The game's water surfaces are all drawn (the first other draw after them):
// the water pass runs now, before particles and names are drawn over it.
using WaterDoneCallback = void (*)(IDirect3DDevice9* dev);
void setWaterDoneCallback(WaterDoneCallback cb);
// The opaque world is complete (the first blended draw after the opaque
// models): a pass that must not darken transparents (AO) runs now.
using OpaqueDoneCallback = void (*)(IDirect3DDevice9* dev);
// Fills g_capture's camera rotation from the draws seen so far this frame.
bool rotationSoFar();
void setOpaqueDoneCallback(OpaqueDoneCallback cb);
void setBlobCallback(BlobCallback cb);

using ResetCallback = void (*)(IDirect3DDevice9* dev, bool after, HRESULT result);
void setResetCallback(ResetCallback cb);
// Start of a world frame: make sure the game draws into our readable depth buffer.
void checkDepthBinding(IDirect3DDevice9* dev);

bool isPerspective(const D3DMATRIX& m);

}  // namespace wa
