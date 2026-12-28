#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include "retropp/geometry.h"

namespace retropp {

// ── The analog / pointer input surface ──────────────────────────────────────────────────────────────
//
// A single std-only value type carried BESIDE the digital action state — never folded into it. It
// rides inside each player slot's sample (input.h PlayerSample) so an arcade or modern control
// idiom (mouse, spinner, paddle, twin-stick, analog triggers) is expressible while a game that only
// reads actions simply ignores it.
//
// Two kinds of quantity live here, with different per-tick semantics (see run_loop.h):
//   • ABSOLUTE — cursor position, stick values, the held-button mask: the latest value at the tick.
//   • RELATIVE — rawDelta (device motion) and wheel: ACCUMULATE across every event pumped between two
//     ticks and reset on sampleTick, so no motion is lost even when a host frame produces zero ticks
//     (a fast spinner flick still registers its full magnitude).
//
// Every finger on a touchscreen rides here as a Touch, in viewport pixels, with its edges since the
// previous tick: a finger that is down is in the list every tick, one lifted since the previous tick
// appears once with `ended`, and a tap shorter than a tick appears once with `began` and `ended` both
// set, so a press is never dropped. The first finger on the screen is the pointer: the cursor, the left
// button and the raw delta follow it.

// A mouse button — the bit index into AnalogInput::mouseHeld.
enum class MouseButton : std::uint8_t { Left, Right, Middle };

// A gamepad analog stick. stick(Stick) reports its {x, y} in [-1, 1] (dead-zoned by the platform).
enum class Stick : std::uint8_t { Left, Right };

// A gamepad analog trigger. trigger(Trigger) reports its pull in [0, 1] (dead-zoned by the platform).
enum class Trigger : std::uint8_t { Left, Right };

// A finger's identity while it touches the screen: unique among the fingers in contact. A lifted
// finger's id may return on a later finger, which is a new finger.
using TouchId = std::uint64_t;

// Capacity, not a filter: the platform tracks up to 10 fingers at once. A finger that comes down while
// ten are tracked is not tracked.
inline constexpr int kMaxTouches = 10;

// One finger on a touchscreen at a tick (see the header comment for the edges).
struct Touch {
    TouchId id       = 0;
    Vec2i   pos{};              // position in VIEWPORT pixels, through the same inversion the cursor uses; beyond
                                // the picture under Canvas::Output, clamped to its edge under Canvas::Picture
    bool    onScreen = false;   // inside the picture; a finger beside it reads its canvas position with this false
    float   pressure = 0.0f;    // [0, 1], as the hardware reports it
    bool    began    = false;   // came down since the previous tick
    bool    ended    = false;   // lifted since the previous tick
    bool    canceled = false;   // the lift was the system taking the touch; implies ended

    [[nodiscard]] constexpr bool operator==(const Touch&) const noexcept = default;
};

struct AnalogInput {
    // ── Pointer (the mouse, or the first finger on a touchscreen) ──
    Vec2i cursor{};                // ABSOLUTE position in VIEWPORT pixels (the internal render space); beyond the
                                   // picture under Canvas::Output, clamped to its edge under Canvas::Picture
    bool  cursorOnScreen = false;  // the pointer is inside the picture; beside it the cursor reads its canvas
                                   // position with this false
    float rawDeltaX = 0.0f;        // RELATIVE raw device motion since the last tick (what a spinner
    float rawDeltaY = 0.0f;        //   integrates — independent of output scale)
    float wheel     = 0.0f;        // RELATIVE wheel delta since the last tick (accumulated)
    std::uint8_t mouseHeld = 0;    // ABSOLUTE: bit per MouseButton currently held

    // ── Gamepad analog (processed by the configured AnalogResponse — dead-zone + gate) ──
    float leftX = 0.0f, leftY = 0.0f;    // left stick,  [-1, 1] per axis (processed)
    float rightX = 0.0f, rightY = 0.0f;  // right stick, [-1, 1] per axis (processed)
    float triggerL = 0.0f, triggerR = 0.0f;  // triggers, [0, 1] (processed)

    // ── Gamepad d-pad, as a unit vector (digital: each axis −1 / 0 / +1; up = −y, the stick
    // convention). ABSOLUTE, latest-at-tick, aggregated across the slot's pads like the sticks — the
    // d-pad readable as a direction without binding it to an action (an automatic window drag reads it
    // here; a game can too).
    float dpadX = 0.0f, dpadY = 0.0f;

    // The same inputs BEFORE processing — the untouched hardware readings, so a game can read raw and
    // processed at once (stickRaw()/triggerRaw()). ABSOLUTE, latest-at-tick like the processed axes.
    float rawLeftX = 0.0f, rawLeftY = 0.0f;
    float rawRightX = 0.0f, rawRightY = 0.0f;
    float rawTriggerL = 0.0f, rawTriggerR = 0.0f;

    // ── Touch ──
    // Every finger on the screen, the first touchCount entries in the order they came down.
    std::array<Touch, kMaxTouches> touches{};
    int                            touchCount = 0;

    [[nodiscard]] constexpr bool mouseDown(MouseButton b) const noexcept {
        return (mouseHeld & static_cast<std::uint8_t>(1u << static_cast<std::uint8_t>(b))) != 0;
    }

    // Fold one host-FRAME sample into a per-TICK accumulator: relative quantities sum (so a 0-tick
    // host frame's motion is carried to the next tick rather than discarded); absolute quantities take
    // the frame's latest. The run loop calls this each setRawInput and clearRelatives() at each tick.
    constexpr void accumulateFrom(const AnalogInput& frame) noexcept {
        rawDeltaX += frame.rawDeltaX;
        rawDeltaY += frame.rawDeltaY;
        wheel     += frame.wheel;
        cursor         = frame.cursor;
        cursorOnScreen = frame.cursorOnScreen;
        mouseHeld      = frame.mouseHeld;
        leftX = frame.leftX;   leftY = frame.leftY;
        rightX = frame.rightX; rightY = frame.rightY;
        triggerL = frame.triggerL; triggerR = frame.triggerR;
        dpadX = frame.dpadX;   dpadY = frame.dpadY;
        rawLeftX = frame.rawLeftX;   rawLeftY = frame.rawLeftY;
        rawRightX = frame.rawRightX; rawRightY = frame.rawRightY;
        rawTriggerL = frame.rawTriggerL; rawTriggerR = frame.rawTriggerR;

        // Each finger in the frame merges into the entry with its id that has not ended: the position,
        // onScreen and pressure take the frame's, and the edges are kept. A finger with no such entry is
        // appended while there is room — an ended entry keeps its id, and a later finger with that id is
        // a new finger. An entry the frame does not carry stays as it is.
        for (int f = 0; f < frame.touchCount; ++f) {
            const Touch& in    = frame.touches[static_cast<std::size_t>(f)];
            Touch*       entry = nullptr;
            for (int t = 0; t < touchCount; ++t) {
                Touch& mine = touches[static_cast<std::size_t>(t)];
                if (mine.id == in.id && !mine.ended) {
                    entry = &mine;
                    break;
                }
            }
            if (entry == nullptr) {
                if (touchCount < kMaxTouches) touches[static_cast<std::size_t>(touchCount++)] = in;
                continue;
            }
            entry->pos      = in.pos;
            entry->onScreen = in.onScreen;
            entry->pressure = in.pressure;
            entry->began    = entry->began || in.began;
            entry->ended    = entry->ended || in.ended;
            entry->canceled = entry->canceled || in.canceled;
        }
    }

    // Zero the relative quantities, keeping the absolutes — called once per tick after the tick has
    // consumed the accumulated motion, so the next tick's window starts fresh. A finger's edges belong to
    // the tick that read them: every ended finger leaves the list and the rest lose `began`.
    constexpr void clearRelatives() noexcept {
        rawDeltaX = 0.0f;
        rawDeltaY = 0.0f;
        wheel     = 0.0f;
        int kept  = 0;
        for (int t = 0; t < touchCount; ++t) {
            Touch entry = touches[static_cast<std::size_t>(t)];
            if (entry.ended) continue;
            entry.began                               = false;
            touches[static_cast<std::size_t>(kept++)] = entry;
        }
        for (int t = kept; t < touchCount; ++t) touches[static_cast<std::size_t>(t)] = Touch{};
        touchCount = kept;
    }

    [[nodiscard]] constexpr bool operator==(const AnalogInput&) const noexcept = default;
};

}  // namespace retropp
