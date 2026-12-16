// A `// @retropp:history` stage on a sprite. At Layer scope the stage's sampleSource reads the sprite's own art, and
// its history is kept in the sprite's own pixels: what it retained moves with the sprite. At Below scope (a lens)
// sampleSource reads the scene beneath, and its history is kept on the screen. Each is kept per sprite and stage.
// Coverage:
//
//   Part 1 (device-free): a history stage has the two variants that fill a sprite's retained image, one for each
//     scope; a plain stage has neither.
//
//   Part 2 (device-backed): a windowless renderer driven by renderFrame, with each frame's timing published first.
//     A solid sprite changes color between frames by changing its palette, and every expected pixel is the
//     float16 arithmetic of history_probe's blend at persistence 0.5: the sprite's own art retained, the retained
//     image following the sprite, two sprites keeping their own, a sprite that appears reading its art, a
//     history() body retaining the art, an additive stage reading zero where it retained nothing and retaining its
//     delta, a lens retaining the scene where it stood and nowhere else, a region effect retaining the sprite, a
//     compose-grid change keeping what was retained, and the span history_span_probe reads in a sprite stage, in
//     a lens and in the fill that retains each.
//
// The expected values. The compose target is R16G16B16A16_FLOAT and captureViewport quantizes
// uint8(clamp(v, 0, 1) · 255 + 0.5): 240/255 stores as 0.94140625 (240) and half of it as 0.470703125 (120),
// whether a GPU rounds a float16 store to nearest or toward zero. A span is a quarter of itself in the span
// probe's red, exact in float16: 1.5 → 0.375 (96), 0.25 → 0.0625 (16), 0 → 0.

#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "retropp/draw_state.h"
#include "retropp/frame_timing.h"
#include "retropp/literal_path.h"
#include "retropp/renderer.h"
#include "retropp/shader_registry.h"
#include "retropp/viewport.h"

namespace {
using namespace retropp;

// ── Part 1: the fill variants (device-free) ─────────────────────────────────────────────────────

constexpr LiteralPath kHistory{"tests/shaders/history_probe.frag.hlsl"};           // @retropp:history
constexpr LiteralPath kInput{"tests/shaders/history_probe_input.frag.hlsl"};       // + a history() body
constexpr LiteralPath kBoth{"tests/shaders/history_emission_probe.frag.hlsl"};     // emission + history
constexpr LiteralPath kAdditive{"tests/shaders/history_additive_probe.frag.hlsl"}; // additive + history
constexpr LiteralPath kSpan{"tests/shaders/history_span_probe.frag.hlsl"};          // the span and the history

TEST(CustomHistorySpriteRegistry, AHistoryStageHasItsFillVariants) {
    for (const LiteralPath path : {kHistory, kInput, kBoth}) {
        EXPECT_NE(detail::findHistoryRectShaderVariants(path.view()), nullptr) << path.c_str();
        EXPECT_NE(detail::findHistoryRectBelowShaderVariants(path.view()), nullptr) << path.c_str();
    }
    EXPECT_EQ(detail::findHistoryRectShaderVariants("tests/shaders/effect_probe.frag.hlsl"), nullptr);
    EXPECT_EQ(detail::findHistoryRectBelowShaderVariants("tests/shaders/effect_probe.frag.hlsl"), nullptr);
}

// ── Part 2: a sprite's retained image across frames (device-backed) ─────────────────────────────

constexpr int kW = 160, kH = 144;

constexpr Rgba8 kA{240, 0, 0, 255};
constexpr Rgba8 kB{0, 0, 240, 255};
constexpr Rgba8 kC{0, 240, 0, 255};
constexpr Rgba8 kHalf{120, 0, 120, 255};   // lerp(kB, kA, 0.5)

#if defined(_WIN32) && (defined(_M_ARM64) || defined(__aarch64__))
inline constexpr bool kDeviceOptional = true;
#else
inline constexpr bool kDeviceOptional = false;
#endif

class CustomHistorySprite : public ::testing::Test {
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
                GTEST_SKIP() << "Windows on ARM has no production-representative GPU backend in CI; the variant "
                                "lookup is the device-free part, and the D3D12 path is covered by Windows x64. ("
                             << initError_ << ")";
            FAIL() << "no GPU device reachable — " << initError_;
        }
        publishFrameTiming(FrameTiming{});  // each case starts from the zero timing on this thread
    }
    void TearDown() override { publishFrameTiming(FrameTiming{}); }
};

// A single-tile atlas whose one 8×8 tile is index 0, under a palette whose entries are all `color`.
struct Art { AtlasId atlas{}; PaletteId palette{}; };
Art uploadSolid(Renderer& r, Rgba8 color) {
    std::array<std::uint8_t, 8 * 8> idxs{};
    const AtlasId a = r.uploadAtlas(idxs.data(), 8, 8).atlasId;
    const std::array<Rgba8, 4> pal{{color, color, color, color}};
    return {a, r.uploadPalette(std::span<const Rgba8>(pal))};
}

// The renderer a case drives, the stage it registers, and the solids it switches between. A sprite keeps the
// atlas of `a` and changes color by taking the palette of `a`, `b` or `c`.
struct Rig {
    Renderer           r;
    PostProcessStageId id{};
    Art                a, b, c, white;
    Rig(SDL_GPUDevice* device, LiteralPath path)
        : r{device, nullptr, ViewportResolution{kW, kH}} {   // windowless: renderFrame composes, no blit
        r.automaticInterpolation(false);  // the submission composes verbatim; the history advances per frame either way
        id    = r.registerPostProcessStage(path);
        a     = uploadSolid(r, kA);
        b     = uploadSolid(r, kB);
        c     = uploadSolid(r, kC);
        white = uploadSolid(r, Rgba8{255, 255, 255, 255});
    }
    [[nodiscard]] ScreenSpaceEffect stage(ScreenSpaceEffectScope scope = ScreenSpaceEffectScope::Layer) const {
        ScreenSpaceEffect e{.kind = ScreenSpaceEffectKind::Custom, .customShader = id};
        e.persistence = 0.5f;
        e.scope       = scope;
        return e;
    }
    // A sprite keyed `key` at (x, y) whose 8×8 art is the solid `color`.
    [[nodiscard]] Sprite sprite(const char* key, int x, int y, const Art& color) const {
        return Sprite{.key = key, .x = x, .y = y, .atlas = a.atlas, .tile = 0, .palette = color.palette};
    }
};

// The storage a frame's spans point at, kept alive for as long as the frame is used.
struct Scene {
    std::vector<TileCell> cells;
    std::vector<Sprite>   sprites;
};

// A viewport-sized tile layer keyed "world" of the solid `world`, under a sprite layer keyed "pips" holding
// `sprites`.
FrameDrawState spriteFrame(const Art& world, std::vector<Sprite> sprites, Scene& keep) {
    keep.cells.assign(static_cast<std::size_t>((kW / 8) * (kH / 8)),
                      TileCell{.atlas = world.atlas, .tile = 0, .palette = world.palette});
    DrawLayer back{.key = "world"};
    back.z       = 0;
    back.size    = PixelSize{kW, kH};
    back.content = TileContent{.widthInTiles  = kW / 8,
                               .heightInTiles = kH / 8,
                               .cells         = std::span<const TileCell>(keep.cells)};
    keep.sprites = std::move(sprites);
    DrawLayer pips{.key = "pips"};
    pips.z       = 10;
    pips.size    = PixelSize{kW, kH};
    pips.content = SpriteContent{.sprites = std::span<const Sprite>(keep.sprites)};
    FrameDrawState f;
    f.layers = {back, pips};
    return f;
}

// A frame in which the run loop committed a tick. The history advances on every frame, a tick or not.
void tick(Renderer& r, const FrameDrawState& frame) {
    publishFrameTiming(FrameTiming{.tickAdvanced = true});
    r.renderFrame(frame);
}

// A frame rendered at game time `tick` − 1 + `subTick`: the span a history stage reads is the difference from the
// previous frame's.
void composeAt(Renderer& r, std::uint64_t tick, float subTick, const FrameDrawState& frame) {
    publishFrameTiming(FrameTiming{.subTick = subTick, .tick = tick});
    r.renderFrame(frame);
}

Rgba8 at(const std::vector<Rgba8>& px, int x, int y, int width = kW) {
    return px[static_cast<std::size_t>(y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x)];
}

::testing::AssertionResult isColor(Rgba8 got, Rgba8 want) {
    if (got.r == want.r && got.g == want.g && got.b == want.b && got.a == want.a)
        return ::testing::AssertionSuccess();
    return ::testing::AssertionFailure() << "got {" << +got.r << ", " << +got.g << ", " << +got.b << ", " << +got.a
                                         << "}, want {" << +want.r << ", " << +want.g << ", " << +want.b << ", "
                                         << +want.a << "}";
}

// The sprite `key` at (x, y) in `color`, carrying the stage in its effects.
Sprite withStage(const Rig& g, const char* key, int x, int y, const Art& color) {
    Sprite s  = g.sprite(key, x, y, color);
    s.effects = {g.stage()};
    return s;
}

// A lens at (x, y): the opaque white sprite keyed "lens", carrying the stage at Below scope.
Sprite lensAt(const Rig& g, int x, int y) {
    Sprite s{.key = "lens", .x = x, .y = y, .atlas = g.white.atlas, .tile = 0, .palette = g.white.palette};
    s.effects = {g.stage(ScreenSpaceEffectScope::Below)};
    return s;
}

TEST_F(CustomHistorySprite, ASpriteStageRetainsItsOwnArt) {
    Rig   g{device_, kHistory};
    Scene keepA, keepB;
    const FrameDrawState frameA = spriteFrame(g.c, {withStage(g, "pip", 40, 40, g.a)}, keepA);
    const FrameDrawState frameB = spriteFrame(g.c, {withStage(g, "pip", 40, 40, g.b)}, keepB);
    tick(g.r, frameA);
    tick(g.r, frameB);
    EXPECT_TRUE(isColor(at(g.r.captureViewport(frameB), 44, 44), kHalf)) << "the art B over the retained A";
}

TEST_F(CustomHistorySprite, ASpriteHistoryFollowsTheSprite) {
    Rig   g{device_, kHistory};
    Scene keepA, keepB;
    const FrameDrawState frameA = spriteFrame(g.c, {withStage(g, "pip", 0, 0, g.a)}, keepA);
    const FrameDrawState frameB = spriteFrame(g.c, {withStage(g, "pip", 40, 40, g.b)}, keepB);
    tick(g.r, frameA);
    tick(g.r, frameB);
    const std::vector<Rgba8> px = g.r.captureViewport(frameB);
    EXPECT_TRUE(isColor(at(px, 44, 44), kHalf)) << "what the sprite retained at (0, 0), where it stands now";
    EXPECT_TRUE(isColor(at(px, 4, 4), kC)) << "where it stood: the world";
}

TEST_F(CustomHistorySprite, TwoSpritesWithOneStageKeepSeparateHistories) {
    Rig   g{device_, kHistory};
    Scene keepA, keepB;
    // The two sprites hold different colors on the first tick, so each reads back only what it retained itself.
    const FrameDrawState frameA =
        spriteFrame(g.c, {withStage(g, "pip", 0, 0, g.a), withStage(g, "pip2", 40, 40, g.c)}, keepA);
    const FrameDrawState frameB =
        spriteFrame(g.c, {withStage(g, "pip", 0, 0, g.b), withStage(g, "pip2", 40, 40, g.a)}, keepB);
    tick(g.r, frameA);
    tick(g.r, frameB);
    const std::vector<Rgba8> px = g.r.captureViewport(frameB);
    EXPECT_TRUE(isColor(at(px, 44, 44), Rgba8{120, 120, 0, 255})) << "pip2's art A over its own retained C";
    EXPECT_TRUE(isColor(at(px, 4, 4), kHalf)) << "pip's art B over its own retained A";
}

TEST_F(CustomHistorySprite, ASpriteThatAppearsReadsItsArt) {
    {
        Rig   g{device_, kHistory};
        Scene keepNone, keepB;
        const FrameDrawState frameNone = spriteFrame(g.c, {}, keepNone);
        const FrameDrawState frameB    = spriteFrame(g.c, {withStage(g, "pip", 40, 40, g.b)}, keepB);
        tick(g.r, frameNone);
        tick(g.r, frameB);
        EXPECT_TRUE(isColor(at(g.r.captureViewport(frameB), 44, 44), kB)) << "nothing retained: the art";
    }
    {
        // A sprite that comes back after a frame without it. The store's two halves alternate, so the half its
        // first frame wrote is written again two frames later — for "pip2" alone — and is what the fourth frame
        // reads. "pip" is absent from that pack, so it reads its art; "pip2" stands where "pip" does.
        Rig   g{device_, kHistory};
        Scene keepA, keepC, keepB;
        const FrameDrawState frameA = spriteFrame(g.c, {withStage(g, "pip", 40, 40, g.a)}, keepA);
        const FrameDrawState frameC = spriteFrame(g.c, {withStage(g, "pip2", 40, 40, g.c)}, keepC);
        const FrameDrawState frameB = spriteFrame(g.c, {withStage(g, "pip", 40, 40, g.b)}, keepB);
        tick(g.r, frameA);
        tick(g.r, frameC);
        tick(g.r, frameC);
        tick(g.r, frameB);
        EXPECT_TRUE(isColor(at(g.r.captureViewport(frameB), 44, 44), kB)) << "back after a frame away: the art";
    }
}

TEST_F(CustomHistorySprite, ABodyRetainsTheSpriteInput) {
    Rig   g{device_, kInput};
    Scene keepA, keepB;
    const FrameDrawState frameA = spriteFrame(g.c, {withStage(g, "pip", 40, 40, g.a)}, keepA);
    const FrameDrawState frameB = spriteFrame(g.c, {withStage(g, "pip", 40, 40, g.b)}, keepB);
    tick(g.r, frameA);
    tick(g.r, frameB);
    EXPECT_TRUE(isColor(at(g.r.captureViewport(frameB), 44, 44), kHalf));
    tick(g.r, frameB);
    EXPECT_TRUE(isColor(at(g.r.captureViewport(frameB), 44, 44), kB)) << "the retained input is the art B itself";
}

// history_additive_probe returns sampleSource(uv) + (0.25, 0, 0, 0) + 0.5 · sampleHistory(uv). On the first tick the
// stage has retained nothing and sampleHistory answers zero: kB + 0.25 red = {64, 0, 240, 255}. The stage retains its
// delta, (0.25, 0, 0, 0), so the second tick adds half of it: {96, 0, 240, 255} — the bytes the fullscreen paths read.
TEST_F(CustomHistorySprite, AnAdditiveSpriteStageReadsZeroWhereItRetainedNothing) {
    Rig   g{device_, kAdditive};
    Scene keep;
    const FrameDrawState frame = spriteFrame(g.c, {withStage(g, "pip", 40, 40, g.b)}, keep);
    tick(g.r, frame);
    EXPECT_TRUE(isColor(at(g.r.captureViewport(frame), 44, 44), Rgba8{64, 0, 240, 255})) << "nothing retained: zero";
    tick(g.r, frame);
    EXPECT_TRUE(isColor(at(g.r.captureViewport(frame), 44, 44), Rgba8{96, 0, 240, 255})) << "the retained delta";
}

TEST_F(CustomHistorySprite, ALensRetainsOnTheScreen) {
    Rig   g{device_, kHistory};
    Scene keepA, keepB;
    const FrameDrawState frameA = spriteFrame(g.a, {lensAt(g, 40, 40)}, keepA);
    const FrameDrawState frameB = spriteFrame(g.b, {lensAt(g, 40, 40)}, keepB);
    tick(g.r, frameA);
    tick(g.r, frameB);
    const std::vector<Rgba8> px = g.r.captureViewport(frameB);
    EXPECT_TRUE(isColor(at(px, 44, 44), kHalf)) << "the scene B over the retained scene A";
    EXPECT_TRUE(isColor(at(px, 20, 20), kB)) << "outside the lens: the scene";
}

TEST_F(CustomHistorySprite, ALensThatMovedReadsTheSceneWhereItWasNot) {
    Rig   g{device_, kHistory};
    Scene keepA, keepB;
    const FrameDrawState frameA = spriteFrame(g.a, {lensAt(g, 0, 0)}, keepA);
    const FrameDrawState frameB = spriteFrame(g.b, {lensAt(g, 4, 4)}, keepB);
    tick(g.r, frameA);
    tick(g.r, frameB);
    const std::vector<Rgba8> px = g.r.captureViewport(frameB);
    EXPECT_TRUE(isColor(at(px, 6, 6), kHalf)) << "where the lens stood on the previous frame";
    EXPECT_TRUE(isColor(at(px, 10, 10), kB)) << "where it did not: the scene";
}

TEST_F(CustomHistorySprite, ASpriteRegionHistoryRetainsInsideTheRegion) {
    Rig  g{device_, kHistory};
    auto eyed = [&](const Art& color) {
        Sprite s  = g.sprite("pip", 40, 40, color);
        s.regions = {Region{.key = "eye", .shape = ShapePoints::circle(Point{4, 4}, 2.5f), .effects = {g.stage()}}};
        return s;
    };
    Scene keepA, keepB;
    const FrameDrawState frameA = spriteFrame(g.c, {eyed(g.a)}, keepA);
    const FrameDrawState frameB = spriteFrame(g.c, {eyed(g.b)}, keepB);
    tick(g.r, frameA);
    tick(g.r, frameB);
    const std::vector<Rgba8> px = g.r.captureViewport(frameB);
    EXPECT_TRUE(isColor(at(px, 44, 44), kHalf)) << "inside the region";
    EXPECT_TRUE(isColor(at(px, 40, 40), kB)) << "outside the region: the art";
}

TEST_F(CustomHistorySprite, ASpriteHistorySurvivesAComposeGridChange) {
    Rig   g{device_, kHistory};
    Scene keepA, keepB;
    const FrameDrawState frameA = spriteFrame(g.c, {withStage(g, "pip", 40, 40, g.a)}, keepA);
    const FrameDrawState frameB = spriteFrame(g.c, {withStage(g, "pip", 40, 40, g.b)}, keepB);
    tick(g.r, frameA);
    tick(g.r, frameB);
    const std::vector<Rgba8> px = g.r.captureViewport(frameB, 2);
    ASSERT_EQ(px.size(), static_cast<std::size_t>(2 * kW) * static_cast<std::size_t>(2 * kH));
    EXPECT_TRUE(isColor(at(px, 88, 88, 2 * kW), kHalf));
}

// history_span_probe's red is the span over four and its green the red the stage retained on the previous frame.
// A sprite stage's sampleSource reads its kB art, a lens's the kC scene: red 0 either way, so green is the span
// lane of the previous frame's output, which the fill retained.
TEST_F(CustomHistorySprite, TheSpanReachesASpriteStageAndItsFill) {
    Rig   g{device_, kSpan};
    Scene keep;
    const FrameDrawState frame = spriteFrame(g.c, {withStage(g, "pip", 40, 40, g.b)}, keep);
    composeAt(g.r, 1, 0.0f, frame);
    EXPECT_TRUE(isColor(at(g.r.captureViewport(frame), 44, 44), Rgba8{0, 0, 0, 255})) << "the first frame: span 0";
    composeAt(g.r, 2, 0.5f, frame);
    EXPECT_TRUE(isColor(at(g.r.captureViewport(frame), 44, 44), Rgba8{96, 0, 0, 255})) << "span 1.5";
    composeAt(g.r, 2, 0.75f, frame);
    EXPECT_TRUE(isColor(at(g.r.captureViewport(frame), 44, 44), Rgba8{16, 96, 0, 255}))
        << "span 0.25 over the 1.5 the fill retained";
}

TEST_F(CustomHistorySprite, TheSpanReachesALensAndItsFill) {
    Rig    g{device_, kSpan};
    Scene  keep;
    Sprite lens = g.sprite("pip", 40, 40, g.b);
    lens.effects = {g.stage(ScreenSpaceEffectScope::Below)};
    const FrameDrawState frame = spriteFrame(g.c, {lens}, keep);
    composeAt(g.r, 1, 0.0f, frame);
    EXPECT_TRUE(isColor(at(g.r.captureViewport(frame), 44, 44), Rgba8{0, 0, 0, 255})) << "the first frame: span 0";
    composeAt(g.r, 2, 0.5f, frame);
    EXPECT_TRUE(isColor(at(g.r.captureViewport(frame), 44, 44), Rgba8{96, 0, 0, 255})) << "span 1.5";
    composeAt(g.r, 2, 0.75f, frame);
    EXPECT_TRUE(isColor(at(g.r.captureViewport(frame), 44, 44), Rgba8{16, 96, 0, 255}))
        << "span 0.25 over the 1.5 the fill retained";
}

}  // namespace
