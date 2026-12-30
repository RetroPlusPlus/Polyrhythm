// A construction of SdlPlatform that fails throws std::runtime_error carrying the step that failed and SDL's reason
// for it, read before the platform tears down what it made. Under SDL's dummy video driver the window is made and
// the GPU device's creation or the window's claim for it fails, so the case needs no display.

#include <gtest/gtest.h>

#include <SDL3/SDL.h>

#include <stdexcept>
#include <string>

#include "retropp/engine_config.h"
#include "retropp/sdl_platform.h"

namespace retropp {
namespace {

TEST(SdlPlatformFailure, TheReasonSurvivesTheTeardown) {
    SDL_SetHintWithPriority(SDL_HINT_VIDEO_DRIVER, "dummy", SDL_HINT_OVERRIDE);
    std::string message;
    bool        constructed = false;
    try {
        const SdlPlatform platform{EngineConfig{}};
        constructed = true;
    } catch (const std::runtime_error& error) {
        message = error.what();
    }
    SDL_ResetHint(SDL_HINT_VIDEO_DRIVER);
    if (constructed) GTEST_SKIP() << "the platform constructs under the dummy video driver here";

    const std::string::size_type colon = message.find(": ");
    ASSERT_NE(colon, std::string::npos) << message;
    EXPECT_GT(message.size(), colon + 2) << "no reason follows the step's name: \"" << message << "\"";
}

}  // namespace
}  // namespace retropp
