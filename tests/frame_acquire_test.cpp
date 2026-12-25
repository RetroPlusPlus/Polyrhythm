// The drawable taken at the top of the host's iteration. The frame-acquire channel (frame_acquire.h) calls what was
// published on the calling thread, and nothing on another thread or once cleared. On Metal, SdlPlatform's window
// keeps two drawables, and a frame whose drawable the renderer took through the channel draws into that one; a
// frame with none taken acquires its own at the blit. The two window cases need a GPU device claimed for a window
// on Metal; where there is none — no window can be claimed, the device is not Metal, or the display gives no
// drawable — each says so and skips.

#include <gtest/gtest.h>

#include <thread>

#include "retropp/frame_acquire.h"

#if defined(__APPLE__)
#include <SDL3/SDL.h>

#include <exception>
#include <memory>

#include "retropp/draw_state.h"
#include "retropp/engine_config.h"
#include "retropp/renderer.h"
#include "retropp/sdl_platform.h"
#endif

namespace retropp {
namespace {

void countAcquire(void* counter) { ++*static_cast<int*>(counter); }

TEST(FrameAcquire, APublishedAcquireRunsOnItsOwnThreadOnly) {
    int calls = 0;
    publishFrameAcquire(&countAcquire, &calls);
    acquireFrame();
    acquireFrame();
    EXPECT_EQ(calls, 2);

    std::thread other([] { acquireFrame(); });
    other.join();
    EXPECT_EQ(calls, 2) << "another thread's slot is its own";

    publishFrameAcquire(nullptr, nullptr);
    acquireFrame();
    EXPECT_EQ(calls, 2) << "a cleared slot calls nothing";
}

#if defined(__APPLE__)
// The full platform, or nothing where no window can be claimed for a GPU device.
std::unique_ptr<SdlPlatform> windowedPlatform() {
    try {
        return std::make_unique<SdlPlatform>(EngineConfig{});
    } catch (const std::exception&) {
        return nullptr;
    }
}

bool onMetal(const SdlPlatform& platform) {
    const char* const driver = SDL_GetGPUDeviceDriver(platform.device());
    return driver != nullptr && SDL_strcmp(driver, "metal") == 0;
}

TEST(FrameAcquire, AMetalWindowKeepsTwoDrawables) {
    const std::unique_ptr<SdlPlatform> platform = windowedPlatform();
    if (!platform) GTEST_SKIP() << "no GPU window here";
    if (!onMetal(*platform)) GTEST_SKIP() << "not a Metal device";
    EXPECT_EQ(detail::metalDrawableCount(platform->sdlWindow()), 2);
}

TEST(FrameAcquire, TheFrameDrawsIntoTheDrawableTakenAtItsTop) {
    const std::unique_ptr<SdlPlatform> platform = windowedPlatform();
    if (!platform) GTEST_SKIP() << "no GPU window here";
    if (!onMetal(*platform)) GTEST_SKIP() << "not a Metal device";
    const auto renderer = std::make_unique<Renderer>(platform->device(), platform->sdlWindow());
    const FrameDrawState frame{};

    acquireFrame();
    renderer->renderFrame(frame);
    if (renderer->renderStats().presentPasses == 0) GTEST_SKIP() << "the display gave no drawable here";
    EXPECT_EQ(renderer->renderStats().acquiredAhead, 1u);
    EXPECT_EQ(renderer->renderStats().presentPasses, 1u);

    renderer->renderFrame(frame);  // nothing taken ahead: the blit acquires its own
    EXPECT_EQ(renderer->renderStats().presentPasses, 2u);
    EXPECT_EQ(renderer->renderStats().acquiredAhead, 1u);
}
#else
TEST(FrameAcquire, AMetalWindowKeepsTwoDrawables) { GTEST_SKIP() << "Metal only"; }
TEST(FrameAcquire, TheFrameDrawsIntoTheDrawableTakenAtItsTop) { GTEST_SKIP() << "Metal only"; }
#endif

}  // namespace
}  // namespace retropp
