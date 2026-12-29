// Measure probe, opaque (region_measure_test): the stage's uv in red and green at full alpha, for the sprite paths,
// where a pixel composites by its alpha and the size uniforms carry no viewport.

float4 main(float2 uv : TEXCOORD0) : SV_Target0 {
    return float4(uv.x, uv.y, 0.0f, 1.0f);
}
