#include "device_hooks.h"

#include <windows.h>

#include <cmath>
#include <cstring>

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
SetTransformFn oSetTransform = nullptr;
SetViewportFn oSetViewport = nullptr;
SetLightFn oSetLight = nullptr;
SetRenderStateFn oSetRenderState = nullptr;
DrawPrimitiveFn oDrawPrimitive = nullptr;
DrawIndexedPrimitiveFn oDrawIndexedPrimitive = nullptr;
DrawPrimitiveUPFn oDrawPrimitiveUP = nullptr;
DrawIndexedPrimitiveUPFn oDrawIndexedPrimitiveUP = nullptr;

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
  IDirect3DBaseTexture9* tex0 = nullptr;
  D3DMATRIX world{}, view{}, proj{};
  D3DVIEWPORT9 vp{};

  dev->GetFVF(&fvf);
  dev->GetVertexDeclaration(&decl);
  dev->GetVertexShader(&vs);
  dev->GetPixelShader(&ps);
  dev->GetRenderTarget(0, &rt);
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

  WA_LOG("draw %4d %-6s %-9s prims=%-5u verts=%-5u fvf=%03X decl=%p vs=%p ps=%p rt=%p tex0=%p "
         "z=%lu zw=%lu ab=%lu(%lu,%lu) at=%lu/%lu fog=%lu cull=%lu light=%lu proj=%s "
         "world.T=(%.1f %.1f %.1f) view.T=(%.1f %.1f %.1f) vp=%lu,%lu %lux%lu z%.2f-%.2f",
         g_logDraws, kind, primName(type), prims, verts, fvf, decl, vs, ps, rt, tex0,
         z, zw, ab, src, dst, at, aref, fog, cull, light, isPerspective(proj) ? "persp" : "ortho",
         world._41, world._42, world._43, view._41, view._42, view._43,
         vp.X, vp.Y, vp.Width, vp.Height, vp.MinZ, vp.MaxZ);

  if (decl) decl->Release();
  if (vs) vs->Release();
  if (ps) ps->Release();
  if (rt) rt->Release();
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
  if (g_inWorld && !g_internal && m) {
    if (t == D3DTS_VIEW) {
      g_capture.view = *m;
      g_capture.haveView = true;
    } else if (t == D3DTS_PROJECTION && isPerspective(*m)) {
      g_capture.proj = *m;
      g_capture.haveProj = true;
    }
    if (g_logActive && (t == D3DTS_VIEW || t == D3DTS_PROJECTION)) {
      logMatrix(t == D3DTS_VIEW ? "SetTransform VIEW" : "SetTransform PROJECTION", *m);
    }
  }
  return oSetTransform(self, t, m);
}

HRESULT STDMETHODCALLTYPE hkSetViewport(IDirect3DDevice9* self, const D3DVIEWPORT9* vp) {
  if (g_inWorld && !g_internal && vp) {
    g_capture.viewport = *vp;
    g_capture.haveViewport = true;
    if (g_logActive) WA_LOG("SetViewport %lu,%lu %lux%lu z%.2f-%.2f", vp->X, vp->Y, vp->Width, vp->Height, vp->MinZ, vp->MaxZ);
  }
  return oSetViewport(self, vp);
}

HRESULT STDMETHODCALLTYPE hkSetLight(IDirect3DDevice9* self, DWORD idx, const D3DLIGHT9* l) {
  if (g_inWorld && !g_internal && l) {
    if (l->Type == D3DLIGHT_DIRECTIONAL) {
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
  if (g_inWorld && !g_internal) {
    switch (s) {
      case D3DRS_FOGCOLOR:
        g_capture.fogColor = v;
        g_capture.haveFog = true;
        break;
      case D3DRS_FOGSTART: g_capture.fogStart = dwordToFloat(v); break;
      case D3DRS_FOGEND: g_capture.fogEnd = dwordToFloat(v); break;
      default: break;
    }
  }
  return oSetRenderState(self, s, v);
}

HRESULT STDMETHODCALLTYPE hkDrawPrimitive(IDirect3DDevice9* self, D3DPRIMITIVETYPE t, UINT start, UINT prims) {
  if (g_logActive && !g_internal) logDraw(self, "DP", t, prims, 0);
  return oDrawPrimitive(self, t, start, prims);
}

HRESULT STDMETHODCALLTYPE hkDrawIndexedPrimitive(IDirect3DDevice9* self, D3DPRIMITIVETYPE t, INT base, UINT minIdx,
                                                 UINT nv, UINT start, UINT prims) {
  if (g_logActive && !g_internal) logDraw(self, "DIP", t, prims, nv);
  return oDrawIndexedPrimitive(self, t, base, minIdx, nv, start, prims);
}

HRESULT STDMETHODCALLTYPE hkDrawPrimitiveUP(IDirect3DDevice9* self, D3DPRIMITIVETYPE t, UINT prims, const void* data,
                                            UINT stride) {
  if (g_logActive && !g_internal) logDraw(self, "DPUP", t, prims, 0);
  return oDrawPrimitiveUP(self, t, prims, data, stride);
}

HRESULT STDMETHODCALLTYPE hkDrawIndexedPrimitiveUP(IDirect3DDevice9* self, D3DPRIMITIVETYPE t, UINT minIdx, UINT nv,
                                                   UINT prims, const void* idx, D3DFORMAT fmt, const void* data,
                                                   UINT stride) {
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
  if (vtbl == s_vtbl) return;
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
  patchSlot(vtbl, s.DrawPrimitive, &hkDrawPrimitive, oDrawPrimitive);
  patchSlot(vtbl, s.DrawIndexedPrimitive, &hkDrawIndexedPrimitive, oDrawIndexedPrimitive);
  patchSlot(vtbl, s.DrawPrimitiveUP, &hkDrawPrimitiveUP, oDrawPrimitiveUP);
  patchSlot(vtbl, s.DrawIndexedPrimitiveUP, &hkDrawIndexedPrimitiveUP, oDrawIndexedPrimitiveUP);
  WA_LOG("hooks: device %p vtable %p hooked (Reset slot %d, SetTransform slot %d, DIP slot %d)", dev, vtbl, s.Reset,
         s.SetTransform, s.DrawIndexedPrimitive);
}

void setResetCallback(ResetCallback cb) { g_resetCb = cb; }

void setDepthSubstitute(IDirect3DSurface9* from, IDirect3DSurface9* to) {
  g_depthFrom = from;
  g_depthTo = to;
}

HRESULT setDepthStencilRaw(IDirect3DDevice9* dev, IDirect3DSurface9* s) {
  return oSetDepthStencilSurface ? oSetDepthStencilSurface(dev, s) : dev->SetDepthStencilSurface(s);
}

void armFrameLog() { g_logArmed = true; }
bool frameLogActive() { return g_logActive; }

void frameLogBegin() {
  if (!g_logArmed) return;
  g_logArmed = false;
  g_logActive = true;
  g_logDraws = 0;
  WA_LOG("==== frame log begin (RenderWorld) ====");
}

void frameLogEnd() {
  if (!g_logActive) return;
  g_logActive = false;
  WA_LOG("==== frame log end: %d draws inside RenderWorld ====", g_logDraws);
  const WorldCapture& c = g_capture;
  WA_LOG("capture: view=%d proj=%d viewport=%d sun=%d fog=%d", c.haveView, c.haveProj, c.haveViewport, c.haveSun,
         c.haveFog);
  logMatrix("captured VIEW", c.view);
  logMatrix("captured PROJECTION", c.proj);
  WA_LOG("  viewport %lu,%lu %lux%lu z%.2f-%.2f", c.viewport.X, c.viewport.Y, c.viewport.Width, c.viewport.Height,
         c.viewport.MinZ, c.viewport.MaxZ);
  WA_LOG("  sun dir (%.3f %.3f %.3f) diffuse (%.2f %.2f %.2f)", c.sunDirection.x, c.sunDirection.y,
         c.sunDirection.z, c.sunDiffuse.r, c.sunDiffuse.g, c.sunDiffuse.b);
  WA_LOG("  fog color %08lX start %.1f end %.1f", c.fogColor, c.fogStart, c.fogEnd);
}

}  // namespace wa
