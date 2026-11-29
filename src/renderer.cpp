#include "renderer.h"

#include <windows.h>

#include <cmath>
#include <utility>

#include "config.h"
#include "device_hooks.h"
#include "fog_ps.h"
#include "fullscreen_vs.h"
#include "game.h"
#include "log.h"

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
    m_depthTex = nullptr;
    m_stateBlock = nullptr;
    for (auto& t : m_timing) t = TimingSlot{};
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
    setDepthSubstitute(m_gameDepth, m_depthSurf);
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

  for (auto& t : m_timing) {
    if (t.disjoint) continue;
    if (FAILED(dev->CreateQuery(D3DQUERYTYPE_TIMESTAMPDISJOINT, &t.disjoint)) ||
        FAILED(dev->CreateQuery(D3DQUERYTYPE_TIMESTAMPFREQ, &t.freq)) ||
        FAILED(dev->CreateQuery(D3DQUERYTYPE_TIMESTAMP, &t.begin)) ||
        FAILED(dev->CreateQuery(D3DQUERYTYPE_TIMESTAMP, &t.end))) {
      WA_LOG("renderer: timestamp queries unavailable, GPU timing off");
      safeRelease(t.disjoint);
      safeRelease(t.freq);
      safeRelease(t.begin);
      safeRelease(t.end);
      break;
    }
  }
  return true;
}

void Renderer::captureSky(IDirect3DDevice9* dev) {
  m_skyValid = false;
  if (!g_cfg.enabled || !g_cfg.fogEnabled || g_cfg.fogSkyColor <= 0.f || dev != m_dev || m_failed) return;
  IDirect3DSurface9* rt = nullptr;
  if (FAILED(dev->GetRenderTarget(0, &rt)) || !rt) return;
  D3DSURFACE_DESC desc{};
  rt->GetDesc(&desc);
  UINT w = (desc.Width + 1) / 2, h = (desc.Height + 1) / 2;
  if (!m_skyTex || w != m_skyW || h != m_skyH) {
    safeRelease(m_skySurf);
    safeRelease(m_skyTex);
    if (FAILED(dev->CreateTexture(w, h, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &m_skyTex,
                                  nullptr)) ||
        FAILED(m_skyTex->GetSurfaceLevel(0, &m_skySurf))) {
      WA_LOG("renderer: sky copy texture %ux%u failed", w, h);
      safeRelease(m_skyTex);
      rt->Release();
      return;
    }
    m_skyW = w;
    m_skyH = h;
    WA_LOG("renderer: sky copy %ux%u", w, h);
  }
  m_skyValid = SUCCEEDED(dev->StretchRect(rt, nullptr, m_skySurf, nullptr, D3DTEXF_LINEAR));
  rt->Release();
}

void Renderer::releaseDefaultPool() {
  safeRelease(m_skySurf);
  safeRelease(m_skyTex);
  m_skyW = m_skyH = 0;
  m_skyValid = false;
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
  for (auto& t : m_timing) {
    safeRelease(t.disjoint);
    safeRelease(t.freq);
    safeRelease(t.begin);
    safeRelease(t.end);
    t.pending = false;
  }
  m_activeSlot = -1;
  m_depthW = m_depthH = 0;
}

void Renderer::releaseAll() {
  releaseDefaultPool();
  safeRelease(m_vs);
  safeRelease(m_fogPs);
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
void Renderer::timingBegin(IDirect3DDevice9* dev) {
  m_activeSlot = -1;
  if (!g_cfg.timing) return;
  TimingSlot& t = m_timing[m_timingSlot];
  if (!t.disjoint || t.pending) return;  // still waiting on that slot: skip this frame
  t.disjoint->Issue(D3DISSUE_BEGIN);
  t.begin->Issue(D3DISSUE_END);
  m_activeSlot = m_timingSlot;
}

void Renderer::timingEnd(IDirect3DDevice9* dev) {
  if (m_activeSlot < 0) return;
  TimingSlot& t = m_timing[m_activeSlot];
  t.end->Issue(D3DISSUE_END);
  t.freq->Issue(D3DISSUE_END);
  t.disjoint->Issue(D3DISSUE_END);
  t.pending = true;
  m_timingSlot = (m_timingSlot + 1) % kTimingSlots;
}

void Renderer::timingCollect() {
  for (auto& t : m_timing) {
    if (!t.pending) continue;
    BOOL disjoint = TRUE;
    UINT64 freq = 0, b = 0, e = 0;
    if (t.disjoint->GetData(&disjoint, sizeof disjoint, 0) != S_OK) continue;
    if (t.freq->GetData(&freq, sizeof freq, 0) != S_OK) continue;
    if (t.begin->GetData(&b, sizeof b, 0) != S_OK) continue;
    if (t.end->GetData(&e, sizeof e, 0) != S_OK) continue;
    t.pending = false;
    if (!disjoint && freq && e >= b) {
      m_gpuMsSum += double(e - b) * 1000.0 / double(freq);
      ++m_gpuSamples;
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

  if (c.haveFullView) {
    D3DMATRIX inv;
    if (invert(c.fullView, inv)) {
      m_camPos[0] = inv._41;
      m_camPos[1] = inv._42;
      m_camPos[2] = inv._43;
      return true;
    }
  }
  game::Vec3 p;
  if (!game::cameraPosition(p)) return false;
  m_camPos[0] = p.x;
  m_camPos[1] = p.y;
  m_camPos[2] = p.z;
  return true;
}

// ---------------------------------------------------------------- frame state
void Renderer::updateFrameState(float dt) {
  const WorldCapture& c = g_capture;

  // --- sun direction (toward the sun) and colour
  float target[3];
  if (g_cfg.sunSource == 1 || !c.haveSun) {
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
  if (c.haveSun && g_cfg.sunSource == 0) {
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

  // --- fog base height follows the player's feet, smoothed
  game::Vec3 pos;
  float targetBase;
  if (game::playerPosition(pos)) {
    targetBase = pos.z;
  } else {
    targetBase = m_camPos[2] - 5.f;  // no player: 5 yards under the camera
  }
  if (!m_fogBaseInit || std::fabs(targetBase - m_fogBase) > 200.f) {
    m_fogBase = targetBase;  // first frame or teleport: jump
    m_fogBaseInit = true;
  } else {
    float k = g_cfg.fogHeightSmooth > 0.f ? 1.f - std::exp(-dt / g_cfg.fogHeightSmooth) : 1.f;
    m_fogBase += (targetBase - m_fogBase) * k;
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

void Renderer::drawFog(IDirect3DDevice9* dev) {
  const WorldCapture& c = g_capture;
  const D3DVIEWPORT9& vp = c.viewport;

  float consts[20][4] = {};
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
  consts[7][0] = g_cfg.fogDensity;
  consts[7][1] = g_cfg.fogFalloff;
  consts[7][2] = m_fogBase + g_cfg.fogHeightOffset;
  consts[7][3] = g_cfg.fogStartDistance;
  consts[8][0] = clampf(g_cfg.fogMaxOpacity, 0.f, 1.f);
  consts[8][1] = g_cfg.fogMaxDistance;
  consts[8][2] = g_cfg.fogSkyDistance;
  consts[8][3] = clampf(g_cfg.fogSunG, 0.f, 0.95f);

  D3DCOLOR fc = g_cfg.fogColorOverride ? g_cfg.fogColorOverride : c.fogColor;
  consts[9][0] = float((fc >> 16) & 0xFF) / 255.f * g_cfg.fogBrightness;
  consts[9][1] = float((fc >> 8) & 0xFF) / 255.f * g_cfg.fogBrightness;
  consts[9][2] = float(fc & 0xFF) / 255.f * g_cfg.fogBrightness;

  consts[19][0] = m_skyValid ? clampf(g_cfg.fogSkyColor, 0.f, 1.f) : 0.f;
  consts[19][1] = m_skyW ? 1.f / float(m_skyW) : 0.f;
  consts[19][2] = m_skyH ? 1.f / float(m_skyH) : 0.f;
  consts[19][3] = std::sin(clampf(g_cfg.fogSkyHorizon, -10.f, 45.f) * 3.14159265f / 180.f);

  consts[18][0] = g_cfg.fog2Density;
  consts[18][1] = g_cfg.fog2Falloff;
  consts[18][2] = m_fogBase + g_cfg.fog2HeightOffset;

  consts[10][0] = m_sunDir[0];
  consts[10][1] = m_sunDir[1];
  consts[10][2] = m_sunDir[2];
  consts[10][3] = g_cfg.fogSunScatter;
  consts[11][0] = m_sunColor[0];
  consts[11][1] = m_sunColor[1];
  consts[11][2] = m_sunColor[2];
  consts[11][3] = smoothstepf(-0.05f, 0.15f, m_sunDir[2]);  // sun below the horizon: no glow

  // depth bands, the widest (the main world band) first; flat ranges (sky) are skipped
  int order[WorldCapture::kMaxBands];
  int n = 0;
  for (int i = 0; i < c.bandCount; ++i)
    if (c.bands[i].maxZ - c.bands[i].minZ > 1e-4f) order[n++] = i;
  for (int i = 0; i < n; ++i)
    for (int j = i + 1; j < n; ++j) {
      const DepthBand& bi = c.bands[order[i]];
      const DepthBand& bj = c.bands[order[j]];
      if (bj.maxZ - bj.minZ > bi.maxZ - bi.minZ) std::swap(order[i], order[j]);
    }
  if (n == 0) return;
  // The sky dome is drawn in its own narrow band (z 0.975-0.98) with the main
  // projection. Bands other than the main one count as surfaces only when they
  // have a projection of their own (the far terrain band does).
  {
    const D3DMATRIX& mainProj = c.bands[order[0]].proj;
    int kept = 1;
    for (int i = 1; i < n; ++i) {
      const D3DMATRIX& p = c.bands[order[i]].proj;
      bool sameProj = std::fabs(p._33 - mainProj._33) < 1e-4f && std::fabs(p._43 - mainProj._43) < 1e-3f;
      if (!sameProj) order[kept++] = order[i];
    }
    n = kept;
  }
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
  dev->SetPixelShaderConstantF(0, &consts[0][0], 20);
  dev->SetFVF(D3DFVF_XYZ);

  dev->SetTexture(0, m_depthTex);
  dev->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_POINT);
  dev->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_POINT);
  dev->SetSamplerState(0, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
  dev->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
  dev->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
  dev->SetSamplerState(0, D3DSAMP_SRGBTEXTURE, FALSE);

  dev->SetTexture(1, m_skyValid ? m_skyTex : nullptr);
  dev->SetSamplerState(1, D3DSAMP_MINFILTER, D3DTEXF_LINEAR);
  dev->SetSamplerState(1, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
  dev->SetSamplerState(1, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
  dev->SetSamplerState(1, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
  dev->SetSamplerState(1, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
  dev->SetSamplerState(1, D3DSAMP_SRGBTEXTURE, FALSE);

  const bool debug = g_cfg.debugView != 0;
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
  dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, quad, sizeof quad[0]);
}

void Renderer::render(IDirect3DDevice9* dev) {
  double t = nowSeconds();
  float dt = m_lastTime > 0.0 ? float(t - m_lastTime) : 0.016f;
  if (dt > 0.5f) dt = 0.5f;
  m_lastTime = t;
  m_time = t;

  timingCollect();
  if (g_cfg.timing && t >= m_timingLogAt) {
    if (m_gpuSamples || m_cpuSamples) {
      WA_LOG("timing: gpu %.3f ms/frame (%d samples), cpu %.3f ms/frame", m_gpuSamples ? m_gpuMsSum / m_gpuSamples : -1.0,
             m_gpuSamples, m_cpuSamples ? m_cpuMsSum / m_cpuSamples : -1.0);
    }
    m_gpuMsSum = m_cpuMsSum = 0.0;
    m_gpuSamples = m_cpuSamples = 0;
    m_timingLogAt = t + 10.0;
  }

  if (!g_cfg.enabled || !g_cfg.fogEnabled) return;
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
  m_stateBlock->Capture();
  timingBegin(dev);
  if (m_mode == 1) {
    resolveDepth(dev);
    drawFog(dev);
  } else {
    // swap: the depth we read is the bound depth buffer; unbind it while we sample it
    setDepthStencilRaw(dev, nullptr);
    drawFog(dev);
    setDepthStencilRaw(dev, m_depthSurf);
  }
  timingEnd(dev);
  m_stateBlock->Apply();
  g_internal = false;
  m_skyValid = false;  // next frame must capture again

  m_cpuMsSum += (nowSeconds() - t) * 1000.0;
  ++m_cpuSamples;
}

}  // namespace wa
