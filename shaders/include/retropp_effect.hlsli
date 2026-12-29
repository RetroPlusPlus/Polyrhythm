// Standard preamble PREPENDED to every game-authored custom post-process fragment. It declares
// the engine plumbing — the composited source frame + the engine-controlled edge mode. A custom shader
// declares its OWN parameter cbuffer (its own named fields, at b1/space3) and writes
//   float4 main(float2 uv : TEXCOORD0) : SV_Target0 { ... }
// using sampleSource() + its own params. The game sets those params as inline named fields on the
// ScreenSpaceEffect (.kind = Custom, .customShader = <path handle>, .<param> = ...), exactly like a
// built-in effect; the build reads the shader's cbuffer and surfaces those names. Low-friction by design:
// drop in a .hlsl with a cbuffer + body, reference its path, set params inline — nothing else.
//
//   sampleSource(uv)  — THE sample function. Inside [0,1] it samples the composited frame (or the prior
//                       chain pass). OUTSIDE [0,1] its behavior is the EFFECT's edge setting, NOT the
//                       shader's choice: ScreenSpaceEffect::edge == Blank (the default) returns BLANK
//                       (transparent — the backdrop / layers below reveal through, never a smeared edge);
//                       edge == Stretch clamps (smears the border). A layer that doesn't want clamping
//                       never gets it — the same edge rule the engine's built-in effects obey. Custom
//                       shaders should ALWAYS sample through this, not SourceTexture directly.
//
// Evaluation grid: on the Viewport grid (uSnap, the crisp default) the generated entry point hands the
// shader's main() the CENTER of the viewport cell its fragment falls in, and sampleSource() quantizes the
// requested displacement to whole viewport pixels — so the shader's spatial math and sampling reproduce
// the viewport-resolution rasterization exactly, nearest-upscaled, with no change to the shader itself.
// On the Output grid (uSnap == 0) main() receives the fragment's true uv and sampleSource() samples the
// requested coordinate directly — smooth output-resolution evaluation, wholesale.
//
// What a stage measures: `uv` runs 0 to 1 across the frame the stage runs in, and uViewportW / uViewportH are that
// frame's size in viewport pixels — the picture, the canvas under Canvas::Output, or the box of the region the
// stage runs in when that region measures its shape (RegionMeasure::Shape). sampleSource(), sampleHistory(),
// sampleEmission() and paramRowAtUv() take the same uv, so a stage reads the frame it measures.

// Engine-filled (b0): values the engine controls for every effect. uEdgeClamp is the edge mode for
// sampleSource (0 = Blank, the default; 1 = Stretch/clamp). uRowTableY / uRowTableRows locate this
// effect's per-row data table in the shared data store (see RowDataTexture below); uRowTableRows == 0
// means the effect carries no table. uSnap selects the evaluation grid (1 = Viewport/crisp, 0 = Output/
// smooth); uComposeViewW/uComposeViewH are the size, in viewport pixels, of the image the pass writes (the picture,
// or the canvas). On a stage that declares `// @retropp:history` the seventh lane is uHistorySpan, the game time
// since the previous frame in ticks, which historySpan() returns; on any other stage it is padding. uFrame is the
// frame the stage measures, as an origin and size in that image's uv: (0, 0, 1, 1) is the image itself, and a
// region at RegionMeasure::Shape hands its box. (A batched or gather pass carries each region's frame in its
// records instead, and leaves uFrame at the image.)
cbuffer RetroppEngineEffect : register(b0, space3) {
    uint   uEdgeClamp;
    uint   uRowTableY;
    uint   uRowTableRows;
    uint   uSnap;
    float  uComposeViewW;
    float  uComposeViewH;
#ifdef RETROPP_HISTORY
    float  uHistorySpan;
#else
    float  uEnginePad0;
#endif
    float  uEnginePad1;
    float4 uFrame;
};

// Per-fragment evaluation context, set by the generated entry point before the shader's main() runs.
// retroppTrueUv is the fragment's actual uv in the frame the stage measures; retroppEvalUv is what main() received
// (the viewport-cell center on the Viewport grid, the true uv on the Output grid). sampleSource() reads both to
// quantize a requested displacement relative to the evaluation point. retroppFrame is the frame itself, and
// uViewportW / uViewportH its size in viewport pixels.
static float2 retroppTrueUv;
static float2 retroppEvalUv;
static float4 retroppFrame;
static float  uViewportW;
static float  uViewportH;

// Enter the frame a stage measures (an origin and size in the written image's uv): its size in viewport pixels is
// the image's times the frame's share of it, whole pixels by construction (round only drops the division's float
// residue — at (0, 0, 1, 1) it is the image's size exactly).
void retroppEnterFrame(float4 frame) {
    retroppFrame = frame;
    uViewportW   = round(uComposeViewW * frame.z);
    uViewportH   = round(uComposeViewH * frame.w);
}

// The written image's uv as the frame's uv, and back. Both are the identity at (0, 0, 1, 1), exactly. CPU mirror:
// toMeasureFrame / fromMeasureFrame (postprocess.h).
float2 retroppToFrame(float2 uv)   { return (uv - retroppFrame.xy) / retroppFrame.zw; }
float2 retroppFromFrame(float2 uv) { return retroppFrame.xy + uv * retroppFrame.zw; }

// A frame uv read from `width` × `height` texels: the image's uv, kept to the centers of the frame's own edge texels
// so a read at the frame's edge never takes the texel beyond it (a nearest read at the frame's outer boundary
// would). At (0, 0, 1, 1) the kept read is the texel a clamped read of the whole image takes.
float2 retroppFrameReadUv(float2 uv, float width, float height) {
    const float2 size = float2(width, height);
    const float2 lo   = (round(retroppFrame.xy * size) + 0.5f) / size;
    const float2 hi   = (round((retroppFrame.xy + retroppFrame.zw) * size) - 0.5f) / size;
    return clamp(retroppFromFrame(uv), lo, hi);
}

// The center of the viewport cell `uv` falls in, on the frame's grid: (floor(uv·dim) + 0.5) / dim per axis — the
// exact point the composeScale = 1 fragment evaluates at, so per-cell math matches the viewport-resolution
// rasterization (a frame's origin is whole viewport pixels, so its cells are the image's). A non-positive
// dimension leaves that axis unchanged. CPU mirror: snapUvToCellCenter (postprocess.h).
float2 retroppSnapToCellCenter(float2 uv) {
    float2 c = uv;
    if (uViewportW > 0.0f) c.x = (floor(uv.x * uViewportW) + 0.5f) / uViewportW;
    if (uViewportH > 0.0f) c.y = (floor(uv.y * uViewportH) + 0.5f) / uViewportH;
    return c;
}

Texture2D<float4> SourceTexture : register(t0, space2);
SamplerState      SourceSampler : register(s0, space2);

// Sample the composited source with the EFFECT's edge policy, against the frame the stage measures. Blank
// (default) → transparent outside the frame; Stretch (uEdgeClamp == 1) → clamp into it (the frame's border texel
// repeats). The shader never decides this — the layer/effect does.
//
// On the Viewport grid (uSnap) the displacement the shader asked for — the requested coordinate relative
// to the evaluation point main() received — is quantized to whole viewport pixels with round-half-up
// (floor(v + 0.5); HLSL round() is round-to-even and breaks scale-1 parity at .5 ties) and applied to the
// fragment's TRUE uv. Per viewport cell the offset is constant, so each source cell's output-resolution
// interior is copied intact (sub-pixel-placed content survives the effect), and at scale 1 the sampled
// texel is unchanged. The edge policy applies to the final coordinate on both grids. CPU mirror:
// customSampleSourceUv (postprocess.h).
#if defined(RETROPP_HISTORY) && defined(RETROPP_ADDITIVE)
// Set by the entry point of a stage declaring both `// @retropp:additive` and `// @retropp:history` while it
// evaluates the value the stage retains. While it is set, sampleSource() answers zero, so the retained value is
// the stage's delta: what its batched pass computes from the zero source bound there.
static bool retroppZeroSource = false;
#endif
float4 sampleSource(float2 uv) {
#if defined(RETROPP_HISTORY) && defined(RETROPP_ADDITIVE)
    if (retroppZeroSource) return float4(0.0f, 0.0f, 0.0f, 0.0f);
#endif
    if (uSnap != 0u && uViewportW > 0.0f && uViewportH > 0.0f) {
        float2 offPx = (uv - retroppEvalUv) * float2(uViewportW, uViewportH);
        float2 qPx   = float2(floor(offPx.x + 0.5f), floor(offPx.y + 0.5f));
        uv = retroppTrueUv + qPx / float2(uViewportW, uViewportH);
    }
    if (uEdgeClamp == 0u && (uv.x < 0.0f || uv.x > 1.0f || uv.y < 0.0f || uv.y > 1.0f)) {
        return float4(0.0f, 0.0f, 0.0f, 0.0f);
    }
    float width = 1.0f, height = 1.0f;
    SourceTexture.GetDimensions(width, height);
    return SourceTexture.Sample(SourceSampler, retroppFrameReadUv(uv, width, height));  // in the frame, or Stretch
}

// Emission consumer (an `// @retropp:emission`-declared stage): the engine prepares this stage's blurred
// emission field and binds it as a SAMPLED texture at t1/s1 (the second sampler, after SourceTexture at
// t0/s0), so the shader's main() may read it through sampleEmission(). The rect / scratch translation is
// hidden here exactly as sampleSource() hides edge policy and crisp quantization — the shader writes a uv
// (its own sampling space — the frame it measures) and never learns there is a translation. The declaration is compiled by
// prepending `#define RETROPP_EMISSION`; undeclared stages take the #else branch below, which is
// byte-identical to the historical single-sampler layout (RowDataTexture at t1), so their bytecode never
// moves. The emission blur runs before this fragment ever executes — a stage obtains its blur by DECLARING
// its reach (`.radius`), never by computing one in the body.
#ifdef RETROPP_EMISSION
Texture2D<float4> EmissionTexture : register(t1, space2);
SamplerState      EmissionSampler : register(s1, space2);
// The blurred emission the engine prepared for this stage, at `uv` in the shader's own sampling space
// (the screen uv at a fullscreen site). saturate() clamps a stray sample to the field's edge — the field
// covers the viewport, so an out-of-range read has no defined content of its own.
float4 sampleEmission(float2 uv) { return EmissionTexture.Sample(EmissionSampler, saturate(retroppFromFrame(uv))); }
// The row-data store follows the two sampled textures (t0, t1) at the first storage slot, t2, for these
// variants only — the SDL_GPU convention: sampled textures first, then storage textures, numbered
// sequentially.
Texture2D<float4> RowDataTexture : register(t2, space2);
#else
// A read-only per-frame data table the effect samples by row — an arbitrary float4 array the game fills
// each frame (a per-scanline value, or a per-region value indexed by id). Bound for the custom path; an
// effect with no table forwards uRowTableRows == 0 and the helpers return 0 (no contribution). Storage
// texture (integer Load, no sampler) — the same delivery as the tile / atlas / palette stores. It is the
// fragment stage's storage texture, so it follows the sampled SourceTexture (t0) at the next slot, t1,
// in the shared fragment texture space (space2) — the SDL_GPU convention: sampled textures first, then
// storage textures, numbered sequentially.
Texture2D<float4> RowDataTexture : register(t1, space2);
#endif

// History consumer (an `// @retropp:history`-declared stage, compiled with `#define RETROPP_HISTORY`): the
// engine keeps what this stage wrote at its site on the previous frame and binds it, with a coverage mask of
// the pixels it wrote there, as the two storage textures after RowDataTexture — t2 and t3, or t3 and t4 on a
// stage that also declares emission. No sampler slot moves.
#ifdef RETROPP_HISTORY
#ifdef RETROPP_EMISSION
Texture2D<float4> HistoryTexture  : register(t3, space2);
Texture2D<float>  HistoryCoverage : register(t4, space2);
#else
Texture2D<float4> HistoryTexture  : register(t2, space2);
Texture2D<float>  HistoryCoverage : register(t3, space2);
#endif

// What this stage retained at `uv` on the previous frame, in the sampling space sampleSource() takes: the
// requested displacement is quantized on the Viewport grid and the edge rule applied exactly as sampleSource()
// does (Blank → transparent outside the frame; Stretch → the coordinate clamped into it), then the nearest texel
// of the retained image under that point of the frame is read at its own size. By default the stage retains its own output; a
// `float4 history(float2 uv)` body beside main() retains what that body returns. Where the stage retained
// nothing — the first frame it runs at its site, a pixel it did not write on the previous frame — the answer is
// sampleSource()'s at the same coordinate. On an `// @retropp:additive` stage that answer is zero, the source
// its batched pass reads, and the value it retains is evaluated with sampleSource() reading zero, so what it
// retains and what it reads back are its delta on every path.
float4 sampleHistory(float2 uv) {
    if (uSnap != 0u && uViewportW > 0.0f && uViewportH > 0.0f) {
        float2 offPx = (uv - retroppEvalUv) * float2(uViewportW, uViewportH);
        float2 qPx   = float2(floor(offPx.x + 0.5f), floor(offPx.y + 0.5f));
        uv = retroppTrueUv + qPx / float2(uViewportW, uViewportH);
    }
    if (uEdgeClamp == 0u && (uv.x < 0.0f || uv.x > 1.0f || uv.y < 0.0f || uv.y > 1.0f)) {
        return float4(0.0f, 0.0f, 0.0f, 0.0f);
    }
    uv = saturate(uv);
    uint width = 1u, height = 1u;
    HistoryTexture.GetDimensions(width, height);
    const float2 kept  = retroppFrameReadUv(uv, float(width), float(height));
    const int2   last  = int2(int(width) - 1, int(height) - 1);
    const int2   texel = clamp(int2(floor(kept * float2(float(width), float(height)))), int2(0, 0), last);
    if (HistoryCoverage.Load(int3(texel, 0)) > 0.0f) return HistoryTexture.Load(int3(texel, 0));
#ifdef RETROPP_ADDITIVE
    return float4(0.0f, 0.0f, 0.0f, 0.0f);
#else
    // Nothing retained here: the source at the same point of the frame, kept to the source's own texels (the
    // retained image bound before a first frame is a stand-in, whose size says nothing about the source's).
    float sourceW = 1.0f, sourceH = 1.0f;
    SourceTexture.GetDimensions(sourceW, sourceH);
    return SourceTexture.Sample(SourceSampler, retroppFrameReadUv(uv, sourceW, sourceH));
#endif
}

// The game time between the previous frame and this one, in ticks: about 1 at a display refreshing at the tick
// rate, about 0.5 at twice it, about 2 on a frame that carried two ticks, 0 on the first frame a renderer draws.
// A decay that runs in game time raises its factor to it — lerp(sampleSource(uv), sampleHistory(uv),
// pow(persistence, historySpan())) — and a factor used bare decays once per frame.
float historySpan() {
    return uHistorySpan;
}
#endif

// Row i of this effect's table (i in [0, uRowTableRows)). Returns 0 when the effect has no table.
float4 paramRow(uint i) {
    if (uRowTableRows == 0u) return float4(0, 0, 0, 0);
    return RowDataTexture.Load(int3(0, uRowTableY + i, 0));
}

// The table row under this fragment's scanline — maps uv.y in [0,1) to a row in [0, uRowTableRows), so the rows
// run across the frame the stage measures. The per-scanline case (a per-line scroll / warp / color). Returns 0
// when the effect has no table.
float4 paramRowAtUv(float2 uv) {
    if (uRowTableRows == 0u) return float4(0, 0, 0, 0);
    uint i = min((uint)(uv.y * (float)uRowTableRows), uRowTableRows - 1u);
    return paramRow(i);
}
