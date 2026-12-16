// tests/shaders/history_span_emission_probe.frag.hlsl — emission() is historySpan() / 4 in red and main() shows the
// field it gets back; at .radius = 0 the field is the body's value unblurred, so red is the span the extract pass,
// or on a sprite the rect fill, ran with.
// @retropp:emission
// @retropp:history
float4 emission(float2 uv) { return float4(historySpan() / 4.0f, 0.0f, 0.0f, 1.0f); }
float4 main(float2 uv : TEXCOORD0) : SV_Target0 { return float4(sampleEmission(uv).r, 0.0f, 0.0f, 1.0f); }
