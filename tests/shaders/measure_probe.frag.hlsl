// Measure probe (region_measure_test): what a stage measures, written out — its uv in red and green, the size
// uniforms over 1024 in blue and alpha. A stage in a region at RegionMeasure::Shape reads its region's box; every
// other stage reads the frame it runs in.

float4 main(float2 uv : TEXCOORD0) : SV_Target0 {
    return float4(uv.x, uv.y, uViewportW / 1024.0f, uViewportH / 1024.0f);
}
