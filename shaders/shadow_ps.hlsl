// Unit shadows: darkens the scene where the shadow map (units only, drawn from
// the light) says the light is blocked. Blended with ZERO / SRCCOLOR, so the
// output is a multiplier: 1 = lit, 1 - strength = full shadow.

#include "common.hlsli"

float4 c_lRight : register(c30);   // light basis (world): right xyz, 1/range
float4 c_lUp : register(c31);      // up xyz, 0
float4 c_lFwd : register(c32);     // forward (the way the light travels) xyz, 1/(2*depth)
float4 c_lCenter : register(c33);  // map centre (world) xyz, depth (half range along the light)
float4 c_lParams : register(c34);  // bias (depth units), strength, filter radius (uv), fade
float4 c_lToward : register(c35);  // direction toward the light (world), reach (depth units)
float4 c_lScenery : register(c36); // scenery reach along the light (depth units), scenery map present
float4 c_lNear : register(c38);    // near map: centre - main centre along right / up (yards), 1 / its half width, drawn
float4 c_lNear2 : register(c39);   // near map: bias (depth units), filter radius (uv), blend band (share of its half width)

sampler2D s_shadow : register(s7);   // INTZ shadow depth of the units, point sampled
sampler2D s_scenery : register(s5);  // the scenery's (all models), when c_lScenery.y = 1
sampler2D s_near : register(s6);     // units again, sharper, around the player (c_lNear.w = 1)

static const float2 kPoisson[12] = {
  float2(-0.326, -0.406), float2(-0.840, -0.074), float2(-0.696, 0.457), float2(-0.203, 0.621),
  float2(0.962, -0.195), float2(0.473, -0.480), float2(0.519, 0.767), float2(0.185, -0.893),
  float2(0.507, 0.064), float2(0.896, 0.412), float2(-0.322, -0.933), float2(-0.792, -0.598)
};

// View-space position at a pixel; no surface (sky) = very far, so the other
// side wins when the normal picks its neighbours.
float3 viewAtPixel(float2 vp) {
  float3 v;
  if (!viewFromDepth(pixelToNdc(vp), sampleDepth(vp), v)) v = float3(0, 0, 1e6);
  return v;
}

float4 main(float2 vpos : VPOS) : COLOR0 {
  float depth = sampleDepth(vpos);
  float3 viewPos;
  bool surface = viewFromDepth(pixelToNdc(vpos), depth, viewPos);
  if (!surface) return float4(1, 1, 1, 1);
  float3 p = c_camera.xyz + viewToWorldDir(viewPos);
  // Surface normal from the neighbours, taking the nearer side on each axis (as
  // the AO does). Screen derivatives paired silhouette pixels with the surface
  // behind: the normal came out turned away from the light, the back-face test
  // below dropped the shadow there - a broken 1 px bright rim around models
  // standing in a shadow.
  float3 nl = viewAtPixel(vpos - float2(1, 0)), nr = viewAtPixel(vpos + float2(1, 0));
  float3 nu = viewAtPixel(vpos - float2(0, 1)), nd = viewAtPixel(vpos + float2(0, 1));
  float3 dx = abs(nr.z - viewPos.z) < abs(viewPos.z - nl.z) ? nr - viewPos : viewPos - nl;
  float3 dy = abs(nd.z - viewPos.z) < abs(viewPos.z - nu.z) ? nd - viewPos : viewPos - nu;
  float3 n = normalize(viewToWorldDir(cross(dx, dy)));
  if (dot(n, c_camera.xyz - p) < 0.0) n = -n;

  // Only surfaces truly turned away from the light skip the shadow (they are
  // dark already). Gentle slopes away from a low sun keep it: the normal comes
  // from depth differences (noisy at chunk seams) and a strict test made the
  // shadow drop out in stripes on such ground.
  float ndl = dot(n, c_lToward.xyz);
  float facing = saturate((ndl + 0.05) * 10.0);

  float3 l = p - c_lCenter.xyz;
  float lr = dot(l, c_lRight.xyz), lu = dot(l, c_lUp.xyz);
  float lx = lr * c_lRight.w;
  float ly = lu * c_lRight.w;
  float lz = (dot(l, c_lFwd.xyz) + c_lCenter.w) * c_lFwd.w;
  float edge = max(abs(lx), abs(ly));
  if (edge >= 1.0 || lz <= 0.0 || lz >= 1.0) return float4(1, 1, 1, 1);
  float2 uv = float2(lx * 0.5 + 0.5, 0.5 - ly * 0.5);

  // rotate the Poisson disc per pixel against banding
  float a = 6.2831853 * frac(52.9829189 * frac(dot(vpos, float2(0.06711056, 0.00583715))));
  float2x2 rot = float2x2(cos(a), -sin(a), sin(a), cos(a));
  // Buildings don't cast, so nothing between a roof / bridge and the ground
  // below stops the light: a unit up there would also shadow the ground. A
  // receiver counts as occluded only within `reach` behind the occluder, fading
  // out over the last third. Scenery (all models) has its own map and a long
  // reach: a tree's crown is far above the ground it shadows.
  float ref = lz - c_lParams.x;
  float reach = c_lToward.w;
  // The near map (sharper, around the player) gives the units' shadow where it
  // covers the pixel, blending into the main map over a band at its edge; each
  // map is read only where it counts.
  float nearW = 0.0;
  float2 uvN = float2(0.5, 0.5);
  if (c_lNear.w > 0.5) {
    float nx = (lr - c_lNear.x) * c_lNear.z;
    float ny = (lu - c_lNear.y) * c_lNear.z;
    nearW = saturate((1.0 - max(abs(nx), abs(ny))) / c_lNear2.z);
    uvN = float2(nx * 0.5 + 0.5, 0.5 - ny * 0.5);
  }
  float2 offs[12];
  float t[12];
  [unroll] for (int i = 0; i < 12; ++i) {
    offs[i] = uv + mul(rot, kPoisson[i]) * c_lParams.z;
    t[i] = 0.0;
  }
  [branch] if (nearW < 1.0) {
    [unroll] for (int i = 0; i < 12; ++i) {
      float behind = ref - tex2Dlod(s_shadow, float4(offs[i], 0, 0)).r;
      t[i] = behind > 0.0 ? saturate((reach - behind) / (reach * 0.33)) : 0.0;
    }
  }
  [branch] if (nearW > 0.0) {
    float refN = lz - c_lNear2.x;
    [unroll] for (int i = 0; i < 12; ++i) {
      float2 o = uvN + mul(rot, kPoisson[i]) * c_lNear2.y;
      float behind = refN - tex2Dlod(s_near, float4(o, 0, 0)).r;
      float tn = behind > 0.0 ? saturate((reach - behind) / (reach * 0.33)) : 0.0;
      t[i] = lerp(t[i], tn, nearW);
    }
  }
  // the scenery map only when there is one: one real branch on a constant, so
  // units-only shadows don't pay for its 12 reads
  [branch] if (c_lScenery.y > 0.5) {
    float sReach = c_lScenery.x;
    [unroll] for (int j = 0; j < 12; ++j) {
      float sb = ref - tex2Dlod(s_scenery, float4(offs[j], 0, 0)).r;
      // full up to 40% of the reach, then fading to nothing at it
      t[j] = max(t[j], sb > 0.0 ? saturate((sReach - sb) / (sReach * 0.6)) : 0.0);
    }
  }
  float occ = 0.0;
  [unroll] for (int k = 0; k < 12; ++k) occ += t[k];
  float shadow = occ / 12.0;

  // Fade by ground distance from the player (last 20% of the range). The map
  // reaches further along the light than across it when the light is low, and
  // casters are only gathered within 1.3x the range, so the map edge alone made
  // far shadows pop in and out as you moved.
  float2 hd = p.xy - c_lCenter.xy;
  float ground = saturate((1.0 - length(hd) * c_lRight.w) * 5.0);
  // fade toward the edge of the map, with the light's strength, and on back faces
  shadow *= saturate((1.0 - edge) * 8.0) * ground * c_lParams.w * facing;
  float f = 1.0 - shadow * c_lParams.y;
  return float4(f, f, f, 1);
}
