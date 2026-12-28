#pragma once

#include <chrono>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

#include "retropp/analog_input.h"
#include "retropp/geometry.h"
#include "retropp/input_actions.h"
#include "retropp/touch_response.h"

namespace retropp::detail {

// The touch gestures (Gesture, input_actions.h) recognized from the fingers on a touchscreen. A pure state
// machine: it reads plain finger values and a time and touches no device, so every definition runs without
// SDL. SdlPlatform feeds it once per pump with every finger the pump saw, in density-independent points,
// and samples each gesture row from what it answers.
//
// Tap, LongPress and leaving the slop are exclusive for one finger: a lift within TouchResponse::tapSlop of
// the down point before longPress is a Tap; reaching longPress within the slop is a LongPress, and that
// finger cannot tap; leaving the slop before longPress is neither. After a DoubleTap the next tap
// starts a new pair. The single-finger gestures — Tap, DoubleTap, the swipes and LongPress — follow the
// pointer, the finger FingerSample::pointer names, and are the pointer's alone: once a second finger comes
// down while the pointer is down, the pointer reports none of them, and a LongPress it holds ends.

// One bit per Gesture enumerator.
using GestureSet = std::uint32_t;

[[nodiscard]] constexpr GestureSet gestureBit(Gesture g) noexcept {
    return GestureSet{1} << static_cast<unsigned>(g);
}

// A window logical position in density-independent points: divided by the display's content scale, a
// non-positive scale read as 1.
[[nodiscard]] constexpr Vec2 densityIndependent(Vec2 logical, float displayScale) noexcept {
    const float scale = displayScale > 0.0f ? displayScale : 1.0f;
    return Vec2{logical.x / scale, logical.y / scale};
}

// One finger as one pump saw it.
struct FingerSample {
    TouchId                  id = 0;
    Vec2                     pos{};            // density-independent points
    bool                     began    = false;  // came down in this pump
    bool                     ended    = false;  // lifted in this pump
    bool                     canceled = false;  // the lift was the system taking the touch; implies ended
    bool                     pointer  = false;  // the finger took the pointer when it came down
    std::chrono::nanoseconds downAt{};          // when it came down, on the clock `now` is read from
    std::chrono::nanoseconds endedAt{};         // when it lifted, on the same clock; read when `ended`
};

class TouchRecognizer {
public:
    // One pump: every finger down or lifted in it, in the order they came down, at time `now`, under the
    // live thresholds. A lift is judged at its own time, endedAt, so a pump that runs late reports the tap a
    // finger made before it. Replaces the edges of the previous update.
    void update(std::span<const FingerSample> fingers, std::chrono::nanoseconds now,
                const TouchResponse& response);

    // The level gestures that hold after the last update. Hold counts a finger that came down and lifted
    // within the one update, so a tap shorter than a pump is held for that pump.
    [[nodiscard]] GestureSet levels() const noexcept { return levels_; }
    // The edge gestures the last update reported.
    [[nodiscard]] GestureSet edges() const noexcept { return edges_; }
    // Drag's vector after the last update, each component in [-1, 1].
    [[nodiscard]] Vec2 drag() const noexcept { return drag_; }
    // Pinch's value after the last update, in [-1, 1]: negative closed, positive spread, 0 with fewer than
    // two fingers down.
    [[nodiscard]] float pinch() const noexcept { return pinchValue_; }

private:
    struct Tracked {
        TouchId                  id = 0;
        Vec2                     down{};
        Vec2                     pos{};
        std::chrono::nanoseconds downAt{};
        bool                     pointer     = false;
        bool                     leftSlop    = false;
        bool                     longPressed = false;
        bool                     swiped      = false;
        bool                     alone       = true;  // no other finger has come down while this one is down
    };

    // Two fingers that may make a TwoFingerTap: the first down while no other finger was, and the second
    // down within doubleTap of it.
    struct TwoFingerCandidate {
        TouchId                  first = 0;
        std::optional<TouchId>   second;
        std::chrono::nanoseconds firstDown{};
        int                      lifted  = 0;
        bool                     spoiled = false;
    };

    // The first two fingers down, and the distance between them when the pair formed.
    struct PinchPair {
        TouchId first  = 0;
        TouchId second = 0;
        float   start  = 0.0f;
    };

    [[nodiscard]] Tracked* find(TouchId id) noexcept;

    std::vector<Tracked>                    fingers_;  // every finger down, in the order they came down
    std::optional<TwoFingerCandidate>       twoFinger_;
    std::optional<PinchPair>                pinch_;
    std::optional<std::chrono::nanoseconds> lastTapAt_;  // the previous Tap's lift, for DoubleTap
    Vec2                                    lastTapPos_{};

    GestureSet levels_ = 0;
    GestureSet edges_  = 0;
    Vec2       drag_{};
    float      pinchValue_ = 0.0f;
};

}  // namespace retropp::detail
