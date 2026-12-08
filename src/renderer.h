#pragma once

#include <d3d9.h>

#include <vector>

#include <cstdint>

namespace wa {

// Draws our passes after the game's world, before its UI.
class Renderer {
 public:
  // Called once per frame right after RenderWorld returned.
  void render(IDirect3DDevice9* dev);

  // The first water surface of the frame is about to be drawn: keep the bed depth.
  void captureBed(IDirect3DDevice9* dev);

  // A skinned model was just drawn: if it belongs to a unit, draw it again into
  // the shadow map from the light.
  void drawCaster(IDirect3DDevice9* dev, D3DPRIMITIVETYPE t, INT base, UINT minIdx, UINT nv, UINT start,
                  UINT prims, const float rootBone[3], int rootState, int bones, const D3DMATRIX& cameraView,
                  const float gameProj[4][4]);

  // How much of the game's blob shadow at `center` (camera-relative) to keep:
  // the complement of our unit shadows' fade there.
  float blobKeep(const float center[3]) const;

  // The opaque world is complete (mid-frame): ambient occlusion now, so the
  // transparents drawn after it are not darkened.
  void onOpaqueDone(IDirect3DDevice9* dev);

  // A unit name was just drawn: draw it again into the mask's green channel.
  void drawTextMask(IDirect3DDevice9* dev, D3DPRIMITIVETYPE t, INT base, UINT minIdx, UINT nv, UINT start,
                    UINT prims);

  // The game's water surfaces are all drawn: the water pass, before particles.
  void onWaterDone(IDirect3DDevice9* dev);

  // A water surface was just drawn: draw it again into the water mask.
  void drawWaterMask(IDirect3DDevice9* dev, D3DPRIMITIVETYPE t, INT base, UINT minIdx, UINT nv, UINT start,
                     UINT prims);

  // IDirect3DDevice9::Reset: drop D3DPOOL_DEFAULT resources before, recreate lazily after.
  void onReset(IDirect3DDevice9* dev, bool after, HRESULT hr);

  // The game is about to destroy its device: release everything we own.
  void releaseAll();

 private:
  bool initDevice(IDirect3DDevice9* dev);
  bool prepareShadowFrame(IDirect3DDevice9* dev, const D3DMATRIX& cameraView);
  // Shadow casters are recorded while the game draws them and drawn into the
  // shadow map in one go (one render target switch per frame, not two per
  // caster: ~1000 casters in a village cost half the frame rate).
  // returns the record's index, -1 if not recorded (the casters were already drawn this frame)
  int recordCaster(IDirect3DDevice9* dev, D3DPRIMITIVETYPE t, INT base, UINT minIdx, UINT nv, UINT start,
                   UINT prims, bool unit, int owner, bool nearCast = false);
  void demoteBody(int owner);
  void flushCasters(IDirect3DDevice9* dev);
  void releaseCasterRecords();
  struct CasterRec {
    D3DPRIMITIVETYPE t;
    INT base;
    UINT minIdx, nv, start, prims;
    IDirect3DVertexDeclaration9* decl;
    IDirect3DVertexBuffer9* vb[2];
    UINT off[2], stride[2];
    IDirect3DIndexBuffer9* ib;
    IDirect3DVertexShader9* vs;
    IDirect3DPixelShader9* ps;
    IDirect3DBaseTexture9* tex0;
    DWORD alphaTest, alphaRef, alphaFunc;
    size_t constOff;  // into m_casterConsts
    int constLo;      // first register of the stored range
    int constCount;   // registers stored (only what changed since the previous caster)
    bool unit;        // a unit's model (short reach) or scenery (its own map, long reach)
    int owner;        // record of the unit body it belongs to (the body itself, its parts, attachments), -1 none
    bool nearCast;    // a unit's model on the near map (drawn there too)
  };
  std::vector<CasterRec> m_casterRecs;
  std::vector<float> m_casterConsts;
  unsigned m_casterRecFrame = ~0u;    // frame the records belong to
  unsigned m_casterFlushFrame = ~0u;  // frame they were drawn in
  bool ensureTargets(IDirect3DDevice9* dev);
  void releaseDefaultPool();
  void resolveDepth(IDirect3DDevice9* dev);
  // The fullscreen passes sharing the fog constants; `passes` picks which run.
  enum { kPassShadow = 1, kPassWater = 2, kPassFog = 4 };
  void drawFog(IDirect3DDevice9* dev, int passes);
  void midFramePasses(IDirect3DDevice9* dev, int passes);  // capture state, unbind depth, run, restore
  bool beginMask(IDirect3DDevice9* dev, IDirect3DSurface9* rt);  // mask target exists, cleared once per frame
  void replayIntoMask(IDirect3DDevice9* dev, IDirect3DSurface9* rt, IDirect3DPixelShader9* ps, bool text,
                      D3DPRIMITIVETYPE t, INT base, UINT minIdx, UINT nv, UINT start, UINT prims);
  int surfaceBands(int order[]) const;
  bool sunOnScreen(float uv[2], float& fade) const;
  void drawRays(IDirect3DDevice9* dev);
  void drawAo(IDirect3DDevice9* dev);
  bool glowCapture(IDirect3DDevice9* dev);  // half-size copy of the frame now (targets made on demand)
  bool glowBuild(IDirect3DDevice9* dev);    // bright pass, downsamples, upsamples from that copy
  void glowApply(IDirect3DDevice9* dev);    // add the glow over the frame (when grading is off)
  void drawGrade(IDirect3DDevice9* dev, bool withGlow);
  void onOpaqueDoneAo(IDirect3DDevice9* dev);
  // copies the bound depth (INTZ) into an R32F target of the depth's size
  bool copyDepth(IDirect3DDevice9* dev, IDirect3DTexture9*& tex, IDirect3DSurface9*& surf);
  void restoreDepthAfterWater(IDirect3DDevice9* dev);
  // frame log only: depth values of an R32F copy at a few screen points
  void probeDepth(IDirect3DDevice9* dev, IDirect3DTexture9* r32f, const char* name);
  IDirect3DTexture9* m_probeTex = nullptr;  // R32F copy of the depth at the end of a logged frame
  IDirect3DSurface9* m_probeSurf = nullptr;
  bool computeCamera();
  void updateFrameState(float dt);

  IDirect3DDevice9* m_dev = nullptr;
  bool m_failed = false;  // a resource could not be created: stay off until Reset/device change

  // device lifetime
  IDirect3DVertexShader9* m_vs = nullptr;
  IDirect3DPixelShader9* m_fogPs = nullptr;
  IDirect3DPixelShader9* m_raysPs = nullptr;
  IDirect3DPixelShader9* m_waterPs = nullptr;
  IDirect3DPixelShader9* m_maskPs = nullptr;
  IDirect3DPixelShader9* m_textMaskPs = nullptr;
  IDirect3DPixelShader9* m_copyPs = nullptr;
  IDirect3DPixelShader9* m_restorePs = nullptr;
  IDirect3DPixelShader9* m_shadowPs = nullptr;
  IDirect3DPixelShader9* m_aoPs = nullptr;
  IDirect3DPixelShader9* m_glowPrePs = nullptr;
  IDirect3DPixelShader9* m_glowDownPs = nullptr;
  IDirect3DPixelShader9* m_glowUpPs = nullptr;
  IDirect3DPixelShader9* m_glowApplyPs = nullptr;
  IDirect3DPixelShader9* m_gradePs = nullptr;
  IDirect3DTexture9* m_gradeTex = nullptr;  // full-size copy of the frame for the grading
  IDirect3DSurface9* m_gradeSurf = nullptr;
  unsigned m_glowCaptureFrame = ~0u;
  IDirect3DPixelShader9* m_aoBlurPs = nullptr;
  IDirect3DPixelShader9* m_aoApplyPs = nullptr;
  IDirect3DVolumeTexture9* m_noiseTex = nullptr;  // managed pool: survives Reset
  IDirect3DTexture9* m_waterNormals = nullptr;    // managed, mipmapped
  float m_noiseOffset[3] = {0, 0, 0};             // wind drift, in noise texture units
  bool m_reszSupported = false;

  // D3DPOOL_DEFAULT: released on Reset
  IDirect3DTexture9* m_depthTex = nullptr;  // INTZ
  IDirect3DSurface9* m_depthSurf = nullptr; // its level 0 (swap mode: bound as the game's depth buffer)
  IDirect3DSurface9* m_gameDepth = nullptr; // the game's own depth surface (swap mode), referenced
  UINT m_depthW = 0, m_depthH = 0;
  int m_mode = 0;  // 1 resolve (RESZ), 2 swap
  IDirect3DStateBlock9* m_stateBlock = nullptr;
  IDirect3DTexture9* m_maskTex = nullptr;   // water mask, full size
  IDirect3DSurface9* m_maskSurf = nullptr;
  IDirect3DTexture9* m_sceneTex = nullptr;  // frame copy for the reflections
  IDirect3DSurface9* m_sceneSurf = nullptr;
  UINT m_maskW = 0, m_maskH = 0;
  unsigned m_maskFrame = ~0u;               // frame the mask was cleared / drawn in
  unsigned m_shadowRecvFrame = ~0u;         // frame the shadow receiver pass ran in
  unsigned m_waterPassFrame = ~0u;          // frame the water pass ran in
  // unit shadow map (D3DPOOL_DEFAULT)
  IDirect3DTexture9* m_shadowTex = nullptr;   // INTZ depth, sampled by the receiver pass
  IDirect3DSurface9* m_shadowDS = nullptr;
  IDirect3DSurface9* m_shadowRT = nullptr;    // colour target the API needs alongside (never written)
  // With every model casting, scenery gets its own map: a tree's crown is far
  // above the ground it shadows, beyond the units' short reach (which keeps a
  // unit on a roof from shadowing the ground under it)
  IDirect3DTexture9* m_sceneryTex = nullptr;
  IDirect3DSurface9* m_sceneryDS = nullptr;
  int m_sceneryRecs = 0;                   // scenery casters recorded this frame
  // Near cascade: a second unit map, square around the player, sharper (same
  // light, same depth range along it: bias and reach carry over). The receiver
  // takes it where it covers the pixel, the main map elsewhere.
  IDirect3DTexture9* m_nearTex = nullptr;
  IDirect3DSurface9* m_nearDS = nullptr;
  IDirect3DSurface9* m_nearRT = nullptr;   // colour target of its size (never written)
  UINT m_nearSizeCur = 0;
  bool m_nearOn = false;                   // this frame's unit casters near the player also go to it
  unsigned m_nearFrame = ~0u;              // frame the near map was drawn in
  float m_nearRange = 20.f;                // half its width (yards)
  float m_nearOff[2] = {0.f, 0.f};         // its centre - the main map's centre, along right / up (yards)
  float m_nearProj[4][4] = {};             // c2..c5 for it: camera view space -> near map clip
  bool m_bodyNear = true;                  // the last unit body lies on the near map (its parts follow)
  unsigned m_sceneryFrame = ~0u;           // frame the scenery map was drawn in
  UINT m_shadowSizeCur = 0;
  unsigned m_shadowPrepFrame = ~0u;          // frame the light setup was made for
  unsigned m_shadowFrame = ~0u;              // frame the map holds casters of
  bool m_shadowFrameOk = false;
  int m_casterCount = 0;
  int m_casterTotal = 0;      // caster draws since the last timing line
  double m_casterCpuMs = 0.0; // CPU time spent replaying them
  float m_lRight[3], m_lUp[3], m_lFwd[3], m_lCenter[3], m_lToward[3];
  float m_lightVis = 1.f;  // shadow visibility from the real light height (before the minimum elevation)
  float m_lRange = 40.f, m_lDepth = 100.f;
  float m_mapCenter[2] = {0.f, 0.f};  // world xy of the shadow map centre (blob fade)
  bool m_mapCenterOk = false;
  float m_fogNoise2[4] = {0.5f, 0.f, 400.f, 0.f};  // c24 of the fog pass (re-uploaded: the water pass shares c24..c29)
  float m_fogSwingNorm = 1.f;                        // 1 / mean gain of the rolling fog top
  float m_casterProj[4][4] = {};             // c2..c5 for the casters: camera view space -> light clip
  static constexpr int kMaxUnits = 256;
  float m_unitPos[kMaxUnits][3];  // world feet position
  float m_unitRadius[kMaxUnits];
  float m_shadowCam[3] = {0, 0, 0};  // camera position of this shadow frame
  bool m_lastCasterWasUnit = false;  // decision for the previous model (its next parts inherit it)
  bool m_ownerWasUnit = false;       // the last many-bone body was a unit (rigid pieces after it may be its attachments)
  int m_bodyOwner = -1;              // record of that body (its parts and attachments point at it)
  // The last many-bone model decided (taken or not): its next batches - same
  // vertex buffer, root close by - get the same decision instead of competing
  // for the slot (a character's batches re-upload their bones, each with its
  // own first bone: the legs lost to the torso and had no shadow)
  const void* m_lastBodyVb = nullptr;
  float m_lastBodyRoot[3] = {0.f, 0.f, 0.f};
  bool m_lastBodyUnit = false;
  // Per unit two bodies at most: one on the ground (the unit itself / a mount)
  // and one above it (a rider); the nearest root wins each. A big skinned
  // doodad whose root lies within the loose body tolerance of a pig (the
  // whole Rocktusk Farm fence, 25 bones, 2.9 yd away) took that pig as its unit.
  int m_slotRec[256][2];
  float m_slotH[256][2];
  const void* m_slotVb[256][2];   // vertex buffer of the body holding the slot (its model)
  bool m_slotKnown[256][2];       // that model held this unit's slot last frame
  // Sticky slots: last frame's holders by unit object. Within the tolerance,
  // last frame's model keeps its slot (and its slot kind: a mount whose root a
  // jump lifts over 1 yd stays the ground body) unless a newcomer is more than
  // 1.5 yd nearer - a mount's jump carried its root past a nearby banner's.
  uintptr_t m_unitObj[256];
  uintptr_t m_prevObj[256];
  const void* m_prevVb[256][2];
  int m_prevN = 0;
  const void* m_prevSlotVb[256][2];  // per unit of this frame: its slots' models last frame
  D3DMATRIX m_shadowView{};          // camera rotation of this shadow frame
  int m_unitN = 0;
  IDirect3DTexture9* m_bedTex = nullptr;    // R32F depth before the water (river / lake bed)
  IDirect3DSurface9* m_bedSurf = nullptr;
  unsigned m_bedFrame = ~0u;
  IDirect3DTexture9* m_surfTex = nullptr;   // R32F depth with the water surfaces (for the fog)
  IDirect3DSurface9* m_surfSurf = nullptr;
  unsigned m_surfFrame = ~0u;
  static constexpr int kGlowLevels = 6;    // 1/2 .. 1/64 of the frame
  IDirect3DTexture9* m_glowCopyTex = nullptr;  // half-size copy of the frame
  IDirect3DSurface9* m_glowCopySurf = nullptr;
  IDirect3DTexture9* m_glowDown[kGlowLevels] = {};  // bright pass (0) and its downsamples
  IDirect3DSurface9* m_glowDownSurf[kGlowLevels] = {};
  IDirect3DTexture9* m_glowUp[kGlowLevels] = {};    // upsample chain (0 = result)
  IDirect3DSurface9* m_glowUpSurf[kGlowLevels] = {};
  UINT m_glowW[kGlowLevels] = {}, m_glowH[kGlowLevels] = {};
  IDirect3DTexture9* m_aoTex[2] = {};      // half-size AO (r) + view depth (g), ping-pong
  IDirect3DSurface9* m_aoSurf[2] = {};
  IDirect3DTexture9* m_aoSceneTex = nullptr;  // copy of the scene for the GI apply pass
  IDirect3DSurface9* m_aoSceneSurf = nullptr;
  UINT m_aoSceneW = 0, m_aoSceneH = 0;
  UINT m_aoW = 0, m_aoH = 0;
  unsigned m_aoFrame = ~0u;                // frame the AO was applied in
  IDirect3DTexture9* m_raysTex = nullptr;  // quarter-size god rays
  IDirect3DSurface9* m_raysSurf = nullptr;
  UINT m_raysW = 0, m_raysH = 0;
  bool m_raysValid = false;                // drawn this frame
  float m_sunUv[2] = {0.5f, 0.5f};         // sun position this frame (render target uv)
  float m_raysFade = 0.f;
  float m_sunView[3] = {0, 0, 1};          // sun direction in view space this frame
  float m_mainProj[4] = {1, 1, 0, 0};      // main projection _11 _22 _31 _32

  // GPU timing: rings of timestamp query sets, read a few frames later so we
  // never wait on the GPU. One for the end-of-frame passes, one for the AO pass
  // that runs mid-frame (when AO falls back to the end of the frame it is
  // counted in the first).
  static constexpr int kTimingSlots = 4;
  struct TimingSlot {
    IDirect3DQuery9* disjoint = nullptr;
    IDirect3DQuery9* freq = nullptr;
    IDirect3DQuery9* begin = nullptr;
    IDirect3DQuery9* end = nullptr;
    bool pending = false;
  };
  struct TimerRing {
    TimingSlot slot[kTimingSlots];
    int next = 0;
    int active = -1;
    double gpuMsSum = 0.0, cpuMsSum = 0.0;
    int gpuSamples = 0, cpuSamples = 0;
  };
  TimerRing m_timePasses;
  TimerRing m_timeAo;
  TimerRing m_timeWater;
  TimerRing m_timeCasters;     // shadow casters redrawn into the shadow map (mid-frame, not in "passes")
  TimerRing m_timeShadowRecv;  // the unit-shadow receiver pass (full screen)
  bool createTimer(IDirect3DDevice9* dev, TimerRing& r);
  static void releaseTimer(TimerRing& r);
  static void timerBegin(TimerRing& r);
  static void timerEnd(TimerRing& r);
  static void timerCollect(TimerRing& r);
  double m_timingLogAt = 0.0;

  // per-frame derived state
  float m_sunDir[3] = {0.4f, 0.0f, 0.9f};  // toward the sun, world space
  float m_sunColor[3] = {1.0f, 0.9f, 0.75f};
  float m_lightDir[3] = {0.4f, 0.0f, 0.9f};  // toward the game's directional light (water glints), smoothed
  bool m_lightInit = false;
  bool m_sunInit = false;
  D3DMATRIX m_viewRot{};       // camera rotation (VIEW without translation)
  float m_camPos[3] = {0, 0, 0};  // camera position, world yards
  float m_outdoor = 1.0f;       // 1 outdoors .. 0 indoors, faded
  bool m_wasOutdoor = true;
  float m_fogBase = 0.0f;
  float m_groundZ = 0.0f;       // last ground height found under the player
  bool m_haveGround = false;
  double m_groundAt = 0.0;      // next ground probe time
  float m_groundXY[2] = {0, 0}; // where that ground was found
  float m_lastPlayer[2] = {0, 0};
  bool m_havePlayer = false;
  bool m_fogBaseInit = false;
  double m_lastTime = 0.0;
  double m_time = 0.0;
};

extern Renderer g_renderer;

}  // namespace wa
