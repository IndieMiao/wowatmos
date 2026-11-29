// Constant register layout shared with renderer.cpp (keep the two in sync).
//
// c0..c3   rows of inverse(View * Projection): clip-space point -> world (row-vector convention)
// c4       xyz camera position (world, yards), w time in seconds
// c5       viewport x, y, width, height (pixels)
// c6       render target width, height, 1/width, 1/height
// c7       viewport MinZ, MaxZ - MinZ, debug view, 0
// c8       fog: density, falloff, base height (world z), start distance
// c9       fog: max opacity, max distance, sky distance, sun g (HG anisotropy)
// c10      fog colour rgb, unused
// c11      sun direction xyz (toward the sun, normalised), sun scatter strength
// c12      sun colour rgb, sun visibility (0 below the horizon .. 1)

float4 c_invViewProj[4] : register(c0);
float4 c_camera : register(c4);
float4 c_viewport : register(c5);
float4 c_target : register(c6);
float4 c_depthRange : register(c7);
float4 c_fog0 : register(c8);
float4 c_fog1 : register(c9);
float4 c_fogColor : register(c10);
float4 c_sunDir : register(c11);
float4 c_sunColor : register(c12);

sampler2D s_depth : register(s0);  // INTZ copy of the game's depth, point sampled

// Hardware depth at a screen pixel. vpos = pixel coordinates (VPOS, integer centres).
float sampleDepth(float2 vpos) {
  float2 uv = (vpos + 0.5) * c_target.zw;
  return tex2Dlod(s_depth, float4(uv, 0, 0)).r;
}

// World position of the surface at a pixel with the given hardware depth.
float3 worldFromDepth(float2 vpos, float depth) {
  // D3D9 maps NDC -1..1 to pixel centres 0..width (pixel i centre = 2i/W - 1)
  float2 local = (vpos - c_viewport.xy) / c_viewport.zw;
  float4 clip;
  clip.x = local.x * 2.0 - 1.0;
  clip.y = 1.0 - local.y * 2.0;
  clip.z = (depth - c_depthRange.x) / c_depthRange.y;
  clip.w = 1.0;
  float4 w = clip.x * c_invViewProj[0] + clip.y * c_invViewProj[1] + clip.z * c_invViewProj[2] + c_invViewProj[3];
  return w.xyz / w.w;
}
