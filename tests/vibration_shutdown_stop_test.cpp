// The platform's stop at shutdown, watched through SDL's virtual gamepad: once a rumble has reached a pad,
// the destructor updates the pads after its stop and before SDL lets the pad go, so a pad driver that holds
// a stop back to keep to its write rate sends it on that update; a platform that never rumbled sends its
// stop and closes with no update after it.

#include <gtest/gtest.h>

#include <SDL3/SDL.h>

#include <algorithm>
#include <iterator>
#include <memory>
#include <vector>

#include "retropp/engine_config.h"
#include "retropp/sdl_platform.h"
#include "retropp/vibration.h"
#include "src/sdl_platform_testing.h"  // detail::SdlPlatformTestAccess — a platform with input and no GPU device

namespace retropp {
namespace {

// What the virtual pad was asked to do, in the order SDL asked it.
enum class PadCall { Rumble, Stop, Update, Detach };

std::vector<PadCall>& padCalls() {
    static std::vector<PadCall> calls;
    return calls;
}

bool SDLCALL padRumble(void*, Uint16 low, Uint16 high) {
    padCalls().push_back(low == 0 && high == 0 ? PadCall::Stop : PadCall::Rumble);
    return true;
}

void SDLCALL padUpdate(void*) {
    padCalls().push_back(PadCall::Update);
}

void SDLCALL padDetach(void*) {
    padCalls().push_back(PadCall::Detach);
}

// The virtual pad's slot. A real pad on the machine running the suite enters at slot 0, so it is never
// rumbled here, and only the virtual pad's own calls are recorded.
constexpr int kPadSlot = 2;

// A platform with its window and input alone, on SDL's dummy video driver, with one virtual gamepad open and
// routed to kPadSlot. Override priority, since the environment may name another video driver.
std::unique_ptr<SdlPlatform> platformWithVirtualPad() {
    SDL_SetHintWithPriority(SDL_HINT_VIDEO_DRIVER, "dummy", SDL_HINT_OVERRIDE);
    std::unique_ptr<SdlPlatform> platform = detail::SdlPlatformTestAccess::inputOnly(EngineConfig{});
    const SDL_VirtualJoystickDesc desc{
        .version  = sizeof(SDL_VirtualJoystickDesc),
        .type     = SDL_JOYSTICK_TYPE_GAMEPAD,
        .naxes    = SDL_GAMEPAD_AXIS_COUNT,
        .nbuttons = SDL_GAMEPAD_BUTTON_COUNT,
        .Update   = padUpdate,
        .Rumble   = padRumble,
        .Cleanup  = padDetach,
    };
    const SDL_JoystickID id = SDL_AttachVirtualJoystick(&desc);
    EXPECT_NE(id, 0u) << SDL_GetError();
    platform->pumpEvents();  // opens the pad its attach announced
    const std::vector<GamepadInfo> pads = platform->connectedGamepads();
    EXPECT_TRUE(std::any_of(pads.begin(), pads.end(), [id](const GamepadInfo& pad) { return pad.id == id; }));
    platform->assignGamepad(id, kPadSlot);
    return platform;
}

TEST(VibrationShutdownStop, APadThatRumbledIsUpdatedAfterTheStopBeforeItIsLetGo) {
    std::unique_ptr<SdlPlatform> platform = platformWithVirtualPad();
    padCalls().clear();
    platform->gamepad(kPadSlot).vibration(MotorLevels{.low = 200, .high = 60});
    platform->flushVibration();
    ASSERT_EQ(padCalls(), std::vector<PadCall>{PadCall::Rumble});

    padCalls().clear();
    platform.reset();
    const std::vector<PadCall>& calls = padCalls();
    const auto stop   = std::find(calls.begin(), calls.end(), PadCall::Stop);
    const auto detach = std::find(calls.begin(), calls.end(), PadCall::Detach);
    ASSERT_NE(stop, calls.end()) << "the destructor sent the pad no stop";
    ASSERT_NE(detach, calls.end()) << "SDL never let the pad go";
    ASSERT_LT(std::distance(calls.begin(), stop), std::distance(calls.begin(), detach));
    EXPECT_NE(std::find(stop, detach, PadCall::Update), detach)
        << "no update ran between the stop and the pad being let go, so a stop the driver held back is never sent";
}

TEST(VibrationShutdownStop, APadThatNeverRumbledIsLetGoWithNoUpdateAfterTheStop) {
    std::unique_ptr<SdlPlatform> platform = platformWithVirtualPad();
    padCalls().clear();
    platform.reset();
    const std::vector<PadCall>& calls = padCalls();
    EXPECT_NE(std::find(calls.begin(), calls.end(), PadCall::Detach), calls.end());
    EXPECT_EQ(std::find(calls.begin(), calls.end(), PadCall::Update), calls.end());
}

}  // namespace
}  // namespace retropp
