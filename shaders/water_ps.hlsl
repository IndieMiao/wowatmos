// Water: sun highlight + screen-space reflection, on the pixels of the water mask.
// Runs after the world, before the fog (so the fog covers distant reflections).
// Blended with ONE / INVSRCALPHA: scene * (1 - a) + reflection * a + highlight.

#include "common.hlsli"

float4 c_water0 : register(c24);  // highlight strength, shininess, reflection strength, ripple strength
float4 c_water1 : register(c25);  // normal map repeats per yard, 0, SSR distance (yards), 0
float4 c_water2 : register(c26);  // scroll offsets: layer 1 xy, layer 2 xy

sampler2D s_scene : register(s3);    // copy of the frame before this pass
sampler2D s_mask : register(s4);     // 1 where water was drawn
sampler2D s_normals : register(s5);  // tileable water normal map, mipmapped

#define SSR_STEPS 32

float2 viewToUv(float3 v) {
  float4 pb = c_band[1];
  float2 ndc = float2(pb.x * v.x / v.z + pb.z, pb.y * v.y / v.z + pb.w);
  float2 px = c_viewport.xy + float2(ndc.x * 0.5 + 0.5, 0.5 - ndc.y * 0.5) * c_viewport.zw;
  return (px + 0.5) * c_target.zw;
}

float2 uvToNdc(float2 uv) {
  float2 px = uv / c_target.zw - 0.5;
  float2 local = (px - c_viewport.xy) / c_viewport.zw;
  return float2(local.x * 2.0 - 1.0, 1.0 - local.y * 2.0);
}

float3 worldToView(float3 w) {
  return float3(dot(w, c_invViewRot[0].xyz), dot(w, c_invViewRot[1].xyz), dot(w, c_invViewRot[2].xyz));
}

// view depth of the scene at a screen uv (big when it is sky)
float sceneViewZ(float2 uv) {
  float3 sv;
  float d = tex2Dlod(s_depth, float4(uv, 0, 0)).r;
  return viewFromDepth(uvToNdc(uv), d, sv) ? sv.z : 1e6;
}

float4 main(float2 vpos : VPOS) : COLOR0 {
  float2 uv = (vpos + 0.5) * c_target.zw;

  // everything that needs screen derivatives first, outside any branch
  float depth = sampleDepth(vpos);
  float3 viewPos;
  bool surface = viewFromDepth(pixelToNdc(vpos), depth, viewPos);
  float3 rel = viewToWorldDir(viewPos);
  float3 p = c_camera.xyz + rel;
  float2 wuv = p.xy * c_water1.x;
  float2 dx = clamp(ddx(wuv), -0.05, 0.05);  // depth edges would ask for the smallest mip
  float2 dy = clamp(ddy(wuv), -0.05, 0.05);
  float3 n1 = tex2Dgrad(s_normals, wuv + c_water2.xy, dx, dy).xyz * 2.0 - 1.0;
  float3 n2 = tex2Dgrad(s_normals, wuv * 2.7 + c_water2.zw, dx * 2.7, dy * 2.7).xyz * 2.0 - 1.0;

  if (!surface || tex2Dlod(s_mask, float4(uv, 0, 0)).r < 0.5) return float4(0, 0, 0, 0);

  float dist = length(rel);
  float3 V = -rel / max(dist, 1e-4);  // toward the eye

  // two scrolling layers of ripples; they calm down with distance
  float strength = c_water0.w / (1.0 + dist * 0.01);
  float3 N = normalize(float3((n1.xy + n2.xy * 0.6) * strength, 1.0));

  // sun / moon highlight: sharp glints, kept in range
  float3 R = reflect(-V, N);
  float shin = c_water0.y;
  float spec = min(pow(saturate(dot(R, c_sunDir.xyz)), shin) * (shin + 8.0) / 25.0, 4.0);
  float3 highlight = c_sunColor.rgb * (spec * c_water0.x * c_sunColor.w);

  // Fresnel (water, F0 = 0.02)
  float cosT = saturate(dot(N, V));
  float F = 0.02 + 0.98 * pow(1.0 - cosT, 5.0);

  // screen-space reflection: march the reflected ray in view space, refine the hit
  float3 rv = worldToView(R);
  float jitter = frac(52.9829189 * frac(dot(vpos, float2(0.06711056, 0.00583715))));
  float3 refl = c_fogColor.rgb;  // no hit: the sky tint, weaker (see below)
  float hit = 0.0;
  float prevD = 0.0;
  [loop] for (int i = 1; i <= SSR_STEPS; ++i) {
    float t = (i + jitter) / SSR_STEPS;
    float d = c_water1.z * t * t;  // denser steps near the water
    float3 q = viewPos + rv * d;
    if (q.z < 0.5) break;  // behind the camera
    float2 quv = viewToUv(q);
    if (any(quv < 0.0) || any(quv > 1.0)) break;
    float sz = sceneViewZ(quv);
    if (q.z > sz + 0.05) {
      // passed behind a surface: refine between the last two steps
      float lo = prevD, hi = d;
      [unroll] for (int k = 0; k < 4; ++k) {
        float mid = 0.5 * (lo + hi);
        float3 m = viewPos + rv * mid;
        if (m.z > sceneViewZ(viewToUv(m)) + 0.05) hi = mid; else lo = mid;
      }
      float3 hq = viewPos + rv * hi;
      float2 huv = viewToUv(hq);
      float gap = hq.z - sceneViewZ(huv);
      if (gap < 1.0 + hi * 0.03) {  // a real hit, not a ray passing far behind a thin object
        refl = tex2Dlod(s_scene, float4(huv, 0, 0)).rgb;
        float2 edge = min(huv, 1.0 - huv);
        hit = saturate(min(edge.x, edge.y) * 8.0) * saturate(1.5 - 1.5 * t);  // fade at the edges and far out
      }
      break;
    }
    prevD = d;
  }
  refl = lerp(c_fogColor.rgb, refl, hit);
  float a = F * c_water0.z * lerp(0.5, 1.0, hit);

  return float4(refl * a + highlight, a);
}
