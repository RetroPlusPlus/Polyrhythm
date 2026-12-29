// Measure probe, additive (region_measure_test): the stage's uv in red and green, added over the image — so several
// regions of it collapse into one batched pass.
//
// @retropp:additive

float4 main(float2 uv : TEXCOORD0) : SV_Target0 {
    return float4(uv.x, uv.y, 0.0f, 0.0f);
}
