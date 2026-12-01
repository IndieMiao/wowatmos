// Glow, step 1: bright pass at half size from the half-size copy of the frame.
// Soft threshold (a knee around the threshold, as in Unity / UE bloom), a
// Karis-style average against single bright pixels, names left out.
float4 c_pre0 : register(c0);  // threshold, knee, 1/w, 1/h (source = destination size)
float4 c_pre1 : register(c1);  // name mask valid, sky weight, 0, 0
sampler2D s_src : register(s0);   // half-size copy of the frame, linear
sampler2D s_depth : register(s1); // full-size depth (INTZ), point: sky = beyond the world and far terrain bands
sampler2D s_mask : register(s4);  // full-size mask, g = name text

float3 karis(float3 c) { return c / (1.0 + max(c.r, max(c.g, c.b))); }

float4 main(float2 vpos : VPOS) : COLOR0 {
  float2 uv = (vpos + 0.5) * c_pre0.zw;
  float2 o = 0.5 * c_pre0.zw;
  float3 a = tex2Dlod(s_src, float4(uv + float2(-o.x, -o.y), 0, 0)).rgb;
  float3 b = tex2Dlod(s_src, float4(uv + float2(o.x, -o.y), 0, 0)).rgb;
  float3 c = tex2Dlod(s_src, float4(uv + float2(-o.x, o.y), 0, 0)).rgb;
  float3 d = tex2Dlod(s_src, float4(uv + float2(o.x, o.y), 0, 0)).rgb;
  float wa = 1.0 / (1.0 + max(a.r, max(a.g, a.b))), wb = 1.0 / (1.0 + max(b.r, max(b.g, b.b)));
  float wc = 1.0 / (1.0 + max(c.r, max(c.g, c.b))), wd = 1.0 / (1.0 + max(d.r, max(d.g, d.b)));
  float3 col = (a * wa + b * wb + c * wc + d * wd) / (wa + wb + wc + wd);

  float br = max(col.r, max(col.g, col.b));
  float knee = c_pre0.y;
  float rq = clamp(br - c_pre0.x + knee, 0.0, 2.0 * knee);
  rq = rq * rq / (4.0 * knee + 1e-4);
  col *= max(rq, br - c_pre0.x) / max(br, 1e-4);
  if (c_pre1.x > 0.5) col *= 1.0 - tex2Dlod(s_mask, float4(uv, 0, 0)).g;
  float depth = tex2Dlod(s_depth, float4(uv, 0, 0)).r;
  if (depth > 0.965) col *= c_pre1.y;  // sky dome and the sun / moon
  return float4(col, 1.0);
}
