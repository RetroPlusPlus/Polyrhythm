// A stage that declares both additive and history. It returns the source plus a delta that does not read the
// source: a quarter of red plus half of what it retained. On a batched pass the source reads zero and the
// additive blend adds the delta onto the image beneath; on a lone region's pass the source is the image beneath
// and the pass replaces it with the same sum. The stage retains its delta on both paths, so where it retained no
// pixel sampleHistory() answers zero and the delta is the quarter alone, and inside the box it wrote on the
// previous frame the delta grows by half of that frame's delta. custom_history_test reads the sum at each frame.
//
// @retropp:additive
// @retropp:history

float4 main(float2 uv : TEXCOORD0) : SV_Target0 {
    return sampleSource(uv) + float4(0.25f, 0.0f, 0.0f, 0.0f) + 0.5f * sampleHistory(uv);
}
