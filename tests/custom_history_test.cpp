// A custom post-process stage that declares `// @retropp:history` reads what it retained on the previous frame
// through sampleHistory(uv), and the game time since that frame, in ticks, through historySpan(). Coverage:
//
//   Part 1 (device-free): the registry round-trip — a declared stage is a history consumer, a plain or
//     emission-only stage is not, a stage declaring both is both, and a history stage keeps every variant a
//     custom stage of its kind has (sprite, sprite-below and gather; batched when it is additive).
//
//   Part 2 (device-backed): a windowless renderer driven by renderFrame, with each frame's timing published
//     first. A solid frame changes color between frames, and every expected pixel is the float16 arithmetic of
//     the probe's blend: what is retained (the stage's output, or its history() body), when it advances (on
//     every frame, whether the frame carried a tick or not), whose it is (the frame's and each layer's own, and
//     none for a layer whose key is degenerate), what a region keeps (its box), the first frame and a pixel
//     nothing was written to (the source, or zero on an additive stage), what an additive stage retains (its
//     delta, on the batched and the per-region path alike), a stage absent for a compose, a compose-grid change,
//     a capture (it reads the history and writes nothing to it), the gathered and batched region paths, a
//     gathered run as a layer's last step, the emission extract's read, a frame carrying a history stage
//     composing on every frame, and the span each site reads (history_span_probe, its additive and emission
//     siblings: the frame's chain, a gathered run, a batched run, a lone region, the emission extract).
//
// The expected values. The compose target is R16G16B16A16_FLOAT and captureViewport quantizes
// uint8(clamp(v, 0, 1) · 255 + 0.5): 240/255 → 0.94140625 (240); half 0.470703125 (120); quarter 0.2353515625
// (60); (0.94140625 + 0.470703125) / 2 = 0.7060546875 (180); 0.11767578125 (30); 0.058837890625 (15);
// (0.94140625 + 0.7060546875) / 2 = 0.82373046875 (210); (0.94140625 + 0.82373046875) / 2 = 0.882568359375, a
// float16 tie either neighbor of which reads 225; 0.35302734375 (90); 0.58837890625 (150); (0.35302734375 +
// 0.7060546875) / 2 = 0.529541015625, a float16 tie either neighbor of which reads 135; (0.58837890625 +
// 0.2353515625) / 2 = 0.411865234375, a tie either neighbor of which reads 105; 0.25 (64), 0.375 (96), 0.4375
// (112). A span is a quarter of itself in the span probes' red: 1.5 → 0.375 (96), 0.25 → 0.0625 (16), 0 → 0, each
// exact in float16. A GPU may round a float16 store to nearest or toward zero; each of these values reads the same
// byte under both.
// EmissionAndHistoryBindInOrderAndTheExtractReadsHistory works in channels of exactly 1 and 0, where every
// intermediate is a dyadic fraction float16 holds exactly, so its value reads the same byte under both roundings.

#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "retropp/draw_state.h"
#include "retropp/frame_timing.h"
#include "retropp/renderer.h"
#include "retropp/shader_registry.h"
#include "retropp/viewport.h"

namespace {
using namespace retropp;

// ── Part 1: registry round-trip (device-free) ───────────────────────────────────────────────────
//
// The probe paths are compiled and registered by the build-time scan (EXTRA paths on retroppengine-tests in
// CMakeLists), so the table answers for them with no registration call and no device.

constexpr const char* kHistory  = "tests/shaders/history_probe.frag.hlsl";           // @retropp:history
constexpr const char* kInput    = "tests/shaders/history_probe_input.frag.hlsl";     // + a history() body
constexpr const char* kBoth     = "tests/shaders/history_emission_probe.frag.hlsl";  // emission + history
constexpr const char* kAdditive = "tests/shaders/history_additive_probe.frag.hlsl";  // additive + history

TEST(CustomHistoryRegistry, ADeclaredStageIsAHistoryConsumer) {
    EXPECT_TRUE(detail::isHistoryConsumer(kHistory));
    EXPECT_FALSE(detail::isEmissionConsumer(kHistory));
}

TEST(CustomHistoryRegistry, APlainStageIsNot) {
    EXPECT_FALSE(detail::isHistoryConsumer("tests/shaders/effect_probe.frag.hlsl"));
    EXPECT_FALSE(detail::isHistoryConsumer("tests/shaders/emission_probe.frag.hlsl"));  // emission alone
}

TEST(CustomHistoryRegistry, ABothDeclaredStageIsBoth) {
    EXPECT_TRUE(detail::isHistoryConsumer(kBoth));
    EXPECT_TRUE(detail::isEmissionConsumer(kBoth));
    EXPECT_NE(detail::findEmissionShaderVariants(kBoth), nullptr);      // its emission() body is the extract
    EXPECT_NE(detail::findEmissionRectShaderVariants(kBoth), nullptr);  // and the body over a lens's rect
}

TEST(CustomHistoryRegistry, AHistoryStageKeepsEveryVariantACustomStageHas) {
    EXPECT_NE(detail::findSpriteShaderVariants(kHistory), nullptr);
    EXPECT_NE(detail::findSpriteBelowShaderVariants(kHistory), nullptr);
    EXPECT_NE(detail::findGatherShaderVariants(kHistory), nullptr);
    EXPECT_EQ(detail::findBatchedShaderVariants(kHistory), nullptr);  // batched is the additive stage's

    EXPECT_NE(detail::findBatchedShaderVariants(kAdditive), nullptr);
    EXPECT_EQ(detail::findGatherShaderVariants(kAdditive), nullptr);  // gather is every other stage's
    EXPECT_NE(detail::findSpriteShaderVariants(kAdditive), nullptr);
}

TEST(CustomHistoryRegistry, AnUnregisteredPathIsNot) {
    EXPECT_FALSE(detail::isHistoryConsumer("tests/shaders/does_not_exist.frag.hlsl"));
}

// ── Part 2: the retained image across frames (device-backed) ────────────────────────────────────

constexpr int kW = 160, kH = 144;

constexpr Rgba8 kA{240, 0, 0, 255};
constexpr Rgba8 kB{0, 0, 240, 255};
constexpr Rgba8 kC{0, 240, 0, 255};

#if defined(_WIN32) && (defined(_M_ARM64) || defined(__aarch64__))
inline constexpr bool kDeviceOptional = true;
#else
inline constexpr bool kDeviceOptional = false;
#endif

class CustomHistory : public ::testing::Test {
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
                GTEST_SKIP() << "Windows on ARM has no production-representative GPU backend in CI; the registry "
                                "round-trip is the device-free part, and the D3D12 path is covered by Windows "
                                "x64. (" << initError_ << ")";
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

// The three solid colors a case switches between, uploaded once per renderer.
struct Colors { Art a, b, c; };
Colors uploadColors(Renderer& r) { return {uploadSolid(r, kA), uploadSolid(r, kB), uploadSolid(r, kC)}; }

// A viewport-sized tile layer keyed `key` at z `z`, every cell the solid `art`. `cells` keeps the cell storage
// the layer's span points at alive for as long as the frame is used.
DrawLayer solidLayer(const Art& art, std::vector<TileCell>& cells, const char* key = "world", int z = 0) {
    cells.assign(static_cast<std::size_t>((kW / 8) * (kH / 8)),
                 TileCell{.atlas = art.atlas, .tile = 0, .palette = art.palette});
    DrawLayer l{.key = key};
    l.z       = z;
    l.size    = PixelSize{kW, kH};
    l.content = TileContent{.widthInTiles  = kW / 8,
                            .heightInTiles = kH / 8,
                            .cells         = std::span<const TileCell>(cells)};
    return l;
}

// A frame of one solid layer with `stage` (when given) in the frame's postEffects.
FrameDrawState solidFrame(const Art& art, std::vector<TileCell>& cells, const ScreenSpaceEffect* stage) {
    FrameDrawState f;
    f.layers.push_back(solidLayer(art, cells));
    if (stage) f.postEffects = {*stage};
    return f;
}

ScreenSpaceEffect historyStage(PostProcessStageId id, float persistence) {
    ScreenSpaceEffect e{.kind = ScreenSpaceEffectKind::Custom, .customShader = id};
    e.persistence = persistence;
    return e;
}

// A frame in which the run loop committed a tick, and one in which it did not. The history advances on both.
void tick(Renderer& r, const FrameDrawState& frame) {
    publishFrameTiming(FrameTiming{.tickAdvanced = true});
    r.renderFrame(frame);
}
void hold(Renderer& r, const FrameDrawState& frame) {
    publishFrameTiming(FrameTiming{});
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

constexpr std::array<std::array<int, 2>, 5> kSamples{{{0, 0}, {40, 40}, {80, 72}, {159, 0}, {159, 143}}};

TEST_F(CustomHistory, NothingRetainedAnswersTheSource) {
    Renderer r{device_, nullptr, ViewportResolution{kW, kH}};  // windowless: renderFrame composes, no blit
    r.automaticInterpolation(false);  // the submission composes verbatim; the history advances per frame either way
    const PostProcessStageId id = r.registerPostProcessStage("tests/shaders/history_probe.frag.hlsl");
    const Colors c = uploadColors(r);
    const ScreenSpaceEffect stage = historyStage(id, 0.5f);

    std::vector<TileCell> cells;
    const FrameDrawState frameA = solidFrame(c.a, cells, &stage);
    tick(r, frameA);
    const std::vector<Rgba8> px = r.captureViewport(frameA);
    for (const auto& [x, y] : kSamples) EXPECT_TRUE(isColor(at(px, x, y), kA)) << "at (" << x << ", " << y << ")";
}

TEST_F(CustomHistory, ATickBlendsWhatTheStageWrote) {
    Renderer r{device_, nullptr, ViewportResolution{kW, kH}};  // windowless: renderFrame composes, no blit
    r.automaticInterpolation(false);  // the submission composes verbatim; the history advances per frame either way
    const PostProcessStageId id = r.registerPostProcessStage("tests/shaders/history_probe.frag.hlsl");
    const Colors c = uploadColors(r);
    const ScreenSpaceEffect stage = historyStage(id, 0.5f);

    std::vector<TileCell> cellsA, cellsB;
    const FrameDrawState frameA = solidFrame(c.a, cellsA, &stage);
    const FrameDrawState frameB = solidFrame(c.b, cellsB, &stage);
    tick(r, frameA);
    tick(r, frameB);
    EXPECT_TRUE(isColor(at(r.captureViewport(frameB), 40, 40), Rgba8{120, 0, 120, 255}));
    tick(r, frameB);
    EXPECT_TRUE(isColor(at(r.captureViewport(frameB), 40, 40), Rgba8{60, 0, 180, 255}));
}

TEST_F(CustomHistory, AFrameWithoutATickAdvancesTheHistory) {
    Renderer r{device_, nullptr, ViewportResolution{kW, kH}};  // windowless: renderFrame composes, no blit
    r.automaticInterpolation(false);  // the submission composes verbatim; the history advances per frame either way
    const PostProcessStageId id = r.registerPostProcessStage("tests/shaders/history_probe.frag.hlsl");
    const Colors c = uploadColors(r);
    const ScreenSpaceEffect stage = historyStage(id, 0.5f);

    std::vector<TileCell> cellsA, cellsB;
    const FrameDrawState frameA = solidFrame(c.a, cellsA, &stage);
    const FrameDrawState frameB = solidFrame(c.b, cellsB, &stage);
    tick(r, frameA);
    tick(r, frameB);
    EXPECT_TRUE(isColor(at(r.captureViewport(frameB), 40, 40), Rgba8{120, 0, 120, 255}));
    hold(r, frameB);
    hold(r, frameB);
    hold(r, frameB);
    EXPECT_TRUE(isColor(at(r.captureViewport(frameB), 40, 40), Rgba8{15, 0, 225, 255}))
        << "three frames without a tick, each blending B over the frame before it";
}

TEST_F(CustomHistory, ABodyRetainsTheInput) {
    Renderer r{device_, nullptr, ViewportResolution{kW, kH}};  // windowless: renderFrame composes, no blit
    r.automaticInterpolation(false);  // the submission composes verbatim; the history advances per frame either way
    const PostProcessStageId id = r.registerPostProcessStage("tests/shaders/history_probe_input.frag.hlsl");
    const Colors c = uploadColors(r);
    const ScreenSpaceEffect stage = historyStage(id, 0.5f);

    std::vector<TileCell> cellsA, cellsB;
    const FrameDrawState frameA = solidFrame(c.a, cellsA, &stage);
    const FrameDrawState frameB = solidFrame(c.b, cellsB, &stage);
    tick(r, frameA);
    tick(r, frameB);
    EXPECT_TRUE(isColor(at(r.captureViewport(frameB), 40, 40), Rgba8{120, 0, 120, 255}));
    tick(r, frameB);
    EXPECT_TRUE(isColor(at(r.captureViewport(frameB), 40, 40), kB));  // the retained input is B itself
}

TEST_F(CustomHistory, TwoLayersWithOneStageKeepSeparateHistories) {
    Renderer r{device_, nullptr, ViewportResolution{kW, kH}};  // windowless: renderFrame composes, no blit
    r.automaticInterpolation(false);  // the submission composes verbatim; the history advances per frame either way
    const PostProcessStageId id = r.registerPostProcessStage("tests/shaders/history_probe.frag.hlsl");
    const Colors c = uploadColors(r);
    const ScreenSpaceEffect stage = historyStage(id, 0.5f);

    // "hud": one 8×8 kC sprite at the origin, the rest of the layer transparent; the stage at Layer scope on
    // both layers.
    const std::vector<Sprite> sprites{
        Sprite{.key = "pip", .x = 0, .y = 0, .atlas = c.c.atlas, .tile = 0, .palette = c.c.palette}};
    auto frameOf = [&](const Art& world, std::vector<TileCell>& cells) {
        DrawLayer w = solidLayer(world, cells);
        w.effects   = {stage};
        DrawLayer hud{.key = "hud"};
        hud.z       = 10;
        hud.size    = PixelSize{kW, kH};
        hud.content = SpriteContent{.sprites = std::span<const Sprite>(sprites)};
        hud.effects = {stage};
        FrameDrawState f;
        f.layers = {w, hud};
        return f;
    };
    std::vector<TileCell> cellsA, cellsB;
    const FrameDrawState frameA = frameOf(c.a, cellsA);
    const FrameDrawState frameB = frameOf(c.b, cellsB);
    tick(r, frameA);
    tick(r, frameB);
    const std::vector<Rgba8> px = r.captureViewport(frameB);
    EXPECT_TRUE(isColor(at(px, 40, 40), Rgba8{120, 0, 120, 255})) << "the world layer's own history";
    EXPECT_TRUE(isColor(at(px, 4, 4), kC)) << "the hud layer's own history";
}

TEST_F(CustomHistory, ARegionRetainsItsBoxAndNothingElsewhere) {
    Renderer r{device_, nullptr, ViewportResolution{kW, kH}};  // windowless: renderFrame composes, no blit
    r.automaticInterpolation(false);  // the submission composes verbatim; the history advances per frame either way
    const PostProcessStageId id = r.registerPostProcessStage("tests/shaders/history_probe.frag.hlsl");
    const Colors c = uploadColors(r);
    const ScreenSpaceEffect stage = historyStage(id, 0.5f);

    // circle({32, 72}, 20)'s box at scale 1 is [11, 53) × [51, 93): the region's pass shades the box, and the
    // box is what the stage retains.
    auto frameOf = [&](const Art& art, std::vector<TileCell>& cells, Point center) {
        FrameDrawState f = solidFrame(art, cells, nullptr);
        f.regions = {Region{.key = "ghost", .shape = ShapePoints::circle(center, 20), .effects = {stage}}};
        return f;
    };
    std::vector<TileCell> cellsA, cellsB, cellsMoved;
    const FrameDrawState frameA     = frameOf(c.a, cellsA, Point{32, 72});
    const FrameDrawState frameB     = frameOf(c.b, cellsB, Point{32, 72});
    const FrameDrawState frameMoved = frameOf(c.b, cellsMoved, Point{12, 52});  // its box: [0, 33) × [31, 73)
    tick(r, frameA);
    tick(r, frameB);
    const std::vector<Rgba8> before = r.captureViewport(frameB);
    EXPECT_TRUE(isColor(at(before, 32, 72), Rgba8{120, 0, 120, 255})) << "inside the region";
    EXPECT_TRUE(isColor(at(before, 120, 72), kB)) << "outside the region";

    tick(r, frameMoved);
    const std::vector<Rgba8> after = r.captureViewport(frameMoved);
    EXPECT_TRUE(isColor(at(after, 12, 52), Rgba8{60, 0, 180, 255})) << "inside the old box, outside the old circle";
    EXPECT_TRUE(isColor(at(after, 12, 34), kB)) << "inside the new circle, outside the old box: the source";
    EXPECT_TRUE(isColor(at(after, 32, 72), kB)) << "the region left";

    tick(r, frameB);
    const std::vector<Rgba8> back = r.captureViewport(frameB);
    EXPECT_TRUE(isColor(at(back, 40, 80), kB)) << "inside the first circle, outside the moved box: the source";
    EXPECT_TRUE(isColor(at(back, 32, 72), Rgba8{30, 0, 210, 255}))
        << "inside the moved box, where the gate hid the moved pass's write";
}

TEST_F(CustomHistory, ATickFrameWithAHistoryStageComposes) {
    Renderer r{device_, nullptr, ViewportResolution{kW, kH}};  // windowless: renderFrame composes, no blit
    r.automaticInterpolation(false);  // the submission composes verbatim; the history advances per frame either way
    const PostProcessStageId id = r.registerPostProcessStage("tests/shaders/history_probe.frag.hlsl");
    const Colors c = uploadColors(r);
    const ScreenSpaceEffect stage = historyStage(id, 0.5f);

    std::vector<TileCell> cellsA, cellsB;
    const FrameDrawState frameA = solidFrame(c.a, cellsA, &stage);
    const FrameDrawState frameB = solidFrame(c.b, cellsB, &stage);
    const Renderer::RenderStats start = r.renderStats();
    tick(r, frameA);
    tick(r, frameB);
    tick(r, frameB);
    tick(r, frameB);
    const Renderer::RenderStats end = r.renderStats();
    EXPECT_EQ(end.composeSkips, start.composeSkips) << "an identical frame on a tick still composes";
    EXPECT_EQ(end.composePasses, start.composePasses + 4);
    EXPECT_TRUE(isColor(at(r.captureViewport(frameB), 40, 40), Rgba8{30, 0, 210, 255}));
}

TEST_F(CustomHistory, AFrameCarryingAHistoryStageNeverSkips) {
    Renderer r{device_, nullptr, ViewportResolution{kW, kH}};  // windowless: renderFrame composes, no blit
    r.automaticInterpolation(false);  // the submission composes verbatim; the history advances per frame either way
    const PostProcessStageId id = r.registerPostProcessStage("tests/shaders/history_probe.frag.hlsl");
    const Colors c = uploadColors(r);
    const ScreenSpaceEffect stage = historyStage(id, 0.5f);

    std::vector<TileCell> cellsA, cellsB;
    const FrameDrawState frameA = solidFrame(c.a, cellsA, &stage);
    const FrameDrawState frameB = solidFrame(c.b, cellsB, &stage);
    tick(r, frameA);
    tick(r, frameB);
    const Renderer::RenderStats before = r.renderStats();
    hold(r, frameB);
    const Renderer::RenderStats after = r.renderStats();
    EXPECT_EQ(after.composeSkips, before.composeSkips) << "an identical frame without a tick still composes";
    EXPECT_EQ(after.composePasses, before.composePasses + 1);
    EXPECT_TRUE(isColor(at(r.captureViewport(frameB), 40, 40), Rgba8{60, 0, 180, 255}));
}

TEST_F(CustomHistory, EmissionAndHistoryBindInOrderAndTheExtractReadsHistory) {
    Renderer r{device_, nullptr, ViewportResolution{kW, kH}};  // windowless: renderFrame composes, no blit
    r.automaticInterpolation(false);  // the submission composes verbatim; the history advances per frame either way
    const PostProcessStageId id = r.registerPostProcessStage("tests/shaders/history_emission_probe.frag.hlsl");
    const Art fullA = uploadSolid(r, Rgba8{255, 0, 0, 255});  // channels of exactly 1 and 0
    const Art fullB = uploadSolid(r, Rgba8{0, 0, 255, 255});
    ScreenSpaceEffect stage{.kind = ScreenSpaceEffectKind::Custom, .customShader = id};
    stage.radius    = 0.0f;  // the un-blurred extract: the field at a pixel is that pixel's emission() value
    stage.threshold = 0;

    std::vector<TileCell> cellsA, cellsB;
    const FrameDrawState frameA = solidFrame(fullA, cellsA, &stage);
    const FrameDrawState frameB = solidFrame(fullB, cellsB, &stage);
    // Tick A, nothing retained, so both reads of sampleHistory answer A (1, 0, 0, 1): the field is
    // 0.5 · 0 + 0.5 · 1 = 0.5, and the stage writes A + 0.25 · 0.5 = (1.125, 0.125, 0.125, 1.125), which the
    // compose-format target holds above one. Tick B reads that back: the field is 0.5 · 1 + 0.5 · 1.125 = 1.0625,
    // and the stage writes lerp(B, retained, 0.5) + 0.25 · 1.0625 = (0.828125, 0.328125, 0.828125, 1.328125).
    tick(r, frameA);
    tick(r, frameB);
    EXPECT_TRUE(isColor(at(r.captureViewport(frameB), 40, 40), Rgba8{211, 84, 211, 255}));
}

TEST_F(CustomHistory, AStageAbsentForAComposeStartsAfresh) {
    Renderer r{device_, nullptr, ViewportResolution{kW, kH}};  // windowless: renderFrame composes, no blit
    r.automaticInterpolation(false);  // the submission composes verbatim; the history advances per frame either way
    const PostProcessStageId id = r.registerPostProcessStage("tests/shaders/history_probe.frag.hlsl");
    const Colors c = uploadColors(r);
    const ScreenSpaceEffect stage = historyStage(id, 0.5f);

    std::vector<TileCell> cellsA, cellsB, cellsBare;
    const FrameDrawState frameA    = solidFrame(c.a, cellsA, &stage);
    const FrameDrawState frameB    = solidFrame(c.b, cellsB, &stage);
    const FrameDrawState frameBare = solidFrame(c.b, cellsBare, nullptr);
    tick(r, frameA);
    tick(r, frameB);
    EXPECT_TRUE(isColor(at(r.captureViewport(frameB), 40, 40), Rgba8{120, 0, 120, 255}));
    tick(r, frameBare);
    tick(r, frameB);
    EXPECT_TRUE(isColor(at(r.captureViewport(frameB), 40, 40), kB)) << "nothing retained: the source";
}

TEST_F(CustomHistory, AComposeGridChangeKeepsTheHistory) {
    Renderer r{device_, nullptr, ViewportResolution{kW, kH}};  // windowless: renderFrame composes, no blit
    r.automaticInterpolation(false);  // the submission composes verbatim; the history advances per frame either way
    const PostProcessStageId id = r.registerPostProcessStage("tests/shaders/history_probe.frag.hlsl");
    const Colors c = uploadColors(r);
    const ScreenSpaceEffect stage = historyStage(id, 0.5f);

    std::vector<TileCell> cellsA, cellsB;
    const FrameDrawState frameA = solidFrame(c.a, cellsA, &stage);
    const FrameDrawState frameB = solidFrame(c.b, cellsB, &stage);
    tick(r, frameA);
    tick(r, frameB);
    // The retained image is 160 × 144; a 320 × 288 compose reads it at its own size.
    const std::vector<Rgba8> px = r.captureViewport(frameB, 2);
    ASSERT_EQ(px.size(), static_cast<std::size_t>(2 * kW) * static_cast<std::size_t>(2 * kH));
    for (int y = 0; y < 2 * kH; ++y)
        for (int x = 0; x < 2 * kW; ++x)
            ASSERT_TRUE(isColor(at(px, x, y, 2 * kW), Rgba8{120, 0, 120, 255})) << "at (" << x << ", " << y << ")";
}

TEST_F(CustomHistory, AGatheredRunRetainsWhatThePerRegionPathRetains) {
    Renderer r{device_, nullptr, ViewportResolution{kW, kH}};  // windowless: renderFrame composes, no blit
    r.automaticInterpolation(false);  // the submission composes verbatim; the history advances per frame either way
    const PostProcessStageId id = r.registerPostProcessStage("tests/shaders/history_probe.frag.hlsl");
    const Colors c = uploadColors(r);
    const ScreenSpaceEffect stage = historyStage(id, 0.5f);

    // The whole frame, then two circles of the same stage (Normal, alpha 1: one gathered run). All three are
    // the frame's, so they share one history; where the circles' boxes cover it, the gathered run wrote last.
    auto frameOf = [&](const Art& art, std::vector<TileCell>& cells) {
        FrameDrawState f = solidFrame(art, cells, &stage);
        f.regions = {Region{.key = "left", .shape = ShapePoints::circle(Point{32, 72}, 20), .effects = {stage}},
                     Region{.key = "right", .shape = ShapePoints::circle(Point{120, 72}, 20), .effects = {stage}}};
        return f;
    };
    std::vector<TileCell> cellsA, cellsB;
    const FrameDrawState frameA = frameOf(c.a, cellsA);
    const FrameDrawState frameB = frameOf(c.b, cellsB);
    tick(r, frameA);
    tick(r, frameB);
    tick(r, frameB);
    const std::vector<Rgba8> px = r.captureViewport(frameB);
    EXPECT_TRUE(isColor(at(px, 76, 72), Rgba8{60, 0, 180, 255})) << "written by the whole-frame use only";
    EXPECT_TRUE(isColor(at(px, 12, 52), Rgba8{90, 0, 150, 255})) << "inside the left box, outside its circle";
    EXPECT_TRUE(isColor(at(px, 32, 72), Rgba8{135, 0, 105, 255})) << "inside the left circle";
}

TEST_F(CustomHistory, AnAdditiveHistoryStageBatchesItsDeltaAndRetainsItsBox) {
    Renderer r{device_, nullptr, ViewportResolution{kW, kH}};  // windowless: renderFrame composes, no blit
    r.automaticInterpolation(false);  // the submission composes verbatim; the history advances per frame either way
    const PostProcessStageId id = r.registerPostProcessStage("tests/shaders/history_additive_probe.frag.hlsl");
    const Colors c = uploadColors(r);
    const ScreenSpaceEffect stage{.kind = ScreenSpaceEffectKind::Custom, .customShader = id};

    // Two circles of the stage (Normal, alpha 1, the same parameters: one batched run, since a run takes two or
    // more regions). The right one stays put so the run keeps two members when the left one moves; every read
    // is at the left one.
    auto frameOf = [&](std::vector<TileCell>& cells, Point left) {
        FrameDrawState f = solidFrame(c.b, cells, nullptr);
        f.regions = {Region{.key = "left", .shape = ShapePoints::circle(left, 20), .effects = {stage}},
                     Region{.key = "right", .shape = ShapePoints::circle(Point{120, 72}, 20), .effects = {stage}}};
        return f;
    };
    std::vector<TileCell> cellsHere, cellsMoved;
    const FrameDrawState here  = frameOf(cellsHere, Point{32, 72});
    const FrameDrawState moved = frameOf(cellsMoved, Point{12, 52});
    tick(r, here);
    EXPECT_TRUE(isColor(at(r.captureViewport(here), 32, 72), Rgba8{64, 0, 240, 255})) << "nothing retained: zero";
    tick(r, here);
    EXPECT_TRUE(isColor(at(r.captureViewport(here), 32, 72), Rgba8{96, 0, 240, 255}));
    tick(r, moved);
    const std::vector<Rgba8> px = r.captureViewport(moved);
    EXPECT_TRUE(isColor(at(px, 12, 52), Rgba8{112, 0, 240, 255})) << "inside the old box, outside the old circle";
    EXPECT_TRUE(isColor(at(px, 12, 34), Rgba8{64, 0, 240, 255})) << "outside the old box: zero";
}

TEST_F(CustomHistory, AGatheredRunOnALayerKeepsTheLayerOutsideItsBoxes) {
    Renderer r{device_, nullptr, ViewportResolution{kW, kH}};  // windowless: renderFrame composes, no blit
    r.automaticInterpolation(false);  // the submission composes verbatim; the history advances per frame either way
    const PostProcessStageId id = r.registerPostProcessStage("tests/shaders/history_probe.frag.hlsl");
    const Colors c = uploadColors(r);
    const ScreenSpaceEffect stage = historyStage(id, 0.5f);

    // The world is solid kC with no effects. "pips" carries two solid sprites, one inside the left circle and
    // one outside both, and two circles of the stage at Layer scope: one gathered run, the layer's last step.
    auto frameOf = [&](const Art& art, std::vector<TileCell>& cells, std::vector<Sprite>& sprites) {
        sprites = {Sprite{.key = "inside", .x = 28, .y = 68, .atlas = art.atlas, .tile = 0, .palette = art.palette},
                   Sprite{.key = "outside", .x = 72, .y = 68, .atlas = art.atlas, .tile = 0, .palette = art.palette}};
        DrawLayer pips{.key = "pips"};
        pips.z       = 10;
        pips.size    = PixelSize{kW, kH};
        pips.content = SpriteContent{.sprites = std::span<const Sprite>(sprites)};
        pips.regions = {Region{.key = "left", .shape = ShapePoints::circle(Point{32, 72}, 20), .effects = {stage}},
                        Region{.key = "right", .shape = ShapePoints::circle(Point{120, 72}, 20), .effects = {stage}}};
        FrameDrawState f;
        f.layers = {solidLayer(c.c, cells), pips};
        return f;
    };
    std::vector<TileCell>  cellsA, cellsB;
    std::vector<Sprite>    spritesA, spritesB;
    const FrameDrawState frameA = frameOf(c.a, cellsA, spritesA);
    const FrameDrawState frameB = frameOf(c.b, cellsB, spritesB);
    tick(r, frameA);
    tick(r, frameB);
    const std::vector<Rgba8> px = r.captureViewport(frameB);
    EXPECT_TRUE(isColor(at(px, 32, 72), Rgba8{120, 0, 120, 255})) << "the sprite inside the left circle";
    EXPECT_TRUE(isColor(at(px, 76, 72), kB)) << "the sprite outside both boxes, composited";
    EXPECT_TRUE(isColor(at(px, 20, 20), kC)) << "the world through the layer's transparent pixels";
}

TEST_F(CustomHistory, ACaptureReadsTheHistoryAndWritesNothingToIt) {
    Renderer r{device_, nullptr, ViewportResolution{kW, kH}};  // windowless: renderFrame composes, no blit
    r.automaticInterpolation(false);  // the submission composes verbatim; the history advances per frame either way
    const PostProcessStageId id = r.registerPostProcessStage("tests/shaders/history_probe.frag.hlsl");
    const Colors c = uploadColors(r);
    const ScreenSpaceEffect stage = historyStage(id, 0.5f);

    std::vector<TileCell> cellsA, cellsB, cellsC;
    const FrameDrawState frameA = solidFrame(c.a, cellsA, &stage);
    const FrameDrawState frameB = solidFrame(c.b, cellsB, &stage);
    const FrameDrawState frameC = solidFrame(c.c, cellsC, &stage);
    tick(r, frameA);
    tick(r, frameB);
    EXPECT_TRUE(isColor(at(r.captureViewport(frameB), 40, 40), Rgba8{120, 0, 120, 255}));
    EXPECT_TRUE(isColor(at(r.captureViewport(frameC), 40, 40), Rgba8{120, 120, 0, 255}))
        << "the retained A under kC";
    tick(r, frameB);
    EXPECT_TRUE(isColor(at(r.captureViewport(frameB), 40, 40), Rgba8{60, 0, 180, 255}))
        << "the tick reads what the last renderFrame wrote, as if the captures had not run";
}

TEST_F(CustomHistory, AnAdditiveHistoryStageRetainsItsDeltaOnThePerRegionPath) {
    Renderer r{device_, nullptr, ViewportResolution{kW, kH}};  // windowless: renderFrame composes, no blit
    r.automaticInterpolation(false);  // the submission composes verbatim; the history advances per frame either way
    const PostProcessStageId id = r.registerPostProcessStage("tests/shaders/history_additive_probe.frag.hlsl");
    const Colors c = uploadColors(r);
    const ScreenSpaceEffect stage{.kind = ScreenSpaceEffectKind::Custom, .customShader = id};

    // One region of the stage: a run takes two or more, so this one runs on the per-region path, whose pass
    // reads the real source and replaces the region with the source plus the delta.
    std::vector<TileCell> cells;
    FrameDrawState frame = solidFrame(c.b, cells, nullptr);
    frame.regions = {Region{.key = "left", .shape = ShapePoints::circle(Point{32, 72}, 20), .effects = {stage}}};
    tick(r, frame);
    EXPECT_TRUE(isColor(at(r.captureViewport(frame), 32, 72), Rgba8{64, 0, 240, 255})) << "nothing retained: zero";
    tick(r, frame);
    EXPECT_TRUE(isColor(at(r.captureViewport(frame), 32, 72), Rgba8{96, 0, 240, 255}))
        << "the bytes the batched run reads at the same tick";
}

TEST_F(CustomHistory, ALayerWithADegenerateKeyRetainsNothing) {
    Renderer r{device_, nullptr, ViewportResolution{kW, kH}};  // windowless: renderFrame composes, no blit
    r.automaticInterpolation(false);  // the submission composes verbatim; the history advances per frame either way
    r.setLayerCollisionPolicy(LayerKeyCollisionPolicy::WarnAndResolve);  // an empty key throws under Throw
    const PostProcessStageId id = r.registerPostProcessStage("tests/shaders/history_probe.frag.hlsl");
    const Colors c = uploadColors(r);
    const ScreenSpaceEffect stage = historyStage(id, 0.5f);

    auto frameOf = [&](const Art& art, std::vector<TileCell>& cells) {
        DrawLayer l = solidLayer(art, cells, "");
        l.effects   = {stage};
        FrameDrawState f;
        f.layers = {l};
        return f;
    };
    std::vector<TileCell> cellsA, cellsB;
    const FrameDrawState frameA = frameOf(c.a, cellsA);
    const FrameDrawState frameB = frameOf(c.b, cellsB);
    tick(r, frameA);
    tick(r, frameB);
    EXPECT_TRUE(isColor(at(r.captureViewport(frameB), 40, 40), kB));
}

TEST_F(CustomHistory, EveryFrameReadsThePreviousFrame) {
    Renderer r{device_, nullptr, ViewportResolution{kW, kH}};  // windowless: renderFrame composes, no blit
    r.automaticInterpolation(false);  // the submission composes verbatim; the history advances per frame either way
    const PostProcessStageId id = r.registerPostProcessStage("tests/shaders/history_probe.frag.hlsl");
    const Colors c = uploadColors(r);
    const ScreenSpaceEffect stage = historyStage(id, 0.5f);

    // A frame without a tick between two that carry one: it reads what the first wrote, and the next reads what
    // it wrote.
    std::vector<TileCell> cellsA, cellsB, cellsC;
    const FrameDrawState frameA = solidFrame(c.a, cellsA, &stage);
    const FrameDrawState frameB = solidFrame(c.b, cellsB, &stage);
    const FrameDrawState frameC = solidFrame(c.c, cellsC, &stage);
    tick(r, frameA);
    hold(r, frameC);
    EXPECT_TRUE(isColor(at(r.captureViewport(frameC), 40, 40), Rgba8{120, 120, 0, 255}))
        << "the C of this frame over the A before it";
    tick(r, frameB);
    EXPECT_TRUE(isColor(at(r.captureViewport(frameB), 40, 40), Rgba8{60, 60, 120, 255}))
        << "the B of this frame over what the frame before it wrote";
}

TEST_F(CustomHistory, TheSpanIsTheGameTimeSinceThePreviousFrame) {
    Renderer r{device_, nullptr, ViewportResolution{kW, kH}};  // windowless: renderFrame composes, no blit
    r.automaticInterpolation(false);  // the submission composes verbatim; the history advances per frame either way
    const PostProcessStageId id = r.registerPostProcessStage("tests/shaders/history_span_probe.frag.hlsl");
    const Colors c = uploadColors(r);
    const ScreenSpaceEffect stage{.kind = ScreenSpaceEffectKind::Custom, .customShader = id};

    // Red is the span over four; green is the red the stage wrote on the previous frame.
    std::vector<TileCell> cells;
    const FrameDrawState frame = solidFrame(c.b, cells, &stage);
    auto expectEverywhere = [&](Rgba8 want, const char* what) {
        const std::vector<Rgba8> px = r.captureViewport(frame);
        for (const auto& [x, y] : kSamples)
            EXPECT_TRUE(isColor(at(px, x, y), want)) << what << " at (" << x << ", " << y << ")";
    };
    composeAt(r, 1, 0.0f, frame);
    expectEverywhere(Rgba8{0, 0, 0, 255}, "the first frame: span 0, nothing retained");
    composeAt(r, 2, 0.5f, frame);
    expectEverywhere(Rgba8{96, 0, 0, 255}, "span 1.5");
    expectEverywhere(Rgba8{96, 0, 0, 255}, "a capture: the last frame's span, the same retained image");
    expectEverywhere(Rgba8{96, 0, 0, 255}, "a second capture: the last frame's span, the same retained image");
    composeAt(r, 2, 0.75f, frame);
    expectEverywhere(Rgba8{16, 96, 0, 255}, "span 0.25 over the previous frame's 1.5");
    composeAt(r, 4, 0.25f, frame);
    expectEverywhere(Rgba8{96, 16, 0, 255}, "span 1.5 across two ticks");
}

TEST_F(CustomHistory, TheSpanReachesAGatheredRunAndABatchedRun) {
    // Two circles of one stage (Normal, alpha 1, the same parameters) over a kB world: one gathered run for the
    // span probe, one batched run for its additive sibling. One region of the additive probe alone runs on the
    // per-region path.
    // Renders the two frames of span 0 and 1.5 on `r`, whose stage is `id`, and checks each circle and outside.
    auto run = [](Renderer& r, PostProcessStageId id, bool both, Rgba8 inside, const char* what) {
        r.automaticInterpolation(false);  // the submission composes verbatim; the history advances per frame
        const Colors c = uploadColors(r);
        const ScreenSpaceEffect stage{.kind = ScreenSpaceEffectKind::Custom, .customShader = id};
        std::vector<TileCell> cells;
        FrameDrawState frame = solidFrame(c.b, cells, nullptr);
        frame.regions = {Region{.key = "left", .shape = ShapePoints::circle(Point{40, 72}, 20), .effects = {stage}}};
        if (both)
            frame.regions.push_back(
                Region{.key = "right", .shape = ShapePoints::circle(Point{120, 72}, 20), .effects = {stage}});
        composeAt(r, 1, 0.0f, frame);
        composeAt(r, 2, 0.5f, frame);
        const std::vector<Rgba8> px = r.captureViewport(frame);
        EXPECT_TRUE(isColor(at(px, 40, 72), inside)) << what << ": inside the left circle";
        if (both) EXPECT_TRUE(isColor(at(px, 120, 72), inside)) << what << ": inside the right circle";
        EXPECT_TRUE(isColor(at(px, 80, 20), kB)) << what << ": outside both";
    };
    {
        Renderer r{device_, nullptr, ViewportResolution{kW, kH}};  // windowless: renderFrame composes, no blit
        run(r, r.registerPostProcessStage("tests/shaders/history_span_probe.frag.hlsl"), true, Rgba8{96, 0, 0, 255},
            "the gathered run");
    }
    {
        Renderer r{device_, nullptr, ViewportResolution{kW, kH}};  // windowless: renderFrame composes, no blit
        run(r, r.registerPostProcessStage("tests/shaders/history_span_additive_probe.frag.hlsl"), true,
            Rgba8{96, 0, 240, 255}, "the batched run");
    }
    {
        Renderer r{device_, nullptr, ViewportResolution{kW, kH}};  // windowless: renderFrame composes, no blit
        run(r, r.registerPostProcessStage("tests/shaders/history_span_additive_probe.frag.hlsl"), false,
            Rgba8{96, 0, 240, 255}, "the lone region");
    }
}

TEST_F(CustomHistory, TheSpanReachesTheEmissionChainAndTheRectFill) {
    // history_span_emission_probe's emission() is the span over four in red and main() shows the field; at
    // radius 0 the field is that value unblurred.
    {
        Renderer r{device_, nullptr, ViewportResolution{kW, kH}};  // windowless: renderFrame composes, no blit
        r.automaticInterpolation(false);  // the submission composes verbatim; the history advances per frame
        const PostProcessStageId id = r.registerPostProcessStage("tests/shaders/history_span_emission_probe.frag.hlsl");
        const Colors c = uploadColors(r);
        const ScreenSpaceEffect stage{.kind = ScreenSpaceEffectKind::Custom, .customShader = id, .radius = 0.0f};
        std::vector<TileCell> cells;
        const FrameDrawState frame = solidFrame(c.b, cells, &stage);
        composeAt(r, 1, 0.0f, frame);
        EXPECT_TRUE(isColor(at(r.captureViewport(frame), 40, 40), Rgba8{0, 0, 0, 255})) << "the first frame: span 0";
        composeAt(r, 2, 0.5f, frame);
        EXPECT_TRUE(isColor(at(r.captureViewport(frame), 40, 40), Rgba8{96, 0, 0, 255}))
            << "the extract pass ran with span 1.5";
    }
    {
        // The same stage on a kB sprite at Below scope over a kC world: a lens, whose field the rect fill writes
        // from the emission() body. The inside pixel shows the lens's main(), the field's red.
        Renderer r{device_, nullptr, ViewportResolution{kW, kH}};  // windowless: renderFrame composes, no blit
        r.automaticInterpolation(false);  // the submission composes verbatim; the history advances per frame
        const PostProcessStageId id = r.registerPostProcessStage("tests/shaders/history_span_emission_probe.frag.hlsl");
        const Colors c = uploadColors(r);
        const ScreenSpaceEffect stage{.kind         = ScreenSpaceEffectKind::Custom,
                                      .customShader = id,
                                      .scope        = ScreenSpaceEffectScope::Below,
                                      .radius       = 0.0f};
        Sprite pip{.key = "pip", .x = 40, .y = 40, .atlas = c.b.atlas, .tile = 0, .palette = c.b.palette};
        pip.effects = {stage};
        const std::vector<Sprite> sprites{pip};
        std::vector<TileCell> cells;
        DrawLayer pips{.key = "pips"};
        pips.z       = 10;
        pips.size    = PixelSize{kW, kH};
        pips.content = SpriteContent{.sprites = std::span<const Sprite>(sprites)};
        FrameDrawState frame;
        frame.layers = {solidLayer(c.c, cells), pips};
        composeAt(r, 1, 0.0f, frame);
        EXPECT_TRUE(isColor(at(r.captureViewport(frame), 44, 44), Rgba8{0, 0, 0, 255})) << "the first frame: span 0";
        composeAt(r, 2, 0.5f, frame);
        EXPECT_TRUE(isColor(at(r.captureViewport(frame), 44, 44), Rgba8{96, 0, 0, 255}))
            << "the rect fill ran with span 1.5";
    }
}

}  // namespace
