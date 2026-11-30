// Depth-aware blur of the half-size AO along one axis (two passes: x then y).
// r = AO, g = view depth (0 = no surface).
float4 c_blur0 : register(c0);  // step per tap (uv) x, y; 1/width, 1/height of the AO target
float4 c_blur1 : register(c1);  // depth tolerance (fraction of the depth), 0, 0, 0
sampler2D s_ao : register(s0);  // half-size AO, point

float4 main(float2 vpos : VPOS) : COLOR0 {
  float2 uv = (vpos + 0.5) * c_blur0.zw;
  float2 c = tex2Dlod(s_ao, float4(uv, 0, 0)).rg;
  if (c.g <= 0.0) return float4(c.r, c.g, 0, 1);
  float inv = 1.0 / (c.g * c_blur1.x + 0.05);
  float sum = c.r, wsum = 1.0;
  [unroll] for (int i = 1; i <= 4; ++i) {
    float g = exp(-float(i * i) / 8.0);
    float2 a = tex2Dlod(s_ao, float4(uv + c_blur0.xy * i, 0, 0)).rg;
    float2 b = tex2Dlod(s_ao, float4(uv - c_blur0.xy * i, 0, 0)).rg;
    float wa = g * saturate(1.0 - abs(a.g - c.g) * inv) * (a.g > 0.0 ? 1.0 : 0.0);
    float wb = g * saturate(1.0 - abs(b.g - c.g) * inv) * (b.g > 0.0 ? 1.0 : 0.0);
    sum += a.r * wa + b.r * wb;
    wsum += wa + wb;
  }
  return float4(sum / wsum, c.g, 0, 1);
}
