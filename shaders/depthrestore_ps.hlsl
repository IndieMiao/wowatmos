// Writes the depth saved before the first water surface (R32F) back into the
// depth buffer. The water surfaces were made to write depth for our passes;
// once the water pass is done the game's later draws (names, particles) must
// depth-test against the scene as the game left it, without the water.
sampler2D s_bed : register(s0);
float4 c_copy : register(c0);  // 1/width, 1/height

void main(float2 vpos : VPOS, out float4 col : COLOR0, out float depth : DEPTH) {
  col = float4(0, 0, 0, 0);
  depth = tex2Dlod(s_bed, float4((vpos + 0.5) * c_copy.xy, 0, 0)).r;
}
