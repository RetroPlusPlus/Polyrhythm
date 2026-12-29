// Measure probe, per row (region_measure_test): the effect's row-table entry under the fragment's row of the frame
// the stage measures.

float4 main(float2 uv : TEXCOORD0) : SV_Target0 {
    return paramRowAtUv(uv);
}
