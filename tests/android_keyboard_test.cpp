// A keyboard on Android, and the device's keyboard.
//
// KeyboardAndroid pins that a keyboard attached to the device is a keyboard: SDL announces a device with no
// stick and no hat as no pad, so connectedGamepads() holds controllers alone, and the platform sets the hint
// that makes it so before SDL starts. On the emulator with a built-in keyboard the list holds nothing; on one
// without, the hint is what the case can see.
//
// TextInputAndroid pins that the device's keyboard rises while a tick declares text input for the keyboard's
// slot and goes on the first tick without the call. Android raises and lowers it in its own time — about a
// second on the emulator — so the case pumps until SDL reports the change.
//
// Each case makes a platform with its window and input alone and destroys it before the next. On the desktop
// both skip: the device's keyboard and SDL's Android joystick driver exist on Android alone.
#include <gtest/gtest.h>

#include <chrono>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include <SDL3/SDL.h>

#include "retropp/engine_config.h"
#include "retropp/sdl_platform.h"
#include "src/sdl_platform_testing.h"

namespace retropp {
namespace {

using namespace std::chrono_literals;

[[maybe_unused]] constexpr const char* kAndroidAlone =
    "The device's keyboard and SDL's Android joystick driver exist on Android alone.";

// Pumps every 50 ms for `span`, or until `done` holds; answers whether it held.
template <typename Done>
bool pumpUntil(SdlPlatform& platform, std::chrono::milliseconds span, Done done) {
    const auto until = std::chrono::steady_clock::now() + span;
    while (std::chrono::steady_clock::now() < until) {
        platform.pumpEvents();
        if (done()) return true;
        std::this_thread::sleep_for(50ms);
    }
    return false;
}

std::string names(const std::vector<GamepadInfo>& pads) {
    std::string out;
    for (const GamepadInfo& pad : pads) {
        const char* const name = SDL_GetJoystickNameForID(pad.id);
        out += " [" + std::string(name ? name : "unnamed") + "]";
    }
    return out;
}

TEST(KeyboardAndroid, TheBuiltInKeyboardIsNotAGamepad) {
#if !defined(__ANDROID__)
    GTEST_SKIP() << kAndroidAlone;
#endif
    std::unique_ptr<SdlPlatform> platform = detail::SdlPlatformTestAccess::inputOnly(EngineConfig{});
    const char* const            hint     = SDL_GetHint(SDL_HINT_TV_REMOTE_AS_JOYSTICK);
    EXPECT_STREQ(hint, "0");

    // SDL announces the devices it finds at SDL_Init and polls for more every three seconds; the first second
    // carries every announcement the start makes.
    pumpUntil(*platform, 1000ms, [] { return false; });
    const std::vector<GamepadInfo> pads = platform->connectedGamepads();
    EXPECT_TRUE(pads.empty()) << pads.size() << " pads:" << names(pads);
}

TEST(TextInputAndroid, TheDeviceKeyboardRisesWhileATickDeclaresText) {
#if !defined(__ANDROID__)
    GTEST_SKIP() << kAndroidAlone;
#endif
    std::unique_ptr<SdlPlatform> platform = detail::SdlPlatformTestAccess::inputOnly(EngineConfig{});
    SDL_Window* const            window   = platform->sdlWindow();
    ASSERT_FALSE(SDL_ScreenKeyboardShown(window)) << "the device's keyboard is up before any tick declares text";

    platform->textInput();
    platform->flushDeclarations();
    EXPECT_TRUE(pumpUntil(*platform, 5000ms, [&] { return SDL_ScreenKeyboardShown(window); }))
        << "the device's keyboard did not rise in 5 s";

    platform->flushDeclarations();  // a tick without the call
    EXPECT_TRUE(pumpUntil(*platform, 5000ms, [&] { return !SDL_ScreenKeyboardShown(window); }))
        << "the device's keyboard did not go in 5 s";
}

}  // namespace
}  // namespace retropp
