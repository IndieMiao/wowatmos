// Upsamples the blurred half-size AO to full size (depth-aware: the half-size
// texels whose depth matches this pixel win) and outputs the multiplier
// (blended ZERO / SRCCOLOR), or the AO itself in the debug view.
float4 c_band0 : register(c0);  // main world band: MinZ, MaxZ, _33, _43
float4 c_band1 : register(c1);  // unused here
float4 c_depth : register(c2);  // full depth size w, h, 1/w, 1/h
float4 c_vp : register(c3);     // unused here
float4 c_apply : register(c4);  // half target 1/w, 1/h; strength; depth tolerance
sampler2D s_depth : register(s0);  // INTZ, point
sampler2D s_ao : register(s1);     // half-size AO (r) + view depth (g), point

float4 main(float2 vpos : VPOS) : COLOR0 {
  float d = tex2Dlod(s_depth, float4((vpos + 0.5) * c_depth.zw, 0, 0)).r;
  if (d < c_band0.x - 1e-5 || d > c_band0.y + 1e-5) return float4(1, 1, 1, 1);
  float zn = (d - c_band0.x) / (c_band0.y - c_band0.x);
  float z = c_band0.w / (zn - c_band0.z);
  if (z <= 0.0) return float4(1, 1, 1, 1);

  float2 h = vpos * 0.5;
  float2 base = floor(h - 0.25);
  float2 f = saturate((h - 0.25) - base);
  float inv = 1.0 / (z * c_apply.w + 0.05);
  float sum = 0.0, wsum = 0.0;
  [unroll] for (int j = 0; j < 2; ++j) {
    [unroll] for (int i = 0; i < 2; ++i) {
      float2 s = tex2Dlod(s_ao, float4((base + float2(i, j) + 0.5) * c_apply.xy, 0, 0)).rg;
      float bw = (i == 0 ? 1.0 - f.x : f.x) * (j == 0 ? 1.0 - f.y : f.y) + 1e-3;
      float w = bw * saturate(1.0 - abs(s.g - z) * inv) * (s.g > 0.0 ? 1.0 : 0.0);
      sum += s.r * w;
      wsum += w;
    }
  }
  float ao = wsum > 1e-4 ? sum / wsum : 1.0;
  float m = lerp(1.0, ao, c_apply.z);
  return float4(m, m, m, 1);
}
