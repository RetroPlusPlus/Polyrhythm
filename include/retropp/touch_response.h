#pragma once

#include <chrono>

namespace retropp {

// ── The touch gestures' thresholds ───────────────────────────────────────────────────────────────────
//
// What bounds each Gesture (input_actions.h) the platform recognizes from the fingers on a touchscreen. A
// game hands the value to the platform with SdlPlatform::touchResponse; the platform reads it at every
// pump, so a change takes effect at the next one. A default-constructed value is the platform's
// out-of-the-box feel.
//
// The distances are in density-independent points: a window logical point divided by the display's
// content scale (SDL_GetWindowDisplayScale), so a gesture is the same physical size on every screen. On a
// 160 dpi screen a point is a pixel; on a phone at 480 dpi it is three. The times are from the finger's
// down.
struct TouchResponse {
    std::chrono::milliseconds longPress{400};  // LongPress begins when the pointer has been down this long; a Tap lifts before it
    std::chrono::milliseconds doubleTap{300};  // the most between a Tap's lift and the next Tap's down for a DoubleTap, and between a TwoFingerTap's two downs
    std::chrono::milliseconds swipeTime{300};  // a swipe reaches swipeDistance within this long
    float tapSlop       = 8.0f;   // how far a finger may move from its down point and still tap or long-press
    float swipeDistance = 50.0f;  // how far the pointer travels for a swipe
    float pinchDistance = 40.0f;  // the change in the gap between two fingers at which Pinch reaches 1 on its axis
    float dragRadius    = 48.0f;  // the displacement at which Drag reaches 1 on an axis

    [[nodiscard]] friend constexpr bool operator==(const TouchResponse&, const TouchResponse&) noexcept = default;
};

}  // namespace retropp
