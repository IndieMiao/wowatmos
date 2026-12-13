#include "renderer.h"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <utility>
#include <cstring>
#include <vector>

#include "config.h"
#include "device_hooks.h"
#include "fog_ps.h"
#include "fullscreen_vs.h"
#include "rays_ps.h"
#include "water_ps.h"
#include "mask_ps.h"
#include "textmask_ps.h"
#include "depthcopy_ps.h"
#include "depthrestore_ps.h"
#include "shadow_ps.h"
#include "glowpre_ps.h"
#include "glowdown_ps.h"
#include "glowup_ps.h"
#include "glowapply_ps.h"
#include "grade_ps.h"
#include "ao_ps.h"
#include "aoblur_ps.h"
#include "aoapply_ps.h"
#include "game.h"
#include "log.h"
#include "noise.h"

namespace wa {

Renderer g_renderer;

namespace {

constexpr D3DFORMAT kFmtINTZ = static_cast<D3DFORMAT>(MAKEFOURCC('I', 'N', 'T', 'Z'));
constexpr D3DFORMAT kFmtRESZ = static_cast<D3DFORMAT>(MAKEFOURCC('R', 'E', 'S', 'Z'));
// Writing this value to D3DRS_POINTSIZE resolves the bound depth-stencil into
// the texture at stage 0 (the AMD/NVIDIA "RESZ" convention, also implemented by DXVK).
constexpr DWORD kReszCode = 0x7fa05000;
// Some implementations compare against the FOURCC instead; we send both.
constexpr DWORD kReszFourcc = MAKEFOURCC('R', 'E', 'S', 'Z');

template <typename T>
void safeRelease(T*& p) {
  if (p) {
    p->Release();
    p = nullptr;
  }
}

double nowSeconds() {
  static LARGE_INTEGER freq = [] {
    LARGE_INTEGER f;
    QueryPerformanceFrequency(&f);
    return f;
  }();
  LARGE_INTEGER t;
  QueryPerformanceCounter(&t);
  return double(t.QuadPart) / double(freq.QuadPart);
}

// ---- small matrix helpers (D3D row-vector convention)
D3DMATRIX mul(const D3DMATRIX& a, const D3DMATRIX& b) {
  D3DMATRIX r;
  for (int i = 0; i < 4; ++i)
    for (int j = 0; j < 4; ++j) {
      float s = 0.f;
      for (int k = 0; k < 4; ++k) s += a.m[i][k] * b.m[k][j];
      r.m[i][j] = s;
    }
  return r;
}

bool invert(const D3DMATRIX& in, D3DMATRIX& out) {
  // Gauss-Jordan on a 4x8 matrix, partial pivoting, done in double
  double a[4][8];
  for (int i = 0; i < 4; ++i) {
    for (int j = 0; j < 4; ++j) a[i][j] = in.m[i][j];
    for (int j = 0; j < 4; ++j) a[i][4 + j] = (i == j) ? 1.0 : 0.0;
  }
  for (int c = 0; c < 4; ++c) {
    int piv = c;
    for (int r = c + 1; r < 4; ++r)
      if (std::fabs(a[r][c]) > std::fabs(a[piv][c])) piv = r;
    if (std::fabs(a[piv][c]) < 1e-12) return false;
    if (piv != c)
      for (int j = 0; j < 8; ++j) std::swap(a[c][j], a[piv][j]);
    double inv = 1.0 / a[c][c];
    for (int j = 0; j < 8; ++j) a[c][j] *= inv;
    for (int r = 0; r < 4; ++r) {
      if (r == c) continue;
      double f = a[r][c];
      if (f == 0.0) continue;
      for (int j = 0; j < 8; ++j) a[r][j] -= f * a[c][j];
    }
  }
  for (int i = 0; i < 4; ++i)
    for (int j = 0; j < 4; ++j) out.m[i][j] = float(a[i][4 + j]);
  return true;
}

void normalize3(float v[3]) {
  float l = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
  if (l > 1e-6f) {
    v[0] /= l;
    v[1] /= l;
    v[2] /= l;
  }
}

float clampf(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }

float smoothstepf(float a, float b, float x) {
  float t = clampf((x - a) / (b - a), 0.f, 1.f);
  return t * t * (3.f - 2.f * t);
}

}  // namespace

// ---------------------------------------------------------------- resources
bool Renderer::initDevice(IDirect3DDevice9* dev) {
  if (dev == m_dev) return !m_failed;

  if (m_dev) {
    // The device changed without a destroy notification. The old objects
    // belong to a device that may already be gone: forget them (leak) rather
    // than call into freed memory.
    WA_LOG("renderer: device changed %p -> %p", m_dev, dev);
    m_vs = nullptr;
    m_fogPs = nullptr;
    m_raysPs = nullptr;
    m_waterPs = nullptr;
    m_maskPs = nullptr;
    m_textMaskPs = nullptr;
    m_copyPs = nullptr;
    m_restorePs = nullptr;
    m_surfTex = nullptr;
    m_surfSurf = nullptr;
    m_shadowPs = nullptr;
    m_aoPs = m_aoBlurPs = m_aoApplyPs = nullptr;
    m_glowPrePs = m_glowDownPs = m_glowUpPs = m_glowApplyPs = nullptr;
    m_gradePs = nullptr;
    m_gradeTex = nullptr;
    m_gradeSurf = nullptr;
    m_glowCopyTex = nullptr;
    m_glowCopySurf = nullptr;
    for (int i = 0; i < kGlowLevels; ++i) {
      m_glowDown[i] = m_glowUp[i] = nullptr;
      m_glowDownSurf[i] = m_glowUpSurf[i] = nullptr;
    }
    m_aoTex[0] = m_aoTex[1] = nullptr;
    m_aoSurf[0] = m_aoSurf[1] = nullptr;
    m_aoSceneTex = nullptr;
    m_aoSceneSurf = nullptr;
    m_shadowTex = nullptr;
    m_shadowDS = nullptr;
    m_shadowRT = nullptr;
    m_sceneryTex = nullptr;
    m_sceneryDS = nullptr;
    m_nearTex = nullptr;
    m_nearDS = nullptr;
    m_nearRT = nullptr;
    m_bedTex = nullptr;
    m_bedSurf = nullptr;
    m_maskTex = nullptr;
    m_maskSurf = nullptr;
    m_sceneTex = nullptr;
    m_sceneSurf = nullptr;
    m_noiseTex = nullptr;
    m_waterNormals = nullptr;
    m_raysTex = nullptr;
    m_raysSurf = nullptr;
    m_depthTex = nullptr;
    m_stateBlock = nullptr;
    m_timePasses = TimerRing{};
    m_timeAo = TimerRing{};
    m_timeWater = TimerRing{};
    m_timeCasters = TimerRing{};
    m_timeShadowRecv = TimerRing{};
  }
  m_dev = dev;
  m_failed = false;
  m_depthW = m_depthH = 0;

  HRESULT hr = dev->CreateVertexShader(reinterpret_cast<const DWORD*>(g_fullscreen_vs), &m_vs);
  if (FAILED(hr)) {
    WA_LOG("renderer: CreateVertexShader failed %08lX", hr);
    m_failed = true;
    return false;
  }
  hr = dev->CreatePixelShader(reinterpret_cast<const DWORD*>(g_fog_ps), &m_fogPs);
  if (FAILED(hr)) {
    WA_LOG("renderer: CreatePixelShader(fog) failed %08lX", hr);
    m_failed = true;
    return false;
  }

  if (FAILED(dev->CreatePixelShader(reinterpret_cast<const DWORD*>(g_shadow_ps), &m_shadowPs)))
    WA_LOG("renderer: CreatePixelShader(shadow) failed, unit shadows off");
  if (FAILED(dev->CreatePixelShader(reinterpret_cast<const DWORD*>(g_ao_ps), &m_aoPs)) ||
      FAILED(dev->CreatePixelShader(reinterpret_cast<const DWORD*>(g_aoblur_ps), &m_aoBlurPs)) ||
      FAILED(dev->CreatePixelShader(reinterpret_cast<const DWORD*>(g_aoapply_ps), &m_aoApplyPs))) {
    WA_LOG("renderer: AO shaders failed, ambient occlusion off");
    safeRelease(m_aoPs);
    safeRelease(m_aoBlurPs);
    safeRelease(m_aoApplyPs);
  }
  hr = dev->CreatePixelShader(reinterpret_cast<const DWORD*>(g_rays_ps), &m_raysPs);
  if (FAILED(hr)) WA_LOG("renderer: CreatePixelShader(rays) failed %08lX, god rays off", hr);
  if (FAILED(dev->CreatePixelShader(reinterpret_cast<const DWORD*>(g_water_ps), &m_waterPs)) ||
      FAILED(dev->CreatePixelShader(reinterpret_cast<const DWORD*>(g_mask_ps), &m_maskPs)) ||
      FAILED(dev->CreatePixelShader(reinterpret_cast<const DWORD*>(g_depthcopy_ps), &m_copyPs))) {
    WA_LOG("renderer: water shaders failed, water effects off");
    safeRelease(m_waterPs);
    safeRelease(m_maskPs);
    safeRelease(m_copyPs);
  }

  if (FAILED(dev->CreatePixelShader(reinterpret_cast<const DWORD*>(g_textmask_ps), &m_textMaskPs)))
    WA_LOG("renderer: text mask shader failed, names may get fogged");

  if (FAILED(dev->CreatePixelShader(reinterpret_cast<const DWORD*>(g_depthrestore_ps), &m_restorePs)))
    WA_LOG("renderer: depth restore shader failed, names over water may hide");

  if (FAILED(dev->CreatePixelShader(reinterpret_cast<const DWORD*>(g_glowpre_ps), &m_glowPrePs)) ||
      FAILED(dev->CreatePixelShader(reinterpret_cast<const DWORD*>(g_glowdown_ps), &m_glowDownPs)) ||
      FAILED(dev->CreatePixelShader(reinterpret_cast<const DWORD*>(g_glowup_ps), &m_glowUpPs)) ||
      FAILED(dev->CreatePixelShader(reinterpret_cast<const DWORD*>(g_glowapply_ps), &m_glowApplyPs))) {
    WA_LOG("renderer: glow shaders failed, glow off");
    safeRelease(m_glowPrePs);
    safeRelease(m_glowDownPs);
    safeRelease(m_glowUpPs);
    safeRelease(m_glowApplyPs);
  }

  if (FAILED(dev->CreatePixelShader(reinterpret_cast<const DWORD*>(g_grade_ps), &m_gradePs)))
    WA_LOG("renderer: grading shader failed, grading off");

  // 64^3 tileable noise for the fog (A8R8G8B8, managed: survives Reset):
  // r patches, g detail, b large banks (the rolling fog top), a domain warp
  {
    const int n = 64;
    std::vector<uint8_t> data = makeFogNoise3D(n, 0x5eed1234u);
    if (SUCCEEDED(dev->CreateVolumeTexture(n, n, n, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &m_noiseTex, nullptr))) {
      D3DLOCKED_BOX box;
      if (SUCCEEDED(m_noiseTex->LockBox(0, &box, nullptr, 0))) {
        for (int z = 0; z < n; ++z)
          for (int y = 0; y < n; ++y)
            std::memcpy(static_cast<uint8_t*>(box.pBits) + z * box.SlicePitch + y * box.RowPitch,
                        &data[((size_t(z) * n + y) * n) * 4], size_t(n) * 4);
        m_noiseTex->UnlockBox(0);
      }
    } else {
      WA_LOG("renderer: noise volume texture failed, fog noise off");
    }
  }

  // 256^2 tileable water normal map with a full mip chain
  {
    const int n = 256;
    std::vector<uint8_t> data = makeWaterNormals(n, 0x0a7e12u);
    if (SUCCEEDED(dev->CreateTexture(n, n, 0, D3DUSAGE_AUTOGENMIPMAP, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED,
                                     &m_waterNormals, nullptr))) {
      D3DLOCKED_RECT r;
      if (SUCCEEDED(m_waterNormals->LockRect(0, &r, nullptr, 0))) {
        for (int y = 0; y < n; ++y)
          std::memcpy(static_cast<uint8_t*>(r.pBits) + y * r.Pitch, &data[size_t(y) * n * 4], size_t(n) * 4);
        m_waterNormals->UnlockRect(0);
        m_waterNormals->GenerateMipSubLevels();
      }
    } else {
      WA_LOG("renderer: water normal map failed");
    }
  }

  // Format support, for the log: the resolve is attempted either way.
  IDirect3D9* d3d = nullptr;
  D3DDEVICE_CREATION_PARAMETERS cp{};
  D3DDISPLAYMODE mode{};
  if (SUCCEEDED(dev->GetDirect3D(&d3d)) && SUCCEEDED(dev->GetCreationParameters(&cp)) &&
      SUCCEEDED(d3d->GetAdapterDisplayMode(cp.AdapterOrdinal, &mode))) {
    HRESULT intz = d3d->CheckDeviceFormat(cp.AdapterOrdinal, cp.DeviceType, mode.Format, D3DUSAGE_DEPTHSTENCIL,
                                          D3DRTYPE_TEXTURE, kFmtINTZ);
    HRESULT resz = d3d->CheckDeviceFormat(cp.AdapterOrdinal, cp.DeviceType, mode.Format, D3DUSAGE_RENDERTARGET,
                                          D3DRTYPE_SURFACE, kFmtRESZ);
    m_reszSupported = SUCCEEDED(resz);
    WA_LOG("renderer: device %p, INTZ %s, RESZ %s, behaviour flags %08lX", dev, SUCCEEDED(intz) ? "yes" : "NO",
           m_reszSupported ? "yes" : "not advertised (trying anyway)", cp.BehaviorFlags);
  }
  safeRelease(d3d);
  return true;
}

bool Renderer::ensureTargets(IDirect3DDevice9* dev) {
  IDirect3DSurface9* ds = nullptr;
  if (FAILED(dev->GetDepthStencilSurface(&ds)) || !ds) return false;
  if (ds == m_depthSurf) {
    // swap mode is running: our INTZ surface is the depth buffer
    ds->Release();
    return m_stateBlock != nullptr;
  }
  D3DSURFACE_DESC desc{};
  ds->GetDesc(&desc);

  if (m_depthTex && m_mode == 1 && desc.Width == m_depthW && desc.Height == m_depthH) {
    ds->Release();
    return m_stateBlock != nullptr;
  }

  // (re)create: drop an old swap first so the game gets its own surface back
  releaseDefaultPool();

  int mode = g_cfg.depthMode;
  if (mode != 1 && mode != 2) mode = desc.MultiSampleType != D3DMULTISAMPLE_NONE ? 1 : 2;
  if (mode == 2 && desc.MultiSampleType != D3DMULTISAMPLE_NONE) {
    WA_LOG("renderer: depth swap needs MSAA off (set gxMultisample \"1\" in Config.wtf); using resolve");
    mode = 1;
  }

  HRESULT hr = dev->CreateTexture(desc.Width, desc.Height, 1, D3DUSAGE_DEPTHSTENCIL, kFmtINTZ, D3DPOOL_DEFAULT,
                                  &m_depthTex, nullptr);
  if (FAILED(hr) || FAILED(m_depthTex->GetSurfaceLevel(0, &m_depthSurf))) {
    WA_LOG("renderer: CreateTexture INTZ %ux%u failed %08lX", desc.Width, desc.Height, hr);
    ds->Release();
    m_failed = true;
    return false;
  }
  m_depthW = desc.Width;
  m_depthH = desc.Height;
  m_mode = mode;
  if (mode == 2) {
    m_gameDepth = ds;  // keep the reference: we give it back on Reset/unload
    setDepthSubstitute(m_gameDepth, m_depthSurf, m_depthTex);
    setDepthStencilRaw(dev, m_depthSurf);
  } else {
    ds->Release();
  }
  WA_LOG("renderer: depth %s %ux%u (game depth format %d, MSAA %d)", mode == 2 ? "swap" : "resolve", desc.Width,
         desc.Height, (int)desc.Format, (int)desc.MultiSampleType);

  if (!m_stateBlock) {
    hr = dev->CreateStateBlock(D3DSBT_ALL, &m_stateBlock);
    if (FAILED(hr)) {
      WA_LOG("renderer: CreateStateBlock failed %08lX", hr);
      m_failed = true;
      return false;
    }
  }

  if (!createTimer(dev, m_timePasses) || !createTimer(dev, m_timeAo) || !createTimer(dev, m_timeWater) ||
      !createTimer(dev, m_timeCasters) || !createTimer(dev, m_timeShadowRecv)) {
    WA_LOG("renderer: timestamp queries unavailable, GPU timing off");
    releaseTimer(m_timePasses);
    releaseTimer(m_timeAo);
    releaseTimer(m_timeWater);
    releaseTimer(m_timeCasters);
    releaseTimer(m_timeShadowRecv);
  }
  return true;
}

void Renderer::releaseDefaultPool() {
  releaseCasterRecords();
  m_casterRecFrame = m_casterFlushFrame = ~0u;
  safeRelease(m_gradeSurf);
  safeRelease(m_gradeTex);
  m_glowCaptureFrame = ~0u;
  safeRelease(m_glowCopySurf);
  safeRelease(m_glowCopyTex);
  for (int i = 0; i < kGlowLevels; ++i) {
    safeRelease(m_glowDownSurf[i]);
    safeRelease(m_glowDown[i]);
    safeRelease(m_glowUpSurf[i]);
    safeRelease(m_glowUp[i]);
    m_glowW[i] = m_glowH[i] = 0;
  }
  for (int i = 0; i < 2; ++i) {
    safeRelease(m_aoSurf[i]);
    safeRelease(m_aoTex[i]);
  }
  m_aoW = m_aoH = 0;
  m_aoFrame = ~0u;
  safeRelease(m_aoSceneSurf);
  safeRelease(m_aoSceneTex);
  m_aoSceneW = m_aoSceneH = 0;
  safeRelease(m_shadowRT);
  safeRelease(m_shadowDS);
  safeRelease(m_shadowTex);
  safeRelease(m_sceneryDS);
  safeRelease(m_sceneryTex);
  safeRelease(m_nearRT);
  safeRelease(m_nearDS);
  safeRelease(m_nearTex);
  m_nearSizeCur = 0;
  m_nearFrame = ~0u;
  m_shadowSizeCur = 0;
  m_shadowFrame = m_shadowPrepFrame = ~0u;
  safeRelease(m_bedSurf);
  safeRelease(m_bedTex);
  m_bedFrame = ~0u;
  safeRelease(m_surfSurf);
  safeRelease(m_surfTex);
  safeRelease(m_probeSurf);
  safeRelease(m_probeTex);
  m_surfFrame = ~0u;
  safeRelease(m_maskSurf);
  safeRelease(m_maskTex);
  safeRelease(m_sceneSurf);
  safeRelease(m_sceneTex);
  m_maskW = m_maskH = 0;
  m_maskFrame = ~0u;
  safeRelease(m_raysSurf);
  safeRelease(m_raysTex);
  m_raysW = m_raysH = 0;
  m_raysValid = false;
  setDepthSubstitute(nullptr, nullptr);
  if (m_gameDepth) {
    // swap mode: put the game's own depth buffer back before ours goes away
    if (m_dev) {
      IDirect3DSurface9* cur = nullptr;
      if (SUCCEEDED(m_dev->GetDepthStencilSurface(&cur)) && cur) {
        if (cur == m_depthSurf) setDepthStencilRaw(m_dev, m_gameDepth);
        cur->Release();
      }
    }
    safeRelease(m_gameDepth);
  }
  safeRelease(m_depthSurf);
  safeRelease(m_depthTex);
  m_mode = 0;
  safeRelease(m_stateBlock);
  releaseTimer(m_timePasses);
  releaseTimer(m_timeAo);
  releaseTimer(m_timeWater);
  releaseTimer(m_timeCasters);
  releaseTimer(m_timeShadowRecv);
  m_depthW = m_depthH = 0;
}

void Renderer::releaseAll() {
  releaseDefaultPool();
  safeRelease(m_vs);
  safeRelease(m_fogPs);
  safeRelease(m_raysPs);
  safeRelease(m_waterPs);
  safeRelease(m_maskPs);
  safeRelease(m_textMaskPs);
  safeRelease(m_copyPs);
  safeRelease(m_restorePs);
  safeRelease(m_shadowPs);
  safeRelease(m_aoPs);
  safeRelease(m_aoBlurPs);
  safeRelease(m_aoApplyPs);
  safeRelease(m_glowPrePs);
  safeRelease(m_glowDownPs);
  safeRelease(m_glowUpPs);
  safeRelease(m_glowApplyPs);
  safeRelease(m_gradePs);
  safeRelease(m_noiseTex);
  safeRelease(m_waterNormals);
  m_dev = nullptr;
  m_failed = false;
  WA_LOG("renderer: released everything (device destroy)");
}

void Renderer::onReset(IDirect3DDevice9* dev, bool after, HRESULT hr) {
  if (!after) {
    releaseDefaultPool();
  } else {
    m_failed = false;  // retry creating targets on the next frame
    WA_LOG("renderer: Reset -> %08lX", hr);
  }
}

// ---------------------------------------------------------------- timing
bool Renderer::createTimer(IDirect3DDevice9* dev, TimerRing& r) {
  for (auto& t : r.slot) {
    if (t.disjoint) continue;
    if (FAILED(dev->CreateQuery(D3DQUERYTYPE_TIMESTAMPDISJOINT, &t.disjoint)) ||
        FAILED(dev->CreateQuery(D3DQUERYTYPE_TIMESTAMPFREQ, &t.freq)) ||
        FAILED(dev->CreateQuery(D3DQUERYTYPE_TIMESTAMP, &t.begin)) ||
        FAILED(dev->CreateQuery(D3DQUERYTYPE_TIMESTAMP, &t.end))) {
      safeRelease(t.disjoint);
      safeRelease(t.freq);
      safeRelease(t.begin);
      safeRelease(t.end);
      return false;
    }
  }
  return true;
}

void Renderer::releaseTimer(TimerRing& r) {
  for (auto& t : r.slot) {
    safeRelease(t.disjoint);
    safeRelease(t.freq);
    safeRelease(t.begin);
    safeRelease(t.end);
    t.pending = false;
  }
  r.active = -1;
}

void Renderer::timerBegin(TimerRing& r) {
  r.active = -1;
  if (!g_cfg.timing) return;
  TimingSlot& t = r.slot[r.next];
  if (!t.disjoint || t.pending) return;  // still waiting on that slot: skip this frame
  t.disjoint->Issue(D3DISSUE_BEGIN);
  t.begin->Issue(D3DISSUE_END);
  r.active = r.next;
}

void Renderer::timerEnd(TimerRing& r) {
  if (r.active < 0) return;
  TimingSlot& t = r.slot[r.active];
  t.end->Issue(D3DISSUE_END);
  t.freq->Issue(D3DISSUE_END);
  t.disjoint->Issue(D3DISSUE_END);
  t.pending = true;
  r.active = -1;
  r.next = (r.next + 1) % kTimingSlots;
}

void Renderer::timerCollect(TimerRing& r) {
  for (auto& t : r.slot) {
    if (!t.pending) continue;
    BOOL disjoint = TRUE;
    UINT64 freq = 0, b = 0, e = 0;
    if (t.disjoint->GetData(&disjoint, sizeof disjoint, 0) != S_OK) continue;
    if (t.freq->GetData(&freq, sizeof freq, 0) != S_OK) continue;
    if (t.begin->GetData(&b, sizeof b, 0) != S_OK) continue;
    if (t.end->GetData(&e, sizeof e, 0) != S_OK) continue;
    t.pending = false;
    if (!disjoint && freq && e >= b) {
      r.gpuMsSum += double(e - b) * 1000.0 / double(freq);
      ++r.gpuSamples;
    }
  }
}

// ---------------------------------------------------------------- camera
// The client renders camera-relative: most VIEW matrices carry only the camera
// rotation. The rotation comes from those; the position from a full VIEW
// matrix when one was used this frame, else from the game's camera object.
bool Renderer::computeCamera() {
  const WorldCapture& c = g_capture;
  if (!c.haveRotation) return false;
  m_viewRot = c.viewRotation;
  m_viewRot._41 = m_viewRot._42 = m_viewRot._43 = 0.f;

  // Position: the game's own camera object first (what the client builds its
  // view from); a full VIEW matrix seen this frame only as a fallback. Both are
  // compared so a mismatch shows up in the log.
  game::Vec3 p;
  bool haveGame = game::cameraPosition(p);
  float fv[3] = {0, 0, 0};
  bool haveFv = false;
  if (c.haveFullView) {
    D3DMATRIX inv;
    if (invert(c.fullView, inv)) {
      fv[0] = inv._41;
      fv[1] = inv._42;
      fv[2] = inv._43;
      haveFv = true;
    }
  }
  if (haveGame && haveFv) {
    float dx = p.x - fv[0], dy = p.y - fv[1], dz = p.z - fv[2];
    float d = std::sqrt(dx * dx + dy * dy + dz * dz);
    static int s_warned = 0;
    if (d > 1.f && s_warned < 5) {
      ++s_warned;
      WA_LOG("camera: game camera (%.2f %.2f %.2f) vs full VIEW (%.2f %.2f %.2f): %.2f yards apart", p.x, p.y, p.z,
             fv[0], fv[1], fv[2], d);
    }
  }
  if (haveGame) {
    m_camPos[0] = p.x;
    m_camPos[1] = p.y;
    m_camPos[2] = p.z;
    return true;
  }
  if (haveFv) {
    m_camPos[0] = fv[0];
    m_camPos[1] = fv[1];
    m_camPos[2] = fv[2];
    return true;
  }
  return false;
}

// ---------------------------------------------------------------- frame state
void Renderer::updateFrameState(float dt) {
  const WorldCapture& c = g_capture;

  // --- sun direction (toward the sun) and colour
  float target[3];
  bool fromSky = false;
  if (g_cfg.sunSource == 0 && c.bodyCount > 0) {
    // The sky's sun/moon. Several bodies (sun, moons): take the one closest to
    // where the game's light comes from, else the highest.
    float bestScore = -10.f;
    for (int i = 0; i < c.bodyCount; ++i) {
      float v[3] = {c.bodies[i].x, c.bodies[i].y, c.bodies[i].z};
      normalize3(v);
      float w[3];
      for (int k = 0; k < 3; ++k)
        w[k] = v[0] * m_viewRot.m[k][0] + v[1] * m_viewRot.m[k][1] + v[2] * m_viewRot.m[k][2];
      float score = c.haveSun ? -(w[0] * c.sunDirection.x + w[1] * c.sunDirection.y + w[2] * c.sunDirection.z)
                              : w[2];
      if (score > bestScore) {
        bestScore = score;
        target[0] = w[0];
        target[1] = w[1];
        target[2] = w[2];
        fromSky = true;
      }
    }
  }
  if (fromSky) {
    // taken from the sky above
  } else if (g_cfg.sunSource == 1 || !c.haveSun) {
    // WoW world axes: +x north, +y west, +z up. Azimuth 0 = north, 90 = east.
    float az = g_cfg.sunAzimuth * 3.14159265f / 180.f;
    float el = g_cfg.sunElevation * 3.14159265f / 180.f;
    target[0] = std::cos(el) * std::cos(az);
    target[1] = -std::cos(el) * std::sin(az);
    target[2] = std::sin(el);
  } else {
    // D3DLIGHT9::Direction is the way the light travels
    target[0] = -c.sunDirection.x;
    target[1] = -c.sunDirection.y;
    target[2] = -c.sunDirection.z;
  }
  normalize3(target);
  if (frameLoggedThisFrame()) {
    // where every sky body lands on screen, to compare with a screenshot
    int order[WorldCapture::kMaxBands];
    if (surfaceBands(order) > 0) {
      const D3DMATRIX& p = c.bands[order[0]].proj;
      const D3DVIEWPORT9& vp = c.viewport;
      for (int i = 0; i < c.bodyCount; ++i) {
        const D3DVECTOR& b = c.bodies[i];
        if (b.z <= 0.f) {
          WA_LOG("sun: body %d behind the camera", i);
          continue;
        }
        float nx = p._11 * b.x / b.z + p._31, ny = p._22 * b.y / b.z + p._32;
        WA_LOG("sun: body %d on screen at pixel (%.0f, %.0f) of %lux%lu", i,
               vp.X + (nx * 0.5f + 0.5f) * vp.Width, vp.Y + (0.5f - ny * 0.5f) * vp.Height, vp.Width, vp.Height);
      }
    }
    WA_LOG("sun: light direction (%.3f %.3f %.3f), sun used for rays (%.3f %.3f %.3f) from %s",
           c.sunDirection.x, c.sunDirection.y, c.sunDirection.z, target[0], target[1], target[2],
           fromSky ? "a sky body" : "the light / fixed");
  }

  // the game's light direction, for the water glints (it sits lower than the sun sprite)
  if (c.haveSun) {
    float l[3] = {-c.sunDirection.x, -c.sunDirection.y, -c.sunDirection.z};
    normalize3(l);
    if (!m_lightInit) {
      for (int i = 0; i < 3; ++i) m_lightDir[i] = l[i];
      m_lightInit = true;
    } else {
      float k = g_cfg.sunSmooth > 0.f ? 1.f - std::exp(-dt / g_cfg.sunSmooth) : 1.f;
      for (int i = 0; i < 3; ++i) m_lightDir[i] += (l[i] - m_lightDir[i]) * k;
      normalize3(m_lightDir);
    }
  }
  if (c.haveSun && g_cfg.sunSource != 1) {
    m_sunColor[0] = clampf(c.sunDiffuse.r, 0.f, 2.f);
    m_sunColor[1] = clampf(c.sunDiffuse.g, 0.f, 2.f);
    m_sunColor[2] = clampf(c.sunDiffuse.b, 0.f, 2.f);
  }
  if (!m_sunInit) {
    for (int i = 0; i < 3; ++i) m_sunDir[i] = target[i];
    m_sunInit = true;
  } else {
    float k = g_cfg.sunSmooth > 0.f ? 1.f - std::exp(-dt / g_cfg.sunSmooth) : 1.f;
    for (int i = 0; i < 3; ++i) m_sunDir[i] += (target[i] - m_sunDir[i]) * k;
    normalize3(m_sunDir);
  }

  // --- fog noise drifts with the wind (texture units; the texture repeats every 1.0)
  {
    float scale = g_cfg.fogNoiseScale > 1.f ? g_cfg.fogNoiseScale : 1.f;
    float a = g_cfg.fogNoiseWindDir * 3.14159265f / 180.f;
    // WoW axes: +x north, +y west
    float wx = std::cos(a), wy = -std::sin(a);
    m_noiseOffset[0] -= wx * g_cfg.fogNoiseWindSpeed * dt / scale / 8.f;
    m_noiseOffset[1] -= wy * g_cfg.fogNoiseWindSpeed * dt / scale / 8.f;
    // wrap at 3, not 1: the slow layer (banks, warp) reads the drift at exactly
    // 1/3, so it repeats every 3 - a wrap at 1 made it jump across the screen
    for (int i = 0; i < 2; ++i) m_noiseOffset[i] -= 3.f * std::floor(m_noiseOffset[i] / 3.f);
  }

  // --- indoors: the client draws no sky at all there
  {
    bool outdoor = c.skyDraws > 0;
    float target = outdoor ? 1.f : 0.f;
    float k = g_cfg.indoorFade > 0.f ? clampf(dt / g_cfg.indoorFade, 0.f, 1.f) : 1.f;
    if (m_outdoor < target) m_outdoor = clampf(m_outdoor + k, 0.f, target);
    else if (m_outdoor > target) m_outdoor = clampf(m_outdoor - k, target, 1.f);
    if (outdoor != m_wasOutdoor) {
      m_wasOutdoor = outdoor;
      WA_LOG("renderer: %s", outdoor ? "outdoors (sky drawn)" : "indoors (no sky drawn)");
    }
  }

  // --- fog base height follows the ground under the player (not the player:
  // flying high would lift the fog base into the air and drown the land below)
  game::Vec3 pos;
  float targetBase;
  bool snap = !m_fogBaseInit;
  if (game::playerPosition(pos)) {
    // teleport / loading screen / zone change: the player moved far in one
    // frame. Forget the old ground and jump to the new height at once.
    float jx = pos.x - m_lastPlayer[0], jy = pos.y - m_lastPlayer[1];
    if (!m_havePlayer || jx * jx + jy * jy > 50.f * 50.f) {
      m_haveGround = false;
      m_groundAt = 0.0;
      snap = true;
    }
    m_lastPlayer[0] = pos.x;
    m_lastPlayer[1] = pos.y;
    m_havePlayer = true;

    if (m_time >= m_groundAt) {
      m_groundAt = m_time + 0.1;
      float gz;
      if (game::groundBelow(pos, gz)) {
        bool first = !m_haveGround;
        m_groundZ = gz;
        m_groundXY[0] = pos.x;
        m_groundXY[1] = pos.y;
        m_haveGround = true;
        if (first) snap = true;  // first real ground after a teleport: no slow glide from a guess
      }
    }
    // The last ground found counts only near where it was found (flying higher
    // than the probe reaches); elsewhere, or before the terrain has loaded, the
    // player's own height stands in.
    float gx = pos.x - m_groundXY[0], gy = pos.y - m_groundXY[1];
    bool groundValid = m_haveGround && gx * gx + gy * gy < 100.f * 100.f;
    targetBase = groundValid ? (m_groundZ < pos.z ? m_groundZ : pos.z) : pos.z;
  } else {
    m_havePlayer = false;
    targetBase = m_camPos[2] - 5.f;  // no player: 5 yards under the camera
  }

  float diff = targetBase - m_fogBase;
  if (snap || std::fabs(diff) > 200.f) {
    m_fogBase = targetBase;
    m_fogBaseInit = true;
  } else {
    // small steps (stairs, jumps) glide slowly; big ones (a cliff edge) quickly
    float t = std::fabs(diff) > 30.f ? 0.3f : g_cfg.fogHeightSmooth;
    float k = t > 0.f ? 1.f - std::exp(-dt / t) : 1.f;
    m_fogBase += diff * k;
  }
}

// ---------------------------------------------------------------- passes
void Renderer::resolveDepth(IDirect3DDevice9* dev) {
  // First try: StretchRect from the MSAA depth buffer into the INTZ surface.
  // The D3D9 spec forbids it, but DXVK may resolve depth this way.
  IDirect3DSurface9* ds = nullptr;
  if (SUCCEEDED(dev->GetDepthStencilSurface(&ds)) && ds) {
    HRESULT hr = dev->StretchRect(ds, nullptr, m_depthSurf, nullptr, D3DTEXF_NONE);
    ds->Release();
    static HRESULT s_lastHr = 1;
    if (hr != s_lastHr) {
      s_lastHr = hr;
      WA_LOG("renderer: StretchRect depth resolve -> %08lX", hr);
    }
    if (SUCCEEDED(hr)) return;
  }

  // Copies (and for MSAA resolves) the game's current depth-stencil into the
  // INTZ texture bound at stage 0. The dummy point draw is what drivers expect
  // before the RESZ trigger; it writes nothing (no colour, no depth).
  dev->SetVertexShader(nullptr);
  dev->SetPixelShader(nullptr);
  dev->SetFVF(D3DFVF_XYZ);
  dev->SetRenderState(D3DRS_ZENABLE, FALSE);
  dev->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
  dev->SetRenderState(D3DRS_COLORWRITEENABLE, 0);
  dev->SetRenderState(D3DRS_STENCILENABLE, FALSE);
  dev->SetTexture(0, m_depthTex);
  const float point[3] = {0.f, 0.f, 0.f};
  dev->DrawPrimitiveUP(D3DPT_POINTLIST, 1, point, sizeof point);
  dev->SetRenderState(D3DRS_POINTSIZE, kReszCode);
  dev->SetRenderState(D3DRS_POINTSIZE, kReszFourcc);
  dev->SetRenderState(D3DRS_POINTSIZE, 0x3f800000);  // 1.0f
}

// Depth bands that hold surfaces, the widest (the main world band) first.
// Flat ranges and the sky dome's band (z 0.975-0.98, drawn with the main
// projection) are left out: bands other than the main one count only when they
// have a projection of their own (the far terrain band does).
int Renderer::surfaceBands(int order[]) const {
  const WorldCapture& c = g_capture;
  int n = 0;
  for (int i = 0; i < c.bandCount; ++i)
    if (c.bands[i].maxZ - c.bands[i].minZ > 1e-4f) order[n++] = i;
  for (int i = 0; i < n; ++i)
    for (int j = i + 1; j < n; ++j) {
      const DepthBand& bi = c.bands[order[i]];
      const DepthBand& bj = c.bands[order[j]];
      if (bj.maxZ - bj.minZ > bi.maxZ - bi.minZ) std::swap(order[i], order[j]);
    }
  if (n == 0) return 0;
  const D3DMATRIX& mainProj = c.bands[order[0]].proj;
  int kept = 1;
  for (int i = 1; i < n; ++i) {
    const D3DMATRIX& p = c.bands[order[i]].proj;
    bool sameProj = std::fabs(p._33 - mainProj._33) < 1e-4f && std::fabs(p._43 - mainProj._43) < 1e-3f;
    if (!sameProj) order[kept++] = order[i];
  }
  return kept;
}

// Where the sun is on screen (render target uv) and how strongly rays should
// show: full on screen, fading out as the sun leaves the view, none behind us
// or under the horizon.
bool Renderer::sunOnScreen(float uv[2], float& fade) const {
  const WorldCapture& c = g_capture;
  int order[WorldCapture::kMaxBands];
  if (surfaceBands(order) == 0) return false;
  const D3DMATRIX& p = c.bands[order[0]].proj;
  float v[3];
  for (int k = 0; k < 3; ++k)
    v[k] = m_sunDir[0] * m_viewRot.m[0][k] + m_sunDir[1] * m_viewRot.m[1][k] + m_sunDir[2] * m_viewRot.m[2][k];
  // In front of the camera (it may be far off screen): rays point at it.
  // Behind the camera: none.
  if (v[2] < 0.02f) return false;
  float nx = p._11 * v[0] / v[2] + p._31;
  float ny = p._22 * v[1] / v[2] + p._32;
  // very far off screen: keep the direction, bound the numbers
  float big = std::fabs(nx) > std::fabs(ny) ? std::fabs(nx) : std::fabs(ny);
  if (big > 30.f) {
    nx *= 30.f / big;
    ny *= 30.f / big;
  }
  Renderer* self = const_cast<Renderer*>(this);
  float l = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
  for (int k = 0; k < 3; ++k) self->m_sunView[k] = v[k] / l;
  self->m_mainProj[0] = p._11;
  self->m_mainProj[1] = p._22;
  self->m_mainProj[2] = p._31;
  self->m_mainProj[3] = p._32;
  const D3DVIEWPORT9& vp = c.viewport;
  float px = float(vp.X) + (nx * 0.5f + 0.5f) * float(vp.Width);
  float py = float(vp.Y) + (0.5f - ny * 0.5f) * float(vp.Height);
  uv[0] = px / float(m_depthW);
  uv[1] = py / float(m_depthH);
  fade = smoothstepf(0.02f, 0.25f, v[2] / l) * smoothstepf(-0.02f, 0.08f, m_sunDir[2]);
  return fade > 0.f;
}

// ---------------------------------------------------------------- unit shadows
float Renderer::blobKeep(const float center[3]) const {
  if (g_cfg.enabled && g_cfg.shadowBlobHide) return 0.f;  // AO gives the contact darkening instead
  if (!g_cfg.enabled || !g_cfg.shadowEnabled || !m_shadowPs || m_failed) return 1.f;
  const float* L = g_cfg.shadowSource == 1 || !m_lightInit ? m_sunDir : m_lightDir;
  game::Vec3 cam, player;
  if (!game::cameraPosition(cam) || !game::playerPosition(player)) return 1.f;
  // same fades as the receiver pass: light height, indoors, ground distance
  const float vis = smoothstepf(0.05f, 0.2f, L[2]) * m_outdoor;
  const float range = g_cfg.shadowRange > 5.f ? g_cfg.shadowRange : 5.f;
  // distance from the shadow map's centre (half a range ahead of the player)
  const float ox = m_mapCenterOk ? m_mapCenter[0] : player.x, oy = m_mapCenterOk ? m_mapCenter[1] : player.y;
  float dx = cam.x + center[0] - ox, dy = cam.y + center[1] - oy;
  float ground = clampf((1.f - std::sqrt(dx * dx + dy * dy) / range) * 5.f, 0.f, 1.f);
  return 1.f - ground * vis;
}

static bool g_logCasters = false;  // set while the frame log runs (see drawCaster)
// Once per frame, at the first skinned model: the light's frame around the
// player, the matrix that takes the models' view-space output to the light, and
// the units in view space to recognise their models by the root bone.
bool Renderer::prepareShadowFrame(IDirect3DDevice9* dev, const D3DMATRIX& camView) {
  m_casterCount = 0;
  if (!g_cfg.enabled || !g_cfg.shadowEnabled || !m_shadowPs || m_failed || dev != m_dev || m_outdoor <= 0.f)
    return false;

  const float* L = g_cfg.shadowSource == 1 || !m_lightInit ? m_sunDir : m_lightDir;
  if (L[2] < 0.05f) return false;  // light at / under the horizon
  m_lightVis = smoothstepf(0.05f, 0.2f, L[2]);  // fades with the real light height
  // Shadows never fall flatter than shadow.minElevation: a low sun stretches
  // them across the whole map otherwise. Same azimuth, lifted.
  float Lc[3] = {L[0], L[1], L[2]};
  {
    const float minE = clampf(g_cfg.shadowMinElevation, 0.f, 85.f) * 3.14159265f / 180.f;
    const float sinMin = std::sin(minE);
    const float h = std::sqrt(L[0] * L[0] + L[1] * L[1]);
    if (L[2] < sinMin && h > 1e-4f) {
      const float k = std::cos(minE) / h;
      Lc[0] = L[0] * k;
      Lc[1] = L[1] * k;
      Lc[2] = sinMin;
    }
  }
  game::Vec3 player, cam;
  if (!game::playerPosition(player) || !game::cameraPosition(cam)) return false;

  // resources
  UINT size = UINT(g_cfg.shadowSize < 512 ? 512 : (g_cfg.shadowSize > 4096 ? 4096 : g_cfg.shadowSize));
  if (!m_shadowTex || size != m_shadowSizeCur) {
    safeRelease(m_shadowRT);
    safeRelease(m_shadowDS);
    safeRelease(m_shadowTex);
    safeRelease(m_sceneryDS);
    safeRelease(m_sceneryTex);
    if (FAILED(dev->CreateTexture(size, size, 1, D3DUSAGE_DEPTHSTENCIL, kFmtINTZ, D3DPOOL_DEFAULT, &m_shadowTex,
                                  nullptr)) ||
        FAILED(m_shadowTex->GetSurfaceLevel(0, &m_shadowDS)) ||
        FAILED(dev->CreateRenderTarget(size, size, D3DFMT_R5G6B5, D3DMULTISAMPLE_NONE, 0, FALSE, &m_shadowRT,
                                       nullptr))) {
      WA_LOG("renderer: shadow map %u failed, unit shadows off", size);
      safeRelease(m_shadowRT);
      safeRelease(m_shadowDS);
      safeRelease(m_shadowTex);
      return false;
    }
    m_shadowSizeCur = size;
    WA_LOG("renderer: shadow map %ux%u", size, size);
  }
  if (!g_cfg.shadowAllModels && m_sceneryTex) {  // (only all-models mode needs it)
    safeRelease(m_sceneryDS);
    safeRelease(m_sceneryTex);
  }
  if (g_cfg.shadowAllModels && !m_sceneryTex) {
    if (FAILED(dev->CreateTexture(size, size, 1, D3DUSAGE_DEPTHSTENCIL, kFmtINTZ, D3DPOOL_DEFAULT, &m_sceneryTex,
                                  nullptr)) ||
        FAILED(m_sceneryTex->GetSurfaceLevel(0, &m_sceneryDS))) {
      static bool s_warned = false;
      if (!s_warned) {
        s_warned = true;
        WA_LOG("renderer: scenery shadow map %u failed, scenery casts with the units' reach", size);
      }
      safeRelease(m_sceneryDS);
      safeRelease(m_sceneryTex);
    } else {
      WA_LOG("renderer: scenery shadow map %ux%u", size, size);
    }
  }

  // light basis: forward = the way the light travels
  for (int i = 0; i < 3; ++i) {
    m_lToward[i] = Lc[i];
    m_lFwd[i] = -Lc[i];
  }
  float up[3] = {0, 0, 1};
  float r[3] = {m_lFwd[1] * up[2] - m_lFwd[2] * up[1], m_lFwd[2] * up[0] - m_lFwd[0] * up[2],
                m_lFwd[0] * up[1] - m_lFwd[1] * up[0]};
  if (r[0] * r[0] + r[1] * r[1] + r[2] * r[2] < 1e-6f) {
    r[0] = 1;
    r[1] = r[2] = 0;
  }
  normalize3(r);
  float u[3] = {r[1] * m_lFwd[2] - r[2] * m_lFwd[1], r[2] * m_lFwd[0] - r[0] * m_lFwd[2],
                r[0] * m_lFwd[1] - r[1] * m_lFwd[0]};
  normalize3(u);
  for (int i = 0; i < 3; ++i) {
    m_lRight[i] = r[i];
    m_lUp[i] = u[i];
  }
  m_lRange = g_cfg.shadowRange > 5.f ? g_cfg.shadowRange : 5.f;
  m_lDepth = m_lRange * 2.5f;

  // Centre half a range ahead of the player, the way the camera looks (its
  // level part): centred on the player, half the map covered the ground
  // behind the camera. Held on whole texels so the edges don't crawl.
  // ...but never so far that the ground between the camera and the player
  // drops out (a small range with the camera zoomed out)
  const float camDistH = std::sqrt((cam.x - player.x) * (cam.x - player.x) + (cam.y - player.y) * (cam.y - player.y));
  const float ahead = clampf(std::min(0.5f * m_lRange, m_lRange - camDistH - 5.f), 0.f, 0.5f * m_lRange);
  float c[3] = {player.x + camView._13 * ahead, player.y + camView._23 * ahead, player.z};
  m_mapCenter[0] = c[0];
  m_mapCenter[1] = c[1];
  m_mapCenterOk = true;
  float texel = 2.f * m_lRange / float(size);
  float cx = c[0] * r[0] + c[1] * r[1] + c[2] * r[2];
  float cy = c[0] * u[0] + c[1] * u[1] + c[2] * u[2];
  float sx = std::floor(cx / texel + 0.5f) * texel - cx;
  float sy = std::floor(cy / texel + 0.5f) * texel - cy;
  for (int i = 0; i < 3; ++i) m_lCenter[i] = c[i] + r[i] * sx + u[i] * sy;

  // view space -> light clip. The models output p_view; p_world = cam + M p_view with
  // M[k][j] = camView.m[k][j] (rotation, row-vector VIEW). Light coords l = Rl (p_world - centre).
  const float* rows[3] = {m_lRight, m_lUp, m_lFwd};
  float camRel[3] = {cam.x - m_lCenter[0], cam.y - m_lCenter[1], cam.z - m_lCenter[2]};
  float A[3][3], b[3];
  for (int i = 0; i < 3; ++i) {
    for (int j = 0; j < 3; ++j)
      A[i][j] = rows[i][0] * camView.m[0][j] + rows[i][1] * camView.m[1][j] + rows[i][2] * camView.m[2][j];
    b[i] = rows[i][0] * camRel[0] + rows[i][1] * camRel[1] + rows[i][2] * camRel[2];
  }
  const float sxy = 1.f / m_lRange, sz = 1.f / (2.f * m_lDepth);
  for (int j = 0; j < 3; ++j) {
    m_casterProj[0][j] = A[0][j] * sxy;
    m_casterProj[1][j] = A[1][j] * sxy;
    m_casterProj[2][j] = A[2][j] * sz;
    m_casterProj[3][j] = 0.f;
  }
  m_casterProj[0][3] = b[0] * sxy;
  m_casterProj[1][3] = b[1] * sxy;
  m_casterProj[2][3] = (b[2] + m_lDepth) * sz;
  m_casterProj[3][3] = 1.f;

  // Near cascade: a square of 2 x nearRange around the player (in the light's
  // plane: the player's own shadow lies there wherever it falls), on whole
  // texels of its own. Same depth mapping as the main map. Its half width is
  // at most half the range: the player is within half a range of the main
  // map's centre, so the near map always lies inside the main one.
  m_nearOn = false;
  const UINT nearSize = size < 2048u ? size : 2048u;
  if (g_cfg.shadowCascade) {
    if (!m_nearTex || nearSize != m_nearSizeCur) {
      safeRelease(m_nearRT);
      safeRelease(m_nearDS);
      safeRelease(m_nearTex);
      m_nearSizeCur = 0;
      if (FAILED(dev->CreateTexture(nearSize, nearSize, 1, D3DUSAGE_DEPTHSTENCIL, kFmtINTZ, D3DPOOL_DEFAULT, &m_nearTex,
                                    nullptr)) ||
          FAILED(m_nearTex->GetSurfaceLevel(0, &m_nearDS)) ||
          FAILED(dev->CreateRenderTarget(nearSize, nearSize, D3DFMT_R5G6B5, D3DMULTISAMPLE_NONE, 0, FALSE, &m_nearRT,
                                         nullptr))) {
        static bool s_warned = false;
        if (!s_warned) {
          s_warned = true;
          WA_LOG("renderer: near shadow map %u failed, main map only", nearSize);
        }
        safeRelease(m_nearRT);
        safeRelease(m_nearDS);
        safeRelease(m_nearTex);
      } else {
        m_nearSizeCur = nearSize;
        WA_LOG("renderer: near shadow map %ux%u", nearSize, nearSize);
      }
    }
    if (m_nearTex) {
      const float nr = clampf(g_cfg.shadowNearRange, 5.f, 0.5f * m_lRange);
      const float nt = 2.f * nr / float(m_nearSizeCur);
      const float px = player.x * r[0] + player.y * r[1] + player.z * r[2];
      const float py = player.x * u[0] + player.y * u[1] + player.z * u[2];
      const float lcx = m_lCenter[0] * r[0] + m_lCenter[1] * r[1] + m_lCenter[2] * r[2];
      const float lcy = m_lCenter[0] * u[0] + m_lCenter[1] * u[1] + m_lCenter[2] * u[2];
      m_nearRange = nr;
      m_nearOff[0] = std::floor(px / nt + 0.5f) * nt - lcx;
      m_nearOff[1] = std::floor(py / nt + 0.5f) * nt - lcy;
      for (int j = 0; j < 3; ++j) {
        m_nearProj[0][j] = A[0][j] / nr;
        m_nearProj[1][j] = A[1][j] / nr;
      }
      m_nearProj[0][3] = (b[0] - m_nearOff[0]) / nr;
      m_nearProj[1][3] = (b[1] - m_nearOff[1]) / nr;
      for (int j = 0; j < 4; ++j) {
        m_nearProj[2][j] = m_casterProj[2][j];
        m_nearProj[3][j] = m_casterProj[3][j];
      }
      m_nearOn = true;
    }
  } else if (m_nearTex) {
    safeRelease(m_nearRT);
    safeRelease(m_nearDS);
    safeRelease(m_nearTex);
    m_nearSizeCur = 0;
  }

  // units on the map (within 1.3x the range of its centre); in a crowd only the
  // shadow.maxUnits nearest the camera, which bounds the caster draws per frame
  game::UnitInfo units[kMaxUnits];
  int n = game::listUnitsNear(c[0], c[1], m_lRange * 1.3f, &cam, units, kMaxUnits);
  const int maxUnits = g_cfg.shadowMaxUnits < 8 ? 8 : (g_cfg.shadowMaxUnits > kMaxUnits ? kMaxUnits : g_cfg.shadowMaxUnits);
  if (n > maxUnits) {
    auto camDist2 = [&](const game::UnitInfo& a) {
      const float dx = a.pos.x - cam.x, dy = a.pos.y - cam.y, dz = a.pos.z - cam.z;
      return dx * dx + dy * dy + dz * dz;
    };
    std::nth_element(units, units + maxUnits, units + n,
                     [&](const game::UnitInfo& a, const game::UnitInfo& b) { return camDist2(a) < camDist2(b); });
    n = maxUnits;
  }
  m_unitN = 0;
  for (int i = 0; i < n; ++i) {
    m_unitObj[m_unitN] = units[i].obj;
    m_unitPos[m_unitN][0] = units[i].pos.x;
    m_unitPos[m_unitN][1] = units[i].pos.y;
    m_unitPos[m_unitN][2] = units[i].pos.z;
    m_unitRadius[m_unitN] = units[i].radius > 0.f ? units[i].radius : 0.5f;
    ++m_unitN;
  }
  m_shadowCam[0] = cam.x;
  m_shadowCam[1] = cam.y;
  m_shadowCam[2] = cam.z;
  m_shadowView = camView;
  return m_unitN > 0 || g_cfg.shadowAllModels;
}

// The client also uses the bone palette for batches of identical scenery:
// one transform per copy. Which copy comes first changes with the camera. If
// that copy happens to be near a unit, an entire stand of trees can get into
// the unit map and hide a character's shadow under a canopy beyond reach.
static bool isSceneryBatch(UINT nv, UINT prims, int bones) {
  // Both counts scale with the number of copies (e.g. 9 x 84 vertices,
  // 9 x 12 trunk or 9 x 44 leaf triangles). A skeleton can match by chance,
  // so also require widely separated origins in the same view-space upload.
  if (bones < 2 || nv % bones != 0 || prims % bones != 0) return false;
  int high = 0;
  const float* c = vsConstants(high);
  if (bones > (high - 31) / 3) return false;
  // Compare all pairs so reordering the copies or rotating the view cannot
  // change the test. Most batches already pass on the first pair.
  const float* palette = c + 31 * 4;
  for (int i = 1; i < bones; ++i) {
    const float* a = palette + i * 12;
    for (int j = 0; j < i; ++j) {
      const float* b = palette + j * 12;
      const float dx = a[3] - b[3], dy = a[7] - b[7], dz = a[11] - b[11];
      if (dx * dx + dy * dy + dz * dz > 8.f * 8.f) return true;
    }
  }
  return false;
}

void Renderer::drawCaster(IDirect3DDevice9* dev, D3DPRIMITIVETYPE t, INT base, UINT minIdx, UINT nv, UINT start,
                          UINT prims, const float root[3], int rootState, int bones, const D3DMATRIX& camView,
                          const float gameProj[4][4]) {
  if (m_shadowPrepFrame != g_capture.frameId) {
    m_shadowPrepFrame = g_capture.frameId;
    // last frame's slot holders, by unit object
    m_prevN = m_unitN;
    for (int i = 0; i < m_unitN; ++i) {
      m_prevObj[i] = m_unitObj[i];
      for (int s = 0; s < 2; ++s) m_prevVb[i][s] = m_slotRec[i][s] >= 0 ? m_slotVb[i][s] : nullptr;
    }
    m_shadowFrameOk = prepareShadowFrame(dev, camView);
    for (int i = 0; i < m_unitN; ++i) {
      m_prevSlotVb[i][0] = m_prevSlotVb[i][1] = nullptr;
      for (int j = 0; j < m_prevN; ++j)
        if (m_prevObj[j] == m_unitObj[i]) {
          m_prevSlotVb[i][0] = m_prevVb[j][0];
          m_prevSlotVb[i][1] = m_prevVb[j][1];
          break;
        }
    }
    m_lastCasterWasUnit = m_ownerWasUnit = false;
    m_bodyOwner = -1;
    m_bodyNear = true;
    m_lastBodyVb = nullptr;
    for (int i = 0; i < kMaxUnits; ++i) m_slotRec[i][0] = m_slotRec[i][1] = -1;
  }
  g_logCasters = frameLogActiveNow();
  if (!m_shadowFrameOk) return;

  // With every model casting (shadow.allModels) nothing is left out, but units
  // and scenery go to different maps (see m_sceneryTex). No culling for
  // scenery: the root bone places characters well but not static doodads (a
  // fence next to the player came out 140 yards away); the shadow map's
  // viewport clips what is outside it.
  const bool all = g_cfg.shadowAllModels;
  // Is it a unit's model? Its root bone sits right over where a unit stands:
  // tight sideways (a fence or crate next to you must not count), loose upward
  // (a rider sits a few yards above the mount's position).
  // Reject instanced scenery before it can inherit a body or claim its slot.
  // A new object without a root (state 2) also goes straight to scenery.
  if (rootState == 2 || (rootState == 1 && isSceneryBatch(nv, prims, bones))) {
    if (g_logCasters && rootState == 1) WA_LOG("caster: batch of %d distant instances -> scenery", bones);
    m_lastCasterWasUnit = m_ownerWasUnit = false;
    m_bodyOwner = -1;
    m_lastBodyVb = nullptr;
    if (all) recordCaster(dev, t, base, minIdx, nv, start, prims, false, -1);
    return;
  }
  if (rootState == 0 && !m_lastCasterWasUnit) {  // next part of the same (non-unit) model
    if (all) recordCaster(dev, t, base, minIdx, nv, start, prims, false, -1);
    return;
  }
  const D3DMATRIX& V = m_shadowView;
  float w[3];
  for (int k = 0; k < 3; ++k)
    w[k] = m_shadowCam[k] + V.m[k][0] * root[0] + V.m[k][1] * root[1] + V.m[k][2] * root[2];
  // Characters and creatures upload a whole skeleton (frame logs: 26..44
  // bones); doodads (fences, barrels, mailboxes) and attachments (weapons,
  // shoulders, helmets) are rigid, 1..4 bones. A rigid piece only counts when
  // it follows a unit's body directly (attachments are drawn right after their
  // owner) and sits on that unit; otherwise a fence or barrel next to someone
  // would cast only while a unit stands close to it.
  const bool body = rootState == 0 || bones >= 8;
  const bool freshBody = rootState == 1 && bones >= 8;
  // another batch of the many-bone model just decided?
  const void* vbNow = nullptr;
  bool sameModel = false;
  if (freshBody) {
    IDirect3DVertexBuffer9* vb = nullptr;
    UINT off = 0, stride = 0;
    dev->GetStreamSource(0, &vb, &off, &stride);
    vbNow = vb;
    if (vb) vb->Release();  // (only compared; the records hold their own references)
    if (vbNow && vbNow == m_lastBodyVb) {
      const float dx = w[0] - m_lastBodyRoot[0], dy = w[1] - m_lastBodyRoot[1], dz = w[2] - m_lastBodyRoot[2];
      sameModel = dx * dx + dy * dy + dz * dz < 9.f;
    }
  }
  if (sameModel && !m_lastBodyUnit) {  // a batch of a model that is not a unit's
    m_lastCasterWasUnit = m_ownerWasUnit = false;
    if (g_logCasters)
      WA_LOG("caster: root at (%.2f %.2f %.2f) fresh, %d bones - next batch of the model before -> scenery", w[0],
             w[1], w[2], bones);
    if (all) recordCaster(dev, t, base, minIdx, nv, start, prims, false, -1);
    return;
  }
  if (sameModel) {  // a batch of the unit body before: part of it
    m_lastCasterWasUnit = m_ownerWasUnit = true;
    if (g_logCasters)
      WA_LOG("caster: root at (%.2f %.2f %.2f) fresh, %d bones - next batch of the model before -> unit", w[0], w[1],
             w[2], bones);
    recordCaster(dev, t, base, minIdx, nv, start, prims, true, m_bodyOwner, m_bodyNear);
    return;
  }
  bool unit = rootState == 0;  // inherited "unit"
  float bestH = 1e9f, bestV = 0.f;     // nearest unit (log)
  int fit = -1;                         // nearest unit the root fits
  float fitH = 1e9f, fitV = 0.f;
  for (int i = 0; i < m_unitN && !unit && (body || m_ownerWasUnit); ++i) {
    float dx = w[0] - m_unitPos[i][0], dy = w[1] - m_unitPos[i][1], dz = w[2] - m_unitPos[i][2];
    float h = std::sqrt(dx * dx + dy * dy);
    float r = m_unitRadius[i];
    // Whole skeletons are units in practice, so they get room for animations
    // that carry the root away from the unit's position (a horse mount's jump
    // dropped it for a few frames); rigid pieces stay tight.
    const bool fits = body ? (h < 2.5f + 1.5f * r && dz > -2.5f && dz < 4.5f + 4.f * r)
                           : (h < 1.f + 1.5f * r && dz > -1.f && dz < 3.5f + 4.f * r);
    if (fits && h < fitH) {
      fit = i;
      fitH = h;
      fitV = dz;
    }
    if (h < bestH) {
      bestH = h;
      bestV = dz;
    }
  }
  if (fit >= 0) unit = true;
  // A body takes its unit's ground or rider slot; the nearer root keeps it
  const char* note = "";
  int slot = 0;
  bool known = false;
  bool takeSlot = false;
  if (unit && freshBody) {
    // last frame's model keeps its slot kind; a new one goes by height
    if (vbNow && vbNow == m_prevSlotVb[fit][0]) {
      known = true;
    } else if (vbNow && vbNow == m_prevSlotVb[fit][1]) {
      slot = 1;
      known = true;
    } else {
      slot = fitV >= 1.f ? 1 : 0;
    }
    const int held = m_slotRec[fit][slot];
    if (held < 0) {
      takeSlot = true;
      if (known) note = " (this unit's body last frame)";
    } else {
      const bool heldKnown = m_slotKnown[fit][slot];
      const float heldH = m_slotH[fit][slot];
      // last frame's holder wins unless the other is more than 1.5 yd nearer
      const bool wins = known != heldKnown ? (known ? !(heldH < fitH - 1.5f) : fitH < heldH - 1.5f) : fitH < heldH;
      if (wins) {
        demoteBody(held);
        takeSlot = true;
        note = known ? " (this unit's body last frame: takes its place back)" : " (takes the place of a farther body)";
      } else {
        unit = false;
        note = heldKnown ? " (that unit keeps last frame's body)" : " (that unit already has a nearer body)";
      }
    }
  }
  if (g_logCasters) {
    WA_LOG("caster: root at (%.2f %.2f %.2f) %s, %d bones (%s), nearest unit %.2f yd sideways, %.2f yd up -> %s%s",
           w[0], w[1], w[2], rootState == 1 ? "fresh" : "inherited", bones,
           body ? "body" : (m_ownerWasUnit ? "after a unit" : "rigid, alone"), bestH, bestV,
           unit ? "unit" : (all ? "scenery (scenery map)" : "scenery"), note);
  }
  m_lastCasterWasUnit = unit;
  if (freshBody) {
    m_ownerWasUnit = unit;
    if (!unit) m_bodyOwner = -1;
    m_lastBodyVb = vbNow;
    m_lastBodyUnit = unit;
    for (int k = 0; k < 3; ++k) m_lastBodyRoot[k] = w[k];
  } else if (!unit) {
    m_ownerWasUnit = false;
  }
  if (!unit) {
    if (all) recordCaster(dev, t, base, minIdx, nv, start, prims, false, -1);
    return;
  }
  if (freshBody) {
    // on the near map? its root within the square, with room for the model
    // around it (a mount's head and tail, a big creature's body)
    m_bodyNear = false;
    if (m_nearOn) {
      const float rel[3] = {w[0] - m_lCenter[0], w[1] - m_lCenter[1], w[2] - m_lCenter[2]};
      const float lx = rel[0] * m_lRight[0] + rel[1] * m_lRight[1] + rel[2] * m_lRight[2] - m_nearOff[0];
      const float ly = rel[0] * m_lUp[0] + rel[1] * m_lUp[1] + rel[2] * m_lUp[2] - m_nearOff[1];
      const float lim = m_nearRange + 3.f + 4.f * m_unitRadius[fit];
      m_bodyNear = std::fabs(lx) < lim && std::fabs(ly) < lim;
    }
    const int idx = recordCaster(dev, t, base, minIdx, nv, start, prims, true, -1, m_bodyNear);
    m_bodyOwner = idx;
    if (idx >= 0) {
      m_casterRecs[size_t(idx)].owner = idx;
      if (takeSlot) {
        m_slotRec[fit][slot] = idx;
        m_slotH[fit][slot] = fitH;
        m_slotVb[fit][slot] = vbNow;
        m_slotKnown[fit][slot] = known;
      }
    }
    return;
  }
  // parts and attachments of the current body
  recordCaster(dev, t, base, minIdx, nv, start, prims, true, m_bodyOwner, m_bodyNear);
}

// A body lost its unit to a nearer one: it and its parts are scenery after all.
void Renderer::demoteBody(int owner) {
  int n = 0;
  for (CasterRec& r : m_casterRecs)
    if (r.owner == owner && r.unit) {
      r.unit = false;
      ++m_sceneryRecs;
      ++n;
    }
  if (g_logCasters) WA_LOG("caster: record %d and its parts (%d records) back to scenery", owner, n);
}

void Renderer::releaseCasterRecords() {
  for (CasterRec& r : m_casterRecs) {
    safeRelease(r.decl);
    safeRelease(r.vb[0]);
    safeRelease(r.vb[1]);
    safeRelease(r.ib);
    safeRelease(r.vs);
    safeRelease(r.ps);
    safeRelease(r.tex0);
  }
  m_casterRecs.clear();
  m_casterConsts.clear();
  m_sceneryRecs = 0;
}

// Remembers the game's draw: buffers, shaders, texture 0 (alpha-tested
// leaves), alpha test, and the vertex shader constants (bones) as they are now.
int Renderer::recordCaster(IDirect3DDevice9* dev, D3DPRIMITIVETYPE t, INT base, UINT minIdx, UINT nv, UINT start,
                           UINT prims, bool unit, int owner, bool nearCast) {
  if (m_casterFlushFrame == g_capture.frameId) return -1;  // after the flush: too late for this frame
  const double t0 = nowSeconds();
  if (m_casterRecFrame != g_capture.frameId) {
    releaseCasterRecords();
    m_casterRecFrame = g_capture.frameId;
  }
  const bool first = m_casterRecs.empty();
  CasterRec r{};
  r.t = t;
  r.base = base;
  r.minIdx = minIdx;
  r.nv = nv;
  r.start = start;
  r.prims = prims;
  r.unit = unit;
  r.owner = owner;
  r.nearCast = unit && nearCast;
  if (!unit) ++m_sceneryRecs;
  dev->GetVertexDeclaration(&r.decl);
  for (UINT i = 0; i < 2; ++i) dev->GetStreamSource(i, &r.vb[i], &r.off[i], &r.stride[i]);
  dev->GetIndices(&r.ib);
  dev->GetVertexShader(&r.vs);
  dev->GetPixelShader(&r.ps);
  dev->GetRenderState(D3DRS_ALPHATESTENABLE, &r.alphaTest);
  if (r.alphaTest) {  // only alpha-tested parts (leaves) need their texture: depth only otherwise
    dev->GetTexture(0, &r.tex0);
    dev->GetRenderState(D3DRS_ALPHAREF, &r.alphaRef);
    dev->GetRenderState(D3DRS_ALPHAFUNC, &r.alphaFunc);
  }
  // Vertex shader constants: the casters are replayed in this same order, so
  // after the first one (all of them) each needs only what the game wrote since
  // the previous caster - typically c17..c30 for the next batch of a model,
  // instead of every register ever written (up to c225: ~3.6 KB per caster).
  int lo = 0, hi = 0, high = 0;
  const float* c = vsConstantsTakeDirty(lo, hi, high);
  if (first) {
    lo = 0;
    hi = high > 6 ? high : 6;  // (c2..c5 always: our projection goes there)
  } else if (hi <= lo) {
    lo = hi = 0;
  }
  r.constOff = m_casterConsts.size();
  r.constLo = lo;
  r.constCount = hi - lo;
  m_casterConsts.insert(m_casterConsts.end(), c + size_t(lo) * 4, c + size_t(hi) * 4);
  // c2..c5 hold the models' projection: ours (view space -> light clip) instead,
  // wherever this upload covers them; the other casters keep the one uploaded before
  for (int k = lo > 2 ? lo : 2; k < (hi < 6 ? hi : 6); ++k)
    std::memcpy(&m_casterConsts[r.constOff + size_t(k - lo) * 4], m_casterProj[k - 2], 4 * sizeof(float));
  m_casterRecs.push_back(r);
  m_casterCpuMs += (nowSeconds() - t0) * 1000.0;
  return int(m_casterRecs.size()) - 1;
}

// Draws the recorded casters into the light-space depth map: c2..c5 (the
// models' projection) swapped for view space -> light clip, colour writes off.
void Renderer::flushCasters(IDirect3DDevice9* dev) {
  if (m_casterFlushFrame == g_capture.frameId || m_casterRecFrame != g_capture.frameId || m_casterRecs.empty() ||
      !m_shadowFrameOk || !m_shadowRT || !m_shadowDS || !m_stateBlock)
    return;
  const double t0 = nowSeconds();
  m_casterFlushFrame = g_capture.frameId;
  IDirect3DSurface9* rt = nullptr;
  IDirect3DSurface9* ds = nullptr;
  if (FAILED(dev->GetRenderTarget(0, &rt)) || !rt) return;
  dev->GetDepthStencilSurface(&ds);
  m_stateBlock->Capture();

  dev->SetRenderTarget(0, m_shadowRT);
  setDepthStencilRaw(dev, m_shadowDS);
  D3DVIEWPORT9 svp = {0, 0, m_shadowSizeCur, m_shadowSizeCur, 0.f, 1.f};
  dev->SetViewport(&svp);
  timerBegin(m_timeCasters);
  dev->Clear(0, nullptr, D3DCLEAR_ZBUFFER, 0, 1.f, 0);
  dev->SetRenderState(D3DRS_COLORWRITEENABLE, 0);
  dev->SetRenderState(D3DRS_ZENABLE, TRUE);
  dev->SetRenderState(D3DRS_ZWRITEENABLE, TRUE);
  dev->SetRenderState(D3DRS_ZFUNC, D3DCMP_LESSEQUAL);
  dev->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
  dev->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
  dev->SetRenderState(D3DRS_FOGENABLE, FALSE);
  dev->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
  dev->SetRenderState(D3DRS_STENCILENABLE, FALSE);
  dev->SetRenderState(D3DRS_CLIPPLANEENABLE, 0);
  // Units into the shadow map; with every model casting, scenery into its own
  // map in a second pass. Each pass walks all records in order: a record holds
  // only the constants changed since the one before (the first holds them all),
  // so every record's are uploaded, drawn or not. Batches of one model share
  // buffers, declaration and shaders: only states that change are set (each
  // call costs CPU under DXVK).
  // The near map's pass walks the records up to its last one and puts its own
  // projection back into c2..c5 after every upload that covered them.
  enum { kUnits, kNear, kScenery };
  auto pass = [&](int kind, size_t end) {
    const CasterRec* last = nullptr;  // the last one drawn in this pass
    for (size_t k = 0; k < end; ++k) {
      const CasterRec& r = m_casterRecs[k];
      if (r.constCount > 0) {
        dev->SetVertexShaderConstantF(UINT(r.constLo), &m_casterConsts[r.constOff], UINT(r.constCount));
        if (kind == kNear && r.constLo < 6 && r.constLo + r.constCount > 2)
          dev->SetVertexShaderConstantF(2, &m_nearProj[0][0], 4);
      }
      if (kind == kScenery ? r.unit : (!r.unit || (kind == kNear && !r.nearCast))) continue;
      if (!last || r.decl != last->decl) dev->SetVertexDeclaration(r.decl);
      for (UINT i = 0; i < 2; ++i)
        if (!last || r.vb[i] != last->vb[i] || r.off[i] != last->off[i] || r.stride[i] != last->stride[i])
          dev->SetStreamSource(i, r.vb[i], r.off[i], r.stride[i]);
      if (!last || r.ib != last->ib) dev->SetIndices(r.ib);
      if (!last || r.vs != last->vs) dev->SetVertexShader(r.vs);
      if (!last || r.ps != last->ps) dev->SetPixelShader(r.ps);
      if (!last || r.tex0 != last->tex0) dev->SetTexture(0, r.tex0);
      if (!last || r.alphaTest != last->alphaTest) dev->SetRenderState(D3DRS_ALPHATESTENABLE, r.alphaTest);
      if (r.alphaTest) {
        dev->SetRenderState(D3DRS_ALPHAREF, r.alphaRef);
        dev->SetRenderState(D3DRS_ALPHAFUNC, r.alphaFunc);
      }
      dev->DrawIndexedPrimitive(r.t, r.base, r.minIdx, r.nv, r.start, r.prims);
      last = &r;
    }
  };
  const bool scenery = m_sceneryRecs > 0 && m_sceneryDS;
  // all models but no scenery map: everything into the one map, with the units'
  // reach. Units only: scenery records are bodies that lost their unit - skipped.
  if (!scenery && g_cfg.shadowAllModels)
    for (CasterRec& r : m_casterRecs) r.unit = true;
  pass(kUnits, m_casterRecs.size());
  // the near map: units near the player once more. Not when scenery went into
  // the units' map (no scenery map): it has none of that scenery.
  size_t nearEnd = 0;
  int nearCount = 0;
  if (m_nearOn && m_nearDS && m_nearRT && !(g_cfg.shadowAllModels && !scenery))
    for (size_t k = 0; k < m_casterRecs.size(); ++k)
      if (m_casterRecs[k].unit && m_casterRecs[k].nearCast) {
        nearEnd = k + 1;
        ++nearCount;
      }
  if (nearCount > 0) {
    dev->SetRenderTarget(0, m_nearRT);
    setDepthStencilRaw(dev, m_nearDS);
    D3DVIEWPORT9 nvp = {0, 0, m_nearSizeCur, m_nearSizeCur, 0.f, 1.f};
    dev->SetViewport(&nvp);
    dev->Clear(0, nullptr, D3DCLEAR_ZBUFFER, 0, 1.f, 0);
    pass(kNear, nearEnd);
    m_nearFrame = g_capture.frameId;
    if (scenery) {
      dev->SetRenderTarget(0, m_shadowRT);
      dev->SetViewport(&svp);
    }
  }
  if (scenery) {
    setDepthStencilRaw(dev, m_sceneryDS);
    dev->Clear(0, nullptr, D3DCLEAR_ZBUFFER, 0, 1.f, 0);
    pass(kScenery, m_casterRecs.size());
    m_sceneryFrame = g_capture.frameId;
  }
  timerEnd(m_timeCasters);
  if (frameLogActiveNow()) {
    int dyn = 0;
    for (const CasterRec& r : m_casterRecs) {
      D3DVERTEXBUFFER_DESC vd{};
      D3DINDEXBUFFER_DESC id{};
      if (r.vb[0]) r.vb[0]->GetDesc(&vd);
      if (r.ib) r.ib->GetDesc(&id);
      const bool d = (vd.Usage & D3DUSAGE_DYNAMIC) || (id.Usage & D3DUSAGE_DYNAMIC);
      if (d) ++dyn;
      WA_LOG("  replay %s: vb0=%p%s off=%u ib=%p%s base=%d min=%u nv=%u start=%u prims=%u", r.unit ? "unit" : "scenery",
             r.vb[0], (vd.Usage & D3DUSAGE_DYNAMIC) ? "(dyn)" : "", r.off[0], r.ib, (id.Usage & D3DUSAGE_DYNAMIC) ? "(dyn)" : "",
             r.base, r.minIdx, r.nv, r.start, r.prims);
    }
    WA_LOG("shadow casters: %d of %d use a dynamic buffer; %d on the near map (%.0f yd around the player)", dyn,
           int(m_casterRecs.size()), nearCount, m_nearOn ? m_nearRange : 0.f);
  }
  m_casterCount = int(m_casterRecs.size());
  m_casterTotal += m_casterCount;
  m_shadowFrame = g_capture.frameId;

  dev->SetRenderTarget(0, rt);
  setDepthStencilRaw(dev, ds);
  m_stateBlock->Apply();
  rt->Release();
  if (ds) ds->Release();
  releaseCasterRecords();
  m_casterCpuMs += (nowSeconds() - t0) * 1000.0;
  if (frameLogActiveNow()) WA_LOG("shadow casters: %d drawn into the shadow map in one batch", m_casterCount);
}

void Renderer::captureBed(IDirect3DDevice9* dev) {
  // needs the swap mode (our INTZ is the depth buffer) and last frame's setup
  if (!g_cfg.enabled || !g_cfg.waterEnabled || !m_copyPs || !m_vs ||
      m_mode != 2 || !m_depthTex || !m_stateBlock || dev != m_dev || m_failed)
    return;
  if (!m_bedTex) {
    if (FAILED(dev->CreateTexture(m_depthW, m_depthH, 1, D3DUSAGE_RENDERTARGET, D3DFMT_R32F, D3DPOOL_DEFAULT,
                                  &m_bedTex, nullptr)) ||
        FAILED(m_bedTex->GetSurfaceLevel(0, &m_bedSurf))) {
      WA_LOG("renderer: bed depth target failed, water depth tint off");
      safeRelease(m_bedTex);
      return;
    }
  }
  IDirect3DSurface9* rt = nullptr;
  if (FAILED(dev->GetRenderTarget(0, &rt)) || !rt) return;

  m_stateBlock->Capture();
  setDepthStencilRaw(dev, nullptr);  // we sample it
  dev->SetRenderTarget(0, m_bedSurf);
  D3DVIEWPORT9 vp = {0, 0, m_depthW, m_depthH, 0.f, 1.f};
  dev->SetViewport(&vp);
  const float halfPixel[4] = {-1.f / float(m_depthW), 1.f / float(m_depthH), 0.f, 0.f};
  const float copyC[4] = {1.f / float(m_depthW), 1.f / float(m_depthH), 0.f, 0.f};
  dev->SetVertexShader(m_vs);
  dev->SetPixelShader(m_copyPs);
  dev->SetVertexShaderConstantF(0, halfPixel, 1);
  dev->SetPixelShaderConstantF(0, copyC, 1);
  dev->SetFVF(D3DFVF_XYZ);
  dev->SetTexture(0, m_depthTex);
  dev->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_POINT);
  dev->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_POINT);
  dev->SetSamplerState(0, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
  dev->SetRenderState(D3DRS_ZENABLE, FALSE);
  dev->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
  dev->SetRenderState(D3DRS_STENCILENABLE, FALSE);
  dev->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
  dev->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
  dev->SetRenderState(D3DRS_FOGENABLE, FALSE);
  dev->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
  dev->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
  dev->SetRenderState(D3DRS_COLORWRITEENABLE, 0xF);
  dev->SetRenderState(D3DRS_SRGBWRITEENABLE, FALSE);
  const float quad[4][3] = {{-1.f, -1.f, 0.f}, {-1.f, 1.f, 0.f}, {1.f, -1.f, 0.f}, {1.f, 1.f, 0.f}};
  dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, quad, sizeof quad[0]);
  dev->SetRenderTarget(0, rt);
  setDepthStencilRaw(dev, m_depthSurf);
  m_stateBlock->Apply();
  rt->Release();
  m_bedFrame = g_capture.frameId;
}

// ---------------------------------------------------------------- glow
// Bloom: half-size copy of the frame (before or after our fog) -> bright pass
// -> 13-tap downsamples to 1/64 -> tent upsamples blended by the radius ->
// added over the frame, inside the grading pass when that is on.
static void glowStates(IDirect3DDevice9* dev, IDirect3DVertexShader9* vs) {
  dev->SetVertexShader(vs);
  dev->SetFVF(D3DFVF_XYZ);
  dev->SetRenderState(D3DRS_ZENABLE, FALSE);
  dev->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
  dev->SetRenderState(D3DRS_STENCILENABLE, FALSE);
  dev->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
  dev->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
  dev->SetRenderState(D3DRS_FOGENABLE, FALSE);
  dev->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
  dev->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
  dev->SetRenderState(D3DRS_CLIPPLANEENABLE, 0);
  dev->SetRenderState(D3DRS_SRGBWRITEENABLE, FALSE);
  dev->SetRenderState(D3DRS_FILLMODE, D3DFILL_SOLID);
  dev->SetRenderState(D3DRS_COLORWRITEENABLE, 0xF);
  for (DWORD s = 0; s < 2; ++s) {
    dev->SetSamplerState(s, D3DSAMP_MINFILTER, D3DTEXF_LINEAR);
    dev->SetSamplerState(s, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
    dev->SetSamplerState(s, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
    dev->SetSamplerState(s, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
    dev->SetSamplerState(s, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
    dev->SetSamplerState(s, D3DSAMP_SRGBTEXTURE, FALSE);
  }
}

static const float kQuad[4][3] = {{-1.f, -1.f, 0.f}, {-1.f, 1.f, 0.f}, {1.f, -1.f, 0.f}, {1.f, 1.f, 0.f}};

static void fullTarget(IDirect3DDevice9* dev, IDirect3DSurface9* s, UINT w, UINT h) {
  dev->SetRenderTarget(0, s);
  D3DVIEWPORT9 vp = {0, 0, w, h, 0.f, 1.f};
  dev->SetViewport(&vp);
  const float hp[4] = {-1.f / float(w), 1.f / float(h), 0.f, 0.f};
  dev->SetVertexShaderConstantF(0, hp, 1);
}

bool Renderer::glowCapture(IDirect3DDevice9* dev) {
  if (!g_cfg.glowEnabled || g_cfg.glowIntensity <= 0.f || !m_glowPrePs || !m_glowDownPs || !m_glowUpPs ||
      !m_glowApplyPs || !m_vs)
    return false;
  if (m_glowCaptureFrame == g_capture.frameId) return true;
  IDirect3DSurface9* rt = nullptr;
  if (FAILED(dev->GetRenderTarget(0, &rt)) || !rt) return false;
  D3DSURFACE_DESC rd{};
  rt->GetDesc(&rd);
  static bool s_fmtLogged = false;
  if (!s_fmtLogged) {
    s_fmtLogged = true;
    WA_LOG("renderer: frame format %d (%s), %ux%u", (int)rd.Format,
           rd.Format == D3DFMT_X8R8G8B8 || rd.Format == D3DFMT_A8R8G8B8 ? "8 bits per channel, no HDR" : "other",
           rd.Width, rd.Height);
  }
  UINT w0 = (rd.Width + 1) / 2, h0 = (rd.Height + 1) / 2;
  if (!m_glowCopyTex || m_glowW[0] != w0 || m_glowH[0] != h0) {
    safeRelease(m_glowCopySurf);
    safeRelease(m_glowCopyTex);
    for (int i = 0; i < kGlowLevels; ++i) {
      safeRelease(m_glowDownSurf[i]);
      safeRelease(m_glowDown[i]);
      safeRelease(m_glowUpSurf[i]);
      safeRelease(m_glowUp[i]);
    }
    bool ok = SUCCEEDED(dev->CreateTexture(w0, h0, 1, D3DUSAGE_RENDERTARGET, rd.Format, D3DPOOL_DEFAULT,
                                           &m_glowCopyTex, nullptr)) &&
              SUCCEEDED(m_glowCopyTex->GetSurfaceLevel(0, &m_glowCopySurf));
    UINT w = w0, h = h0;
    for (int i = 0; i < kGlowLevels && ok; ++i) {
      m_glowW[i] = w;
      m_glowH[i] = h;
      ok = SUCCEEDED(dev->CreateTexture(w, h, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A16B16G16R16F, D3DPOOL_DEFAULT,
                                        &m_glowDown[i], nullptr)) &&
           SUCCEEDED(m_glowDown[i]->GetSurfaceLevel(0, &m_glowDownSurf[i])) &&
           SUCCEEDED(dev->CreateTexture(w, h, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A16B16G16R16F, D3DPOOL_DEFAULT,
                                        &m_glowUp[i], nullptr)) &&
           SUCCEEDED(m_glowUp[i]->GetSurfaceLevel(0, &m_glowUpSurf[i]));
      w = w > 3 ? (w + 1) / 2 : 2;
      h = h > 3 ? (h + 1) / 2 : 2;
    }
    if (!ok) {
      WA_LOG("renderer: glow targets failed, glow off");
      safeRelease(m_glowCopySurf);
      safeRelease(m_glowCopyTex);
      for (int i = 0; i < kGlowLevels; ++i) {
        safeRelease(m_glowDownSurf[i]);
        safeRelease(m_glowDown[i]);
        safeRelease(m_glowUpSurf[i]);
        safeRelease(m_glowUp[i]);
        m_glowW[i] = m_glowH[i] = 0;
      }
      safeRelease(m_glowPrePs);
      rt->Release();
      return false;
    }
    WA_LOG("renderer: glow targets %ux%u .. %ux%u", m_glowW[0], m_glowH[0], m_glowW[kGlowLevels - 1],
           m_glowH[kGlowLevels - 1]);
  }
  const bool ok = SUCCEEDED(dev->StretchRect(rt, nullptr, m_glowCopySurf, nullptr, D3DTEXF_LINEAR));
  rt->Release();
  if (ok) m_glowCaptureFrame = g_capture.frameId;
  return ok;
}

bool Renderer::glowBuild(IDirect3DDevice9* dev) {
  if (m_glowCaptureFrame != g_capture.frameId || !m_glowCopyTex) return false;
  IDirect3DSurface9* rt = nullptr;
  if (FAILED(dev->GetRenderTarget(0, &rt)) || !rt) return false;
  glowStates(dev, m_vs);

  // 1: bright pass (names out through the mask, the sky weighted through the depth)
  const float thr = clampf(g_cfg.glowThreshold, 0.f, 1.f);
  const bool haveMask = m_maskFrame == g_capture.frameId && m_maskTex;
  fullTarget(dev, m_glowDownSurf[0], m_glowW[0], m_glowH[0]);
  const float pc[2][4] = {{thr, (thr > 0.01f ? thr : 0.01f) * 0.5f, 1.f / float(m_glowW[0]), 1.f / float(m_glowH[0])},
                          {haveMask ? 1.f : 0.f, clampf(g_cfg.glowSky, 0.f, 1.f), 0.f, 0.f}};
  dev->SetPixelShader(m_glowPrePs);
  dev->SetPixelShaderConstantF(0, &pc[0][0], 2);
  dev->SetTexture(0, m_glowCopyTex);
  dev->SetTexture(1, m_depthTex);
  dev->SetSamplerState(1, D3DSAMP_MINFILTER, D3DTEXF_POINT);
  dev->SetSamplerState(1, D3DSAMP_MAGFILTER, D3DTEXF_POINT);
  dev->SetTexture(4, haveMask ? m_maskTex : nullptr);
  dev->SetSamplerState(4, D3DSAMP_MINFILTER, D3DTEXF_LINEAR);
  dev->SetSamplerState(4, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
  dev->SetSamplerState(4, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
  dev->SetSamplerState(4, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
  dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, kQuad, sizeof kQuad[0]);
  dev->SetTexture(4, nullptr);
  dev->SetSamplerState(1, D3DSAMP_MINFILTER, D3DTEXF_LINEAR);
  dev->SetSamplerState(1, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);

  // 2: downsamples
  dev->SetPixelShader(m_glowDownPs);
  for (int i = 1; i < kGlowLevels; ++i) {
    fullTarget(dev, m_glowDownSurf[i], m_glowW[i], m_glowH[i]);
    const float dc[4] = {1.f / float(m_glowW[i - 1]), 1.f / float(m_glowH[i - 1]), 1.f / float(m_glowW[i]),
                         1.f / float(m_glowH[i])};
    dev->SetPixelShaderConstantF(0, dc, 1);
    dev->SetTexture(0, m_glowDown[i - 1]);
    dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, kQuad, sizeof kQuad[0]);
  }

  // 3: upsamples, blended by the radius (scatter)
  const float scatter = clampf(g_cfg.glowRadius, 0.f, 1.f) * 0.95f;
  dev->SetPixelShader(m_glowUpPs);
  for (int i = kGlowLevels - 2; i >= 0; --i) {
    fullTarget(dev, m_glowUpSurf[i], m_glowW[i], m_glowH[i]);
    IDirect3DTexture9* smaller = i == kGlowLevels - 2 ? m_glowDown[kGlowLevels - 1] : m_glowUp[i + 1];
    const float uc[2][4] = {{1.f / float(m_glowW[i + 1]), 1.f / float(m_glowH[i + 1]), 1.f / float(m_glowW[i]),
                             1.f / float(m_glowH[i])},
                            {scatter, 0.f, 0.f, 0.f}};
    dev->SetPixelShaderConstantF(0, &uc[0][0], 2);
    dev->SetTexture(0, smaller);
    dev->SetTexture(1, m_glowDown[i]);
    dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, kQuad, sizeof kQuad[0]);
  }
  dev->SetTexture(1, nullptr);
  dev->SetRenderTarget(0, rt);
  rt->Release();
  return true;
}

void Renderer::glowApply(IDirect3DDevice9* dev) {
  IDirect3DSurface9* rt = nullptr;
  if (FAILED(dev->GetRenderTarget(0, &rt)) || !rt) return;
  D3DSURFACE_DESC rd{};
  rt->GetDesc(&rd);
  glowStates(dev, m_vs);
  const bool debug = g_cfg.debugView == 9;
  const WorldCapture& c = g_capture;
  D3DVIEWPORT9 vp = c.viewport;
  if (!c.haveViewport || vp.Width == 0) vp = {0, 0, rd.Width, rd.Height, 0.f, 1.f};
  dev->SetViewport(&vp);
  const float hp[4] = {-1.f / float(vp.Width), 1.f / float(vp.Height), 0.f, 0.f};
  dev->SetVertexShaderConstantF(0, hp, 1);
  const float ac[2][4] = {{1.f / float(m_glowW[0]), 1.f / float(m_glowH[0]), 1.f / float(rd.Width), 1.f / float(rd.Height)},
                          {debug ? 1.f : g_cfg.glowIntensity, 0.f, 0.f, 0.f}};
  dev->SetPixelShader(m_glowApplyPs);
  dev->SetPixelShaderConstantF(0, &ac[0][0], 2);
  dev->SetTexture(0, m_glowUp[0]);
  dev->SetRenderState(D3DRS_COLORWRITEENABLE, D3DCOLORWRITEENABLE_RED | D3DCOLORWRITEENABLE_GREEN |
                                                  D3DCOLORWRITEENABLE_BLUE);
  if (!debug) {
    dev->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
    dev->SetRenderState(D3DRS_SEPARATEALPHABLENDENABLE, FALSE);
    dev->SetRenderState(D3DRS_BLENDOP, D3DBLENDOP_ADD);
    dev->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_ONE);
    dev->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_ONE);
  }
  dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, kQuad, sizeof kQuad[0]);
  dev->SetTexture(0, nullptr);
  rt->Release();
}

// Colour grading of the world viewport from a copy of the frame; the glow is
// added inside it, before the highlight roll-off.
void Renderer::drawGrade(IDirect3DDevice9* dev, bool withGlow) {
  if (!m_gradePs || !m_vs) return;
  IDirect3DSurface9* rt = nullptr;
  if (FAILED(dev->GetRenderTarget(0, &rt)) || !rt) return;
  D3DSURFACE_DESC rd{};
  rt->GetDesc(&rd);
  D3DSURFACE_DESC have{};
  if (m_gradeSurf) m_gradeSurf->GetDesc(&have);
  if (!m_gradeSurf || have.Width != rd.Width || have.Height != rd.Height || have.Format != rd.Format) {
    safeRelease(m_gradeSurf);
    safeRelease(m_gradeTex);
    if (FAILED(dev->CreateTexture(rd.Width, rd.Height, 1, D3DUSAGE_RENDERTARGET, rd.Format, D3DPOOL_DEFAULT,
                                  &m_gradeTex, nullptr)) ||
        FAILED(m_gradeTex->GetSurfaceLevel(0, &m_gradeSurf))) {
      WA_LOG("renderer: grading copy failed, grading off");
      safeRelease(m_gradeSurf);
      safeRelease(m_gradeTex);
      safeRelease(m_gradePs);
      rt->Release();
      return;
    }
  }
  if (FAILED(dev->StretchRect(rt, nullptr, m_gradeSurf, nullptr, D3DTEXF_NONE))) {
    rt->Release();
    return;
  }
  glowStates(dev, m_vs);
  const WorldCapture& c = g_capture;
  D3DVIEWPORT9 vp = c.viewport;
  if (!c.haveViewport || vp.Width == 0) vp = {0, 0, rd.Width, rd.Height, 0.f, 1.f};
  dev->SetViewport(&vp);
  const float hp[4] = {-1.f / float(vp.Width), 1.f / float(vp.Height), 0.f, 0.f};
  dev->SetVertexShaderConstantF(0, hp, 1);
  const float t = clampf(g_cfg.gradeTemperature, -1.f, 1.f);
  const float wb[3] = {1.f + 0.12f * t, 1.f + 0.02f * t, 1.f - 0.12f * t};
  const float gc[4][4] = {
      {std::pow(2.f, clampf(g_cfg.gradeExposure, -4.f, 4.f)), clampf(g_cfg.gradeContrast, 0.2f, 3.f),
       clampf(g_cfg.gradeSaturation, 0.f, 3.f), clampf(g_cfg.gradeHighlights, 0.f, 1.f)},
      {wb[0], wb[1], wb[2], clampf(g_cfg.gradeShoulder, 0.3f, 0.95f)},
      {1.f / float(m_glowW[0] ? m_glowW[0] : 1), 1.f / float(m_glowH[0] ? m_glowH[0] : 1),
       withGlow ? g_cfg.glowIntensity : 0.f, 0.f},
      {1.f / float(rd.Width), 1.f / float(rd.Height), 0.f, 0.f},
  };
  dev->SetPixelShader(m_gradePs);
  dev->SetPixelShaderConstantF(0, &gc[0][0], 4);
  dev->SetTexture(0, m_gradeTex);
  dev->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_POINT);
  dev->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_POINT);
  dev->SetTexture(1, withGlow ? m_glowUp[0] : nullptr);
  dev->SetRenderState(D3DRS_COLORWRITEENABLE, D3DCOLORWRITEENABLE_RED | D3DCOLORWRITEENABLE_GREEN |
                                                  D3DCOLORWRITEENABLE_BLUE);
  dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, kQuad, sizeof kQuad[0]);
  dev->SetTexture(0, nullptr);
  dev->SetTexture(1, nullptr);
  rt->Release();
}

// ---------------------------------------------------------------- ambient occlusion
void Renderer::onOpaqueDone(IDirect3DDevice9* dev) {
  // The game draws its whole world with ZENABLE on. Off here means a state we
  // left behind that the game's render-state cache does not know about (the
  // lost depth after a loading screen) - say so whenever it changes.
  {
    DWORD z = TRUE;
    dev->GetRenderState(D3DRS_ZENABLE, &z);
    static bool s_zOff = false;
    static int s_zLogs = 0;
    if ((z == FALSE) != s_zOff && s_zLogs < 20) {
      ++s_zLogs;
      s_zOff = z == FALSE;
      WA_LOG(s_zOff ? "depth: ZENABLE is OFF for the game's world draws (no depth test or write) - a leaked state"
                    : "depth: ZENABLE on again for the game's world draws");
    }
  }
  flushCasters(dev);
  onOpaqueDoneAo(dev);
  // unit shadows on the opaque world only (particles, water and names come later)
  if (m_shadowRecvFrame != g_capture.frameId && m_shadowFrame == g_capture.frameId) midFramePasses(dev, kPassShadow);
}

void Renderer::onOpaqueDoneAo(IDirect3DDevice9* dev) {
  // mid-frame needs the swap mode (our INTZ is the depth buffer being drawn)
  if (!g_cfg.enabled || !g_cfg.aoEnabled || !m_aoPs || m_mode != 2 || !m_depthTex || !m_stateBlock || dev != m_dev ||
      m_failed || m_aoFrame == g_capture.frameId)
    return;
  const double t0 = nowSeconds();
  IDirect3DSurface9* ds = nullptr;
  dev->GetDepthStencilSurface(&ds);
  m_stateBlock->Capture();
  setDepthStencilRaw(dev, nullptr);  // we sample it
  timerBegin(m_timeAo);
  drawAo(dev);
  timerEnd(m_timeAo);
  setDepthStencilRaw(dev, ds);
  m_stateBlock->Apply();
  if (ds) ds->Release();
  m_timeAo.cpuMsSum += (nowSeconds() - t0) * 1000.0;
  ++m_timeAo.cpuSamples;
}

// GTAO at half size -> depth-aware blur x, y -> depth-aware upsample multiplied
// into the current render target. Expects the depth unbound; restores the
// render target (the caller restores the rest).
void Renderer::drawAo(IDirect3DDevice9* dev) {
  if (!g_cfg.enabled || !g_cfg.aoEnabled || !m_aoPs || !m_aoBlurPs || !m_aoApplyPs || !m_depthTex || !m_vs ||
      m_aoFrame == g_capture.frameId)
    return;
  const WorldCapture& c = g_capture;
  int order[WorldCapture::kMaxBands];
  if (surfaceBands(order) == 0) return;
  const DepthBand& band = c.bands[order[0]];
  D3DVIEWPORT9 vp = c.viewport;
  if (!c.haveViewport || vp.Width == 0) vp = {0, 0, m_depthW, m_depthH, 0.f, 1.f};

  UINT w = (m_depthW + 1) / 2, h = (m_depthH + 1) / 2;
  if (!m_aoTex[0] || w != m_aoW || h != m_aoH) {
    for (int i = 0; i < 2; ++i) {
      safeRelease(m_aoSurf[i]);
      safeRelease(m_aoTex[i]);
    }
    for (int i = 0; i < 2; ++i) {
      if (FAILED(dev->CreateTexture(w, h, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A16B16G16R16F, D3DPOOL_DEFAULT, &m_aoTex[i],
                                    nullptr)) ||
          FAILED(m_aoTex[i]->GetSurfaceLevel(0, &m_aoSurf[i]))) {
        WA_LOG("renderer: AO targets %ux%u failed, ambient occlusion off", w, h);
        for (int k = 0; k < 2; ++k) {
          safeRelease(m_aoSurf[k]);
          safeRelease(m_aoTex[k]);
        }
        safeRelease(m_aoPs);
        return;
      }
    }
    m_aoW = w;
    m_aoH = h;
    WA_LOG("renderer: AO targets %ux%u", w, h);
  }
  m_aoFrame = c.frameId;

  IDirect3DSurface9* rt = nullptr;
  if (FAILED(dev->GetRenderTarget(0, &rt)) || !rt) return;

  const float radius = g_cfg.aoRadius > 0.1f ? g_cfg.aoRadius : 0.1f;
  const float fadeEnd = g_cfg.aoDistance > 10.f ? g_cfg.aoDistance : 10.f;
  const float consts[7][4] = {
      {band.minZ, band.maxZ, band.proj._33, band.proj._43},
      {band.proj._11, band.proj._22, band.proj._31, band.proj._32},
      {float(m_depthW), float(m_depthH), 1.f / float(m_depthW), 1.f / float(m_depthH)},
      {float(vp.X), float(vp.Y), float(vp.Width), float(vp.Height)},
      {radius, 0.6f, clampf(g_cfg.aoPower, 0.25f, 4.f), clampf(g_cfg.aoMaxPixels, 16.f, 1024.f)},
      {fadeEnd * 0.6f, fadeEnd, 0.f, 0.f},
      {m_viewRot._31, m_viewRot._32, m_viewRot._33, 0.f},  // world up in view space (row 3: view = world x M)
  };
  const float tol = clampf(g_cfg.aoBlurDepth, 0.005f, 0.5f);

  dev->SetVertexShader(m_vs);
  dev->SetFVF(D3DFVF_XYZ);
  dev->SetRenderState(D3DRS_ZENABLE, FALSE);
  dev->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
  dev->SetRenderState(D3DRS_STENCILENABLE, FALSE);
  dev->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
  dev->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
  dev->SetRenderState(D3DRS_FOGENABLE, FALSE);
  dev->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
  dev->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
  dev->SetRenderState(D3DRS_CLIPPLANEENABLE, 0);
  dev->SetRenderState(D3DRS_SRGBWRITEENABLE, FALSE);
  dev->SetRenderState(D3DRS_FILLMODE, D3DFILL_SOLID);
  dev->SetRenderState(D3DRS_COLORWRITEENABLE, 0xF);
  for (DWORD s = 0; s < 2; ++s) {
    dev->SetSamplerState(s, D3DSAMP_MINFILTER, D3DTEXF_POINT);
    dev->SetSamplerState(s, D3DSAMP_MAGFILTER, D3DTEXF_POINT);
    dev->SetSamplerState(s, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
    dev->SetSamplerState(s, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
    dev->SetSamplerState(s, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
    dev->SetSamplerState(s, D3DSAMP_SRGBTEXTURE, FALSE);
  }
  const float quad[4][3] = {{-1.f, -1.f, 0.f}, {-1.f, 1.f, 0.f}, {1.f, -1.f, 0.f}, {1.f, 1.f, 0.f}};
  D3DVIEWPORT9 hvp = {0, 0, w, h, 0.f, 1.f};
  const float halfPixelHalf[4] = {-1.f / float(w), 1.f / float(h), 0.f, 0.f};

  // 1: GTAO
  dev->SetRenderTarget(0, m_aoSurf[0]);
  dev->SetViewport(&hvp);
  dev->SetVertexShaderConstantF(0, halfPixelHalf, 1);
  dev->SetPixelShader(m_aoPs);
  dev->SetPixelShaderConstantF(0, &consts[0][0], 7);
  dev->SetTexture(0, m_depthTex);
  dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, quad, sizeof quad[0]);

  // 2, 3: blur x into [1], y back into [0]
  dev->SetPixelShader(m_aoBlurPs);
  for (int pass = 0; pass < 2; ++pass) {
    const float bc[2][4] = {
        {pass == 0 ? 1.f / float(w) : 0.f, pass == 0 ? 0.f : 1.f / float(h), 1.f / float(w), 1.f / float(h)},
        {tol, 0.f, 0.f, 0.f},
    };
    dev->SetRenderTarget(0, m_aoSurf[pass == 0 ? 1 : 0]);
    dev->SetPixelShaderConstantF(0, &bc[0][0], 2);
    dev->SetTexture(0, m_aoTex[pass == 0 ? 0 : 1]);
    dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, quad, sizeof quad[0]);
  }

  // 4: upsample + GI, written over the scene from a copy of it (debug view 7:
  // the AO alone, 8: the GI gain). Without a copy: AO multiplied in by blending.
  const int dbg = g_cfg.debugView == 7 ? 1 : (g_cfg.debugView == 8 ? 2 : 0);
  bool haveScene = false;
  {
    D3DSURFACE_DESC rd{};
    rt->GetDesc(&rd);
    if (!m_aoSceneTex || rd.Width != m_aoSceneW || rd.Height != m_aoSceneH) {
      safeRelease(m_aoSceneSurf);
      safeRelease(m_aoSceneTex);
      m_aoSceneW = m_aoSceneH = 0;
      if (SUCCEEDED(dev->CreateTexture(rd.Width, rd.Height, 1, D3DUSAGE_RENDERTARGET, rd.Format, D3DPOOL_DEFAULT,
                                       &m_aoSceneTex, nullptr)) &&
          SUCCEEDED(m_aoSceneTex->GetSurfaceLevel(0, &m_aoSceneSurf))) {
        m_aoSceneW = rd.Width;
        m_aoSceneH = rd.Height;
      } else {
        WA_LOG("renderer: GI scene copy %ux%u failed, AO only", rd.Width, rd.Height);
        safeRelease(m_aoSceneSurf);
        safeRelease(m_aoSceneTex);
      }
    }
    if (m_aoSceneSurf && SUCCEEDED(dev->StretchRect(rt, nullptr, m_aoSceneSurf, nullptr, D3DTEXF_NONE)))
      haveScene = true;
  }
  dev->SetRenderTarget(0, rt);
  dev->SetViewport(&vp);
  const float halfPixel[4] = {-1.f / float(vp.Width), 1.f / float(vp.Height), 0.f, 0.f};
  dev->SetVertexShaderConstantF(0, halfPixel, 1);

  // light colours of this frame: the game's ambient (sky) and sun (ground bounce)
  const D3DCOLORVALUE amb = c.haveSun ? c.sunAmbient : D3DCOLORVALUE{0.35f, 0.35f, 0.4f, 1.f};
  const D3DCOLORVALUE sun = c.haveSun ? c.sunDiffuse : D3DCOLORVALUE{0.6f, 0.55f, 0.5f, 1.f};
  const float* L = m_lightInit ? m_lightDir : m_sunDir;
  const float sunUp = clampf(L[2], 0.f, 1.f) * m_outdoor;
  const float sky = clampf(g_cfg.giSky, 0.f, 4.f), ga = clampf(g_cfg.giGroundAlbedo, 0.f, 1.f);
  const float ac[9][4] = {
      {consts[0][0], consts[0][1], consts[0][2], consts[0][3]},
      {0.f, 0.f, 0.f, 0.f},
      {consts[2][0], consts[2][1], consts[2][2], consts[2][3]},
      {0.f, 0.f, 0.f, 0.f},
      {1.f / float(w), 1.f / float(h), dbg == 1 ? 1.f : clampf(g_cfg.aoStrength, 0.f, 1.f), tol},
      {amb.r * sky, amb.g * sky, amb.b * sky, 0.f},
      {sun.r * sunUp * ga + amb.r * 0.3f, sun.g * sunUp * ga + amb.g * 0.3f, sun.b * sunUp * ga + amb.b * 0.3f, 0.f},
      {amb.r, amb.g, amb.b, 0.f},
      {g_cfg.giMultiBounce ? 1.f : 0.f, clampf(g_cfg.giAmbient, 0.f, 2.f), float(dbg), haveScene ? 1.f : 0.f},
  };
  dev->SetPixelShader(m_aoApplyPs);
  dev->SetPixelShaderConstantF(0, &ac[0][0], 9);
  dev->SetTexture(0, m_depthTex);
  dev->SetTexture(1, m_aoTex[0]);
  dev->SetTexture(2, haveScene ? m_aoSceneTex : nullptr);
  dev->SetSamplerState(2, D3DSAMP_MINFILTER, D3DTEXF_POINT);
  dev->SetSamplerState(2, D3DSAMP_MAGFILTER, D3DTEXF_POINT);
  dev->SetSamplerState(2, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
  dev->SetSamplerState(2, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
  dev->SetSamplerState(2, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
  dev->SetSamplerState(2, D3DSAMP_SRGBTEXTURE, FALSE);
  dev->SetRenderState(D3DRS_COLORWRITEENABLE, D3DCOLORWRITEENABLE_RED | D3DCOLORWRITEENABLE_GREEN |
                                                  D3DCOLORWRITEENABLE_BLUE);
  if (!haveScene && dbg == 0) {
    dev->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
    dev->SetRenderState(D3DRS_SEPARATEALPHABLENDENABLE, FALSE);
    dev->SetRenderState(D3DRS_BLENDOP, D3DBLENDOP_ADD);
    dev->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_ZERO);
    dev->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_SRCCOLOR);
  }
  dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, quad, sizeof quad[0]);
  dev->SetTexture(2, nullptr);
  dev->SetTexture(1, nullptr);
  rt->Release();

  static bool s_logged = false;
  if (!s_logged) {
    s_logged = true;
    WA_LOG("renderer: first AO drawn (%s)", m_mode == 2 ? "swap mode" : "resolve mode");
  }
}

// The mask target (full size, A8R8G8B8): red = water surfaces, green = name
// text. Created with the scene copy, cleared at its first use in a frame.
bool Renderer::beginMask(IDirect3DDevice9* dev, IDirect3DSurface9* rt) {
  D3DSURFACE_DESC desc{};
  rt->GetDesc(&desc);
  if (!m_maskTex || desc.Width != m_maskW || desc.Height != m_maskH) {
    safeRelease(m_maskSurf);
    safeRelease(m_maskTex);
    safeRelease(m_sceneSurf);
    safeRelease(m_sceneTex);
    if (FAILED(dev->CreateTexture(desc.Width, desc.Height, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8,
                                  D3DPOOL_DEFAULT, &m_maskTex, nullptr)) ||
        FAILED(m_maskTex->GetSurfaceLevel(0, &m_maskSurf)) ||
        FAILED(dev->CreateTexture(desc.Width, desc.Height, 1, D3DUSAGE_RENDERTARGET, desc.Format, D3DPOOL_DEFAULT,
                                  &m_sceneTex, nullptr)) ||
        FAILED(m_sceneTex->GetSurfaceLevel(0, &m_sceneSurf))) {
      WA_LOG("renderer: mask targets %ux%u failed", desc.Width, desc.Height);
      safeRelease(m_maskSurf);
      safeRelease(m_maskTex);
      safeRelease(m_sceneSurf);
      safeRelease(m_sceneTex);
      m_maskW = m_maskH = 0;
      return false;
    }
    m_maskW = desc.Width;
    m_maskH = desc.Height;
    m_maskFrame = ~0u;
    WA_LOG("renderer: mask %ux%u", desc.Width, desc.Height);
  }
  return true;
}

// Draws the game's draw call again into the mask with our pixel shader, then
// puts back what it touched. Depth test against what the draw just wrote.
void Renderer::replayIntoMask(IDirect3DDevice9* dev, IDirect3DSurface9* rt, IDirect3DPixelShader9* ps, bool text,
                              D3DPRIMITIVETYPE t, INT base, UINT minIdx, UINT nv, UINT start, UINT prims) {
  D3DVIEWPORT9 vp;
  dev->GetViewport(&vp);
  IDirect3DPixelShader9* oldPs = nullptr;
  dev->GetPixelShader(&oldPs);
  DWORD blend, zwrite, atest, fog, cwrite, srgb, src, dst, bop, sep;
  dev->GetRenderState(D3DRS_ALPHABLENDENABLE, &blend);
  dev->GetRenderState(D3DRS_ZWRITEENABLE, &zwrite);
  dev->GetRenderState(D3DRS_ALPHATESTENABLE, &atest);
  dev->GetRenderState(D3DRS_FOGENABLE, &fog);
  dev->GetRenderState(D3DRS_COLORWRITEENABLE, &cwrite);
  dev->GetRenderState(D3DRS_SRGBWRITEENABLE, &srgb);
  dev->GetRenderState(D3DRS_SRCBLEND, &src);
  dev->GetRenderState(D3DRS_DESTBLEND, &dst);
  dev->GetRenderState(D3DRS_BLENDOP, &bop);
  dev->GetRenderState(D3DRS_SEPARATEALPHABLENDENABLE, &sep);

  dev->SetRenderTarget(0, m_maskSurf);  // resets the viewport
  if (m_maskFrame != g_capture.frameId) {
    m_maskFrame = g_capture.frameId;
    D3DVIEWPORT9 full = {0, 0, m_maskW, m_maskH, 0.f, 1.f};
    dev->SetViewport(&full);
    dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0, 1.f, 0);
  }
  dev->SetViewport(&vp);
  dev->SetPixelShader(ps);
  dev->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
  dev->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
  dev->SetRenderState(D3DRS_FOGENABLE, FALSE);
  dev->SetRenderState(D3DRS_SRGBWRITEENABLE, FALSE);
  dev->SetRenderState(D3DRS_SEPARATEALPHABLENDENABLE, FALSE);
  if (text) {
    dev->SetRenderState(D3DRS_COLORWRITEENABLE, D3DCOLORWRITEENABLE_GREEN);
    dev->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
    dev->SetRenderState(D3DRS_BLENDOP, D3DBLENDOP_ADD);
    dev->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_ONE);
    dev->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
  } else {
    dev->SetRenderState(D3DRS_COLORWRITEENABLE, D3DCOLORWRITEENABLE_RED);
    dev->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
  }
  dev->DrawIndexedPrimitive(t, base, minIdx, nv, start, prims);

  dev->SetRenderTarget(0, rt);
  dev->SetViewport(&vp);
  dev->SetPixelShader(oldPs);
  dev->SetRenderState(D3DRS_ALPHABLENDENABLE, blend);
  dev->SetRenderState(D3DRS_ZWRITEENABLE, zwrite);
  dev->SetRenderState(D3DRS_ALPHATESTENABLE, atest);
  dev->SetRenderState(D3DRS_FOGENABLE, fog);
  dev->SetRenderState(D3DRS_COLORWRITEENABLE, cwrite);
  dev->SetRenderState(D3DRS_SRGBWRITEENABLE, srgb);
  dev->SetRenderState(D3DRS_SRCBLEND, src);
  dev->SetRenderState(D3DRS_DESTBLEND, dst);
  dev->SetRenderState(D3DRS_BLENDOP, bop);
  dev->SetRenderState(D3DRS_SEPARATEALPHABLENDENABLE, sep);
  if (oldPs) oldPs->Release();
}

void Renderer::drawWaterMask(IDirect3DDevice9* dev, D3DPRIMITIVETYPE t, INT base, UINT minIdx, UINT nv,
                             UINT start, UINT prims) {
  // The water mask now comes from the depth (bed vs surface, see water_ps):
  // redrawing every water chunk into a mask meant two render target switches
  // per chunk (461 chunks on an open sea) and cost tens of frames per second.
  return;
  if (!g_cfg.enabled || !g_cfg.waterEnabled || !m_maskPs || m_failed || dev != m_dev) return;
  IDirect3DSurface9* rt = nullptr;
  if (FAILED(dev->GetRenderTarget(0, &rt)) || !rt) return;
  if (beginMask(dev, rt)) replayIntoMask(dev, rt, m_maskPs, false, t, base, minIdx, nv, start, prims);
  rt->Release();
}

void Renderer::drawTextMask(IDirect3DDevice9* dev, D3DPRIMITIVETYPE t, INT base, UINT minIdx, UINT nv,
                            UINT start, UINT prims) {
  if (!g_cfg.enabled || !g_cfg.fogEnabled || !m_textMaskPs || m_failed || dev != m_dev) return;
  IDirect3DSurface9* rt = nullptr;
  if (FAILED(dev->GetRenderTarget(0, &rt)) || !rt) return;
  if (beginMask(dev, rt)) replayIntoMask(dev, rt, m_textMaskPs, true, t, base, minIdx, nv, start, prims);
  rt->Release();
}

// Mid-frame: the camera of this frame so far, our state around the passes,
// the depth unbound (we sample it).
void Renderer::midFramePasses(IDirect3DDevice9* dev, int passes) {
  if (!g_cfg.enabled || !g_cfg.fogEnabled || !m_fogPs || !m_vs || m_mode != 2 || !m_depthTex || !m_stateBlock ||
      dev != m_dev || m_failed)
    return;
  // the world viewport is often set once before RenderWorld: take the current one (as render() does)
  WorldCapture& c = g_capture;
  if (!c.haveViewport && SUCCEEDED(dev->GetViewport(&c.viewport))) c.haveViewport = true;
  if (!c.haveRotation) rotationSoFar();
  if (!c.haveViewport || c.bandCount == 0 || !computeCamera()) {
    if (frameLogActiveNow()) WA_LOG("mid-frame passes %d skipped (viewport %d, bands %d, rotation %d)", passes, c.haveViewport, c.bandCount, c.haveRotation);
    return;
  }
  IDirect3DSurface9* ds = nullptr;
  dev->GetDepthStencilSurface(&ds);
  m_stateBlock->Capture();
  setDepthStencilRaw(dev, nullptr);
  drawFog(dev, passes);
  setDepthStencilRaw(dev, ds);
  m_stateBlock->Apply();
  if (ds) ds->Release();
}

void Renderer::onWaterDone(IDirect3DDevice9* dev) {
  if (m_waterPassFrame == g_capture.frameId) return;
  const double t0 = nowSeconds();
  timerBegin(m_timeWater);
  midFramePasses(dev, kPassWater);
  restoreDepthAfterWater(dev);
  timerEnd(m_timeWater);
  m_timeWater.cpuMsSum += (nowSeconds() - t0) * 1000.0;
  ++m_timeWater.cpuSamples;
}

void Renderer::probeDepth(IDirect3DDevice9* dev, IDirect3DTexture9* r32f, const char* name) {
  if (!r32f) {
    WA_LOG("depth probe %s: no texture", name);
    return;
  }
  IDirect3DSurface9* src = nullptr;
  IDirect3DSurface9* sys = nullptr;
  D3DSURFACE_DESC d{};
  if (FAILED(r32f->GetSurfaceLevel(0, &src)) || !src) return;
  src->GetDesc(&d);
  if (SUCCEEDED(dev->CreateOffscreenPlainSurface(d.Width, d.Height, d.Format, D3DPOOL_SYSTEMMEM, &sys, nullptr)) &&
      SUCCEEDED(dev->GetRenderTargetData(src, sys))) {
    D3DLOCKED_RECT lr;
    if (SUCCEEDED(sys->LockRect(&lr, nullptr, D3DLOCK_READONLY))) {
      const float pts[5][2] = {{0.5f, 0.5f}, {0.5f, 0.8f}, {0.25f, 0.65f}, {0.75f, 0.65f}, {0.5f, 0.2f}};
      float v[5];
      for (int i = 0; i < 5; ++i) {
        UINT x = UINT(pts[i][0] * (d.Width - 1)), y = UINT(pts[i][1] * (d.Height - 1));
        v[i] = *reinterpret_cast<const float*>(static_cast<const char*>(lr.pBits) + y * lr.Pitch + x * 4);
      }
      sys->UnlockRect();
      WA_LOG("depth probe %s: centre %.6f, low %.6f, left %.6f, right %.6f, top %.6f", name, v[0], v[1], v[2], v[3],
             v[4]);
    }
  } else {
    WA_LOG("depth probe %s: read back failed", name);
  }
  if (sys) sys->Release();
  src->Release();
}

bool Renderer::copyDepth(IDirect3DDevice9* dev, IDirect3DTexture9*& tex, IDirect3DSurface9*& surf) {
  if (!tex) {
    if (FAILED(dev->CreateTexture(m_depthW, m_depthH, 1, D3DUSAGE_RENDERTARGET, D3DFMT_R32F, D3DPOOL_DEFAULT, &tex,
                                  nullptr)) ||
        FAILED(tex->GetSurfaceLevel(0, &surf))) {
      safeRelease(surf);
      safeRelease(tex);
      return false;
    }
  }
  dev->SetRenderTarget(0, surf);
  D3DVIEWPORT9 vp = {0, 0, m_depthW, m_depthH, 0.f, 1.f};
  dev->SetViewport(&vp);
  const float halfPixel[4] = {-1.f / float(m_depthW), 1.f / float(m_depthH), 0.f, 0.f};
  const float copyC[4] = {1.f / float(m_depthW), 1.f / float(m_depthH), 0.f, 0.f};
  dev->SetVertexShader(m_vs);
  dev->SetPixelShader(m_copyPs);
  dev->SetVertexShaderConstantF(0, halfPixel, 1);
  dev->SetPixelShaderConstantF(0, copyC, 1);
  dev->SetFVF(D3DFVF_XYZ);
  dev->SetTexture(0, m_depthTex);
  dev->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_POINT);
  dev->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_POINT);
  dev->SetSamplerState(0, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
  dev->SetRenderState(D3DRS_ZENABLE, FALSE);
  dev->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
  dev->SetRenderState(D3DRS_STENCILENABLE, FALSE);
  dev->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
  dev->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
  dev->SetRenderState(D3DRS_FOGENABLE, FALSE);
  dev->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
  dev->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
  dev->SetRenderState(D3DRS_COLORWRITEENABLE, 0xF);
  dev->SetRenderState(D3DRS_SRGBWRITEENABLE, FALSE);
  const float quad[4][3] = {{-1.f, -1.f, 0.f}, {-1.f, 1.f, 0.f}, {1.f, -1.f, 0.f}, {1.f, 1.f, 0.f}};
  dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, quad, sizeof quad[0]);
  return true;
}

// The water surfaces were made to write depth (our passes measure to the
// surface, not the bed). Keep that depth for the fog, then put the depth the
// game had before its water back, so names and particles drawn later
// depth-test as the game intends (the water hid parts of them).
void Renderer::restoreDepthAfterWater(IDirect3DDevice9* dev) {
  if (!m_restorePs || !m_copyPs || !m_vs || m_mode != 2 || !m_depthTex || !m_stateBlock || dev != m_dev ||
      m_failed || m_bedFrame != g_capture.frameId || !m_bedTex || m_waterPassFrame != g_capture.frameId)
    return;  // (without the water pass done, the end-of-frame one still needs the water depth)
  IDirect3DSurface9* rt = nullptr;
  if (FAILED(dev->GetRenderTarget(0, &rt)) || !rt) return;
  IDirect3DSurface9* ds = nullptr;
  dev->GetDepthStencilSurface(&ds);
  m_stateBlock->Capture();

  // 1: the depth with the water surfaces, for the fog at the end of the frame
  setDepthStencilRaw(dev, nullptr);
  if (copyDepth(dev, m_surfTex, m_surfSurf)) m_surfFrame = g_capture.frameId;

  // 2: the bed depth back into the depth buffer (depth only)
  dev->SetRenderTarget(0, rt);
  setDepthStencilRaw(dev, m_depthSurf);
  D3DVIEWPORT9 vp = {0, 0, m_depthW, m_depthH, 0.f, 1.f};
  dev->SetViewport(&vp);
  const float copyC[4] = {1.f / float(m_depthW), 1.f / float(m_depthH), 0.f, 0.f};
  dev->SetPixelShader(m_restorePs);
  dev->SetPixelShaderConstantF(0, copyC, 1);
  dev->SetTexture(0, m_bedTex);
  dev->SetRenderState(D3DRS_ZENABLE, TRUE);
  dev->SetRenderState(D3DRS_ZFUNC, D3DCMP_ALWAYS);
  dev->SetRenderState(D3DRS_ZWRITEENABLE, TRUE);
  dev->SetRenderState(D3DRS_COLORWRITEENABLE, 0);
  const float quad[4][3] = {{-1.f, -1.f, 0.f}, {-1.f, 1.f, 0.f}, {1.f, -1.f, 0.f}, {1.f, 1.f, 0.f}};
  dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, quad, sizeof quad[0]);

  setDepthStencilRaw(dev, ds);
  m_stateBlock->Apply();
  if (ds) ds->Release();
  rt->Release();
  if (frameLogActiveNow()) {
    WA_LOG("water done: depth with water kept for the fog, bed depth restored");
  }
}

void Renderer::drawRays(IDirect3DDevice9* dev) {
  m_raysValid = false;
  if (!g_cfg.raysEnabled || g_cfg.raysIntensity <= 0.f || !m_raysPs) return;
  if (!sunOnScreen(m_sunUv, m_raysFade)) return;

  UINT w = (m_depthW + 3) / 4, h = (m_depthH + 3) / 4;
  if (!m_raysTex || w != m_raysW || h != m_raysH) {
    safeRelease(m_raysSurf);
    safeRelease(m_raysTex);
    if (FAILED(dev->CreateTexture(w, h, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &m_raysTex,
                                  nullptr)) ||
        FAILED(m_raysTex->GetSurfaceLevel(0, &m_raysSurf))) {
      WA_LOG("renderer: god rays target %ux%u failed", w, h);
      safeRelease(m_raysTex);
      return;
    }
    m_raysW = w;
    m_raysH = h;
    WA_LOG("renderer: god rays target %ux%u", w, h);
  }

  // first depth value that counts as sky: just past the farthest surface band
  const WorldCapture& c = g_capture;
  int order[WorldCapture::kMaxBands];
  int n = surfaceBands(order);
  float skyMin = 0.f;
  for (int i = 0; i < n; ++i)
    if (c.bands[order[i]].maxZ > skyMin) skyMin = c.bands[order[i]].maxZ;
  skyMin += 0.002f;

  const float decay = clampf(g_cfg.raysDecay, 0.8f, 0.999f);
  float norm = (1.f - std::pow(decay, 48.f)) / (1.f - decay);  // sum of the weights
  const D3DVIEWPORT9& vpw = g_capture.viewport;
  const float cosAngle = std::cos(clampf(g_cfg.raysAngle, 2.f, 120.f) * 3.14159265f / 180.f);
  const float consts[7][4] = {
      {m_sunUv[0], m_sunUv[1], clampf(g_cfg.raysLength, 0.f, 1.f), decay},
      {1.f / float(w), 1.f / float(h), 0.8f, cosAngle},  // march at most 0.8 of the screen
      {skyMin, 1.f / (norm * 0.35f), 0.f, 0.f},          // ~1 looking at the sun through open sky
      {m_sunView[0], m_sunView[1], m_sunView[2], 0.f},
      {m_mainProj[0], m_mainProj[1], m_mainProj[2], m_mainProj[3]},
      {float(vpw.X), float(vpw.Y), float(vpw.Width), float(vpw.Height)},
      {1.f / float(m_depthW), 1.f / float(m_depthH), 0.f, 0.f},
  };

  IDirect3DSurface9* gameRt = nullptr;
  if (FAILED(dev->GetRenderTarget(0, &gameRt)) || !gameRt) return;
  dev->SetRenderTarget(0, m_raysSurf);
  D3DVIEWPORT9 rvp = {0, 0, w, h, 0.f, 1.f};
  dev->SetViewport(&rvp);
  const float halfPixel[4] = {-1.f / float(w), 1.f / float(h), 0.f, 0.f};
  dev->SetVertexShader(m_vs);
  dev->SetPixelShader(m_raysPs);
  dev->SetVertexShaderConstantF(0, halfPixel, 1);
  dev->SetPixelShaderConstantF(0, &consts[0][0], 7);
  dev->SetFVF(D3DFVF_XYZ);
  dev->SetTexture(0, m_depthTex);
  dev->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_POINT);
  dev->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_POINT);
  dev->SetSamplerState(0, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
  dev->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
  dev->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
  dev->SetRenderState(D3DRS_ZENABLE, FALSE);
  dev->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
  dev->SetRenderState(D3DRS_STENCILENABLE, FALSE);
  dev->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
  dev->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
  dev->SetRenderState(D3DRS_FOGENABLE, FALSE);
  dev->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
  dev->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
  dev->SetRenderState(D3DRS_SRGBWRITEENABLE, FALSE);
  dev->SetRenderState(D3DRS_COLORWRITEENABLE, 0xF);
  const float quad[4][3] = {{-1.f, -1.f, 0.f}, {-1.f, 1.f, 0.f}, {1.f, -1.f, 0.f}, {1.f, 1.f, 0.f}};
  dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, quad, sizeof quad[0]);
  dev->SetRenderTarget(0, gameRt);
  gameRt->Release();
  m_raysValid = true;
}

void Renderer::drawFog(IDirect3DDevice9* dev, int passes) {
  const WorldCapture& c = g_capture;
  const D3DVIEWPORT9& vp = c.viewport;

  float consts[25][4] = {};
  // inverse view rotation = transpose of the rotation part
  for (int r = 0; r < 3; ++r)
    for (int k = 0; k < 3; ++k) consts[r][k] = m_viewRot.m[k][r];
  consts[3][0] = m_camPos[0];
  consts[3][1] = m_camPos[1];
  consts[3][2] = m_camPos[2];
  consts[3][3] = float(m_time);
  consts[4][0] = float(vp.X);
  consts[4][1] = float(vp.Y);
  consts[4][2] = float(vp.Width);
  consts[4][3] = float(vp.Height);
  consts[5][0] = float(m_depthW);
  consts[5][1] = float(m_depthH);
  consts[5][2] = 1.f / float(m_depthW);
  consts[5][3] = 1.f / float(m_depthH);
  consts[6][0] = float(g_cfg.debugView);
  consts[6][2] = clampf(g_cfg.fogBelowBase, 0.f, 200.f);
  consts[7][0] = g_cfg.fogDensity;
  consts[7][1] = g_cfg.fogFalloff;
  consts[7][2] = m_fogBase + g_cfg.fogHeightOffset;
  consts[7][3] = g_cfg.fogStartDistance;
  // indoors the fog fades out with the cap on its opacity
  const float presence = g_cfg.indoorAmount + (1.f - clampf(g_cfg.indoorAmount, 0.f, 1.f)) * m_outdoor;
  consts[8][0] = clampf(g_cfg.fogMaxOpacity, 0.f, 1.f) * presence;
  consts[8][1] = g_cfg.fogMaxDistance;
  consts[8][2] = g_cfg.fogMaxDistance * clampf(g_cfg.fogSkyAmount, 0.f, 1.f);
  consts[8][3] = clampf(g_cfg.fogSunG, 0.f, 0.95f);

  D3DCOLOR fc = g_cfg.fogColorOverride ? g_cfg.fogColorOverride : c.fogColor;
  consts[9][0] = float((fc >> 16) & 0xFF) / 255.f * g_cfg.fogBrightness;
  consts[9][1] = float((fc >> 8) & 0xFF) / 255.f * g_cfg.fogBrightness;
  consts[9][2] = float(fc & 0xFF) / 255.f * g_cfg.fogBrightness;

  // day / night from the game's light: its brightest channel is ~1.0 by day
  // and ~0.4 in moonlight; at night rays and the sun glow keep nightAmount
  const float lightMax = std::max(m_sunColor[0], std::max(m_sunColor[1], m_sunColor[2]));
  const float dayness = smoothstepf(0.45f, 0.85f, lightMax);
  const float sunStrength = clampf(g_cfg.sunNightAmount, 0.f, 1.f) + (1.f - clampf(g_cfg.sunNightAmount, 0.f, 1.f)) * dayness;
  if (m_raysValid) {
    float k = g_cfg.raysIntensity * m_raysFade * m_outdoor * sunStrength;
    consts[20][0] = m_sunColor[0] * k;
    consts[20][1] = m_sunColor[1] * k;
    consts[20][2] = m_sunColor[2] * k;
    consts[20][3] = 1.f;
  }
  consts[21][0] = m_sunUv[0];
  consts[21][1] = m_sunUv[1];
  consts[21][2] = float(m_depthW) / float(m_depthH);
  consts[21][3] = m_raysValid ? 1.f : 0.f;

  // the noise texture holds 8 lattice cells per repeat: one cell = one patch of noiseScale yards
  {
    float scale = g_cfg.fogNoiseScale > 1.f ? g_cfg.fogNoiseScale : 1.f;
    consts[22][0] = 1.f / (scale * 8.f);
    consts[22][1] = g_cfg.fogNoiseFlatten > 0.1f ? g_cfg.fogNoiseFlatten : 0.1f;
    consts[22][2] = m_noiseTex ? clampf(g_cfg.fogNoiseAmount, 0.f, 1.f) : 0.f;
    consts[22][3] = clampf(g_cfg.fogNoiseDetail, 0.f, 1.f);
    consts[23][0] = m_noiseOffset[0];
    consts[23][1] = m_noiseOffset[1];
    consts[23][2] = float(m_time * 0.01 - 3.0 * std::floor(m_time * 0.01 / 3.0));  // slow churn in z (wraps at 3, see above)
    // contrast 0..1 -> half width of the smoothstep around the mean (0.5 soft .. 0.08 crisp edges)
    // (Amount 0 = no noise at all: no rolling top either, and the shader skips the samples)
    const bool noiseOn = m_noiseTex && g_cfg.fogNoiseAmount > 0.001f;
    m_fogNoise2[0] = 0.5f - 0.42f * clampf(g_cfg.fogNoiseContrast, 0.f, 1.f);
    m_fogNoise2[1] = noiseOn ? clampf(g_cfg.fogNoiseHeight, 0.f, 200.f) : 0.f;
    m_fogNoise2[2] = clampf(g_cfg.fogNoiseDistance, 20.f, 3000.f);
    m_fogNoise2[3] = clampf(g_cfg.fogNoiseHaze, 0.f, 1.f);
    for (int i = 0; i < 4; ++i) consts[24][i] = m_fogNoise2[i];
    // The rolling top multiplies the density by exp(falloff * swing); for a swing
    // spread over -H..H that averages sinh(k)/k (k = falloff * H) > 1, so it
    // thickened the fog overall. Divided out in the shader.
    const float k = clampf(g_cfg.fogFalloff * m_fogNoise2[1], 0.f, 4.f);
    m_fogSwingNorm = k > 1e-4f ? k / std::sinh(k) : 1.f;
  }

  consts[18][0] = g_cfg.fog2Density;
  consts[18][1] = g_cfg.fog2Falloff;
  consts[18][2] = m_fogBase + g_cfg.fog2HeightOffset;
  consts[18][3] = clampf(g_cfg.hazeHorizonSky, 0.f, 1.f) * presence;
  {
    const float nearB = g_cfg.fogBrightness > 0.01f ? g_cfg.fogBrightness : 0.01f;
    const float width = clampf(g_cfg.hazeHorizonWidth, 0.5f, 60.f) * 3.14159265f / 180.f;
    consts[19][0] = (g_cfg.hazeHorizonBrightness > 0.f ? g_cfg.hazeHorizonBrightness : 0.f) / nearB;
    consts[19][1] = 1.f / std::sin(width);
    consts[19][2] = clampf(g_cfg.hazeDesaturate, 0.f, 1.f);
    consts[19][3] = g_cfg.hazeDistance > 10.f ? g_cfg.hazeDistance : (g_cfg.fogMaxDistance > 10.f ? g_cfg.fogMaxDistance : 10.f);
  }

  consts[10][0] = m_sunDir[0];
  consts[10][1] = m_sunDir[1];
  consts[10][2] = m_sunDir[2];
  consts[10][3] = g_cfg.fogSunScatter * sunStrength;
  consts[11][0] = m_sunColor[0];
  consts[11][1] = m_sunColor[1];
  consts[11][2] = m_sunColor[2];
  consts[11][3] = smoothstepf(-0.05f, 0.15f, m_sunDir[2]);  // sun below the horizon: no glow

  int order[WorldCapture::kMaxBands];
  int n = surfaceBands(order);
  if (n == 0) return;
  if (n > 3) n = 3;  // the shader decodes three bands
  consts[6][1] = float(n);
  for (int i = 0; i < n; ++i) {
    const DepthBand& band = c.bands[order[i]];
    consts[12 + i * 2][0] = band.minZ;
    consts[12 + i * 2][1] = band.maxZ;
    consts[12 + i * 2][2] = band.proj._33;
    consts[12 + i * 2][3] = band.proj._43;
    consts[13 + i * 2][0] = band.proj._11;
    consts[13 + i * 2][1] = band.proj._22;
    consts[13 + i * 2][2] = band.proj._31;
    consts[13 + i * 2][3] = band.proj._32;
  }

  const float halfPixel[4] = {-1.f / float(vp.Width), 1.f / float(vp.Height), 0.f, 0.f};

  dev->SetViewport(&vp);
  dev->SetVertexShader(m_vs);
  dev->SetPixelShader(m_fogPs);
  dev->SetVertexShaderConstantF(0, halfPixel, 1);
  dev->SetPixelShaderConstantF(0, &consts[0][0], 25);
  // c36: horizon band on far water; c37: water haze extras (c36 again after the
  // shadow pass, whose c30..c36 overlap it)
  const float hazeGd = g_cfg.hazeGroundDistance > 50.f ? g_cfg.hazeGroundDistance : 50.f;
  const float extra[2][4] = {
      {clampf(g_cfg.hazeHorizonGround, 0.f, 1.f), 1.f / hazeGd, g_cfg.raysMaxBrightness > 0.01f ? g_cfg.raysMaxBrightness : 0.01f, 0.f},
      {clampf(g_cfg.waterDeepFade, 0.f, 1.f), clampf(g_cfg.waterReflectionBrightness, 0.f, 3.f), 0.f, 0.f},
  };
  dev->SetPixelShaderConstantF(36, &extra[0][0], 2);
  dev->SetFVF(D3DFVF_XYZ);

  dev->SetTexture(0, m_depthTex);
  dev->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_POINT);
  dev->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_POINT);
  dev->SetSamplerState(0, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
  dev->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
  dev->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
  dev->SetSamplerState(0, D3DSAMP_SRGBTEXTURE, FALSE);

  dev->SetTexture(2, m_noiseTex);
  dev->SetSamplerState(2, D3DSAMP_MINFILTER, D3DTEXF_LINEAR);
  dev->SetSamplerState(2, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
  dev->SetSamplerState(2, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
  dev->SetSamplerState(2, D3DSAMP_ADDRESSU, D3DTADDRESS_WRAP);
  dev->SetSamplerState(2, D3DSAMP_ADDRESSV, D3DTADDRESS_WRAP);
  dev->SetSamplerState(2, D3DSAMP_ADDRESSW, D3DTADDRESS_WRAP);
  dev->SetSamplerState(2, D3DSAMP_SRGBTEXTURE, FALSE);

  dev->SetTexture(1, m_raysValid ? m_raysTex : nullptr);
  dev->SetSamplerState(1, D3DSAMP_MINFILTER, D3DTEXF_LINEAR);
  dev->SetSamplerState(1, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
  dev->SetSamplerState(1, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
  dev->SetSamplerState(1, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
  dev->SetSamplerState(1, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
  dev->SetSamplerState(1, D3DSAMP_SRGBTEXTURE, FALSE);

  // the mask's green channel (name text) keeps the fog off the names
  const bool haveMask = m_maskFrame == g_capture.frameId && m_maskTex;
  consts[6][3] = haveMask ? 1.f : 0.f;
  dev->SetPixelShaderConstantF(6, &consts[6][0], 1);
  dev->SetTexture(4, haveMask ? m_maskTex : nullptr);
  dev->SetSamplerState(4, D3DSAMP_MINFILTER, D3DTEXF_POINT);
  dev->SetSamplerState(4, D3DSAMP_MAGFILTER, D3DTEXF_POINT);
  dev->SetSamplerState(4, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
  dev->SetSamplerState(4, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
  dev->SetSamplerState(4, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
  dev->SetSamplerState(4, D3DSAMP_SRGBTEXTURE, FALSE);

  // view 6 (water reflection) keeps the normal blending: the fog pass draws nothing then
  const bool debug = g_cfg.debugView != 0 && g_cfg.debugView != 6;
  dev->SetRenderState(D3DRS_ZENABLE, FALSE);
  dev->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
  dev->SetRenderState(D3DRS_STENCILENABLE, FALSE);
  dev->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
  dev->SetRenderState(D3DRS_FOGENABLE, FALSE);
  dev->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
  dev->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
  dev->SetRenderState(D3DRS_CLIPPLANEENABLE, 0);
  dev->SetRenderState(D3DRS_SRGBWRITEENABLE, FALSE);
  dev->SetRenderState(D3DRS_FILLMODE, D3DFILL_SOLID);
  dev->SetRenderState(D3DRS_COLORWRITEENABLE, D3DCOLORWRITEENABLE_RED | D3DCOLORWRITEENABLE_GREEN |
                                                  D3DCOLORWRITEENABLE_BLUE);
  dev->SetRenderState(D3DRS_ALPHABLENDENABLE, debug ? FALSE : TRUE);
  dev->SetRenderState(D3DRS_SEPARATEALPHABLENDENABLE, FALSE);
  dev->SetRenderState(D3DRS_BLENDOP, D3DBLENDOP_ADD);
  dev->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_ONE);
  dev->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);

  const float quad[4][3] = {{-1.f, -1.f, 0.f}, {-1.f, 1.f, 0.f}, {1.f, -1.f, 0.f}, {1.f, 1.f, 0.f}};

  // unit shadows first, multiplied into the scene (before water and fog)
  if ((passes & kPassShadow) && m_shadowRecvFrame != g_capture.frameId) m_shadowRecvFrame = g_capture.frameId;
  else passes &= ~kPassShadow;
  if ((passes & kPassShadow) && !debug && m_shadowPs && m_shadowFrame == g_capture.frameId && m_casterCount > 0) {
    const float vis = m_lightVis * m_outdoor;
    // shadow reach along the light (depth units): a height drop of shadowReach
    // yards is shadowReach / sin(elevation) yards along the light ray
    const float sinElev = m_lToward[2] > 0.2f ? m_lToward[2] : 0.2f;
    const float reach = (g_cfg.shadowReach > 0.5f ? g_cfg.shadowReach : 0.5f) / sinElev / (2.f * m_lDepth);
    const bool scenery = m_sceneryFrame == g_capture.frameId && m_sceneryTex;
    // scenery: the longest shadow, along the light (not a height: as one, 50
    // yards under a 20-degree sun ran 146 yards - no limit at all), never
    // shorter than the units' reach
    const float sceneryReach = std::max(clampf(g_cfg.shadowSceneryReach, 1.f, 500.f) / (2.f * m_lDepth), reach);
    const float sc[7][4] = {
        {m_lRight[0], m_lRight[1], m_lRight[2], 1.f / m_lRange},
        {m_lUp[0], m_lUp[1], m_lUp[2], 0.f},
        {m_lFwd[0], m_lFwd[1], m_lFwd[2], 1.f / (2.f * m_lDepth)},
        {m_lCenter[0], m_lCenter[1], m_lCenter[2], m_lDepth},
        {(g_cfg.shadowBias + 2.f * m_lRange / float(m_shadowSizeCur)) / (2.f * m_lDepth),
         clampf(g_cfg.shadowStrength, 0.f, 1.f), g_cfg.shadowSoftness / float(m_shadowSizeCur), vis},
        {m_lToward[0], m_lToward[1], m_lToward[2], reach},
        {sceneryReach, scenery ? 1.f : 0.f, 0.f, 0.f},
    };
    dev->SetPixelShaderConstantF(30, &sc[0][0], 7);
    // c38 / c39: the near map, where it was drawn this frame
    const bool nearMap = m_nearFrame == g_capture.frameId && m_nearTex;
    const float nc[2][4] = {
        {m_nearOff[0], m_nearOff[1], 1.f / m_nearRange, nearMap ? 1.f : 0.f},
        {nearMap ? (g_cfg.shadowBias + 2.f * m_nearRange / float(m_nearSizeCur)) / (2.f * m_lDepth) : 0.f,
         nearMap ? g_cfg.shadowSoftness / float(m_nearSizeCur) : 0.f, 0.15f, 0.f},
    };
    dev->SetPixelShaderConstantF(38, &nc[0][0], 2);
    if (nearMap) {
      dev->SetTexture(6, m_nearTex);
      dev->SetSamplerState(6, D3DSAMP_MINFILTER, D3DTEXF_POINT);
      dev->SetSamplerState(6, D3DSAMP_MAGFILTER, D3DTEXF_POINT);
      dev->SetSamplerState(6, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
      dev->SetSamplerState(6, D3DSAMP_ADDRESSU, D3DTADDRESS_BORDER);
      dev->SetSamplerState(6, D3DSAMP_ADDRESSV, D3DTADDRESS_BORDER);
      dev->SetSamplerState(6, D3DSAMP_BORDERCOLOR, 0xFFFFFFFF);
      dev->SetSamplerState(6, D3DSAMP_SRGBTEXTURE, FALSE);
    }
    if (scenery) {
      dev->SetTexture(5, m_sceneryTex);
      dev->SetSamplerState(5, D3DSAMP_MINFILTER, D3DTEXF_POINT);
      dev->SetSamplerState(5, D3DSAMP_MAGFILTER, D3DTEXF_POINT);
      dev->SetSamplerState(5, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
      dev->SetSamplerState(5, D3DSAMP_ADDRESSU, D3DTADDRESS_BORDER);
      dev->SetSamplerState(5, D3DSAMP_ADDRESSV, D3DTADDRESS_BORDER);
      dev->SetSamplerState(5, D3DSAMP_BORDERCOLOR, 0xFFFFFFFF);
      dev->SetSamplerState(5, D3DSAMP_SRGBTEXTURE, FALSE);
    }
    dev->SetTexture(7, m_shadowTex);
    dev->SetSamplerState(7, D3DSAMP_MINFILTER, D3DTEXF_POINT);
    dev->SetSamplerState(7, D3DSAMP_MAGFILTER, D3DTEXF_POINT);
    dev->SetSamplerState(7, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
    dev->SetSamplerState(7, D3DSAMP_ADDRESSU, D3DTADDRESS_BORDER);
    dev->SetSamplerState(7, D3DSAMP_ADDRESSV, D3DTADDRESS_BORDER);
    dev->SetSamplerState(7, D3DSAMP_BORDERCOLOR, 0xFFFFFFFF);
    dev->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_ZERO);
    dev->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_SRCCOLOR);
    dev->SetPixelShader(m_shadowPs);
    timerBegin(m_timeShadowRecv);
    dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, quad, sizeof quad[0]);
    timerEnd(m_timeShadowRecv);
    if (nearMap) dev->SetTexture(6, nullptr);
    dev->SetPixelShaderConstantF(36, &extra[0][0], 1);
    dev->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_ONE);
    dev->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
    dev->SetPixelShader(m_fogPs);
    static bool s_logged = false;
    if (!s_logged) {
      s_logged = true;
      WA_LOG("renderer: first unit shadows drawn (%d casters)", m_casterCount);
    }
  }

  // water first (the fog then covers distant reflections), on the mask drawn this frame
  if ((passes & kPassWater) && m_waterPassFrame != g_capture.frameId) m_waterPassFrame = g_capture.frameId;
  else passes &= ~kPassWater;
  bool sceneCopied = false;
  if ((passes & kPassWater) && !debug && m_waterPs && m_waterNormals && m_bedFrame == g_capture.frameId &&
      m_bedTex) {
    IDirect3DSurface9* rt = nullptr;
    if (SUCCEEDED(dev->GetRenderTarget(0, &rt)) && rt) {
      if (beginMask(dev, rt) && m_sceneSurf &&
          SUCCEEDED(dev->StretchRect(rt, nullptr, m_sceneSurf, nullptr, D3DTEXF_NONE)))
        sceneCopied = true;
      rt->Release();
    }
  }
  if (sceneCopied) {
    // two normal map layers scrolling in different directions (texture units, wrapped)
    double s = m_time * g_cfg.waterRippleSpeed;
    auto wrap = [](double v) { return float(v - std::floor(v)); };
    D3DCOLOR deep = g_cfg.waterDeepColor;
    const bool haveBed = m_bedFrame == g_capture.frameId && m_bedTex && g_cfg.waterDepthDensity > 0.f;
    const float* glint = g_cfg.waterGlintSource == 1 || !m_lightInit ? m_sunDir : m_lightDir;
    const float wc[6][4] = {
        {g_cfg.waterHighlightEnabled ? g_cfg.waterHighlight * m_outdoor : 0.f,
         g_cfg.waterShininess > 1.f ? g_cfg.waterShininess : 1.f,
         clampf(g_cfg.waterReflection, 0.f, 1.f), g_cfg.waterRipple},
        {1.f / ((g_cfg.waterRippleSize > 0.1f ? g_cfg.waterRippleSize : 0.1f) * 8.f),
         clampf(g_cfg.waterHighlightRipple, 0.f, 1.f), g_cfg.waterSsrDistance, g_cfg.waterDepthDensity},
        {wrap(s * 0.061), wrap(s * 0.033), wrap(-s * 0.047), wrap(s * 0.071)},
        {float((deep >> 16) & 0xFF) / 255.f, float((deep >> 8) & 0xFF) / 255.f, float(deep & 0xFF) / 255.f,
         haveBed ? 1.f : 0.f},
        {clampf(g_cfg.waterHighlightFresnel, 0.f, 1.f), clampf(g_cfg.waterHighlightFresnelPower, 0.5f, 16.f),
         clampf(g_cfg.waterHighlightGrazingBoost, 0.f, 20.f), clampf(g_cfg.waterReflectivity, 0.f, 0.5f)},
        {glint[0], glint[1], glint[2], smoothstepf(-0.05f, 0.15f, glint[2])},
    };
    dev->SetPixelShaderConstantF(24, &wc[0][0], 6);
    dev->SetTexture(6, m_bedTex);  // also tells water from the rest (bed vs surface depth)
    dev->SetSamplerState(6, D3DSAMP_MINFILTER, D3DTEXF_POINT);
    dev->SetSamplerState(6, D3DSAMP_MAGFILTER, D3DTEXF_POINT);
    dev->SetSamplerState(6, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
    dev->SetSamplerState(6, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
    dev->SetSamplerState(6, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
    dev->SetTexture(5, m_waterNormals);
    dev->SetSamplerState(5, D3DSAMP_MINFILTER, D3DTEXF_ANISOTROPIC);
    dev->SetSamplerState(5, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
    dev->SetSamplerState(5, D3DSAMP_MIPFILTER, D3DTEXF_LINEAR);
    dev->SetSamplerState(5, D3DSAMP_MAXANISOTROPY, 8);
    dev->SetSamplerState(5, D3DSAMP_ADDRESSU, D3DTADDRESS_WRAP);
    dev->SetSamplerState(5, D3DSAMP_ADDRESSV, D3DTADDRESS_WRAP);
    dev->SetSamplerState(5, D3DSAMP_SRGBTEXTURE, FALSE);
    dev->SetTexture(3, m_sceneTex);
    dev->SetTexture(4, m_maskTex);
    for (DWORD st = 3; st <= 4; ++st) {
      dev->SetSamplerState(st, D3DSAMP_MINFILTER, D3DTEXF_LINEAR);
      dev->SetSamplerState(st, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
      dev->SetSamplerState(st, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
      dev->SetSamplerState(st, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
      dev->SetSamplerState(st, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
      dev->SetSamplerState(st, D3DSAMP_SRGBTEXTURE, FALSE);
    }
    dev->SetPixelShader(m_waterPs);
    dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, quad, sizeof quad[0]);
    dev->SetPixelShader(m_fogPs);
    dev->SetTexture(4, haveMask ? m_maskTex : nullptr);
    dev->SetSamplerState(4, D3DSAMP_MINFILTER, D3DTEXF_POINT);
    dev->SetSamplerState(4, D3DSAMP_MAGFILTER, D3DTEXF_POINT);
  }

  if (passes & kPassFog) {
    // The depth with the water surfaces (copied when the water was done) misses
    // the models drawn after it - your character faded out near the camera,
    // Shadow Form: the fog measured to the background behind them and hid them.
    // The shader takes the nearer of that copy and the live depth.
    const bool surf = m_surfFrame == g_capture.frameId && m_surfTex;
    // c24 / c25 again: a water pass in this same call (water not done
    // mid-frame) uploads its own constants to c24..c29
    // the bed depth tells water from land: the horizon band goes on far water only
    const bool bed = m_bedFrame == g_capture.frameId && m_bedTex;
    const float fd[4] = {surf ? 1.f : 0.f, m_fogSwingNorm, bed ? 1.f : 0.f, 0.f};
    dev->SetPixelShaderConstantF(24, m_fogNoise2, 1);
    dev->SetPixelShaderConstantF(25, fd, 1);
    if (bed) {
      dev->SetTexture(6, m_bedTex);
      dev->SetSamplerState(6, D3DSAMP_MINFILTER, D3DTEXF_POINT);
      dev->SetSamplerState(6, D3DSAMP_MAGFILTER, D3DTEXF_POINT);
      dev->SetSamplerState(6, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
      dev->SetSamplerState(6, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
      dev->SetSamplerState(6, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
      dev->SetSamplerState(6, D3DSAMP_SRGBTEXTURE, FALSE);
    }
    if (surf) {
      dev->SetTexture(0, m_surfTex);
      dev->SetTexture(7, m_depthTex);
      dev->SetSamplerState(7, D3DSAMP_MINFILTER, D3DTEXF_POINT);
      dev->SetSamplerState(7, D3DSAMP_MAGFILTER, D3DTEXF_POINT);
      dev->SetSamplerState(7, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
      dev->SetSamplerState(7, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
      dev->SetSamplerState(7, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
      dev->SetSamplerState(7, D3DSAMP_SRGBTEXTURE, FALSE);
    }
    dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, quad, sizeof quad[0]);
    if (surf) dev->SetTexture(7, nullptr);
    if (bed) dev->SetTexture(6, nullptr);
  }
}

void Renderer::render(IDirect3DDevice9* dev) {
  double t = nowSeconds();
  float dt = m_lastTime > 0.0 ? float(t - m_lastTime) : 0.016f;
  if (dt > 0.5f) dt = 0.5f;
  m_lastTime = t;
  m_time = t;

  timerCollect(m_timePasses);
  timerCollect(m_timeAo);
  timerCollect(m_timeWater);
  timerCollect(m_timeCasters);
  timerCollect(m_timeShadowRecv);
  if (g_cfg.timing && t >= m_timingLogAt) {
    TimerRing& p = m_timePasses;
    TimerRing& a = m_timeAo;
    TimerRing& wt = m_timeWater;
    if (p.gpuSamples || p.cpuSamples || a.gpuSamples) {
      const double pg = p.gpuSamples ? p.gpuMsSum / p.gpuSamples : 0.0;
      const double ag = a.gpuSamples ? a.gpuMsSum / a.gpuSamples : 0.0;
      const int frames = p.cpuSamples > 0 ? p.cpuSamples : 1;
      const double wg = wt.gpuSamples ? wt.gpuMsSum / wt.gpuSamples : 0.0;
      WA_LOG("timing: water pass gpu %.3f ms (%d samples), cpu %.3f ms (%d frames with water)", wg, wt.gpuSamples,
             wt.cpuSamples ? wt.cpuMsSum / wt.cpuSamples : 0.0, wt.cpuSamples);
      WA_LOG("timing: gpu %.3f ms/frame = passes %.3f (%d samples) + ao %.3f (%d samples); cpu passes %.3f, ao %.3f "
             "ms/frame; shadow casters %.1f/frame (%s), cpu %.3f ms/frame",
             pg + ag, pg, p.gpuSamples, ag, a.gpuSamples, p.cpuSamples ? p.cpuMsSum / p.cpuSamples : 0.0,
             a.cpuSamples ? a.cpuMsSum / a.cpuSamples : 0.0, double(m_casterTotal) / frames,
             g_cfg.shadowAllModels ? "all models" : "units only", m_casterCpuMs / frames);
      // the shadow map and the receiver run mid-frame, outside the "passes" timer
      const TimerRing& sc = m_timeCasters;
      const TimerRing& sr = m_timeShadowRecv;
      WA_LOG("timing: shadows gpu %.3f ms/frame = map (casters) %.3f (%d samples) + receiver %.3f (%d samples)",
             (sc.gpuSamples ? sc.gpuMsSum / sc.gpuSamples : 0.0) + (sr.gpuSamples ? sr.gpuMsSum / sr.gpuSamples : 0.0),
             sc.gpuSamples ? sc.gpuMsSum / sc.gpuSamples : 0.0, sc.gpuSamples,
             sr.gpuSamples ? sr.gpuMsSum / sr.gpuSamples : 0.0, sr.gpuSamples);
    }
    m_casterTotal = 0;
    m_casterCpuMs = 0.0;
    for (TimerRing* r : {&p, &a, &wt, &m_timeCasters, &m_timeShadowRecv}) {
      r->gpuMsSum = r->cpuMsSum = 0.0;
      r->gpuSamples = r->cpuSamples = 0;
    }
    m_timingLogAt = t + 10.0;
  }

  // All effects off: give the game its own depth buffer back, so it renders
  // exactly as without wowatmos (turning them on again swaps afresh - which
  // also recovers from a lost swap, e.g. after a teleport).
  if (!g_cfg.enabled) {
    if (m_depthTex && dev == m_dev) {
      releaseDefaultPool();
      WA_LOG("renderer: effects off, the game's own depth buffer is back");
    }
    return;
  }
  if (!g_cfg.fogEnabled) return;
  if (!initDevice(dev)) return;

  WorldCapture& c = g_capture;
  // The world viewport may be set once before RenderWorld; take the current one then.
  if (!c.haveViewport && SUCCEEDED(dev->GetViewport(&c.viewport))) c.haveViewport = true;
  // We need this frame's camera; without it (loading screen, a client path that
  // doesn't use SetTransform) we draw nothing, and say so once in the log.
  if (!computeCamera() || !c.haveViewport || c.bandCount == 0) {
    static int s_warned = 0;
    if (s_warned < 3) {
      ++s_warned;
      WA_LOG("renderer: no camera this frame (rotation=%d fullView=%d viewport=%d bands=%d), skipping",
             c.haveRotation, c.haveFullView, c.haveViewport, c.bandCount);
    }
    return;
  }
  if (!ensureTargets(dev)) return;
  static bool s_firstDraw = true;
  if (s_firstDraw) {
    s_firstDraw = false;
    WA_LOG("renderer: first frame drawn, viewport %lu,%lu %lux%lu, depth %ux%u", c.viewport.X, c.viewport.Y,
           c.viewport.Width, c.viewport.Height, m_depthW, m_depthH);
  }

  updateFrameState(dt);

  g_internal = true;
  // Casters not drawn mid-frame (no opaque-done moment this frame, or every
  // caster came after it - e.g. the first frames after a loading screen) are
  // drawn here, BEFORE we save the game's state: flushCasters does its own
  // Capture/Apply on the one state block, and inside our bracket it overwrote
  // the game's saved state with ours (ZENABLE off). The final Apply then left
  // ZENABLE off for good - the game caches its render states and never set it
  // again: no depth test or write, depth 1.0 everywhere, fog over everything,
  // transparents in front of everything, even with all effects off; only a
  // device reset (changing MSAA) brought it back.
  flushCasters(dev);
  m_stateBlock->Capture();
  timerBegin(m_timePasses);
  if (m_mode == 1) resolveDepth(dev);
  {
    // Our passes sample the depth (in swap mode it is the bound depth buffer)
    // and the rays pass renders to a smaller target: no depth buffer meanwhile.
    IDirect3DSurface9* ds = nullptr;
    dev->GetDepthStencilSurface(&ds);
    setDepthStencilRaw(dev, nullptr);
    // AO normally ran mid-frame before the transparents; a frame without
    // that moment (no opaque models, resolve mode) gets it here
    if (m_aoFrame != c.frameId) {
      drawAo(dev);
      m_stateBlock->Apply();
      setDepthStencilRaw(dev, nullptr);
    }
    drawRays(dev);
    if (frameLoggedThisFrame()) {
      WA_LOG("end of frame: frame %u, bed frame %u, surface frame %u, water pass frame %u, depth mode %d", c.frameId,
             m_bedFrame, m_surfFrame, m_waterPassFrame, m_mode);
      m_stateBlock->Apply();
      setDepthStencilRaw(dev, nullptr);
    }
    if (g_cfg.glowBeforeFog) glowCapture(dev);
    if (g_cfg.debugView != 7 && g_cfg.debugView != 8 && g_cfg.debugView != 9)
      drawFog(dev, kPassShadow | kPassWater | kPassFog);
    if (!g_cfg.glowBeforeFog) glowCapture(dev);
    const bool glow = glowBuild(dev);
    const bool debugView = g_cfg.debugView != 0 && g_cfg.debugView != 6;
    if (g_cfg.gradeEnabled && !debugView) drawGrade(dev, glow);
    else if (glow) glowApply(dev);
    setDepthStencilRaw(dev, ds);
    if (ds) ds->Release();
  }
  timerEnd(m_timePasses);
  m_stateBlock->Apply();
  g_internal = false;

  m_timePasses.cpuMsSum += (nowSeconds() - t) * 1000.0;
  ++m_timePasses.cpuSamples;
}

}  // namespace wa
