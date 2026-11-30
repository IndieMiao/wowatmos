// Upsamples the blurred half-size AO to full size (depth-aware) and lights the
// scene with it:
//  A. multi-bounce AO (Jimenez et al. 2016): bright surfaces lose less light in
//     creases and the occlusion takes their colour, the scene colour standing
//     in for the albedo;
//  B. hemisphere ambient from the bent normal: open, up-facing surfaces get a
//     little more sky light, down-facing / enclosed ones a warm bounce from the
//     sunlit ground, replacing part of the game's flat ambient.
// With the scene copy (c_gi1.w = 1) it writes the final colour; without it, a
// grey multiplier for ZERO / SRCCOLOR blending (AO only).
float4 c_band0 : register(c0);  // main world band: MinZ, MaxZ, _33, _43
float4 c_band1 : register(c1);  // unused here
float4 c_depth : register(c2);  // full depth size w, h, 1/w, 1/h
float4 c_vp : register(c3);     // unused here
float4 c_apply : register(c4);  // half target 1/w, 1/h; AO strength; depth tolerance
float4 c_sky : register(c5);    // sky ambient rgb
float4 c_ground : register(c6); // ground bounce rgb
float4 c_flat : register(c7);   // the game's flat ambient rgb
float4 c_gi1 : register(c8);    // multi-bounce on, ambient strength, debug (1 = AO, 2 = GI gain), scene copy present
sampler2D s_depth : register(s0);  // INTZ, point
sampler2D s_ao : register(s1);     // half-size AO (r), view depth (g), up (b), point
sampler2D s_scene : register(s2);  // copy of the scene so far, point

float4 main(float2 vpos : VPOS) : COLOR0 {
  float2 uvFull = (vpos + 0.5) * c_depth.zw;
  float3 scene = c_gi1.w > 0.5 ? tex2Dlod(s_scene, float4(uvFull, 0, 0)).rgb : float3(1, 1, 1);
  float d = tex2Dlod(s_depth, float4(uvFull, 0, 0)).r;
  bool inBand = d >= c_band0.x - 1e-5 && d <= c_band0.y + 1e-5;
  float zn = (d - c_band0.x) / (c_band0.y - c_band0.x);
  float z = c_band0.w / (zn - c_band0.z);
  if (!inBand || z <= 0.0) return float4(c_gi1.w > 0.5 ? scene : float3(1, 1, 1), 1);

  float2 h = vpos * 0.5;
  float2 base = floor(h - 0.25);
  float2 f = saturate((h - 0.25) - base);
  float inv = 1.0 / (z * c_apply.w + 0.05);
  float2 sum = 0.0;
  float wsum = 0.0;
  [unroll] for (int j = 0; j < 2; ++j) {
    [unroll] for (int i = 0; i < 2; ++i) {
      float3 s = tex2Dlod(s_ao, float4((base + float2(i, j) + 0.5) * c_apply.xy, 0, 0)).rgb;
      float bw = (i == 0 ? 1.0 - f.x : f.x) * (j == 0 ? 1.0 - f.y : f.y) + 1e-3;
      float w = bw * saturate(1.0 - abs(s.g - z) * inv) * (s.g > 0.0 ? 1.0 : 0.0);
      sum += s.rb * w;
      wsum += w;
    }
  }
  float ao = wsum > 1e-4 ? sum.x / wsum : 1.0;
  float up = wsum > 1e-4 ? sum.y / wsum : 0.5;

  if (c_gi1.z > 0.5 && c_gi1.z < 1.5) return float4(ao, ao, ao, 1);  // debug: AO alone

  // A: multi-bounce
  float3 vis = ao.xxx;
  if (c_gi1.x > 0.5) {
    float3 alb = saturate(scene);
    float3 a = 2.0404 * alb - 0.3324;
    float3 b = -4.7951 * alb + 0.6417;
    float3 c = 2.7552 * alb + 0.6903;
    vis = max(vis, ((ao * a + b) * ao + c) * ao);
  }
  vis = lerp(1.0, vis, c_apply.z);

  // B: hemisphere ambient against the game's flat one
  float3 hemi = lerp(c_ground.rgb, c_sky.rgb, up);
  float3 gain = 1.0 + c_gi1.y * (hemi - c_flat.rgb) * ao;
  gain = clamp(gain, 0.6, 1.6);

  if (c_gi1.z > 1.5) return float4(saturate(gain * 0.5), 1);  // debug: GI gain (0.5 = none)
  if (c_gi1.w < 0.5) return float4(vis, 1);                  // no scene copy: AO multiplier only
  return float4(scene * vis * gain, 1);
}
