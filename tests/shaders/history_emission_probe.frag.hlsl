// A stage that declares both emission and history, so its pass binds the source, the emission field and the
// retained image together, and both main() and its emission() body read the retained image. emission() is a
// scalar field of half the source's blue channel and half the retained red channel; main() blends the source
// halfway toward the previous frame's output and adds a quarter of the field. Each term lands on its own share of
// the result, so custom_history_test can tell from one pixel whether sampleEmission() and sampleHistory() each
// read the texture they name, in main() and in the extract.
//
// @retropp:emission
// @retropp:history

float4 emission(float2 uv) {
    float e = 0.5f * sampleSource(uv).b + 0.5f * sampleHistory(uv).r;
    return float4(e, e, e, e);
}

float4 main(float2 uv : TEXCOORD0) : SV_Target0 {
    return lerp(sampleSource(uv), sampleHistory(uv), 0.5f) + 0.25f * sampleEmission(uv);
}
