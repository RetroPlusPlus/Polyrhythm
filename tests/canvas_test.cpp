// The canvas: the frame reaching the output's edges, the picture placed in it, a position beyond the picture read
// in the same pixels.
//
// CanvasGeometry pins the pure helpers (geometry.h): canvasBoundsOf covers every output pixel, flooring the near
// side and ceiling the far one; placePicture centers a wide output and tops a tall or square one, and Center, Top
// and the exact form override it; windowToCanvas floors on both sides of the picture's edge where windowToViewport
// clamps; the output channel carries the canvas beside the rect; the config seeds the renderer's defaults.
//
// CanvasDevice reads frames back through Renderer::captureOutput on a windowless renderer: under Canvas::Output a
// sprite and a frame region beyond the picture draw at their output pixels, the picture's own pixels are those of
// Canvas::Picture, the placement moves the picture and keeps its size, and under the fractional fill the canvas
// covers the output's partial edge columns. Device-backed — a GPU device, no display — like the other capture
// cases; the one skip is Windows on ARM.
//
// CanvasSdl drives an input-only SdlPlatform on SDL's dummy video driver: under Canvas::Output a finger and the
// cursor beside the picture read their canvas position, and under Canvas::Picture the same finger is clamped to
// the picture's edge; the window's orientation reads the config's kind and each kind set during play, through the
// setter and through the WindowState declaration, with the desktop window's size unchanged.
//
// CanvasAndroid asserts the screen's answers — the canvas covering the safe area, a wide picture at the top of a
// portrait screen, a declared orientation turning the screen, a kind set during play turning it and Any letting it
// follow the device — which exist on Android alone; on the desktop the window is not the screen, and these cases
// skip. Android has one window: each case makes its own platform and destroys it before the next.
#include <gtest/gtest.h>

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <thread>
#include <vector>

#include <SDL3/SDL.h>

#include "retropp/draw_state.h"
#include "retropp/engine_config.h"
#include "retropp/frame_timing.h"
#include "retropp/geometry.h"
#include "retropp/output.h"
#include "retropp/output_rect.h"
#include "retropp/renderer.h"
#include "retropp/sdl_platform.h"
#include "retropp/viewport.h"
#include "src/sdl_platform_testing.h"

namespace retropp {
namespace {

using namespace std::chrono_literals;

constexpr PixelSize kGbc{160, 144};

std::string describe(IntRect rect) {
    return std::to_string(rect.x) + "," + std::to_string(rect.y) + " " + std::to_string(rect.width) + "x" +
           std::to_string(rect.height);
}

// ── CanvasGeometry ────────────────────────────────────────────────────────────────────────────────────

TEST(CanvasGeometry, TheBoundsCoverTheOutputUnderTheIntegerFit) {
    EXPECT_EQ(canvasBoundsOf(PixelSize{640, 272}, IntRect{240, 64, 160, 144}, kGbc), (IntRect{-240, -64, 640, 272}));
}

TEST(CanvasGeometry, TheBoundsCoverTheOutputUnderTheFractionalFit) {
    EXPECT_EQ(canvasBoundsOf(PixelSize{640, 320}, IntRect{142, 0, 356, 320}, kGbc), (IntRect{-64, 0, 288, 144}));
}

TEST(CanvasGeometry, ThePartialEdgeColumnIsInsideTheBounds) {
    // 490 output pixels left of the picture at 2× is 245 viewport pixels exactly; the 491 right of it is 245.5,
    // and the half column takes a whole one.
    const IntRect bounds = canvasBoundsOf(PixelSize{1301, 288}, IntRect{490, 0, 320, 288}, kGbc);
    EXPECT_EQ(bounds.x, -245);
    EXPECT_EQ(bounds.width, 651);
    EXPECT_EQ(bounds.y, 0);
    EXPECT_EQ(bounds.height, 144);
}

TEST(CanvasGeometry, DegenerateInputsYieldTheViewport) {
    const IntRect viewport{0, 0, kGbc.width, kGbc.height};
    EXPECT_EQ(canvasBoundsOf(PixelSize{0, 288}, IntRect{0, 0, 320, 288}, kGbc), viewport);
    EXPECT_EQ(canvasBoundsOf(PixelSize{640, 288}, IntRect{0, 0, 0, 288}, kGbc), viewport);
    EXPECT_EQ(canvasBoundsOf(PixelSize{640, 288}, IntRect{0, 0, 320, -1}, kGbc), viewport);
}

TEST(CanvasGeometry, ThePlacementRuleCentersAWideOutputAndTopsATallOne) {
    EXPECT_EQ(placePicture(PixelSize{640, 272}, kGbc, PicturePlacement::Auto), (IntRect{240, 64, 160, 144}));
    // The emulator's safe area in portrait, with the picture at 2×.
    EXPECT_EQ(placePicture(PixelSize{320, 616}, PixelSize{320, 288}, PicturePlacement::Auto),
              (IntRect{0, 0, 320, 288}));
    EXPECT_EQ(placePicture(PixelSize{400, 616}, PixelSize{320, 288}, PicturePlacement{}), (IntRect{40, 0, 320, 288}))
        << "a default-made placement is the rule";
}

TEST(CanvasGeometry, ASquareOutputTakesTheTop) {
    EXPECT_EQ(placePicture(PixelSize{300, 300}, kGbc, PicturePlacement::Auto), (IntRect{70, 0, 160, 144}));
}

TEST(CanvasGeometry, CenterAndTopOverrideTheRule) {
    EXPECT_EQ(placePicture(PixelSize{320, 616}, PixelSize{320, 288}, PicturePlacement::Center),
              (IntRect{0, 164, 320, 288}));
    EXPECT_EQ(placePicture(PixelSize{640, 272}, kGbc, PicturePlacement::Top), (IntRect{240, 0, 160, 144}));
}

TEST(CanvasGeometry, AnExactOriginIsHonoredEvenOffTheOutput) {
    EXPECT_EQ(placePicture(PixelSize{320, 616}, PixelSize{320, 288}, PicturePlacement::at(Vec2i{-10, 300})),
              (IntRect{-10, 300, 320, 288}));
    EXPECT_EQ(PicturePlacement::at(Vec2i{3, 4}).kind, PicturePlacement::Kind::Exact);
}

TEST(CanvasGeometry, WindowToCanvasIsUnclampedAndFloors) {
    const IntRect integer{160, 0, 320, 288};
    EXPECT_EQ(windowToCanvas(Vec2i{64, 10}, integer, kGbc), (ViewportHit{Vec2i{-48, 5}, false}));
    EXPECT_EQ(windowToCanvas(Vec2i{159, 10}, integer, kGbc), (ViewportHit{Vec2i{-1, 5}, false}))
        << "the window pixel just left of the picture is canvas pixel -1, not 0";
    EXPECT_EQ(windowToCanvas(Vec2i{160, 10}, integer, kGbc), (ViewportHit{Vec2i{0, 5}, true}));
    EXPECT_EQ(windowToCanvas(Vec2i{480, 300}, integer, kGbc), (ViewportHit{Vec2i{160, 150}, false}))
        << "right of and below the picture, past the viewport's size";

    const IntRect fractional{142, 0, 356, 320};
    EXPECT_EQ(windowToCanvas(Vec2i{0, 0}, fractional, kGbc).pos, (Vec2i{-64, 0}));
    for (const Vec2i px : {Vec2i{142, 0}, Vec2i{300, 160}, Vec2i{497, 319}}) {
        EXPECT_EQ(windowToCanvas(px, fractional, kGbc), windowToViewport(px, fractional, kGbc))
            << "a pixel over the picture at " << px.x << "," << px.y;
    }
    EXPECT_EQ(windowToCanvas(Vec2i{10, 10}, IntRect{}, kGbc), ViewportHit{});
}

TEST(CanvasGeometry, WindowToViewportStillClamps) {
    EXPECT_EQ(windowToViewport(Vec2i{64, 10}, IntRect{160, 0, 320, 288}, kGbc), (ViewportHit{Vec2i{0, 5}, false}));
    EXPECT_EQ(windowToViewport(Vec2i{159, 10}, IntRect{160, 0, 320, 288}, kGbc), (ViewportHit{Vec2i{0, 5}, false}));
}

TEST(CanvasGeometry, TheOutputChannelCarriesTheCanvas) {
    // A thread of its own: the channel is scoped to the thread, so the first read is the empty channel.
    Canvas fresh     = Canvas::Output;
    Canvas twoValues = Canvas::Output;
    Canvas output    = Canvas::Picture;
    Canvas picture   = Canvas::Output;
    std::thread([&] {
        fresh = outputCanvas();
        publishOutputRect(IntRect{3, 4, 50, 60}, PixelSize{160, 144});
        twoValues = outputCanvas();
        publishOutputRect(IntRect{3, 4, 50, 60}, PixelSize{160, 144}, Canvas::Output);
        output = outputCanvas();
        publishOutputRect(IntRect{3, 4, 50, 60}, PixelSize{160, 144}, Canvas::Picture);
        picture = outputCanvas();
    }).join();
    EXPECT_EQ(fresh, Canvas::Picture);
    EXPECT_EQ(twoValues, Canvas::Picture);
    EXPECT_EQ(output, Canvas::Output);
    EXPECT_EQ(picture, Canvas::Picture);
}

TEST(CanvasGeometry, TheConfigSeedsTheDefaults) {
    EXPECT_EQ(EngineConfig{}.enhancements.canvas, Canvas::Picture);
    EXPECT_EQ(EngineConfig{}.enhancements.picturePlacement, PicturePlacement::Auto);
    EXPECT_EQ(EngineConfig{}.window.orientations, Orientations::Any);

    const Canvas           savedCanvas    = Renderer::defaultCanvas;
    const PicturePlacement savedPlacement = Renderer::defaultPicturePlacement;
    EngineConfig config{};
    config.identity                      = {.organization = "Retro++", .application = "CanvasTest"};
    config.enhancements.canvas           = Canvas::Output;
    config.enhancements.picturePlacement = PicturePlacement::Top;
    EngineConfig::setActive(config);
    EXPECT_EQ(Renderer::defaultCanvas, Canvas::Output);
    EXPECT_EQ(Renderer::defaultPicturePlacement, PicturePlacement::Top);

    EngineConfig baseline{};
    baseline.identity = config.identity;
    EngineConfig::setActive(baseline);
    EXPECT_EQ(Renderer::defaultCanvas, Canvas::Picture);
    EXPECT_EQ(Renderer::defaultPicturePlacement, PicturePlacement::Auto);
    Renderer::defaultCanvas           = savedCanvas;
    Renderer::defaultPicturePlacement = savedPlacement;
}

// ── CanvasDevice ──────────────────────────────────────────────────────────────────────────────────────

#if defined(_WIN32) && (defined(_M_ARM64) || defined(__aarch64__))
inline constexpr bool kDeviceOptional = true;
#else
inline constexpr bool kDeviceOptional = false;
#endif

constexpr Rgba8 kBlack{0, 0, 0, 255};
constexpr Rgba8 kSpriteColor{200, 60, 60, 255};
constexpr Rgba8 kRegionColor{40, 200, 90, 255};
constexpr Rgba8 kBackground{30, 40, 120, 255};

class CanvasDevice : public ::testing::Test {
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
        publishFrameTiming(FrameTiming{});
    }
    void TearDown() override { publishFrameTiming(FrameTiming{}); }
};

// A solid sheet: an 8×8 atlas of index 1, and a palette whose index 1 is kSpriteColor and index 2 kBackground.
struct Art {
    AtlasId   atlas{};
    PaletteId palette{};
};

Art uploadArt(Renderer& r) {
    std::array<std::uint8_t, 8 * 16> idx{};
    for (std::size_t i = 0; i < idx.size(); ++i) idx[i] = i < 64 ? 1 : 2;  // tile 0 the sprite's, tile 1 the field's
    const AtlasId              atlas = r.uploadAtlas(idx.data(), 8, 16).atlasId;
    const std::array<Rgba8, 3> pal{{{0, 0, 0, 255}, kSpriteColor, kBackground}};
    return {atlas, r.uploadPalette(std::span<const Rgba8>(pal))};
}

Rgba8 at(const std::vector<Rgba8>& px, PixelSize size, int x, int y) {
    return px[static_cast<std::size_t>(y) * static_cast<std::size_t>(size.width) + static_cast<std::size_t>(x)];
}

bool same(Rgba8 a, Rgba8 b) { return a.r == b.r && a.g == b.g && a.b == b.b && a.a == b.a; }

::testing::AssertionResult isColor(Rgba8 got, Rgba8 want) {
    if (same(got, want)) return ::testing::AssertionSuccess();
    return ::testing::AssertionFailure() << "got {" << +got.r << ", " << +got.g << ", " << +got.b << ", " << +got.a
                                         << "}, want {" << +want.r << ", " << +want.g << ", " << +want.b << ", "
                                         << +want.a << "}";
}

// Every pixel of `rect` (output pixels) is `want`.
::testing::AssertionResult filled(const std::vector<Rgba8>& px, PixelSize size, IntRect rect, Rgba8 want) {
    for (int y = rect.y; y < rect.y + rect.height; ++y) {
        for (int x = rect.x; x < rect.x + rect.width; ++x) {
            if (!same(at(px, size, x, y), want)) {
                return ::testing::AssertionFailure() << "at " << x << "," << y << ": " << isColor(at(px, size, x, y),
                                                                                                    want).message();
            }
        }
    }
    return ::testing::AssertionSuccess();
}

// The pixels of `rect` of two captures of one size are identical.
::testing::AssertionResult identical(const std::vector<Rgba8>& a, const std::vector<Rgba8>& b, PixelSize size,
                                     IntRect rect) {
    for (int y = rect.y; y < rect.y + rect.height; ++y) {
        for (int x = rect.x; x < rect.x + rect.width; ++x) {
            if (!same(at(a, size, x, y), at(b, size, x, y))) {
                return ::testing::AssertionFailure()
                       << "at " << x << "," << y << ": " << isColor(at(a, size, x, y), at(b, size, x, y)).message();
            }
        }
    }
    return ::testing::AssertionSuccess();
}

// The field: a tile layer of tile 1 (kBackground) repeating over every pixel it reaches.
DrawLayer field(std::vector<TileCell>& cells, const Art& art) {
    cells.assign(20 * 18, TileCell{.atlas = art.atlas, .tile = 1, .palette = art.palette});
    return DrawLayer{.key     = "field",
                     .z       = 0,
                     .size    = kGbc,
                     .content = TileContent{.widthInTiles = 20, .heightInTiles = 18,
                                            .cells = std::span<const TileCell>(cells)}};
}

// A sprite layer of `sprites`.
DrawLayer actors(const std::vector<Sprite>& sprites) {
    return DrawLayer{.key = "actors", .z = 10, .size = kGbc,
                     .content = SpriteContent{.sprites = std::span<const Sprite>(sprites)}};
}

TEST_F(CanvasDevice, UnderOutputASpriteBeyondThePictureDraws) {
    Renderer  r{device_, nullptr};
    const Art art = uploadArt(r);
    // Inside the picture a sprite at 20,20, so the picture's pixels have something to compare; beyond it, left of
    // the picture, a sprite at canvas -40,8.
    const std::vector<Sprite> sprites{
        Sprite{.key = "inside", .x = 20, .y = 20, .atlas = art.atlas, .tile = 0, .palette = art.palette},
        Sprite{.key = "beside", .x = -40, .y = 8, .atlas = art.atlas, .tile = 0, .palette = art.palette},
    };
    FrameDrawState frame;
    frame.layers = {actors(sprites)};
    constexpr PixelSize out{640, 288};  // 2×, the picture at x 160
    constexpr IntRect   picture{160, 0, 320, 288};

    r.canvas(Canvas::Output);
    const std::vector<Rgba8> covered = r.captureOutput(frame, out);
    EXPECT_TRUE(filled(covered, out, IntRect{80, 16, 16, 16}, kSpriteColor)) << "the sprite beside the picture";
    EXPECT_TRUE(isColor(at(covered, out, 79, 16), kBlack)) << "the undrawn canvas";

    r.canvas(Canvas::Picture);
    const std::vector<Rgba8> alone = r.captureOutput(frame, out);
    EXPECT_TRUE(filled(alone, out, IntRect{80, 16, 16, 16}, kBlack)) << "the bar where the sprite would be";
    EXPECT_TRUE(identical(covered, alone, out, picture)) << "the picture's pixels";
    EXPECT_TRUE(filled(alone, out, IntRect{200, 40, 16, 16}, kSpriteColor)) << "the sprite inside the picture";
}

TEST_F(CanvasDevice, ThePicturesPixelsAreIdenticalUnderBothCanvases) {
    Renderer               r{device_, nullptr};
    const Art              art = uploadArt(r);
    std::vector<TileCell>  cells;
    const std::vector<Sprite> sprites{
        Sprite{.key = "a", .x = 4, .y = 4, .atlas = art.atlas, .tile = 0, .palette = art.palette},
        Sprite{.key = "b", .x = 150, .y = 130, .atlas = art.atlas, .tile = 0, .palette = art.palette},
        Sprite{.key = "c", .x = 77, .y = 60, .atlas = art.atlas, .tile = 0, .palette = art.palette, .alpha = 0.5f},
    };
    FrameDrawState frame;
    frame.layers = {field(cells, art), actors(sprites)};
    frame.layers[0].scroll = LayerScroll{3, 5};
    for (const PixelSize out : {PixelSize{640, 288}, PixelSize{300, 500}, PixelSize{1000, 400}}) {
        r.canvas(Canvas::Picture);
        const std::vector<Rgba8> alone = r.captureOutput(frame, out);
        r.canvas(Canvas::Output);
        const std::vector<Rgba8> covered = r.captureOutput(frame, out);
        const int     scale = std::min(out.width / kGbc.width, out.height / kGbc.height);
        const IntRect picture =
            placePicture(out, PixelSize{kGbc.width * scale, kGbc.height * scale}, PicturePlacement::Auto);
        EXPECT_TRUE(identical(covered, alone, out, picture))
            << "an output of " << out.width << "x" << out.height << ", the picture at " << describe(picture);
    }
}

TEST_F(CanvasDevice, AFrameRegionReachesTheRoom) {
    Renderer       r{device_, nullptr};
    FrameDrawState frame;
    // A ColorFill over canvas x [-60, -20), y [10, 30): left of the picture.
    frame.regions = {Region{.key     = "room",
                            .shape   = ShapePoints::rectangle(Point{-60.0f, 10.0f}, 40.0f, 20.0f),
                            .effects = {ScreenSpaceEffect{.kind = ScreenSpaceEffectKind::ColorFill,
                                                          .fill = kRegionColor}}}};
    constexpr PixelSize out{640, 288};
    r.canvas(Canvas::Output);
    const std::vector<Rgba8> covered = r.captureOutput(frame, out);
    // Canvas x -60 is output x 160 - 120 = 40; the region spans output x [40, 120), y [20, 60).
    EXPECT_TRUE(filled(covered, out, IntRect{42, 22, 76, 36}, kRegionColor));
    EXPECT_TRUE(isColor(at(covered, out, 30, 40), kBlack));
    r.canvas(Canvas::Picture);
    EXPECT_TRUE(filled(r.captureOutput(frame, out), out, IntRect{42, 22, 76, 36}, kBlack));
}

TEST_F(CanvasDevice, PlacementMovesThePictureNotItsScale) {
    Renderer       r{device_, nullptr};
    FrameDrawState frame;
    // A ColorFill over the picture alone, so the canvas outside it stays black.
    frame.regions = {Region{.key     = "picture",
                            .shape   = ShapePoints::rectangle(Point{0.0f, 0.0f}, 160.0f, 144.0f),
                            .effects = {ScreenSpaceEffect{.kind = ScreenSpaceEffectKind::ColorFill,
                                                          .fill = kRegionColor}}}};
    constexpr PixelSize out{320, 616};
    r.canvas(Canvas::Output);
    struct Case {
        PicturePlacement placement;
        int              top;
        const char*      what;
    };
    for (const Case c : {Case{PicturePlacement::Auto, 0, "Auto"}, Case{PicturePlacement::Center, 164, "Center"},
                         Case{PicturePlacement::at(Vec2i{0, 100}), 100, "at(0, 100)"}}) {
        r.picturePlacement(c.placement);
        const std::vector<Rgba8> px = r.captureOutput(frame, out);
        EXPECT_TRUE(filled(px, out, IntRect{0, c.top, 320, 288}, kRegionColor)) << c.what;
        if (c.top > 0) EXPECT_TRUE(isColor(at(px, out, 160, c.top - 1), kBlack)) << c.what << ": the row above";
        EXPECT_TRUE(isColor(at(px, out, 160, c.top + 288), kBlack)) << c.what << ": the row below";
    }
}

TEST_F(CanvasDevice, UnderFractionalThePartialEdgeIsCovered) {
    Renderer              r{device_, nullptr};
    const Art             art = uploadArt(r);
    std::vector<TileCell> cells;
    FrameDrawState        frame;
    frame.layers = {field(cells, art)};
    constexpr PixelSize out{650, 320};
    r.scaleMode(ScaleMode::Fractional);
    r.canvas(Canvas::Output);
    const std::vector<Rgba8> px = r.captureOutput(frame, out);
    for (int y = 0; y < out.height; ++y) {
        for (const int x : {0, out.width - 1}) {
            EXPECT_FALSE(same(at(px, out, x, y), kBlack)) << "output pixel " << x << "," << y << " is undrawn";
        }
    }
}

// ── CanvasSdl — an SdlPlatform on SDL's dummy video driver ───────────────────────────────────────────

// A platform with its window and input alone. Override priority, since the environment may name another driver.
std::unique_ptr<SdlPlatform> inputOnlyPlatform() {
    SDL_SetHintWithPriority(SDL_HINT_VIDEO_DRIVER, "dummy", SDL_HINT_OVERRIDE);
    return detail::SdlPlatformTestAccess::inputOnly(EngineConfig{});
}

PixelSize windowPoints(SdlPlatform& platform) {
    int w = 0;
    int h = 0;
    SDL_GetWindowSize(platform.sdlWindow(), &w, &h);
    return PixelSize{w, h};
}

// A finger down at window point (x, y), as a finger event carries it: normalized to the window.
void pushFingerAt(SdlPlatform& platform, float x, float y) {
    const PixelSize window = windowPoints(platform);
    SDL_Event       event{};
    event.tfinger.type     = SDL_EVENT_FINGER_DOWN;
    event.tfinger.touchID  = 1;
    event.tfinger.fingerID = 10;
    event.tfinger.x        = x / static_cast<float>(window.width);
    event.tfinger.y        = y / static_cast<float>(window.height);
    event.tfinger.pressure = 1.0f;
    event.tfinger.windowID = SDL_GetWindowID(platform.sdlWindow());
    ASSERT_TRUE(SDL_PushEvent(&event)) << SDL_GetError();
}

const AnalogInput& analog(const SdlPlatform& platform) { return platform.input().players[0].analog; }

// The picture drawn at 2× at x 160 of the window, the room beside it.
constexpr IntRect kPictureRect{160, 0, 320, 288};

TEST(CanvasSdl, AFingerBesideThePictureReadsItsCanvasPosition) {
    std::unique_ptr<SdlPlatform> platform = inputOnlyPlatform();
    ASSERT_EQ(SDL_GetWindowPixelDensity(platform->sdlWindow()), 1.0f) << "the dummy driver's window";
    publishOutputRect(kPictureRect, kGbc, Canvas::Output);
    pushFingerAt(*platform, 64.0f, 100.0f);
    platform->pumpEvents();
    ASSERT_EQ(analog(*platform).touchCount, 1);
    const Touch& t = analog(*platform).touches[0];
    EXPECT_EQ(t.pos, (Vec2i{-48, 50}));
    EXPECT_FALSE(t.onScreen);
}

TEST(CanvasSdl, UnderPictureTheSameFingerIsClampedToTheEdge) {
    std::unique_ptr<SdlPlatform> platform = inputOnlyPlatform();
    ASSERT_EQ(SDL_GetWindowPixelDensity(platform->sdlWindow()), 1.0f) << "the dummy driver's window";
    publishOutputRect(kPictureRect, kGbc, Canvas::Picture);
    pushFingerAt(*platform, 64.0f, 100.0f);
    platform->pumpEvents();
    ASSERT_EQ(analog(*platform).touchCount, 1);
    const Touch& t = analog(*platform).touches[0];
    EXPECT_EQ(t.pos, (Vec2i{0, 50}));
    EXPECT_FALSE(t.onScreen);
}

TEST(CanvasSdl, TheCursorBesideThePictureIsUnclampedUnderOutput) {
    std::unique_ptr<SdlPlatform> platform = inputOnlyPlatform();
    ASSERT_EQ(SDL_GetWindowPixelDensity(platform->sdlWindow()), 1.0f) << "the dummy driver's window";
    publishOutputRect(kPictureRect, kGbc, Canvas::Output);
    // The first finger is the pointer, so the finger places the cursor; the pump reads a mouse's position from
    // SDL's global mouse, which an event pushed here does not move.
    pushFingerAt(*platform, 64.0f, 100.0f);
    platform->pumpEvents();
    EXPECT_EQ(analog(*platform).cursor, (Vec2i{-48, 50}));
    EXPECT_FALSE(analog(*platform).cursorOnScreen);
}

TEST(CanvasSdl, TheOrientationIsSeededByTheConfigAndChangesDuringPlay) {
    SDL_SetHintWithPriority(SDL_HINT_VIDEO_DRIVER, "dummy", SDL_HINT_OVERRIDE);
    {
        const std::unique_ptr<SdlPlatform> platform = detail::SdlPlatformTestAccess::inputOnly(
            EngineConfig{.window = {.orientations = Orientations::Landscape}});
        Window&         window = platform->window();
        const PixelSize size   = platform->windowSize();
        EXPECT_EQ(window.orientations(), Orientations::Landscape);
        window.orientations(Orientations::Portrait);
        EXPECT_EQ(window.orientations(), Orientations::Portrait);
        EXPECT_EQ(platform->windowSize(), size);
        window.orientations(Orientations::Any);
        EXPECT_EQ(window.orientations(), Orientations::Any);
        EXPECT_EQ(platform->windowSize(), size);
        platform->window(WindowState{.orientations = Orientations::Portrait});
        EXPECT_EQ(window.orientations(), Orientations::Portrait);
        platform->window(WindowState{.orientations = Orientations::Any});
        EXPECT_EQ(window.orientations(), Orientations::Any);
        EXPECT_EQ(platform->windowSize(), size);
    }
    EXPECT_EQ(inputOnlyPlatform()->window().orientations(), Orientations::Any);
}

// ── CanvasAndroid ─────────────────────────────────────────────────────────────────────────────────────

[[maybe_unused]] constexpr const char* kNotTheScreen =
    "On the desktop the window is not the screen: it has a size, a position and a frame of its own.";

// The window's safe area, in its pixels (a point is a pixel on Android).
[[maybe_unused]] IntRect safeArea(SDL_Window* window) {
    SDL_Rect rect{};
    if (!SDL_GetWindowSafeArea(window, &rect)) return IntRect{};
    return IntRect{.x = rect.x, .y = rect.y, .width = rect.w, .height = rect.h};
}

// Pumps every 10 ms, drawing a frame each time when a renderer is given, for 2 s or until `done` holds.
template <class Done>
bool pumpUntil(SdlPlatform& platform, Renderer* renderer, Done done) {
    const auto until = std::chrono::steady_clock::now() + 2s;
    while (std::chrono::steady_clock::now() < until) {
        platform.pumpEvents();
        if (renderer != nullptr) renderer->renderFrame(FrameDrawState{});
        if (done()) return true;
        std::this_thread::sleep_for(10ms);
    }
    return false;
}

// The window's size after 2 s of pumps, so a shape the screen had before it turned is not read as the answer.
[[maybe_unused]] PixelSize settledSize(SdlPlatform& platform) {
    pumpUntil(platform, nullptr, [] { return false; });
    return platform.windowSize();
}

// A full platform and a renderer under Canvas::Output on `config`, pumped until the OS's insets reach the window,
// then one frame drawn and its rect read by a pump.
class Screen {
public:
    explicit Screen(const EngineConfig& config)
        : platform_(std::make_unique<SdlPlatform>(config)),
          renderer_(std::make_unique<Renderer>(platform_->device(), platform_->sdlWindow(), config.viewport)) {
        renderer_->canvas(Canvas::Output);
        settled_ = pumpUntil(*platform_, renderer_.get(), [&] {
            const IntRect   safe = safeArea(platform_->sdlWindow());
            const PixelSize size = platform_->windowSize();
            return safe.width > 0 && (safe.width < size.width || safe.height < size.height);
        });
        renderer_->renderFrame(FrameDrawState{});
        platform_->pumpEvents();
    }
    Screen(const Screen&)            = delete;
    Screen& operator=(const Screen&) = delete;
    ~Screen() { renderer_.reset(); }

    [[nodiscard]] bool         isSettled() const { return settled_; }
    [[nodiscard]] SdlPlatform& platform() { return *platform_; }
    [[nodiscard]] Renderer&    renderer() { return *renderer_; }
    [[nodiscard]] IntRect      safe() const { return safeArea(platform_->sdlWindow()); }

private:
    std::unique_ptr<SdlPlatform> platform_;
    std::unique_ptr<Renderer>    renderer_;
    bool                         settled_ = false;
};

TEST(CanvasAndroid, TheCanvasCoversTheSafeArea) {
#if !defined(__ANDROID__)
    GTEST_SKIP() << kNotTheScreen;
#endif
    Screen screen{EngineConfig{.viewport = ViewportResolution::GameBoyColor}};
    ASSERT_TRUE(screen.isSettled());
    const IntRect safe   = screen.safe();
    const IntRect rect   = outputRect();
    const IntRect bounds = screen.renderer().canvasBounds();
    // The canvas's edges carried forward through the picture's rect into screen pixels.
    const auto toScreenX = [&](int vx) { return rect.x + vx * rect.width / kGbc.width; };
    const auto toScreenY = [&](int vy) { return rect.y + vy * rect.height / kGbc.height; };
    EXPECT_EQ(outputCanvas(), Canvas::Output);
    EXPECT_LE(toScreenX(bounds.x), safe.x) << "bounds " << describe(bounds) << ", the picture at " << describe(rect);
    EXPECT_LE(toScreenY(bounds.y), safe.y) << "bounds " << describe(bounds) << ", the picture at " << describe(rect);
    EXPECT_GE(toScreenX(bounds.x + bounds.width), safe.x + safe.width) << "bounds " << describe(bounds);
    EXPECT_GE(toScreenY(bounds.y + bounds.height), safe.y + safe.height) << "bounds " << describe(bounds);
}

TEST(CanvasAndroid, AWidePictureSitsAtTheTopOfThePortraitScreen) {
#if !defined(__ANDROID__)
    GTEST_SKIP() << kNotTheScreen;
#endif
    {
        const std::unique_ptr<SdlPlatform> platform = detail::SdlPlatformTestAccess::inputOnly(
            EngineConfig{.window = {.orientations = Orientations::Any}, .viewport = ViewportResolution::GameBoyColor});
        const PixelSize size = settledSize(*platform);
        ASSERT_GT(size.height, size.width) << "a wide picture left the window at " << size.width << "x" << size.height;
    }
    Screen screen{EngineConfig{.viewport = ViewportResolution::GameBoyColor}};
    ASSERT_TRUE(screen.isSettled());
    const IntRect safe = screen.safe();
    const IntRect rect = outputRect();
    EXPECT_EQ(rect.y, safe.y) << "the picture at " << describe(rect) << ", the safe area " << describe(safe);
    EXPECT_EQ(rect.x, safe.x + (safe.width - rect.width) / 2) << "the picture at " << describe(rect);
}

TEST(CanvasAndroid, ADeclaredLandscapeTurnsTheScreen) {
#if !defined(__ANDROID__)
    GTEST_SKIP() << kNotTheScreen;
#endif
    {
        const std::unique_ptr<SdlPlatform> platform = detail::SdlPlatformTestAccess::inputOnly(EngineConfig{
            .window = {.orientations = Orientations::Landscape}, .viewport = ViewportResolution::GameBoyColor});
        EXPECT_TRUE(pumpUntil(*platform, nullptr, [&] {
            const PixelSize size = platform->windowSize();
            return size.width > size.height;
        })) << "the window stayed " << platform->windowSize().width << "x" << platform->windowSize().height;
    }
    const std::unique_ptr<SdlPlatform> platform = detail::SdlPlatformTestAccess::inputOnly(
        EngineConfig{.window = {.orientations = Orientations::Portrait}, .viewport = ViewportResolution{144, 160}});
    EXPECT_TRUE(pumpUntil(*platform, nullptr, [&] {
        const PixelSize size = platform->windowSize();
        return size.height > size.width;
    })) << "the window stayed " << platform->windowSize().width << "x" << platform->windowSize().height;
}

TEST(CanvasAndroid, ALiveKindTurnsTheScreenAndALiveAnyLetsItFollow) {
#if !defined(__ANDROID__)
    GTEST_SKIP() << kNotTheScreen;
#endif
    const std::unique_ptr<SdlPlatform> platform = detail::SdlPlatformTestAccess::inputOnly(
        EngineConfig{.window = {.orientations = Orientations::Any}, .viewport = ViewportResolution::GameBoyColor});
    const auto shape = [&] {
        const PixelSize size = platform->windowSize();
        return std::to_string(size.width) + "x" + std::to_string(size.height);
    };
    const auto wide = [&] {
        const PixelSize size = platform->windowSize();
        return size.width > size.height;
    };
    const auto tall = [&] {
        const PixelSize size = platform->windowSize();
        return size.height > size.width;
    };
    const PixelSize start = settledSize(*platform);
    ASSERT_GT(start.height, start.width) << "the screen started at " << shape();

    platform->window().orientations(Orientations::Landscape);
    EXPECT_TRUE(pumpUntil(*platform, nullptr, wide)) << "after Landscape the window stayed " << shape();

    platform->window().orientations(Orientations::Any);
    EXPECT_TRUE(pumpUntil(*platform, nullptr, tall)) << "after Any the window stayed " << shape();

    platform->window().orientations(Orientations::Portrait);
    const PixelSize held = settledSize(*platform);
    EXPECT_GT(held.height, held.width) << "after Portrait the window read " << shape();
}

}  // namespace
}  // namespace retropp
