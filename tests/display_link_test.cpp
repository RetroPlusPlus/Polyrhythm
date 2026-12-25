// SdlPlatform's refresh from the display: on a machine whose window has a display link (macOS 14 and later,
// with a display behind the window), each refresh comes from the display, at least about one of the display's
// periods after the one before it — more when the process was too late for a refresh — with a frame time that
// is exactly that span, and the frame it announces reaches the screen after the wait returns, within two
// periods. Where no display drives a link — a headless runner, or a platform that paces by timer — the case
// says so and skips.

#include <gtest/gtest.h>

#include <chrono>
#include <memory>

#include "retropp/engine_config.h"
#include "retropp/platform.h"
#include "retropp/sdl_platform.h"
#include "src/sdl_platform_testing.h"  // detail::SdlPlatformTestAccess — a platform with input and no GPU device

namespace retropp {
namespace {

TEST(DisplayLink, RefreshesComeFromTheDisplayAtItsPeriod) {
    const std::unique_ptr<SdlPlatform> platform = detail::SdlPlatformTestAccess::inputOnly(EngineConfig{});

    bool fromDisplay = false;
    for (int i = 0; i < 3; ++i) fromDisplay = platform->waitForRefresh().fromDisplay || fromDisplay;
    if (!fromDisplay) GTEST_SKIP() << "no display drives a link here";

    const std::chrono::nanoseconds period = platform->displayRefreshPeriod();
    std::chrono::nanoseconds       previous = std::chrono::nanoseconds::min();
    for (int i = 0; i < 20; ++i) {
        const Refresh                  refresh = platform->waitForRefresh();
        const std::chrono::nanoseconds ahead   = refresh.displayAt - platform->nowMonotonic();
        EXPECT_TRUE(refresh.fromDisplay) << "refresh " << i;
        EXPECT_GT(refresh.displayAt, previous) << "refresh " << i;
        EXPECT_GE(refresh.frameTime, period * 9 / 10) << "refresh " << i;
        if (i > 0) EXPECT_EQ(refresh.frameTime, refresh.displayAt - previous) << "refresh " << i;
        EXPECT_GE(ahead, std::chrono::nanoseconds::zero()) << "refresh " << i;
        EXPECT_LE(ahead, period * 2) << "refresh " << i;
        previous = refresh.displayAt;
    }
}

}  // namespace
}  // namespace retropp
