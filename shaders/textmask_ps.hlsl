// Name text (unit names drawn inside the world): drawn a second time into the
// mask target's green channel with its own alpha, so the fog drawn after the
// world leaves those pixels alone like the game does.
sampler2D s_font : register(s0);

float4 main(float4 col : COLOR0, float2 uv : TEXCOORD0) : COLOR0 {
  float a = tex2D(s_font, uv).a * col.a;
  return float4(0.0, a, 0.0, a);
}
