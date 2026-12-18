#include "device_hooks.h"

#include <windows.h>

#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "config.h"
#include "game.h"
#include "log.h"
#include "vtbl_index.h"

namespace wa {

WorldCapture g_capture;
bool g_inWorld = false;
bool g_internal = false;

namespace {

ResetCallback g_resetCb = nullptr;

// ---- frame log state
bool g_logArmed = false;
bool g_logActive = false;
bool g_loggedThisFrame = false;
int g_logDraws = 0;
constexpr int kMaxLoggedDraws = 4000;

// ---- original functions
typedef HRESULT(STDMETHODCALLTYPE* ResetFn)(IDirect3DDevice9*, D3DPRESENT_PARAMETERS*);
typedef HRESULT(STDMETHODCALLTYPE* SetRenderTargetFn)(IDirect3DDevice9*, DWORD, IDirect3DSurface9*);
typedef HRESULT(STDMETHODCALLTYPE* SetDepthStencilSurfaceFn)(IDirect3DDevice9*, IDirect3DSurface9*);
typedef HRESULT(STDMETHODCALLTYPE* ClearFn)(IDirect3DDevice9*, DWORD, const D3DRECT*, DWORD, D3DCOLOR, float, DWORD);
typedef HRESULT(STDMETHODCALLTYPE* SetTransformFn)(IDirect3DDevice9*, D3DTRANSFORMSTATETYPE, const D3DMATRIX*);
typedef HRESULT(STDMETHODCALLTYPE* SetViewportFn)(IDirect3DDevice9*, const D3DVIEWPORT9*);
typedef HRESULT(STDMETHODCALLTYPE* SetLightFn)(IDirect3DDevice9*, DWORD, const D3DLIGHT9*);
typedef HRESULT(STDMETHODCALLTYPE* SetRenderStateFn)(IDirect3DDevice9*, D3DRENDERSTATETYPE, DWORD);
typedef HRESULT(STDMETHODCALLTYPE* SetVSConstFFn)(IDirect3DDevice9*, UINT, const float*, UINT);
typedef HRESULT(STDMETHODCALLTYPE* SetVertexShaderFn)(IDirect3DDevice9*, IDirect3DVertexShader9*);
typedef HRESULT(STDMETHODCALLTYPE* DrawPrimitiveFn)(IDirect3DDevice9*, D3DPRIMITIVETYPE, UINT, UINT);
typedef HRESULT(STDMETHODCALLTYPE* DrawIndexedPrimitiveFn)(IDirect3DDevice9*, D3DPRIMITIVETYPE, INT, UINT, UINT, UINT, UINT);
typedef HRESULT(STDMETHODCALLTYPE* DrawPrimitiveUPFn)(IDirect3DDevice9*, D3DPRIMITIVETYPE, UINT, const void*, UINT);
typedef HRESULT(STDMETHODCALLTYPE* DrawIndexedPrimitiveUPFn)(IDirect3DDevice9*, D3DPRIMITIVETYPE, UINT, UINT, UINT, const void*, D3DFORMAT, const void*, UINT);

ResetFn oReset = nullptr;
SetRenderTargetFn oSetRenderTarget = nullptr;
SetDepthStencilSurfaceFn oSetDepthStencilSurface = nullptr;
ClearFn oClear = nullptr;
IDirect3DSurface9* g_depthFrom = nullptr;
IDirect3DSurface9* g_depthTo = nullptr;
IDirect3DBaseTexture9* g_depthTexture = nullptr;  // the INTZ texture behind g_depthTo
SetTransformFn oSetTransform = nullptr;
SetViewportFn oSetViewport = nullptr;
SetLightFn oSetLight = nullptr;
SetRenderStateFn oSetRenderState = nullptr;
SetVSConstFFn oSetVSConstF = nullptr;
SetVertexShaderFn oSetVertexShader = nullptr;
IDirect3DVertexShader9* g_curVS = nullptr;
CasterCallback g_casterCb = nullptr;
BlobCallback g_blobCb = nullptr;
TextCallback g_textCb = nullptr;
WaterDoneCallback g_waterDoneCb = nullptr;
bool g_waterSeen = false;  // a water surface was drawn this frame
bool g_waterDone = false;  // the water-done callback ran this frame
int g_waterAfter = 0;      // water draws after the callback (frame log)
void maybeWaterDone(IDirect3DDevice9* dev);
OpaqueDoneCallback g_opaqueDoneCb = nullptr;
bool g_opaqueModelSeen = false;  // an opaque skinned model was drawn this frame
bool g_opaqueDone = false;       // the callback ran this frame
void maybeOpaqueDone(IDirect3DDevice9* dev);

D3DMATRIX g_lastCameraView{};  // last non-billboard, non-identity VIEW set (the camera rotation)
bool g_haveCameraView = false;

// mirror of the first vertex shader constants (for the frame log)
constexpr int kVsMirror = 256;  // all vs_2_0/3_0 float constants (shadow casters are replayed later with them)
int g_vsHigh = 0;                // one past the highest constant written so far
int g_vsDirtyLo = kVsMirror;     // constants the game wrote since the last vsConstantsTakeDirty
int g_vsDirtyHi = 0;
float g_vsConst[kVsMirror][4] = {};
int g_vsDrawsLogged = 0;
bool g_rootWritten = false;   // c31..c33 written since the last model draw
bool g_objectWritten = false; // per-object constants below c31 written since the last model draw
int g_rootBones = 0;          // bones in the upload that held the root (c31 + 3 per bone)
DrawPrimitiveFn oDrawPrimitive = nullptr;
DrawIndexedPrimitiveFn oDrawIndexedPrimitive = nullptr;
DrawPrimitiveUPFn oDrawPrimitiveUP = nullptr;
DrawIndexedPrimitiveUPFn oDrawIndexedPrimitiveUP = nullptr;

// ---- device state mirrored from the game's calls (persists across frames)
D3DMATRIX g_curProj{};
bool g_curProjPersp = false;
D3DVIEWPORT9 g_curViewport{};
bool g_bandDirty = true;
bool g_fogEnable = false;
bool g_zWrite = true;

// Camera rotation: the VIEW rotation used by the most world draws this frame.
// Billboards (sky bodies, particles) set their own VIEW matrices with a fixed
// axis-swap rotation; picking "the last VIEW" took those now and then, and the
// world positions then turned with the camera.
D3DMATRIX g_curView{};
bool g_curViewUsable = false;  // non-identity, not a billboard basis
bool g_curViewBillboard = false;
struct ViewTally {
  D3DMATRIX m;         // rotation (+ the last full translation seen with it)
  int draws;
  bool haveFull;
  D3DMATRIX full;
};
ViewTally g_viewTally[4];
int g_viewTallyN = 0;

bool isBillboardView(const D3DMATRIX& m) {
  // A level camera within 2.56 degrees of either X axis also has three
  // near-unit entries. Check the signed basis and the off-axis terms.
  constexpr float e = 1e-4f;
  if (std::fabs(m._13 - 1.f) > e || std::fabs(m._21 + 1.f) > e || std::fabs(m._32 - 1.f) > e ||
      std::fabs(m._11) > e || std::fabs(m._12) > e || std::fabs(m._22) > e ||
      std::fabs(m._23) > e || std::fabs(m._31) > e || std::fabs(m._33) > e)
    return false;

  // Looking exactly along +X gives the same basis. Sky sprites are translated
  // in camera space (12 yards in frame logs), while the world uses a zero
  // translation with a little rounding noise.
  return m._41 * m._41 + m._42 * m._42 + m._43 * m._43 > 1.f;
}

bool sameRotation(const D3DMATRIX& a, const D3DMATRIX& b) {
  for (int r = 0; r < 3; ++r)
    for (int k = 0; k < 3; ++k)
      if (std::fabs(a.m[r][k] - b.m[r][k]) > 1e-3f) return false;
  return true;
}
bool g_alphaBlend = false;
int g_waterDraws = 0;  // this frame, for the frame log
WaterCallback g_waterCb = nullptr;
BeforeWaterCallback g_beforeWaterCb = nullptr;
bool g_bedDone = false;
D3DCOLOR g_curFogColor = 0;

// fog colour tally for this frame: the colour most fogged draws use wins
struct FogTally {
  D3DCOLOR color;
  int count;
};
FogTally g_fogTally[4];
int g_fogTallyN = 0;

bool isIdentity3x3(const D3DMATRIX& m) {
  const float e = 1e-4f;
  return std::fabs(m._11 - 1.f) < e && std::fabs(m._22 - 1.f) < e && std::fabs(m._33 - 1.f) < e &&
         std::fabs(m._12) < e && std::fabs(m._13) < e && std::fabs(m._21) < e && std::fabs(m._23) < e &&
         std::fabs(m._31) < e && std::fabs(m._32) < e;
}

// Called on every draw inside the world: ties the current projection to the
// current viewport depth range, and counts the fog colour.
void noteWorldDraw() {
  WorldCapture& c = g_capture;
  if (g_curViewBillboard && g_curViewport.MinZ >= 0.97f) {
    // a sun / moon sprite (sky depth range, incl. the glow drawn at depth 1.0 at the end)
    int i = 0;
    for (; i < c.bodyCount; ++i)
      if (std::fabs(c.bodies[i].x - g_curView._41) + std::fabs(c.bodies[i].y - g_curView._42) +
              std::fabs(c.bodies[i].z - g_curView._43) < 1e-3f)
        break;
    if (i == c.bodyCount && c.bodyCount < WorldCapture::kMaxBodies) {
      D3DVECTOR& b = c.bodies[c.bodyCount++];
      b.x = g_curView._41;
      b.y = g_curView._42;
      b.z = g_curView._43;
    }
  }
  if (g_curViewUsable && g_curViewport.MaxZ < 0.97f) {
    int i = 0;
    for (; i < g_viewTallyN; ++i)
      if (sameRotation(g_viewTally[i].m, g_curView)) break;
    if (i == g_viewTallyN && g_viewTallyN < 4) {
      g_viewTally[i].m = g_curView;
      g_viewTally[i].draws = 0;
      g_viewTally[i].haveFull = false;
      ++g_viewTallyN;
    }
    if (i < g_viewTallyN) {
      ++g_viewTally[i].draws;
      if (std::fabs(g_curView._41) + std::fabs(g_curView._42) + std::fabs(g_curView._43) > 1.f) {
        g_viewTally[i].full = g_curView;
        g_viewTally[i].haveFull = true;
      }
    }
  }
  // the sky dome is drawn in viewport depth ranges at 0.975 and above
  if (g_curViewport.MinZ >= 0.97f) ++c.skyDraws;
  if (g_bandDirty && g_curProjPersp) {
    g_bandDirty = false;
    float lo = g_curViewport.MinZ, hi = g_curViewport.MaxZ;
    int i = 0;
    for (; i < c.bandCount; ++i)
      if (std::fabs(c.bands[i].minZ - lo) < 1e-4f && std::fabs(c.bands[i].maxZ - hi) < 1e-4f) break;
    if (i == c.bandCount && c.bandCount < WorldCapture::kMaxBands) ++c.bandCount;
    if (i < c.bandCount) {
      c.bands[i].minZ = lo;
      c.bands[i].maxZ = hi;
      c.bands[i].proj = g_curProj;
    }
  }
  if (g_fogEnable && g_curFogColor != 0) {
    int i = 0;
    for (; i < g_fogTallyN; ++i)
      if (g_fogTally[i].color == g_curFogColor) break;
    if (i == g_fogTallyN && g_fogTallyN < 4) g_fogTally[g_fogTallyN++] = {g_curFogColor, 0};
    if (i < g_fogTallyN) ++g_fogTally[i].count;
  }
}

float dwordToFloat(DWORD v) {
  float f;
  std::memcpy(&f, &v, sizeof f);
  return f;
}

// ---------------------------------------------------------------- frame log
const char* primName(D3DPRIMITIVETYPE t) {
  switch (t) {
    case D3DPT_POINTLIST: return "points";
    case D3DPT_LINELIST: return "lines";
    case D3DPT_LINESTRIP: return "linestrip";
    case D3DPT_TRIANGLELIST: return "tris";
    case D3DPT_TRIANGLESTRIP: return "tristrip";
    case D3DPT_TRIANGLEFAN: return "trifan";
    default: return "?";
  }
}

void logDraw(IDirect3DDevice9* dev, const char* kind, D3DPRIMITIVETYPE type, UINT prims, UINT verts) {
  if (g_logDraws >= kMaxLoggedDraws) return;
  ++g_logDraws;

  DWORD fvf = 0, z = 0, zw = 0, ab = 0, at = 0, aref = 0, fog = 0, cull = 0, src = 0, dst = 0, light = 0;
  IDirect3DVertexShader9* vs = nullptr;
  IDirect3DPixelShader9* ps = nullptr;
  IDirect3DVertexDeclaration9* decl = nullptr;
  IDirect3DSurface9* rt = nullptr;
  IDirect3DSurface9* dsNow = nullptr;
  IDirect3DBaseTexture9* tex0 = nullptr;
  D3DMATRIX world{}, view{}, proj{};
  D3DVIEWPORT9 vp{};

  dev->GetFVF(&fvf);
  dev->GetVertexDeclaration(&decl);
  dev->GetVertexShader(&vs);
  dev->GetPixelShader(&ps);
  dev->GetRenderTarget(0, &rt);
  dev->GetDepthStencilSurface(&dsNow);
  dev->GetTexture(0, &tex0);
  dev->GetRenderState(D3DRS_ZENABLE, &z);
  dev->GetRenderState(D3DRS_ZWRITEENABLE, &zw);
  dev->GetRenderState(D3DRS_ALPHABLENDENABLE, &ab);
  dev->GetRenderState(D3DRS_SRCBLEND, &src);
  dev->GetRenderState(D3DRS_DESTBLEND, &dst);
  dev->GetRenderState(D3DRS_ALPHATESTENABLE, &at);
  dev->GetRenderState(D3DRS_ALPHAREF, &aref);
  dev->GetRenderState(D3DRS_FOGENABLE, &fog);
  dev->GetRenderState(D3DRS_CULLMODE, &cull);
  dev->GetRenderState(D3DRS_LIGHTING, &light);
  dev->GetTransform(D3DTS_WORLD, &world);
  dev->GetTransform(D3DTS_VIEW, &view);
  dev->GetTransform(D3DTS_PROJECTION, &proj);
  dev->GetViewport(&vp);

  WA_LOG("draw %4d %-6s %-9s prims=%-5u verts=%-5u fvf=%03X decl=%p vs=%p ps=%p rt=%p ds=%p tex0=%p "
         "z=%lu zw=%lu ab=%lu(%lu,%lu) at=%lu/%lu fog=%lu cull=%lu light=%lu proj=%s "
         "world.T=(%.1f %.1f %.1f) view.T=(%.1f %.1f %.1f) vp=%lu,%lu %lux%lu z%.2f-%.2f",
         g_logDraws, kind, primName(type), prims, verts, fvf, decl, vs, ps, rt, dsNow, tex0,
         z, zw, ab, src, dst, at, aref, fog, cull, light, isPerspective(proj) ? "persp" : "ortho",
         world._41, world._42, world._43, view._41, view._42, view._43,
         vp.X, vp.Y, vp.Width, vp.Height, vp.MinZ, vp.MaxZ);

  if (vs && g_vsDrawsLogged < 40) {
    ++g_vsDrawsLogged;
    for (int r = 0; r < 12; ++r)
      WA_LOG("    c%-2d %10.4f %10.4f %10.4f %10.4f", r, g_vsConst[r][0], g_vsConst[r][1], g_vsConst[r][2],
             g_vsConst[r][3]);
  }
  if (decl) decl->Release();
  if (vs) vs->Release();
  if (ps) ps->Release();
  if (rt) rt->Release();
  if (dsNow) dsNow->Release();
  if (tex0) tex0->Release();
}

void logMatrix(const char* name, const D3DMATRIX& m) {
  WA_LOG("  %s: [%9.4f %9.4f %9.4f %9.4f] [%9.4f %9.4f %9.4f %9.4f] [%9.4f %9.4f %9.4f %9.4f] [%9.4f %9.4f %9.4f %9.4f]",
         name, m._11, m._12, m._13, m._14, m._21, m._22, m._23, m._24, m._31, m._32, m._33, m._34, m._41,
         m._42, m._43, m._44);
}

// ---------------------------------------------------------------- hooks
HRESULT STDMETHODCALLTYPE hkReset(IDirect3DDevice9* self, D3DPRESENT_PARAMETERS* pp) {
  if (g_resetCb) g_resetCb(self, false, S_OK);
  HRESULT hr = oReset(self, pp);
  if (g_resetCb) g_resetCb(self, true, hr);
  return hr;
}

HRESULT STDMETHODCALLTYPE hkSetRenderTarget(IDirect3DDevice9* self, DWORD idx, IDirect3DSurface9* s) {
  if (g_logActive && !g_internal) WA_LOG("SetRenderTarget %lu %p", idx, s);
  return oSetRenderTarget(self, idx, s);
}

HRESULT STDMETHODCALLTYPE hkSetDepthStencilSurface(IDirect3DDevice9* self, IDirect3DSurface9* s) {
  if (g_depthTo && s == g_depthFrom) s = g_depthTo;
  if (g_logActive && !g_internal) WA_LOG("SetDepthStencilSurface %p", s);
  return oSetDepthStencilSurface(self, s);
}

HRESULT STDMETHODCALLTYPE hkClear(IDirect3DDevice9* self, DWORD n, const D3DRECT* r, DWORD flags, D3DCOLOR c, float z,
                                  DWORD st) {
  if (g_logActive && !g_internal) WA_LOG("Clear flags=%lX color=%08lX z=%.3f", flags, c, z);
  return oClear(self, n, r, flags, c, z, st);
}

HRESULT STDMETHODCALLTYPE hkSetTransform(IDirect3DDevice9* self, D3DTRANSFORMSTATETYPE t, const D3DMATRIX* m) {
  if (t == D3DTS_PROJECTION && m && !g_internal) {
    g_curProj = *m;
    g_curProjPersp = isPerspective(*m);
    g_bandDirty = true;
  }
  if (g_inWorld && !g_internal && m) {
    if (t == D3DTS_VIEW) {
      g_curView = *m;
      g_curViewBillboard = isBillboardView(*m);
      g_curViewUsable = !g_curViewBillboard && !isIdentity3x3(*m);
      if (g_curViewUsable) {
        g_lastCameraView = *m;
        g_haveCameraView = true;
      }
    }
    if (g_logActive && (t == D3DTS_VIEW || t == D3DTS_PROJECTION)) {
      logMatrix(t == D3DTS_VIEW ? "SetTransform VIEW" : "SetTransform PROJECTION", *m);
    }
  }
  return oSetTransform(self, t, m);
}

HRESULT STDMETHODCALLTYPE hkSetViewport(IDirect3DDevice9* self, const D3DVIEWPORT9* vp) {
  if (vp && !g_internal) {
    g_curViewport = *vp;
    g_bandDirty = true;
  }
  if (g_inWorld && !g_internal && vp) {
    // the world viewport is the one with the widest depth range (0 - 0.94)
    if (!g_capture.haveViewport || (vp->MaxZ - vp->MinZ) > (g_capture.viewport.MaxZ - g_capture.viewport.MinZ)) {
      g_capture.viewport = *vp;
      g_capture.haveViewport = true;
    }
    if (g_logActive) WA_LOG("SetViewport %lu,%lu %lux%lu z%.2f-%.2f", vp->X, vp->Y, vp->Width, vp->Height, vp->MinZ, vp->MaxZ);
  }
  return oSetViewport(self, vp);
}

HRESULT STDMETHODCALLTYPE hkSetLight(IDirect3DDevice9* self, DWORD idx, const D3DLIGHT9* l) {
  if (g_inWorld && !g_internal && l) {
    // the first directional light of the frame is the day/night sun; later
    // ones are per-model lights with their own directions
    if (l->Type == D3DLIGHT_DIRECTIONAL && !g_capture.haveSun) {
      g_capture.sunDirection = l->Direction;
      g_capture.sunDiffuse = l->Diffuse;
      g_capture.sunAmbient = l->Ambient;
      g_capture.haveSun = true;
    }
    if (g_logActive) {
      WA_LOG("SetLight %lu type=%d dir=(%.3f %.3f %.3f) diffuse=(%.2f %.2f %.2f) ambient=(%.2f %.2f %.2f)", idx,
             (int)l->Type, l->Direction.x, l->Direction.y, l->Direction.z, l->Diffuse.r, l->Diffuse.g,
             l->Diffuse.b, l->Ambient.r, l->Ambient.g, l->Ambient.b);
    }
  }
  return oSetLight(self, idx, l);
}

HRESULT STDMETHODCALLTYPE hkSetRenderState(IDirect3DDevice9* self, D3DRENDERSTATETYPE s, DWORD v) {
  if (!g_internal) {
    switch (s) {
      case D3DRS_FOGCOLOR: g_curFogColor = v; break;
      case D3DRS_FOGENABLE: g_fogEnable = v != 0; break;
      case D3DRS_ZWRITEENABLE: g_zWrite = v != 0; break;
      case D3DRS_ALPHABLENDENABLE: g_alphaBlend = v != 0; break;
      case D3DRS_FOGSTART:
        if (g_inWorld) g_capture.fogStart = dwordToFloat(v);
        break;
      case D3DRS_FOGEND:
        if (g_inWorld) g_capture.fogEnd = dwordToFloat(v);
        break;
      default: break;
    }
  }
  return oSetRenderState(self, s, v);
}

HRESULT STDMETHODCALLTYPE hkSetVSConstF(IDirect3DDevice9* self, UINT start, const float* data, UINT count) {
  if (!g_internal && data) {
    // Frame logs show three kinds of upload before an M2 draw:
    //   c6.. / c2.. up to c33+ : a new model with its bones (root fresh)
    //   c10..c30               : a new object whose bones we never see (doodads)
    //   c17..c30 / c17..c39+   : the next batch (material) of the same model;
    //                            the bones in c31+ stay valid
    // so only uploads touching c6..c16 without the root mean "new object".
    if (start <= 31 && start + count > 31) {
      g_rootWritten = true;
      g_rootBones = int(start + count - 31) / 3;
    }
    else if (start < 17 && start + count > 6) g_objectWritten = true;
    UINT n = start < UINT(kVsMirror) ? (start + count <= UINT(kVsMirror) ? count : UINT(kVsMirror) - start) : 0;
    if (n) {
      std::memcpy(&g_vsConst[start][0], data, n * 4 * sizeof(float));
      if (int(start + n) > g_vsHigh) g_vsHigh = int(start + n);
      if (int(start) < g_vsDirtyLo) g_vsDirtyLo = int(start);
      if (int(start + n) > g_vsDirtyHi) g_vsDirtyHi = int(start + n);
    }
    if (g_logActive) WA_LOG("SetVertexShaderConstantF c%u..c%u (%u regs)", start, start + count - 1, count);
  }
  return oSetVSConstF(self, start, data, count);
}

HRESULT STDMETHODCALLTYPE hkSetVertexShader(IDirect3DDevice9* self, IDirect3DVertexShader9* vs) {
  if (!g_internal) g_curVS = vs;
  return oSetVertexShader(self, vs);
}

HRESULT STDMETHODCALLTYPE hkDrawPrimitive(IDirect3DDevice9* self, D3DPRIMITIVETYPE t, UINT start, UINT prims) {
  if (g_inWorld && !g_internal) noteWorldDraw();
  maybeOpaqueDone(self);
  maybeWaterDone(self);
  if (g_logActive && !g_internal) logDraw(self, "DP", t, prims, 0);
  return oDrawPrimitive(self, t, start, prims);
}

// Frame logs: terrain, buildings, the game's blob shadows, then all opaque
// models; particles, transparent model parts and water come after. The first
// blended world draw after an opaque model marks the end of the opaque world.
void maybeOpaqueDone(IDirect3DDevice9* dev) {
  if (g_opaqueDone || !g_opaqueModelSeen || !g_alphaBlend || !g_inWorld || g_internal || !g_opaqueDoneCb ||
      g_curViewport.MaxZ >= 0.97f)
    return;
  g_opaqueDone = true;
  if (g_logActive) WA_LOG("opaque world done: running the AO pass");
  g_internal = true;
  g_opaqueDoneCb(dev);
  g_internal = false;
}

void maybeWaterDone(IDirect3DDevice9* dev) {
  if (!g_waterSeen || g_waterDone || !g_inWorld || g_internal || !g_waterDoneCb) return;
  g_waterDone = true;
  if (g_logActive) WA_LOG("water done: running the water pass");
  g_internal = true;
  g_waterDoneCb(dev);
  g_internal = false;
}

// ---- the game's round blob shadows
// Frame log: fixed-function, FVF XYZ|DIFFUSE (no texcoords: generated from the
// camera-space position through the TEXTURE0 matrix), blended DESTCOLOR/ZERO,
// no depth write, one draw per unit (terrain triangles under it).
// Returns: -1 not a blob, else the amount to keep (0..1).
float blobKeep(IDirect3DDevice9* dev) {
  DWORD src = 0, dst = 0, fvf = 0;
  dev->GetRenderState(D3DRS_SRCBLEND, &src);
  dev->GetRenderState(D3DRS_DESTBLEND, &dst);
  if (src != D3DBLEND_DESTCOLOR || dst != D3DBLEND_ZERO) return -1.f;
  dev->GetFVF(&fvf);
  if (fvf != (D3DFVF_XYZ | D3DFVF_DIFFUSE)) return -1.f;
  DWORD tci = 0, ttf = 0;
  dev->GetTextureStageState(0, D3DTSS_TEXCOORDINDEX, &tci);
  dev->GetTextureStageState(0, D3DTSS_TEXTURETRANSFORMFLAGS, &ttf);
  D3DMATRIX V{}, T{};
  dev->GetTransform(D3DTS_VIEW, &V);
  dev->GetTransform(D3DTS_TEXTURE0, &T);
  if ((tci & 0xFFFF0000u) != D3DTSS_TCI_CAMERASPACEPOSITION || (ttf & D3DTTFF_PROJECTED)) {
    if (g_logActive) WA_LOG("blob: texgen %08lX flags %08lX not understood, kept", tci, ttf);
    return 1.f;
  }
  // uv = (p * VIEW) * TEX, p relative to the camera (the game renders
  // camera-relative). Solve uv = (0.5, 0.5) for x, y at the player's height.
  float A[4][2];
  for (int r = 0; r < 4; ++r)
    for (int c = 0; c < 2; ++c)
      A[r][c] = V.m[r][0] * T.m[0][c] + V.m[r][1] * T.m[1][c] + V.m[r][2] * T.m[2][c] + V.m[r][3] * T.m[3][c];
  game::Vec3 cam, pl;
  float z = 0.f;
  if (game::cameraPosition(cam) && game::playerPosition(pl)) z = pl.z - cam.z;
  float b0 = 0.5f - A[2][0] * z - A[3][0], b1 = 0.5f - A[2][1] * z - A[3][1];
  float det = A[0][0] * A[1][1] - A[1][0] * A[0][1];
  if (std::fabs(det) < 1e-8f) return 1.f;
  float center[3] = {(b0 * A[1][1] - A[1][0] * b1) / det, (A[0][0] * b1 - b0 * A[0][1]) / det, z};
  float keep = g_blobCb ? g_blobCb(center) : 1.f;
  if (g_logActive)
    WA_LOG("blob: centre (camera-relative) %.2f %.2f %.2f -> keep %.2f", center[0], center[1], center[2], keep);
  return keep;
}

// Draws a blob with only `keep` of its darkening: a free texture stage lerps
// the colour toward white (DESTCOLOR x white = unchanged).
HRESULT drawBlobFaded(IDirect3DDevice9* dev, float keep, D3DPRIMITIVETYPE t, INT base, UINT minIdx, UINT nv,
                      UINT start, UINT prims) {
  DWORD stage = 1;
  for (; stage < 4; ++stage) {
    DWORD op = 0;
    dev->GetTextureStageState(stage, D3DTSS_COLOROP, &op);
    if (op == D3DTOP_DISABLE) break;
  }
  if (stage >= 4) return oDrawIndexedPrimitive(dev, t, base, minIdx, nv, start, prims);
  DWORD saved[6] = {}, next = 0, factor = 0;
  const D3DTEXTURESTAGESTATETYPE st[6] = {D3DTSS_COLOROP, D3DTSS_COLORARG0, D3DTSS_COLORARG1,
                                          D3DTSS_COLORARG2, D3DTSS_ALPHAOP, D3DTSS_ALPHAARG1};
  for (int i = 0; i < 6; ++i) dev->GetTextureStageState(stage, st[i], &saved[i]);
  if (stage + 1 < 8) dev->GetTextureStageState(stage + 1, D3DTSS_COLOROP, &next);
  dev->GetRenderState(D3DRS_TEXTUREFACTOR, &factor);
  DWORD a = DWORD(keep * 255.f + 0.5f);
  oSetRenderState(dev, D3DRS_TEXTUREFACTOR, D3DCOLOR_ARGB(a, 255, 255, 255));
  dev->SetTextureStageState(stage, D3DTSS_COLOROP, D3DTOP_LERP);
  dev->SetTextureStageState(stage, D3DTSS_COLORARG0, D3DTA_TFACTOR | D3DTA_ALPHAREPLICATE);
  dev->SetTextureStageState(stage, D3DTSS_COLORARG1, D3DTA_CURRENT);
  dev->SetTextureStageState(stage, D3DTSS_COLORARG2, D3DTA_TFACTOR);
  dev->SetTextureStageState(stage, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
  dev->SetTextureStageState(stage, D3DTSS_ALPHAARG1, D3DTA_CURRENT);
  if (stage + 1 < 8) dev->SetTextureStageState(stage + 1, D3DTSS_COLOROP, D3DTOP_DISABLE);
  HRESULT hr = oDrawIndexedPrimitive(dev, t, base, minIdx, nv, start, prims);
  for (int i = 0; i < 6; ++i) dev->SetTextureStageState(stage, st[i], saved[i]);
  if (stage + 1 < 8) dev->SetTextureStageState(stage + 1, D3DTSS_COLOROP, next);
  oSetRenderState(dev, D3DRS_TEXTUREFACTOR, factor);
  return hr;
}

HRESULT STDMETHODCALLTYPE hkDrawIndexedPrimitive(IDirect3DDevice9* self, D3DPRIMITIVETYPE t, INT base, UINT minIdx,
                                                 UINT nv, UINT start, UINT prims) {
  if (g_inWorld && !g_internal && g_curVS && g_zWrite && !g_alphaBlend && g_curViewport.MaxZ < 0.97f)
    g_opaqueModelSeen = true;
  if (g_inWorld && !g_internal && g_alphaBlend && !g_zWrite && !g_curVS && g_cfg.enabled &&
      (g_cfg.shadowBlobHide || (g_cfg.shadowEnabled && g_cfg.shadowBlobFade)) && g_curViewport.MaxZ < 0.97f) {
    float keep = blobKeep(self);
    if (keep >= 0.f && keep < 0.995f) {
      noteWorldDraw();
      if (g_logActive) logDraw(self, keep <= 0.005f ? "BLOB-" : "BLOB~", t, prims, nv);
      if (keep <= 0.005f) return D3D_OK;
      return drawBlobFaded(self, keep, t, base, minIdx, nv, start, prims);
    }
  }
  maybeOpaqueDone(self);
  // Unit names are drawn inside the world (frame log: fixed function, FVF
  // XYZ|DIFFUSE|TEX1, blended, writing depth, with a VIEW far from the camera).
  if (g_inWorld && !g_internal && g_textCb && !g_curVS && g_alphaBlend && g_zWrite && g_curViewport.MaxZ < 0.97f &&
      g_curView._41 * g_curView._41 + g_curView._42 * g_curView._42 + g_curView._43 * g_curView._43 > 1e4f) {
    DWORD fvf = 0;
    self->GetFVF(&fvf);
    if (fvf == (D3DFVF_XYZ | D3DFVF_DIFFUSE | D3DFVF_TEX1)) {
      noteWorldDraw();
      maybeWaterDone(self);
      if (g_logActive) logDraw(self, "TEXT", t, prims, nv);
      HRESULT hr = oDrawIndexedPrimitive(self, t, base, minIdx, nv, start, prims);
      g_internal = true;
      g_textCb(self, t, base, minIdx, nv, start, prims);
      g_internal = false;
      return hr;
    }
  }
  if (g_inWorld && !g_internal) {
    noteWorldDraw();
    // Water surfaces (one 9x9 = 81-vertex grid per map chunk, alpha blended,
    // no depth write) leave the river bed in the depth buffer, so the fog
    // would measure to the bottom. Let them write depth.
    // (frame log, Stranglethorn river: 66 such draws, all triangle strips)
    if (nv == 81 && t == D3DPT_TRIANGLESTRIP && !g_zWrite && g_alphaBlend && g_cfg.enabled && g_cfg.waterDepth &&
        g_curViewport.MaxZ < 0.97f) {
      ++g_waterDraws;
      g_waterSeen = true;
      if (g_waterDone) ++g_waterAfter;
      if (g_logActive) logDraw(self, "WATER", t, prims, nv);
      if (!g_bedDone) {
        g_bedDone = true;
        if (g_beforeWaterCb) {
          g_internal = true;
          g_beforeWaterCb(self);
          g_internal = false;
        }
      }
      oSetRenderState(self, D3DRS_ZWRITEENABLE, TRUE);
      HRESULT hr = oDrawIndexedPrimitive(self, t, base, minIdx, nv, start, prims);
      oSetRenderState(self, D3DRS_ZWRITEENABLE, FALSE);
      if (g_waterCb) {
        g_internal = true;
        g_waterCb(self, t, base, minIdx, nv, start, prims);
        g_internal = false;
      }
      return hr;
    }
  }
  maybeWaterDone(self);
  if (g_logActive && !g_internal) {
    logDraw(self, "DIP", t, prims, nv);
    // which buffers (dynamic ones may be rewritten before the shadow casters are replayed)
    IDirect3DVertexBuffer9* vb = nullptr;
    IDirect3DIndexBuffer9* ib = nullptr;
    UINT off = 0, stride = 0;
    self->GetStreamSource(0, &vb, &off, &stride);
    self->GetIndices(&ib);
    D3DVERTEXBUFFER_DESC vd{};
    D3DINDEXBUFFER_DESC id{};
    if (vb) vb->GetDesc(&vd);
    if (ib) ib->GetDesc(&id);
    WA_LOG("  buffers: vb0=%p%s off=%u stride=%u ib=%p%s base=%d min=%u nv=%u start=%u", vb,
           (vd.Usage & D3DUSAGE_DYNAMIC) ? "(dyn)" : "", off, stride, ib, (id.Usage & D3DUSAGE_DYNAMIC) ? "(dyn)" : "",
           base, minIdx, nv, start);
    if (vb) vb->Release();
    if (ib) ib->Release();
  }
  HRESULT hr = oDrawIndexedPrimitive(self, t, base, minIdx, nv, start, prims);
  // opaque / alpha-tested skinned models in the world band: maybe a unit, maybe a shadow caster
  if (g_inWorld && !g_internal && g_casterCb && g_curVS && g_haveCameraView && !g_alphaBlend && g_zWrite &&
      g_curViewport.MaxZ < 0.97f) {
    const float root[3] = {g_vsConst[31][3], g_vsConst[32][3], g_vsConst[33][3]};
    int rootState = g_rootWritten ? 1 : (g_objectWritten ? 2 : 0);
    g_internal = true;
    g_casterCb(self, t, base, minIdx, nv, start, prims, root, rootState, g_rootBones, g_lastCameraView,
               reinterpret_cast<const float(*)[4]>(&g_vsConst[2][0]));
    g_internal = false;
  }
  if (g_curVS) g_rootWritten = g_objectWritten = false;
  return hr;
}

HRESULT STDMETHODCALLTYPE hkDrawPrimitiveUP(IDirect3DDevice9* self, D3DPRIMITIVETYPE t, UINT prims, const void* data,
                                            UINT stride) {
  if (g_inWorld && !g_internal) noteWorldDraw();
  maybeOpaqueDone(self);
  maybeWaterDone(self);
  if (g_logActive && !g_internal) logDraw(self, "DPUP", t, prims, 0);
  return oDrawPrimitiveUP(self, t, prims, data, stride);
}

HRESULT STDMETHODCALLTYPE hkDrawIndexedPrimitiveUP(IDirect3DDevice9* self, D3DPRIMITIVETYPE t, UINT minIdx, UINT nv,
                                                   UINT prims, const void* idx, D3DFORMAT fmt, const void* data,
                                                   UINT stride) {
  if (g_inWorld && !g_internal) noteWorldDraw();
  maybeOpaqueDone(self);
  maybeWaterDone(self);
  if (g_logActive && !g_internal) logDraw(self, "DIPUP", t, prims, nv);
  return oDrawIndexedPrimitiveUP(self, t, minIdx, nv, prims, idx, fmt, data, stride);
}

// Replaces one vtable slot. If the slot already holds our hook (same vtable
// seen again), nothing changes. Whatever was in the slot before us, the real
// function or another DLL's hook, becomes our "original", so hooks chain.
template <typename Fn>
void patchSlot(void** vtbl, int slot, Fn hook, Fn& original) {
  if (vtbl[slot] == reinterpret_cast<void*>(hook)) return;
  DWORD old;
  if (!VirtualProtect(&vtbl[slot], sizeof(void*), PAGE_EXECUTE_READWRITE, &old)) {
    WA_LOG("hooks: VirtualProtect failed for slot %d", slot);
    return;
  }
  original = reinterpret_cast<Fn>(vtbl[slot]);
  vtbl[slot] = reinterpret_cast<void*>(hook);
  VirtualProtect(&vtbl[slot], sizeof(void*), old, &old);
}

}  // namespace

bool isPerspective(const D3DMATRIX& m) {
  // D3D perspective matrices put +-1 in _34 (w = +-z) and 0 in _44
  return std::fabs(m._34) > 0.5f && std::fabs(m._44) < 0.001f;
}

void hookDevice(IDirect3DDevice9* dev) {
  static void** s_vtbl = nullptr;
  void** vtbl = *reinterpret_cast<void***>(dev);
  const DeviceSlots& s0 = g_deviceSlots;
  // Same vtable and our hooks still in place: nothing to do. Someone may put
  // the original functions back (after a teleport the depth swap stopped
  // working once): check a sentinel slot every frame and patch again.
  if (vtbl == s_vtbl) {
    if (vtbl[s0.SetDepthStencilSurface] == reinterpret_cast<void*>(&hkSetDepthStencilSurface) &&
        vtbl[s0.DrawIndexedPrimitive] == reinterpret_cast<void*>(&hkDrawIndexedPrimitive))
      return;
    WA_LOG("hooks: our device hooks were replaced (SetDepthStencilSurface %p, DIP %p), patching again",
           vtbl[s0.SetDepthStencilSurface], vtbl[s0.DrawIndexedPrimitive]);
  }
  s_vtbl = vtbl;

  const DeviceSlots& s = g_deviceSlots;
  patchSlot(vtbl, s.Reset, &hkReset, oReset);
  patchSlot(vtbl, s.SetRenderTarget, &hkSetRenderTarget, oSetRenderTarget);
  patchSlot(vtbl, s.SetDepthStencilSurface, &hkSetDepthStencilSurface, oSetDepthStencilSurface);
  patchSlot(vtbl, s.Clear, &hkClear, oClear);
  patchSlot(vtbl, s.SetTransform, &hkSetTransform, oSetTransform);
  patchSlot(vtbl, s.SetViewport, &hkSetViewport, oSetViewport);
  patchSlot(vtbl, s.SetLight, &hkSetLight, oSetLight);
  patchSlot(vtbl, s.SetRenderState, &hkSetRenderState, oSetRenderState);
  patchSlot(vtbl, s.SetVertexShaderConstantF, &hkSetVSConstF, oSetVSConstF);
  patchSlot(vtbl, s.SetVertexShader, &hkSetVertexShader, oSetVertexShader);
  patchSlot(vtbl, s.DrawPrimitive, &hkDrawPrimitive, oDrawPrimitive);
  patchSlot(vtbl, s.DrawIndexedPrimitive, &hkDrawIndexedPrimitive, oDrawIndexedPrimitive);
  patchSlot(vtbl, s.DrawPrimitiveUP, &hkDrawPrimitiveUP, oDrawPrimitiveUP);
  patchSlot(vtbl, s.DrawIndexedPrimitiveUP, &hkDrawIndexedPrimitiveUP, oDrawIndexedPrimitiveUP);
  WA_LOG("hooks: device %p vtable %p hooked (Reset slot %d, SetTransform slot %d, DIP slot %d)", dev, vtbl, s.Reset,
         s.SetTransform, s.DrawIndexedPrimitive);
}

void setResetCallback(ResetCallback cb) { g_resetCb = cb; }

// Start of a world frame: the game must be drawing into our readable depth
// buffer. If its own one is bound again (it bypassed or outlived our
// substitution), put ours back; anything else is logged once per change.
void checkDepthBinding(IDirect3DDevice9* dev) {
  if (!g_depthTo) return;
  IDirect3DSurface9* cur = nullptr;
  dev->GetDepthStencilSurface(&cur);
  static IDirect3DSurface9* s_lastOdd = nullptr;
  static int s_swaps = 0;
  if (cur == g_depthFrom) {
    oSetDepthStencilSurface(dev, g_depthTo);
    if (s_swaps < 20) {
      ++s_swaps;
      WA_LOG("depth: the game's own depth buffer %p was bound again, our readable one %p put back", cur, g_depthTo);
    }
  } else if (cur != g_depthTo && cur != s_lastOdd) {
    s_lastOdd = cur;
    WA_LOG("depth: unexpected depth buffer %p bound (ours %p, the game's %p)", cur, g_depthTo, g_depthFrom);
  }
  // A depth texture that is still bound for sampling while it is the depth
  // buffer makes DXVK use it read-only: depth tests work, depth writes are
  // dropped - the whole frame keeps the cleared depth (1.0 everywhere: fog
  // over everything, transparents in front of everything). Unbind it.
  if (g_depthTexture) {
    for (DWORD i = 0; i < 16; ++i) {
      IDirect3DBaseTexture9* t = nullptr;
      dev->GetTexture(i, &t);
      if (t == g_depthTexture) {
        dev->SetTexture(i, nullptr);
        static int s_unbound = 0;
        if (s_unbound < 20) {
          ++s_unbound;
          WA_LOG("depth: our depth texture was still bound on sampler %lu at frame start - unbound", i);
        }
      }
      if (t) t->Release();
    }
  }
  if (g_logArmed || g_logActive)
    WA_LOG("depth at frame start: %p (ours %p, the game's %p)", cur, g_depthTo, g_depthFrom);
  if (cur) cur->Release();
}

void setDepthSubstitute(IDirect3DSurface9* from, IDirect3DSurface9* to, IDirect3DBaseTexture9* tex) {
  g_depthFrom = from;
  g_depthTo = to;
  g_depthTexture = tex;
}

HRESULT setDepthStencilRaw(IDirect3DDevice9* dev, IDirect3DSurface9* s) {
  return oSetDepthStencilSurface ? oSetDepthStencilSurface(dev, s) : dev->SetDepthStencilSurface(s);
}

void armFrameLog() { g_logArmed = true; }
bool frameLoggedThisFrame() { return g_loggedThisFrame; }
bool frameLogActiveNow() { return g_logActive; }

void setWaterCallback(WaterCallback cb) { g_waterCb = cb; }
void setCasterCallback(CasterCallback cb) { g_casterCb = cb; }
const float* vsConstants(int& count) {
  count = g_vsHigh;
  return &g_vsConst[0][0];
}
const float* vsConstantsTakeDirty(int& lo, int& hi, int& high) {
  lo = g_vsDirtyLo;
  hi = g_vsDirtyHi;
  high = g_vsHigh;
  g_vsDirtyLo = kVsMirror;
  g_vsDirtyHi = 0;
  return &g_vsConst[0][0];
}
void setBlobCallback(BlobCallback cb) { g_blobCb = cb; }
void setTextCallback(TextCallback cb) { g_textCb = cb; }
void setWaterDoneCallback(WaterDoneCallback cb) { g_waterDoneCb = cb; }
void setOpaqueDoneCallback(OpaqueDoneCallback cb) { g_opaqueDoneCb = cb; }
void setBeforeWaterCallback(BeforeWaterCallback cb) { g_beforeWaterCb = cb; }

void worldBegin() {
  g_capture.beginFrame();
  ++g_capture.frameId;
  g_bedDone = false;
  g_opaqueModelSeen = g_opaqueDone = false;
  g_waterSeen = g_waterDone = false;
  g_waterAfter = 0;
  g_loggedThisFrame = false;
  g_fogTallyN = 0;
  g_waterDraws = 0;
  g_viewTallyN = 0;
  g_bandDirty = true;  // the first draw re-registers the current band
  if (g_logArmed) {
    g_logArmed = false;
    g_logActive = true;
    g_logDraws = 0;
    g_vsDrawsLogged = 0;
    WA_LOG("==== frame log begin (RenderWorld) ====");
  }
}

// The camera rotation from the draws so far (mid-frame passes; worldEnd decides
// again with the whole frame).
bool rotationSoFar() {
  WorldCapture& c = g_capture;
  int bestView = -1;
  for (int i = 0; i < g_viewTallyN; ++i)
    if (bestView < 0 || g_viewTally[i].draws > g_viewTally[bestView].draws) bestView = i;
  if (bestView < 0) return false;
  c.viewRotation = g_viewTally[bestView].m;
  c.haveRotation = true;
  if (g_viewTally[bestView].haveFull) {
    c.fullView = g_viewTally[bestView].full;
    c.haveFullView = true;
  }
  return true;
}

void worldEnd() {
  WorldCapture& c = g_capture;
  int bestView = -1;
  for (int i = 0; i < g_viewTallyN; ++i)
    if (bestView < 0 || g_viewTally[i].draws > g_viewTally[bestView].draws) bestView = i;
  if (bestView >= 0) {
    c.viewRotation = g_viewTally[bestView].m;
    c.haveRotation = true;
    if (g_viewTally[bestView].haveFull) {
      c.fullView = g_viewTally[bestView].full;
      c.haveFullView = true;
    }
  }
  int best = -1;
  for (int i = 0; i < g_fogTallyN; ++i)
    if (best < 0 || g_fogTally[i].count > g_fogTally[best].count) best = i;
  if (best >= 0) {
    c.fogColor = g_fogTally[best].color;
    c.haveFog = true;
  }

  // Camera of the last frames (frame log): does it jump between frames? A
  // depth / colour mismatch that looks like the depth of another camera
  // (Booty Bay pier, camera pushed in by collision) would show here.
  struct CamHist {
    unsigned frame;
    float yaw, pitch;
    game::Vec3 pos;
    bool havePos;
  };
  static CamHist s_camHist[8];
  static int s_camHistN = 0, s_camHistAt = 0;
  {
    CamHist& h = s_camHist[s_camHistAt];
    const D3DMATRIX& r = c.viewRotation;  // row vectors: the forward axis in world space is column 3
    h.frame = c.frameId;
    h.yaw = std::atan2(r._23, r._13) * 57.2957795f;
    h.pitch = std::asin(r._33 < -1.f ? -1.f : (r._33 > 1.f ? 1.f : r._33)) * 57.2957795f;
    h.havePos = game::cameraPosition(h.pos);
    s_camHistAt = (s_camHistAt + 1) % 8;
    if (s_camHistN < 8) ++s_camHistN;
  }

  if (!g_logActive) return;
  for (int k = s_camHistN - 1; k >= 0; --k) {
    const CamHist& h = s_camHist[(s_camHistAt - 1 - k + 16) % 8];
    WA_LOG("camera history: frame %u yaw %.3f pitch %.3f pos (%.3f %.3f %.3f)%s", h.frame, h.yaw, h.pitch, h.pos.x,
           h.pos.y, h.pos.z, h.havePos ? "" : " (no camera object)");
  }
  g_logActive = false;
  g_loggedThisFrame = true;
  WA_LOG("==== frame log end: %d draws inside RenderWorld, %d water surfaces given depth ====", g_logDraws,
         g_waterDraws);
    if (g_waterAfter) WA_LOG("  %d water draws came after the water pass (not covered)", g_waterAfter);
  WA_LOG("capture: rotation=%d fullView=%d viewport=%d sun=%d fog=%d bands=%d", c.haveRotation, c.haveFullView,
         c.haveViewport, c.haveSun, c.haveFog, c.bandCount);
  for (int i = 0; i < g_viewTallyN; ++i) {
    WA_LOG("  view rotation candidate %d: %d draws%s", i, g_viewTally[i].draws, i == bestView ? " (chosen)" : "");
    logMatrix("    ", g_viewTally[i].m);
  }
  logMatrix("view rotation", c.viewRotation);
  logMatrix("full view", c.fullView);
  for (int i = 0; i < c.bandCount; ++i) {
    WA_LOG("  band %d: z %.4f-%.4f", i, c.bands[i].minZ, c.bands[i].maxZ);
    logMatrix("    projection", c.bands[i].proj);
  }
  WA_LOG("  viewport %lu,%lu %lux%lu z%.4f-%.4f", c.viewport.X, c.viewport.Y, c.viewport.Width, c.viewport.Height,
         c.viewport.MinZ, c.viewport.MaxZ);
  WA_LOG("  sun dir (%.3f %.3f %.3f) diffuse (%.2f %.2f %.2f)", c.sunDirection.x, c.sunDirection.y,
         c.sunDirection.z, c.sunDiffuse.r, c.sunDiffuse.g, c.sunDiffuse.b);
  for (int i = 0; i < g_fogTallyN; ++i)
    WA_LOG("  fog colour %08lX used by %d draws", g_fogTally[i].color, g_fogTally[i].count);
  for (int i = 0; i < c.bodyCount; ++i)
    WA_LOG("  sky body %d at camera-space (%.2f %.2f %.2f)", i, c.bodies[i].x, c.bodies[i].y, c.bodies[i].z);
  WA_LOG("  fog start %.1f end %.1f", c.fogStart, c.fogEnd);
  {
    game::UnitInfo units[64];
    int n = game::listUnits(units, 64);
    game::Vec3 cam{};
    bool haveCam = game::cameraPosition(cam);
    WA_LOG("  %d units (camera %.2f %.2f %.2f)", n, cam.x, cam.y, cam.z);
    for (int i = 0; i < n; ++i)
      WA_LOG("  unit %2d type %d at (%.2f %.2f %.2f) radius %.2f, camera-relative (%.2f %.2f %.2f)", i, units[i].type,
             units[i].pos.x, units[i].pos.y, units[i].pos.z, units[i].radius, units[i].pos.x - cam.x,
             units[i].pos.y - cam.y, units[i].pos.z - cam.z);
    (void)haveCam;
  }
}

}  // namespace wa
