/* Computes IDirect3DDevice9 vtable slots from the SDK's C interface definition,
   so no slot number is ever typed by hand. */
#define CINTERFACE
#define COBJMACROS
#include <stddef.h>
#include <d3d9.h>

#include "vtbl_index.h"

#define SLOT(m) (int)(offsetof(IDirect3DDevice9Vtbl, m) / sizeof(void*))

const struct DeviceSlots g_deviceSlots = {
  SLOT(Reset),
  SLOT(SetRenderTarget),
  SLOT(SetDepthStencilSurface),
  SLOT(Clear),
  SLOT(SetTransform),
  SLOT(SetViewport),
  SLOT(SetLight),
  SLOT(SetRenderState),
  SLOT(SetVertexShaderConstantF),
  SLOT(SetVertexShader),
  SLOT(DrawPrimitive),
  SLOT(DrawIndexedPrimitive),
  SLOT(DrawPrimitiveUP),
  SLOT(DrawIndexedPrimitiveUP),
};
