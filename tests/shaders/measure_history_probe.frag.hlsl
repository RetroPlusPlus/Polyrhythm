// Measure probe, retaining (region_measure_test): half the source and half what the stage wrote at the same point of
// its frame on the previous frame.
//
// @retropp:history

float4 main(float2 uv : TEXCOORD0) : SV_Target0 {
    return lerp(sampleSource(uv), sampleHistory(uv), 0.5f);
}
