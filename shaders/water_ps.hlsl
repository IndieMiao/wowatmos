// Water: sun highlight + screen-space reflection, on the pixels of the water mask.
// Runs after the world, before the fog (so the fog covers distant reflections).
// Blended with ONE / INVSRCALPHA: scene * (1 - a) + reflection * a + highlight.

#include "common.hlsli"

float4 c_water0 : register(c24);  // highlight strength, shininess, reflection strength, ripple strength
float4 c_water1 : register(c25);  // 1/ripple size (texture units per yard), ripple time, SSR distance (yards), 0

sampler2D s_scene : register(s3);  // copy of the frame before this pass
sampler2D s_mask : register(s4);   // 1 where water was drawn

#define SSR_STEPS 32

float2 viewToUv(float3 v) {
  float4 pb = c_band[1];
  float2 ndc = float2(pb.x * v.x / v.z + pb.z, pb.y * v.y / v.z + pb.w);
  float2 px = c_viewport.xy + float2(ndc.x * 0.5 + 0.5, 0.5 - ndc.y * 0.5) * c_viewport.zw;
  return (px + 0.5) * c_target.zw;
}

float worldToViewZ(float3 w) { return dot(w, c_invViewRot[2].xyz); }

float3 worldToView(float3 w) {
  return float3(dot(w, c_invViewRot[0].xyz), dot(w, c_invViewRot[1].xyz), dot(w, c_invViewRot[2].xyz));
}

// height of the ripple field (two octaves of the noise volume, drifting)
float ripple(float2 xy) {
  float3 q = float3(xy * c_water1.x, c_water1.y);
  float a = tex3Dlod(s_noise, float4(q, 0)).r;
  float b = tex3Dlod(s_noise, float4(q * 2.3 + float3(0.31, 0.57, c_water1.y * 1.7), 0)).r;
  return a + 0.5 * b;
}

float4 main(float2 vpos : VPOS) : COLOR0 {
  float2 uv = (vpos + 0.5) * c_target.zw;
  if (tex2Dlod(s_mask, float4(uv, 0, 0)).r < 0.5) return float4(0, 0, 0, 0);

  float depth = sampleDepth(vpos);
  float3 viewPos;
  if (!viewFromDepth(pixelToNdc(vpos), depth, viewPos)) return float4(0, 0, 0, 0);

  float3 rel = viewToWorldDir(viewPos);
  float dist = length(rel);
  float3 p = c_camera.xyz + rel;
  float3 V = -rel / max(dist, 1e-4);  // toward the eye

  // ripple normal from the slope of the noise field; ripples flatten with distance
  float e = 0.35;
  float h = ripple(p.xy);
  float2 grad = float2(ripple(p.xy + float2(e, 0)) - h, ripple(p.xy + float2(0, e)) - h) / e;
  float strength = c_water0.w / (1.0 + dist * 0.02);
  float3 N = normalize(float3(-grad * strength, 1.0));

  // sun / moon highlight
  float3 R = reflect(-V, N);
  float shin = c_water0.y;
  float spec = pow(saturate(dot(R, c_sunDir.xyz)), shin) * (shin + 2.0) / 8.0;
  float3 highlight = c_sunColor.rgb * (spec * c_water0.x * c_sunColor.w);

  // Fresnel (water, F0 = 0.02)
  float cosT = saturate(dot(N, V));
  float F = 0.02 + 0.98 * pow(1.0 - cosT, 5.0);

  // screen-space reflection: march the reflected ray in view space over the depth buffer
  float3 rv = worldToView(R);
  float jitter = frac(52.9829189 * frac(dot(vpos, float2(0.06711056, 0.00583715))));
  float3 refl = float3(0, 0, 0);
  float found = 0.0;
  float2 lastUv = uv;
  [loop] for (int i = 1; i <= SSR_STEPS; ++i) {
    float t = (i + jitter) / SSR_STEPS;
    float d = c_water1.z * t * t;  // denser steps near the water
    float3 q = viewPos + rv * d;
    if (q.z < 0.5) break;          // went behind the camera
    float2 quv = viewToUv(q);
    if (any(quv < 0.0) || any(quv > 1.0)) break;
    lastUv = quv;
    float sd = tex2Dlod(s_depth, float4(quv, 0, 0)).r;
    float3 sv;
    float2 sndc = float2((quv.x / c_target.z - 0.5 - c_viewport.x) / c_viewport.z * 2.0 - 1.0,
                         1.0 - (quv.y / c_target.w - 0.5 - c_viewport.y) / c_viewport.w * 2.0);
    bool surf = viewFromDepth(sndc, sd, sv);
    // the ray passed behind a surface (and not by much more than one step): a hit
    if (surf && q.z > sv.z + 0.05 && q.z - sv.z < 2.0 + d * 0.08) {
      refl = tex2Dlod(s_scene, float4(quv, 0, 0)).rgb;
      found = 1.0;
      // fade toward the screen edges
      float2 edge = min(quv, 1.0 - quv);
      found *= saturate(min(edge.x, edge.y) * 12.0);
      break;
    }
  }
  // no hit: the sky / far scene the ray left the screen toward, weaker
  float3 fallback = tex2Dlod(s_scene, float4(lastUv, 0, 0)).rgb;
  refl = lerp(fallback, refl, found);
  float a = F * c_water0.z * lerp(0.6, 1.0, found);

  return float4(refl * a + highlight, a);
}
