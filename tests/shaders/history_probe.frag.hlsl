// History-consumer test shader (the stock retention). The `@retropp:history` declaration gives the stage
// sampleHistory(), which reads what this stage wrote on the previous frame at its site; with no history() body the
// stage retains its own output. main() blends the source toward that retained image by `persistence`, so a
// change in the source decays across frames by that one factor — the arithmetic custom_history_test checks
// through float16 at each frame.
//
// @retropp:history

cbuffer Params : register(b1, space3) {
    float persistence;   // 0 = the source itself; 0.5 = half the source, half what the stage wrote last frame
};

float4 main(float2 uv : TEXCOORD0) : SV_Target0 {
    return lerp(sampleSource(uv), sampleHistory(uv), persistence);
}
