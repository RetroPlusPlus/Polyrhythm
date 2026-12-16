// tests/shaders/history_span_additive_probe.frag.hlsl — an additive history stage whose delta is historySpan() / 4
// in red; two regions of it batch, one runs the per-region path, and both read the same span.
// @retropp:additive
// @retropp:history
float4 main(float2 uv : TEXCOORD0) : SV_Target0 {
    return sampleSource(uv) + float4(historySpan() / 4.0f, 0.0f, 0.0f, 0.0f);
}
