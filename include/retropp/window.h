#pragma once

#include <chrono>
#include <cstdint>
#include <initializer_list>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

#include "retropp/draw_state.h"  // Region — a drag handle is a drawn Region
#include "retropp/geometry.h"    // Vec2i, PixelSize
#include "retropp/icon.h"        // Icon — the picture the window's icon shows
#include "retropp/input.h"       // InputSample, ActionLike / actionId — the trigger grammar

namespace retropp {

class Platform;

// Which way a phone's screen may turn (Window::orientations, WindowConfig::orientations).
enum class Orientations : std::uint8_t {
    Any,        // the screen turns as the device does — the default
    Landscape,  // wider than tall, either way up
    Portrait,   // taller than wide, either way up
};

// The vector-capable input units an automatic window drag can read. A stick contributes its processed
// analog deflection, the d-pad its digital unit vector, the pointer its raw device delta — all
// window-independent quantities, so following them never feedback-jitters (moving the window does not
// change what they report, unlike a window-relative cursor position).
enum class MotionSource : std::uint8_t { Pointer, LeftStick, RightStick, Dpad };

// ActionRef — a game action by reference — is in input.h.

// The automatic-movement declaration — the game action that means "grab the window", and the input
// sources that drive the window while it is held:
//
//   MotionSource::Pointer     — the pointer's raw device delta, 1:1 (mouse hold-and-drag)
//   MotionSource::LeftStick / RightStick — the stick's deflection
//   MotionSource::Dpad        — the d-pad's unit vector
//
// `motion` is the COMPLETE set — specifying it replaces the default wholesale, so a set without
// Pointer means the mouse does not drive this drag (a stick-cursor interface names the stick the
// cursor is NOT on). WindowMovement::None is the OFF value: declaring it turns automatic movement
// off (the movement in effect is: none).
struct WindowMovement {
    ActionRef                 trigger = {};  // no action — the state WindowMovement::None carries
    std::vector<MotionSource> motion  = {MotionSource::Pointer, MotionSource::LeftStick,
                                         MotionSource::Dpad};

    static const WindowMovement None;  // no movement — declare it to turn automatic movement off
};

// The aggregate window declaration, submitted through platform.window(WindowState{...}). Every field
// is optional: an engaged field is applied through the matching Window setter, an omitted field is
// untouched.
struct WindowState {
    std::optional<Vec2i>               position;
    std::optional<PixelSize>           size;
    std::optional<bool>                fullscreen;
    std::optional<Orientations>        orientations = {};
    std::optional<Icon>                icon;
    std::optional<std::vector<Region>> dragHandles;
    std::optional<WindowMovement>      autoMove;
};

// The one window, as an object — returned by platform.window() (the platform is single-window by
// design; multiple windows are separate renderers). Noun setter/getter pairs — position, size, fullscreen,
// orientations, icon; a setter is a no-op unless its value differs from the last one set through this
// surface, and it touches nothing else, so repeated calls never re-assert window state against a native
// drag or a user resize.
//
// Two complementary paths move the window, one declaration each:
//
//   • NATIVE — dragHandles({...}): a real mouse press inside any declared region hands the window to
//     the OS window manager, which performs the drag (pixel-perfect, zero per-frame work).
//   • AUTOMATIC — autoMove(movement): while the declared trigger action is held, the window follows
//     the declared motion sources (update() applies the per-frame delta). The path for gamepad-driven
//     interfaces, where no OS mouse press exists to hit-test.
//
// A drag handle IS a drawn Region: the game builds its title bar as a Region, draws it in its frame,
// and hands the SAME value here — painted and dragged, so the handle and the bar agree to the pixel
// by construction. Containment matches the drawn region exactly (the region gate's CPU mirror, curve
// boundaries included).
class Window {
public:
    // Registers this object as the platform's drag hit-test predicate; the platform's OS hit-test
    // asks it for every drag query. Owned by the Platform — one window per platform.
    explicit Window(Platform& platform);
    ~Window();

    Window(const Window&)            = delete;
    Window& operator=(const Window&) = delete;

    // The window's top-left corner in logical points, signed (a window can sit at negative
    // coordinates on a multi-monitor desktop). position(pos) places the window — center on launch,
    // snap, restore a saved position; position() reads where it actually is. On Android the window is the
    // screen: position() is the origin and a move changes nothing.
    [[nodiscard]] Vec2i position() const;
    void position(Vec2i pos);

    // The window's size in logical points. size(s) resizes it (the OS may clamp to its min/max): outside
    // fullscreen, once the frame drawn from the calling tick is submitted, so the frame drawn from the next tick
    // is the first in the resized window, together with a picture size set in the same tick (Renderer::viewport);
    // on a window no renderer draws, at the next event pump. While the window changes size, the last frame drawn
    // into it stays at its own size, pinned to the top-left corner. size() reads the actual current size, user
    // resizes included. On Android the window is the screen: size() is the screen's, and a size asked for changes
    // nothing.
    [[nodiscard]] PixelSize size() const;
    void size(PixelSize size);

    // OS-native fullscreen. fullscreen(true) enters it, fullscreen(false) leaves it; fullscreen()
    // reads the actual current state. On Android the window is the screen and is fullscreen from the start:
    // fullscreen() is true and the set changes nothing.
    [[nodiscard]] bool fullscreen() const;
    void fullscreen(bool enabled);

    // Which way a phone's screen may turn: Any follows the device under its own rotation lock; Landscape or Portrait
    // turns the screen to that kind and holds it, either way up, from the next event pump. orientations() reads the
    // kind in force — the config's at startup (WindowConfig::orientations). On a desktop the kind is recorded and
    // the window is unchanged.
    [[nodiscard]] Orientations orientations() const;
    void orientations(Orientations kind);

    // The icon the system shows for the running program: on Windows the window's and its taskbar button's icon, on
    // Linux the window's, on macOS the Dock tile, on Android the launcher's icon and the program's card among the
    // recent apps, on iOS the home screen's. An icon is one of three things (Icon): the program's own, Icon{}; a
    // built-in icon by name, one the program declares with retropp_add_program's ALTERNATE_ICONS; a picture. Call the
    // setters from a tick, on the main thread.
    //
    // icon(Icon{.name = "night"}), or icon("night"), shows the built-in icon named night, on every platform, from the
    // rendition the build makes of its declared file. On Android the launcher follows within about two seconds and
    // the game keeps running; on iOS the system shows its own alert for the change, a change asked before the app is
    // active (on the first tick, say, or while the alert shows) waits until it is, and icon() follows once the player
    // has dismissed the alert; on the desktop the change is immediate. On Android and iOS the system keeps the icon
    // across launches. icon(picture) shows a picture on the desktop; Android and iOS refuse one. icon(Icon{}) puts the
    // program's own back — on Linux and Windows the one its declaration names (retropp_add_program's ICON), which the
    // window shows from its first frame; on macOS the application's own in the Dock; on Android and iOS the declared
    // icon on the launcher and the home screen.
    //
    // icon() reads the icon shown: Icon{.name = "night"} while a built-in icon shows — on Android and iOS, from the
    // first tick, the one the system kept from the last run; the picture while a picture handed over shows; on Linux
    // and Windows the declared icon's picture while the program's own shows; and Icon{} while the system shows its
    // own. A program that declares no icon has none to put back on Linux and Windows, where the window keeps the
    // picture it shows.
    //
    // Two kinds of icon throw std::invalid_argument and change nothing: a malformed one — a name with a width, a
    // height or pixels, or a picture with a width or height that is not positive or a pixel count other than
    // width × height — and a name the program does not declare, the message naming the ones it does. An icon the
    // system refuses — a picture on a Wayland compositor without the toplevel-icon protocol, or on Android and iOS —
    // is logged with the system's reason and leaves icon() unchanged.
    [[nodiscard]] const Icon& icon() const;
    void icon(const Icon& icon);
    void icon(std::string_view name);  // icon(Icon{.name = std::string{name}})

    // Declare the drag handles: an array of drawn Regions; a mouse press inside any of them drags the
    // window via the OS. One call declares the whole set ({titleBar} — or {titleBar, dockTab} for
    // several handles) and replaces the previous set; an empty set clears it. The regions' shapes are
    // what the hit-test consults; their effects are the drawing side's concern and play no part here.
    void dragHandles(std::span<const Region> regions);
    void dragHandles(std::initializer_list<Region> regions) {
        dragHandles(std::span<const Region>{regions.begin(), regions.size()});
    }
    [[nodiscard]] std::span<const Region> dragHandles() const { return dragRegions_; }

    // Declare the automatic movement: the grab action + the motion sources that drive the window
    // while it is held. One declaration replaces the movement in effect. WindowMovement::None turns
    // automatic movement off — the getter reads none in effect, the same state as never declaring
    // (off is the default). See WindowMovement.
    void autoMove(WindowMovement movement) {
        if (movement.trigger.id >= kMaxActions) {
            movement_.reset();  // a no-trigger movement (None) can never fire — declared off
            return;
        }
        movement_ = std::move(movement);
    }
    [[nodiscard]] const std::optional<WindowMovement>& autoMove() const { return movement_; }

    // Whether a viewport point lies inside any declared drag handle — the predicate the platform's OS
    // hit-test asks (tested at the pixel's center, matching how the drawn region resolves it).
    [[nodiscard]] bool hitsDragRegion(Vec2i viewportPos) const;

    // Platform-internal: WindowedHost calls it once per frame with the fresh sample and the frame
    // period — evaluates the automatic-movement trigger and applies this frame's window motion (whole
    // points; the fractional remainder is banked so slow drags never stall). A game never calls it.
    void update(const InputSample& sample, std::chrono::nanoseconds frameTime);

private:
    static bool dragTestThunk(void* user, Vec2i viewportPos);  // the C-shaped predicate the seam stores

    Platform&                     platform_;
    std::vector<Region>           dragRegions_;  // the declared drag handles
    std::optional<WindowMovement> movement_;
    std::optional<Vec2i>          lastPosition_;    // last value set through position(Vec2i) — the diff base
    std::optional<PixelSize>      lastSize_;        // last value set through size(PixelSize)
    std::optional<bool>           lastFullscreen_;  // last value set through fullscreen(bool)
    std::optional<Orientations>   lastOrientations_;  // last value set through orientations(Orientations)
    std::optional<Icon>           lastIcon_;          // last value set through icon(const Icon&)
    Vec2                          moveRemainder_{};  // sub-point motion carried between frames
};

}  // namespace retropp
