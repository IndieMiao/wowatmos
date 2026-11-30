// God rays (crepuscular rays), screen space, at quarter resolution.
// Each pixel marches toward the sun's screen position over the depth buffer and
// sums the sky it sees near the sun; whatever stands in front of the sky
// (mountains, trees, buildings) leaves dark shafts in the sum.
// Output: r = ray brightness 0..1. The fog pass adds it, tinted with the sun colour.
//
// c0  sun position (render target uv), march length (share of the way to the sun), decay per sample
// c1  1/rays width, 1/rays height, render target aspect (w/h), glow radius (in screen heights)
// c2  first depth value that counts as sky, 1/sum of the decay weights, 0, 0

float4 c_ray0 : register(c0);
float4 c_ray1 : register(c1);
float4 c_ray2 : register(c2);

sampler2D s_depth : register(s0);  // INTZ depth, point sampled

#define NUM_SAMPLES 48

float4 main(float2 vpos : VPOS) : COLOR0 {
  float2 uv = (vpos + 0.5) * c_ray1.xy;
  float2 sun = c_ray0.xy;
  float2 delta = (uv - sun) * (c_ray0.z / NUM_SAMPLES);

  // per-pixel start offset (interleaved gradient noise) hides the sample banding
  float noise = frac(52.9829189 * frac(dot(vpos, float2(0.06711056, 0.00583715))));
  float2 t = uv - delta * noise;

  float illum = 1.0;
  float sum = 0.0;
  [loop] for (int i = 0; i < NUM_SAMPLES; ++i) {
    float d = tex2Dlod(s_depth, float4(t, 0, 0)).r;
    float skyMask = d >= c_ray2.x ? 1.0 : 0.0;
    float2 dd = (t - sun) * float2(c_ray1.z, 1.0);
    float glow = saturate(1.0 - length(dd) / c_ray1.w);
    sum += skyMask * glow * glow * illum;
    illum *= c_ray0.w;
    t -= delta;
  }
  float v = saturate(sum * c_ray2.y);
  return float4(v, v, v, 1.0);
}
