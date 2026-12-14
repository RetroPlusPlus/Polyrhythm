#pragma once

#include <cstdint>
#include <optional>

#include "retropp/geometry.h"  // PixelSize
#include "retropp/viewport.h"  // ViewportResolution

namespace retropp::detail {

// A change of size waiting for the frame drawn for it: the picture's size (Renderer::viewport), the window's size
// (SdlPlatform::windowSize, in logical points), or both. Engine-internal: the renderer holds one; it resizes the
// window once the change's first frame is submitted, and draws the first frame at the change's picture size into
// the resized window.
//
// The wait: every call made before the change's first frame joins it, so a picture size and a window size asked
// for in one tick go into force together. The first frame drawn while the change waits names the tick it was drawn
// from (drawn). A later tick is the first one built for the change (due): it reads the change's sizes, and the
// frame drawn from it is the first at them. A call that alters the change after its first frame starts the wait
// again; a call that repeats what the change already holds leaves it as it is.
class PendingOutputChange {
public:
    // Ask for picture size `size` while `inForce` is the picture size in force. The size in force drops the picture
    // part, so a picture size asked for and then asked back is no change.
    void viewport(ViewportResolution size, ViewportResolution inForce) noexcept {
        if (size == inForce) {
            if (!viewport_) return;
            viewport_.reset();
        } else {
            if (viewport_ == size) return;
            viewport_ = size;
        }
        drawn_ = false;
    }

    // Ask for window size `size`, in logical points.
    void windowSize(PixelSize size) noexcept {
        if (windowSize_ == size) return;
        windowSize_ = size;
        drawn_      = false;
    }

    [[nodiscard]] bool                              waiting() const noexcept { return viewport_ || windowSize_; }
    [[nodiscard]] std::optional<ViewportResolution> viewport() const noexcept { return viewport_; }
    [[nodiscard]] std::optional<PixelSize>          windowSize() const noexcept { return windowSize_; }

    // A frame was drawn from tick `tick`. The first frame drawn while the change waits names the tick its wait ends
    // after; later frames leave it.
    void drawn(std::uint64_t tick) noexcept {
        if (!waiting() || drawn_) return;
        drawn_     = true;
        drawnTick_ = tick;
    }

    // Whether tick `tick` is built for the change: a frame has been drawn while it waits, from an earlier tick.
    [[nodiscard]] bool due(std::uint64_t tick) const noexcept { return waiting() && drawn_ && tick > drawnTick_; }

    // The change is in force; nothing waits.
    void clear() noexcept { *this = PendingOutputChange{}; }

private:
    std::optional<ViewportResolution> viewport_;
    std::optional<PixelSize>          windowSize_;
    bool                              drawn_     = false;
    std::uint64_t                     drawnTick_ = 0;
};

}  // namespace retropp::detail
