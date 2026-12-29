#pragma once

// The virtual controls: touch areas as buttons, a D-pad and a stick, a value the game owns and hands to the platform
// (SdlPlatform::virtualControls), which places each control in the canvas's pixels by the arrangement the canvas's
// shape selects — landscape or portrait. The value says where each control sits and how it looks; what a control
// drives is the map's: a control is a source a row of the map names (VirtualControl in input_actions.h), in as many
// rows as the game writes. The game draws the same value with draw(): one sprite layer, the default look drawn by the
// engine with labels from its glyph set, a control's own art replacing it; shown while the active device is touch. A
// preset is the controls filled in for a console's picture and the rows binding them to the caller's actions, and
// every field of it is the developer's to edit; the player's customization is the places and scales, data the game
// persists.

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "retropp/draw_state.h"  // FrameDrawState, Sprite, ObjectKey
#include "retropp/geometry.h"    // Vec2, Vec2i, IntRect, PixelSize, AssetDimensions
#include "retropp/image.h"       // AtlasId
#include "retropp/input.h"       // ActionRef, InputState, TouchId
#include "retropp/input_actions.h"  // ActionMap
#include "retropp/palette.h"     // Rgba8, PaletteId
#include "retropp/renderer.h"    // Renderer

namespace retropp {

// The point of a rect a control is placed from: a corner, the middle of an edge, or the center.
enum class ControlAnchor : std::uint8_t { TopLeft, Top, TopRight, Left, Center, Right, BottomLeft, Bottom, BottomRight };

// The rect the anchor is a point of: the canvas the frame covers (Renderer::canvasBounds), or the picture at
// {0, 0, width, height} inside it.
enum class AnchorTo : std::uint8_t { Canvas, Picture };

// Where a control sits in one arrangement: its center is the anchor's point of the rect `to` names, plus `offset`,
// in viewport pixels. `scale` multiplies every size of the control — radii, widths, heights, the label's glyphs —
// about that center, rounded to whole pixels.
struct ControlPlace {
    ControlAnchor anchor = ControlAnchor::BottomLeft;
    AnchorTo      to     = AnchorTo::Canvas;
    Vec2i         offset{};
    float         scale = 1.0f;
};

// A button's shape, in viewport pixels at scale 1, centered on the control's center.
struct Disc {
    int radius = 13;
};
struct Pill {  // a rectangle with semicircular ends
    int width  = 20;
    int height = 8;
};
struct Rect {  // square corners
    int width  = 24;
    int height = 12;
};
using ControlShape = std::variant<Disc, Pill, Rect>;

// A developer's art for a control, replacing the engine's drawing of it: one sprite of `size` from `atlas` at
// `tile`, centered on the control, colored by `palette` at rest and `heldPalette` while a finger holds it.
struct ControlArt {
    AtlasId         atlas{};
    std::uint16_t   tile = 0;
    AssetDimensions size = AssetDimensions::GameBoy8x8;
    PaletteId       palette{};
    PaletteId       heldPalette{};
};

// A touch area that is held while a finger is on its shape. `label` is drawn on it, or under it when `labelBelow` is
// set; `drawn == false` leaves it undrawn and still live.
struct VirtualButton {
    ObjectKey                 key;
    ControlShape              shape = Disc{};
    std::string               label{};
    bool                      labelBelow = false;
    std::optional<ControlArt> art{};
    bool                      drawn = true;
    ControlPlace              landscape{};
    ControlPlace              portrait{};
};

// A disc of `radius` with a cross on it: a finger off its middle holds one direction in a cardinal sector and two in
// a diagonal one, and its Vector part reads the unit direction.
struct VirtualDpad {
    ObjectKey                 key;
    int                       radius = 26;
    std::optional<ControlArt> art{};
    ControlPlace              landscape{};
    ControlPlace              portrait{};
};

// A base disc of `radius` and a knob of `knobRadius` that follows the finger that came down on the base, wherever it
// goes. Its Vector part reads the deflection through the platform's left-stick response; its directions hold while the
// deflection's component on their axis reaches the row's threshold (kStickDirThreshold unless withThreshold overrides
// it).
struct VirtualStick {
    ObjectKey                 key;
    int                       radius     = 28;
    int                       knobRadius = 12;
    std::optional<ControlArt> art{};
    std::optional<ControlArt> knobArt{};
    ControlPlace              landscape{};
    ControlPlace              portrait{};
};

using AnyVirtualControl = std::variant<VirtualButton, VirtualDpad, VirtualStick>;

// The default look's colors: a body, its rim (and the D-pad's cross), a control while a finger holds it, and the
// labels; `alpha` is the layer's opacity.
struct ControlLook {
    Rgba8 base{48, 50, 72};
    Rgba8 rim{110, 120, 160};
    Rgba8 held{240, 244, 255};
    Rgba8 label{236, 238, 250};
    float alpha = 0.7f;
};

// When the controls are drawn and what drives them.
//   WhileTouch — drawn while the active device of the keyboard's slot is touch; live for every finger, never for the
//                mouse. The default.
//   Always     — drawn on every device; live for every finger and for the mouse with its left button held.
//   Never      — not drawn and not live.
enum class ControlVisibility : std::uint8_t { WhileTouch, Always, Never };

class VirtualControls {
public:
    std::vector<AnyVirtualControl> controls;
    ControlLook                    look{};
    ControlVisibility              visibility = ControlVisibility::WhileTouch;
    std::int32_t                   z          = 1 << 30;  // the layer's z; the top of an ordinary frame

    // The control whose key is `key`, or nullptr when none is.
    [[nodiscard]] AnyVirtualControl*       find(std::string_view key) noexcept;
    [[nodiscard]] const AnyVirtualControl* find(std::string_view key) const noexcept;

    // Reads the canvas and the picture in force for the tick (Renderer::canvasBounds, Renderer::viewport) and the
    // tick's fingers — under ControlVisibility::Always the cursor with the left button held — and decides which
    // controls a finger holds, where the stick's knob is and whether the controls are shown. Called once a tick,
    // before draw.
    void update(const InputState& in, const Renderer& renderer);

    // Appends one sprite layer, keyed "virtual-controls" at `z`, holding every control at its place in the canvas;
    // nothing while the controls are not shown or the list is empty. A game layer keyed "virtual-controls" collides
    // with it. The default look is drawn into an atlas uploaded to `renderer` at the first draw and at each draw after
    // the look or a control's shape, size or scale changes; every glyph of the label set is in it from the first draw.
    // The atlas and its three palettes belong to the renderer until a later draw replaces them or the renderer is
    // destroyed. A copy of a VirtualControls draws with an upload of its own, and a VirtualControls assigned a new
    // value replaces its upload at its next draw. Under Canvas::Output the renderer composes this layer over the
    // canvas, above the picture and its effects; under Canvas::Picture it composes in the picture at `z` as any layer
    // does. The layer carries sprites alone — no effect, region or transform — and composites Normal.
    void draw(FrameDrawState& frame, Renderer& renderer);

    // Whether the last update decided the controls are shown.
    [[nodiscard]] bool shown() const noexcept { return state_.shown; }

private:
    // What a finger is doing to one control, for the look.
    struct Held {
        bool  body  = false;  // a button or a stick's knob held; a D-pad with any direction held
        bool  up    = false;
        bool  down  = false;
        bool  left  = false;
        bool  right = false;
        Vec2  knob{};         // a stick's raw deflection, each component in [-1, 1]
    };
    // A finger remembered across ticks with the control it came down on.
    struct Remembered {
        TouchId                    id = 0;
        std::optional<std::size_t> control{};
    };
    // What the last update read and decided.
    struct State {
        IntRect                 canvas{};
        PixelSize               picture{};
        bool                    shown = false;
        std::vector<Held>       held;
        std::vector<Remembered> fingers;
    };
    // The uploaded look, which never passes between values: a value made from another starts with none and uploads
    // its own on its first draw, and a value assigned to keeps its own, which its next draw releases and replaces.
    struct Raster {
        Raster() = default;
        Raster(const Raster&) noexcept {}
        Raster(Raster&&) noexcept {}
        Raster& operator=(const Raster&) noexcept { return *this; }
        Raster& operator=(Raster&&) noexcept { return *this; }

        Renderer*                  renderer = nullptr;
        AtlasId                    atlas{};
        PaletteId                  rest{};
        PaletteId                  held{};
        PaletteId                  label{};
        std::vector<std::uint8_t>  signature;   // what was drawn into the atlas, compared on every draw
        std::vector<std::uint16_t> tiles;       // each piece's first atlas cell, in the order the pieces are drawn
        std::vector<Sprite>        sprites;     // the layer's sprites, valid through the frame's renderFrame
    };

    State  state_;
    Raster raster_;
};

// A preset's answer: the controls placed for a console's picture, and the map rows binding each control's parts to
// the actions the caller named — the directional pattern. The game hands `layout` to the platform and merges
// `bindings` into its map with ActionMap::add; a named action with no value (a default-made ActionRef) binds no row.
struct VirtualControlPreset {
    VirtualControls layout;    // where each control sits, how it looks, when it shows — the value the platform is handed
    ActionMap       bindings;  // the rows binding each control's parts to the caller's actions
};

namespace presets {

// The Game Boy's eight buttons by name, each row bound to the caller's action.
struct GameBoyActions {
    ActionRef up{};
    ActionRef down{};
    ActionRef left{};
    ActionRef right{};
    ActionRef a{};
    ActionRef b{};
    ActionRef select{};
    ActionRef start{};
};

// The SNES pad's twelve buttons by name, in the pad's shift order, each row bound to the caller's action.
struct SnesActions {
    ActionRef b{};
    ActionRef y{};
    ActionRef select{};
    ActionRef start{};
    ActionRef up{};
    ActionRef down{};
    ActionRef left{};
    ActionRef right{};
    ActionRef a{};
    ActionRef x{};
    ActionRef l{};
    ActionRef r{};
};

// A stick and two buttons, each row bound to the caller's action.
struct StickActions {
    ActionRef move{};
    ActionRef a{};
    ActionRef b{};
};

// The Game Boy's controls placed for its 160×144 picture: below it on a tall canvas, beside it on a wide one — a
// D-pad keyed "dpad", the round buttons "a" and "b", the pills "select" and "start" with their labels under them —
// and the rows binding the D-pad's four directions and each button's press to the actions named.
[[nodiscard]] VirtualControlPreset gameBoy(const GameBoyActions& actions);

// The SNES pad's controls placed for its 256×224 picture: a D-pad keyed "dpad", the diamond "x", "y", "a", "b", the
// shoulders "l" and "r", and the pills "select" and "start" — and the rows binding the D-pad's four directions and
// each button's press to the actions named.
[[nodiscard]] VirtualControlPreset snes(const SnesActions& actions);

// A stick keyed "stick" bottom left and the round buttons "a" and "b" bottom right, for any picture — and the rows
// binding the stick's Vector part and each button's press to the actions named.
[[nodiscard]] VirtualControlPreset stick(const StickActions& actions);

}  // namespace presets

}  // namespace retropp
