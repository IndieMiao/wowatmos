// Full-viewport triangle strip. Positions arrive in clip space (-1..1); the
// half-pixel offset aligns D3D9 pixel centres with texel centres.
float4 c_halfPixel : register(c0);  // x = -1/viewport width, y = +1/viewport height

float4 main(float3 pos : POSITION) : POSITION {
  return float4(pos.xy + c_halfPixel.xy, 0.0, 1.0);
}
