// Measure probe, reading (region_measure_test): the source `offset` away in the frame the stage measures, under the
// effect's edge — transparent past the frame under Blank, the frame's border texel under Stretch.

cbuffer Params : register(b1, space3) {
    float2 offset;
};

float4 main(float2 uv : TEXCOORD0) : SV_Target0 {
    return sampleSource(uv + offset);
}
