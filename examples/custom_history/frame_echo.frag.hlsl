// custom_history demo — the previous frame's input, blended over the current one.
//
// The declaration line below makes this a history stage, and the history() body beside main() decides what the
// platform retains: the stage's input, where lcd_ghost.frag.hlsl retains its own output. sampleHistory(uv) then
// reads the previous frame's input, and main() lays that one picture over the current one at the strength `mix`
// sets — a single copy one frame behind whatever moves, where lcd_ghost.frag.hlsl draws a decaying trail.
//
// @retropp:history

cbuffer Params : register(b1, space3) {
    float mix;   // the share of the previous frame's input in what the stage writes
};

float4 history(float2 uv) {
    return sampleSource(uv);   // retain the input
}

float4 main(float2 uv : TEXCOORD0) : SV_Target0 {
    return lerp(sampleSource(uv), sampleHistory(uv), mix);
}
