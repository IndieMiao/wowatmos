// Glow, step 3: upsample the smaller level with a 3x3 tent and blend it over
// this level: lerp(this, smaller, scatter). A larger scatter (the radius
// setting) lets the wide, soft levels dominate.
float4 c_up0 : register(c0);  // smaller level 1/w, 1/h; destination 1/w, 1/h
float4 c_up1 : register(c1);  // scatter, 0, 0, 0
sampler2D s_small : register(s0);  // the upsampled chain so far (smaller), linear
sampler2D s_this : register(s1);   // this level of the downsample chain, linear

float4 main(float2 vpos : VPOS) : COLOR0 {
  float2 uv = (vpos + 0.5) * c_up0.zw;
  float2 o = c_up0.xy;
  float3 s = tex2Dlod(s_small, float4(uv, 0, 0)).rgb * 4.0;
  s += (tex2Dlod(s_small, float4(uv + float2(-o.x, 0), 0, 0)).rgb + tex2Dlod(s_small, float4(uv + float2(o.x, 0), 0, 0)).rgb +
        tex2Dlod(s_small, float4(uv + float2(0, -o.y), 0, 0)).rgb + tex2Dlod(s_small, float4(uv + float2(0, o.y), 0, 0)).rgb) * 2.0;
  s += tex2Dlod(s_small, float4(uv + float2(-o.x, -o.y), 0, 0)).rgb + tex2Dlod(s_small, float4(uv + float2(o.x, -o.y), 0, 0)).rgb +
       tex2Dlod(s_small, float4(uv + float2(-o.x, o.y), 0, 0)).rgb + tex2Dlod(s_small, float4(uv + float2(o.x, o.y), 0, 0)).rgb;
  s /= 16.0;
  float3 here = tex2Dlod(s_this, float4(uv, 0, 0)).rgb;
  return float4(lerp(here, s, c_up1.x), 1.0);
}
