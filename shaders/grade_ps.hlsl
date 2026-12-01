// Colour grading over the world (not the UI), last pass of the frame:
// glow added in float, exposure, white balance, contrast, saturation, then a
// filmic shoulder that rolls the highlights off instead of clipping them.
// The game's frame is 8 bits per channel: clipped highlights stay flat, but
// they turn soft and our own additions (haze, GI, glow) no longer burn out.
float4 c_g0 : register(c0);  // exposure (linear multiplier), contrast, saturation, highlight amount
float4 c_g1 : register(c1);  // white balance r, g, b, shoulder start
float4 c_g2 : register(c2);  // glow 1/w, 1/h, glow intensity (0 = none), 0
float4 c_g3 : register(c3);  // frame 1/w, 1/h, 0, 0
sampler2D s_scene : register(s0);  // copy of the frame, point
sampler2D s_glow : register(s1);   // half-size glow, linear

float3 shoulder(float3 x, float knee) {
  // identity below the knee, then an exponential roll-off that approaches 1
  float3 over = max(x - knee, 0.0);
  float span = 1.0 - knee;
  return min(x, knee) + span * (1.0 - exp(-over / span));
}

float4 main(float2 vpos : VPOS) : COLOR0 {
  float2 uv = (vpos + 0.5) * c_g3.xy;
  float3 c = tex2Dlod(s_scene, float4(uv, 0, 0)).rgb;
  if (c_g2.z > 0.0) {
    float2 o = c_g2.xy * 0.5;
    float3 g = tex2Dlod(s_glow, float4(uv + float2(-o.x, -o.y), 0, 0)).rgb + tex2Dlod(s_glow, float4(uv + float2(o.x, -o.y), 0, 0)).rgb +
               tex2Dlod(s_glow, float4(uv + float2(-o.x, o.y), 0, 0)).rgb + tex2Dlod(s_glow, float4(uv + float2(o.x, o.y), 0, 0)).rgb;
    c += g * 0.25 * c_g2.z;
  }
  c *= c_g0.x * c_g1.rgb;
  c = max((c - 0.5) * c_g0.y + 0.5, 0.0);
  float l = dot(c, float3(0.2126, 0.7152, 0.0722));
  c = max(lerp(l.xxx, c, c_g0.z), 0.0);
  c = lerp(saturate(c), shoulder(c, c_g1.w), c_g0.w);
  return float4(c, 1.0);
}
