// Water: depth tint, sun highlight and screen-space reflection, on the pixels of
// the water mask. Runs after the world, before the fog.
// Blended with ONE / INVSRCALPHA, so out = scene * (1 - a) + rgb, with
//   tinted  = scene * T + deep * (1 - T)          (T: light left after the water's depth)
//   final   = tinted * (1 - r) + reflection * r + highlight
// =>  a = 1 - T * (1 - r),  rgb = deep * (1 - T) * (1 - r) + reflection * r + highlight

#include "common.hlsli"

float4 c_water0 : register(c24);  // highlight strength, shininess, reflection strength, ripple strength
float4 c_water1 : register(c25);  // normal map repeats per yard, highlight ripple share, SSR distance (yards), depth fog per yard
float4 c_water2 : register(c26);  // scroll offsets: layer 1 xy, layer 2 xy
float4 c_water3 : register(c27);  // deep water colour rgb, bed depth available
float4 c_water4 : register(c28);  // highlight Fresnel: amount, power, boost at grazing angles; reflectivity (F0)
float4 c_glint : register(c29);   // direction toward the light the glints reflect, its visibility

sampler2D s_scene : register(s3);    // copy of the frame before this pass
sampler2D s_normals : register(s5);  // tileable water normal map, mipmapped
sampler2D s_bed : register(s6);      // depth before the water was drawn (R32F)

#define SSR_STEPS 32

// Water pixels: the game's water draws (made to write depth) moved the depth
// forward from the depth saved before them. No per-chunk mask redraw needed.
bool isWater(float2 uv) {
  return tex2Dlod(s_bed, float4(uv, 0, 0)).r - tex2Dlod(s_depth, float4(uv, 0, 0)).r > 0.0;
}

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

// view depth of the scene at a screen uv (huge for sky)
float sceneViewZ(float2 uv) {
  float3 sv;
  float d = tex2Dlod(s_depth, float4(uv, 0, 0)).r;
  return viewFromDepth(uvToNdc(uv), d, sv) ? sv.z : 1e6;
}

float4 main(float2 vpos : VPOS) : COLOR0 {
  float2 uv = (vpos + 0.5) * c_target.zw;
  float2 ndc = pixelToNdc(vpos);

  // everything that needs screen derivatives first, outside any branch
  float depth = sampleDepth(vpos);
  float3 viewPos;
  bool surface = viewFromDepth(ndc, depth, viewPos);
  float3 rel = viewToWorldDir(viewPos);
  float3 p = c_camera.xyz + rel;
  float2 wuv = p.xy * c_water1.x;
  float2 dx = clamp(ddx(wuv), -0.05, 0.05);  // depth edges would ask for the smallest mip
  float2 dy = clamp(ddy(wuv), -0.05, 0.05);
  float3 n1 = tex2Dgrad(s_normals, wuv + c_water2.xy, dx, dy).xyz * 2.0 - 1.0;
  float3 n2 = tex2Dgrad(s_normals, wuv * 2.7 + c_water2.zw, dx * 2.7, dy * 2.7).xyz * 2.0 - 1.0;

  if (!surface || !isWater(uv)) return float4(0, 0, 0, 0);

  float dist = length(rel);
  float3 V = -rel / max(dist, 1e-4);  // toward the eye
  float2 slope = (n1.xy + n2.xy * 0.6) * (c_water0.w / (1.0 + dist * 0.01));

  // --- depth tint: water thickness along the view ray, from the bed depth
  float T = 1.0;
  if (c_water3.w > 0.5) {
    float3 bedView;
    float bd = tex2Dlod(s_bed, float4(uv, 0, 0)).r;
    float thick = viewFromDepth(ndc, bd, bedView) ? max(length(bedView) - dist, 0.0) : 200.0;
    T = exp(-thick * c_water1.w);
  }

  // --- sun / moon highlight: its own share of the ripples sets how wide the glitter path is
  float3 Nh = normalize(float3(slope * c_water1.y, 1.0));
  float3 Rh = reflect(-V, Nh);
  float shin = c_water0.y;
  float spec = min(pow(saturate(dot(Rh, c_glint.xyz)), shin) * (shin + 8.0) / 25.0, 4.0);
  // grazing angles reflect more: scale the highlight by a Fresnel-like curve of
  // the view angle to the (flat) water surface, so it is smooth on screen
  float grazing = pow(1.0 - saturate(V.z), c_water4.y);
  spec *= lerp(1.0, grazing * c_water4.z, c_water4.x);
  float3 highlight = c_sunColor.rgb * (spec * c_water0.x * c_glint.w);

  // --- reflection: a much flatter normal (the ripples only wobble it), always upward
  float3 Nr = normalize(float3(slope * 0.3, 1.0));
  float3 R = reflect(-V, Nr);
  R.z = max(R.z, 0.02);
  R = normalize(R);
  float cosT = saturate(dot(Nr, V));
  float F = c_water4.w + (1.0 - c_water4.w) * pow(1.0 - cosT, 5.0);

  float3 rv = worldToView(R);
  float jitter = frac(52.9829189 * frac(dot(vpos, float2(0.06711056, 0.00583715))));
  float3 refl = c_fogColor.rgb;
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
    // behind a surface that is not water itself
    if (q.z > sz + 0.05 && !isWater(quv)) {
      float lo = prevD, hi = d;
      [unroll] for (int k = 0; k < 4; ++k) {
        float mid = 0.5 * (lo + hi);
        float3 m = viewPos + rv * mid;
        float2 muv = viewToUv(m);
        // water never stops the ray, here as in the march: far away at grazing
        // angles one row of water spans yards of depth, and a ray still inside its
        // own pixel looks behind that pixel's centre (the refine settled there)
        if (m.z > sceneViewZ(muv) + 0.05 && !isWater(muv)) hi = mid; else lo = mid;
      }
      float3 hq = viewPos + rv * hi;
      float2 huv = viewToUv(hq);
      float gap = hq.z - sceneViewZ(huv);
      // only rays that really meet the surface (not ones passing far behind a thin
      // object). Within 2 px of the start the gap tells nothing: on the waterline row
      // the ray barely moves on screen and is deep behind the object by the time it
      // reaches the next row - it reflects the object's base (the miss was a 1 px
      // line of haze colour along every far waterline)
      float2 moved = (huv - uv) / c_target.zw;
      if (gap < 0.3 + hi * 0.01 || dot(moved, moved) < 4.0) {
        refl = tex2Dlod(s_scene, float4(huv, 0, 0)).rgb;
        float2 edge = min(huv, 1.0 - huv);
        hit = saturate(min(edge.x, edge.y) * 8.0) * saturate(1.5 - 1.5 * t);
      }
      break;
    }
    prevD = d;
  }
  // A ray that meets nothing on screen goes to the sky: take the sky in that
  // direction where it is on screen, and the horizon haze as the ray nears
  // the horizon (the far sea reflects the bright band, like the sky above it).
  float3 Rw = R;
  float3 skyCol = farHazeColor();
  float2 suv = viewToUv(viewPos + rv * 5000.0);
  if (all(suv > 0.0) && all(suv < 1.0) && sceneViewZ(suv) > 1e5)
    skyCol = lerp(tex2Dlod(s_scene, float4(suv, 0, 0)).rgb, skyCol, horizonBand(Rw));
  refl = lerp(skyCol, refl, hit) * c_waterHaze.y;  // colour of the reflection (black .. as rendered .. brighter)
  float r = F * c_water0.z;

  // debug view 6: the reflection alone on the water; red = no hit (fog colour fallback)
  if (c_misc.x > 5.5 && c_misc.x < 6.5) return float4(lerp(float3(0.6, 0.0, 0.0), refl, hit), 1.0);

  float a = 1.0 - T * (1.0 - r);
  // deep water takes the haze colour with distance (no dark sea under a bright horizon)
  float3 deep = lerp(c_water3.rgb, farHazeColor(), saturate(dist / c_haze.w) * c_waterHaze.x);
  float3 rgb = deep * ((1.0 - T) * (1.0 - r)) + refl * r + highlight;
  return float4(rgb, a);
}
