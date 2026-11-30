// God rays (crepuscular rays), screen space, at quarter resolution.
// Each pixel marches toward the sun's screen position over the depth buffer and
// sums the sky it sees close (in angle) to the sun; whatever stands in front of
// the sky (mountains, trees, buildings) leaves dark shafts in the sum.
// The sun may be far off screen: the march then runs along nearly parallel lines
// in the sun's direction, so the shafts keep pointing at the real sun.
// Output: r = ray brightness 0..1. The fog pass adds it, tinted with the sun colour.
//
// c0  sun position (render target uv, may be far outside 0..1), march length (share), decay per sample
// c1  1/rays width, 1/rays height, max march (uv units), cos(glow angle)
// c2  first depth value that counts as sky, 1/sum of the decay weights, 0, 0
// c3  sun direction in view space (normalised)
// c4  main projection _11, _22, _31, _32
// c5  world viewport x, y, width, height (pixels)
// c6  1/render target width, 1/render target height

float4 c_ray0 : register(c0);
float4 c_ray1 : register(c1);
float4 c_ray2 : register(c2);
float4 c_sunView : register(c3);
float4 c_proj : register(c4);
float4 c_vp : register(c5);
float4 c_rt : register(c6);

sampler2D s_depth : register(s0);  // INTZ depth, point sampled

#define NUM_SAMPLES 48

// how close (in angle) the view ray through a screen uv is to the sun: 0..1
float sunGlow(float2 uv) {
  float2 px = uv / c_rt.xy - 0.5;
  float2 local = (px - c_vp.xy) / c_vp.zw;
  float2 ndc = float2(local.x * 2.0 - 1.0, 1.0 - local.y * 2.0);
  float3 v = normalize(float3((ndc.x - c_proj.z) / c_proj.x, (ndc.y - c_proj.w) / c_proj.y, 1.0));
  float g = saturate((dot(v, c_sunView.xyz) - c_ray1.w) / (1.0 - c_ray1.w));
  return g * g;
}

float4 main(float2 vpos : VPOS) : COLOR0 {
  float2 uv = (vpos + 0.5) * c_ray1.xy;
  float2 toSun = c_ray0.xy - uv;
  float len = max(length(toSun), 1e-5);
  float march = min(len * c_ray0.z, c_ray1.z);
  float2 delta = toSun / len * (march / NUM_SAMPLES);

  // per-pixel start offset (interleaved gradient noise) hides the sample banding
  float noise = frac(52.9829189 * frac(dot(vpos, float2(0.06711056, 0.00583715))));
  float2 t = uv + delta * noise;

  float illum = 1.0;
  float sum = 0.0;
  [loop] for (int i = 0; i < NUM_SAMPLES; ++i) {
    float d = tex2Dlod(s_depth, float4(t, 0, 0)).r;
    float onScreen = all(t >= 0.0) && all(t <= 1.0) ? 1.0 : 0.0;
    float skyMask = d >= c_ray2.x ? onScreen : 0.0;
    sum += skyMask * sunGlow(t) * illum;
    illum *= c_ray0.w;
    t += delta;
  }
  float v = saturate(sum * c_ray2.y);
  return float4(v, v, v, 1.0);
}
