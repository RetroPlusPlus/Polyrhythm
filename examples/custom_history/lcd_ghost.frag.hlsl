// custom_history demo — a panel that lags its own previous state.
//
// The declaration line below makes this a history stage: the platform keeps what the stage wrote on the previous
// tick and hands it back through sampleHistory(uv). With no history() body the stage retains its own output, so the
// blend in main() decays exponentially at the rate `persistence` sets — 0 is the source itself, and the closer it
// is to 1, the more ticks a change lingers: a trail behind whatever moves.
//
// @retropp:history

cbuffer Params : register(b1, space3) {
    float persistence;   // the share of what the stage wrote last tick in what it writes this tick
};

float4 main(float2 uv : TEXCOORD0) : SV_Target0 {
    return lerp(sampleSource(uv), sampleHistory(uv), persistence);
}
