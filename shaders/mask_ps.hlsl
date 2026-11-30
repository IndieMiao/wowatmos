// Water mask: the water surfaces are drawn a second time into the mask target
// with this shader (with the game's fixed-function vertex pipeline, hence ps_2_0).
float4 main() : COLOR0 {
  return float4(1.0, 1.0, 1.0, 1.0);
}
