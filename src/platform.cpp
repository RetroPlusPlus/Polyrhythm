#include "retropp/platform.h"

#include "retropp/pacing.h"

namespace retropp {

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
