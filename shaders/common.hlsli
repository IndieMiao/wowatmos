// Constant register layout shared with renderer.cpp (keep the two in sync).
//
// c0..c2   rows of the inverse view rotation (view space -> world directions)
// c3       xyz camera position (world, yards), w time in seconds
// c4       world viewport x, y, width, height (pixels)
// c5       depth texture width, height, 1/width, 1/height
// c6       x debug view, y number of depth bands, z yards under the base where fog stops thickening, w name mask valid
// c7       fog: density, falloff, base height (world z), start distance
// c8       fog: max opacity, max distance, sky distance, sun g (HG anisotropy)
// c9       fog colour rgb
// c10      sun direction xyz (toward the sun, normalised), sun scatter strength
// c11      sun colour rgb, sun visibility (0 below the horizon .. 1)
// c18      second fog layer: density, falloff, base height (world z), horizon band strength (x presence)
// c19      haze: far / near brightness ratio, 1 / sin(horizon width), desaturation, haze distance
// c12..c17 depth bands, two registers each:
//            (viewport MinZ, MaxZ, proj _33, proj _43), (proj _11, _22, _31, _32)
//          band 0 is the main world band (its projection also gives sky directions)

float4 c_invViewRot[3] : register(c0);
float4 c_camera : register(c3);
float4 c_viewport : register(c4);
float4 c_target : register(c5);
float4 c_misc : register(c6);
float4 c_fog0 : register(c7);
float4 c_fog1 : register(c8);
float4 c_fogColor : register(c9);
float4 c_sunDir : register(c10);
float4 c_sunColor : register(c11);
float4 c_band[6] : register(c12);
float4 c_fog2 : register(c18);
float4 c_haze : register(c19);
float4 c_hazeGround : register(c36);  // horizon band on far surfaces: strength, 1 / distance where it is full; cap on sun light added
float4 c_waterHaze : register(c37);   // water: deep colour fade toward the haze with distance, reflection brightness

// The haze colour far away (aerial perspective: brighter, greyer than near fog).
float3 farHazeColor() {
  float3 h = c_fogColor.rgb;
  h = lerp(h, dot(h, float3(0.299, 0.587, 0.114)).xxx, c_haze.z);
  return h * c_haze.x;
}

// The bright band at the horizon for a world direction (1 at the horizon).
float horizonBand(float3 dirWorld) {
  return exp(-max(dirWorld.z, 0.0) * c_haze.y) * c_fog2.w;
}
float4 c_rays : register(c20);     // rgb = god ray colour x intensity (0 = none this frame)
float4 c_sunScreen : register(c21);  // sun position (render target uv), aspect, rays valid
sampler2D s_rays : register(s1);   // quarter-size god rays
float4 c_noise0 : register(c22);   // 1/(patch size * 8), flatten, amount, detail weight
float4 c_noise1 : register(c23);   // wind drift xyz (texture units)
float4 c_noise2 : register(c24);   // patch edge half width, fog-top swing (yards), resolved distance (yards), haze share
sampler3D s_noise : register(s2);  // 64^3 tileable noise: r patches (8 cells), g detail (16), b banks (4), a warp (8)

sampler2D s_depth : register(s0);  // INTZ depth, point sampled
sampler2D s_mask : register(s4);   // r = water surfaces, g = name text (when c_misc.w = 1)

// 1 where the game drew a unit's name: the fog keeps off it
float nameCover(float2 vpos) {
  if (c_misc.w < 0.5) return 0.0;
  return tex2Dlod(s_mask, float4((vpos + 0.5) * c_target.zw, 0, 0)).g;
}

// Hardware depth at a screen pixel. vpos = pixel coordinates (VPOS, integer centres).
float sampleDepth(float2 vpos) {
  float2 uv = (vpos + 0.5) * c_target.zw;
  return tex2Dlod(s_depth, float4(uv, 0, 0)).r;
}

float2 pixelToNdc(float2 vpos) {
  // D3D9 maps NDC -1..1 to pixel centres 0..width (pixel i centre = 2i/W - 1)
  float2 local = (vpos - c_viewport.xy) / c_viewport.zw;
  return float2(local.x * 2.0 - 1.0, 1.0 - local.y * 2.0);
}

// View-space position of the surface at a pixel. The client draws the world in
// depth bands (different viewport depth ranges and projections); the band whose
// range holds the depth value decodes it. Returns false for the sky.
bool viewFromDepth(float2 ndc, float depth, out float3 viewPos) {
  viewPos = float3(0, 0, 0);
  bool found = false;
  [unroll] for (int i = 0; i < 3; ++i) {
    float4 a = c_band[i * 2];
    float4 b = c_band[i * 2 + 1];
    if (!found && i < c_misc.y && depth >= a.x - 1e-5 && depth <= a.y + 1e-5) {
      float zn = (depth - a.x) / (a.y - a.x);
      // row-vector perspective: z_ndc = _33 + _43 / z_view
      float zv = a.w / (zn - a.z);
      viewPos = float3((ndc.x - b.z) * zv / b.x, (ndc.y - b.w) * zv / b.y, zv);
      found = zv > 0.0;
    }
  }
  return found;
}

// Unit view ray through a pixel (world space).
float3 worldRay(float2 ndc) {
  float4 b = c_band[1];
  float3 v = float3((ndc.x - b.z) / b.x, (ndc.y - b.w) / b.y, 1.0);
  float3 w = v.x * c_invViewRot[0].xyz + v.y * c_invViewRot[1].xyz + v.z * c_invViewRot[2].xyz;
  return normalize(w);
}

float3 viewToWorldDir(float3 v) {
  return v.x * c_invViewRot[0].xyz + v.y * c_invViewRot[1].xyz + v.z * c_invViewRot[2].xyz;
}
