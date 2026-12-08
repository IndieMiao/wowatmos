// Exponential height fog, after UE5's ExponentialHeightFog:
//   density(z) = d * exp(-f * (z - base))
// integrated analytically along the view ray (no marching). The result is
// blended over the scene with  src * ONE + dst * INVSRCALPHA,
// i.e.  scene * transmittance + inscatter * (1 - transmittance).

#include "common.hlsli"

sampler2D s_depthLive : register(s7);  // the live INTZ when s0 holds the depth copied at the water (c_fogDepth.x = 1)
sampler2D s_bed : register(s6);        // R32F depth before the water (c_fogDepth.z = 1): water where s0 is nearer
float4 c_fogDepth : register(c25);  // x: s7 holds the live depth; y: 1 / mean gain of the rolling top; z: s6 holds the bed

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

// Fog noise at a world point. Two fetches of the RGBA volume:
//  - a slow, large one (half the patch frequency, drifting at exactly a third of
//    the wind: the drift wraps at 3): b = the banks that lift and lower the fog top, a/r = a domain warp,
//    so the patches deform as they drift instead of sliding past rigidly;
//  - the patches themselves at the warped point: r + the detail octave g,
//    pushed through a smoothstep (edge sharpness) around the mean.
// Returns (density multiplier of the patches, mean ~1; swing of the fog top in yards).
float2 fogNoise(float3 p) {
  float3 q0 = p * c_noise0.x * float3(1.0, 1.0, c_noise0.y);
  float4 w = tex3Dlod(s_noise, float4(q0 * 0.5 + c_noise1.xyz * (1.0 / 3.0) + float3(0.31, 0.17, 0.53), 0));
  float3 warp = float3(w.a - 0.5, w.r - 0.5, 0.0) * (1.4 / 8.0);  // up to ~0.7 patch
  float4 n = tex3Dlod(s_noise, float4(q0 + c_noise1.xyz + warp, 0));
  float detail = c_noise0.w * 0.6;
  float f = (n.r + n.g * detail) / (1.0 + detail);
  float s = smoothstep(0.5 - c_noise2.x, 0.5 + c_noise2.x, f);
  float patchy = 1.0 - c_noise0.z + 2.0 * c_noise0.z * s;
  return float2(patchy, (w.b * 2.0 - 1.0) * c_noise2.y);
}

// Swing of the fog top alone (one fetch): for the far part of a ray.
float fogSwing(float3 p) {
  float3 q0 = p * c_noise0.x * float3(1.0, 1.0, c_noise0.y);
  return (tex3Dlod(s_noise, float4(q0 * 0.5 + c_noise1.xyz * (1.0 / 3.0) + float3(0.31, 0.17, 0.53), 0)).b * 2.0 - 1.0) *
         c_noise2.y;
}

// A lifted / lowered base: an exponential profile shifted up by h yards is the
// same profile times exp(falloff * h).
float swingGain(float h) { return exp(clamp(c_fog0.y * h, -4.0, 4.0)) * c_fogDepth.y; }

#define NOISE_SAMPLES 8

// Noise factors for the ground layer along a ray: x for its first nearLen
// yards, where patches are big on screen and are resolved (density-weighted
// average, samples bunched near the camera); y for the rest, where many
// patches along the ray average out and only the large banks of the rolling
// top remain (two points: the middle of that part and its end).
float2 noiseFactors(float3 p0, float3 dir, float nearLen, float len, float jitter) {
  if (c_noise0.z <= 0.001 && c_noise2.y <= 0.01) return float2(1.0, 1.0);
  float2 r = float2(1.0, 1.0);
  if (nearLen > 0.0) {
    float sumW = 1e-6, sumN = 0.0;
    [unroll] for (int i = 0; i < NOISE_SAMPLES; ++i) {
      float u = (i + jitter) / NOISE_SAMPLES;
      float3 p = p0 + dir * (u * u * nearLen);
      float w = groundShape(p.z) * (2.0 * u + 0.05);  // density x segment length (dt = 2u du)
      float2 nz = fogNoise(p);
      sumW += w;
      sumN += w * nz.x * swingGain(nz.y);
    }
    r.x = sumN / sumW;
  }
  if (len > nearLen && c_noise2.y > 0.01) {
    float far = len - nearLen;
    r.y = 0.5 * (swingGain(fogSwing(p0 + dir * (nearLen + far * 0.5))) + swingGain(fogSwing(p0 + dir * len)));
  }
  return r;
}

// Both layers: the ground fog (with its noise) and the distance haze (with a
// share of it).
float opticalDepth(float3 p0, float3 dir, float len, float jitter) {
  float fl = c_misc.z;
  float nearLen = min(len, c_noise2.z);
  float farLen = len - nearLen;
  float3 pMid = p0 + dir * nearLen;
  float2 nf = noiseFactors(p0, dir, nearLen, len, jitter);
  float g0 = layerDepth(p0, dir, nearLen, c_fog0.x, c_fog0.y, c_fog0.z, fl);
  float g1 = farLen > 0.0 ? layerDepth(pMid, dir, farLen, c_fog0.x, c_fog0.y, c_fog0.z, fl) : 0.0;
  float hf = max(c_fog2.y, 1e-5);
  float h0 = layerDepth(p0, dir, nearLen, c_fog2.x, hf, c_fog2.z, fl);
  float h1 = farLen > 0.0 ? layerDepth(pMid, dir, farLen, c_fog2.x, hf, c_fog2.z, fl) : 0.0;
  float share = c_noise2.w;
  return g0 * nf.x + g1 * nf.y + h0 * lerp(1.0, nf.x, share) + h1 * lerp(1.0, nf.y, share);
}

float4 main(float2 vpos : VPOS) : COLOR0 {
  float depth = sampleDepth(vpos);
  // water surfaces: the depth with them (s0) is nearer than the bed saved before them
  bool water = c_fogDepth.z > 0.5 && tex2Dlod(s_bed, float4((vpos + 0.5) * c_target.zw, 0, 0)).r - depth > 0.0;
  // s0 is the depth with the water surfaces, copied when the water was done;
  // models drawn after that (your character faded out near the camera, Shadow
  // Form) are only in the live depth. Nearer of the two: on water the live one
  // holds the bed (farther), so the surface stays.
  if (c_fogDepth.x > 0.5) depth = min(depth, tex2Dlod(s_depthLive, float4((vpos + 0.5) * c_target.zw, 0, 0)).r);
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
  } else if (water) {
    // far water near the horizon joins the band, so where it ends (water stops
    // being drawn ~900 yards out) it meets the sky without a line. Water only:
    // on land the band followed the eye's height, not the land - a level stripe
    // of haze (and sun glow) across every far cliff at the camera's height
    float g = saturate(dist * c_hazeGround.y);
    // (looking down at nearer water is not "at the horizon")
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
