// Sprite-history fragment shader — writes a `// @retropp:history` stage's retained value for a sprite into the
// sprite-history store.
//
// A sprite's retained image is a rect of the store at VIEWPORT resolution, screen-aligned over the sprite's drawn
// footprint. This pass draws the sprite into that rect (the record re-expressed for the store by
// retropp::spriteAtlasInstance, the rect's offset riding in rectOffset) and, at every pixel of the silhouette,
// evaluates the stage the way the sprite's own pass evaluates it, writing what the stage retains — its output,
// or what its `history()` body returns — and a coverage of 1. The stage's sampleHistory() reads the RETAINED store
// here, the one the sprite's own pass reads, so the value written is the value that pass showed.
//
// One base, two layouts, picked by the generated variant:
//   * Layer scope (`<ns>_history_rect`): sprite.frag's bindings. The art read, the displacement pre-pass and the
//     silhouette discard are sprite.frag's; the stage evaluates at the within-sprite quad coordinate with
//     sampleSource() reading the sprite's own art.
//   * Below scope (`<ns>_history_rect_below`, RETROPP_HISTORY_RECT_BELOW): sprite_below.frag's bindings. The art
//     alpha is the silhouette; the stage evaluates at the screen position the store pixel holds, with
//     sampleSource() reading the scene beneath the layer.
//
// The generated variant replaces the hook below with the stage's body, its preamble, the parameter loader and
// retroppHistoryRect(); the instance's flags word names the stage's record within the sprite's slice in bits
// 8..15 (retropp::kSpriteEmissionIndexShift), and the stage's parameters are on that record, or on the carrier
// after it for a region step (kSpriteFxParamsFollow).
//
// SDL_GPU HLSL conventions: sampled textures first, then storage textures, in space2; the uniform in space3.
//   Layer scope (sprite.frag's layout):
//   - t0 / s0 space2 : the emission atlas, SAMPLED (linear, CLAMP)
//   - t1..t5 space2  : the atlas store, the palette store, the atlas-region table, the sprite-effect records, the
//                      emission rect table
//   - t6..t8 space2  : the retained store, its coverage and its rect table (the stage's preamble declares them)
//   Below scope (sprite_below.frag's layout):
//   - t0 / s0 space2 : the scene beneath the layer, SAMPLED (nearest, CLAMP)
//   - t1 / s1 space2 : the emission atlas, SAMPLED (linear, CLAMP)
//   - t2..t6 space2  : the atlas store, the palette store, the atlas-region table, the sprite-effect records, the
//                      emission rect table
//   - t7..t9 space2  : the retained store, its coverage and its rect table (the stage's preamble declares them)
//   - b0 space3      : the sprite fragment uniforms. On Layer scope the compose scale is 1, since the store is a
//                      viewport-resolution image; on Below scope it is the compose grid's, so the scene's
//                      viewport size and a field read resolve as they do for the lens.

#ifdef RETROPP_HISTORY_RECT_BELOW
Texture2D<float4>      SourceTexture    : register(t0, space2);   // the scene beneath (nearest, CLAMP)
SamplerState           SourceSampler    : register(s0, space2);
Texture2DArray<float4> uEmissionAtlas   : register(t1, space2);   // the layer's halos, one rect each
SamplerState           uEmissionSampler : register(s1, space2);   // linear, CLAMP
Texture2D<uint>        uAtlas           : register(t2, space2);
Texture2D<float4>      uPaletteStore    : register(t3, space2);
Texture2D<uint4>       uAtlasRegions    : register(t4, space2);
Texture2D<float4>      uFxStore         : register(t5, space2);   // the sprite's effect records
Texture2D<float4>      uEmissionRects   : register(t6, space2);   // where each field sits
#else
Texture2DArray<float4> uEmissionAtlas   : register(t0, space2);   // the layer's fields, one rect each
SamplerState           uEmissionSampler : register(s0, space2);   // linear, CLAMP
Texture2D<uint>        uAtlas           : register(t1, space2);
Texture2D<float4>      uPaletteStore    : register(t2, space2);
Texture2D<uint4>       uAtlasRegions    : register(t3, space2);
Texture2D<float4>      uFxStore         : register(t4, space2);   // the sprite's effect records
Texture2D<float4>      uEmissionRects   : register(t5, space2);   // where each field sits
#endif

cbuffer SpriteFragUniforms : register(b0, space3) {
    float uTilePx;          // register 0: tile edge length, pixels (8)
    float uAlpha;           // layer alpha, [0,1]
    float uPaletteStoreW;   // palette-store row width (colors)
    float uComposeScale;    // compose grid ÷ viewport
    float uEvalSnap;        // register 1: 1 = Viewport grid (snap a field read to the cell center), 0 = Output
#ifdef RETROPP_SPRITE_CUSTOM_HISTORY
    float uHistorySpan;     // the game time since the previous frame, in ticks — historySpan() in a history stage
#endif
};

// Steps per texel the emission read quantizes its sample point to — mirrors retropp::kEmissionSampleSteps.
static const float kEmissionSampleSteps = 256.0f;

#include "rounding.hlsli"  // roundHalfUp — the CPU mirror's tie rule

#include "sprite_displace.hlsli"  // snapArt, spriteDisplace, spriteRipple, spriteSwirl — art-space re-reads

#include "sprite_art_sample.hlsli"  // the sprite context + retroppSpriteArtSample — reads the atlas resources above

#include "emission_field.hlsli"  // sampleEmissionField — mirror of retropp::emissionFieldSamplePoint

// ── The stage hook ─────────────────────────────────────────────────────────────────────────────
//
// retroppHistoryRect() returns the value the stage retains at this pixel. On Layer scope it takes the within-sprite
// quad coordinate `uv`, the step's record row `ri`, the row its parameters are on `paramsRi`, the instance's
// store→unit inverse rows and the rect offset (an emission-declared stage maps a field read through them); on
// Below scope it takes the screen uv `sceneUv`, the viewport size, `ri` and `paramsRi`. The base pipeline carries
// no stage and retains zero.
// @retropp:history-rect-hook
#ifndef RETROPP_HISTORY_RECT_CUSTOM
#ifdef RETROPP_HISTORY_RECT_BELOW
float4 retroppHistoryRect(float2 sceneUv, float2 viewportDim, int ri, int paramsRi) {
    return float4(0.0f, 0.0f, 0.0f, 0.0f);
}
#else
float4 retroppHistoryRect(float2 uv, int ri, int paramsRi, float3 inv0, float3 inv1, float3 inv2, float2 rectOffset) {
    return float4(0.0f, 0.0f, 0.0f, 0.0f);
}
#endif
#endif

struct RetroppHistoryRectTargets {
    float4 retained : SV_Target0;
    float  coverage : SV_Target1;
};

RetroppHistoryRectTargets main(float2 spriteUV : TEXCOORD0,
                               nointerpolation uint tile         : TEXCOORD1,
                               nointerpolation uint atlasPalette : TEXCOORD2,
                               nointerpolation uint flags        : TEXCOORD3,
                               nointerpolation uint packedSize   : TEXCOORD4,
                               nointerpolation float3 inv0       : TEXCOORD5,
                               nointerpolation float3 inv1       : TEXCOORD6,
                               nointerpolation float3 inv2       : TEXCOORD7,
                               nointerpolation float  spriteAlpha : TEXCOORD8,
                               nointerpolation uint fxOffset     : TEXCOORD9,
                               nointerpolation uint fxCount      : TEXCOORD10,
                               nointerpolation int2 rectOffset   : TEXCOORD11,
                               float4 pos : SV_Position) {
    int2   sz    = int2((int)(packedSize >> 16), (int)(packedSize & 0xFFFFu));
    float2 fdims = float2(sz);

    // The within-sprite quad coordinate. A store pixel is a viewport cell, so the analytic branch maps the cell
    // center straight through the instance's inverse, which already subtracts the rect offset.
    bool   analytic = (flags & 16u) != 0u;
    float2 fxUv;
    if (analytic) {
        float2 c  = floor(pos.xy) + 0.5f;
        float  cw = inv2.x * c.x + inv2.y * c.y + inv2.z;
        if (cw <= 0.0f) discard;                               // behind the projection
        fxUv = float2((inv0.x * c.x + inv0.y * c.y + inv0.z) / cw,
                      (inv1.x * c.x + inv1.y * c.y + inv1.z) / cw);
    } else {
        fxUv = spriteUV;
    }

    gSpriteTile         = tile;
    gSpriteAtlasPalette = atlasPalette;
    gSpriteFlags        = flags;
    gSpritePackedSize   = packedSize;
    gSpriteTilePx       = uTilePx;
    gSpritePaletteW     = uPaletteStoreW;

    // The stage's record, named by the instance, and the row its parameters are on.
    int    ri       = int(fxOffset + ((flags >> 8u) & 0xFFu));
    float4 head     = uFxStore.Load(int3(0, ri, 0));           // kind, flags, blend, pointCount
    int    paramsRi = (((uint)head.y & 8u) != 0u) ? ri + 1 : ri;

    RetroppHistoryRectTargets o;
#ifdef RETROPP_HISTORY_RECT_BELOW
    // The silhouette: the art alpha at the quad coordinate. The stage reads the scene at the screen position this
    // store pixel holds, the viewport cell the lens shades there.
    if (analytic && (fxUv.x < 0.0f || fxUv.x >= 1.0f || fxUv.y < 0.0f || fxUv.y >= 1.0f)) discard;
    if (retroppSpriteArtSample(fxUv, false).a == 0.0f) discard;
    float2 composeDim;
    SourceTexture.GetDimensions(composeDim.x, composeDim.y);
    float2 viewportDim = composeDim / uComposeScale;
    float2 sceneUv     = (pos.xy - float2(rectOffset)) / viewportDim;
    o.retained = retroppHistoryRect(sceneUv, viewportDim, ri, paramsRi);
#else
    // The art read and its discard, as sprite.frag runs them: the chain's displacing steps move the read first
    // (mirrors retropp::spriteDisplacedRead), and a pixel the art leaves transparent is no part of the sprite.
    float2 readUv   = fxUv;
    bool   hasDisp  = false;
    uint   dispEdge = 0u;   // 0 = Blank (out-of-art ⇒ transparent), 1 = Stretch (clamp to the border)
    if ((flags & 32u) != 0u) {
        [loop]
        for (uint di = 0u; di < fxCount; di++) {
            int    dri = int(fxOffset + di);
            float4 dh  = uFxStore.Load(int3(0, dri, 0));   // head: kind, flags
            uint   dk  = (uint)dh.x;
            uint   dfl = (uint)dh.y;
            if ((dfl & 1u) != 0u) continue;                 // a region step is never a displacing re-read
            if (dk == 1u || dk == 2u || dk == 10u) {        // RowDisplacement / Ripple / Swirl
                float4 dp = uFxStore.Load(int3(2, dri, 0));
                if (dk == 1u) {
                    readUv = spriteDisplace(readUv, dp, fdims);
                } else if (dk == 2u) {
                    float4 dg = uFxStore.Load(int3(1, dri, 0));
                    readUv = spriteRipple(readUv, dp, dg, fdims);
                } else {
                    float4 dg = uFxStore.Load(int3(1, dri, 0));
                    readUv = spriteSwirl(readUv, dp, dg, fdims);
                }
                hasDisp  = true;
                dispEdge = ((dfl & 4u) != 0u) ? 1u : 0u;    // kSpriteFxEdgeStretch
            }
        }
    }
    if (!hasDisp && analytic) {
        if (fxUv.x < 0.0f || fxUv.x >= 1.0f || fxUv.y < 0.0f || fxUv.y >= 1.0f) discard;
    }
    if (retroppSpriteArtSample(readUv, hasDisp && dispEdge == 1u).a == 0.0f) discard;
    o.retained = retroppHistoryRect(fxUv, ri, paramsRi, inv0, inv1, inv2, float2(rectOffset));
#endif
    o.coverage = 1.0f;
    return o;
}
