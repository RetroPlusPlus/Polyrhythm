#include "retropp/platform.h"

#include "retropp/pacing.h"

#include <utility>

namespace retropp {

void Platform::suspendAction(LifecycleAction fn) { suspendAction_ = std::move(fn); }

void Platform::resumeAction(LifecycleAction fn) { resumeAction_ = std::move(fn); }

// Runs the game's suspend action; the backend calls it once every machine has parked.
void Platform::enterBackground() {
    if (suspendAction_) suspendAction_();
}

// Runs the game's resume action; the backend calls it once the machines may step on from where they parked.
void Platform::enterForeground() {
    if (resumeAction_) resumeAction_();
}

Refresh Platform::waitForRefresh() {
    const std::chrono::nanoseconds start = nowMonotonic();
    if (pacingDeadline_ == std::chrono::nanoseconds::min()) pacingDeadline_ = start;  // the first call anchors

    const FrameDeadline fd = nextFrameDeadline(pacingDeadline_, displayRefreshPeriod(), start);
    sleepPrecise(fd.sleepFor);
    pacingDeadline_ = fd.nextDeadline;

    const std::chrono::nanoseconds now = nowMonotonic();
    std::chrono::nanoseconds frameTime{};
    if (lastRefreshAt_ != std::chrono::nanoseconds::min() && now > lastRefreshAt_) frameTime = now - lastRefreshAt_;
    lastRefreshAt_ = now;
    return Refresh{.displayAt = now, .frameTime = frameTime, .fromDisplay = false};
}

}  // namespace retropp
