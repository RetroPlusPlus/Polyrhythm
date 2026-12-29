// Sprite-path preamble — the sprite-variant counterpart to retropp_effect.hlsli. A generated sprite-custom
// variant (gen_shader.cmake SPRITE mode) injects this at sprite.frag's `@retropp:sprite-custom-hook` marker
// so a game's custom body (main → retroppCustomMain) runs INLINE in the sprite fragment — zero added render
// passes, N-flat in the sprite count. The custom body samples through sampleSource() and reads its own params
// exactly as on the layer path; the only differences the sprite path imposes are provided here:
//
//   * sampleSource(uv) reads the SPRITE'S OWN ART (the infinite transparent field via retroppSpriteArtSample),
//     not a composited frame. A Layer-scope custom effect transforms the sprite's own pixels; a custom that
//     must read the composited SCENE beneath the sprite is a Below-scope effect (a separate, scene-facing path).
//   * The art read is nearest at art-pixel granularity, so there is no compose-grid quantization — the engine
//     cbuffer values are sprite-path constants and paramRow / paramRowAtUv return 0 (no row table on the sprite
//     path). A shader that reads SourceTexture / RowDataTexture DIRECTLY (bypassing sampleSource) can't compile
//     as a sprite variant — those registers are the sprite's atlas / palette stores — so it declares
//     // @retropp:no-sprite and stays off the sprite path.
//   * Params are float-typed (float / float2 / float3 / float4); a shader whose cbuffer carries an int / uint
//     field gets no sprite variant (the sprite-effect store is a float texture; float values round-trip
//     bit-exact, arbitrary integer bit patterns risk denormal flush). Layer / Below use of that shader is
//     unaffected.
//
//   * In a region at RegionMeasure::Shape the body measures the region's box in the quad: `uv` runs 0 to 1 across
//     it, uViewportW / uViewportH read its size in art pixels, and sampleSource() reads the art under that point of
//     the box, Blank outside the box and Stretch repeating its border texel. The box rides the region's record
//     (kSpriteFxMeasureShape); everywhere else the body measures the quad, as above.
//
// The sprite context (gSprite*) this reads is published by sprite.frag's main() before the effect loop; this
// block is injected AFTER retroppSpriteArtSample so sampleSource resolves it.

// Per-fragment evaluation context (set by the generated wrapper before the body runs; the standard preamble's
// retroppTrueUv / retroppEvalUv). On the sprite path the body evaluates at the within-sprite quad coordinate
// directly (the art read is already nearest), so the two coincide.
static float2 retroppTrueUv;
static float2 retroppEvalUv;

// The edge sampleSource() obeys for the CURRENT custom step (from the effect's `edge`): 0 = Blank (transparent
// outside the art, the default), 1 = Stretch (clamp to the border texel). The wrapper reads it off the record.
static uint retroppSpriteEdgeStretch;

// Engine-cbuffer stand-ins (the standard preamble's RetroppEngineEffect fields) as sprite-path constants, so a
// body that references them compiles unchanged. No compose-grid snap and no row table apply on the sprite path.
static uint  uEdgeClamp    = 0u;
static uint  uRowTableY    = 0u;
static uint  uRowTableRows = 0u;
static uint  uSnap         = 0u;
static float uViewportW    = 0.0f;
static float uViewportH    = 0.0f;

// The frame the current step measures, as an origin and size in the quad's uv, and whether it is a region's box
// (retroppFramed) rather than the quad itself. Set by the wrapper from the step's record before the body runs.
static float4 retroppFrame  = float4(0.0f, 0.0f, 1.0f, 1.0f);
static bool   retroppFramed = false;

// The quad's uv as the frame's uv, and back.
float2 retroppToFrame(float2 uv)   { return (uv - retroppFrame.xy) / retroppFrame.zw; }
float2 retroppFromFrame(float2 uv) { return retroppFrame.xy + uv * retroppFrame.zw; }

// Enter the frame record `ri` measures: its region's box when the record carries kSpriteFxMeasureShape (the box on
// pad0 and the inverse rows' last lanes), else the quad. In the box, the size uniforms read its size in art pixels.
void retroppEnterRecordFrame(int ri) {
    retroppFramed = (((uint)uFxStore.Load(int3(0, ri, 0)).y) & 16u) != 0u;
    if (!retroppFramed) {
        retroppFrame = float4(0.0f, 0.0f, 1.0f, 1.0f);
        uViewportW   = 0.0f;
        uViewportH   = 0.0f;
        return;
    }
    retroppFrame = float4(uFxStore.Load(int3(1, ri, 0)).w, uFxStore.Load(int3(3, ri, 0)).w,
                          uFxStore.Load(int3(4, ri, 0)).w, uFxStore.Load(int3(5, ri, 0)).w);
    const float2 art = float2((float)(gSpritePackedSize >> 16), (float)(gSpritePackedSize & 0xFFFFu));
    uViewportW = round(art.x * retroppFrame.z);
    uViewportH = round(art.y * retroppFrame.w);
}

#ifdef RETROPP_SPRITE_CUSTOM_HISTORY
// The game time since the previous frame, in ticks: the uHistorySpan lane of the fragment's uniform block, which
// a history stage's variant declares.
float historySpan() { return uHistorySpan; }
#endif

// The center of the ART cell `uv` falls in (the sprite's own art-pixel grid, over the frame the step measures) —
// the sprite-path analog of the standard preamble's retroppSnapToCellCenter (which snaps to the viewport grid). A
// body that snaps gets the sprite's art granularity. A non-positive dimension leaves that axis unchanged.
float2 retroppSnapToCellCenter(float2 uv) {
    int2  szc  = int2((int)(gSpritePackedSize >> 16), (int)(gSpritePackedSize & 0xFFFFu));
    float2 dims = round(float2(szc) * retroppFrame.zw);
    float2 c    = uv;
    if (dims.x > 0.0f) c.x = (floor(uv.x * dims.x) + 0.5f) / dims.x;
    if (dims.y > 0.0f) c.y = (floor(uv.y * dims.y) + 0.5f) / dims.y;
    return c;
}

// THE sample function — the sprite's own art at `uv` under the current step's edge (Blank = transparent outside
// the art, the default; Stretch = clamp to the border). Nearest at art-pixel granularity. In a region's box the
// read is the art under that point of the box, and the edge rule is the box's. CPU mirror: the
// sprite path reads through retropp::retroppSpriteArtSample's equivalent (the sprite fragment's own read).
#if defined(RETROPP_SPRITE_CUSTOM_HISTORY) && defined(RETROPP_ADDITIVE)
// Set by the pass that writes the retained value of a stage declaring both `// @retropp:additive` and
// `// @retropp:history` while it evaluates that value. While it is set, sampleSource() answers zero, so the stage
// retains its delta, as its fullscreen passes do.
static bool retroppZeroSource = false;
#endif
float4 sampleSource(float2 uv) {
#if defined(RETROPP_SPRITE_CUSTOM_HISTORY) && defined(RETROPP_ADDITIVE)
    if (retroppZeroSource) return float4(0.0f, 0.0f, 0.0f, 0.0f);
#endif
    const bool stretch = retroppSpriteEdgeStretch != 0u;
    if (retroppFramed) {
        if (!stretch && (uv.x < 0.0f || uv.x >= 1.0f || uv.y < 0.0f || uv.y >= 1.0f))
            return float4(0.0f, 0.0f, 0.0f, 0.0f);                      // off the box, Blank → transparent
        const float2 art = float2((float)(gSpritePackedSize >> 16), (float)(gSpritePackedSize & 0xFFFFu));
        const float2 lo  = (round(retroppFrame.xy * art) + 0.5f) / art;
        const float2 hi  = (round((retroppFrame.xy + retroppFrame.zw) * art) - 0.5f) / art;
        return retroppSpriteArtSample(clamp(retroppFromFrame(uv), lo, hi), stretch);  // Stretch repeats the border
    }
    return retroppSpriteArtSample(uv, stretch);
}

// The per-row data table is unavailable on the sprite path (no row store is bound to the sprite fragment) —
// the helpers return 0, so a body that reads a table simply gets no contribution.
float4 paramRow(uint i) { return float4(0.0f, 0.0f, 0.0f, 0.0f); }
float4 paramRowAtUv(float2 uv) { return float4(0.0f, 0.0f, 0.0f, 0.0f); }

// History consumer (a sprite-path variant of an `// @retropp:history` stage, compiled with
// `#define RETROPP_SPRITE_CUSTOM_HISTORY`): the sprite-history store holding what the stage retained for each
// sprite on the previous frame, the coverage of the pixels it wrote, and the rect table that finds a sprite's
// image there — the three storage textures after the sprite fragment's rect table, t6..t8.
// sampleHistory() reads them.
#ifdef RETROPP_SPRITE_CUSTOM_HISTORY
Texture2DArray<float4> uHistoryStore    : register(t6, space2);
Texture2DArray<float>  uHistoryCoverage : register(t7, space2);
Texture2D<float4>      uHistoryRects    : register(t8, space2);
#endif
