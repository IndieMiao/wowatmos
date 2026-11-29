#pragma once

#include <d3d9.h>

#include <cstdint>

namespace wa {

// Draws our passes after the game's world, before its UI.
class Renderer {
 public:
  // Called once per frame right after RenderWorld returned.
  void render(IDirect3DDevice9* dev);

  // The sky is complete in the render target: keep a half-size copy of it.
  void captureSky(IDirect3DDevice9* dev);

  // IDirect3DDevice9::Reset: drop D3DPOOL_DEFAULT resources before, recreate lazily after.
  void onReset(IDirect3DDevice9* dev, bool after, HRESULT hr);

  // The game is about to destroy its device: release everything we own.
  void releaseAll();

 private:
  bool initDevice(IDirect3DDevice9* dev);
  bool ensureTargets(IDirect3DDevice9* dev);
  void releaseDefaultPool();
  void resolveDepth(IDirect3DDevice9* dev);
  void drawFog(IDirect3DDevice9* dev);
  bool computeCamera();
  void updateFrameState(float dt);
  void timingBegin(IDirect3DDevice9* dev);
  void timingEnd(IDirect3DDevice9* dev);
  void timingCollect();

  IDirect3DDevice9* m_dev = nullptr;
  bool m_failed = false;  // a resource could not be created: stay off until Reset/device change

  // device lifetime
  IDirect3DVertexShader9* m_vs = nullptr;
  IDirect3DPixelShader9* m_fogPs = nullptr;
  bool m_reszSupported = false;

  // D3DPOOL_DEFAULT: released on Reset
  IDirect3DTexture9* m_depthTex = nullptr;  // INTZ
  IDirect3DSurface9* m_depthSurf = nullptr; // its level 0 (swap mode: bound as the game's depth buffer)
  IDirect3DSurface9* m_gameDepth = nullptr; // the game's own depth surface (swap mode), referenced
  UINT m_depthW = 0, m_depthH = 0;
  int m_mode = 0;  // 1 resolve (RESZ), 2 swap
  IDirect3DStateBlock9* m_stateBlock = nullptr;
  IDirect3DTexture9* m_skyTex = nullptr;    // half-size copy of the sky, taken before terrain is drawn
  IDirect3DSurface9* m_skySurf = nullptr;
  UINT m_skyW = 0, m_skyH = 0;
  bool m_skyValid = false;                  // captured this frame

  // GPU timing (ring of query sets so we never wait on the GPU)
  static constexpr int kTimingSlots = 4;
  struct TimingSlot {
    IDirect3DQuery9* disjoint = nullptr;
    IDirect3DQuery9* freq = nullptr;
    IDirect3DQuery9* begin = nullptr;
    IDirect3DQuery9* end = nullptr;
    bool pending = false;
  } m_timing[kTimingSlots];
  int m_timingSlot = 0;
  int m_activeSlot = -1;
  double m_gpuMsSum = 0.0, m_cpuMsSum = 0.0;
  int m_gpuSamples = 0, m_cpuSamples = 0;
  double m_timingLogAt = 0.0;

  // per-frame derived state
  float m_sunDir[3] = {0.4f, 0.0f, 0.9f};  // toward the sun, world space
  float m_sunColor[3] = {1.0f, 0.9f, 0.75f};
  bool m_sunInit = false;
  D3DMATRIX m_viewRot{};       // camera rotation (VIEW without translation)
  float m_camPos[3] = {0, 0, 0};  // camera position, world yards
  float m_fogBase = 0.0f;
  bool m_fogBaseInit = false;
  double m_lastTime = 0.0;
  double m_time = 0.0;
};

extern Renderer g_renderer;

}  // namespace wa
