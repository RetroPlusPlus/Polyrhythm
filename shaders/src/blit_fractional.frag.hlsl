// The fractional fill's crisp filter — the blit ScaleMode::Fractional draws under SamplingMode::Nearest.
//
// Draws the compose texture into the fit rect, which the pipeline viewport is set to, at a scale of at least one
// output pixel per compose texel on each axis, whole or not. Every texel becomes a solid block of output pixels,
// and the one output pixel on each block edge carries the two texels it covers, each in proportion to the area it
// covers: a box filter over the pixel's footprint, done in one bilinear fetch. A pixel inside one texel fetches
// that texel's center; a pixel across a texel boundary fetches at the coordinate whose bilinear weights equal the
// two covered areas. At one output pixel per texel the fetch lands on the pixel's own center, a straight copy;
// below one (a picture shrunk into a smaller window) the ratio is held at one and the fetch is plain bilinear.
//
// Per axis, with t the output pixel's center in compose texels and r the output pixels one texel spans:
//   region = 0.5 − 0.5 / r             the span either side of a texel's center that no footprint crosses
//   cd     = frac(t) − 0.5             the pixel center's offset from its texel's center
//   t′     = floor(t) + (cd − clamp(cd, −region, region)) · r + 0.5
// The CPU mirror is retropp::detail::fractionalBlitTexel (output_blit.h), and retropp::detail::blitToOutput is the
// whole blit.
//
// Binding contract: one sampled source in space2 (t0/s0) — the compose texture, bound with the renderer's clamped
// linear sampler — and one uniform cbuffer in space3 (b0). blit.vert is the vertex stage. SV_Position is the output
// pixel's center in render-target pixels, so the fit rect's origin is subtracted from it.

Texture2D<float4> SourceTexture : register(t0, space2);
SamplerState      SourceSampler : register(s0, space2);

cbuffer BlitFractionalUniforms : register(b0, space3) {
    float2 uOrigin;          // the fit rect's top-left corner, in output pixels
    float2 uTexelsPerPixel;  // compose texels one output pixel spans, per axis
    float2 uPixelsPerTexel;  // output pixels one compose texel spans, per axis
    float2 uInvSourceSize;   // one over the compose texture's size, per axis
};

float4 main(float2 uv : TEXCOORD0, float4 pos : SV_Position) : SV_Target0 {
    const float2 t      = (pos.xy - uOrigin) * uTexelsPerPixel;  // the pixel's center, in compose texels
    const float2 r      = max(uPixelsPerTexel, 1.0f);
    const float2 region = 0.5f - 0.5f / r;
    const float2 whole  = floor(t);
    const float2 cd     = (t - whole) - 0.5f;
    const float2 f      = (cd - clamp(cd, -region, region)) * r + 0.5f;
    return SourceTexture.Sample(SourceSampler, (whole + f) * uInvSourceSize);
}
