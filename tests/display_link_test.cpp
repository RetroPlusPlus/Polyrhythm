// SdlPlatform's refresh from the display: on a machine whose window has a display link (macOS 14 and later,
// with a display behind the window), each refresh comes from the display, later than the one before it, with a
// frame time that is exactly the distance between them and a display time still ahead of the host when the wait
// returns; over a run the refreshes come at the display's rate. Where no display drives a link — a headless
// runner, or a platform that paces by timer — the case says so and skips.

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
    constexpr int kRefreshes = 60;

    const std::unique_ptr<SdlPlatform> platform = detail::SdlPlatformTestAccess::inputOnly(EngineConfig{});

    bool fromDisplay = false;
    for (int i = 0; i < 3; ++i) fromDisplay = platform->waitForRefresh().fromDisplay || fromDisplay;
    if (!fromDisplay) GTEST_SKIP() << "no display drives a link here";

    const std::chrono::nanoseconds period   = platform->displayRefreshPeriod();
    std::chrono::nanoseconds       first    = std::chrono::nanoseconds::min();
    std::chrono::nanoseconds       previous = std::chrono::nanoseconds::min();
    for (int i = 0; i < kRefreshes; ++i) {
        const Refresh                  refresh = platform->waitForRefresh();
        const std::chrono::nanoseconds now     = platform->nowMonotonic();
        EXPECT_TRUE(refresh.fromDisplay) << "refresh " << i;
        EXPECT_GT(refresh.displayAt, previous) << "refresh " << i;
        if (i > 0) EXPECT_EQ(refresh.frameTime, refresh.displayAt - previous) << "refresh " << i;
        EXPECT_GE(refresh.displayAt, now) << "refresh " << i;
        if (i == 0) first = refresh.displayAt;
        previous = refresh.displayAt;
    }

    // The display shows no two frames closer than its period, so the run spans at least kRefreshes − 1 periods; the
    // twentieth covers the mode's whole-number rate against the display's real period.
    EXPECT_GE(previous - first, period * (kRefreshes - 1) * 19 / 20);
}

}  // namespace
}  // namespace retropp
