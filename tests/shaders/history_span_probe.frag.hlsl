// tests/shaders/history_span_probe.frag.hlsl — red is historySpan() / 4 (1.5 reads 96, 0.25 reads 16, 0 reads 0);
// green is the red lane of what the stage retained on the previous frame, the source's red where it retained
// nothing — 0 on a kB world, a kB sprite or a kC scene, so green is the previous frame's span lane.
// @retropp:history
float4 main(float2 uv : TEXCOORD0) : SV_Target0 {
    return float4(historySpan() / 4.0f, sampleHistory(uv).r, 0.0f, 1.0f);
}
