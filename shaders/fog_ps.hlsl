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

// Integral of exp(-f * (h0 + dz * t)) for t in [0, len].
float expSegment(float h0, float dz, float len, float f) {
  float k = f * dz * len;
  // (1 - e^-k) / k, with its series near 0 (looking level)
  float factor = abs(k) > 1e-3 ? (1.0 - exp(-k)) / k : 1.0 - 0.5 * k;
  return exp(clamp(-f * h0, -80.0, 80.0)) * factor * len;
}

// Optical depth of one layer along a ray from p0, direction dir (unit), over
// length len. Density d * exp(-f * (z - base)) above the base, but it stops
// growing "floorDepth" yards under the base: in WoW the base follows the
// ground under the player, and valleys far below would otherwise turn into
// walls of fog. Exponential above that floor, constant below, both analytic.
float layerDepth(float3 p0, float3 dir, float len, float density, float falloff, float base, float floorDepth) {
  float floorZ = base - floorDepth;
  float cap = density * exp(min(falloff * floorDepth, 80.0));  // the density at and under the floor
  float h0 = p0.z - floorZ;
  float dz = dir.z;
  float tc = abs(dz) > 1e-5 ? -h0 / dz : -1.0;  // where the ray crosses the floor
  if (tc <= 0.0 || tc >= len) {
    if (h0 + dz * len * 0.5 <= 0.0) return cap * len;  // all under the floor
    return cap * expSegment(h0, dz, len, falloff);
  }
  if (h0 > 0.0) return cap * (expSegment(h0, dz, tc, falloff) + (len - tc));  // goes down through it
  return cap * (tc + expSegment(0.0, dz, len - tc, falloff));                // comes up through it
}

// Ground fog density shape (without the density constant) at a height.
float groundShape(float z) {
  return exp(clamp(-c_fog0.y * max(z - c_fog0.z, -c_misc.z), -80.0, 80.0));
}

// Fog patches: two octaves of the noise volume, world-anchored, drifting.
// Returns a density multiplier with mean ~1: 1 - a + 2a * n.
float noiseAt(float3 p) {
  float3 q = p * c_noise0.x * float3(1.0, 1.0, c_noise0.y) + c_noise1.xyz;
  float n = tex3Dlod(s_noise, float4(q, 0)).r;
  float d = tex3Dlod(s_noise, float4(q * 2.7 + float3(0.37, 0.71, 0.13), 0)).r;
  n = lerp(n, d, c_noise0.w * 0.5);
  return 1.0 - c_noise0.z + 2.0 * c_noise0.z * n;
}

#define NOISE_SAMPLES 6

// The ground layer's optical depth stays analytic; the noise scales it by the
// density-weighted average of the patches met along the ray. Samples bunch up
// near the camera, where patches are big on screen.
float noiseFactor(float3 p0, float3 dir, float len, float jitter) {
  if (c_noise0.z <= 0.001 || len <= 0.0) return 1.0;
  float sumW = 1e-6, sumN = 0.0;
  [unroll] for (int i = 0; i < NOISE_SAMPLES; ++i) {
    float u = (i + jitter) / NOISE_SAMPLES;
    float t = u * u * len;
    float3 p = p0 + dir * t;
    float w = groundShape(p.z) * (2.0 * u + 0.05);  // density x segment length (dt = 2u du)
    sumW += w;
    sumN += w * noiseAt(p);
  }
  return sumN / sumW;
}

// Both layers: the ground fog (with its noise) and the distance haze.
float opticalDepth(float3 p0, float3 dir, float len, float jitter) {
  return layerDepth(p0, dir, len, c_fog0.x, c_fog0.y, c_fog0.z, c_misc.z) * noiseFactor(p0, dir, len, jitter) +
         layerDepth(p0, dir, len, c_fog2.x, max(c_fog2.y, 1e-5), c_fog2.z, c_misc.z);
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
  // per-pixel sample offset (interleaved gradient noise) against banding
  float jitter = frac(52.9829189 * frac(dot(vpos, float2(0.06711056, 0.00583715))));
  float od = opticalDepth(cam + dir * start, dir, rayLen, jitter);
  float opacity = min(1.0 - exp(-od), c_fog1.x);

  // Aerial perspective: light scattered many times over a long path makes far
  // haze brighter and greyer than near fog; the sky right above the horizon
  // looks through the most air and is the brightest of all (UE Sky Atmosphere,
  // CryEngine TOD). Far terrain and the horizon sky meet at the same colour.
  float far = sky ? 1.0 : saturate(dist / c_haze.w);
  far = far * (2.0 - far);
  if (sky) {
    opacity = max(opacity, horizonBand(dir));
  } else {
    // far ground and water near the horizon join the band, so where they end
    // (water stops being drawn ~900 yards out) they meet the sky without a line
    float g = saturate(dist * c_hazeGround.y);
    // (both sides of the horizon: looking down at nearer ground is not "at the horizon")
    float band = exp(-abs(dir.z) * c_haze.y) * c_fog2.w;
    opacity = max(opacity, band * g * g * (3.0 - 2.0 * g) * c_hazeGround.x);
  }

  // inscattered light: the sky's light (the game's fog colour) plus the sun's,
  // forward scattered toward the viewer
  float cosTheta = dot(dir, c_sunDir.xyz);
  float sunPhase = phaseHG(cosTheta, c_fog1.w);
  float3 sunLight = c_sunColor.rgb * (c_sunDir.w * c_sunColor.w * sunPhase);
  float3 haze = c_fogColor.rgb;
  haze = lerp(haze, dot(haze, float3(0.299, 0.587, 0.114)).xxx, c_haze.z * far);
  haze *= lerp(1.0, c_haze.x, far);
  float3 inscatter = haze + sunLight;

  float2 uvFull = (vpos + 0.5) * c_target.zw;
  float rays = c_sunScreen.w > 0.5 ? tex2Dlod(s_rays, float4(uvFull, 0, 0)).r : 0.0;

  if (debugView > 4.5 && debugView < 5.5) {
    // 5: god rays alone, with a ring where the sun is taken to be
    float2 dd = (uvFull - c_sunScreen.xy) * float2(c_sunScreen.z, 1.0);
    float ring = abs(length(dd) - 0.03) < 0.003 ? 1.0 : 0.0;
    return float4(rays + ring, rays, rays, 1.0);
  }
  if (debugView > 2.5 && debugView < 3.5) return float4(opacity, opacity, opacity, 1.0);
  if (debugView > 5.5 && debugView < 6.5) return float4(0, 0, 0, 0);  // 6: leave the scene (water debug)
  if (debugView > 3.5 && debugView < 4.5) return float4(sunLight * opacity, 1.0);

  // god rays: sunlight scattered toward the eye, added over everything but names
  // the light of the sun / moon (glow in the fog + god rays) is capped, so
  // looking straight into a low sun or moon no longer washes the frame out
  float3 sunAdd = sunLight * opacity + c_rays.rgb * rays;
  float sunMax = max(sunAdd.r, max(sunAdd.g, sunAdd.b));
  sunAdd *= min(1.0, c_hazeGround.z / max(sunMax, 1e-4));
  return float4(haze * opacity + sunAdd, opacity) * (1.0 - nameCover(vpos));
}
