// custom_history demo — a panel that lags its own previous state.
//
// The declaration line below makes this a history stage: the platform keeps what the stage wrote on the previous
// frame and hands it back through sampleHistory(uv). With no history() body the stage retains its own output, so the
// blend in main() decays exponentially at the rate `persistence` sets — 0 is the source itself, and the closer it
// is to 1, the more ticks a change lingers: a trail behind whatever moves. historySpan() is the game time since the
// previous frame, in ticks, so the factor raised to it keeps `persistence` per tick of game time at any refresh: a
// display at twice the tick rate keeps its square root each frame, and a frame that carried two ticks its square.
//
// @retropp:history

cbuffer Params : register(b1, space3) {
    float persistence;   // the share of the previous frame's output kept per tick of game time
};

float4 main(float2 uv : TEXCOORD0) : SV_Target0 {
    // what this stage retained on the previous frame, held by the factor per tick of game time
    return lerp(sampleSource(uv), sampleHistory(uv), pow(persistence, historySpan()));
}
