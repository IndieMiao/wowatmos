// Copies the depth buffer (INTZ) into an R32F target: taken right before the
// first water surface is drawn, it keeps the depth of the river / lake bed.
sampler2D s_depth : register(s0);
float4 c_copy : register(c0);  // 1/width, 1/height

float4 main(float2 vpos : VPOS) : COLOR0 {
  float d = tex2Dlod(s_depth, float4((vpos + 0.5) * c_copy.xy, 0, 0)).r;
  return float4(d, 0, 0, 1);
}
