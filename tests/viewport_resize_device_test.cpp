// The viewport changed during play, read back from the GPU: Renderer::viewport(ViewportResolution) sets a size that is
// in force from the next tick, and viewport() reads the size in force for the tick it is called from. Each case
// drives a windowless renderer at 160 × 144 and changes it to 256 × 144, publishing the tick count on the
// frame-timing channel as RunLoop does. The tick that sets a size, and the frame drawn from it, keep the size they
// were built for; from the next tick a capture is the new size and draws the whole of it; the size in force set
// again keeps the retained compose and drops a waiting size; a size set on the tick a change goes into
// force waits for its own frame; a changed size recomposes an unchanged submission once and then skips; a stage
// declaring `// @retropp:history` keeps blending through the frame drawn from the setting tick and reads the source
// on the first frame at the new size; and captureOutput fits the new picture into the window it is given.
//
// Device-backed (a GPU device, no display — the harness the fractional-scaling and compose-skip tests use, so they
// run on a software rasterizer in CI). A device is required on every production-representative platform; the one
// skip is Windows on ARM. The frame most cases draw is one ColorFill region over x ∈ [0, 256), y ∈ [0, 144): at
// 160 × 144 the picture clips it, at 256 × 144 it covers the picture.

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include <SDL3/SDL.h>

#include "retropp/draw_state.h"
#include "retropp/frame_timing.h"
#include "retropp/output.h"
#include "retropp/renderer.h"
#include "retropp/viewport.h"

namespace {

using namespace retropp;

#if defined(_WIN32) && (defined(_M_ARM64) || defined(__aarch64__))
inline constexpr bool kDeviceOptional = true;
#else
inline constexpr bool kDeviceOptional = false;
#endif

constexpr ViewportResolution kWide{256, 144};
constexpr Rgba8              kFill{200, 40, 40, 255};
constexpr Rgba8              kBlack{0, 0, 0, 255};  // the backdrop, and the bars
constexpr Rgba8              kA{240, 0, 0, 255};
constexpr Rgba8              kB{0, 0, 240, 255};

class ViewportResizeDeviceTest : public ::testing::Test {
protected:
    static inline SDL_GPUDevice* device_ = nullptr;
    static inline std::string    initError_;

    static void SetUpTestSuite() {
        if (!SDL_Init(SDL_INIT_VIDEO)) {
            initError_ = std::string("SDL_Init(SDL_INIT_VIDEO) failed: ") + SDL_GetError();
            return;
        }
        device_ = SDL_CreateGPUDevice(
            SDL_GPU_SHADERFORMAT_SPIRV | SDL_GPU_SHADERFORMAT_DXIL | SDL_GPU_SHADERFORMAT_METALLIB,
            /*debug_mode=*/false, /*name=*/nullptr);
        if (!device_) initError_ = std::string("SDL_CreateGPUDevice failed: ") + SDL_GetError();
    }

    static void TearDownTestSuite() {
        if (device_) {
            SDL_DestroyGPUDevice(device_);
            device_ = nullptr;
        }
        SDL_Quit();
    }

    void SetUp() override {
        if (!device_) {
            if (kDeviceOptional) {
                GTEST_SKIP() << "Windows on ARM is a courtesy runner with no production-representative GPU "
                                "backend in CI; its production path (D3D12 + DXIL) is covered by the Windows "
                                "x64 job. ("
                             << initError_ << ")";
            }
            FAIL() << "no GPU device reachable — " << initError_
                   << ". This device-backed test requires a GPU device on every production-representative "
                      "platform (macOS/Metal, Windows-x64/D3D12, Linux/Vulkan); install a GPU driver (a "
                      "software rasterizer such as lavapipe suffices) and, on a headless runner, set "
                      "SDL_VIDEODRIVER=offscreen so SDL video init succeeds.";
        }
        publishFrameTiming(FrameTiming{});  // each case starts with no tick published on this thread
    }
    void TearDown() override { publishFrameTiming(FrameTiming{}); }
};

// A frame of one ColorFill region over x ∈ [x0, x1), y ∈ [0, 144), painting kFill.
FrameDrawState fillFrame(float x0 = 0.0f, float x1 = 256.0f) {
    FrameDrawState frame;
    frame.regions = {Region{.key     = "fill",
                            .shape   = ShapePoints::rectangle(Point{x0, 0.0f}, x1 - x0, 144.0f),
                            .effects = {ScreenSpaceEffect{.kind = ScreenSpaceEffectKind::ColorFill, .fill = kFill}}}};
    return frame;
}

Rgba8 at(const std::vector<Rgba8>& px, int width, int x, int y) {
    return px[static_cast<std::size_t>(y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x)];
}

::testing::AssertionResult isColor(Rgba8 got, Rgba8 want) {
    if (got.r == want.r && got.g == want.g && got.b == want.b && got.a == want.a)
        return ::testing::AssertionSuccess();
    return ::testing::AssertionFailure() << "got {" << +got.r << ", " << +got.g << ", " << +got.b << ", " << +got.a
                                         << "}, want {" << +want.r << ", " << +want.g << ", " << +want.b << ", "
                                         << +want.a << "}";
}

// Draw `frame` as the frame of the current tick, then start the next tick: the frame-timing channel names it, as
// RunLoop publishes a tick's number at its start.
void drawThenNextTick(Renderer& r, const FrameDrawState& frame) {
    r.renderFrame(frame);
    FrameTiming next = frameTiming();
    next.tick += 1;
    publishFrameTiming(next);
}

// The tick that sets a size keeps the size in force, and so does the frame drawn from it; the next tick reads the
// size set, and a capture from it is that size, the region measured against it.
TEST_F(ViewportResizeDeviceTest, TheSizeSetIsInForceFromTheNextTick) {
    Renderer r{device_, /*window=*/nullptr, ViewportResolution::GameBoyColor};
    r.automaticInterpolation(false);
    const FrameDrawState frame = fillFrame();

    EXPECT_EQ(r.viewport(), ViewportResolution::GameBoyColor);
    EXPECT_EQ(r.captureViewport(frame).size(), std::size_t{160} * 144);

    r.viewport(kWide);
    EXPECT_EQ(r.viewport(), ViewportResolution::GameBoyColor) << "the setting tick keeps its size";
    EXPECT_EQ(r.captureViewport(frame).size(), std::size_t{160} * 144);
    r.renderFrame(frame);
    EXPECT_EQ(r.viewport(), ViewportResolution::GameBoyColor) << "the frame drawn from the setting tick keeps it";
    EXPECT_EQ(r.captureViewport(frame).size(), std::size_t{160} * 144);

    FrameTiming next = frameTiming();
    next.tick += 1;
    publishFrameTiming(next);
    EXPECT_EQ(r.viewport(), kWide) << "the next tick reads the size set";
    const std::vector<Rgba8> px = r.captureViewport(frame);
    ASSERT_EQ(px.size(), std::size_t{256} * 144);
    EXPECT_TRUE(isColor(at(px, 256, 220, 72), kFill)) << "at (220, 72), past the 160-pixel width";
    EXPECT_TRUE(isColor(at(px, 256, 10, 72), kFill)) << "at (10, 72)";

    const FrameDrawState narrow = fillFrame(200.0f, 240.0f);
    const std::vector<Rgba8> part = r.captureViewport(narrow);
    ASSERT_EQ(part.size(), std::size_t{256} * 144);
    EXPECT_TRUE(isColor(at(part, 256, 100, 72), kBlack)) << "at (100, 72), outside the region";
    EXPECT_TRUE(isColor(at(part, 256, 220, 72), kFill)) << "at (220, 72), inside the region";
}

// Setting the size already in force changes nothing: the retained compose still serves an identical submission.
TEST_F(ViewportResizeDeviceTest, TheSameValueKeepsTheRetainedCompose) {
    Renderer r{device_, /*window=*/nullptr, ViewportResolution::GameBoyColor};
    r.automaticInterpolation(false);
    const FrameDrawState frame = fillFrame();

    r.renderFrame(frame);
    r.renderFrame(frame);
    EXPECT_EQ(r.renderStats().composePasses, 1u);
    EXPECT_EQ(r.renderStats().composeSkips, 1u);

    r.viewport(ViewportResolution::GameBoyColor);
    r.renderFrame(frame);
    EXPECT_EQ(r.renderStats().composePasses, 1u);
    EXPECT_EQ(r.renderStats().composeSkips, 2u);
}

// The size in force set again before a size set is in force cancels it: the next tick keeps the size in force.
TEST_F(ViewportResizeDeviceTest, TheSizeInForceSetAgainCancelsASizeNotYetInForce) {
    Renderer r{device_, /*window=*/nullptr, ViewportResolution::GameBoyColor};
    r.automaticInterpolation(false);
    const FrameDrawState frame = fillFrame();

    r.viewport(kWide);
    r.viewport(ViewportResolution::GameBoyColor);
    drawThenNextTick(r, frame);
    EXPECT_EQ(r.viewport(), ViewportResolution::GameBoyColor);
    EXPECT_EQ(r.captureViewport(frame).size(), std::size_t{160} * 144);
}

// A size set on the tick a change goes into force is set against that change: the tick keeps reading the size
// going into force, and the size set goes into force with the tick after its own first frame.
TEST_F(ViewportResizeDeviceTest, ASizeSetOnTheTickAChangeGoesIntoForceWaitsForItsOwnFrame) {
    Renderer r{device_, /*window=*/nullptr, ViewportResolution::GameBoyColor};
    r.automaticInterpolation(false);
    const FrameDrawState frame = fillFrame();
    constexpr ViewportResolution kMiddle{240, 144};

    r.viewport(kWide);
    drawThenNextTick(r, frame);
    ASSERT_EQ(r.viewport(), kWide);
    r.viewport(kMiddle);
    EXPECT_EQ(r.viewport(), kWide) << "the tick keeps the size going into force";
    EXPECT_EQ(r.captureViewport(frame).size(), std::size_t{256} * 144);

    drawThenNextTick(r, frame);
    EXPECT_EQ(r.viewport(), kMiddle);
    EXPECT_EQ(r.captureViewport(frame).size(), std::size_t{240} * 144);
}

// The frame drawn from the setting tick is still the size in force, so an unchanged submission skips; the first
// frame at the new size recomposes it, and that compose is then retained.
TEST_F(ViewportResizeDeviceTest, AChangedViewportRecomposesAnUnchangedSubmission) {
    Renderer r{device_, /*window=*/nullptr, ViewportResolution::GameBoyColor};
    r.automaticInterpolation(false);
    const FrameDrawState frame = fillFrame();

    r.renderFrame(frame);
    r.renderFrame(frame);
    ASSERT_EQ(r.renderStats().composePasses, 1u);
    ASSERT_EQ(r.renderStats().composeSkips, 1u);

    r.viewport(kWide);
    drawThenNextTick(r, frame);
    EXPECT_EQ(r.renderStats().composePasses, 1u) << "the setting tick's frame keeps its size";
    EXPECT_EQ(r.renderStats().composeSkips, 2u);

    r.renderFrame(frame);
    EXPECT_EQ(r.renderStats().composePasses, 2u) << "the first frame at the new size recomposes";
    EXPECT_EQ(r.renderStats().composeSkips, 2u);

    r.renderFrame(frame);
    EXPECT_EQ(r.renderStats().composeSkips, 3u);
}

// ── A history stage across a change ────────────────────────────────────────────────────────────

// A single-tile atlas whose one 8×8 tile is index 0, under a palette whose entries are all `color`.
struct Art {
    AtlasId   atlas{};
    PaletteId palette{};
};
Art uploadSolid(Renderer& r, Rgba8 color) {
    std::array<std::uint8_t, 8 * 8> idxs{};
    const AtlasId              a = r.uploadAtlas(idxs.data(), 8, 8).atlasId;
    const std::array<Rgba8, 4> pal{{color, color, color, color}};
    return {a, r.uploadPalette(std::span<const Rgba8>(pal))};
}

// A 160 × 144 frame of one solid tile layer under the history probe stage at persistence 0.5.
FrameDrawState historyFrame(const Art& art, std::vector<TileCell>& cells, PostProcessStageId stage) {
    cells.assign(std::size_t{20} * 18, TileCell{.atlas = art.atlas, .tile = 0, .palette = art.palette});
    DrawLayer layer{.key = "world"};
    layer.z       = 0;
    layer.size    = PixelSize{160, 144};
    layer.content = TileContent{.widthInTiles  = 20,
                                .heightInTiles = 18,
                                .cells         = std::span<const TileCell>(cells)};
    ScreenSpaceEffect effect{.kind = ScreenSpaceEffectKind::Custom, .customShader = stage};
    effect.persistence = 0.5f;
    FrameDrawState frame;
    frame.layers.push_back(layer);
    frame.postEffects = {effect};
    return frame;
}

// A frame in which a tick committed: the channel names the next tick and signals it, as RunLoop publishes it.
void tick(Renderer& r, const FrameDrawState& frame) {
    publishFrameTiming(FrameTiming{.tickAdvanced = true, .tick = frameTiming().tick + 1});
    r.renderFrame(frame);
}

// Two ticks blend what the stage wrote on the first into the second: {120, 0, 120}. With a size set between the
// first frame and the second, the second — the first frame drawn after the call — is still 160 × 144 and blends;
// the third tick is the first at 256 × 144, where the stage retains nothing and reads the source.
TEST_F(ViewportResizeDeviceTest, AHistoryStageReadsTheSourceOnTheFirstFrameAtTheNewSize) {
    std::vector<TileCell> cellsA, cellsB, controlA, controlB;

    Renderer control{device_, /*window=*/nullptr, ViewportResolution::GameBoyColor};
    control.automaticInterpolation(false);
    const PostProcessStageId controlStage = control.registerPostProcessStage("tests/shaders/history_probe.frag.hlsl");
    const FrameDrawState     controlFrameA = historyFrame(uploadSolid(control, kA), controlA, controlStage);
    const FrameDrawState     controlFrameB = historyFrame(uploadSolid(control, kB), controlB, controlStage);
    tick(control, controlFrameA);
    tick(control, controlFrameB);
    EXPECT_TRUE(isColor(at(control.captureViewport(controlFrameB), 160, 40, 40), Rgba8{120, 0, 120, 255}))
        << "the unchanged sequence blends";

    Renderer r{device_, /*window=*/nullptr, ViewportResolution::GameBoyColor};
    r.automaticInterpolation(false);
    const PostProcessStageId stage  = r.registerPostProcessStage("tests/shaders/history_probe.frag.hlsl");
    const FrameDrawState     frameA = historyFrame(uploadSolid(r, kA), cellsA, stage);
    const FrameDrawState     frameB = historyFrame(uploadSolid(r, kB), cellsB, stage);
    tick(r, frameA);
    r.viewport(kWide);
    tick(r, frameB);
    const std::vector<Rgba8> kept = r.captureViewport(frameB);
    ASSERT_EQ(kept.size(), std::size_t{160} * 144);
    EXPECT_TRUE(isColor(at(kept, 160, 40, 40), Rgba8{120, 0, 120, 255})) << "the frame before the change blends";
    tick(r, frameB);
    const std::vector<Rgba8> fresh = r.captureViewport(frameB);
    ASSERT_EQ(fresh.size(), std::size_t{256} * 144);
    EXPECT_TRUE(isColor(at(fresh, 256, 40, 40), kB)) << "nothing retained: the source";
}

// The first tick at a new size places every object where it puts it, with no ease from the previous picture's
// pixels. A sprite that moved on the last tick is still easing on a frame between ticks, so that frame composes; on
// the first tick at the new size the same move is placed outright, so a frame between that tick and the next is
// settled and reuses the compose.
TEST_F(ViewportResizeDeviceTest, TheFirstTickAtANewSizePlacesObjectsWithoutEasing) {
    Renderer r{device_, /*window=*/nullptr, ViewportResolution::GameBoyColor};
    r.automaticInterpolation(true);
    const Art           art = uploadSolid(r, kA);
    std::vector<Sprite> sprites;
    const auto frameAt = [&](int x) {
        sprites = {Sprite{.key = ObjectKey{"mover"}, .x = x, .y = 40, .atlas = art.atlas, .tile = 0,
                          .palette = art.palette}};
        DrawLayer layer{.key = "sprites"};
        layer.z       = 0;
        layer.size    = PixelSize{160, 144};
        layer.content = SpriteContent{.sprites = std::span<const Sprite>(sprites)};
        FrameDrawState frame;
        frame.layers.push_back(layer);
        return frame;
    };
    // A frame halfway between the tick the channel names and the next one.
    const auto between = [&](const FrameDrawState& frame) {
        FrameTiming timing  = frameTiming();
        timing.tickAdvanced = false;
        timing.alpha        = 0.5f;
        timing.subTick      = 0.5f;
        publishFrameTiming(timing);
        r.renderFrame(frame);
    };

    tick(r, frameAt(10));
    tick(r, frameAt(50));
    const std::uint64_t skipsBefore = r.renderStats().composeSkips;
    between(frameAt(50));
    EXPECT_EQ(r.renderStats().composeSkips, skipsBefore) << "the sprite eases from 10 to 50: the frame composes";

    r.viewport(kWide);
    between(frameAt(50));  // the setting tick's frame
    tick(r, frameAt(90));  // the first tick at 256 × 144
    const std::uint64_t skipsAtChange = r.renderStats().composeSkips;
    between(frameAt(90));
    EXPECT_EQ(r.renderStats().composeSkips, skipsAtChange + 1)
        << "the move from 50 to 90 is placed outright at the new size: the frame between ticks is settled";
}

// captureOutput fits the picture in force into the window it is given. At 640 × 288 under ScaleMode::Integer the
// 160 × 144 picture draws 2× as 320 × 288 at x = 160, and the 256 × 144 picture 2× as 512 × 288 at x = 64.
TEST_F(ViewportResizeDeviceTest, CaptureOutputShowsTheNewFit) {
    Renderer r{device_, /*window=*/nullptr, ViewportResolution::GameBoyColor};
    r.automaticInterpolation(false);
    r.scaleMode(ScaleMode::Integer);
    const FrameDrawState frame = fillFrame();
    constexpr PixelSize  out{640, 288};

    const std::vector<Rgba8> before = r.captureOutput(frame, out);
    ASSERT_EQ(before.size(), std::size_t{640} * 288);
    EXPECT_TRUE(isColor(at(before, 640, 100, 144), kBlack)) << "at (100, 144), left of the 320-wide picture";
    EXPECT_TRUE(isColor(at(before, 640, 300, 144), kFill)) << "at (300, 144)";

    r.viewport(kWide);
    drawThenNextTick(r, frame);
    const std::vector<Rgba8> after = r.captureOutput(frame, out);
    ASSERT_EQ(after.size(), std::size_t{640} * 288);
    EXPECT_TRUE(isColor(at(after, 640, 100, 144), kFill)) << "at (100, 144), inside the 512-wide picture";
    EXPECT_TRUE(isColor(at(after, 640, 30, 144), kBlack)) << "at (30, 144), left of it";
}

// A change whose compose grid is the same size composes at the scale of the size in force. With interpolation on,
// a 640 × 576 output composes a 320 × 288 picture at 2× and a 160 × 144 picture at 4× — a 640 × 576 grid both
// times — and after the change the region covering the whole 160 × 144 picture fills the whole output.
TEST_F(ViewportResizeDeviceTest, AChangeOntoTheSameComposeGridComposesAtTheNewScale) {
    Renderer r{device_, /*window=*/nullptr, ViewportResolution{320, 288}};
    r.automaticInterpolation(true);
    r.scaleMode(ScaleMode::Integer);
    const FrameDrawState frame = fillFrame(0.0f, 160.0f);
    constexpr PixelSize  out{640, 576};

    const std::vector<Rgba8> before = r.captureOutput(frame, out);
    ASSERT_EQ(before.size(), std::size_t{640} * 576);
    EXPECT_TRUE(isColor(at(before, 640, 100, 100), kFill)) << "at (100, 100), inside the region";
    EXPECT_TRUE(isColor(at(before, 640, 480, 400), kBlack)) << "at (480, 400), outside the region";

    r.viewport(ViewportResolution::GameBoyColor);
    r.renderFrame(frame);  // the setting tick's frame; with no window it composes at 1×
    // Still the setting tick: the 320 × 288 picture, which leaves the targets on the 640 × 576 grid at 2×.
    const std::vector<Rgba8> kept = r.captureOutput(frame, out);
    ASSERT_EQ(kept.size(), std::size_t{640} * 576);
    EXPECT_TRUE(isColor(at(kept, 640, 480, 400), kBlack)) << "at (480, 400), the setting tick's picture";

    FrameTiming next = frameTiming();
    next.tick += 1;
    publishFrameTiming(next);
    const std::vector<Rgba8> after = r.captureOutput(frame, out);
    ASSERT_EQ(after.size(), std::size_t{640} * 576);
    EXPECT_TRUE(isColor(at(after, 640, 100, 100), kFill)) << "at (100, 100)";
    EXPECT_TRUE(isColor(at(after, 640, 480, 400), kFill)) << "at (480, 400), the region covers the whole picture";
}

}  // namespace
