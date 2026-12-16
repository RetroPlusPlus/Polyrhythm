// History-consumer test shader (a history() body retaining the input). The `@retropp:history` declaration gives
// the stage sampleHistory(); the history() body beside main() decides what is retained — here the stage's
// SOURCE rather than its output — so sampleHistory() reads the previous frame's input. main() is
// history_probe's blend, so the two shaders differ only in what they retain: from the second frame of an
// unchanging source this one returns the source exactly, where history_probe still carries the decay.
//
// @retropp:history

cbuffer Params : register(b1, space3) {
    float persistence;
};

float4 history(float2 uv) {
    return sampleSource(uv);   // retain the input, not the output
}

float4 main(float2 uv : TEXCOORD0) : SV_Target0 {
    return lerp(sampleSource(uv), sampleHistory(uv), persistence);
}
