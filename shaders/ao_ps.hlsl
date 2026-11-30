// Ground-truth ambient occlusion (Jimenez et al. 2016, "Practical Realtime
// Strategies for Accurate Indirect Occlusion"; integration as in Intel's
// XeGTAO), at half resolution from the full-size depth buffer.
// Output: r = visibility (1 = open), g = view depth (for the bilateral passes),
// b = how much the bent normal (the open direction) faces up, 0..1 (0.5 = sideways).

float4 c_band0 : register(c0);   // main world band: viewport MinZ, MaxZ, proj _33, _43
float4 c_band1 : register(c1);   // proj _11, _22, _31, _32
float4 c_depth : register(c2);   // full depth size w, h, 1/w, 1/h
float4 c_vp : register(c3);      // world viewport x, y, w, h (full-size pixels)
float4 c_ao0 : register(c4);     // radius (yards), falloff fraction, final power, max radius (full px)
float4 c_ao1 : register(c5);     // fade start, fade end (view depth, yards), 0, 0
float4 c_up : register(c6);      // world up in view space

sampler2D s_depth : register(s0);  // INTZ, point

static const int kSlices = 3;
static const int kSteps = 4;
static const float kPi = 3.14159265;

// view-space position of full-size pixel p (integer pixel coordinates); w = 0 outside the band
float4 viewAt(float2 p) {
  float d = tex2Dlod(s_depth, float4((p + 0.5) * c_depth.zw, 0, 0)).r;
  float zn = (d - c_band0.x) / (c_band0.y - c_band0.x);
  float zv = c_band0.w / (zn - c_band0.z);
  float2 local = (p - c_vp.xy) / c_vp.zw;
  float2 ndc = float2(local.x * 2.0 - 1.0, 1.0 - local.y * 2.0);
  float inBand = (d >= c_band0.x - 1e-5 && d <= c_band0.y + 1e-5 && zv > 0.0) ? 1.0 : 0.0;
  return float4((ndc.x - c_band1.z) * zv / c_band1.x, (ndc.y - c_band1.w) * zv / c_band1.y, zv, inBand);
}

float fastAcos(float x) {
  float a = abs(x);
  float r = (-0.0187293 * a + 0.0742610) * a - 0.2121144;
  r = (r * a + 1.5707288) * sqrt(1.0 - a);
  return x < 0.0 ? kPi - r : r;
}

float4 main(float2 vpos : VPOS) : COLOR0 {
  float2 pix = vpos * 2.0;  // the full-size pixel this half-size pixel stands for
  float4 P4 = viewAt(pix);
  if (P4.w < 0.5) return float4(1, 0, 1, 1);
  float3 P = P4.xyz;

  // normal from the neighbours, taking the closer side on each axis (edges)
  float3 l = viewAt(pix - float2(1, 0)).xyz, r = viewAt(pix + float2(1, 0)).xyz;
  float3 u = viewAt(pix - float2(0, 1)).xyz, d = viewAt(pix + float2(0, 1)).xyz;
  float3 dx = abs(r.z - P.z) < abs(P.z - l.z) ? r - P : P - l;
  float3 dy = abs(d.z - P.z) < abs(P.z - u.z) ? d - P : P - u;
  float3 N = normalize(cross(dx, dy));
  float3 V = normalize(-P);
  if (dot(N, V) < 0.0) N = -N;
  float nUp = saturate(dot(N, c_up.xyz) * 0.5 + 0.5);
  float fade = saturate((c_ao1.y - P.z) / max(c_ao1.y - c_ao1.x, 1.0));
  if (fade <= 0.0) return float4(1, P.z, nUp, 1);

  // radius on screen (full-size pixels)
  float radius = c_ao0.x;
  float radiusPx = radius * c_band1.x / P.z * 0.5 * c_vp.z;
  radiusPx = min(radiusPx, c_ao0.w);
  if (radiusPx < 2.0) return float4(1, P.z, nUp, 1);

  float falloffRange = c_ao0.y * radius;
  float falloffMul = -1.0 / falloffRange;
  float falloffAdd = (radius - falloffRange) / falloffRange + 1.0;

  // per-pixel noise: 4x4 Bayer for the slice angle (the blur spans it), IGN for the step offset
  float2 cell = fmod(vpos, 4.0);
  float2 lo = fmod(cell, 2.0), hi = floor(cell * 0.5);
  float bayer = ((2.0 * abs(lo.x - lo.y) + lo.y) * 4.0 + 2.0 * abs(hi.x - hi.y) + hi.y + 0.5) / 16.0;
  float ign = frac(52.9829189 * frac(dot(vpos, float2(0.06711056, 0.00583715))));

  float visibility = 0.0;
  float3 bent = 0.0;
  [unroll] for (int s = 0; s < kSlices; ++s) {
    float phi = (float(s) + bayer) * (kPi / kSlices);
    float cphi = cos(phi), sphi = sin(phi);
    float2 omega = float2(cphi, -sphi);          // screen (y down)
    float3 dirVec = float3(cphi, sphi, 0.0);     // view (y up)
    float3 orthoDir = dirVec - dot(dirVec, V) * V;
    float3 axis = normalize(cross(orthoDir, V));
    float3 projN = N - axis * dot(N, axis);
    float projNLen = length(projN);
    float signN = sign(dot(orthoDir, projN));
    float cosN = saturate(dot(projN, V) / max(projNLen, 1e-4));
    float n = signN * fastAcos(cosN);

    float low0 = cos(n + kPi * 0.5), low1 = cos(n - kPi * 0.5);
    float hc0 = low0, hc1 = low1;
    [unroll] for (int k = 0; k < kSteps; ++k) {
      float t = (float(k) + frac(ign + float(k) * 0.618034)) / kSteps;
      t = t * t;
      float2 off = omega * max(t * radiusPx, 1.0 + float(k));
      float4 S0 = viewAt(pix + off);
      float4 S1 = viewAt(pix - off);
      float3 d0 = S0.xyz - P, d1 = S1.xyz - P;
      float l0 = length(d0), l1 = length(d1);
      float c0 = dot(d0 / max(l0, 1e-4), V), c1 = dot(d1 / max(l1, 1e-4), V);
      // distance falloff; samples outside the world band (sky) never occlude
      float w0 = saturate(l0 * falloffMul + falloffAdd) * S0.w;
      float w1 = saturate(l1 * falloffMul + falloffAdd) * S1.w;
      hc0 = max(hc0, lerp(low0, c0, w0));
      hc1 = max(hc1, lerp(low1, c1, w1));
    }
    float h0 = -fastAcos(hc1);
    float h1 = fastAcos(hc0);
    h0 = n + clamp(h0 - n, -kPi * 0.5, kPi * 0.5);
    h1 = n + clamp(h1 - n, -kPi * 0.5, kPi * 0.5);
    float sinN = sin(n);
    float iarc0 = (cosN + 2.0 * h0 * sinN - cos(2.0 * h0 - n)) * 0.25;
    float iarc1 = (cosN + 2.0 * h1 * sinN - cos(2.0 * h1 - n)) * 0.25;
    visibility += projNLen * (iarc0 + iarc1);
    // bent normal: the middle of the open arc in this slice
    float b = 0.5 * (h0 + h1);
    bent += projNLen * (V * cos(b) + normalize(orthoDir) * sin(b));
  }
  visibility = saturate(visibility / kSlices);
  visibility = pow(visibility, c_ao0.z);
  visibility = lerp(1.0, visibility, fade);
  float3 bn = normalize(lerp(N, normalize(bent + N * 1e-3), fade));
  return float4(visibility, P.z, saturate(dot(bn, c_up.xyz) * 0.5 + 0.5), 1);
}
