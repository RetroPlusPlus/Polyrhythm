// The window's icon: Window::icon and WindowState::icon over the seam, and SdlPlatform's realization.
//
// Icon pins iconFrom over decoded images built in the case and the empty icon. WindowIcon drives the Window pair and
// its aggregate form over MockPlatform, which records every seam call, then an SdlPlatform with its window and input
// alone: under SDL's dummy video driver, which shows no icon, a malformed icon throws and a refused picture leaves the
// read unchanged; on Linux and Windows the build bakes the test program's declared icon (tests/fixtures/icon/) into
// it at 256 pixels; under the machine's own driver that icon is on the window from the first frame on Linux and
// Windows, and a picture handed over is shown. A driver that shows no window icon (the offscreen driver of a machine
// with no display) and a Wayland compositor without the toplevel-icon protocol refuse both; the two window checks skip
// there, naming the driver and SDL's reason.

#include <gtest/gtest.h>

#include <SDL3/SDL.h>

#include <cstdint>
#include <memory>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

#include "retropp/engine_config.h"
#include "retropp/icon.h"
#include "retropp/image.h"
#include "retropp/palette.h"
#include "retropp/sdl_platform.h"
#include "retropp/window.h"
#include "src/sdl_platform_testing.h"  // detail::SdlPlatformTestAccess — a platform with its window and no GPU device

#include "mock_platform.h"

namespace retropp {
namespace {

using test::MockPlatform;

// A 32 × 32 picture whose every pixel tells its place apart, shifted by `seed` so two pictures differ everywhere.
Icon picture(std::uint8_t seed) {
    Icon icon{.width = 32, .height = 32, .pixels = {}};
    for (int y = 0; y < 32; ++y) {
        for (int x = 0; x < 32; ++x) {
            icon.pixels.push_back(Rgba8{.r = static_cast<std::uint8_t>(x * 8 + seed),
                                        .g = static_cast<std::uint8_t>(y * 8 + seed),
                                        .b = static_cast<std::uint8_t>((x + 2 * y) * 3 + seed),
                                        .a = 255});
        }
    }
    return icon;
}

// A platform with its window and input alone, on SDL's dummy video driver, which has no window icon. Override
// priority, since the environment may name another driver.
std::unique_ptr<SdlPlatform> dummyPlatform() {
    SDL_SetHintWithPriority(SDL_HINT_VIDEO_DRIVER, "dummy", SDL_HINT_OVERRIDE);
    std::unique_ptr<SdlPlatform> platform = detail::SdlPlatformTestAccess::inputOnly(EngineConfig{});
    SDL_ResetHint(SDL_HINT_VIDEO_DRIVER);
    return platform;
}

// A platform with its window and input alone, on the machine's own video driver.
[[maybe_unused]] std::unique_ptr<SdlPlatform> machinePlatform() {
    SDL_ResetHint(SDL_HINT_VIDEO_DRIVER);
    return detail::SdlPlatformTestAccess::inputOnly(EngineConfig{});
}

[[maybe_unused]] std::string videoDriver() {
    const char* const name = SDL_GetCurrentVideoDriver();
    return name != nullptr ? name : "";
}

// Whether a refused window icon is the system's own answer: true on every driver but the Windows, X11 and Cocoa ones,
// which set the window's icon whenever they are asked — a driver with no window icon (offscreen, dummy, kmsdrm) and a
// Wayland compositor without the toplevel-icon protocol refuse it.
[[maybe_unused]] bool refusalIsTheSystems() {
    const std::string driver = videoDriver();
    return driver != "windows" && driver != "x11" && driver != "cocoa";
}

// ── Icon ──────────────────────────────────────────────────────────────────────────

TEST(Icon, ARgbaImageTakesEachChannelsHighByte) {
    const LoadedImage image{.kind    = ImageColorKind::Rgba,
                            .width   = 2,
                            .height  = 2,
                            .indices = {},
                            .palette = {},
                            .pixels  = {Rgba16{.r = 0x1234, .g = 0x56FF, .b = 0x9A00, .a = 0xFE01},
                                        Rgba16{.r = 0x0080, .g = 0xFF7F, .b = 0x4321, .a = 0xFFFF},
                                        Rgba16{.r = 0xA5A5, .g = 0x0000, .b = 0x7E7E, .a = 0x8001},
                                        Rgba16{.r = 0x0102, .g = 0x0304, .b = 0x0506, .a = 0x0708}}};
    const Icon icon = iconFrom(image);
    EXPECT_EQ(icon.width, 2);
    EXPECT_EQ(icon.height, 2);
    const std::vector<Rgba8> expected{Rgba8{.r = 0x12, .g = 0x56, .b = 0x9A, .a = 0xFE},
                                      Rgba8{.r = 0x00, .g = 0xFF, .b = 0x43, .a = 0xFF},
                                      Rgba8{.r = 0xA5, .g = 0x00, .b = 0x7E, .a = 0x80},
                                      Rgba8{.r = 0x01, .g = 0x03, .b = 0x05, .a = 0x07}};
    EXPECT_EQ(icon.pixels, expected);
}

TEST(Icon, AnIndexedImageLooksItsPaletteUp) {
    const Rgba8       red{.r = 0xFF, .g = 0x10, .b = 0x20, .a = 0xFF};
    const Rgba8       green{.r = 0x30, .g = 0xEE, .b = 0x40, .a = 0x80};
    const Rgba8       clear{.r = 0x00, .g = 0x00, .b = 0x00, .a = 0x00};
    const LoadedImage image{.kind    = ImageColorKind::Indexed,
                            .width   = 3,
                            .height  = 2,
                            .indices = {2, 0, 1, 1, 2, 0},
                            .palette = {red, green, clear},
                            .pixels  = {}};
    const Icon icon = iconFrom(image);
    EXPECT_EQ(icon.width, 3);
    EXPECT_EQ(icon.height, 2);
    EXPECT_EQ(icon.pixels, (std::vector<Rgba8>{clear, red, green, green, clear, red}));
}

TEST(Icon, AGrayscaleImageIsItsGrayLevel) {
    const LoadedImage image{.kind    = ImageColorKind::Indexed,
                            .width   = 2,
                            .height  = 1,
                            .indices = {77, 200},
                            .palette = {},
                            .pixels  = {}};
    const Icon icon = iconFrom(image);
    EXPECT_EQ(icon.pixels, (std::vector<Rgba8>{Rgba8{.r = 77, .g = 77, .b = 77, .a = 255},
                                               Rgba8{.r = 200, .g = 200, .b = 200, .a = 255}}));
}

TEST(Icon, AnIndexPastThePaletteIsRefused) {
    const LoadedImage image{.kind    = ImageColorKind::Indexed,
                            .width   = 2,
                            .height  = 1,
                            .indices = {1, 3},
                            .palette = {Rgba8{}, Rgba8{}, Rgba8{}},
                            .pixels  = {}};
    EXPECT_THROW(static_cast<void>(iconFrom(image)), std::invalid_argument);
}

TEST(Icon, AnEmptyIconIsTheProgramsOwn) {
    const Icon empty{};
    EXPECT_EQ(empty, Icon{});
    EXPECT_EQ(empty.width, 0);
    EXPECT_EQ(empty.height, 0);
    EXPECT_TRUE(empty.pixels.empty());
    EXPECT_NE(empty, picture(0));
}

// ── WindowIcon ────────────────────────────────────────────────────────────────────

TEST(WindowIcon, TheSetterReachesTheSeamOnce) {
    MockPlatform platform{1};
    const Icon   a = picture(0);
    const Icon   b = picture(1);

    platform.window().icon(a);
    EXPECT_EQ(platform.windowIcon(), a);
    EXPECT_EQ(platform.window().icon(), a);
    ASSERT_EQ(platform.windowIconCalls().size(), 1u);

    platform.window().icon(a);  // the value set last: no seam call
    EXPECT_EQ(platform.windowIconCalls().size(), 1u);

    platform.window().icon(b);
    platform.window().icon(Icon{});
    EXPECT_EQ(platform.windowIconCalls(), (std::vector<Icon>{a, b, Icon{}}));
    EXPECT_EQ(platform.window().icon(), Icon{});
}

TEST(WindowIcon, TheAggregateFormAppliesTheIcon) {
    MockPlatform platform{1};
    const Icon   a = picture(0);

    platform.window(WindowState{.icon = a});
    EXPECT_EQ(platform.windowIcon(), a);
    ASSERT_EQ(platform.windowIconCalls().size(), 1u);

    platform.window(WindowState{.size = PixelSize{320, 288}});  // no icon in it: the icon is untouched
    EXPECT_EQ(platform.windowIcon(), a);
    EXPECT_EQ(platform.windowIconCalls().size(), 1u);
}

TEST(WindowIcon, AMalformedIconIsRefused) {
    const std::unique_ptr<SdlPlatform> platform = dummyPlatform();
    const Icon                         shortOfPixels{.width = 2, .height = 2, .pixels = std::vector<Rgba8>(3)};
    const Icon                         noWidth{.width = 0, .height = 1, .pixels = std::vector<Rgba8>(1)};

    EXPECT_THROW(platform->window().icon(shortOfPixels), std::invalid_argument);
    EXPECT_THROW(platform->window().icon(shortOfPixels), std::invalid_argument);  // the same icon throws on every call
    EXPECT_THROW(platform->window().icon(noWidth), std::invalid_argument);
    EXPECT_EQ(platform->window().icon(), Icon{});
}

TEST(WindowIcon, ARefusedSetLeavesTheShownIconUnchanged) {
    const std::unique_ptr<SdlPlatform> platform = dummyPlatform();
    ASSERT_EQ(platform->window().icon(), Icon{});  // the dummy driver shows no icon, the declared one included

    platform->window().icon(picture(0));
    EXPECT_EQ(platform->window().icon(), Icon{});
}

TEST(WindowIcon, TheDeclaredIconIsShownFromTheFirstFrame) {
#if defined(SDL_PLATFORM_ANDROID) || defined(SDL_PLATFORM_IOS)
    GTEST_SKIP() << "the window has no icon here: the program's icon is the launcher's and the home screen's";
#else
    const std::span<const std::uint8_t> png = detail::programIconPng();
#if defined(SDL_PLATFORM_MACOS)
    EXPECT_TRUE(png.empty()) << "the build bakes the declared icon on Linux and Windows";
    const std::unique_ptr<SdlPlatform> platform = machinePlatform();
    EXPECT_EQ(platform->window().icon(), Icon{}) << "the Dock shows the application's own icon";
#else
    // The baked rendition: the fixture's 32 × 32 cells are 8 × 8 pixels of it — the navy border, the gold diamond at
    // the center, the clear ground between them.
    ASSERT_FALSE(png.empty()) << "the test program declares an icon, and the build bakes it here";
    const Icon declared = iconFrom(loadPngFromMemory(png));
    ASSERT_EQ(declared.width, 256);
    ASSERT_EQ(declared.height, 256);
    const auto at = [&](int x, int y) { return declared.pixels[static_cast<std::size_t>(y * 256 + x)]; };
    EXPECT_EQ(at(0, 0), (Rgba8{.r = 0x1E, .g = 0x2A, .b = 0x44, .a = 0xFF}));
    EXPECT_EQ(at(128, 128), (Rgba8{.r = 0xF2, .g = 0xB1, .b = 0x34, .a = 0xFF}));
    EXPECT_EQ(at(16, 16), (Rgba8{.r = 0x00, .g = 0x00, .b = 0x00, .a = 0x00}));

    // The window shows it from construction on. Nothing on the window means the system refused it, or the startup
    // set never ran: handing the window the same picture tells them apart.
    const std::unique_ptr<SdlPlatform> platform = machinePlatform();
    if (platform->window().icon() == Icon{}) {
        platform->window().icon(declared);
        if (platform->window().icon() == Icon{} && refusalIsTheSystems()) {
            GTEST_SKIP() << "the " << videoDriver() << " video driver refuses a window icon: " << SDL_GetError();
        }
        FAIL() << "the window was not showing the declared icon after construction (the " << videoDriver()
               << " video driver)";
    }
    EXPECT_EQ(platform->window().icon(), declared);
#endif
#endif
}

TEST(WindowIcon, APictureHandedOverIsShown) {
#if defined(SDL_PLATFORM_ANDROID) || defined(SDL_PLATFORM_IOS)
    GTEST_SKIP() << "the window has no icon here: the program's icon is the launcher's and the home screen's";
#else
    const std::unique_ptr<SdlPlatform> platform = machinePlatform();
    const Icon                         before   = platform->window().icon();
    const Icon                         a        = picture(0);

    platform->window().icon(a);
    if (platform->window().icon() == before && refusalIsTheSystems()) {
        GTEST_SKIP() << "the " << videoDriver() << " video driver refuses a window icon: " << SDL_GetError();
    }
    EXPECT_EQ(platform->window().icon(), a);
    platform->window().icon(Icon{});  // the program's own icon back, for the cases that follow
#endif
}

}  // namespace
}  // namespace retropp
