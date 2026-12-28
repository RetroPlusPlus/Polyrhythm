#pragma once

// The virtual controls' pure half: where a control sits, what it contains, what the fingers on it drive, and the
// indexed pixels of the engine's look. Std-only and SDL-free; the platform's sampling and VirtualControls::update
// both read the fingers through sampleControls, so what the platform drives and what the look lights agree.

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

#include "retropp/analog_response.h"  // StickResponse
#include "retropp/geometry.h"
#include "retropp/input.h"            // ActionSet, kMaxActions, TouchId
#include "retropp/virtual_controls.h"

namespace retropp::detail {

// ── Placement ──────────────────────────────────────────────────────────────────────────────────────────────

// True when `canvas` is wider than tall, which selects every control's landscape place; a canvas taller than wide,
// or square, selects portrait.
[[nodiscard]] constexpr bool arrangementFor(IntRect canvas) noexcept { return canvas.width > canvas.height; }

// The place a control takes in the arrangement `landscape` names.
[[nodiscard]] const ControlPlace& placeOf(const VirtualControl& control, bool landscape) noexcept;

// The center of a control placed by `place`: the anchor's point of the canvas, or of the picture at
// {0, 0, picture.width, picture.height}, plus the offset. A middle is the rect's origin plus half its size, the
// division toward zero.
[[nodiscard]] Vec2i placeControl(const ControlPlace& place, IntRect canvas, PixelSize picture) noexcept;

// A size of a control at `scale`, rounded to whole pixels, never below 1 for a positive size.
[[nodiscard]] int scaledSize(int size, float scale) noexcept;

// ── Shapes ─────────────────────────────────────────────────────────────────────────────────────────────────
//
// A shape is centered on its control's center, the corner shared by four pixels; a pixel belongs to the shape when
// its own center does, so a shape of an even size covers that many pixels on either axis, half on each side. The
// hit test and the look read the same rule: what is drawn is what is hit.

// Half a shape's extent on each axis, in whole pixels: the shape's pixels lie in [−half.x, half.x) × [−half.y,
// half.y) of its center.
[[nodiscard]] Vec2i shapeHalf(const ControlShape& shape, float scale) noexcept;

// Whether canvas pixel `at` lies in `shape` placed at `center` at `scale`.
[[nodiscard]] bool shapeContains(const ControlShape& shape, float scale, Vec2i center, Vec2i at) noexcept;

// Whether canvas pixel `at` lies in a disc of `radius` at `center`.
[[nodiscard]] bool discContains(int radius, Vec2i center, Vec2i at) noexcept;

// Whether canvas pixel `at` lies on `control` placed at `center` at `scale`: a button's shape, a D-pad's disc, a
// stick's base.
[[nodiscard]] bool controlContains(const VirtualControl& control, float scale, Vec2i center, Vec2i at) noexcept;

// The first control, in the list's order, that canvas pixel `at` lies on, in the arrangement `canvas` selects.
[[nodiscard]] std::optional<std::size_t> controlAt(const VirtualControls& controls, IntRect canvas, PixelSize picture,
                                                   Vec2i at);

// ── Sampling ───────────────────────────────────────────────────────────────────────────────────────────────

// One finger as the controls read it: its canvas pixel, its id, whether it is down, and the control it came down on.
struct FingerAt {
    Vec2i                      pos{};
    TouchId                    id   = 0;
    bool                       down = false;
    std::optional<std::size_t> control{};
};

// What the fingers drive on one control.
struct ControlReading {
    bool held  = false;  // a button held; a D-pad with a direction held; a stick with a finger driving it
    bool up    = false;  // a D-pad's or a stick's directions
    bool down  = false;
    bool left  = false;
    bool right = false;
    Vec2 direction{};    // a D-pad's unit direction, each component −1, 0 or 1 (up is −y)
    Vec2 raw{};          // a stick's offset over its radius, clamped to length 1
    Vec2 vector{};       // a stick's raw offset through the stick response
};
using ControlReadings = std::vector<ControlReading>;

// The four directions a D-pad of `radius` drives for a finger at `offset` from its center (up is −y): none under
// radius / 4 from the center; otherwise the 45° sector the offset's angle lies in — a cardinal sector (±22.5° about
// an axis) one direction, a diagonal sector the two it lies between.
struct DpadDirections {
    bool up    = false;
    bool down  = false;
    bool left  = false;
    bool right = false;
};
[[nodiscard]] DpadDirections dpadDirections(Vec2i offset, int radius) noexcept;

// Every control's reading for `fingers`, in the arrangement `canvas` selects. A button is held while any finger that
// is down lies in its shape. A D-pad is driven by the finger that came down on it while that finger is down,
// wherever it goes, else by the first other finger down inside its disc. A stick is driven by the finger that came
// down on its base while that finger is down, wherever it goes: its raw value is the finger's offset over the
// radius, clamped to length 1, and its vector that value through `stick`.
[[nodiscard]] ControlReadings sampleControls(const VirtualControls& controls, IntRect canvas, PixelSize picture,
                                             std::span<const FingerAt> fingers, const StickResponse& stick);

// The readings into a player's actions, beside the rows of the map: a held button sets its action and adds 1 on x,
// as a key does; a D-pad direction sets its action and adds 1 on the direction's axis, and `vector` takes the unit
// direction; a driven stick adds its vector to `vector`, which is held past kStickDirThreshold, and each direction
// is held, adding 1 on its axis, when the vector's component on that axis reaches kStickDirThreshold. An action
// bound to no control is left alone.
void contributeControls(const VirtualControls& controls, const ControlReadings& readings, ActionSet& held,
                        std::array<Vec2, kMaxActions>& values) noexcept;

// The live controls as the platform holds them: a copy of the value the game handed over and what the last sample
// read. The platform reaches it only through these virtual functions, and the one object is made by
// setControlSampler (sdl_platform.h), so a program that never hands controls to the platform links none of them.
class ControlSampler {
public:
    virtual ~ControlSampler();

    // The value handed over.
    [[nodiscard]] virtual const VirtualControls& controls() const noexcept = 0;
    // controlAt over the value handed over.
    [[nodiscard]] virtual std::optional<std::size_t> controlAt(IntRect canvas, PixelSize picture, Vec2i at) const = 0;
    // sampleControls over the value handed over, kept for contribute.
    virtual void sample(IntRect canvas, PixelSize picture, std::span<const FingerAt> fingers,
                        const StickResponse& stick) = 0;
    // contributeControls with the last sample's readings.
    virtual void contribute(ActionSet& held, std::array<Vec2, kMaxActions>& values) const noexcept = 0;
};

// ── The look ───────────────────────────────────────────────────────────────────────────────────────────────
//
// Indexed pixels: 0 see-through, 1 a body, 2 a rim and the D-pad's cross, 3 a label and the D-pad's arrows.

struct ControlPixels {
    int                       width  = 0;
    int                       height = 0;
    std::vector<std::uint8_t> indices;  // row-major, width × height

    [[nodiscard]] std::uint8_t at(int x, int y) const noexcept {
        return indices[static_cast<std::size_t>(y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x)];
    }
};

// A button's body: a disc's or a pill's 1.5-pixel rim, a rectangle's one-pixel rim, around a body. Its center is
// the block's center.
[[nodiscard]] ControlPixels rasterShape(const ControlShape& shape, float scale);

// A disc of `radius`: a rim `rimWidth` pixels wide around a body.
[[nodiscard]] ControlPixels rasterDisc(int radius, float rimWidth);

// A D-pad of `radius` (already scaled): its disc with the cross's middle square, side radius · 5 / 8, in index 2.
[[nodiscard]] ControlPixels rasterDpadDisc(int radius);

// The D-pad's four arms, each a square of the cross's middle square's side in index 2 with an arrow in index 3
// pointing along the arm: its tip 4 pixels in from the arm's end, its base 10 pixels wide, 6 pixels back from the
// tip, at scale 1. Up, down, left, right.
[[nodiscard]] std::array<ControlPixels, 4> rasterDpadArms(int radius, float scale);

// A label glyph: an 8×8 tile with the glyph at columns 1–5 and rows 0–6 in index 3.
[[nodiscard]] ControlPixels rasterGlyph(std::size_t glyphIndex);

}  // namespace retropp::detail
