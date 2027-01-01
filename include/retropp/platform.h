#pragma once

#include <array>
#include <chrono>
#include <cstddef>
#include <functional>
#include <thread>

#include "retropp/analog_input.h"
#include "retropp/geometry.h"
#include "retropp/input.h"
#include "retropp/vibration.h"  // MotorLevels — the gamepad output value type
#include "retropp/window.h"     // Window + WindowState — the window surface platform.window() exposes

namespace retropp {

class Platform;

// A per-player gamepad OUTPUT handle. Obtained from platform.gamepad(player), it is a cheap value that
// forwards the declared state to the platform. Vibration is the channel today; LED color and adaptive
// triggers can join it on the same handle. Input and output are named differently on purpose:
// input.player(n) reads device-agnostically, gamepad(n) sends to a specific gamepad (a keyboard has
// nothing to vibrate, so the handle for a non-gamepad slot no-ops).
class GamepadOutput {
public:
    // Declare THIS tick's complete motor state for the pad — strictly declarative and immediate, the
    // same declarative model as renderer.renderFrame(FrameDrawState): resubmit every tick; a tick with
    // no call is silence. The platform diffs the declaration against the last value it flushed to the
    // device and touches the device only on a change (see Platform::flushVibration). A slot with no pad no-ops.
    void vibration(const MotorLevels& levels) const noexcept;  // defined below (needs Platform complete)

private:
    friend class Platform;
    constexpr GamepadOutput(Platform* platform, int player) noexcept
        : platform_(platform), player_(player) {}
    Platform* platform_;
    int       player_;
};

// One refresh of the display, as Platform::waitForRefresh() reports it: when the frame the host is about to
// draw reaches the screen, and the game time that frame covers.
struct Refresh {
    std::chrono::nanoseconds displayAt;    // when the frame about to be drawn reaches the glass, in nowMonotonic()'s clock
    std::chrono::nanoseconds frameTime;    // displayAt minus the previous refresh's: the game time this frame covers
    bool                     fromDisplay;  // the display reported it; false when the platform paced it by timer
};

// The host-OS boundary: window + GPU present + input + lifecycle + the machine's cores and the start
// of a thread, expressed as an abstract seam so the platform's scheduling and input-translation logic
// never depends on a live device. The production implementation is SdlPlatform; tests drive a
// MockPlatform, keeping the windowed-host driver verifiable headlessly. It is to the
// platform what the run loop's injectable Clock is to time — the same seam discipline.
//
// No hardware-register or scanline idioms cross this boundary: input is one sampled
// InputSample (per-slot action state + analog/pointer surface), and a frame is
// presented whole. There are no per-line, per-register, or mid-frame hooks.
class Platform {
public:
    virtual ~Platform() = default;

    // Drain the OS event queue: refresh the input sample and latch a quit request
    // (window-close button or OS quit). Called once per host iteration.
    virtual void pumpEvents() = 0;

    // True once the user has asked to close the window (the OS window-close button / OS quit). A
    // one-shot latch: it becomes true when the close event arrives and stays true until cleared. The
    // windowed host routes it through the run loop's exit guard rather than stopping directly.
    [[nodiscard]] virtual bool quitRequested() const = 0;

    // Clear the quit latch. The windowed host calls this when the exit guard VETOES a window-close, so
    // quitRequested() stops reporting the (already-answered) close — otherwise it would re-raise the
    // exit every frame and the guard could never be answered "No". A backend whose latch is not set
    // no-ops.
    virtual void clearQuitRequest() noexcept = 0;

    // ── Leaving the screen and coming back ──────────────────────────────────────
    // On Android a program leaves the screen — Home, another app, the screen locking — and comes back.
    // When it leaves, the platform parks every machine running on a thread of its own where it stands,
    // writes each keyed machine's battery save to disk and parks audio production, then runs the suspend
    // action over the settled world. When it returns, every machine resumes from where it parked at the
    // hardware's cadence, the resume action runs, and the next refresh is a first frame: it covers no
    // time, so the time away is never owed. Both actions run on the host thread between host frames,
    // where the exit guard runs. On the desktop a program is never suspended and neither action runs; a
    // program with no window (RunLoop::run()) has no platform and no lifecycle.
    using LifecycleAction = std::function<void()>;

    // Register what the game does when the program leaves the screen — an autosave, a note of where it
    // stood. When it runs, every machine is parked and its battery save is on disk; a verb it issues to a
    // parked machine lands at that machine's first step after the program returns. Replaces any action
    // already registered (the exitAction idiom, run_loop.h).
    void suspendAction(LifecycleAction fn);

    // Register what the game does when the program returns to the screen — a pause screen, a held guest.
    // It runs before the next tick and the next refresh, so the first tick after the return sees what it
    // set. Replaces any action already registered.
    void resumeAction(LifecycleAction fn);

    // The input sample as of the most recent pumpEvents(): per player slot, the active action set,
    // per-action values, the analog/pointer surface, and the active-device signal. Cursor is in
    // VIEWPORT pixels (the platform maps against the rect the renderer drew so the coordinate
    // matches what is drawn); the relative quantities (rawDelta, wheel) are this FRAME's accumulated
    // motion, which the run loop sums between ticks. Every finger on a touchscreen is in each slot's
    // analog surface as a Touch, and a gesture a row binds drives its action like any source.
    [[nodiscard]] virtual const InputSample& input() const = 0;

    // Enter / leave relative-pointer (capture) mode: the OS cursor is hidden and confined, and motion
    // arrives as unbounded relative deltas (rawDeltaX/Y) — the authentic rotary-spinner / mouse-look
    // feel. While captured there is no meaningful absolute cursor. A game toggles this per context (on
    // for a spinner level, off for a menu). relativePointer() declares the same mode one tick at a time; a
    // mode set here stands until a declaration or another call changes it, and a declaration ending turns
    // it off. Host-OS-agnostic; a backend without it no-ops. A finger's motion arrives as the same deltas
    // while captured.
    virtual void pointerCaptured(bool captured) = 0;

    // Whether the pointer is currently captured (relative mode).
    [[nodiscard]] virtual bool pointerCaptured() const = 0;

    // Show or hide the host-OS hardware cursor — INDEPENDENTLY of pointer capture. A game that draws
    // its own cursor (a reticle, a paddle the mouse drives) hides the OS arrow while keeping absolute
    // cursor tracking live: analog().cursor and cursorOnScreen still update. This is distinct from
    // pointerCaptured, which hides AND confines the cursor and switches motion to relative-only —
    // the two are orthogonal knobs (a game may hide the cursor without capturing, or capture without
    // caring about visibility). The OS cursor starts visible. cursorHidden() declares the hidden cursor one
    // tick at a time; a state set here stands until a declaration or another call changes it, and a
    // declaration ending shows the cursor. Host-OS-agnostic; a backend without a cursor no-ops.
    virtual void cursorVisible(bool visible) = 0;

    // Whether the host-OS cursor is currently shown (the explicit cursorVisible state, independent
    // of capture).
    [[nodiscard]] virtual bool cursorVisible() const = 0;

    // The window's current drawable size in physical pixels. The renderer reads this
    // each frame to fill the window with the internal viewport; it tracks window
    // resizes (the swapchain is kept sized to the window by the platform). On-screen
    // output itself is the renderer's job — the platform owns the window/device/input,
    // not the drawing.
    [[nodiscard]] virtual PixelSize drawableSize() const = 0;

    // Seam primitive behind Window::size — the window's size in LOGICAL points. Logical points (not
    // physical pixels) so the perceived size is the same on any display density; the drawable the
    // renderer fills is this × the display's pixel density. The OS may clamp a resize to its min/max
    // window size; the read reports the realized size. When the resize lands is as Window::size states. The
    // developer surface is window().size().
    // Host-OS-agnostic — a backend with no resizable window reports its fixed size and no-ops the
    // resize. On Android the window is the screen: a size asked for changes nothing, and the read reports the
    // screen, in pixels — a point is a pixel there.
    [[nodiscard]] virtual PixelSize windowSize() const = 0;
    virtual void windowSize(PixelSize size) = 0;

    // The usable area of the display the window is on, in LOGICAL points (the desktop work area minus
    // OS chrome — menu bar / dock / taskbar). Same units as windowSize, so the scaling logic can
    // pick the largest window scale that fits the screen and never overflow it (see fitWindowScale in
    // geometry.h). A backend without a queryable display returns a safe fallback. On Android it is the safe
    // area's size: the screen less the system bars and the camera cutout.
    [[nodiscard]] virtual PixelSize usableDisplaySize() const = 0;

    // Seam primitive behind Window::fullscreen — OS-native fullscreen. The production platform uses
    // the host's real fullscreen affordance (on macOS a fullscreen Space, not a fake borderless
    // window). Fullscreen does NOT make the window freely resizable; the fill handles the new target
    // size. The developer surface is window().fullscreen().
    // On Android the window is the screen and is fullscreen from the start: the read is true and the set changes
    // nothing.
    virtual void fullscreen(bool enabled) = 0;

    // Whether the platform is currently in fullscreen.
    [[nodiscard]] virtual bool fullscreen() const = 0;

    // Seam primitive behind Window::orientations — which way a phone's screen may turn. The set takes the kind to
    // the OS: on Android Any follows the device under its own rotation lock, and Landscape or Portrait turns the
    // screen to that kind and holds it, either way up. The read reports the kind in force, seeded from
    // WindowConfig::orientations. On a desktop the kind is recorded and the window is unchanged. The developer
    // surface is window().orientations().
    virtual void orientations(Orientations kind) = 0;
    [[nodiscard]] virtual Orientations orientations() const = 0;

    // Suppress (or restore) the native OS window chrome — the title bar / border / decorations the
    // operating system draws around the window. For an app that draws its own chrome (a custom
    // draggable title bar), true removes the OS decorations that would otherwise stack underneath it.
    // The primary path is the startup config (WindowConfig::suppressNativeWindowChrome), which creates
    // the window borderless from the first frame so the native chrome never flashes; this runtime knob
    // flips it live afterward. Noun-submit: the argument overload submits, the argument-free overload
    // reads the current state. Host-OS-agnostic — a backend without decorations no-ops. The production
    // platform uses SDL_SetWindowBordered. On Android the chrome is the system bars: true hides them, and the
    // picture grows into the room they leave at the next frame; false shows them.
    virtual void suppressNativeWindowChrome(bool suppress) = 0;
    [[nodiscard]] virtual bool suppressNativeWindowChrome() const = 0;

    // ── The window surface ────────────────────────────────────────────────────────
    // The one window, as an object: noun setter/getter pairs for position/size/fullscreen/orientations/icon, the
    // drawn drag handles, and the automatic movement. See window.h for the full surface.
    [[nodiscard]] Window& window() noexcept { return window_; }

    // The aggregate window declaration: applies exactly the engaged fields of `s` through the same
    // Window setters; an omitted field is untouched.
    void window(const WindowState& s) {
        if (s.position) window_.position(*s.position);
        if (s.size) window_.size(*s.size);
        if (s.fullscreen) window_.fullscreen(*s.fullscreen);
        if (s.orientations) window_.orientations(*s.orientations);
        if (s.icon) window_.icon(*s.icon);
        if (s.dragHandles) {
            window_.dragHandles(std::span<const Region>{s.dragHandles->data(), s.dragHandles->size()});
        }
        if (s.autoMove) window_.autoMove(*s.autoMove);
    }

    // Seam primitive behind Window::position — the window's on-screen position, its top-left corner,
    // in LOGICAL points (signed, because a window can sit at negative coordinates on a multi-monitor
    // desktop). windowPosition(pos) places the window, handed to the OS as given; windowPosition()
    // reads it. The developer surface is window().position(). Host-OS-agnostic — a backend with no
    // positionable window reports the origin and no-ops the move. On Android the read is the origin and a move
    // changes nothing.
    [[nodiscard]] virtual Vec2i windowPosition() const = 0;
    virtual void windowPosition(Vec2i pos) = 0;

    // Seam primitive behind Window::icon — the icon the system shows for the running program: on Windows the window's
    // and its taskbar button's icon, on Linux the window's, on macOS the Dock tile, on Android the launcher's icon and
    // the program's card among the recent apps, on iOS the home screen's. windowIcon(icon) shows a built-in icon by
    // name, hands a picture over, or, with the empty icon, puts the program's own back; windowIcon() reads the icon
    // shown — the name while a built-in icon shows, the picture while a picture does. A malformed icon and a name the
    // program does not declare throw std::invalid_argument; an icon the system refuses is logged with its reason and
    // leaves the read unchanged. The developer surface is window().icon(). On Android and iOS a picture handed over
    // is refused.
    virtual void windowIcon(const Icon& icon) = 0;
    [[nodiscard]] virtual const Icon& windowIcon() const = 0;

    // ── Drag hit-test ─────────────────────────────────────────────────────────────
    // The predicate behind OS-native window dragging: "does this VIEWPORT point sit in a drag region?"
    // Window registers its shape containment here; the production platform's OS hit-test callback
    // maps an incoming window point → viewport (the same inversion the cursor uses) and asks dragHit(),
    // handing the window to the OS window manager on a hit. The shapes themselves are draw-state
    // vocabulary and never cross this seam — only the predicate does. One stored implementation on the
    // base (the flushVibration model); no predicate registered (the default) = never a hit = an
    // ordinary window. On Android nothing drags the window.
    using DragTest = bool (*)(void* user, Vec2i viewportPos);
    void dragTest(DragTest test, void* user) noexcept {
        dragTest_     = test;
        dragTestUser_ = user;
    }

    // Run the registered predicate against a viewport point (false when none is registered). The
    // production platform's OS hit-test calls this; a test calls it to simulate an OS drag query.
    [[nodiscard]] bool dragHit(Vec2i viewportPos) const {
        return dragTest_ != nullptr && dragTest_(dragTestUser_, viewportPos);
    }

    // ── Frame pacing ────────────────────────────────────────────────────────────
    // The windowed host calls waitForRefresh() once per iteration and advances the world by the frameTime
    // it returns. The three methods before it are what the timer realization in Platform is built from
    // (the deadline arithmetic itself is pure — see pacing.h), and what a backend's own realization may
    // still use.

    // Current monotonic time. Distinct from RunLoop's injected Clock (private to the loop, drives sim
    // ticks) — pacing needs its own read, in the SAME clock domain as sleepPrecise(), to compute the
    // remainder to the next frame deadline; Refresh::displayAt is in this clock. A backend with no clock
    // returns a monotonically increasing value of its choosing (tests inject a controllable one).
    [[nodiscard]] virtual std::chrono::nanoseconds nowMonotonic() const = 0;

    // The refresh period (1 / refresh_rate, in ns) of the display the window is on, or a safe 60 Hz
    // fallback when the rate is unavailable. The timer realization paces to this so the loop runs at the
    // monitor's cadence, and the host hands it to the window's automatic movement. Queried live each
    // iteration (one trivial call per frame) so a window dragged to a different-refresh display re-paces
    // with no event handling.
    [[nodiscard]] virtual std::chrono::nanoseconds displayRefreshPeriod() const = 0;

    // Precise-sleep the calling thread for `duration` (no-op if <= 0). Called by the timer realization of
    // waitForRefresh() for its remainder to the next deadline. The production platform uses a
    // high-resolution sleep; a test platform records the request and does not wait, so the host suite
    // stays instant and deterministic.
    virtual void sleepPrecise(std::chrono::nanoseconds duration) = 0;

    // Blocks until the display is ready for the next frame. The body here paces by timer from the three
    // methods above — the world at the wake; a backend with a display signal overrides it.
    //
    // The timer realization sleeps to a monotonic deadline spaced by displayRefreshPeriod()
    // (nextFrameDeadline, pacing.h) and reports the time it woke as displayAt, with fromDisplay false. The
    // first call anchors the deadline and sleeps nothing; each later call sleeps the rest of a period. A
    // frame's frameTime is the time since the previous refresh — zero on the first call, never negative —
    // so with a zero period (free-running) it is the time between wakes. On Android the first call after
    // the program returns to the screen anchors afresh: it sleeps nothing and its frameTime is zero, so
    // no time away is owed.
    [[nodiscard]] virtual Refresh waitForRefresh();

    // ── Threads ─────────────────────────────────────────────────────────────────
    // What a WorkerPool (worker_pool.h) asks of the host when it is made: how many cores the machine
    // has, and a thread to run each worker on. Both have a body here, so a backend overrides either
    // one only to answer differently; a test platform overrides coreCount() to fix the count.

    // The machine's logical cores, or 0 when the count is unknown. The base answers
    // std::thread::hardware_concurrency().
    [[nodiscard]] virtual std::size_t coreCount() const { return std::thread::hardware_concurrency(); }

    // A thread running `body`, started now. The base answers std::thread(std::move(body)); the caller
    // owns the thread and joins it.
    [[nodiscard]] virtual std::thread startThread(std::function<void()> body) {
        return std::thread(std::move(body));
    }

    // ── Gamepad output ──────────────────────────────────────────────────────────
    // Output to the pad. Input is read via input.player(n); output is declared through this
    // handle. Everything below is device-independent: the per-slot diff lives here so it has ONE
    // implementation, and only emitVibration() — the change that actually reaches the device — is
    // backend-specific (SdlPlatform issues the SDL rumble; a backend without haptics no-ops).

    // The per-player gamepad output handle (vibration today; LED / adaptive-trigger channels later).
    // Slot 0 is the default, so single-player games write gamepad().vibration(...). The index clamps
    // into [0, kMaxPlayers).
    [[nodiscard]] GamepadOutput gamepad(int player = 0) noexcept {
        const int i = player < 0 ? 0 : (player >= kMaxPlayers ? kMaxPlayers - 1 : player);
        return GamepadOutput{this, i};
    }

    // Platform-internal (flushDeclarations runs it, after each advance() that ran ≥ 1 tick): reconcile
    // each slot's declared motor state against the last value flushed to its device and emit ONLY the
    // changes, then clear the per-frame declaration so a later frame with no vibration() call reads as
    // silence. A constant rumble declared every tick therefore costs one emit on the tick it changed,
    // then zero device traffic until it changes again. A ZERO-tick host frame must NOT call this — the
    // game had no tick to declare in, so a held rumble must survive rather than be reset to silence.
    void flushVibration() noexcept {
        for (int i = 0; i < kMaxPlayers; ++i) {
            const auto s = static_cast<std::size_t>(i);
            if (declaredVibration_[s] != lastFlushedVibration_[s]) {
                emitVibration(i, declaredVibration_[s]);
                lastFlushedVibration_[s] = declaredVibration_[s];
            }
            declaredVibration_[s] = MotorLevels{};  // next frame starts silent; re-declared each tick that rumbles
        }
    }

    // ── Typed text ──────────────────────────────────────────────────────────────
    // A tick that reads what the player types says so: textInput(player) declares that this tick reads
    // typed text on that slot, and a tick without the call has it off. The declaration is stored per
    // slot and reconciled by flushDeclarations(), so the operating system's text input starts on the
    // first tick that declares it and stops on the first tick without the call — one call to the
    // backend each way. What was typed is read from InputState::textEntered().

    // This tick reads typed text on `player` (slot 0 by default; the index clamps into [0, kMaxPlayers)).
    // In a host frame that runs several ticks, a call in any of them keeps text input on. Text belongs to
    // the slot the keyboard feeds, so a declaration for another slot changes nothing until the keyboard
    // is assigned to it.
    void textInput(int player = 0) noexcept {
        const int i = player < 0 ? 0 : (player >= kMaxPlayers ? kMaxPlayers - 1 : player);
        declaredText_[static_cast<std::size_t>(i)] = true;
    }

    // Platform-internal (the windowed host calls it after each advance() that ran ≥ 1 tick): reconcile
    // every per-tick declaration — vibration, typed text, the pointer mode and the cursor. Runs
    // flushVibration(), then compares each slot's text declaration with the value last flushed and calls
    // emitTextInput only on a change, then compares the relativePointer() and cursorHidden() declarations
    // with the values last flushed and calls pointerCaptured(bool) / cursorVisible(bool) only on a change.
    // Each declaration is cleared, so a later tick without its call reads as off. A zero-tick host frame
    // does not call it, so a held declaration survives a frame in which the game had no tick to declare in.
    void flushDeclarations() noexcept {
        flushVibration();
        for (int i = 0; i < kMaxPlayers; ++i) {
            const auto s = static_cast<std::size_t>(i);
            if (declaredText_[s] != lastFlushedText_[s]) {
                emitTextInput(i, declaredText_[s]);
                lastFlushedText_[s] = declaredText_[s];
            }
            declaredText_[s] = false;
        }
        if (declaredRelativePointer_ != lastFlushedRelativePointer_) {
            pointerCaptured(declaredRelativePointer_);
            lastFlushedRelativePointer_ = declaredRelativePointer_;
        }
        declaredRelativePointer_ = false;
        if (declaredCursorHidden_ != lastFlushedCursorHidden_) {
            cursorVisible(!declaredCursorHidden_);
            lastFlushedCursorHidden_ = declaredCursorHidden_;
        }
        declaredCursorHidden_ = false;
    }

    // ── Pointer modes, declared per tick ────────────────────────────────────────
    // A tick that reads the pointer as relative motion, or that hides the OS cursor, says so:
    // relativePointer() and cursorHidden() each declare their mode for this tick, and a tick without the
    // call has the mode off. Both modes belong to the window, not to a player slot, and they are
    // independent: a tick declares either, both or neither. flushDeclarations() reconciles each
    // declaration through pointerCaptured(bool) / cursorVisible(bool), calling them only when the
    // declaration changed. A mode set by pointerCaptured(true) or cursorVisible(false) outside any
    // declaration stands until a declaration or another call changes it; a declaration ending turns its
    // mode off, whatever the bool form set before it.

    // This tick reads the pointer as relative motion: the OS cursor is hidden and confined, and motion
    // arrives as unbounded deltas (rawDeltaX/Y). In a host frame that runs several ticks, a call in any of
    // them keeps the mode on.
    void relativePointer() noexcept { declaredRelativePointer_ = true; }

    // This tick hides the OS cursor while absolute tracking stays live: analog().cursor and cursorOnScreen
    // keep updating. In a host frame that runs several ticks, a call in any of them keeps the cursor hidden.
    void cursorHidden() noexcept { declaredCursorHidden_ = true; }

protected:
    // The game's per-tick declaration for a slot, routed here from GamepadOutput::vibration. Stored,
    // not emitted, so a multi-tick host frame lets the last tick's declaration win and flushVibration
    // diffs it. GamepadOutput is the only caller — the surface is gamepad(player).vibration(...).
    void declareVibration(int player, const MotorLevels& levels) noexcept {
        declaredVibration_[static_cast<std::size_t>(player)] = levels;
    }

    // Emit a CHANGED motor state to the actual device — the one imperative hook, called by
    // flushVibration only on a diff (never for an unchanged value, so an implementation need not diff).
    // Default no-op so a backend without haptics silently ignores it; SdlPlatform issues the SDL
    // rumble; a test platform records the flushed value.
    virtual void emitVibration(int player, const MotorLevels& levels) noexcept {
        (void)player;
        (void)levels;
    }

    // Turn text input on or off for a slot — called by flushDeclarations only when the slot's
    // declaration changed, so an implementation need not diff. Default no-op; SdlPlatform starts or
    // stops SDL's text input on its window when the slot is the keyboard's; a test platform records
    // the call.
    virtual void emitTextInput(int player, bool on) noexcept {
        (void)player;
        (void)on;
    }

    // The backend's two reports of the lifecycle: the program has left the screen, with every machine
    // parked, and the program has returned. Each runs the registered action, if one is registered. A
    // backend that never sees the program leave the screen never calls them.
    void enterBackground();
    void enterForeground();

private:
    friend class GamepadOutput;
    friend class SdlPlatform;  // its display realization of waitForRefresh() shares lastRefreshAt_ with the body here
    std::array<MotorLevels, kMaxPlayers> declaredVibration_{};     // this frame's per-slot declaration (reset at flush)
    std::array<MotorLevels, kMaxPlayers> lastFlushedVibration_{};  // last value emitted per slot (the diff base)
    DragTest dragTest_     = nullptr;  // the registered drag predicate (Window's shape containment)
    void*    dragTestUser_ = nullptr;  // its context pointer, handed back on every query
    Window   window_{*this};  // the one window; declared after the drag seam it registers into
    std::array<bool, kMaxPlayers> declaredText_{};     // this frame's per-slot text declaration (reset at flush)
    std::array<bool, kMaxPlayers> lastFlushedText_{};  // last value emitted per slot (the diff base)
    bool declaredRelativePointer_    = false;  // this frame's pointer-mode declaration (reset at flush)
    bool lastFlushedRelativePointer_ = false;  // last value passed to pointerCaptured(bool) by the flush (the diff base)
    bool declaredCursorHidden_       = false;  // this frame's cursor declaration (reset at flush)
    bool lastFlushedCursorHidden_    = false;  // last value passed to cursorVisible(bool) by the flush, inverted (the diff base)
    std::chrono::nanoseconds pacingDeadline_ = std::chrono::nanoseconds::min();  // the timer realization's next deadline (min: no refresh yet)
    std::chrono::nanoseconds lastRefreshAt_  = std::chrono::nanoseconds::min();  // the previous refresh's displayAt (min: no refresh yet)
    LifecycleAction suspendAction_;  // the game's action for the program leaving the screen (empty: none)
    LifecycleAction resumeAction_;   // the game's action for the program returning (empty: none)
};

// Defined here — GamepadOutput must be complete for gamepad() above, and Platform must be complete for
// this forward to declareVibration (a protected member GamepadOutput reaches as a friend).
inline void GamepadOutput::vibration(const MotorLevels& levels) const noexcept {
    platform_->declareVibration(player_, levels);
}

}  // namespace retropp
