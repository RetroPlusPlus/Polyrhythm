# Platform & windowing

The host-OS boundary: the window, the GPU device, the OS event pump, frame pacing, and the lifecycle.
Everything that touches the operating system lives behind one seam so the rest of Polyrhythm never
depends on a live device — plus the startup configuration that drives it all.

```cpp
#include "retropp/platform.h"        // Platform (the abstract seam) — includes the window surface
#include "retropp/sdl_platform.h"    // SdlPlatform (the production implementation)
#include "retropp/window.h"          // Window, WindowState, WindowMovement, MotionSource
#include "retropp/icon.h"            // Icon, iconFrom (the window's icon)
#include "retropp/windowed_host.h"   // WindowedHost (the hosted-mode driver)
#include "retropp/engine_config.h"   // EngineConfig, WindowConfig, EnhancementToggles
```

## Contents

- [The seam: `Platform`](#the-seam-platform)
- [The production platform: `SdlPlatform`](#the-production-platform-sdlplatform)
- [The window: `Window`](#the-window-window)
- [The window on Android: the screen](#the-window-on-android-the-screen)
- [The hosted-mode driver: `WindowedHost`](#the-hosted-mode-driver-windowedhost)
- [Leaving the screen and coming back](#leaving-the-screen-and-coming-back)
- [Frame pacing](#frame-pacing)
- [Startup configuration: `EngineConfig`](#startup-configuration-engineconfig)
- [Where to change things](#where-to-change-things)

## The seam: `Platform`

```cpp
class Platform {
public:
    // Lifecycle + input, once per host iteration.
    virtual void        pumpEvents()           = 0;  // drain OS events, rebuild the input sample
    virtual bool        quitRequested() const  = 0;  // user asked to close the window (a one-shot latch)
    virtual void        clearQuitRequest() noexcept = 0;  // clear the latch (WindowedHost, on an exit Veto)
    void suspendAction(LifecycleAction);   // runs when the program leaves the screen (Android); every machine parked first
    void resumeAction(LifecycleAction);    // runs when it returns, before the next tick
    virtual const InputSample& input() const   = 0;  // per-slot action + analog sample, as of the last pump; every finger, and the gestures a map binds

    // Pointer modes.
    virtual void pointerCaptured(bool) = 0;       // relative (spinner / mouse-look) capture
    virtual bool pointerCaptured() const  = 0;
    virtual void cursorVisible(bool)   = 0;       // show/hide the OS cursor (independent of capture)
    virtual bool cursorVisible() const    = 0;
    void relativePointer() noexcept;   // this tick reads the pointer as relative motion (declared per tick)
    void cursorHidden() noexcept;      // this tick hides the OS cursor (declared per tick)

    // Typed text, declared per tick (see input.md "Typed text").
    void textInput(int player = 0) noexcept;      // this tick reads typed text on that slot

    // The window (full surface in "The window: Window" below).
    Window& window();                     // the window object
    void    window(const WindowState&);   // aggregate declaration: engaged fields applied, omitted untouched

    // Window / display seam primitives — Window fronts position/size/fullscreen/orientations.
    virtual PixelSize drawableSize()      const = 0; // window's physical pixel size, the size the fill covers
    virtual PixelSize windowSize()        const = 0; // the window's size (LOGICAL points); on Android the screen, in pixels
    virtual void      windowSize(PixelSize)     = 0;
    virtual PixelSize usableDisplaySize() const = 0; // display work area (logical), for scale clamping; on Android the safe area
    virtual void      fullscreen(bool)       = 0; // enter/leave OS-native fullscreen; on Android the window is the screen, and reads true
    virtual bool      fullscreen() const      = 0;
    virtual void      orientations(Orientations) = 0; // which way a phone's screen may turn; recorded on a desktop
    virtual Orientations orientations() const = 0;
    virtual void      suppressNativeWindowChrome(bool) = 0; // remove/restore the OS title bar + border; on Android the system bars
    virtual bool      suppressNativeWindowChrome() const = 0;
    virtual Vec2i     windowPosition() const = 0;    // the window's top-left (LOGICAL points, signed); on Android the origin
    virtual void      windowPosition(Vec2i) = 0;     // place it

    // Drag hit-test: Window registers its containment predicate here; the platform's OS hit-test
    // asks dragHit(viewportPos) on every drag query. Shapes never cross the seam — only the predicate.
    using DragTest = bool (*)(void* user, Vec2i viewportPos);
    void dragTest(DragTest test, void* user) noexcept;   // register (stored on the base)
    bool dragHit(Vec2i viewportPos) const;               // run it (false when none registered)

    // Frame pacing (used by WindowedHost — see "Frame pacing" below).
    virtual std::chrono::nanoseconds nowMonotonic()         const = 0;
    virtual std::chrono::nanoseconds displayRefreshPeriod() const = 0;
    virtual void                     sleepPrecise(std::chrono::nanoseconds) = 0;
    virtual Refresh                  waitForRefresh();      // the display's next refresh; the body paces by timer

    // Threads (used by WorkerPool — see "Threads" below). Both have a body on the base.
    virtual std::size_t coreCount() const;                          // logical cores; 0 when unknown
    virtual std::thread startThread(std::function<void()> body);    // a thread running body
};
```

`Platform` is the host-OS abstraction — window + GPU present + input + pacing + lifecycle — expressed as
an interface so Polyrhythm's scheduling and input logic can run with **no live device**. It is to the
platform what the run loop's injectable `Clock` is to time: the same seam discipline. The production
implementation is `SdlPlatform`; tests drive a `MockPlatform`, which keeps the whole windowed-host
interleave (input, pacing included) verifiable headlessly.

No hardware-register or scanline idioms cross this boundary. Input is one sampled `InputSample` —
per player slot, the active action set, per-action values, the analog/pointer surface, and the
active-device signal; a frame is presented whole. There are no per-line, per-register, or mid-frame
hooks.

**Input.** `input()` is the whole sample: the platform translates the game's `ActionMap` (handed over via `SdlPlatform::actions`) against every connected device each pump, per player slot — digital action levels, per-action vector/axis values, the raw pointer/analog surface (cursor mapped into **viewport pixels**, relative motion, wheel, mouse buttons, sticks / triggers, every finger on a touchscreen — the first finger is the pointer), which device last produced input, and the text typed during the pump. `platform.relativePointer()`, declared per tick, switches the pointer to relative (spinner / mouse-look) mode for that tick — the OS cursor is hidden and confined and motion arrives as unbounded deltas; there is no meaningful absolute cursor while captured; `pointerCaptured(true)` sets the same mode outside a tick. `platform.cursorHidden()`, declared per tick, hides the OS cursor **without** capturing (for a game that draws its own reticle while keeping absolute tracking live); `cursorVisible(false)` sets it outside a tick — an independent mode. `textInput(player)` declares, one tick at a time, that the tick reads typed text; the game reads it as `InputState::textEntered()`, and while it is declared a key that types drives no action. Full analog surface in [input.md](input.md).

**Threads.** A `WorkerPool` asks the platform two things when it is made: how many logical cores the
machine has (`coreCount()`, 0 when the host cannot tell), and a thread for each of its workers
(`startThread(body)`, a running thread the pool owns and joins). Both have a body on `Platform` —
`std::thread::hardware_concurrency()` and `std::thread(std::move(body))` — so a backend overrides
either one only to answer differently. `SdlPlatform` answers `coreCount()` from
`SDL_GetNumLogicalCPUCores()`; a test platform overrides it to fix the count:

```cpp
struct FourCores final : MyTestPlatform {    // the game's own Platform for its tests
    std::size_t coreCount() const override { return 4; }
};
FourCores  platform;
WorkerPool pool{platform};                   // 3 workers on any machine the test runs on
```

The pool is described in [worker-pool.md](worker-pool.md).

## The production platform: `SdlPlatform`

```cpp
class SdlPlatform : public Platform {
public:
    explicit SdlPlatform(const EngineConfig& config = EngineConfig::active);

    SDL_GPUDevice* device() const noexcept;      // the live device the Renderer draws with
    SDL_Window*    sdlWindow() const noexcept;   // the live SDL window the Renderer presents into

    PixelSize windowSize() const override;              // the window's size (logical points)
    void      windowSize(PixelSize size) override;      // resize to N× the viewport (logical points)
    PixelSize usableDisplaySize() const override;       // the window's display's usable area (logical)
    void      fullscreen(bool enabled) override;     // native fullscreen (a real macOS Space)
    bool      fullscreen() const override;
    void      orientations(Orientations kind) override;  // on Android the activity's requested orientation
    Orientations orientations() const override;

    void actions(const ActionMap& map);                    // the game's bindings, replaced wholesale
    const ActionMap& actions() const noexcept;

    void assignGamepad(SDL_JoystickID id, int player);        // route a pad to a player slot
    void assignKeyboard(int player);                          // the keyboard+mouse unit is one device
    std::vector<GamepadInfo> connectedGamepads() const;       // {id, family, slot} per connected pad
};
```

The constructor initializes SDL (video + gamepad + audio), **creates the window sized to
`viewport × enhancements.windowScale` logical points, clamped down to fit the display**, acquires the
GPU device, claims the window for it, and sets vsync present. The destructor releases them in reverse
order. It is single-threaded — every call runs on the platform thread.

The default constructor argument is `EngineConfig::active` (the set-once active config — see
[`EngineConfig`](#startup-configuration-engineconfig) below), so a bare `SdlPlatform platform;` opens
the window the host configured. With no `setActive()` call, `active` is the faithful Game Boy Color
baseline.

**It owns the window, device, and input — not the drawing.** Drawing is the `Renderer`'s job: the
renderer takes `device()` / `sdlWindow()` and submits frames against them (see [rendering.md](rendering.md)).
The platform hands out the live device rather than hiding it behind a `present()` method, so the
renderer owns the pipeline and viewport independently. SDL types appear in this header by design (this
is the SDL platform).

**Input.** The platform samples the game's `ActionMap` against every connected device each pump —
nothing is filtered; any bound source sets its action, and with no `actions` call no actions are
reported. Bindings target device classes ("a pad's south button"), so a pad connect/disconnect/swap
needs no re-registration: the platform opens every pad, detects each one's family, and resolves the
printed-letter aliases and family-qualified rows against it at sample time. Every device feeds
player slot 0 until `assignGamepad` / `assignKeyboard` routes it elsewhere. See
[input.md](input.md) for the whole binding surface.

**Window scale.** The presentation scale is *window size*, expressed as an integer multiple of the viewport in **logical points**: the window opens at `viewport × enhancements.windowScale` (default **4×**), and the renderer auto-fills it crisply. Logical points (not physical pixels) keep the perceived size the same on any display density — "4×" reads the same on a Retina laptop and a 1080p monitor. The size is always **clamped down to fit the usable display** (`fitWindowScale` in [geometry.h](rendering.md), fed by `usableDisplaySize()`), so even a large viewport never opens a window bigger than the screen — it steps down to the nearest ratio that fits (floor 1×). At runtime, `window().size(viewport × N)` resizes to a new scale; a settings menu computes the clamped `N` the same way and calls it. Called in a tick, the window takes the new size once the frame drawn from that tick is submitted, so the frame drawn from the next tick is the first in the resized window — together with a picture size set in the same tick through `Renderer::viewport` ([rendering.md](rendering.md#the-internal-viewport-viewportresolution)). While the window changes size, the last frame drawn into it stays at its own size, pinned to the top-left corner, the corner a resize leaves in place. A window no renderer draws takes the size at the platform's next event pump. On Android the window is the screen and `windowScale` has no effect: the screen's size is given, and the fill picks the scale its safe area fits.

Under `ScaleMode::Fractional` (`enhancements.scale`, or `Renderer::scaleMode` at runtime) the window may be any size: the renderer fills it at the largest scale that fits, whole or not, with the pixel aspect applied (`enhancements.pixelAspect`) — see [rendering.md](rendering.md#filling-the-window-scalemode).

**Native fullscreen.** `fullscreen(true)` puts the window into the host's *real* fullscreen affordance — on macOS a fullscreen Space, elsewhere a borderless desktop fill — via `SDL_SetWindowFullscreen` (the platform-native idiom, not a fake borderless window). It does **not** make the window freely resizable; the renderer's fill absorbs the new target size with no renderer change. `EngineConfig::enhancements.fullscreen` is applied once at construction (default windowed), and the toggle is runtime-dynamic thereafter. `fullscreen()` reports the current state. On Android the window is the screen and is fullscreen from the start: `fullscreen()` reads true, and the set changes nothing.

**Native window chrome.** By default the OS draws its native chrome around the window — the title bar, border, and decorations. An app that draws its *own* chrome (a custom draggable title bar) wants the OS chrome gone so the two don't stack. Set `EngineConfig::window.suppressNativeWindowChrome = true` and the window is created **borderless from the first frame** (`SDL_WINDOW_BORDERLESS` is OR-ed into the creation flags — never applied after the fact, so the native decorations never flash at launch). The runtime knob `suppressNativeWindowChrome(bool)` flips it live afterward (`SDL_SetWindowBordered`), and the argument-free `suppressNativeWindowChrome()` reads the current state — a noun that submits and reads, no `set` verb. Making the custom bar actually drag the window is the [window](#the-window-window)'s job — declare the drawn bar a drag handle and the OS drags the window by it. On Android the chrome is the system bars: `suppressNativeWindowChrome(true)` hides them, and the picture grows into the room they leave at the next frame; `WindowConfig::suppressNativeWindowChrome` hides them from the first frame. The bars are shown until a game hides them.

## The window: `Window`

```cpp
// platform.window() — the one window, as an object. Noun setter/getter pairs; a setter is a no-op
// unless its value differs from the last one set.
class Window {
public:
    Vec2i     position() const;    void position(Vec2i);      // top-left (LOGICAL points, signed)
    PixelSize size() const;        void size(PixelSize);      // window size (LOGICAL points)
    bool      fullscreen() const;  void fullscreen(bool);     // OS-native fullscreen
    Orientations orientations() const;  void orientations(Orientations);  // which way a phone's screen may turn
    const Icon& icon() const;      void icon(const Icon&);    // the icon the system shows for the program
                                   void icon(std::string_view name);  // icon(Icon{.name = std::string{name}})

    void dragHandles(std::span<const Region>);                // drawn Regions the OS drags the window by
    void dragHandles(std::initializer_list<Region>);          //   ({titleBar} / {titleBar, dockTab})
    std::span<const Region> dragHandles() const;

    void autoMove(WindowMovement);                            // the input-driven drag; None turns it off
    const std::optional<WindowMovement>& autoMove() const;    // the movement in effect (nullopt = none)
};

struct WindowMovement {
    ActionRef                 trigger;   // the game action that means "grab the window" (any game enum)
    std::vector<MotionSource> motion = {MotionSource::Pointer, MotionSource::LeftStick,
                                        MotionSource::Dpad};

    static const WindowMovement None;    // no movement — declare it to turn automatic movement off
};

enum class MotionSource : std::uint8_t { Pointer, LeftStick, RightStick, Dpad };

struct WindowState {                     // the aggregate declaration — platform.window(WindowState{...})
    std::optional<Vec2i>               position;
    std::optional<PixelSize>           size;
    std::optional<bool>                fullscreen;
    std::optional<Orientations>        orientations;
    std::optional<Icon>                icon;
    std::optional<std::vector<Region>> dragHandles;
    std::optional<WindowMovement>      autoMove;
};
```

The window is an object on the platform: `platform.window()` returns it, and everything about the window — placement, size, fullscreen, orientation, its icon, drag handles, input-driven movement — reads and writes through it (Polyrhythm is single-window by design; multiple windows are separate renderers). Making a borderless window fully movable is two lines:

```cpp
platform.window().dragHandles({titleBar});               // the drawn bar IS the drag handle
platform.window().autoMove({.trigger = Action::Grab});   // any input can drag it too
```

**Setters apply only on change.** Each setter compares its value against the last one set through
this surface — the same value again is a no-op, with no OS call. The platform never re-asserts window
state on its own, so restating a value never fights a native drag or a user resize: declare
`position({40, 40})`, let the user drag the window elsewhere, declare `position({40, 40})` again —
the window stays where the user put it. Only a new value moves it.

**The aggregate form.** `platform.window(WindowState{...})` declares several fields in one value:
every engaged field is applied through the matching setter, every omitted field is untouched.
`WindowState{.size = PixelSize{640, 480}, .fullscreen = false}` sizes and windows the app and touches
nothing else.

**Native drag — `dragHandles`.** A drag handle is a drawn `Region`: build the title bar as a
`Region`, draw it in the frame, and declare the same value here. A real mouse press inside any declared
region hands the window to the OS window manager, which performs the drag natively (`SDL_SetWindowHitTest`
under the hood — pixel-perfect, zero per-frame work). The handle and the painted bar agree to the
pixel by construction; containment matches the drawn region exactly, curved boundaries included
(`hitsDragRegion` is the predicate, tested at the pixel's center — the platform's `dragHit` asks it on
every OS drag query). One call declares the whole set and replaces the previous one; an empty set
clears it. Pairs naturally with a borderless window (`suppressNativeWindowChrome`).

**Automatic movement — `autoMove`.** The path for input the OS cannot drag by: while the declared
`trigger` action is held, the window follows the declared `MotionSource` set — the pointer's raw
delta 1:1, a stick's deflection and the d-pad's unit vector at a fixed per-second rate, so drag speed
is identical on any display refresh; fractional motion carries across frames, so slow drags never
stall. This is how a gamepad-driven interface drags a window (a stick cursor plus a button "click").
The `motion` field is the complete set: specifying it replaces the default wholesale, so
`{MotionSource::Dpad}` means the mouse does not drive this drag, and a stick-cursor UI names the
stick the cursor is NOT on. All sources are window-independent quantities — following them cannot
feedback-jitter. `WindowMovement::None` declares the movement off — the getter reads none in effect,
the same state as never declaring (off is the default). The host drives the movement once per frame
through an internal `update()`; a game never calls it.

**Placement, size, fullscreen, orientation — the noun pairs.** `position` is the window's top-left in logical points, signed (a window legitimately sits at negative coordinates on a multi-monitor desktop): declare it to center on launch, snap, or restore a saved position; read it for where the window actually is. `size` is the window's size in logical points — the read reflects user resizes and OS clamps. `fullscreen` enters and leaves the OS-native fullscreen. `orientations` is which way a phone's screen may turn, read as the kind in force; on a desktop the kind is recorded and the window keeps its shape ([§ The window on Android: the screen](#the-window-on-android-the-screen)). A game that wants to drive movement itself reads the inputs and writes `position` per tick — the same drag `autoMove` serves, written by hand.

**The icon.** `icon` is the icon the system shows for the running program: on Windows the window's icon and its taskbar button, on Linux the window's icon, on macOS the Dock tile while the program runs, on Android the launcher's icon and the program's card among the recent apps, and on iOS the home-screen icon. An `Icon` (`retropp/icon.h`) is a value, one of three things: the program's own, `Icon{}`; a named icon, `Icon{.name = "night"}`, one the program declares with `retropp_add_program`'s `ALTERNATE_ICONS` ([build-and-consume.md § Declaring a program](build-and-consume.md#declaring-a-program)); and a picture, `width` × `height` pixels of `Rgba8`, row-major from the top-left, with straight alpha, which `iconFrom` makes from a decoded PNG:

```cpp
platform.window().icon("night");                                                      // the named icon night
platform.window().icon(Icon{.name = "night"});                                        // the same call, written out
platform.window().icon(iconFrom(loadPng(assetPath("art/badge.png"))));                // a picture from a file
platform.window().icon(Icon{.width = 32, .height = 32, .pixels = std::move(pixels)});  // one the game drew
platform.window().icon(Icon{});                                                       // the program's own icon back
const Icon& shown = platform.window().icon();                                         // what the system shows
if (shown.name == "night") { /* … */ }                                                // the named icon night shows
platform.window(WindowState{.icon = badge});                                          // the aggregate form
```

A named icon shows on every platform, from the rendition the build makes of its file. On the desktop the change is immediate. On Android the launcher's icon and the recents card follow within about two seconds, and the game keeps running. On iOS the system shows its own alert for each change; a change asked before the app is active — on the first tick, or while the alert shows — waits until it is, and `icon()` names the new icon once the player has dismissed the alert. Android and iOS keep the icon across launches, and from the first tick `icon()` reads the one the system kept from the last run, so a game reads which icon it runs under. A name the program does not declare throws `std::invalid_argument`, the message naming the ones it does, and changes nothing.

`Icon{}`, the empty icon, is the program's own: on Linux and Windows the icon its declaration names (`ICON`), which the window shows from its first frame; on macOS the application's own in the Dock; on Android and iOS the declared icon on the launcher and the home screen. At a call it is written `Icon{}`: the braces alone, `icon({})`, fit both setters and do not compile. `icon()` reads the icon shown: `Icon{.name = "night"}` while a named icon shows, with no pixels; the picture while a picture handed over shows; on Linux and Windows the declared icon's picture while the program's own shows; and `Icon{}` while the system shows its own. A program that declares no icon has none to put back on Linux and Windows, and there the window keeps the picture it shows. Call the setters from a tick, on the main thread.

A malformed icon throws `std::invalid_argument` and changes nothing: a name that comes with a width, a height or pixels, and a picture whose width or height is not positive or whose pixel count is not width × height. An icon the system refuses is logged with the system's reason and leaves `icon()` as it was: a Wayland compositor without the `xdg_toplevel_icon_v1` protocol refuses every picture, and so do Android and iOS, where a game changes its icon by name. `iconFrom` reads an RGBA image by the high byte of each 16-bit channel, an indexed image through its palette and a grayscale image as its gray level, opaque; an index past the palette throws `std::invalid_argument` naming it.

See `examples/window_drag` (native drag + automatic movement, and a toggle between the automatic drag and the same drag hand-written over `position`), `examples/Numberator` (the painted classic-Mac title bar declared draggable) and `examples/program_icon` (the icon in the next of six color pairs every second, the window drawing the icon the system shows, R putting the program's own back, and N or a tap on a touchscreen stepping through its two named icons).

**High-DPI.** The window is created with `SDL_WINDOW_HIGH_PIXEL_DENSITY`, so on a Retina/HiDPI display its drawable is the true physical pixel resolution. `drawableSize()` reports physical pixels and the renderer fills in physical pixels, so the art renders crisp at native resolution automatically (the fill reads the larger drawable). See [rendering.md](rendering.md). On Android a point is a pixel: the window's size and its drawable are the same number, and the picture is drawn at the scale the screen's safe area fits.

## The window on Android: the screen

```cpp
// The same lines on every platform; on Android each answers the screen.
const EngineConfig config{
    .identity = {.organization = "Studio", .application = "game"},
    .window   = {.orientations = Orientations::Any},  // the kind at startup; window().orientations() changes it during play
    .viewport = ViewportResolution::GameBoyColor,
};
EngineConfig::setActive(config);
SdlPlatform platform;                                    // the window is the screen; the picture fits its safe area
platform.suppressNativeWindowChrome(true);               // the system bars hide; the picture grows into their room
platform.window().fullscreen(true);                      // changes nothing: fullscreen() reads true
const PixelSize usable = platform.usableDisplaySize();   // the safe area's size
platform.window().size({640, 576});                      // changes nothing; size() reads the screen
platform.window().orientations(Orientations::Landscape); // the screen turns wide and holds; Any lets it follow the device
// in a tick: in.cursor(); in.touches();  // the first finger is the pointer; every finger, in the picture's pixels, through the rect inside the safe area
```

On Android the window is the screen. Its size is the screen's and is given; a size asked for through `window().size` changes nothing and the read reports the screen; the position is the origin and a move changes nothing; nothing drags it; it is fullscreen from the start, `fullscreen()` reads true and `window().fullscreen` changes nothing.

The picture is drawn inside the screen's safe area — the screen less the system bars and the camera cutout — placed under the scale mode — centered, at the top of a portrait screen, or exactly ([rendering.md § The canvas](rendering.md#the-canvas)) — the band outside it bars, or the room the engine's virtual controls take when the canvas reaches the output, so nothing the OS draws covers the picture, and the pointer and every finger map into the picture through the rect the renderer publishes — the first finger is the pointer, every finger is in `touches()`, and a gesture a map binds drives its action ([input.md § Touch](input.md#touch)). Handed to the platform, the controls are placed by the screen's shape and driven by the fingers ([input.md § Virtual controls](input.md#virtual-controls)). A keyboard attached to the device is a keyboard — its arrows are the arrow keys and it is not in `connectedGamepads()` — and the device's own keyboard rises while a tick declares `textInput` ([input.md § Typed text](input.md#typed-text)). The gesture bands at the screen's edges are part of the picture's area: they are drawn in and tapped like the rest of the screen, and only a swipe that starts in one is the system's. `usableDisplaySize()` is the safe area's size. A point is a pixel, and `windowScale` has no effect.

The fill is `ScaleMode::Fractional` unless a game sets another: the picture is drawn at the largest scale that fits the safe area, whole or not, and reaches its edges on the axis that binds. `enhancements.scale = ScaleMode::Integer`, or `renderer.scaleMode(ScaleMode::Integer)` during play, draws it at the largest whole multiple that fits ([rendering.md § Filling the window](rendering.md#filling-the-window-scalemode)).

The system bars are the window's chrome: `suppressNativeWindowChrome(true)` hides them, and the picture grows into the room they leave at the next frame; `suppressNativeWindowChrome()` reads it; `WindowConfig::suppressNativeWindowChrome` hides them from the first frame; the bars are shown until a game hides them.

The screen turns as the device does, under the device's own rotation lock; `WindowConfig::orientations` holds one kind — `Orientations::Landscape` or `Orientations::Portrait`, either way up — and the default, `Orientations::Any`, follows the device. The config's kind is the one in force when the window opens: `window().orientations(kind)` changes it during play, the screen turning at the next event pump, and `window().orientations()` reads the kind in force. A game that plays in either shape with one player and needs the wide screen with two sets `Orientations::Landscape` when the second player joins and `Orientations::Any` when that player leaves. A rotation lands as a resize: the picture is drawn in the screen's new shape at the next frame, placed by the rule, and the canvas follows it. A picture whose shape changes during play through `Renderer::viewport` is drawn in the screen as it is, placed by the rule.

See `examples/mobile/common/safe_area` (the bordered picture with the window's size, the usable display size and the picture's rect and the fill written on it; a tap on the lines switches the fill, a tap elsewhere hides and shows the chrome).

## The hosted-mode driver: `WindowedHost`

```cpp
class WindowedHost {
public:
    WindowedHost(RunLoop& loop, Platform& platform) noexcept;
    void run();   // wait for the refresh → pump → push input → advance, until an exit resolves
};
```

`WindowedHost` is the windowed replacement for the run loop's headless `run()`. It owns nothing and
depends only on the two abstractions — a `RunLoop` and a `Platform` — so the whole interleave is
unit-testable against a `MockPlatform` with no live window or GPU device.

Each iteration:

1. `waitForRefresh()` — wait for the display's next refresh ([Frame pacing](#frame-pacing)).
2. `pumpEvents()` — drain OS events and rebuild the input sample.
3. push the platform's current input into the loop: `setRawInput(platform.input())` — per-slot
   actions, values, and analog/pointer in one sample.
4. `advance(refresh.frameTime)` the simulation once by the game time the refresh covers. The present happens *inside* `advance` via the consumer's render callback, so the run loop's "render once per advance with `alpha`" contract holds — the host owns only the scheduling.

The OS window-close button is unioned into the run loop's exit request, so it runs the loop's close-out
guard like a programmatic quit. A guard that vetoes the close clears the platform's quit latch
(`clearQuitRequest()`) and the app keeps running; otherwise the loop stops when the exit resolves
(`RunLoop::exitResolved()`). See the exit surface in
[run-loop-and-timing.md](run-loop-and-timing.md#exiting-the-application). A typical `main()` is just:
construct config → clock → loop → platform → renderer, wire the loop's tick/render callbacks, then
`WindowedHost{loop, platform}.run();`.

The host also drives the platform's [window](#the-window-window) once per frame — unconditionally,
since the pointer's raw delta is per-pump and a zero-tick frame must not drop automatic-movement
drag motion. A game without interactive window behavior never notices.

## Leaving the screen and coming back

A game registers what it does when the program leaves the screen and when it comes back, beside the exit guard:

```cpp
SdlPlatform platform;
Vm          machine{VMPlatform::GameBoyColor, VmConfig{.key = "adventure", .video = true}};
std::vector<std::uint8_t> snapshot;
bool                      paused = false;

platform.suspendAction([&] {      // every machine is parked and its battery save is on disk
    snapshot = machine.state();   // the machine exactly as it stands
});
platform.resumeAction([&] {       // back on the screen; nothing is owed for the time away
    machine.speed(0, 1);          // hold the guest behind a pause screen until the player presses
    paused = true;
});
loop.exitAction([&] { return ExitVerdict::Proceed; });
machine.run();
WindowedHost{loop, platform}.run();
```

On Android, when the program leaves the screen — Home, another app, the screen locking — the platform parks every machine running on a thread of its own where it stands, writes each keyed machine's battery save to disk, parks audio production, and runs the suspend action; SDL then holds the loop until the program returns. Nothing steps while the program is off the screen. When it returns, every machine resumes from where it parked at the hardware's cadence, the resume action runs, and the next refresh covers no time, so the loop owes nothing for the time away either; the next tick follows.

Both actions run on the host thread, inside the event pump, between host frames — where the exit guard runs — so the world they see is settled. A verb the suspend action issues to a parked machine lands at that machine's first step after the program returns, as a verb to a running machine lands at its next step. A machine advanced by the game's tick (`Vm::Advance::OnTick`) has no thread of its own and stands still with the loop. Each registration replaces the action registered before it.

A program on the desktop is never suspended and neither action runs; a program with no window (`RunLoop::run()`) has no platform and no lifecycle. When Android ends the program, the loop receives the quit as it receives the window's close button, the exit guard runs, and `main` returns within the second Android allows.

## Frame pacing

`WindowedHost` calls `Platform::waitForRefresh()` at the top of every iteration and advances the world by the `frameTime` it returns — the game time between the display's refreshes — so the host draws one frame per refresh.

```cpp
struct Refresh {
    std::chrono::nanoseconds displayAt;    // when the frame about to be drawn reaches the glass, in nowMonotonic()'s clock
    std::chrono::nanoseconds frameTime;    // displayAt minus the previous refresh's: the game time this frame covers
    bool                     fromDisplay;  // the display reported it; false when the platform paced it by timer
};
```

On macOS 14 and later and on iOS, `SdlPlatform` takes each refresh from a display link for its window (`CADisplayLink`, from the window's `NSWindow` on macOS and from the window's screen on iOS): the frame is placed at the time the display shows it, `fromDisplay` is `true`, and on macOS a window dragged to a display with a different refresh rate re-paces on its own. Before each wait the renderer takes the drawable the frame draws into, and the window keeps two drawables, so at most one finished frame waits for the screen and the time from input to screen is one refresh. On every other platform, and for a minimized or hidden window, the body on `Platform` paces by timer: it sleeps to a monotonic deadline spaced by the refresh period (`nextFrameDeadline`, pure, in `pacing.h`) and places the frame at its wake. On Android the first refresh after the program returns to the screen covers no time: the timer anchors afresh, so its `frameTime` is zero ([Leaving the screen and coming back](#leaving-the-screen-and-coming-back)).

The timer body is built from three `Platform` methods: `nowMonotonic()` (current monotonic time, same clock domain as the sleep), `displayRefreshPeriod()` (queried live each iteration, so dragging the window to a different-refresh monitor re-paces with no event handling; 60 Hz fallback), and `sleepPrecise()` (high-resolution sleep, no-op when ≤ 0). A backend with a display signal overrides `waitForRefresh()`. This is presentation pacing only; the sim's own catch-up clamp is `kMaxFrameTime`. The full rules are in [run-loop-and-timing.md](run-loop-and-timing.md#frame-pacing).

## Startup configuration: `EngineConfig`

```cpp
struct WindowConfig {
    std::string title = "Polyrhythm";   // the window SIZE comes from windowScale × viewport
    bool suppressNativeWindowChrome = false;  // open borderless — no OS title bar/border (from frame one)
    Orientations orientations = Orientations::Any;  // the kind at startup: Any follows the device, Landscape /
                                                    // Portrait hold that kind; window().orientations() changes it
};

struct EnhancementToggles {        // faithful defaults at a sensible window size
    int          windowScale = 4;                      // window = viewport × this (LOGICAL points),
                                                       // clamped down to fit the display
    bool         fullscreen  = false;                  // native OS fullscreen toggle
    SamplingMode sampling    = SamplingMode::Nearest;  // blit sampler: Nearest (faithful) / Bilinear
    ScaleMode    scale       = ScaleMode::Integer;     // the fill: whole multiples / the largest scale that fits;
                                                       // on Android the default is ScaleMode::Fractional
    PixelAspect  pixelAspect = PixelAspect::Square;    // a viewport pixel's shape on the display, under Fractional
    Canvas       canvas      = Canvas::Picture;        // what the frame covers: the picture, or the whole output
    PicturePlacement picturePlacement = PicturePlacement::Auto;  // where the picture lands in the output
};

struct EngineConfig {
    AppIdentity        identity{};                       // REQUIRED — setActive refuses it empty; first member
    WindowConfig       window{};
    ViewportResolution viewport     = ViewportResolution::GameBoyColor;  // 160×144 internal
    TimingProfile      timing       = TimingProfile::GameBoyColor;
    EnhancementToggles enhancements{};
    bool               interpolation  = true;                     // automatic render interpolation (rendering.md)
    EvaluationGrid     evaluationGrid = EvaluationGrid::Viewport; // analytic-path evaluation grid (rendering.md)
    std::filesystem::path assetRoot{};                            // runtime base for LoadFromPath assets;
                                                                  // empty = the executable directory
                                                                  // (assets-and-embedding.md)
    std::optional<std::size_t> workers{};                         // a WorkerPool's worker count; unset =
                                                                  // the machine decides (worker-pool.md)

    static EngineConfig active;                          // the set-once active config
    static void setActive(const EngineConfig& config);   // store it + seed the platform defaults
};
```

`EngineConfig` is the single value bundle a host hands the platform at startup — window + internal
viewport + render timing + enhancement toggles + the application identity. It holds
**platform-agnostic value types only** (no live device handles): the platform reads `window`, the
renderer reads `viewport`, the run loop reads `timing`, a worker pool reads `workers`, and a
default-constructed `SaveStore` reads the identity ([persistence.md](persistence.md)). Input carries no config field — the game's
`ActionMap` is a value handed to the platform directly (`SdlPlatform::actions`; see
[input.md](input.md)).

Every field defaults to the faithful Game Boy Color baseline — override only what you mean to
change — with one exception: **the identity is required.** Every program declares who it is
(organization + application) before it starts, exactly as every major platform demands of a
project; the identity also names the per-user save directory.

```cpp
EngineConfig config{
    .identity = {.organization = "MyStudio", .application = "My Game"},
    .window   = {.title = "My Game"}};
// everything else = faithful GBC
```

**`setActive` — the one-call startup.** `EngineConfig::setActive(config)` requires the identity
(it throws `std::invalid_argument` when either field is empty), stores the config as
`EngineConfig::active` **and** seeds its per-type defaults from it, so the bare
constructors inherit the configuration without you threading fields to each one:

```cpp
EngineConfig::setActive(config);   // do this once at startup
SdlPlatform platform;              // reads EngineConfig::active (window)
RunLoop     loop{clock};           // uses the timing setActive seeded
Renderer    renderer{platform.device(), platform.window()};  // uses the viewport setActive seeded
```

Concretely, `setActive` seeds these process-wide defaults from the config (what the bare constructors read):

- **`config.timing`** → `RunLoop::defaultTiming`, `AnimationPlayer::defaultTiming`, every interpolable
  `TweenPlayer<T>::defaultTiming` (`float`/`Vec2`/`Vec3`/`Vec4`), `PathWalker::defaultTiming`,
  `SpritePath::defaultTiming`.
- **renderer fields** → `Renderer::defaultViewport` (`config.viewport`), `defaultSamplingMode` (`config.enhancements.sampling`), `defaultScaleMode` (`config.enhancements.scale`), `defaultPixelAspect` (`config.enhancements.pixelAspect`), `defaultCanvas` (`config.enhancements.canvas`), `defaultPicturePlacement` (`config.enhancements.picturePlacement`), `defaultInterpolation` (`config.interpolation`), `defaultEvaluationGrid` (`config.evaluationGrid`).
- **`config.identity`** → `SaveStore::defaultIdentity` ([persistence.md](persistence.md)).
- **`config.assetRoot`** → the asset root, resolved to an absolute path once (a relative/empty root joins onto the executable directory — on Android it stays relative, the APK's asset tree — an absolute one is used as-is) so every LoadFromPath asset resolves against that one root ([assets-and-embedding.md](assets-and-embedding.md)).
- **`config.workers`** → `WorkerPool::defaultWorkers`, the worker count of a `WorkerPool` made without
  one. Unset, the pool takes its count from the machine; a value is used as given, zero included, and
  at zero every batch runs on the thread that collects it ([worker-pool.md](worker-pool.md)).
- **`config.portable`** → `PortableInstall::active`, the placement every store rooted by default resolves
  under: the per-user directory, or a directory named for the application beside it
  ([persistence.md](persistence.md#a-portable-install)).

Threading the fields explicitly still works and overrides the defaults per object —
`SdlPlatform{config}`, `RunLoop{clock, config.timing}`, `Renderer{dev, win, config.viewport}`,
`WorkerPool{platform, count}` — so a program that needs two differently-configured objects can still
construct them directly.

**Dynamic vs startup.** `timing` and `workers` are consumed once at construction (startup-only). `window.orientations` seeds the kind in force, and `window().orientations()` changes it during play. `viewport` seeds `Renderer::defaultViewport`, and `Renderer::viewport` changes the picture's size during play ([rendering.md](rendering.md#the-internal-viewport-viewportresolution)). `portable` is read each time a store or `userDataDir()` resolves its directory, so every store constructed after `setActive()` follows the placement it published. The action map is runtime-dynamic (`SdlPlatform::actions`). The `enhancements` toggles are read at startup (`windowScale` sizes the initial window in the platform ctor; `sampling`, `scale`, `pixelAspect`, `canvas` and `picturePlacement` seed `Renderer::defaultSamplingMode` / `defaultScaleMode` / `defaultPixelAspect` / `defaultCanvas` / `defaultPicturePlacement`, per-type defaults the renderer reads at construction — not setter calls) and then driven live at runtime — `window().size()` / `window().fullscreen()` on the platform, `samplingMode` / `scaleMode` / `pixelAspect` / `canvas` / `picturePlacement` on the renderer. `interpolation` and `evaluationGrid` are seeded the same way (`Renderer::defaultInterpolation` / `defaultEvaluationGrid`).

```cpp
EngineConfig config{
    .identity     = {.organization = "MyStudio", .application = "My Game"},
    .viewport     = ViewportResolution::Snes,
    .enhancements = {.scale = ScaleMode::Fractional, .pixelAspect = PixelAspect::Snes}};
EngineConfig::setActive(config);   // a renderer made after this fills at the largest scale that fits, 8:7 pixels
```

## Where to change things

- **One-call startup:** build an `EngineConfig` and call `EngineConfig::setActive(config)` before
  constructing those objects; bare ctors inherit it.
- **Application identity (required):** `EngineConfig::identity` (`AppIdentity` — organization +
  application). Set it once, keep it stable forever; it names the per-user save directory
  ([persistence.md](persistence.md)).
- **Window title:** `EngineConfig::window.title`. The window *size* is `enhancements.windowScale × viewport` (clamped to the display), not a `WindowConfig` field — change the scale, or the viewport (`EngineConfig::viewport` at startup, `Renderer::viewport` during play) to change what the game renders into.
- **The program's icon:** `retropp_add_program`'s `ICON` and `APPLE_ICON` declare it, and `ALTERNATE_ICONS` and `APPLE_ALTERNATE_ICONS` its named icons ([build-and-consume.md § Declaring a program](build-and-consume.md#declaring-a-program)); `window().icon("night")` shows a named icon, `window().icon(picture)` a picture on the desktop, and `window().icon(Icon{})` puts the program's own back.
- **Input bindings:** no config field — hand the game's `ActionMap` to the platform
  (`SdlPlatform::actions`; see [input.md](input.md)).
- **Presentation scale / fullscreen / sampling / the fill / the pixel aspect:** start from `EngineConfig::enhancements` (`windowScale` / `fullscreen` / `sampling` / `scale` / `pixelAspect`); toggle live via `window().size()` (size to `viewport × N`, clamp with `fitWindowScale` + `usableDisplaySize()`), `window().fullscreen()`, and the renderer's `samplingMode` / `scaleMode` / `pixelAspect` (details in [rendering.md](rendering.md)).
- **Native window chrome:** `EngineConfig::window.suppressNativeWindowChrome = true` opens the window
  borderless from the first frame; toggle live via `SdlPlatform::suppressNativeWindowChrome(bool)` (read
  back with the argument-free `suppressNativeWindowChrome()`).
- **Pointer / cursor:** `relativePointer()` in each tick that reads the mouse as a spinner, `cursorHidden()` in each tick that hides the OS cursor while still tracking it; `pointerCaptured(bool)` and `cursorVisible(bool)` set the same modes outside a tick; read the pointer off the input sample ([input.md](input.md)).
- **Typed text:** `textInput(player)` in each tick that reads text, read with `textEntered()` ([input.md](input.md#typed-text)).
- **Porting to a non-SDL platform:** implement the `Platform` interface (the full virtual surface above — input, window/display, and the three pacing methods the timer body of `waitForRefresh()` is built from; override `waitForRefresh()` where the platform has a display signal) and hand your device/window to the `Renderer`; everything above the seam is unchanged.
- **Headless / automated testing:** drive a `MockPlatform` (in the test tree) — the `WindowedHost`
  loop, pacing included, runs identically with no real window.
