// Glow, step 4: the half-size result, tent-upsampled, added over the frame
// (ONE / ONE), or shown alone in debug view 9.
float4 c_ap0 : register(c0);  // glow 1/w, 1/h; destination 1/w, 1/h
float4 c_ap1 : register(c1);  // intensity, 0, 0, 0
sampler2D s_glow : register(s0);  // half-size glow, linear

float4 main(float2 vpos : VPOS) : COLOR0 {
  float2 uv = (vpos + 0.5) * c_ap0.zw;
  float2 o = c_ap0.xy * 0.5;
  float3 g = tex2Dlod(s_glow, float4(uv + float2(-o.x, -o.y), 0, 0)).rgb + tex2Dlod(s_glow, float4(uv + float2(o.x, -o.y), 0, 0)).rgb +
             tex2Dlod(s_glow, float4(uv + float2(-o.x, o.y), 0, 0)).rgb + tex2Dlod(s_glow, float4(uv + float2(o.x, o.y), 0, 0)).rgb;
  return float4(g * 0.25 * c_ap1.x, 1.0);
}
