// The panel look over a Game Boy Color picture (examples/region_measure): a light falling from the top-left corner
// to the bottom-right, a dark seam along the top and left edge of every pixel, and a faint grain that changes from
// pixel to pixel. All three are written against the frame the stage measures — `uv` across it, uViewportW /
// uViewportH its size — so in a region over the picture that measures its shape, the light runs corner to corner
// across the picture, the seams sit on the picture's pixels and the grain is the picture's own.

float4 main(float2 uv : TEXCOORD0) : SV_Target0 {
    const float4 c     = sampleSource(uv);
    const float2 size  = float2(uViewportW, uViewportH);
    const float  light = 1.2f - 0.45f * (uv.x + uv.y);                 // 1.2 at the top-left, 0.3 at the bottom-right
    const float2 cell  = frac(uv * size);                                // where in its pixel this fragment sits
    const float  seam  = (cell.x < 0.2f || cell.y < 0.2f) ? 0.8f : 1.0f;
    const float2 pixel = floor(uv * size);                               // which pixel of the frame
    const float  grain = 0.94f + 0.06f * frac(sin(dot(pixel, float2(12.9898f, 78.233f))) * 43758.5453f);
    return float4(c.rgb * light * seam * grain, c.a);
}
