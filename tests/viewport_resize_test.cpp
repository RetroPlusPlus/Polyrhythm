// The size change during play, with no GPU: the output channel holds the viewport beside the rect on the thread
// that publishes them, a rect published alone states no viewport, and the platform maps the cursor through the
// published viewport, falling back to its startup viewport when the renderer has published none. The tick count
// the run loop publishes on the frame-timing channel: a tick reads its own number, a frame the number of the last
// tick committed. The change that waits for its frame (output_change.h): due on the tick after its first frame,
// a picture size and a window size asked for before that frame going into force together, the size in force
// dropping the picture size, a repeated call keeping the wait and an altering one starting it again. And a window
// size asked for on a window no renderer draws, applied at the next pump.

#include <gtest/gtest.h>

#include <SDL3/SDL.h>

#include <cstdint>
#include <memory>
#include <thread>
#include <vector>

#include "retropp/engine_config.h"
#include "retropp/frame_timing.h"
#include "retropp/geometry.h"
#include "retropp/input.h"
#include "retropp/output_change.h"
#include "retropp/output_rect.h"
#include "retropp/run_loop.h"
#include "retropp/sdl_platform.h"
#include "retropp/timing.h"
#include "retropp/viewport.h"
#include "manual_clock.h"
#include "src/sdl_platform_testing.h"  // detail::SdlPlatformTestAccess — a platform with input and no GPU device

namespace retropp {
namespace {

TEST(ViewportResize, TheChannelHoldsTheViewportBesideTheRect) {
    const IntRect   mainRect     = outputRect();
    const PixelSize mainViewport = outputViewport();
    PixelSize       fresh{1, 1};
    IntRect         rect{};
    PixelSize       viewport{};
    std::thread([&] {
        fresh = outputViewport();
        publishOutputRect(IntRect{3, 4, 50, 60}, PixelSize{256, 144});
        rect     = outputRect();
        viewport = outputViewport();
    }).join();
    EXPECT_EQ(fresh, PixelSize{});
    EXPECT_EQ(rect, (IntRect{3, 4, 50, 60}));
    EXPECT_EQ(viewport, (PixelSize{256, 144}));
    EXPECT_EQ(outputRect(), mainRect);
    EXPECT_EQ(outputViewport(), mainViewport);
}

TEST(ViewportResize, ARectPublishedAloneStatesNoViewport) {
    IntRect   rect{};
    PixelSize viewport{1, 1};
    std::thread([&] {
        publishOutputRect(IntRect{3, 4, 50, 60}, PixelSize{256, 144});
        publishOutputRect(IntRect{3, 4, 50, 60});
        rect     = outputRect();
        viewport = outputViewport();
    }).join();
    EXPECT_EQ(rect, (IntRect{3, 4, 50, 60}));
    EXPECT_EQ(viewport, PixelSize{});
}

TEST(ViewportResize, TheCursorMapsThroughThePublishedViewport) {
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

    // A 2× rect of a 256 × 144 viewport: output pixel (401, 141) is viewport pixel (401 · 256 / 512, 141 · 144 /
    // 288) = (200, 70), a column the platform's own 160 × 144 cannot reach.
    publishOutputRect(IntRect{0, 0, 512, 288}, PixelSize{256, 144});
    SDL_WarpMouseInWindow(platform->sdlWindow(), 401.0f / density, 141.0f / density);
    platform->pumpEvents();
    EXPECT_EQ(platform->input().players[0].analog.cursor, (Vec2i{200, 70}));
    EXPECT_TRUE(platform->input().players[0].analog.cursorOnScreen);

    // The same rect published with no viewport maps through the platform's startup 160 × 144: 401 · 160 / 512.
    publishOutputRect(IntRect{0, 0, 512, 288});
    platform->pumpEvents();
    EXPECT_EQ(platform->input().players[0].analog.cursor, (Vec2i{125, 70}));
    EXPECT_TRUE(platform->input().players[0].analog.cursorOnScreen);

    publishOutputRect(IntRect{});
}

TEST(ViewportResize, ATickReadsItsOwnNumberAndAFrameTheLastCommitted) {
    test::ManualClock clock;
    RunLoop           loop{clock};
    std::vector<std::uint64_t> seenByTicks;
    std::vector<std::uint64_t> seenByFrames;
    loop.simTick([&](const InputState&) { seenByTicks.push_back(frameTiming().tick); });
    loop.renderLoop([&] { seenByFrames.push_back(frameTiming().tick); });

    constexpr auto kTick = TimingProfile::GameBoyColor.tickPeriod();
    loop.advance();                    // the baseline: no tick, a frame
    clock.advanceBy(kTick * 3);        // three ticks in one iteration
    loop.advance();
    clock.advanceBy(kTick / 2);        // none
    loop.advance();
    clock.advanceBy(kTick / 2);        // one
    loop.advance();

    EXPECT_EQ(seenByTicks, (std::vector<std::uint64_t>{1, 2, 3, 4}));
    EXPECT_EQ(seenByFrames, (std::vector<std::uint64_t>{0, 3, 3, 4}));
    publishFrameTiming(FrameTiming{});
}

constexpr ViewportResolution kWide{256, 144};

TEST(ViewportResize, AChangeIsDueOnTheTickAfterItsFirstFrame) {
    detail::PendingOutputChange change;
    EXPECT_FALSE(change.waiting());
    change.viewport(kWide, ViewportResolution::GameBoyColor);
    EXPECT_TRUE(change.waiting());
    EXPECT_FALSE(change.due(5)) << "no frame drawn yet";
    EXPECT_FALSE(change.due(6));
    change.drawn(5);
    EXPECT_FALSE(change.due(5)) << "the setting tick keeps the size in force";
    EXPECT_TRUE(change.due(6)) << "the next tick is built for the change";
    change.drawn(9);
    EXPECT_TRUE(change.due(6)) << "a later frame leaves the tick the first one named";
    EXPECT_EQ(change.viewport(), kWide);
    change.clear();
    EXPECT_FALSE(change.waiting());
    EXPECT_FALSE(change.due(7));
}

TEST(ViewportResize, APictureAndAWindowAskedForBeforeTheFirstFrameGoIntoForceTogether) {
    detail::PendingOutputChange change;
    change.viewport(kWide, ViewportResolution::GameBoyColor);
    change.windowSize(PixelSize{1024, 576});
    change.drawn(3);
    EXPECT_FALSE(change.due(3));
    EXPECT_TRUE(change.due(4));
    EXPECT_EQ(change.viewport(), kWide);
    EXPECT_EQ(change.windowSize(), (PixelSize{1024, 576}));

    detail::PendingOutputChange windowOnly;
    windowOnly.windowSize(PixelSize{640, 576});
    windowOnly.drawn(3);
    EXPECT_TRUE(windowOnly.due(4)) << "a window size alone waits for its frame as a picture size does";
    EXPECT_FALSE(windowOnly.viewport().has_value());
}

TEST(ViewportResize, TheSizeInForceDropsThePictureSize) {
    detail::PendingOutputChange change;
    change.viewport(ViewportResolution::GameBoyColor, ViewportResolution::GameBoyColor);
    EXPECT_FALSE(change.waiting()) << "the size in force is no change";

    change.viewport(kWide, ViewportResolution::GameBoyColor);
    change.viewport(ViewportResolution::GameBoyColor, ViewportResolution::GameBoyColor);
    EXPECT_FALSE(change.waiting()) << "asked for and asked back";

    change.viewport(kWide, ViewportResolution::GameBoyColor);
    change.windowSize(PixelSize{1024, 576});
    change.viewport(ViewportResolution::GameBoyColor, ViewportResolution::GameBoyColor);
    EXPECT_TRUE(change.waiting());
    EXPECT_FALSE(change.viewport().has_value());
    EXPECT_EQ(change.windowSize(), (PixelSize{1024, 576})) << "the window size still waits";
}

TEST(ViewportResize, ARepeatedCallKeepsTheWaitAndAnAlteringCallStartsItAgain) {
    detail::PendingOutputChange change;
    change.viewport(kWide, ViewportResolution::GameBoyColor);
    change.windowSize(PixelSize{1024, 576});
    change.drawn(3);
    change.viewport(kWide, ViewportResolution::GameBoyColor);
    change.windowSize(PixelSize{1024, 576});
    EXPECT_TRUE(change.due(4)) << "the same sizes again";

    change.windowSize(PixelSize{768, 432});
    EXPECT_FALSE(change.due(4)) << "a different window size starts the wait again";
    change.drawn(4);
    EXPECT_FALSE(change.due(4));
    EXPECT_TRUE(change.due(5));

    change.viewport(ViewportResolution{240, 144}, ViewportResolution::GameBoyColor);
    EXPECT_FALSE(change.due(5)) << "a different picture size starts the wait again";
    change.drawn(5);
    EXPECT_TRUE(change.due(6));
    EXPECT_EQ(change.viewport(), (ViewportResolution{240, 144}));
    EXPECT_EQ(change.windowSize(), (PixelSize{768, 432}));
}

TEST(ViewportResize, AWindowNoRendererDrawsTakesItsSizeAtTheNextPump) {
#if defined(__ANDROID__)
    GTEST_SKIP() << "On Android the window is the screen: a size asked for changes nothing.";
#endif
    // SDL's dummy video driver: a window SDL sizes as it is told, with no display behind it.
    ASSERT_TRUE(SDL_SetHintWithPriority(SDL_HINT_VIDEO_DRIVER, "dummy", SDL_HINT_OVERRIDE));
    EngineConfig config;
    config.viewport = ViewportResolution::GameBoyColor;
    const std::unique_ptr<SdlPlatform> platform = detail::SdlPlatformTestAccess::inputOnly(config);
    const PixelSize opened = platform->windowSize();

    // The size waits for a renderer's frame; a window no renderer draws takes it at the next pump.
    platform->windowSize(PixelSize{480, 432});
    EXPECT_EQ(platform->windowSize(), opened);
    platform->pumpEvents();
    EXPECT_EQ(platform->windowSize(), (PixelSize{480, 432}));
}

}  // namespace
}  // namespace retropp
