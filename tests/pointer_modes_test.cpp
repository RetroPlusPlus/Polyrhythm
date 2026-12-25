// Pointer modes declared per tick: a tick declares Platform::relativePointer() or Platform::cursorHidden(),
// and flushDeclarations() reconciles each through pointerCaptured(bool) / cursorVisible(bool).
//
// MockPlatform records every call to the two bool forms, in order. The host-driven cases run the windowed
// host over it: each consumes the run loop's lazy baseline first, so the host's first iteration already
// ticks, and scripts the game time every host frame covers (MockPlatform::scriptFrameTimes): one tick
// period, so each iteration runs one tick. The seam cases call the declarations and flushDeclarations() on
// the platform directly.

#include <gtest/gtest.h>

#include <vector>

#include "retropp/input.h"
#include "retropp/platform.h"
#include "retropp/run_loop.h"
#include "retropp/timing.h"
#include "retropp/vibration.h"
#include "retropp/windowed_host.h"

#include "manual_clock.h"
#include "mock_platform.h"

namespace retropp {
namespace {

using test::ManualClock;
using test::MockPlatform;

constexpr auto kTickPeriod = TimingProfile::GameBoyColor.tickPeriod();

TEST(PointerModes, ADeclarationEveryTickCapturesOnceThenDiffsAway) {
    ManualClock clock;
    RunLoop     loop{clock};
    loop.advance();
    MockPlatform platform{3};
    platform.scriptFrameTimes({kTickPeriod, kTickPeriod, kTickPeriod});
    loop.simTick([&](const InputState&) { platform.relativePointer(); });

    WindowedHost{loop, platform}.run();

    EXPECT_EQ(platform.pointerCapturedCalls(), (std::vector<bool>{true}));
    EXPECT_TRUE(platform.pointerCaptured());
}

TEST(PointerModes, ATickWithoutTheCallReleasesThePointer) {
    ManualClock clock;
    RunLoop     loop{clock};
    loop.advance();
    MockPlatform platform{2};
    platform.scriptFrameTimes({kTickPeriod, kTickPeriod});
    int tick = 0;
    loop.simTick([&](const InputState&) {
        if (++tick == 1) platform.relativePointer();
    });

    WindowedHost{loop, platform}.run();

    EXPECT_EQ(platform.pointerCapturedCalls(), (std::vector<bool>{true, false}));
    EXPECT_FALSE(platform.pointerCaptured());
}

TEST(PointerModes, ADeclarationEveryTickHidesTheCursorOnceThenDiffsAway) {
    ManualClock clock;
    RunLoop     loop{clock};
    loop.advance();
    MockPlatform platform{3};
    platform.scriptFrameTimes({kTickPeriod, kTickPeriod, kTickPeriod});
    loop.simTick([&](const InputState&) { platform.cursorHidden(); });

    WindowedHost{loop, platform}.run();

    EXPECT_EQ(platform.cursorVisibleCalls(), (std::vector<bool>{false}));
    EXPECT_FALSE(platform.cursorVisible());
}

TEST(PointerModes, ATickWithoutTheCallShowsTheCursor) {
    ManualClock clock;
    RunLoop     loop{clock};
    loop.advance();
    MockPlatform platform{2};
    platform.scriptFrameTimes({kTickPeriod, kTickPeriod});
    int tick = 0;
    loop.simTick([&](const InputState&) {
        if (++tick == 1) platform.cursorHidden();
    });

    WindowedHost{loop, platform}.run();

    EXPECT_EQ(platform.cursorVisibleCalls(), (std::vector<bool>{false, true}));
    EXPECT_TRUE(platform.cursorVisible());
}

TEST(PointerModes, AZeroTickHostFrameHoldsBothDeclarations) {
    ManualClock clock;
    RunLoop     loop{clock};
    loop.advance();
    MockPlatform platform{3};
    platform.scriptFrameTimes(
        {kTickPeriod, std::chrono::nanoseconds::zero(), kTickPeriod});  // the second frame runs no tick
    loop.simTick([&](const InputState&) {
        platform.relativePointer();
        platform.cursorHidden();
    });

    WindowedHost{loop, platform}.run();

    EXPECT_EQ(platform.pointerCapturedCalls(), (std::vector<bool>{true}));
    EXPECT_EQ(platform.cursorVisibleCalls(), (std::vector<bool>{false}));
}

TEST(PointerModes, ATickDeclaringNeitherLeavesTheBoolFormsAlone) {
    ManualClock clock;
    RunLoop     loop{clock};
    loop.advance();
    MockPlatform platform{3};
    platform.scriptFrameTimes({kTickPeriod, kTickPeriod, kTickPeriod});
    Platform&    seam = platform;
    seam.pointerCaptured(true);
    seam.cursorVisible(false);
    loop.simTick([&](const InputState&) {});

    WindowedHost{loop, platform}.run();

    EXPECT_EQ(platform.pointerCapturedCalls(), (std::vector<bool>{true}));  // the direct call only
    EXPECT_EQ(platform.cursorVisibleCalls(), (std::vector<bool>{false}));   // the direct call only
    EXPECT_TRUE(platform.pointerCaptured());
    EXPECT_FALSE(platform.cursorVisible());
}

TEST(PointerModes, TheTwoModesAreIndependent) {
    MockPlatform pointer{1};
    Platform&    pointerSeam = pointer;
    pointerSeam.relativePointer();
    pointerSeam.flushDeclarations();
    EXPECT_TRUE(pointer.cursorVisibleCalls().empty());
    EXPECT_TRUE(pointer.cursorVisible());
    EXPECT_EQ(pointer.pointerCapturedCalls(), (std::vector<bool>{true}));

    MockPlatform cursor{1};
    Platform&    cursorSeam = cursor;
    cursorSeam.cursorHidden();
    cursorSeam.flushDeclarations();
    EXPECT_TRUE(cursor.pointerCapturedCalls().empty());
    EXPECT_FALSE(cursor.pointerCaptured());
    EXPECT_EQ(cursor.cursorVisibleCalls(), (std::vector<bool>{false}));
}

TEST(PointerModes, OneFlushFlushesVibrationTextAndBothModes) {
    ManualClock clock;
    RunLoop     loop{clock};
    loop.advance();
    MockPlatform platform{1};
    platform.scriptFrameTimes({kTickPeriod});
    loop.simTick([&](const InputState&) {
        platform.gamepad().vibration({.low = 200});
        platform.textInput();
        platform.relativePointer();
        platform.cursorHidden();
    });

    WindowedHost{loop, platform}.run();

    ASSERT_EQ(platform.flushedVibrations().size(), 1u);
    EXPECT_EQ(platform.flushedVibrations()[0].levels, (MotorLevels{.low = 200}));
    ASSERT_EQ(platform.flushedTextInputs().size(), 1u);
    EXPECT_TRUE(platform.flushedTextInputs()[0].on);
    EXPECT_EQ(platform.pointerCapturedCalls(), (std::vector<bool>{true}));
    EXPECT_EQ(platform.cursorVisibleCalls(), (std::vector<bool>{false}));
}

TEST(PointerModes, ADeclarationEndingTurnsOffAModeTheBoolFormSetOn) {
    {
        ManualClock clock;
        RunLoop     loop{clock};
        loop.advance();
        MockPlatform platform{2};
        platform.scriptFrameTimes({kTickPeriod, kTickPeriod});
        Platform&    seam = platform;
        seam.pointerCaptured(true);
        int tick = 0;
        loop.simTick([&](const InputState&) {
            if (++tick == 1) platform.relativePointer();
        });

        WindowedHost{loop, platform}.run();

        EXPECT_FALSE(platform.pointerCaptured());
        EXPECT_EQ(platform.pointerCapturedCalls(), (std::vector<bool>{true, true, false}));
    }
    {
        ManualClock clock;
        RunLoop     loop{clock};
        loop.advance();
        MockPlatform platform{2};
        platform.scriptFrameTimes({kTickPeriod, kTickPeriod});
        Platform&    seam = platform;
        seam.cursorVisible(false);
        int tick = 0;
        loop.simTick([&](const InputState&) {
            if (++tick == 1) platform.cursorHidden();
        });

        WindowedHost{loop, platform}.run();

        EXPECT_TRUE(platform.cursorVisible());
        EXPECT_EQ(platform.cursorVisibleCalls(), (std::vector<bool>{false, false, true}));
    }
}

}  // namespace
}  // namespace retropp
