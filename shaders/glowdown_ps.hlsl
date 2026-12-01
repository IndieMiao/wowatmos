// Glow, step 2: 13-tap downsample (Jimenez, "Next generation post processing in
// Call of Duty: Advanced Warfare"), one mip level down.
float4 c_down : register(c0);  // source 1/w, 1/h, destination 1/w, 1/h
sampler2D s_src : register(s0);  // previous level, linear

float3 t(float2 uv, float2 o) { return tex2Dlod(s_src, float4(uv + o * c_down.xy, 0, 0)).rgb; }

float4 main(float2 vpos : VPOS) : COLOR0 {
  float2 uv = (vpos + 0.5) * c_down.zw;
  float3 a = t(uv, float2(-2, -2)), b = t(uv, float2(0, -2)), c = t(uv, float2(2, -2));
  float3 d = t(uv, float2(-1, -1)), e = t(uv, float2(1, -1));
  float3 f = t(uv, float2(-2, 0)), g = t(uv, float2(0, 0)), h = t(uv, float2(2, 0));
  float3 i = t(uv, float2(-1, 1)), j = t(uv, float2(1, 1));
  float3 k = t(uv, float2(-2, 2)), l = t(uv, float2(0, 2)), m = t(uv, float2(2, 2));
  float3 r = (d + e + i + j) * 0.125;
  r += (a + b + g + f) * 0.03125;
  r += (b + c + h + g) * 0.03125;
  r += (f + g + l + k) * 0.03125;
  r += (g + h + m + l) * 0.03125;
  return float4(r, 1.0);
}
