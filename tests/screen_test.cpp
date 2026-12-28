// The window on Android: the screen.
//
// ScreenAndroid pins what the Android platform answers when its window is the screen. The renderer draws the
// picture inside the screen's safe area — the screen less the system bars and the camera cutout — and publishes
// that rect, so the pointer maps into the picture through it; the fill is Fractional unless a game sets another,
// so the picture reaches the safe area's edges on the axis that binds; the usable display size is the safe area's; a
// window size asked for leaves the screen as it is; the window's position is the origin; the window is
// fullscreen from the start and a fullscreen set changes nothing; the system bars are the window's chrome, and
// hiding it grows the safe area into the room the bars leave; the screen turns as the device does whatever the
// picture's shape, the picture placed by the rule — centered on a wide safe area, at the top of a tall one. On the
// desktop the window is not the screen, and these cases skip.
//
// Android has one window. Each case makes its own platform and destroys it before the next, and leaves the
// system bars shown.
#include <gtest/gtest.h>

#include <chrono>
#include <memory>
#include <string>
#include <thread>

#include <SDL3/SDL.h>

#include "retropp/draw_state.h"
#include "retropp/engine_config.h"
#include "retropp/geometry.h"
#include "retropp/output_rect.h"
#include "retropp/renderer.h"
#include "retropp/sdl_platform.h"
#include "retropp/viewport.h"
#include "src/sdl_platform_testing.h"

namespace retropp {
namespace {

using namespace std::chrono_literals;

constexpr const char* kNotTheScreen =
    "On the desktop the window is not the screen: it has a size, a position and a frame of its own.";

constexpr ViewportResolution kPicture = ViewportResolution::GameBoyColor;  // 160×144, wider than tall

std::string describe(IntRect rect) {
    return std::to_string(rect.x) + "," + std::to_string(rect.y) + " " + std::to_string(rect.width) + "x" +
           std::to_string(rect.height);
}

// The window's safe area, in its pixels (a point is a pixel on Android).
IntRect safeArea(SDL_Window* window) {
    SDL_Rect rect{};
    if (!SDL_GetWindowSafeArea(window, &rect)) return IntRect{};
    return IntRect{.x = rect.x, .y = rect.y, .width = rect.w, .height = rect.h};
}

bool contains(IntRect outer, IntRect inner) {
    return inner.x >= outer.x && inner.y >= outer.y && inner.x + inner.width <= outer.x + outer.width &&
           inner.y + inner.height <= outer.y + outer.height;
}

// Where the picture belongs under a fill: the largest scale, or the largest whole multiple, that fits the safe
// area, placed in it by the rule.
IntRect pictureIn(IntRect safe, PixelSize picture, ScaleMode fill = ScaleMode::Fractional) {
    const PixelSize area{safe.width, safe.height};
    const IntRect   fit = fill == ScaleMode::Fractional ? fractionalScaleToFitRect(area, picture, PixelAspect::Square)
                                                      : integerScaleToFitRect(area, picture);
    const IntRect placed = placePicture(area, PixelSize{fit.width, fit.height}, PicturePlacement::Auto);
    return IntRect{.x = safe.x + placed.x, .y = safe.y + placed.y, .width = placed.width, .height = placed.height};
}

// Pumps every 10 ms, drawing a frame each time when a renderer is given, until `done` holds or 2 s have gone by.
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

// The window's size once the screen has settled: read after 2 s of pumps, so a shape the screen had before it
// settled is not read as the answer.
PixelSize settledSize(SdlPlatform& platform) {
    const auto until = std::chrono::steady_clock::now() + 2s;
    while (std::chrono::steady_clock::now() < until) {
        platform.pumpEvents();
        std::this_thread::sleep_for(10ms);
    }
    return platform.windowSize();
}

// The OS's insets handed to the window.
bool settled(SdlPlatform& platform) {
    const IntRect   safe = safeArea(platform.sdlWindow());
    const PixelSize size = platform.windowSize();
    return safe.width > 0 && (safe.width < size.width || safe.height < size.height);
}

// A full platform on the Game Boy Color picture, with a renderer drawing its window, settled on the screen.
class Screen {
public:
    Screen()
        : platform_(std::make_unique<SdlPlatform>(EngineConfig{.viewport = kPicture})),
          renderer_(std::make_unique<Renderer>(platform_->device(), platform_->sdlWindow(), kPicture)) {
        settled_ = pumpUntil(*platform_, renderer_.get(), [&] { return settled(*platform_); });
        frame();  // a frame drawn into the settled screen, the rect it published read by the next pump
    }
    ~Screen() {
        platform_->suppressNativeWindowChrome(false);
        renderer_.reset();
    }
    Screen(const Screen&)            = delete;
    Screen& operator=(const Screen&) = delete;

    [[nodiscard]] bool         isSettled() const { return settled_; }
    [[nodiscard]] SdlPlatform& platform() { return *platform_; }
    [[nodiscard]] Renderer&    renderer() { return *renderer_; }
    [[nodiscard]] IntRect      safe() const { return safeArea(platform_->sdlWindow()); }

    void frame() {
        renderer_->renderFrame(FrameDrawState{});
        platform_->pumpEvents();
    }

private:
    std::unique_ptr<SdlPlatform> platform_;
    std::unique_ptr<Renderer>    renderer_;
    bool                         settled_ = false;
};

// The pointer placed on a pixel of the window through SDL's own mouse, which the pump reads.
void pointAt(SdlPlatform& platform, int x, int y) {
    SDL_WarpMouseInWindow(platform.sdlWindow(), static_cast<float>(x), static_cast<float>(y));
    platform.pumpEvents();
}

TEST(ScreenAndroid, ThePictureLiesInsideTheSafeArea) {
#if !defined(__ANDROID__)
    GTEST_SKIP() << kNotTheScreen;
#endif
    Screen screen;
    const IntRect   safe = screen.safe();
    const PixelSize size = screen.platform().windowSize();
    ASSERT_TRUE(screen.isSettled()) << "the screen reports no insets: the safe area is " << describe(safe)
                                    << " in a window of " << size.width << "x" << size.height;

    const IntRect drawn = outputRect();
    EXPECT_TRUE(contains(safe, drawn)) << "the picture at " << describe(drawn) << ", the safe area " << describe(safe);
    EXPECT_EQ(drawn, pictureIn(safe, kPicture.size()))
        << "the picture at " << describe(drawn) << ", expected " << describe(pictureIn(safe, kPicture.size()));
    EXPECT_EQ(screen.renderer().scaleMode(), ScaleMode::Fractional) << "the fill of a game that sets none";
    EXPECT_TRUE(drawn.height == safe.height || drawn.width == safe.width)
        << "the picture at " << describe(drawn) << " reaches no edge of the safe area " << describe(safe);
}

TEST(ScreenAndroid, TheIntegerFillIsAWholeMultipleInsideTheSafeArea) {
#if !defined(__ANDROID__)
    GTEST_SKIP() << kNotTheScreen;
#endif
    Screen screen;
    ASSERT_TRUE(screen.isSettled());
    screen.renderer().scaleMode(ScaleMode::Integer);
    screen.frame();

    const IntRect safe  = screen.safe();
    const IntRect drawn = outputRect();
    EXPECT_TRUE(contains(safe, drawn)) << "the picture at " << describe(drawn) << ", the safe area " << describe(safe);
    EXPECT_EQ(drawn, pictureIn(safe, kPicture.size(), ScaleMode::Integer)) << "the picture at " << describe(drawn);
    EXPECT_EQ(drawn.width % kPicture.width, 0);
    EXPECT_EQ(drawn.height % kPicture.height, 0);
}

TEST(ScreenAndroid, TheUsableDisplaySizeIsTheSafeArea) {
#if !defined(__ANDROID__)
    GTEST_SKIP() << kNotTheScreen;
#endif
    Screen screen;
    ASSERT_TRUE(screen.isSettled());
    const IntRect   safe   = screen.safe();
    const PixelSize usable = screen.platform().usableDisplaySize();
    const PixelSize window = screen.platform().windowSize();
    EXPECT_EQ(usable, (PixelSize{safe.width, safe.height}));
    EXPECT_TRUE(usable.width < window.width || usable.height < window.height)
        << "usable " << usable.width << "x" << usable.height << " in a window of " << window.width << "x"
        << window.height;
}

TEST(ScreenAndroid, AWindowSizeAskedForLeavesTheScreen) {
#if !defined(__ANDROID__)
    GTEST_SKIP() << kNotTheScreen;
#endif
    const std::unique_ptr<SdlPlatform> platform =
        detail::SdlPlatformTestAccess::inputOnly(EngineConfig{.viewport = kPicture});
    const PixelSize before = settledSize(*platform);

    platform->window().size({100, 100});
    platform->pumpEvents();
    platform->pumpEvents();
    EXPECT_EQ(platform->windowSize(), before);
    EXPECT_EQ(platform->windowSize(), platform->drawableSize()) << "a point is a pixel on the screen";
}

TEST(ScreenAndroid, AWindowPositionIsTheOrigin) {
#if !defined(__ANDROID__)
    GTEST_SKIP() << kNotTheScreen;
#endif
    const std::unique_ptr<SdlPlatform> platform =
        detail::SdlPlatformTestAccess::inputOnly(EngineConfig{.viewport = kPicture});
    platform->window().position({40, 40});
    platform->pumpEvents();
    EXPECT_EQ(platform->window().position(), (Vec2i{0, 0}));
}

TEST(ScreenAndroid, HidingTheChromeHidesTheSystemBars) {
#if !defined(__ANDROID__)
    GTEST_SKIP() << kNotTheScreen;
#endif
    Screen screen;
    ASSERT_TRUE(screen.isSettled());
    const IntRect   shown = screen.safe();
    const PixelSize size  = screen.platform().windowSize();
    const IntRect   whole{.x = 0, .y = 0, .width = size.width, .height = size.height};

    screen.platform().suppressNativeWindowChrome(true);
    EXPECT_TRUE(pumpUntil(screen.platform(), &screen.renderer(), [&] { return screen.safe().height > shown.height; }))
        << "the safe area stayed " << describe(screen.safe()) << " with the chrome hidden";
    EXPECT_TRUE(screen.platform().suppressNativeWindowChrome());
    EXPECT_EQ(screen.safe(), whole) << "the safe area is " << describe(screen.safe()) << " with the chrome hidden";
    screen.frame();
    EXPECT_EQ(outputRect(), pictureIn(whole, kPicture.size())) << "the picture at " << describe(outputRect());

    screen.platform().suppressNativeWindowChrome(false);
    EXPECT_TRUE(pumpUntil(screen.platform(), &screen.renderer(), [&] { return screen.safe() == shown; }))
        << "the safe area is " << describe(screen.safe()) << " with the chrome shown, " << describe(shown) << " before";
    EXPECT_FALSE(screen.platform().suppressNativeWindowChrome());
}

// The emulator the suite runs on is taller than wide by nature, and with no orientation declared the window keeps
// the device's shape whatever the picture's; CanvasAndroid.ADeclaredLandscapeTurnsTheScreen turns it.
TEST(ScreenAndroid, TheScreenTurnsOnlyWhenTheGameDeclaresAnOrientation) {
#if !defined(__ANDROID__)
    GTEST_SKIP() << kNotTheScreen;
#endif
    {
        const std::unique_ptr<SdlPlatform> wide =
            detail::SdlPlatformTestAccess::inputOnly(EngineConfig{.viewport = kPicture});
        const PixelSize size = settledSize(*wide);
        EXPECT_GT(size.height, size.width)
            << "a picture wider than tall turned the window to " << size.width << "x" << size.height;
    }
    const std::unique_ptr<SdlPlatform> tall =
        detail::SdlPlatformTestAccess::inputOnly(EngineConfig{.viewport = ViewportResolution{144, 160}});
    const PixelSize size = settledSize(*tall);
    EXPECT_GT(size.height, size.width)
        << "a picture taller than wide left the window at " << size.width << "x" << size.height;
}

TEST(ScreenAndroid, TheWindowIsAlwaysFullscreen) {
#if !defined(__ANDROID__)
    GTEST_SKIP() << kNotTheScreen;
#endif
    const std::unique_ptr<SdlPlatform> platform =
        detail::SdlPlatformTestAccess::inputOnly(EngineConfig{.viewport = kPicture});
    const PixelSize before = settledSize(*platform);
    EXPECT_TRUE(platform->fullscreen()) << "before any call";

    platform->window().fullscreen(false);
    platform->pumpEvents();
    platform->pumpEvents();
    EXPECT_TRUE(platform->fullscreen()) << "after a set to false";
    EXPECT_EQ(platform->windowSize(), before);

    platform->window().fullscreen(true);
    platform->pumpEvents();
    platform->pumpEvents();
    EXPECT_TRUE(platform->fullscreen()) << "after a set to true";
    EXPECT_EQ(platform->windowSize(), before);
}

TEST(ScreenAndroid, ThePointerMapsThroughTheRectInsideTheSafeArea) {
#if !defined(__ANDROID__)
    GTEST_SKIP() << kNotTheScreen;
#endif
    Screen screen;
    ASSERT_TRUE(screen.isSettled());
    const IntRect picture = pictureIn(screen.safe(), kPicture.size());

    pointAt(screen.platform(), picture.x, picture.y);
    const AnalogInput& at = screen.platform().input().players[0].analog;
    EXPECT_EQ(at.cursor, (Vec2i{0, 0})) << "the picture's first pixel is at " << describe(picture);
    EXPECT_TRUE(at.cursorOnScreen);

    pointAt(screen.platform(), picture.x + picture.width - 1, picture.y + picture.height - 1);
    EXPECT_EQ(at.cursor, (Vec2i{kPicture.width - 1, kPicture.height - 1})) << "the picture's last pixel";
    EXPECT_TRUE(at.cursorOnScreen);

    // The pixel beside the picture on the side the safe area insets: above it, or left of it.
    const bool above = picture.y > 0;
    pointAt(screen.platform(), above ? picture.x : picture.x - 1, above ? picture.y - 1 : picture.y);
    EXPECT_FALSE(screen.platform().input().players[0].analog.cursorOnScreen)
        << "a pointer " << (above ? "above" : "left of") << " the picture at " << describe(picture)
        << " is on it";
}

}  // namespace
}  // namespace retropp
