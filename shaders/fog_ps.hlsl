// Exponential height fog, after UE5's ExponentialHeightFog:
//   density(z) = d * exp(-f * (z - base))
// integrated analytically along the view ray (no marching). The result is
// blended over the scene with  src * ONE + dst * INVSRCALPHA,
// i.e.  scene * transmittance + inscatter * (1 - transmittance).

#include "common.hlsli"

// Henyey-Greenstein phase function, scaled so it averages 1 over the sphere.
float phaseHG(float cosTheta, float g) {
  float g2 = g * g;
  float denom = max(1.0 + g2 - 2.0 * g * cosTheta, 1e-4);
  return (1.0 - g2) / (denom * sqrt(denom));
}

// Optical depth of one exponential layer along a ray from p0, direction dir
// (unit), over length len.
float layerDepth(float3 p0, float3 dir, float len, float density, float falloff, float base) {
  // density at the ray start; the exponent is clamped so a camera far below
  // the base height can't overflow
  float startDensity = density * exp(clamp(-falloff * (p0.z - base), -80.0, 80.0));
  float k = falloff * dir.z * len;
  // (1 - e^-k) / k, with its series near 0 (looking level)
  float factor = abs(k) > 1e-3 ? (1.0 - exp(-k)) / k : 1.0 - 0.5 * k;
  return startDensity * factor * len;
}

// Both layers: the ground fog and the distance haze.
float opticalDepth(float3 p0, float3 dir, float len) {
  return layerDepth(p0, dir, len, c_fog0.x, c_fog0.y, c_fog0.z) +
         layerDepth(p0, dir, len, c_fog2.x, max(c_fog2.y, 1e-5), c_fog2.z);
}

float4 main(float2 vpos : VPOS) : COLOR0 {
  float depth = sampleDepth(vpos);
  float2 ndc = pixelToNdc(vpos);

  float3 viewPos;
  bool surface = viewFromDepth(ndc, depth, viewPos);
  bool sky = !surface;

  float3 cam = c_camera.xyz;
  float dist;
  float3 dir;
  float3 p;
  if (surface) {
    float3 rel = viewToWorldDir(viewPos);
    dist = length(rel);
    dir = rel / max(dist, 1e-4);
    p = cam + rel;
  } else {
    dir = worldRay(ndc);
    dist = 100000.0;
    p = cam + dir * 1000.0;
  }

  float debugView = c_misc.x;
  if (debugView > 0.5 && debugView < 1.5) {
    // 1: distance, white = 600 yards or sky
    float v = sky ? 1.0 : saturate(dist / 600.0);
    return float4(v, v, v, 1.0);
  }
  if (debugView > 1.5 && debugView < 2.5) {
    // 2: world grid, lines every 10 yards, red = x, green = y, blue = height bands.
    // If this slides when the camera turns, the reconstruction is wrong.
    if (sky) return float4(0.1, 0.1, 0.2, 1.0);
    float3 g = abs(frac(p / 10.0 + 0.5) - 0.5) * 10.0;  // yards to the nearest line
    float lineWidth = 0.05 + dist * 0.002;               // wider far away so it stays visible
    float3 grid = 1.0 - saturate(g / lineWidth);
    return float4(grid.x, grid.y, frac(p.z / 50.0) * 0.5 + grid.z * 0.5, 1.0);
  }

  float maxDistance = c_fog1.y;
  float skyDistance = c_fog1.z;
  float len = sky ? skyDistance : min(dist, maxDistance);
  float start = c_fog0.w;
  float rayLen = max(len - start, 0.0);
  float od = opticalDepth(cam + dir * start, dir, rayLen);
  float opacity = min(1.0 - exp(-od), c_fog1.x);

  // inscattered light: the sky's light (the game's fog colour) plus the sun's,
  // forward scattered toward the viewer
  float cosTheta = dot(dir, c_sunDir.xyz);
  float sunPhase = phaseHG(cosTheta, c_fog1.w);
  float3 sunLight = c_sunColor.rgb * (c_sunDir.w * c_sunColor.w * sunPhase);
  // The fog's base colour is the sky right behind the pixel (a soft 5-tap
  // average of the sky copy), so distant terrain fades into the sky it stands
  // against; the game's single fog colour is the fallback.
  float3 baseColor = c_fogColor.rgb;
  if (c_sky.x > 0.0) {
    // Read the sky in the same compass direction, but no lower than a few
    // degrees above the horizon: under it the sky dome is a flat band of fog
    // colour with a hard edge, which would cut terrain in two.
    float3 skyDir = dir;
    float minZ = c_sky.w;
    if (skyDir.z < minZ) {
      float h = sqrt(max(1.0 - minZ * minZ, 0.0));
      float2 flat = skyDir.xy;
      float fl = length(flat);
      flat = fl > 1e-4 ? flat / fl : float2(1.0, 0.0);
      skyDir = float3(flat * h, minZ);
    }
    // world direction -> view -> screen (main band projection)
    float3 v = float3(dot(skyDir, c_invViewRot[0].xyz), dot(skyDir, c_invViewRot[1].xyz),
                      dot(skyDir, c_invViewRot[2].xyz));
    float4 pb = c_band[1];
    float vz = max(v.z, 1e-3);
    float2 sn = float2(pb.x * v.x / vz + pb.z, pb.y * v.y / vz + pb.w);
    float2 local = float2(sn.x * 0.5 + 0.5, 0.5 - sn.y * 0.5);
    float2 uv = (c_viewport.xy + local * c_viewport.zw + 0.5) * c_target.zw;
    // fade to the game's fog colour when that bit of sky is off screen or behind us
    float edge = min(min(local.x, 1.0 - local.x), min(local.y, 1.0 - local.y));
    float onScreen = saturate(edge * 20.0 + 1.0) * (v.z > 0.05 ? 1.0 : 0.0);
    uv = saturate(uv);
    float2 o = c_sky.yz * 3.0;
    float3 skyCol = tex2Dlod(s_sky, float4(uv, 0, 0)).rgb * 0.4 +
                    (tex2Dlod(s_sky, float4(uv + float2(o.x, o.y), 0, 0)).rgb +
                     tex2Dlod(s_sky, float4(uv + float2(-o.x, o.y), 0, 0)).rgb +
                     tex2Dlod(s_sky, float4(uv + float2(o.x, -o.y), 0, 0)).rgb +
                     tex2Dlod(s_sky, float4(uv + float2(-o.x, -o.y), 0, 0)).rgb) * 0.15;
    float w = c_sky.x * onScreen;
    baseColor = lerp(baseColor, skyCol, w);
    // the sky copy already holds the sun's glow; don't add ours on top twice
    sunLight *= 1.0 - w * 0.7;
  }
  float3 inscatter = baseColor + sunLight;

  if (debugView > 2.5 && debugView < 3.5) return float4(opacity, opacity, opacity, 1.0);
  if (debugView > 3.5 && debugView < 4.5) return float4(sunLight * opacity, 1.0);

  return float4(inscatter * opacity, opacity);
}
