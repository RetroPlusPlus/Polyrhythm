// The program leaving the screen and coming back. AppLifecycle pins the two actions a game registers on
// the platform: the suspend action runs when the platform reports the program leaving the screen, the
// resume action when it reports the return, and a registration replaces the one before it.
#include <gtest/gtest.h>

#include "mock_platform.h"

namespace retropp {
namespace {

using test::MockPlatform;

TEST(AppLifecycle, TheSuspendActionRunsWhenTheProgramLeavesTheScreen) {
    MockPlatform platform{0};
    int runs = 0;
    platform.suspendAction([&] { ++runs; });

    platform.enterBackground();
    EXPECT_EQ(runs, 1);

    platform.enterForeground();
    EXPECT_EQ(runs, 1);  // the return runs the resume action, not this one
}

TEST(AppLifecycle, TheResumeActionRunsWhenItReturns) {
    MockPlatform platform{0};
    int runs = 0;
    platform.resumeAction([&] { ++runs; });

    platform.enterBackground();
    EXPECT_EQ(runs, 0);  // leaving runs the suspend action, not this one

    platform.enterForeground();
    EXPECT_EQ(runs, 1);
}

TEST(AppLifecycle, ARegistrationReplacesTheActionBeforeIt) {
    MockPlatform platform{0};
    int first = 0;
    int second = 0;
    platform.suspendAction([&] { ++first; });
    platform.suspendAction([&] { ++second; });
    platform.resumeAction([&] { first += 10; });
    platform.resumeAction([&] { second += 10; });

    platform.enterBackground();
    platform.enterForeground();
    EXPECT_EQ(first, 0);
    EXPECT_EQ(second, 11);
}

}  // namespace
}  // namespace retropp
