#pragma once

#ifdef __cplusplus
extern "C" {
#endif

struct DeviceSlots {
  int Reset;
  int SetRenderTarget;
  int SetDepthStencilSurface;
  int Clear;
  int SetTransform;
  int SetViewport;
  int SetLight;
  int SetRenderState;
  int SetVertexShaderConstantF;
  int SetVertexShader;
  int DrawPrimitive;
  int DrawIndexedPrimitive;
  int DrawPrimitiveUP;
  int DrawIndexedPrimitiveUP;
};

extern const struct DeviceSlots g_deviceSlots;

#ifdef __cplusplus
}
#endif
