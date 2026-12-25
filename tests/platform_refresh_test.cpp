// Platform::waitForRefresh()'s own body, the timer realization a platform with no display signal paces by:
// it sleeps to a deadline spaced by the refresh period and places each frame at its wake.

#include <gtest/gtest.h>

#include <chrono>

#include "retropp/platform.h"

#include "mock_platform.h"

namespace retropp {
namespace {

using std::chrono::milliseconds;
using test::MockPlatform;

// A 10 ms refresh from t = 0. The first call anchors the deadline and sleeps nothing; a call 3 ms into the
// period sleeps the remaining 7 and wakes on the deadline; a call straight after sleeps a whole period. Every
// frame covers the time since the refresh before it. With a zero period the platform free-runs: no sleep,
// and the frame covers the 3 ms that went by since the last wake — the world at the wake, not at the period.
TEST(PlatformRefresh, TheDefaultRefreshIsTimerPacedAtTheWake) {
    MockPlatform platform{1};
    platform.setRefreshPeriod(milliseconds{10});
    platform.setNow(milliseconds{0});

    const Refresh first = platform.waitForRefresh();
    EXPECT_FALSE(first.fromDisplay);
    EXPECT_EQ(first.frameTime, milliseconds{0});
    EXPECT_EQ(platform.sleepCount(), 1);
    EXPECT_EQ(platform.totalSlept(), milliseconds{0});

    platform.advanceNow(milliseconds{3});
    const Refresh second = platform.waitForRefresh();
    EXPECT_EQ(platform.lastSleep(), milliseconds{7});
    EXPECT_EQ(second.displayAt, milliseconds{10});
    EXPECT_EQ(second.frameTime, milliseconds{10});

    const Refresh third = platform.waitForRefresh();
    EXPECT_EQ(platform.lastSleep(), milliseconds{10});
    EXPECT_EQ(third.displayAt, milliseconds{20});
    EXPECT_EQ(third.frameTime, milliseconds{10});
    EXPECT_EQ(platform.totalSlept(), milliseconds{17});

    platform.setRefreshPeriod(std::chrono::nanoseconds::zero());
    platform.advanceNow(milliseconds{3});
    const Refresh fourth = platform.waitForRefresh();
    EXPECT_EQ(platform.totalSlept(), milliseconds{17});
    EXPECT_EQ(fourth.displayAt, milliseconds{23});
    EXPECT_EQ(fourth.frameTime, milliseconds{3});
    EXPECT_FALSE(fourth.fromDisplay);
}

}  // namespace
}  // namespace retropp
