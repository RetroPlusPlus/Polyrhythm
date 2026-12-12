// A Custom effect inside a sprite's region, at either scope. A region's Custom step packs as two records: the
// region record (its shape, alpha and blend, flagged kSpriteFxParamsFollow) and a carrier of kind None whose
// parameter lanes hold the shader's packed cbuffer. The shader runs inside the region's shape ∩ the silhouette
// and its result is graded over the pixel under the region's alpha and blend. On a lens, a custom shader is one
// step in the effect list, so it composes with the built-in Below steps in list order. Coverage:
//
//   Part 1 (device-free): the two-record layout and the CPU evaluation leaving a Custom step at the running
//     color (it cannot run the shader).
//
//   Part 2 (device-backed, via captureViewport): a solid sprite carrying the recolor probe in a region paints
//     the region and nothing else, at full alpha and at half; a chain step and a region step of one shader each
//     read their own parameters; a custom lens composes with a built-in Below Transparency, runs inside a lens's
//     region, and alone paints exactly what it paints with no other step; a region Custom on an
//     emission-declared stage reads its own field at either scope, and a lens's field is filled with the
//     region effect's own parameters.
//
// The expected values. The compose target is R16G16B16A16_FLOAT and captureViewport quantizes
// uint8(clamp(v, 0, 1) · 255 + 0.5): 240/255 stores as 0.94140625 (240) and half of it as 0.470703125 (120),
// whether a GPU rounds a float16 store to nearest or toward zero.

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "retropp/draw_state.h"
#include "retropp/generated/custom_effect_packers.h"  // pack_recolor_probe_frag (reflected from the probe)
#include "retropp/postprocess.h"
#include "retropp/renderer.h"
#include "retropp/viewport.h"

namespace {
using namespace retropp;

constexpr Rgba8 kA{240, 0, 0, 255};
constexpr Rgba8 kB{0, 0, 240, 255};
constexpr Rgba8 kC{0, 240, 0, 255};

// The recolor probe's parameters for `color`: each channel over 255.
ScreenSpaceEffect recolor(PostProcessStageId id, Rgba8 color) {
    ScreenSpaceEffect e{.kind = ScreenSpaceEffectKind::Custom, .customShader = id};
    e.paintR = static_cast<float>(color.r) / 255.0f;
    e.paintG = static_cast<float>(color.g) / 255.0f;
    e.paintB = static_cast<float>(color.b) / 255.0f;
    return e;
}

ScreenSpaceEffect atBelow(ScreenSpaceEffect e) {
    e.scope = ScreenSpaceEffectScope::Below;
    return e;
}

// The region every case uses: a circle in the sprite's own pixels that holds (4, 4) and not (0, 0).
Region eye(std::vector<ScreenSpaceEffect> effects, float alpha = 1.0f) {
    return Region{.key = "eye", .shape = ShapePoints::circle(Point{4, 4}, 2.5f), .effects = std::move(effects),
                  .alpha = alpha};
}

// ── Part 1: the two-record layout (device-free) ─────────────────────────────────────────────────

TEST(SpriteRegionCustomRecords, ACarrierRecordHoldsTheParametersAndIsInertToTheOracle) {
    const auto id = static_cast<PostProcessStageId>(3);
    const ScreenSpaceEffect paint = recolor(id, kB);
    Sprite s{.key = "pip"};
    s.regions = {eye({paint})};

    std::vector<SpriteFxRecord> recs = buildSpriteFxRecords(s);
    ASSERT_EQ(recs.size(), 2u);
    EXPECT_EQ(recs[0].kind, static_cast<std::uint32_t>(ScreenSpaceEffectKind::Custom));
    EXPECT_EQ(recs[0].flags & (kSpriteFxIsRegion | kSpriteFxParamsFollow), kSpriteFxIsRegion | kSpriteFxParamsFollow);
    EXPECT_EQ(recs[1].kind, static_cast<std::uint32_t>(ScreenSpaceEffectKind::None));

    std::array<std::byte, kSpriteFxCustomParamBytes> bytes{};
    const std::uint32_t n = shaders::pack_recolor_probe_frag(paint, bytes.data());
    writeSpriteFxCustomParams(recs[1], std::span<const std::byte>(bytes.data(), n));
    const Vec4 reg0 = spriteFxCustomParamFloat4(recs[1], 0);
    EXPECT_EQ(reg0.x, 0.0f);
    EXPECT_EQ(reg0.y, 0.0f);
    EXPECT_EQ(reg0.z, 240.0f / 255.0f);   // the record store is 32-bit float: the packed value, exactly
    EXPECT_EQ(reg0.w, 0.0f);

    const Vec4 base{0.25f, 0.5f, 0.75f, 1.0f};
    const std::optional<Vec4> out = evalSpriteFxRecords(base, 0.5f, 0.5f, 8, 8, recs);
    ASSERT_TRUE(out.has_value());
    EXPECT_EQ(out->x, base.x);
    EXPECT_EQ(out->y, base.y);
    EXPECT_EQ(out->z, base.z);
    EXPECT_EQ(out->w, base.w);
}

// ── Part 2: the sprite and lens paths (device-backed) ───────────────────────────────────────────

constexpr int kW = 160, kH = 144;
constexpr int kSpriteX = 40, kSpriteY = 40;   // the sprite's "inside" pixel is (44, 44); (40, 40) is outside
                                              // the region and inside the silhouette

#if defined(_WIN32) && (defined(_M_ARM64) || defined(__aarch64__))
inline constexpr bool kDeviceOptional = true;
#else
inline constexpr bool kDeviceOptional = false;
#endif

class SpriteRegionCustom : public ::testing::Test {
protected:
    static inline SDL_GPUDevice* device_ = nullptr;
    static inline std::string    initError_;
    static void SetUpTestSuite() {
        if (!SDL_Init(SDL_INIT_VIDEO)) { initError_ = std::string("SDL_Init failed: ") + SDL_GetError(); return; }
        device_ = SDL_CreateGPUDevice(
            SDL_GPU_SHADERFORMAT_SPIRV | SDL_GPU_SHADERFORMAT_DXIL | SDL_GPU_SHADERFORMAT_METALLIB, false, nullptr);
        if (!device_) initError_ = std::string("SDL_CreateGPUDevice failed: ") + SDL_GetError();
    }
    static void TearDownTestSuite() {
        if (device_) { SDL_DestroyGPUDevice(device_); device_ = nullptr; }
        SDL_Quit();
    }
    void SetUp() override {
        if (!device_) {
            if (kDeviceOptional)
                GTEST_SKIP() << "Windows on ARM has no production-representative GPU backend in CI; the record "
                                "layout is the device-free part, and the D3D12 path is covered by Windows x64. ("
                             << initError_ << ")";
            FAIL() << "no GPU device reachable — " << initError_;
        }
    }
};

// A single-tile atlas whose one 8×8 tile is index 0, under a palette whose entries are all `color`.
struct Art { AtlasId atlas{}; PaletteId palette{}; };
Art uploadSolid(Renderer& r, Rgba8 color) {
    std::array<std::uint8_t, 8 * 8> idxs{};
    const AtlasId a = r.uploadAtlas(idxs.data(), 8, 8).atlasId;
    const std::array<Rgba8, 4> pal{{color, color, color, color}};
    return {a, r.uploadPalette(std::span<const Rgba8>(pal))};
}

// The storage a frame's spans point at, kept alive for as long as the frame is used.
struct Scene {
    std::vector<TileCell> cells;
    std::vector<Sprite>   sprites;
};

// A viewport-sized tile layer keyed "world" of the solid `world`, under a sprite layer keyed "pips" holding
// `sprite` at (kSpriteX, kSpriteY).
FrameDrawState spriteFrame(const Art& world, Sprite sprite, Scene& keep) {
    keep.cells.assign(static_cast<std::size_t>((kW / 8) * (kH / 8)),
                      TileCell{.atlas = world.atlas, .tile = 0, .palette = world.palette});
    DrawLayer back{.key = "world"};
    back.z       = 0;
    back.size    = PixelSize{kW, kH};
    back.content = TileContent{.widthInTiles  = kW / 8,
                               .heightInTiles = kH / 8,
                               .cells         = std::span<const TileCell>(keep.cells)};
    sprite.x = kSpriteX;
    sprite.y = kSpriteY;
    keep.sprites = {std::move(sprite)};
    DrawLayer pips{.key = "pips"};
    pips.z       = 10;
    pips.size    = PixelSize{kW, kH};
    pips.content = SpriteContent{.sprites = std::span<const Sprite>(keep.sprites)};
    FrameDrawState f;
    f.layers = {back, pips};
    return f;
}

Rgba8 at(const std::vector<Rgba8>& px, int x, int y) {
    return px[static_cast<std::size_t>(y) * static_cast<std::size_t>(kW) + static_cast<std::size_t>(x)];
}

::testing::AssertionResult isColor(Rgba8 got, Rgba8 want) {
    if (got.r == want.r && got.g == want.g && got.b == want.b && got.a == want.a)
        return ::testing::AssertionSuccess();
    return ::testing::AssertionFailure() << "got {" << +got.r << ", " << +got.g << ", " << +got.b << ", " << +got.a
                                         << "}, want {" << +want.r << ", " << +want.g << ", " << +want.b << ", "
                                         << +want.a << "}";
}

int rgbSum(Rgba8 c) { return int(c.r) + int(c.g) + int(c.b); }

TEST_F(SpriteRegionCustom, ACustomEffectRunsInsideASpriteRegion) {
    Renderer r{device_, nullptr, ViewportResolution{kW, kH}};
    const PostProcessStageId id = r.registerPostProcessStage("tests/shaders/recolor_probe.frag.hlsl");
    const Art world = uploadSolid(r, kC), pip = uploadSolid(r, kA);

    Scene keep;
    Sprite s{.key = "pip", .atlas = pip.atlas, .tile = 0, .palette = pip.palette};
    s.regions = {eye({recolor(id, kB)})};
    EXPECT_EQ(spriteInlineCustomShader(s), std::optional<PostProcessStageId>{id});   // the sprite's one shader
    const std::vector<Rgba8> got = r.captureViewport(spriteFrame(world, s, keep));
    EXPECT_TRUE(isColor(at(got, 44, 44), kB));   // inside the region: the paint
    EXPECT_TRUE(isColor(at(got, 40, 40), kA));   // outside the region: the art
    EXPECT_TRUE(isColor(at(got, 20, 20), kC));   // outside the sprite: the world
}

TEST_F(SpriteRegionCustom, ARegionCustomGradesUnderTheRegionAlpha) {
    Renderer r{device_, nullptr, ViewportResolution{kW, kH}};
    const PostProcessStageId id = r.registerPostProcessStage("tests/shaders/recolor_probe.frag.hlsl");
    const Art world = uploadSolid(r, kC), pip = uploadSolid(r, kA);

    Scene keep;
    Sprite s{.key = "pip", .atlas = pip.atlas, .tile = 0, .palette = pip.palette};
    s.regions = {eye({recolor(id, kB)}, 0.5f)};
    const std::vector<Rgba8> got = r.captureViewport(spriteFrame(world, s, keep));
    EXPECT_TRUE(isColor(at(got, 44, 44), Rgba8{120, 0, 120, 255}));   // half the art, half the paint
}

TEST_F(SpriteRegionCustom, ARegionCustomBesideAChainCustomOfTheSameShader) {
    Renderer r{device_, nullptr, ViewportResolution{kW, kH}};
    const PostProcessStageId id = r.registerPostProcessStage("tests/shaders/recolor_probe.frag.hlsl");
    const Art world = uploadSolid(r, kC), pip = uploadSolid(r, kA);

    Scene keep;
    Sprite s{.key = "pip", .atlas = pip.atlas, .tile = 0, .palette = pip.palette};
    s.effects = {recolor(id, kC)};
    s.regions = {eye({recolor(id, kB)})};
    const std::vector<Rgba8> got = r.captureViewport(spriteFrame(world, s, keep));
    EXPECT_TRUE(isColor(at(got, 40, 40), kC));   // the chain step's paint
    EXPECT_TRUE(isColor(at(got, 44, 44), kB));   // the region step's paint over it
}

// A lens: an opaque sprite whose effects are all Below scope, over the world kA.
Sprite lens(const Art& art, std::vector<ScreenSpaceEffect> effects, std::vector<Region> regions = {}) {
    Sprite s{.key = "lens", .atlas = art.atlas, .tile = 0, .palette = art.palette};
    s.effects = std::move(effects);
    s.regions = std::move(regions);
    return s;
}

TEST_F(SpriteRegionCustom, ABelowCustomLensComposesWithABuiltInBelowStep) {
    Renderer r{device_, nullptr, ViewportResolution{kW, kH}};
    const PostProcessStageId id = r.registerPostProcessStage("tests/shaders/recolor_probe.frag.hlsl");
    const Art world = uploadSolid(r, kA), art = uploadSolid(r, Rgba8{255, 255, 255, 255});

    ScreenSpaceEffect clear{.kind = ScreenSpaceEffectKind::Transparency};
    clear.stencil = StencilMode::TransparentInside;
    Scene keepBoth, keepAlone;
    const std::vector<Rgba8> both =
        r.captureViewport(spriteFrame(world, lens(art, {atBelow(recolor(id, kB)), atBelow(clear)}), keepBoth));
    const std::vector<Rgba8> alone =
        r.captureViewport(spriteFrame(world, lens(art, {atBelow(recolor(id, kB))}), keepAlone));
    EXPECT_TRUE(isColor(at(both, 44, 44), kA));    // the Transparency after the paint leaves the scene
    EXPECT_TRUE(isColor(at(alone, 44, 44), kB));   // the control: the paint alone
}

TEST_F(SpriteRegionCustom, ACustomEffectRunsInsideASpriteBelowRegion) {
    Renderer r{device_, nullptr, ViewportResolution{kW, kH}};
    const PostProcessStageId id = r.registerPostProcessStage("tests/shaders/recolor_probe.frag.hlsl");
    const Art world = uploadSolid(r, kA), art = uploadSolid(r, Rgba8{255, 255, 255, 255});

    Scene keep;
    const Sprite regionLens = lens(art, {}, {eye({atBelow(recolor(id, kB))})});
    EXPECT_EQ(spriteBelowInlineCustomShader(regionLens),
              std::optional<PostProcessStageId>{id});   // the lens's one shader
    const std::vector<Rgba8> got = r.captureViewport(spriteFrame(world, regionLens, keep));
    EXPECT_TRUE(isColor(at(got, 44, 44), kB));   // inside the lens's region: the paint over the scene
    EXPECT_TRUE(isColor(at(got, 40, 40), kA));   // inside the lens, outside the region: the scene
}

TEST_F(SpriteRegionCustom, ALoneCustomLensIsUnchanged) {
    Renderer r{device_, nullptr, ViewportResolution{kW, kH}};
    const PostProcessStageId id = r.registerPostProcessStage("tests/shaders/recolor_probe.frag.hlsl");
    const Art world = uploadSolid(r, kA), art = uploadSolid(r, Rgba8{255, 255, 255, 255});

    Scene keep;
    const std::vector<Rgba8> got =
        r.captureViewport(spriteFrame(world, lens(art, {atBelow(recolor(id, kB))}), keep));
    EXPECT_TRUE(isColor(at(got, 44, 44), kB));   // the lens: the paint
    EXPECT_TRUE(isColor(at(got, 20, 20), kA));   // outside it: the scene
}

// An emission-declared stage in a sprite's region reads the field of its own region effect. emission_layer_probe
// adds its blurred art brightpass over the art, emission_layer_probe_plain returns the art, so inside the region
// the two differ by the field and outside it both are the art.
TEST_F(SpriteRegionCustom, ARegionCustomOnAnEmissionStageReadsItsOwnField) {
    Renderer r{device_, nullptr, ViewportResolution{kW, kH}};
    const PostProcessStageId emit  = r.registerPostProcessStage("tests/shaders/emission_layer_probe.frag.hlsl");
    const PostProcessStageId plain = r.registerPostProcessStage("tests/shaders/emission_layer_probe_plain.frag.hlsl");
    const Art world = uploadSolid(r, kC), pip = uploadSolid(r, Rgba8{150, 150, 150, 255});

    auto glowing = [&](PostProcessStageId id) {
        Sprite s{.key = "pip", .atlas = pip.atlas, .tile = 0, .palette = pip.palette};
        s.regions = {eye({ScreenSpaceEffect{.kind = ScreenSpaceEffectKind::Custom, .customShader = id,
                                            .radius = 8.0f, .threshold = 0}})};
        return s;
    };
    Scene keepEmit, keepPlain;
    const std::vector<Rgba8> gEmit  = r.captureViewport(spriteFrame(world, glowing(emit), keepEmit));
    const std::vector<Rgba8> gPlain = r.captureViewport(spriteFrame(world, glowing(plain), keepPlain));
    EXPECT_GT(rgbSum(at(gEmit, 44, 44)), rgbSum(at(gPlain, 44, 44)) + 40)
        << "the region's custom step read no field";
    EXPECT_TRUE(isColor(at(gPlain, 44, 44), Rgba8{150, 150, 150, 255}));
    EXPECT_TRUE(isColor(at(gEmit, 40, 40), Rgba8{150, 150, 150, 255}));   // outside the region: the art
}

// A lens stage's emission() body fills the field of a region effect with that effect's parameters:
// emission_below_gain_probe scales the scene's blue by `haloGain`, so a region effect with `haloGain` 1 glows
// over a blue scene and one with `haloGain` 0 adds nothing.
TEST_F(SpriteRegionCustom, ALensRegionFillsItsFieldWithItsOwnParameters) {
    Renderer r{device_, nullptr, ViewportResolution{kW, kH}};
    const PostProcessStageId id = r.registerPostProcessStage("tests/shaders/emission_below_gain_probe.frag.hlsl");
    const Art world = uploadSolid(r, kB), art = uploadSolid(r, Rgba8{255, 255, 255, 255});

    auto halo = [&](float gain) {
        ScreenSpaceEffect e{.kind = ScreenSpaceEffectKind::Custom, .customShader = id, .radius = 8.0f,
                            .threshold = 0};
        e.haloGain = gain;
        return lens(art, {}, {eye({atBelow(e)})});
    };
    Scene keepOn, keepOff;
    const std::vector<Rgba8> on  = r.captureViewport(spriteFrame(world, halo(1.0f), keepOn));
    const std::vector<Rgba8> off = r.captureViewport(spriteFrame(world, halo(0.0f), keepOff));
    EXPECT_GT(rgbSum(at(on, 44, 44)), rgbSum(at(off, 44, 44)) + 40) << "the region's field held no light";
    EXPECT_TRUE(isColor(at(off, 44, 44), kB));   // haloGain 0: the scene alone
    EXPECT_TRUE(isColor(at(on, 40, 40), kB));    // outside the region: the scene
}

}  // namespace
