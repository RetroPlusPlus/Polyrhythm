// The fractional fill's arithmetic, with no GPU: fractionalScaleToFitRect's rect (the bound axis fills the
// drawable, the other keeps the shape rounded half up to whole pixels, centered), composeScaleForRect's
// compose scale, windowToViewport's exact per-axis map on a fractional rect and on an integer one, the
// PixelAspect presets' values, the CPU blit (detail::blitToOutput, detail::fractionalBlitTexel) against
// hand-computed pixels, the output-rect channel's per-thread slot, and the platform's cursor mapped against
// the rect the channel holds.

#include <gtest/gtest.h>

#include <SDL3/SDL.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <thread>
#include <vector>

#include "retropp/engine_config.h"
#include "retropp/geometry.h"
#include "retropp/output.h"
#include "retropp/output_blit.h"
#include "retropp/output_rect.h"
#include "retropp/palette.h"
#include "retropp/sdl_platform.h"
#include "retropp/viewport.h"
#include "src/sdl_platform_testing.h"  // detail::SdlPlatformTestAccess — a platform with input and no GPU device

namespace retropp {
namespace {

constexpr PixelSize kGbc{160, 144};
constexpr PixelSize kSnes{256, 224};
constexpr PixelSize kGenesis{320, 224};

constexpr PixelSize sizeOf(ViewportResolution v) { return PixelSize{v.width, v.height}; }

TEST(FractionalScaling, AWholeMultipleDrawableYieldsTheIntegerRect) {
    constexpr std::array<ViewportResolution, 10> presets{
        ViewportResolution::GameBoy,        ViewportResolution::GameBoyColor,
        ViewportResolution::GameBoyAdvance, ViewportResolution::Nes,
        ViewportResolution::Snes,           ViewportResolution::SnesHiRes,
        ViewportResolution::SnesInterlaced, ViewportResolution::SnesHiResInterlaced,
        ViewportResolution::Genesis,        ViewportResolution::MasterSystem,
    };
    for (const ViewportResolution preset : presets) {
        const PixelSize v = sizeOf(preset);
        for (const int k : {1, 2, 3, 5, 7}) {
            const PixelSize drawable{k * v.width, k * v.height};
            const IntRect   whole{0, 0, k * v.width, k * v.height};
            EXPECT_EQ(fractionalScaleToFitRect(drawable, v, PixelAspect::Square), whole)
                << v.width << "x" << v.height << " at " << k << "x";
            EXPECT_EQ(integerScaleToFitRect(drawable, v), whole) << v.width << "x" << v.height << " at " << k << "x";
        }
    }
}

TEST(FractionalScaling, TheBoundAxisFillsTheDrawableAndTheOtherKeepsTheShape) {
    EXPECT_EQ(fractionalScaleToFitRect(PixelSize{1920, 1080}, kGbc, PixelAspect::Square),
              (IntRect{360, 0, 1200, 1080}));
    EXPECT_EQ(fractionalScaleToFitRect(PixelSize{1366, 768}, kSnes, PixelAspect::Square),
              (IntRect{244, 0, 878, 768}));
    EXPECT_EQ(fractionalScaleToFitRect(PixelSize{2560, 1600}, kGbc, PixelAspect::Square),
              (IntRect{391, 0, 1778, 1600}));
    // A phone held upright: the width binds.
    EXPECT_EQ(fractionalScaleToFitRect(PixelSize{1179, 2556}, kSnes, PixelAspect::Square),
              (IntRect{0, 762, 1179, 1032}));
}

TEST(FractionalScaling, APixelAspectChangesTheWidthAlone) {
    EXPECT_EQ(fractionalScaleToFitRect(PixelSize{1920, 1080}, kSnes, PixelAspect::Snes),
              (IntRect{254, 0, 1411, 1080}));
    EXPECT_EQ(fractionalScaleToFitRect(PixelSize{1920, 1080}, kGenesis, PixelAspect::Genesis),
              (IntRect{254, 0, 1411, 1080}));
    EXPECT_EQ(fractionalScaleToFitRect(PixelSize{1920, 1080}, kSnes, PixelAspect::SnesPal),
              (IntRect{104, 0, 1711, 1080}));
    EXPECT_EQ(fractionalScaleToFitRect(PixelSize{1920, 1080}, kSnes, PixelAspect::Square),
              (IntRect{343, 0, 1234, 1080}));
}

TEST(FractionalScaling, ARoundedEdgeNeverLeavesTheDrawable) {
    for (const PixelSize viewport : {kGbc, kSnes}) {
        for (const PixelAspect aspect : {PixelAspect::Square, PixelAspect::Snes}) {
            for (int dw = 97; dw <= 2003; dw += 29) {
                for (int dh = 61; dh <= 1301; dh += 23) {
                    const IntRect r = fractionalScaleToFitRect(PixelSize{dw, dh}, viewport, aspect);
                    ASSERT_GT(r.width, 0) << dw << "x" << dh;
                    ASSERT_GT(r.height, 0) << dw << "x" << dh;
                    ASSERT_GE(r.x, 0) << dw << "x" << dh;
                    ASSERT_GE(r.y, 0) << dw << "x" << dh;
                    ASSERT_LE(r.x + r.width, dw) << dw << "x" << dh;
                    ASSERT_LE(r.y + r.height, dh) << dw << "x" << dh;
                    ASSERT_EQ(r.x, (dw - r.width) / 2) << dw << "x" << dh;
                    ASSERT_EQ(r.y, (dh - r.height) / 2) << dw << "x" << dh;
                }
            }
        }
    }
}

TEST(FractionalScaling, ADrawableSmallerThanTheViewportShrinksThePicture) {
    EXPECT_EQ(fractionalScaleToFitRect(PixelSize{100, 90}, kGbc, PixelAspect::Square), (IntRect{0, 0, 100, 90}));
    EXPECT_EQ(fractionalScaleToFitRect(PixelSize{80, 90}, kGbc, PixelAspect::Square), (IntRect{0, 9, 80, 72}));
}

TEST(FractionalScaling, DegenerateInputsYieldAnEmptyRect) {
    EXPECT_EQ(fractionalScaleToFitRect(PixelSize{0, 0}, kGbc, PixelAspect::Square), IntRect{});
    EXPECT_EQ(fractionalScaleToFitRect(PixelSize{1920, 1080}, PixelSize{0, 0}, PixelAspect::Square), IntRect{});
    EXPECT_EQ(fractionalScaleToFitRect(PixelSize{1920, 1080}, kGbc, PixelAspect{0, 7}), IntRect{});
    EXPECT_EQ(fractionalScaleToFitRect(PixelSize{1920, 1080}, kGbc, PixelAspect{8, 0}), IntRect{});
}

TEST(FractionalScaling, TheComposeScaleIsTheSmallerAxisScaleFloored) {
    // The 8:7 Super NES picture on a 1080p screen: 1411 / 256 is 5, 1080 / 224 is 4 — the smaller wins.
    EXPECT_EQ(composeScaleForRect(IntRect{254, 0, 1411, 1080}, kSnes, 16), 4);
    // A square-pixel landscape fit composes where the integer path does.
    EXPECT_EQ(composeScaleForRect(IntRect{360, 0, 1200, 1080}, kGbc, 16), 7);
    EXPECT_EQ(composeScaleToFit(PixelSize{1920, 1080}, kGbc, 16), 7);
    EXPECT_EQ(composeScaleForRect(fractionalScaleToFitRect(PixelSize{7680, 4320}, kGbc, PixelAspect::Square),
                                  kGbc, 16),
              16);
    EXPECT_EQ(composeScaleForRect(IntRect{0, 0, 100, 90}, kGbc, 16), 1);
    EXPECT_EQ(composeScaleForRect(IntRect{}, kGbc, 16), 1);
}

TEST(FractionalScaling, ThePointerMapIsExactOnAFractionalRect) {
    constexpr IntRect rect{244, 0, 878, 768};
    std::vector<int> hits(static_cast<std::size_t>(kSnes.width), 0);
    int previous = 0;
    for (int x = 244; x < 1122; ++x) {
        const ViewportHit hit = windowToViewport(Vec2i{x, 0}, rect, kSnes);
        ASSERT_TRUE(hit.inside) << x;
        ASSERT_EQ(hit.pos.x, (x - 244) * 256 / 878) << x;
        ASSERT_GE(hit.pos.x, previous) << x;
        previous = hit.pos.x;
        ++hits[static_cast<std::size_t>(hit.pos.x)];
    }
    EXPECT_EQ(windowToViewport(Vec2i{244, 0}, rect, kSnes).pos.x, 0);
    EXPECT_EQ(windowToViewport(Vec2i{1121, 0}, rect, kSnes).pos.x, 255);
    for (int vx = 0; vx < kSnes.width; ++vx) {
        EXPECT_GE(hits[static_cast<std::size_t>(vx)], 3) << "viewport column " << vx;
    }
    for (int y = 0; y < 768; ++y) {
        const ViewportHit hit = windowToViewport(Vec2i{244, y}, rect, kSnes);
        ASSERT_TRUE(hit.inside) << y;
        ASSERT_EQ(hit.pos.y, y * 224 / 768) << y;
    }
    EXPECT_FALSE(windowToViewport(Vec2i{243, 0}, rect, kSnes).inside);
    EXPECT_FALSE(windowToViewport(Vec2i{1122, 0}, rect, kSnes).inside);
}

TEST(FractionalScaling, ThePointerMapOnAnIntegerRectIsUnchanged) {
    constexpr IntRect rect{400, 36, 1120, 1008};  // the 1920×1080 integer fit of 160×144, 7×
    ASSERT_EQ(integerScaleToFitRect(PixelSize{1920, 1080}, kGbc), rect);
    for (int y = rect.y; y < rect.y + rect.height; ++y) {
        for (int x = rect.x; x < rect.x + rect.width; ++x) {
            const int localX = x - rect.x;
            const int localY = y - rect.y;
            ASSERT_EQ(windowToViewport(Vec2i{x, y}, rect, kGbc),
                      (ViewportHit{Vec2i{localX / 7, localY / 7}, true}))
                << x << "," << y;
        }
    }
}

// A pattern whose every pixel differs from its neighbors on both axes.
std::vector<Rgba8> pattern(PixelSize size) {
    std::vector<Rgba8> pixels;
    for (int y = 0; y < size.height; ++y) {
        for (int x = 0; x < size.width; ++x) {
            pixels.push_back(Rgba8{.r = static_cast<std::uint8_t>((37 * x + 59 * y + 11) % 251),
                                   .g = static_cast<std::uint8_t>((71 * x + 23 * y + 5) % 251),
                                   .b = static_cast<std::uint8_t>((13 * x + 97 * y + 41) % 251),
                                   .a = 255});
        }
    }
    return pixels;
}

TEST(FractionalScaling, TheMirrorReproducesANearestUpscaleAtAWholeRatio) {
    constexpr PixelSize source{5, 3};
    constexpr PixelSize output{15, 9};
    const std::vector<Rgba8> pixels = pattern(source);
    std::vector<Rgba8> upscaled;
    for (int y = 0; y < output.height; ++y) {
        for (int x = 0; x < output.width; ++x) {
            upscaled.push_back(pixels[static_cast<std::size_t>((y / 3) * source.width + x / 3)]);
        }
    }
    EXPECT_EQ(detail::blitToOutput(pixels, source, source, output, ScaleMode::Integer, PixelAspect::Square,
                                   SamplingMode::Nearest),
              upscaled);
    EXPECT_EQ(detail::blitToOutput(pixels, source, source, output, ScaleMode::Fractional, PixelAspect::Square,
                                   SamplingMode::Nearest),
              upscaled);
}

TEST(FractionalScaling, TheMirrorBlendsExactlyOnePixelPerEdge) {
    constexpr Rgba8 a{.r = 40, .g = 80, .b = 120, .a = 255};
    constexpr Rgba8 b{.r = 200, .g = 160, .b = 100, .a = 255};
    constexpr Rgba8 mid{.r = 120, .g = 120, .b = 110, .a = 255};  // (a + b) / 2, rounded half up
    const std::vector<Rgba8> pixels{a, b};
    // Two pixels drawn three wide and two tall: 1.5× on both axes, every row [a, mid, b].
    EXPECT_EQ(detail::blitToOutput(pixels, PixelSize{2, 1}, PixelSize{2, 1}, PixelSize{3, 2}, ScaleMode::Fractional,
                                   PixelAspect::Square, SamplingMode::Nearest),
              (std::vector<Rgba8>{a, mid, b, a, mid, b}));
    // The middle pixel's center sits on the edge between the two texels; the outer ones lie inside a texel and
    // land on its center.
    EXPECT_FLOAT_EQ(detail::fractionalBlitTexel(1.0f, 1.5f), 1.0f);
    EXPECT_NEAR(detail::fractionalBlitTexel(0.5f / 1.5f, 1.5f), 0.5f, 1e-5f);
    for (const float t : {0.1f, 1.5f, 7.9f}) {
        EXPECT_FLOAT_EQ(detail::fractionalBlitTexel(t, 1.0f), t) << t;
    }
}

TEST(FractionalScaling, ThePresetsAreTheirValues) {
    EXPECT_EQ(PixelAspect{}, PixelAspect::Square);
    EXPECT_EQ(PixelAspect::Square, (PixelAspect{1, 1}));
    EXPECT_EQ(PixelAspect::GameBoy, (PixelAspect{1, 1}));
    EXPECT_EQ(PixelAspect::GameBoyColor, (PixelAspect{1, 1}));
    EXPECT_EQ(PixelAspect::GameBoyAdvance, (PixelAspect{1, 1}));
    EXPECT_EQ(PixelAspect::Nes, (PixelAspect{8, 7}));
    EXPECT_EQ(PixelAspect::Snes, (PixelAspect{8, 7}));
    EXPECT_EQ(PixelAspect::MasterSystem, (PixelAspect{8, 7}));
    EXPECT_EQ(PixelAspect::Genesis, (PixelAspect{32, 35}));
    EXPECT_EQ(PixelAspect::NesPal, (PixelAspect{2950000, 2128137}));
    EXPECT_EQ(PixelAspect::SnesPal, (PixelAspect{2950000, 2128137}));
    EXPECT_EQ(PixelAspect::MasterSystemPal, (PixelAspect{2950000, 2128137}));
    EXPECT_EQ(PixelAspect::GenesisPal, (PixelAspect{2360000, 2128137}));
    EXPECT_EQ(PixelAspect::Nes, PixelAspect::Snes);
    EXPECT_EQ(PixelAspect::Snes, PixelAspect::MasterSystem);
    EXPECT_EQ(PixelAspect::NesPal, PixelAspect::SnesPal);
    EXPECT_EQ(PixelAspect::SnesPal, PixelAspect::MasterSystemPal);
    EXPECT_NE(PixelAspect::Genesis, PixelAspect::Nes);
}

TEST(FractionalScaling, TheOutputRectChannelStartsEmptyAndHoldsWhatIsPublished) {
    const IntRect mainBefore = outputRect();
    IntRect fresh{1, 1, 1, 1};
    IntRect published{};
    std::thread([&] {
        fresh = outputRect();
        publishOutputRect(IntRect{3, 4, 50, 60});
        published = outputRect();
    }).join();
    EXPECT_EQ(fresh, IntRect{});
    EXPECT_EQ(published, (IntRect{3, 4, 50, 60}));
    EXPECT_EQ(outputRect(), mainBefore);
}

TEST(FractionalScaling, TheCursorFollowsTheRectTheRendererPublished) {
    // SDL's dummy video driver: a window with no display behind it and no pointer but the one SDL tracks, so
    // the position the platform polls is the one this case places. Override priority, since the environment
    // may name another driver.
    ASSERT_TRUE(SDL_SetHintWithPriority(SDL_HINT_VIDEO_DRIVER, "dummy", SDL_HINT_OVERRIDE));
    EngineConfig config;
    config.viewport = ViewportResolution::GameBoyColor;
    const std::unique_ptr<SdlPlatform> platform = detail::SdlPlatformTestAccess::inputOnly(config);
    // On this driver the pointer SDL reports is relative to the window, and the platform subtracts the
    // window's position from it; with the window at the origin the two are the same point.
    platform->windowPosition(Vec2i{0, 0});
    const float density = SDL_GetWindowPixelDensity(platform->sdlWindow());

    // A 2× rect that is not the window's own fit: output pixel (100 + 2·37, 2·11) is viewport pixel (37, 11).
    publishOutputRect(IntRect{100, 0, 320, 288});
    SDL_WarpMouseInWindow(platform->sdlWindow(), 174.0f / density, 22.0f / density);
    platform->pumpEvents();
    EXPECT_EQ(platform->input().players[0].analog.cursor, (Vec2i{37, 11}));
    EXPECT_TRUE(platform->input().players[0].analog.cursorOnScreen);

    // With nothing published the same point maps through the whole-multiple fit of the window's drawable.
    publishOutputRect(IntRect{});
    platform->pumpEvents();
    const ViewportHit fit =
        windowToViewport(Vec2i{174, 22}, integerScaleToFitRect(platform->drawableSize(), kGbc), kGbc);
    EXPECT_EQ(platform->input().players[0].analog.cursor, fit.pos);
    EXPECT_EQ(platform->input().players[0].analog.cursorOnScreen, fit.inside);
}

}  // namespace
}  // namespace retropp
