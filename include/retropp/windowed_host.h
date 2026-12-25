#pragma once

#include "retropp/pacing.h"
#include "retropp/platform.h"
#include "retropp/run_loop.h"

namespace retropp {

// The hosted-mode driver: the windowed replacement for the run loop's headless
// RunLoop::run(). It owns nothing and depends only on the two abstractions — a
// RunLoop and a Platform — so the whole pump → push-input → advance interleave is
// unit-testable against a MockPlatform with no live window or GPU device.
//
// Each iteration: wait for the display's next refresh, drain OS events, push the platform's current
// held-button state AND its analog/pointer sample into the loop, advance the simulation by the game time
// that refresh covers, then drive the window. The present happens inside advance() via the consumer's
// render callback (the run loop renders once per advance with alpha); the host owns only the scheduling.
// The loop terminates when the platform reports a quit request.
//
// Frame pacing: Platform::waitForRefresh() paces the loop. On a platform with a display signal (macOS) the
// host renders one frame per refresh and places the world at the time the display shows that frame, so
// the world's step is the display's period on every frame; on one without, the platform paces by timer
// to a monotonic deadline spaced by the refresh period (pacing.h) and the world is placed at the wake.
// Every OS primitive is behind the Platform seam, so the whole driver — pacing included — stays
// unit-testable against MockPlatform with no live device.
class WindowedHost {
public:
    WindowedHost(RunLoop& loop, Platform& platform) noexcept
        : loop_(loop), platform_(platform) {}

    // Pump → push input → advance, until the platform requests quit. The host also drives the
    // platform's window once per frame (automatic window movement), beside the sim and the exit
    // guard.
    void run();

private:
    RunLoop&  loop_;
    Platform& platform_;
};

}  // namespace retropp
