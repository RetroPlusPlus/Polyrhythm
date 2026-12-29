// What a region's effects measure: the frame they run in (RegionMeasure::Frame, the default), or the region's own
// shape's bounding box (RegionMeasure::Shape).
//
// RegionMeasure (device-free) pins the field's default, the box rule of regionMeasureBox — exact, whole viewport
// pixels, inflated by the radius and half the stroke, a curve's control points, a transformed shape's corner hull,
// no box for an inverted or empty shape — the box as a frame of the canvas, and the frame form of the sample mirror.
//
// RegionMeasureDevice reads frames back from a windowless renderer: a stage over the picture under Canvas::Output at
// Shape writes the bytes it writes as a postEffect under Canvas::Picture, and the room is untouched; the default is what ships; a Gleam and a RowDisplacement measure the box; the batched and the gather
// paths measure each region's own box; a history stage measures the box and reads back in place; sampleSource's
// edge is the box's; the row table runs across the box's rows; and Transparency and ColorFill measure nothing.
//
// SpriteRegionMeasure: a sprite's region measures its box in the quad, and a lens's region its box carried onto the
// scene. Device-backed — a GPU device, no display — like the other capture cases; the one skip is Windows on ARM.
//
// The expected values. The compose target is R16G16B16A16_FLOAT and a capture quantizes uint8(v · 255 + 0.5), so a
// probe's uv reads its byte within one: `near` allows that. A palette color reads its own byte exactly.
#include <gtest/gtest.h>

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include <SDL3/SDL.h>

#include "retropp/draw_state.h"
#include "retropp/frame_timing.h"
#include "retropp/geometry.h"
#include "retropp/output.h"
#include "retropp/postprocess.h"
#include "retropp/renderer.h"
#include "retropp/transform.h"
#include "retropp/viewport.h"

namespace retropp {
namespace {

// ── RegionMeasure (device-free) ──────────────────────────────────────────────────────────────────────

TEST(RegionMeasure, DefaultsToTheFrame) {
    EXPECT_EQ(Region{.key = {"r"}}.measure, RegionMeasure::Frame);
}

TEST(RegionMeasure, ARectangleMeasuresItsExactBox) {
    const ShapePoints shape = ShapePoints::rectangle({0, 0}, 160, 144);
    EXPECT_EQ(regionMeasureBox(shape), (IntRect{0, 0, 160, 144}));
    // The scissor over-covers by a pixel; the measure does not.
    EXPECT_EQ(regionScissorRect(shape, 1, 320, 288), (IntRect{0, 0, 161, 145}));
}

TEST(RegionMeasure, ACircleIsInflatedByItsRadiusAndFlooredToWholePixels) {
    EXPECT_EQ(regionMeasureBox(ShapePoints::circle({80.5f, 72.5f}, 30)), (IntRect{50, 42, 61, 61}));
}

TEST(RegionMeasure, AStrokeWidensTheBoxByHalfItsWidth) {
    ShapePoints ring = ShapePoints::circle({40, 40}, 10);
    ring.strokeWidth = 4;
    EXPECT_EQ(regionMeasureBox(ring), (IntRect{28, 28, 24, 24}));
}

TEST(RegionMeasure, ACurveMeasuresItsControlPointsBox) {
    const ShapePoints arch{.curve = {CurveSegment{.p0 = {10, 30}, .p1 = {50, 2}, .p2 = {90, 30},
                                                  .degree = CurveDegree::Quadratic},
                                     CurveSegment{.p0 = {90, 30}, .p1 = {10, 30}, .degree = CurveDegree::Linear}}};
    EXPECT_EQ(regionMeasureBox(arch), (IntRect{10, 2, 80, 28}));
}

TEST(RegionMeasure, ATransformedShapeMeasuresItsCornersHull) {
    ShapePoints bar = ShapePoints::rectangle({0, 0}, 40, 20);
    bar.transform   = Transform::rotation(90.0f, 20.0f, 10.0f);  // a quarter turn about the bar's center
    EXPECT_EQ(regionMeasureBox(bar), (IntRect{10, -10, 20, 40}));
}

TEST(RegionMeasure, AnInvertedOrEmptyShapeMeasuresTheFrame) {
    EXPECT_EQ(regionMeasureBox(ShapePoints::rectangle({0, 0}, 160, 144).inverted()), std::nullopt);
    EXPECT_EQ(regionMeasureBox(ShapePoints{}), std::nullopt);
    const IntRect frame{0, 0, 160, 144};
    EXPECT_EQ(regionMeasureRect(ShapePoints{}, RegionMeasure::Shape, frame), frame);
    EXPECT_EQ(regionMeasureRect(ShapePoints::circle({40, 40}, 10), RegionMeasure::Frame, frame), frame);
}

TEST(RegionMeasure, TheFrameUvOfABoxInTheCanvas) {
    const MeasureFrame f = measureFrame(IntRect{0, 0, 160, 144}, IntRect{-240, -64, 640, 272});
    EXPECT_NEAR(f.u, 0.375f, 1e-6f);
    EXPECT_NEAR(f.v, 64.0f / 272.0f, 1e-6f);
    EXPECT_NEAR(f.width, 0.25f, 1e-6f);
    EXPECT_NEAR(f.height, 144.0f / 272.0f, 1e-6f);
    EXPECT_EQ(measureFrame(IntRect{-240, -64, 640, 272}, IntRect{-240, -64, 640, 272}), MeasureFrame{});
}

TEST(RegionMeasure, TheSampleMirrorMapsAFrameUvThroughTheBox) {
    // The picture centered in a 640 × 272 canvas: its frame, and the picture's center cell.
    const MeasureFrame f      = measureFrame(IntRect{0, 0, 160, 144}, IntRect{-240, -64, 640, 272});
    const Uv           center = snapUvToCellCenter(Uv{0.5f, 0.5f}, PixelSize{160, 144});
    const Uv           canvas = fromMeasureFrame(center, f);
    for (const float pixels : {0.0f, 1.4f, -2.6f}) {
        const Uv framed = customSampleSourceUv(Uv{center.u + pixels / 160.0f, center.v}, center, center,
                                               PixelSize{160, 144}, /*snap=*/true, f);
        const Uv plain  = customSampleSourceUv(Uv{canvas.u + pixels / 640.0f, canvas.v}, canvas, canvas,
                                               PixelSize{640, 272}, /*snap=*/true);
        EXPECT_NEAR(framed.u, plain.u, 1e-6f) << pixels << " px";
        EXPECT_NEAR(framed.v, plain.v, 1e-6f) << pixels << " px";
    }
    // At the default frame the frame form is the shipped form.
    const Uv shipped = customSampleSourceUv(Uv{0.3f, 0.6f}, Uv{0.31f, 0.59f}, Uv{0.3125f, 0.5f},
                                            PixelSize{160, 144}, true);
    EXPECT_EQ(customSampleSourceUv(Uv{0.3f, 0.6f}, Uv{0.31f, 0.59f}, Uv{0.3125f, 0.5f}, PixelSize{160, 144}, true,
                                   MeasureFrame{}),
              shipped);
}

// ── The device harness ───────────────────────────────────────────────────────────────────────────────

#if defined(_WIN32) && (defined(_M_ARM64) || defined(__aarch64__))
inline constexpr bool kDeviceOptional = true;
#else
inline constexpr bool kDeviceOptional = false;
#endif

constexpr int kW = 160, kH = 144;

class DeviceCase : public ::testing::Test {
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

class RegionMeasureDevice : public DeviceCase {};
class SpriteRegionMeasure : public DeviceCase {};

Rgba8 at(const std::vector<Rgba8>& px, int x, int y, int width = kW) {
    return px[static_cast<std::size_t>(y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x)];
}

bool same(Rgba8 a, Rgba8 b) { return a.r == b.r && a.g == b.g && a.b == b.b && a.a == b.a; }

::testing::AssertionResult isColor(Rgba8 got, Rgba8 want) {
    if (same(got, want)) return ::testing::AssertionSuccess();
    return ::testing::AssertionFailure() << "got {" << +got.r << ", " << +got.g << ", " << +got.b << ", " << +got.a
                                         << "}, want {" << +want.r << ", " << +want.g << ", " << +want.b << ", "
                                         << +want.a << "}";
}

// The byte a capture reads for the value `v` in [0, 1].
int byteOf(float v) { return static_cast<int>(std::floor(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f)); }

// A channel reads the byte of `v` within one (the compose target's float16 lies between).
::testing::AssertionResult near(std::uint8_t got, float v) {
    if (std::abs(static_cast<int>(got) - byteOf(v)) <= 1) return ::testing::AssertionSuccess();
    return ::testing::AssertionFailure() << "got " << +got << ", want " << byteOf(v) << " (" << v << ")";
}

// The pixels of `rect` of two captures of width `width` are identical.
::testing::AssertionResult identical(const std::vector<Rgba8>& a, const std::vector<Rgba8>& b, int width,
                                     IntRect rect) {
    for (int y = rect.y; y < rect.y + rect.height; ++y) {
        for (int x = rect.x; x < rect.x + rect.width; ++x) {
            if (!same(at(a, x, y, width), at(b, x, y, width))) {
                return ::testing::AssertionFailure()
                       << "at " << x << "," << y << ": " << isColor(at(a, x, y, width), at(b, x, y, width)).message();
            }
        }
    }
    return ::testing::AssertionSuccess();
}

// A sheet of tiles and the palette they read: tile `t`'s pixel (x, y) is `index(t, x, y)`.
struct Art {
    AtlasId   atlas{};
    PaletteId palette{};
};

constexpr std::array<Rgba8, 10> kPalette{{{0, 0, 0, 255},
                                          {200, 40, 40, 255},
                                          {40, 200, 40, 255},
                                          {40, 40, 200, 255},
                                          {200, 200, 40, 255},
                                          {200, 40, 200, 255},
                                          {40, 200, 200, 255},
                                          {120, 120, 120, 255},
                                          {240, 240, 240, 255},
                                          {0, 0, 240, 255}}};

// Tile 0: the index of its column plus one (eight colors across); tile 1: of its row plus one (eight down); tile 2:
// solid gray (7); tile 3: solid red (1); tile 4: solid blue (9). A tile layer of one of them repeats it every 8
// pixels, so a read one pixel over is a different color.
Art uploadArt(Renderer& r) {
    constexpr int            kTiles = 5;
    std::vector<std::uint8_t> idx(static_cast<std::size_t>(8 * 8 * kTiles));
    for (int t = 0; t < kTiles; ++t)
        for (int y = 0; y < 8; ++y)
            for (int x = 0; x < 8; ++x) {
                const int v = t == 0 ? 1 + x : t == 1 ? 1 + y : t == 2 ? 7 : t == 3 ? 1 : 9;
                idx[static_cast<std::size_t>((t * 8 + y) * 8 + x)] = static_cast<std::uint8_t>(v);
            }
    const AtlasId atlas = r.uploadAtlas(idx.data(), 8, 8 * kTiles).atlasId;
    return {atlas, r.uploadPalette(std::span<const Rgba8>(kPalette))};
}

// A viewport-sized tile layer of `tile`. `cells` keeps the storage the layer's span points at alive.
DrawLayer tileLayer(const Art& art, std::vector<TileCell>& cells, int tile) {
    cells.assign(static_cast<std::size_t>((kW / 8) * (kH / 8)),
                 TileCell{.atlas = art.atlas, .tile = static_cast<std::uint16_t>(tile), .palette = art.palette});
    return DrawLayer{.key     = "field",
                     .z       = 0,
                     .size    = PixelSize{kW, kH},
                     .content = TileContent{.widthInTiles  = kW / 8,
                                            .heightInTiles = kH / 8,
                                            .cells         = std::span<const TileCell>(cells)}};
}

ScreenSpaceEffect custom(PostProcessStageId id) {
    return ScreenSpaceEffect{.kind = ScreenSpaceEffectKind::Custom, .customShader = id};
}

Region region(ShapePoints shape, ScreenSpaceEffect effect, RegionMeasure measure) {
    return Region{.key = "measured", .shape = std::move(shape), .effects = {effect}, .measure = measure};
}

const ShapePoints kBottomHalf = ShapePoints::rectangle({0, 72}, 160, 72);

// ── RegionMeasureDevice ──────────────────────────────────────────────────────────────────────────────

TEST_F(RegionMeasureDevice, UnderOutputAShapeRegionOverThePictureMatchesThePictureStage) {
    Renderer r{device_, nullptr};
    const PostProcessStageId id  = r.registerPostProcessStage("tests/shaders/measure_probe.frag.hlsl");
    const Art                art = uploadArt(r);
    std::vector<TileCell>    cells;
    constexpr PixelSize      out{640, 288};  // 2×, the picture at x 160
    constexpr IntRect        picture{160, 0, 320, 288};

    FrameDrawState staged;
    staged.layers      = {tileLayer(art, cells, 0)};
    staged.postEffects = {custom(id)};
    r.canvas(Canvas::Picture);
    const std::vector<Rgba8> alone = r.captureOutput(staged, out);

    FrameDrawState measured;
    measured.layers  = {tileLayer(art, cells, 0)};
    measured.regions = {region(ShapePoints::rectangle({0, 0}, 160, 144), custom(id), RegionMeasure::Shape)};
    FrameDrawState bare;
    bare.layers = {tileLayer(art, cells, 0)};
    r.canvas(Canvas::Output);
    const std::vector<Rgba8> covered = r.captureOutput(measured, out);
    const std::vector<Rgba8> room    = r.captureOutput(bare, out);

    EXPECT_TRUE(identical(covered, alone, out.width, picture)) << "the picture's pixels";
    EXPECT_TRUE(identical(covered, room, out.width, IntRect{0, 0, 160, 288})) << "the room left of the picture";
    EXPECT_TRUE(identical(covered, room, out.width, IntRect{480, 0, 160, 288})) << "the room right of the picture";
}

TEST_F(RegionMeasureDevice, UnderPictureTheDefaultIsWhatShips) {
    Renderer r{device_, nullptr, ViewportResolution{kW, kH}};
    const PostProcessStageId id = r.registerPostProcessStage("tests/shaders/measure_probe.frag.hlsl");
    for (const RegionMeasure m : {RegionMeasure::Frame, RegionMeasure::Shape}) {
        FrameDrawState frame;
        frame.regions = {region(kBottomHalf, custom(id), m)};
        const std::vector<Rgba8> px = r.captureViewport(frame);
        const bool               shape = m == RegionMeasure::Shape;
        for (const int y : {72, 90, 107, 125, 143}) {
            for (const int x : {0, 41, 80, 159}) {
                const Rgba8 c = at(px, x, y);
                const float v = shape ? (static_cast<float>(y - 72) + 0.5f) / 72.0f
                                      : (static_cast<float>(y) + 0.5f) / 144.0f;
                EXPECT_TRUE(near(c.r, (static_cast<float>(x) + 0.5f) / 160.0f)) << x << "," << y;
                EXPECT_TRUE(near(c.g, v)) << (shape ? "Shape " : "Frame ") << x << "," << y;
                EXPECT_EQ(c.b, byteOf(160.0f / 1024.0f)) << x << "," << y;
                EXPECT_EQ(c.a, byteOf((shape ? 72.0f : 144.0f) / 1024.0f)) << x << "," << y;
            }
        }
    }
}

// The capture's pixel, read as a palette color's rgb in [0, 1].
ColorFillRgb rgbOf(Rgba8 c) {
    return ColorFillRgb{static_cast<float>(c.r) / 255.0f, static_cast<float>(c.g) / 255.0f,
                        static_cast<float>(c.b) / 255.0f};
}

TEST_F(RegionMeasureDevice, AGleamMeasuresTheShape) {
    Renderer              r{device_, nullptr, ViewportResolution{kW, kH}};
    const Art             art = uploadArt(r);
    std::vector<TileCell> cells;
    const ScreenSpaceEffect gleam{.kind = ScreenSpaceEffectKind::Gleam, .sweep = 0.5f, .width = 0.25f,
                                  .gain = 1.0f, .slant = 1.0f};
    const GleamParams p    = gleamParams(gleam);
    const ColorFillRgb gray = rgbOf(kPalette[7]);
    for (const RegionMeasure m : {RegionMeasure::Shape, RegionMeasure::Frame}) {
        FrameDrawState frame;
        frame.layers  = {tileLayer(art, cells, 2)};
        frame.regions = {region(kBottomHalf, gleam, m)};
        const std::vector<Rgba8> px = r.captureViewport(frame);
        for (int y = 72; y < 144; y += 7) {
            for (int x = 0; x < 160; x += 9) {
                const float u = (static_cast<float>(x) + 0.5f) / 160.0f;
                const float v = m == RegionMeasure::Shape ? (static_cast<float>(y - 72) + 0.5f) / 72.0f
                                                          : (static_cast<float>(y) + 0.5f) / 144.0f;
                const ColorFillRgb want = applyGleam(gray, u, v, p);
                const Rgba8        c    = at(px, x, y);
                EXPECT_TRUE(near(c.r, want.r)) << (m == RegionMeasure::Shape ? "Shape " : "Frame ") << x << "," << y;
                EXPECT_TRUE(near(c.g, want.g)) << x << "," << y;
            }
        }
    }
}

TEST_F(RegionMeasureDevice, ARowDisplacementMeasuresTheShape) {
    Renderer              r{device_, nullptr, ViewportResolution{kW, kH}};
    const Art             art = uploadArt(r);
    std::vector<TileCell> cells;
    const ScreenSpaceEffect wave{.kind = ScreenSpaceEffectKind::RowDisplacement, .amplitude = 3.0f,
                                 .frequency = 1.0f, .phase = 0.0f, .axis = Axis::Horizontal};
    FrameDrawState frame;
    frame.layers  = {tileLayer(art, cells, 0)};
    frame.regions = {region(kBottomHalf, wave, RegionMeasure::Shape)};
    const std::vector<Rgba8> px = r.captureViewport(frame);
    for (int y = 72; y < 144; ++y) {
        for (int x = 4; x < 156; ++x) {
            const Uv frameUv{(static_cast<float>(x) + 0.5f) / 160.0f, (static_cast<float>(y - 72) + 0.5f) / 72.0f};
            const Uv src = displaceSourceUv(frameUv, wave, PixelSize{160, 72}, /*snap=*/true);
            const int sx = static_cast<int>(std::floor(src.u * 160.0f));
            ASSERT_TRUE(isColor(at(px, x, y), kPalette[static_cast<std::size_t>(1 + (sx % 8))])) << x << "," << y;
        }
    }
}

const ShapePoints kLeftDisc  = ShapePoints::circle({40, 72}, 30);   // box {10, 42, 60, 60}
const ShapePoints kRightDisc = ShapePoints::circle({120, 72}, 30);  // box {90, 42, 60, 60}

// Across each disc's middle row, red is the frame's u — its own box's.
void expectEachDiscMeasuresItsBox(const std::vector<Rgba8>& px) {
    for (const int left : {10, 90}) {
        for (int x = left + 2; x < left + 58; x += 3) {
            EXPECT_TRUE(near(at(px, x, 72).r, (static_cast<float>(x - left) + 0.5f) / 60.0f)) << x << ",72";
            EXPECT_TRUE(near(at(px, x, 72).g, 30.5f / 60.0f)) << x << ",72";
        }
    }
}

TEST_F(RegionMeasureDevice, TheBatchedPathMeasuresEachRegionsOwnBox) {
    Renderer r{device_, nullptr, ViewportResolution{kW, kH}};
    const PostProcessStageId id = r.registerPostProcessStage("tests/shaders/measure_additive_probe.frag.hlsl");
    FrameDrawState           frame;
    frame.regions = {region(kLeftDisc, custom(id), RegionMeasure::Shape),
                     region(kRightDisc, custom(id), RegionMeasure::Shape)};
    expectEachDiscMeasuresItsBox(r.captureViewport(frame));
}

TEST_F(RegionMeasureDevice, TheGatherPathMeasuresEachRegionsOwnBox) {
    Renderer r{device_, nullptr, ViewportResolution{kW, kH}};
    const PostProcessStageId id = r.registerPostProcessStage("tests/shaders/measure_probe.frag.hlsl");
    FrameDrawState           frame;
    frame.regions = {region(kLeftDisc, custom(id), RegionMeasure::Shape),
                     region(kRightDisc, custom(id), RegionMeasure::Shape)};
    const std::vector<Rgba8> px = r.captureViewport(frame);
    expectEachDiscMeasuresItsBox(px);
    EXPECT_EQ(at(px, 40, 72).b, byteOf(60.0f / 1024.0f));
    EXPECT_EQ(at(px, 120, 72).a, byteOf(60.0f / 1024.0f));
}

TEST_F(RegionMeasureDevice, AHistoryStageMeasuresTheShapeAndReadsBackInPlace) {
    Renderer r{device_, nullptr, ViewportResolution{kW, kH}};
    r.automaticInterpolation(false);
    const PostProcessStageId id  = r.registerPostProcessStage("tests/shaders/measure_history_probe.frag.hlsl");
    const Art                art = uploadArt(r);
    std::vector<TileCell>    cells;
    // A red sprite over the blue field: at 20,90 on the first frame, at 60,90 on the second.
    auto frameWith = [&](std::vector<Sprite>& sprites, int x) {
        sprites = {Sprite{.key = "mover", .x = x, .y = 90, .atlas = art.atlas, .tile = 3, .palette = art.palette}};
        FrameDrawState f;
        f.layers = {tileLayer(art, cells, 4),
                    DrawLayer{.key = "actors", .z = 10, .size = PixelSize{kW, kH},
                              .content = SpriteContent{.sprites = std::span<const Sprite>(sprites)}}};
        f.regions = {region(kBottomHalf, custom(id), RegionMeasure::Shape)};
        return f;
    };
    std::vector<Sprite> first, second;
    const FrameDrawState a = frameWith(first, 20);
    const FrameDrawState b = frameWith(second, 60);
    publishFrameTiming(FrameTiming{.tickAdvanced = true});
    r.renderFrame(a);
    publishFrameTiming(FrameTiming{.tickAdvanced = true});
    r.renderFrame(b);
    const std::vector<Rgba8> px = r.captureViewport(b);
    // Half the source and half what the stage wrote there on the first frame, texel for texel: the sprite's
    // {200, 40, 40} and the field's {0, 0, 240} mixed.
    for (const int x : {24, 64}) {
        const Rgba8 c = at(px, x, 94);
        EXPECT_TRUE(near(c.r, 100.0f / 255.0f)) << x << ",94";
        EXPECT_TRUE(near(c.g, 20.0f / 255.0f)) << x << ",94";
        EXPECT_TRUE(near(c.b, 140.0f / 255.0f)) << x << ",94";
    }
    EXPECT_TRUE(isColor(at(px, 100, 94), kPalette[9])) << "the field, unchanged";
}

TEST_F(RegionMeasureDevice, SampleSourceOutsideTheBoxIsBlankOrClampedToItsEdge) {
    Renderer r{device_, nullptr, ViewportResolution{kW, kH}};
    const PostProcessStageId id  = r.registerPostProcessStage("tests/shaders/measure_sample_probe.frag.hlsl");
    const Art                art = uploadArt(r);
    std::vector<TileCell>    cells;
    for (const DisplacementEdge edge : {DisplacementEdge::Blank, DisplacementEdge::Stretch}) {
        ScreenSpaceEffect reach = custom(id);
        reach.offset            = Vec2{0.0f, 0.5f};  // half the box down: 36 rows
        reach.edge              = edge;
        FrameDrawState frame;
        frame.layers  = {tileLayer(art, cells, 1)};
        frame.regions = {region(kBottomHalf, reach, RegionMeasure::Shape)};
        const std::vector<Rgba8> px      = r.captureViewport(frame);
        const char*              what    = edge == DisplacementEdge::Blank ? "Blank" : "Stretch";
        const Rgba8              lastRow = kPalette[1 + (143 % 8)];
        for (int y = 72; y < 144; ++y) {
            const Rgba8 want = y < 108 ? kPalette[static_cast<std::size_t>(1 + ((y + 36) % 8))]
                                       : edge == DisplacementEdge::Blank ? Rgba8{0, 0, 0, 0} : lastRow;
            EXPECT_TRUE(isColor(at(px, 50, y), want)) << what << " row " << y;
        }
    }
}

TEST_F(RegionMeasureDevice, TheRowTableReadsTheBoxRows) {
    Renderer r{device_, nullptr, ViewportResolution{kW, kH}};
    const PostProcessStageId id = r.registerPostProcessStage("tests/shaders/measure_row_probe.frag.hlsl");
    std::vector<Vec4>        rows(72);
    for (std::size_t i = 0; i < rows.size(); ++i)
        rows[i] = Vec4{.x = static_cast<float>(i) / 128.0f, .y = 0.0f, .z = 0.0f, .w = 1.0f};
    ScreenSpaceEffect table = custom(id);
    table.paramTable        = std::span<const Vec4>(rows);
    FrameDrawState frame;
    frame.regions = {region(kBottomHalf, table, RegionMeasure::Shape)};
    const std::vector<Rgba8> px = r.captureViewport(frame);
    for (int y = 72; y < 144; ++y)
        EXPECT_TRUE(near(at(px, 30, y).r, static_cast<float>(y - 72) / 128.0f)) << "row " << y;
}

TEST_F(RegionMeasureDevice, TransparencyAndColorFillIgnoreTheMeasure) {
    Renderer              r{device_, nullptr, ViewportResolution{kW, kH}};
    const Art             art = uploadArt(r);
    std::vector<TileCell> cells;
    const ScreenSpaceEffect fill{.kind = ScreenSpaceEffectKind::ColorFill, .fill = Rgba8{10, 220, 90, 255}};
    std::array<std::vector<Rgba8>, 2> captured;
    for (const RegionMeasure m : {RegionMeasure::Frame, RegionMeasure::Shape}) {
        FrameDrawState frame;
        frame.layers = {tileLayer(art, cells, 0)};
        for (Region hole : stencil(ShapePoints::circle({50, 50}, 20))) {
            hole.measure = m;
            frame.layers[0].regions.push_back(hole);
        }
        frame.regions = {region(ShapePoints::rectangle({90, 60}, 50, 40), fill, m)};
        captured[m == RegionMeasure::Shape ? 1 : 0] = r.captureViewport(frame);
    }
    EXPECT_TRUE(identical(captured[0], captured[1], kW, IntRect{0, 0, kW, kH}));
    EXPECT_TRUE(isColor(at(captured[1], 100, 70), Rgba8{10, 220, 90, 255}));
}

// ── SpriteRegionMeasure ──────────────────────────────────────────────────────────────────────────────

// A 32 × 32 solid sprite at 40,40 carrying `effect` in a region of its quad.
struct SpriteScene {
    std::vector<TileCell> cells;
    std::vector<Sprite>   sprites;
    FrameDrawState        frame;
};

void buildSpriteScene(SpriteScene& s, const Art& art, AtlasId block, ShapePoints shape, ScreenSpaceEffect effect,
                      RegionMeasure m) {
    s.sprites     = {Sprite{.key = "block", .x = 40, .y = 40, .size = AssetDimensions{.width = 32, .height = 32},
                            .atlas = block, .tile = 0, .palette = art.palette}};
    s.sprites[0].regions = {Region{.key = "half", .shape = std::move(shape), .effects = {effect}, .measure = m}};
    s.frame.layers = {tileLayer(art, s.cells, 2),
                      DrawLayer{.key = "actors", .z = 10, .size = PixelSize{kW, kH},
                                .content = SpriteContent{.sprites = std::span<const Sprite>(s.sprites)}}};
}

AtlasId uploadBlock(Renderer& r) {
    const std::vector<std::uint8_t> idx(32 * 32, 7);
    return r.uploadAtlas(idx.data(), 32, 32).atlasId;
}

TEST_F(SpriteRegionMeasure, ASpriteRegionMeasuresItsQuadBox) {
    Renderer r{device_, nullptr, ViewportResolution{kW, kH}};
    const PostProcessStageId id    = r.registerPostProcessStage("tests/shaders/measure_uv_probe.frag.hlsl");
    const Art                art   = uploadArt(r);
    const AtlasId            block = uploadBlock(r);
    for (const RegionMeasure m : {RegionMeasure::Shape, RegionMeasure::Frame}) {
        SpriteScene s;
        buildSpriteScene(s, art, block, ShapePoints::rectangle({16, 0}, 16, 32), custom(id), m);
        const std::vector<Rgba8> px = r.captureViewport(s.frame);
        for (int x = 56; x < 72; ++x) {
            const float u = m == RegionMeasure::Shape ? (static_cast<float>(x - 56) + 0.5f) / 16.0f
                                                      : (static_cast<float>(x - 40) + 0.5f) / 32.0f;
            EXPECT_TRUE(near(at(px, x, 50).r, u)) << (m == RegionMeasure::Shape ? "Shape " : "Frame ") << x;
            EXPECT_TRUE(near(at(px, x, 50).g, 10.5f / 32.0f)) << x;
        }
    }
}

TEST_F(SpriteRegionMeasure, ALensRegionMeasuresItsBoxInTheScene) {
    Renderer r{device_, nullptr, ViewportResolution{kW, kH}};
    const PostProcessStageId id    = r.registerPostProcessStage("tests/shaders/measure_uv_probe.frag.hlsl");
    const Art                art   = uploadArt(r);
    const AtlasId            block = uploadBlock(r);
    ScreenSpaceEffect        lens  = custom(id);
    lens.scope                     = ScreenSpaceEffectScope::Below;
    for (const RegionMeasure m : {RegionMeasure::Shape, RegionMeasure::Frame}) {
        SpriteScene s;
        buildSpriteScene(s, art, block, ShapePoints::rectangle({0, 16}, 32, 16), lens, m);
        const std::vector<Rgba8> px = r.captureViewport(s.frame);
        for (int y = 56; y < 72; ++y) {
            const float v = m == RegionMeasure::Shape ? (static_cast<float>(y - 56) + 0.5f) / 16.0f
                                                      : (static_cast<float>(y) + 0.5f) / 144.0f;
            EXPECT_TRUE(near(at(px, 50, y).g, v)) << (m == RegionMeasure::Shape ? "Shape " : "Frame ") << y;
            const float u = m == RegionMeasure::Shape ? 10.5f / 32.0f : 50.5f / 160.0f;
            EXPECT_TRUE(near(at(px, 50, y).r, u)) << y;
        }
    }
}

}  // namespace
}  // namespace retropp
