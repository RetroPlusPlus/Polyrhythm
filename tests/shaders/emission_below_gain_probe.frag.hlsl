// A lens stage whose emission() body reads one of its own parameters (sprite_region_custom_test). The field is
// the scene's blue channel scaled by `haloGain`, and main() adds the blurred field over the scene, so a lens
// whose field fills with `haloGain` 0 adds nothing. Inside a lens's region the field is filled with the
// parameters that region's effect carries.
//
// @retropp:emission

cbuffer Params : register(b1, space3) {
    float haloGain;
};

float4 emission(float2 uv) {
    float e = haloGain * sampleSource(uv).b;
    return float4(e, e, e, e);
}

float4 main(float2 uv : TEXCOORD0) : SV_Target0 {
    return sampleSource(uv) + sampleEmission(uv);   // the scene plus the field the body filled
}
