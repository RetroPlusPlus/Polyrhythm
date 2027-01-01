// The window's built-in icons by name: Window::icon's name form over the seam, and SdlPlatform's realization.
//
// NamedIcon drives the name form of the Window pair and its aggregate form over MockPlatform, which records every seam
// call, then an SdlPlatform with its window and input alone. The test program declares two built-in icons, night and
// dawn (tests/fixtures/icon/), which the build bakes into it at 256 pixels on macOS, Windows and Linux. Under SDL's
// dummy video driver, which shows no icon, a name that comes with a picture and a name the program does not declare
// throw; under the machine's own driver a named icon is shown and the empty icon puts the program's own back. A driver
// that shows no window icon (the offscreen driver of a machine with no display) and a Wayland compositor without the
// toplevel-icon protocol refuse both; the two window checks skip there, naming the driver and SDL's reason. On Android
// the names are the test program's launcher aliases, and the launcher's icon is switched to night and back to the
// program's own, the package manager's reading and a new platform's reading at startup both checked. On iOS the names
// are the keys of the test program's CFBundleAlternateIcons, and the home screen's icon is switched the same way; iOS
// shows its alert at each change and reports it done once OK is tapped, and the case waits a minute for each.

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
#if defined(SDL_PLATFORM_ANDROID)
#include "src/android_icon.h"  // detail::androidShownIcon — the alias the package manager has enabled
#endif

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

// The message of the std::invalid_argument `set` throws; a failure when it throws nothing.
template <typename Set>
std::string refusal(Set set) {
    try {
        set();
    } catch (const std::invalid_argument& error) {
        return error.what();
    }
    ADD_FAILURE() << "the icon was accepted";
    return "";
}

// The colors of the test program's icons (tests/fixtures/icon/make_icon.py).
[[maybe_unused]] constexpr Rgba8 kNavy{.r = 0x1E, .g = 0x2A, .b = 0x44, .a = 0xFF};
[[maybe_unused]] constexpr Rgba8 kGold{.r = 0xF2, .g = 0xB1, .b = 0x34, .a = 0xFF};
[[maybe_unused]] constexpr Rgba8 kWhite{.r = 0xFF, .g = 0xFF, .b = 0xFF, .a = 0xFF};

TEST(NamedIcon, TheSetterReachesTheSeamOnce) {
    MockPlatform platform{1};
    const Icon   night{.name = "night"};
    const Icon   a = picture(0);

    platform.window().icon("night");
    EXPECT_EQ(platform.windowIcon(), night);
    EXPECT_EQ(platform.window().icon(), night);
    ASSERT_EQ(platform.windowIconCalls().size(), 1u);

    platform.window().icon("night");                // the name set last: no seam call
    platform.window().icon(Icon{.name = "night"});  // that name written out as an icon: no seam call
    EXPECT_EQ(platform.windowIconCalls().size(), 1u);

    platform.window().icon(a);
    platform.window().icon("night");  // the picture set between them: the name reaches the seam
    EXPECT_EQ(platform.windowIconCalls(), (std::vector<Icon>{night, a, night}));
    EXPECT_EQ(platform.window().icon(), night);
}

TEST(NamedIcon, TheAggregateFormAppliesTheName) {
    MockPlatform platform{1};
    const Icon   dawn{.name = "dawn"};

    platform.window(WindowState{.icon = dawn});
    EXPECT_EQ(platform.windowIcon(), dawn);
    ASSERT_EQ(platform.windowIconCalls().size(), 1u);

    platform.window(WindowState{.size = PixelSize{320, 288}});  // no icon in it: the icon is untouched
    EXPECT_EQ(platform.windowIcon(), dawn);
    EXPECT_EQ(platform.windowIconCalls().size(), 1u);
}

TEST(NamedIcon, ANameWithAPictureIsRefused) {
    const std::unique_ptr<SdlPlatform> platform = dummyPlatform();
    const Icon before = platform->window().icon();  // on a phone, the icon the system kept from the last run
    const Icon both{.name = "night", .width = 1, .height = 1, .pixels = {Rgba8{.r = 1, .g = 2, .b = 3, .a = 255}}};

    const std::string message = refusal([&] { platform->window().icon(both); });
    EXPECT_NE(message.find("night"), std::string::npos) << message;
    EXPECT_NE(message.find("1 x 1"), std::string::npos) << message;
    EXPECT_EQ(platform->window().icon(), before);
}

TEST(NamedIcon, AnUndeclaredNameIsRefused) {
    const std::unique_ptr<SdlPlatform> platform = dummyPlatform();
    const Icon before = platform->window().icon();  // on a phone, the icon the system kept from the last run

    const std::string message = refusal([&] { platform->window().icon("nope"); });
    EXPECT_NE(message.find("\"nope\""), std::string::npos) << message;
#if defined(SDL_PLATFORM_IOS)
    EXPECT_NE(message.find("dawn, night"), std::string::npos) << message;  // the plist's keys, in alphabetical order
#else
    EXPECT_NE(message.find("night, dawn"), std::string::npos) << message;
#endif
    EXPECT_EQ(platform->window().icon(), before);
}

#if defined(SDL_PLATFORM_IOS)
// Whether the platform's icon reads `icon` within a minute. iOS shows its alert for each change and reports the change
// done once the alert is dismissed, so someone taps OK on each; a change asked while the app is not active — before it
// first is, or while an alert shows — is made once it is. The main run loop turns between the reads, so both happen.
::testing::AssertionResult readsWithinAMinute(SdlPlatform& platform, const Icon& icon) {
    const Uint64 until = SDL_GetTicks() + 60000;
    while (platform.window().icon() != icon) {
        if (SDL_GetTicks() >= until) {
            return ::testing::AssertionFailure() << "the home screen shows \"" << platform.window().icon().name
                                                 << "\" a minute on; iOS reports a change done once OK is tapped on "
                                                    "its alert";
        }
        SDL_PumpEvents();
        SDL_Delay(10);
    }
    return ::testing::AssertionSuccess();
}
#endif

TEST(NamedIcon, ANamedIconIsShown) {
#if defined(SDL_PLATFORM_IOS)
    if (!detail::supportsAlternateIcons()) GTEST_SKIP() << "the system does not allow this app to change its icon";
    {
        // The program's own icon first, so a run after one that stopped midway starts from it.
        const std::unique_ptr<SdlPlatform> platform = machinePlatform();
        platform->window().icon(Icon{});
        ASSERT_TRUE(readsWithinAMinute(*platform, Icon{}));

        platform->window().icon("night");
        EXPECT_TRUE(readsWithinAMinute(*platform, Icon{.name = "night"}));
    }
    // iOS keeps the icon, so the next platform reads it from the start.
    const std::unique_ptr<SdlPlatform> next = machinePlatform();
    EXPECT_EQ(next->window().icon(), (Icon{.name = "night"}));

    next->window().icon(Icon{});
    EXPECT_TRUE(readsWithinAMinute(*next, Icon{}));
#elif defined(SDL_PLATFORM_ANDROID)
    {
        // The program's own icon first, so a run after one that stopped midway starts from it.
        const std::unique_ptr<SdlPlatform> platform = machinePlatform();
        platform->window().icon(Icon{});
        ASSERT_EQ(platform->window().icon(), Icon{});
        ASSERT_EQ(detail::androidShownIcon(), "");

        platform->window().icon("night");
        EXPECT_EQ(platform->window().icon(), (Icon{.name = "night"}));
        EXPECT_EQ(detail::androidShownIcon(), "night") << "the package manager has night's alias enabled";
    }
    // Android keeps the icon, so the next platform — Android has one window, so the first is gone — reads it at
    // startup.
    const std::unique_ptr<SdlPlatform> next = machinePlatform();
    EXPECT_EQ(next->window().icon(), (Icon{.name = "night"}));

    next->window().icon(Icon{});
    EXPECT_EQ(next->window().icon(), Icon{});
    EXPECT_EQ(detail::androidShownIcon(), "") << "the package manager has the program's own alias enabled";
#else
    const std::unique_ptr<SdlPlatform> platform = machinePlatform();
    const Icon                         before   = platform->window().icon();

    platform->window().icon("night");
    if (platform->window().icon() == before && refusalIsTheSystems()) {
        GTEST_SKIP() << "the " << videoDriver() << " video driver refuses a window icon: " << SDL_GetError();
    }
    EXPECT_EQ(platform->window().icon(), (Icon{.name = "night"}));
    platform->window().icon(Icon{});  // the program's own icon back, for the cases that follow
#endif
}

TEST(NamedIcon, TheEmptyIconIsThePrimaryAgain) {
#if defined(SDL_PLATFORM_ANDROID) || defined(SDL_PLATFORM_IOS)
    GTEST_SKIP() << "on Android and iOS NamedIcon.ANamedIconIsShown puts the program's own icon back and reads it";
#else
    const std::unique_ptr<SdlPlatform> platform = machinePlatform();

    platform->window().icon("dawn");
    if (platform->window().icon() != Icon{.name = "dawn"} && refusalIsTheSystems()) {
        GTEST_SKIP() << "the " << videoDriver() << " video driver refuses a window icon: " << SDL_GetError();
    }
    ASSERT_EQ(platform->window().icon(), (Icon{.name = "dawn"}));

    platform->window().icon(Icon{});
#if defined(SDL_PLATFORM_MACOS)
    EXPECT_EQ(platform->window().icon(), Icon{}) << "the Dock shows the application's own icon";
#else
    // The declared icon's rendition, as the window shows it from the first frame.
    const Icon declared = iconFrom(loadPngFromMemory(detail::programIconPng()));
    EXPECT_EQ(platform->window().icon(), declared);
    EXPECT_TRUE(platform->window().icon().name.empty());
#endif
#endif
}

TEST(NamedIcon, TheBakedAlternatesAreTheDeclaredOnes) {
#if defined(SDL_PLATFORM_ANDROID) || defined(SDL_PLATFORM_IOS)
    GTEST_SKIP() << "the build bakes no icon into a program on Android and iOS";
#else
    const std::span<const detail::AlternateIcon> icons = detail::alternateIconNames();
    ASSERT_EQ(icons.size(), 2u) << "the test program declares night and dawn";
    EXPECT_STREQ(icons[0].name, "night");
    EXPECT_STREQ(icons[1].name, "dawn");

    // Each rendition's 32 × 32 cells are 8 × 8 pixels of it: night's gold border and navy diamond, dawn's gold border
    // and white diamond.
    const auto at = [](const Icon& icon, int x, int y) { return icon.pixels[static_cast<std::size_t>(y * 256 + x)]; };
    const Icon night = iconFrom(loadPngFromMemory(detail::alternateIconPng("night")));
    ASSERT_EQ(night.width, 256);
    ASSERT_EQ(night.height, 256);
    EXPECT_EQ(at(night, 0, 0), kGold);
    EXPECT_EQ(at(night, 128, 128), kNavy);

    const Icon dawn = iconFrom(loadPngFromMemory(detail::alternateIconPng("dawn")));
    ASSERT_EQ(dawn.width, 256);
    ASSERT_EQ(dawn.height, 256);
    EXPECT_EQ(at(dawn, 0, 0), kGold);
    EXPECT_EQ(at(dawn, 128, 128), kWhite);

    EXPECT_TRUE(detail::alternateIconPng("nope").empty());
#endif
}

}  // namespace
}  // namespace retropp
