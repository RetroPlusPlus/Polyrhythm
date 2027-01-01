#pragma once

#include <array>
#include <chrono>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <SDL3/SDL.h>

#include "retropp/analog_response.h"
#include "retropp/audio.h"
#include "retropp/engine_config.h"
#include "retropp/input.h"
#include "retropp/input_actions.h"
#include "retropp/platform.h"
#include "retropp/touch_response.h"
#include "retropp/virtual_controls.h"

namespace retropp {

namespace detail {
class ControlSampler;
class SourceCapture;
class TouchRecognizer;
class TypingKeys;
struct SdlPlatformTestAccess;  // src/sdl_platform_testing.h — a platform with its window and input, no GPU device

// The display's refresh signal for one window. On macOS it is a CADisplayLink made from the window's
// NSWindow (macOS 14 and later), so it follows the window to whichever display it is on, and on iOS one
// made from the window's screen; it runs on a dedicated thread's run loop, and each callback latches the
// display's target time for the frame being prepared and wakes a waiting wait(). Elsewhere start() returns
// false and wait() returns nothing. The realization is src/sdl_platform_display_link.mm on Apple platforms
// and src/sdl_platform.cpp on the others.
class DisplayLink {
public:
    DisplayLink();
    ~DisplayLink();  // stops the link
    DisplayLink(const DisplayLink&)            = delete;
    DisplayLink& operator=(const DisplayLink&) = delete;

    // Starts the link for the window: true when one runs, false on a macOS before 14, with no window
    // pointer, or when the window gives no link.
    bool start(SDL_Window* window);

    // Invalidates the link and joins its thread. Called before the window is destroyed; a link that is
    // not running is left as it is.
    void stop();

    // Blocks until the display reports a refresh not yet returned, or `timeout` passes. Returns that
    // refresh's target time — when the frame being prepared reaches the screen, in nanoseconds of
    // CACurrentMediaTime()'s clock — or nothing on a timeout or with no link running. Refreshes that went
    // by between two calls are not queued: the latest one is returned.
    [[nodiscard]] std::optional<std::chrono::nanoseconds> wait(std::chrono::nanoseconds timeout);

private:
    struct State;
    std::unique_ptr<State> state_;
};

// How many drawables the window's Metal layer keeps (CAMetalLayer.maximumDrawableCount: 2 or 3). SdlPlatform sets
// 2, so at most one finished frame waits for the screen. The setter returns false for any other count and, like the
// getter's 0, when the window has no Metal view (an input-only platform; a backend other than Metal).
bool setMetalDrawableCount(SDL_Window* window, int count) noexcept;
int  metalDrawableCount(SDL_Window* window) noexcept;

// The platform's live virtual controls (src/virtual_controls.cpp): setControlSampler replaces `slot` with a sampler
// holding a copy of `controls`; controlsOf reads back the value `slot` holds, or an empty one. SdlPlatform::
// virtualControls calls them from this header, so only a program that hands controls to the platform links them.
void                                 setControlSampler(std::unique_ptr<ControlSampler>& slot, const VirtualControls& controls);
[[nodiscard]] const VirtualControls& controlsOf(const std::unique_ptr<ControlSampler>& slot) noexcept;
}

// The production AudioSink: an SDL audio stream on the default playback device. start() opens the
// stream at the requested rate and begins draining the supplied pull on SDL's audio thread (the
// stream callback); stop() destroys it. Stereo signed-16 PCM (matching AudioFrame).
//
// Freely constructible — make one per AudioSystem (an AudioSystem drives one of these). Multiple
// sinks open multiple device streams that the OS mixes, so several AudioSystems (chiptune, PCM, …)
// play at once. Requires SDL audio initialized — SdlPlatform does that in its constructor (SDL_INIT_
// AUDIO); a game has a platform, so this is satisfied by the time it builds an AudioSystem.
class SdlAudioSink final : public AudioSink {
public:
    SdlAudioSink() = default;
    ~SdlAudioSink() override;

    SdlAudioSink(const SdlAudioSink&)            = delete;
    SdlAudioSink& operator=(const SdlAudioSink&) = delete;

    void start(unsigned rate, int channels, AudioPullFn pull) override;
    void stop() override;

private:
    // SDL's audio-thread callback: pull frames, silence-fill underflow, feed the stream.
    static void SDLCALL audioCallback(void* userdata, SDL_AudioStream* stream,
                                      int additionalAmount, int totalAmount);

    SDL_AudioStream* stream_ = nullptr;
    AudioPullFn      pull_;
};

// A connected gamepad as the game sees it: the SDL instance id (the handle for assignGamepad), the
// detected family (glyph selection / family-qualified rows), and the player slot it feeds.
struct GamepadInfo {
    SDL_JoystickID id;
    ControllerType family;
    int            slot;
};

// The production Platform: owns an SDL_Window, an SDL_GPUDevice, and the swapchain
// association. The constructor initializes SDL (video + gamepad + audio), creates the window
// (from the EngineConfig's WindowConfig), acquires the GPU device, and claims the window
// for it; the destructor releases them in reverse order. Single-threaded — every call
// runs on the platform thread.
//
// It owns the window, device, and input — not the drawing. Drawing is the Renderer's
// job: it takes device()/sdlWindow() and submits frames. The swapchain stays sized to the
// window, so drawableSize() reports the current physical size each frame, which the renderer fills
// with the internal viewport.
//
// Input: the platform samples the game's ActionMap (actions) against every connected device
// each pump, producing the per-slot InputSample the host pushes into the run loop. Every device
// feeds player slot 0 by default; assignGamepad/assignKeyboard opt into multiplayer routing. The
// platform never filters what a game maps — an action is active whenever any of its bound sources
// is. While the game declares textInput for the keyboard's slot, a key that types — a character, or
// Backspace, which the text carries as '\b' — is text: it drives no action until it is released, and
// every other key, the mouse and every pad still drive their actions. The virtual controls a game hands over
// (virtualControls) are sources of the map: a finger on a control drives every row that names it.
//
// On a touchscreen every finger is on the seam, the first finger is the pointer — the cursor, the left
// button and the raw delta follow it — and a mouse is never a finger; the gestures a map binds are
// recognized here under the TouchResponse the game hands over.
//
// On Android the platform watches SDL's application events: when the program leaves the screen it parks
// every machine running on a thread of its own, lands each one's battery save and parks audio production
// before SDL blocks the loop, then runs the registered suspend action; when the program returns it opens
// the gate, makes the next refresh one that covers no time and runs the resume action.
//
// On Android the window is the screen: the renderer draws the picture inside the screen's safe area — the
// screen less the system bars and the cutout — and publishes that rect; a size or a position asked for changes
// nothing; the usable display size is the safe area's; the window is fullscreen from the start, and its chrome
// is the system bars, which suppressNativeWindowChrome hides; the screen turns as the device does, or holds the
// kind WindowConfig::orientations names at startup and window().orientations() names during play. A keyboard
// attached to the device is a keyboard, not a pad, and the device's keyboard rises while the keyboard's slot
// declares text input.
class SdlPlatform : public Platform {
public:
    // The canonical startup constructor: window from config.window. The default argument reads
    // EngineConfig::active — the set-once active config (seeded by EngineConfig::setActive(); see
    // engine_config.h) — so a bare `SdlPlatform platform;` inherits the host's configured window.
    // The default arg is evaluated at each call, so it reflects the current `active`.
    explicit SdlPlatform(const EngineConfig& config = EngineConfig::active);
    ~SdlPlatform() override;

    SdlPlatform(const SdlPlatform&)            = delete;
    SdlPlatform& operator=(const SdlPlatform&) = delete;

    void pumpEvents() override;
    [[nodiscard]] bool quitRequested() const override { return quit_; }
    void clearQuitRequest() noexcept override { quit_ = false; }
    [[nodiscard]] const InputSample& input() const override { return sample_; }
    void pointerCaptured(bool captured) override;
    [[nodiscard]] bool pointerCaptured() const override { return pointerCaptured_; }
    void cursorVisible(bool visible) override;
    [[nodiscard]] bool cursorVisible() const override { return cursorVisible_; }
    [[nodiscard]] PixelSize drawableSize() const override;

    // The window size in logical points (SDL_Get/SetWindowSize) and the window's display's usable
    // area in logical points (SDL_GetDisplayUsableBounds) — together they let the output scaling
    // pick the largest window scale that fits the screen. See the Platform seam for units. On Android the window's
    // size is the screen's, and the usable area is the screen's safe area (SDL_GetWindowSafeArea).
    [[nodiscard]] PixelSize windowSize() const override;
    void windowSize(PixelSize size) override;
    [[nodiscard]] PixelSize usableDisplaySize() const override;

    // Native fullscreen via SDL_SetWindowFullscreen with a NULL fullscreen-mode — SDL3's
    // borderless desktop fullscreen, which on macOS is a real fullscreen Space (the
    // platform-native idiom, not a fake borderless window). Does not make the window freely
    // resizable; the renderer's fill handles the new target size. On Android the window is the screen: the read
    // is true and the set changes nothing.
    void fullscreen(bool enabled) override;
    [[nodiscard]] bool fullscreen() const override { return fullscreen_; }

    // The kind the screen may turn to, seeded from WindowConfig::orientations. On Android the set requests it from
    // the activity (Activity.setRequestedOrientation, the request SDL makes for the same kind when the window
    // opens) and sets SDL's orientation hint to match; on a desktop it is recorded. See the Platform seam.
    void orientations(Orientations kind) override;
    [[nodiscard]] Orientations orientations() const override { return orientations_; }

    // Suppress / restore the native OS window chrome at runtime via SDL_SetWindowBordered (bordered =
    // !suppress), tracking the state on success only (mirrors fullscreen). The startup config
    // (WindowConfig::suppressNativeWindowChrome) seeds both the borderless window-creation flag and
    // this tracked state. See the Platform seam for the contract. On Android the chrome is the system bars, hidden
    // through SDL's immersive mode (SDL_SetWindowFullscreen).
    void suppressNativeWindowChrome(bool suppress) override;
    [[nodiscard]] bool suppressNativeWindowChrome() const override { return chromeSuppressed_; }

    // Window placement via SDL_Get/SetWindowPosition (logical points). See the Platform seam for the
    // contract.
    [[nodiscard]] Vec2i windowPosition() const override;
    void windowPosition(Vec2i pos) override;

    // The window's icon. A picture goes to SDL_SetWindowIcon: on Windows the window's and the taskbar button's icon
    // (WM_SETICON), on X11 the window's _NET_WM_ICON, on Wayland the toplevel's icon where the compositor offers
    // xdg_toplevel_icon_v1, on macOS the Dock tile (NSApplication.applicationIconImage); SDL refuses it on Android and
    // iOS. A built-in icon by name is, on Linux and Windows, the 256-pixel rendition the build bakes into the program
    // (detail::alternateIconPng) decoded and handed to SDL_SetWindowIcon; on macOS that rendition's PNG handed to
    // AppKit for the Dock tile (detail::setDockIcon); on Android the launcher's icon, its activity alias enabled
    // through the package manager (detail::androidIcon); on iOS the home screen's, through UIKit
    // (detail::setAlternateIcon), a change asked before the app is active made once it is. The empty icon is the
    // program's declared one on Linux and Windows, which the constructor sets on the window, the Dock's own on macOS,
    // and the declared icon on the launcher and the home screen on Android and iOS. On iOS windowIcon() answers the
    // home screen's icon as UIKit last reported it (detail::alternateIconName), so it follows once iOS has applied a
    // change. See the Platform seam for the contract.
    void windowIcon(const Icon& icon) override;
#if defined(SDL_PLATFORM_IOS)
    [[nodiscard]] const Icon& windowIcon() const override;
#else
    [[nodiscard]] const Icon& windowIcon() const override { return shownIcon_; }
#endif

    // Frame pacing: monotonic time (SDL_GetTicksNS), the live display refresh period
    // (SDL_GetCurrentDisplayMode, 60 Hz fallback), and a precise sleep (SDL_DelayPrecise, guarded
    // > 0). See the Platform seam for the contract; the timer realization's deadline arithmetic lives in
    // pacing.h.
    [[nodiscard]] std::chrono::nanoseconds nowMonotonic() const override;
    [[nodiscard]] std::chrono::nanoseconds displayRefreshPeriod() const override;
    void sleepPrecise(std::chrono::nanoseconds duration) override;

    // The refresh the host waits for. On Metal it first has the renderer take the drawable the next frame draws
    // into (frame_acquire.h), waiting until the display has one free. While the window's display link runs
    // (macOS 14 and later) and the window is shown, it waits for the display's next refresh still to come,
    // however late the link's callback runs: displayAt is the time the display reports for the frame being
    // prepared, frameTime the time since the previous refresh — refreshes the host was too late for are
    // spanned — and fromDisplay is true. A minimized or hidden window, a quarter second with no refresh at all,
    // and a platform with no link take Platform::waitForRefresh()'s timer frame. On Android the first refresh
    // after the program returns to the screen covers no time: its frameTime is zero.
    [[nodiscard]] Refresh waitForRefresh() override;

    // The machine's logical cores (SDL_GetNumLogicalCPUCores), 0 when SDL cannot tell. Threads start
    // through the base Platform::startThread. See the Platform seam for the contract.
    [[nodiscard]] std::size_t coreCount() const override;

    // The live GPU device + window the renderer draws with. Exposed (rather than hidden
    // behind a present method) because the renderer is a separate object that owns the
    // pipeline/viewport and submits frames against this device. SDL types appear here by
    // design (this is the SDL platform).
    [[nodiscard]] SDL_GPUDevice* device() const noexcept { return gpu_; }
    [[nodiscard]] SDL_Window*    sdlWindow() const noexcept { return window_; }

    // The live action bindings: the platform samples whatever value was last handed here, so a game
    // replaces its whole input scheme by editing its own copy and resubmitting it (a rebind screen,
    // a gameplay/menu context switch, a map loaded from a save), a gesture row included. Takes effect at
    // the next pump. With no call the map is empty and no actions are ever reported.
    void actions(const ActionMap& map) { actions_ = map; }
    [[nodiscard]] const ActionMap& actions() const noexcept { return actions_; }

    // The live analog processing: dead-zone + stick gate per input (see analog_response.h). Handed here
    // like the action map — the platform samples whatever was last submitted, so a game changes stick
    // feel (a settings screen, a per-context switch) by resubmitting. With no call the defaults apply
    // (Radial dead-zone, no gate). Takes effect at the next pump. One noun, both directions: the
    // AnalogResponse overload submits, the argument-free overload reads back what is live.
    void analogResponse(const AnalogResponse& response) { analogResponse_ = response; }
    [[nodiscard]] const AnalogResponse& analogResponse() const noexcept { return analogResponse_; }

    // The live touch-gesture thresholds (see touch_response.h), handed here like the analog response: the
    // platform recognizes every gesture under whatever was last submitted, so a game changes the feel of a
    // tap or a swipe by resubmitting. With no call the defaults apply. Takes effect at the next pump. The
    // TouchResponse overload submits; the argument-free overload reads back what is live.
    void touchResponse(const TouchResponse& response) { touchResponse_ = response; }
    [[nodiscard]] const TouchResponse& touchResponse() const noexcept { return touchResponse_; }

    // The live virtual controls (virtual_controls.h), handed here like the action map: each pump the platform places
    // them in the canvas's pixels by the arrangement the canvas's shape selects, tests every finger against them —
    // and, under ControlVisibility::Always, the pointer with the left button — and every row of the map that names a
    // control (VirtualControl, input_actions.h) reads it like any source; a finger that came down on a control drives
    // no gesture. With no call there are no controls, and a program that makes neither call links none of their code.
    // The VirtualControls overload submits; the argument-free overload reads back what is live. Takes effect at the
    // next pump.
    void virtualControls(const VirtualControls& controls) { detail::setControlSampler(controlSampler_, controls); }
    [[nodiscard]] const VirtualControls& virtualControls() const noexcept { return detail::controlsOf(controlSampler_); }

    // Device → player-slot routing. Default: everything feeds slot 0 (single-player games never
    // touch this). assignGamepad routes one connected pad (by its SDL instance id, from
    // connectedGamepads) to a slot; assignKeyboard routes the keyboard+mouse unit. Out-of-range
    // slots clamp into [0, kMaxPlayers). Routing is runtime device state on this platform object —
    // a reconnected pad re-enters at slot 0.
    void assignGamepad(SDL_JoystickID id, int player);
    void assignKeyboard(int player);
    [[nodiscard]] std::vector<GamepadInfo> connectedGamepads() const;

    // Capturing a pressed source — how a controls screen learns which physical input the player
    // presses, bound or not. captureRequest arms a slot and clears its answer; the first press on
    // that slot's devices after the request becomes the answer, and capturedSource reads it — the
    // same value on every call until the slot's next request, empty before a request and while it
    // waits. A press is a down event: a key (repeats are not presses), the left, right or middle
    // mouse button, a pad button by position (padButtonFrom), or a trigger or stick direction rising
    // past its default digital threshold after the live AnalogResponse. Anything already down at the
    // request is not a press. A captured press still drives every action it is bound to. Slots clamp
    // into [0, kMaxPlayers) and capture independently; a key or mouse press belongs to the keyboard's
    // slot, a pad press to the pad's slot. On a touchscreen a press is the gesture the finger made — a tap,
    // a swipe, a long press when its time elapses, a pinch as it passes its threshold; Hold at the lift of a
    // touch that made none — never the left button; it belongs to the keyboard's slot.
    void captureRequest(int player = 0);
    [[nodiscard]] std::optional<CapturedSource> capturedSource(int player = 0) const noexcept;

protected:
    // Issue a CHANGED motor state to every pad routed to `player`. Only pads whose SDL rumble / trigger-
    // rumble capability is present are driven (a slot with no capable pad no-ops). uint8 0–255 → SDL
    // Uint16 via × 257; a held value uses an effectively-infinite duration so it does not time out
    // between changes (the flush re-issues on the next diff). See platform.h flushVibration for the diff.
    void emitVibration(int player, const MotorLevels& levels) noexcept override;

    // Record whether `player` reads typed text and apply it to the window: SDL's text input runs while
    // the slot the keyboard feeds wants it. A slot the keyboard does not feed is remembered and takes
    // effect when assignKeyboard routes the keyboard to it.
    void emitTextInput(int player, bool on) noexcept override;

private:
    struct OpenPad {
        SDL_Gamepad*   handle;
        SDL_JoystickID id;
        ControllerType family;
        int            slot;
    };

    // One finger the pump tracks, in window LOGICAL points.
    struct FingerState {
        TouchId                  id = 0;
        float                    winX = 0.0f;
        float                    winY = 0.0f;
        float                    pressure = 0.0f;
        bool                     began    = false;  // came down in this pump
        bool                     ended    = false;  // lifted in this pump
        bool                     canceled = false;  // the system took the touch
        bool                     pointer  = false;  // took the pointer when it came down
        std::chrono::nanoseconds downAt{};          // its down event's timestamp (SDL_GetTicksNS's clock)
        std::chrono::nanoseconds endedAt{};         // its lift event's timestamp, the same clock
        std::optional<std::size_t> control{};       // the control it came down on, while it is down; none when it
                                                    // came down beside them
    };

    // The pointer's most recent source: the mouse polls its position each pump, a finger does not.
    enum class PointerSource : std::uint8_t { Mouse, Finger };

    // What the platform brings up: everything, or the window and the input alone (no GPU device, no
    // audio) for the internal seam in src/sdl_platform_testing.h.
    enum class Devices : std::uint8_t { All, InputOnly };
    SdlPlatform(const EngineConfig& config, Devices devices);
    friend struct detail::SdlPlatformTestAccess;

    void openGamepad(SDL_JoystickID id);
    void closeGamepad(SDL_JoystickID id);
    void buildSample();

    // Start the window's display link and read offset_; with no link the platform paces by timer.
    void startDisplayLink();

    // Hand one event to the capture: a key or mouse button down, or a pad's button down or axis motion
    // with that pad's current readings. Runs only while a slot waits for a press. A finger event is not
    // forwarded; the capture reads the gestures after the recognizer's update.
    void forwardToCapture(const SDL_Event& event);

    // The four finger events: the finger list, the pointer finger, and the pointer it drives.
    // windowW and windowH are the window's size in logical points, read once per pump.
    void fingerEvent(const SDL_TouchFingerEvent& finger, float windowW, float windowH);

    // Feed the recognizer this pump's fingers and, while a slot waits for a press, hand the capture the
    // gestures it reported.
    void recognizeGestures();

    // The OS draggable-region hit-test, installed once at construction with `this` as the userdata. SDL
    // calls it during event processing with a window-space point; it maps that point → viewport (the same
    // blit inversion the cursor uses) and asks the seam's registered dragTest predicate (dragHit) —
    // DRAGGABLE on a hit, NORMAL otherwise. The predicate registration and the OS query both run on the
    // platform thread, so no locking.
    static SDL_HitTestResult SDLCALL hitTest(SDL_Window* window, const SDL_Point* area, void* data);
#if defined(__ANDROID__)
    // The watch on SDL's application events, installed with `this` as the userdata once the window exists
    // and removed as the destructor's first act. SDL runs it on the host thread inside the event pump, as
    // each event is posted and before SDL blocks the loop. It acts on two: the program about to leave the
    // screen, and the program back on it. Every event stays queued.
    static bool SDLCALL appEvent(void* userdata, SDL_Event* event);
#endif
    void sampleSlot(int slot, const bool* keys,
                    const std::array<std::uint8_t, kMaxActions>& qualifiedMasks);
    // The rect the renderer drew the viewport into this frame (output_rect.h), or — before a first frame is
    // presented, and on a platform with no renderer — the whole-multiple fit of the window's drawable at the
    // startup viewport, placed by the active config's placement, which is what an Integer-mode renderer draws.
    [[nodiscard]] IntRect blitRect() const;
    // The viewport that rect holds: the one the renderer published with it (output_rect.h), or — when it
    // published none — viewport_, the startup viewport. The cursor map and the OS hit-test both invert
    // blitRect() into it.
    [[nodiscard]] PixelSize blitViewport() const;
    // The canvas the virtual controls are placed in: the bounds the renderer published (outputCanvasBounds), or —
    // before a first publish — the viewport's own rect.
    [[nodiscard]] IntRect controlCanvas() const;
    // Whether the virtual controls are live for the fingers: handed over, not empty, and not ControlVisibility::Never.
    [[nodiscard]] bool controlsLive() const noexcept;

    // Start or stop SDL's text input on the window so it matches what the keyboard's slot wants
    // (SDL_StartTextInput / SDL_StopTextInput, called only when the window's state differs).
    void applyTextInput() noexcept;

    SDL_Window*    window_  = nullptr;
    SDL_GPUDevice* gpu_     = nullptr;
    // The startup viewport: what the cursor map inverts into when the renderer has published none.
    PixelSize      viewport_;

    ActionMap            actions_;      // the last-submitted map (a replaceable copy; game owns its value)
    AnalogResponse       analogResponse_;  // the last-submitted analog processing (dead-zone + gate)
    TouchResponse        touchResponse_;   // the last-submitted gesture thresholds
    std::unique_ptr<detail::ControlSampler> controlSampler_;  // the last-submitted virtual controls; none before a call
    std::vector<OpenPad> pads_;         // every connected pad, each routed to a slot
    bool                 rumbleSent_ = false;  // a rumble call has reached a pad; the destructor then waits for its stop
    int                  keyboardSlot_ = 0;  // the slot the keyboard+mouse unit feeds
    InputSample          sample_;       // rebuilt by pumpEvents; served by input()
    std::unique_ptr<detail::SourceCapture> capture_;  // captureRequest / capturedSource

    // ── Per-pump device-activity flags (drive the active-device signal) ──
    bool kbActivityThisPump_ = false;
    bool touchActivityThisPump_ = false;
    std::array<bool, kMaxPlayers>           padActivityThisPump_{};
    std::array<ControllerType, kMaxPlayers> padActivityFamily_{};

    // ── Pointer state (rebuilt by pumpEvents; folded into the keyboard slot's analog) ──
    float frameRawDX_ = 0.0f;   // raw device motion accumulated within THIS pump (reset each pump)
    float frameRawDY_ = 0.0f;
    float frameWheel_ = 0.0f;   // wheel accumulated within this pump
    float mouseWinX_  = 0.0f;   // latest pointer position, window LOGICAL points
    float mouseWinY_  = 0.0f;
    std::uint8_t mouseHeld_ = 0;        // level mask, bit per MouseButton
    bool pointerCaptured_   = false;    // relative (spinner / mouse-look) mode
    PointerSource pointerSource_ = PointerSource::Mouse;

    // ── Touch (every finger the pump saw; folded into the keyboard slot's analog) ──
    std::vector<FingerState>                  fingers_;      // in the order they came down; a lifted one stays for its pump
    std::optional<TouchId>                    pointerFinger_;  // the finger that is the pointer, while one is
    std::unique_ptr<detail::TouchRecognizer>  recognizer_;   // the gestures, from the fingers
    bool cursorVisible_     = true;     // host-OS cursor shown (independent of capture)
    bool fullscreen_ = false;  // current fullscreen state (seeded from config at construction)
    Orientations orientations_ = Orientations::Any;  // the kind in force (seeded from config at construction)
    bool chromeSuppressed_ = false;  // native OS chrome suppressed (seeded from config at construction)
#if defined(SDL_PLATFORM_IOS)
    mutable Icon shownIcon_;         // the named icon the home screen shows, read from UIKit by windowIcon()
#else
    Icon shownIcon_;                 // the icon the system shows, a name or a picture; empty while it shows its own
#endif
    bool quit_       = false;

    // ── Typed text ──
    std::string                   pumpText_;        // UTF-8 from this pump's text events, for the keyboard's slot
    std::array<bool, kMaxPlayers> textWanted_{};    // per slot: the last textInput state flushed to this platform
    SDL_Scancode                  lastKeyDown_ = SDL_SCANCODE_UNKNOWN;  // this pump's latest key down
    std::vector<SDL_Scancode>     pumpTypedKeys_;   // keys whose press produced text this pump
    std::unique_ptr<detail::TypingKeys> typingKeys_;  // the typing keys kept out of the action map while text input is on

    // ── Display pacing ──
    detail::DisplayLink      displayLink_;  // the window's refresh signal (runs on macOS 14 and later)
    std::chrono::nanoseconds offset_{};     // CACurrentMediaTime() minus nowMonotonic(), sampled when the link starts
};

}  // namespace retropp
