# Input

The action-based input system: a game declares its own input vocabulary as an enum, binds each
action to any number of physical sources in an `ActionMap` value, hands the map to the platform, and
reads per-tick action state — digital edges and analog values — keyed by its own enum. The platform
holds no action vocabulary of its own and never filters what a game maps.

```cpp
#include "retropp/input.h"          // ActionSet, InputState, InputSample, ActiveDevice, ControllerType, textEntered
#include "retropp/input_actions.h"  // ActionMap, Source, PadButton, PadStick, onPad, presets
#include "retropp/analog_input.h"   // AnalogInput, MouseButton, Stick, Trigger, Touch (the raw pointer/analog/touch surface)
#include "retropp/analog_response.h"  // AnalogResponse, DeadZone, StickResponse (configurable stick/trigger processing)
#include "retropp/touch_response.h"   // TouchResponse (the gesture thresholds)
#include "retropp/vibration.h"        // MotorLevels, VibrationFrame/Pattern/Player, sampleVibration (gamepad output)
#include "retropp/virtual_controls.h"  // VirtualControls, the presets (on-screen controls for a touchscreen)
```

`input.h` is the std-only read side (the run loop includes it); `input_actions.h` is the SDL-coupled
binding side.

## Contents

- [The action model](#the-action-model)
- [Declaring bindings: `ActionMap`](#declaring-bindings-actionmap)
- [Sources](#sources)
- [The pad vocabulary: `PadButton` and `PadStick`](#the-pad-vocabulary-padbutton-and-padstick)
- [Per-family rows: `onPad` and the suppression rule](#per-family-rows-onpad-and-the-suppression-rule)
- [Presets](#presets)
- [Reading input: `InputState`](#reading-input-inputstate)
- [Player slots](#player-slots)
- [The active-device signal](#the-active-device-signal)
- [Capturing a pressed source](#capturing-a-pressed-source)
- [Typed text](#typed-text)
- [Pointer & analog input](#pointer--analog-input)
- [Touch](#touch)
- [Virtual controls](#virtual-controls)
- [Analog processing: dead-zone + stick gate](#analog-processing-dead-zone--stick-gate)
- [Controller vibration](#controller-vibration)
- [Where to change things](#where-to-change-things)

## The action model

```cpp
enum class Action : std::uint8_t { Jump, Fire, Move, Pause };   // YOUR enum, your names
```

An **action** is whatever your game means — `Jump`, `Fire`, `Move`. The platform sees only the
enumerator's integer value (`ActionId`, the bit index into an `ActionSet`); every game-facing API is
templated on your enum (`ActionLike` — any enum or integer) and casts at the surface via
`actionId(a)`. Capacity is `kMaxActions` (64) simultaneous actions per map — a capacity, not a
filter.

```cpp
class ActionSet {   // the actions currently active, one bit per ActionId — a cheap value type
    constexpr void set(ActionId a, bool active) noexcept;
    constexpr bool test(ActionId a) const noexcept;
    constexpr std::uint64_t bits() const noexcept;
    // operator| / |= (union), operator==
};
```

Unmapped input is silent: with no `ActionMap` handed to the platform, no action is ever
reported. There is no default vocabulary, no gate, and no platform-side input configuration — the map
is a value your game owns.

## Declaring bindings: `ActionMap`

```cpp
ActionMap map{
    {Action::Fire,  {SDL_SCANCODE_X, PadButton::FaceLabelA, MouseButton::Left}},
    {Action::Pause, {SDL_SCANCODE_ESCAPE, PadButton::Start}},
    {Action::Move,  {PadStick::Left}},
};
map.add(presets::directional(Action::Up, Action::Down, Action::Left, Action::Right));
platform.actions(map);           // hand the value over; the game still owns its copy
```

A map is a flat list of rows, each `(action ← source)`. **Multi-source is multiple rows on one
action** — every listed source is simultaneously live, so keyboard and controller both work with no
mode switch. Build it declaratively (each row is your action plus a brace-list of sources), with
`bind`, or both:

```cpp
class ActionMap {
    ActionMap() = default;                            // empty — no action input
    ActionMap(std::initializer_list<ActionRow>);      // the declarative row form above
    void bind(A action, Source source);               // append one row
    void unbind(A action, Source source);             // remove rows matching (action, source) exactly
    void clearAction(A action);                       // remove every row for the action
    void add(const ActionMap& bundle);                // append another map's rows (presets merge in)
    std::span<const ActionBinding> rows() const noexcept;
};
```

**Updating the live bindings is resubmitting the value.** The platform keeps a replaceable copy of
the last submission; a rebind screen (which learns the source the player wants by
[capturing their next press](#capturing-a-pressed-source)) or a gameplay/menu context switch edits
the game's own map (or keeps two) and calls `actions` again. The swap takes effect at the next
event pump, and edges stay honest across it: an action held through a resubmission that still binds
it stays held (no phantom `justPressed`); unbinding a held source reads `justReleased` on the next
tick. Persistence is game code — serialize your map however you like (see `SaveStore` in
[persistence.md](persistence.md)).

## Sources

A `Source` is one physical input, implicitly constructible from each payload type — which is what
makes the brace-list row form read as a plain list:

| Payload type | Kind | Example |
|---|---|---|
| `SDL_Scancode` | keyboard key | `SDL_SCANCODE_SPACE` |
| `PadButton` | a pad button (device-class) | `PadButton::FaceSouth` |
| `MouseButton` | a mouse button | `MouseButton::Left` |
| `PadStick` | a whole stick, as a 2-D vector | `PadStick::Right` |
| `Gesture` | a touch gesture (device-class) | `Gesture::Tap` |
| `VirtualControl` | an on-screen control, by its key and the part a row reads | `VirtualControl{"a"}`, `VirtualControl{"dpad", ControlPart::Up}` |

Three builders refine a source per row:

```cpp
onPad(ControllerType::Nintendo, PadButton::FaceEast)   // family-qualified (see the suppression rule)
withThreshold(PadButton::TriggerR, 0.6f)               // override an analog source's digital threshold
asComponent(SDL_SCANCODE_W, Dir::Up)                   // a digital source's vector-read contribution
```

`asComponent` tags a digital source with the vector-read axis it contributes to:

```cpp
enum class Dir : std::uint8_t { None, Up, Down, Left, Right };   // Up is -y (screen space)
```

A gesture is a source like a pad button: `Gesture::Hold` and `Gesture::LongPress` are levels, `Gesture::Tap`, `DoubleTap`, `TwoFingerTap` and the four swipes are edges read with `justPressed`, and the two values, `Gesture::Drag` (a vector) and `Gesture::Pinch` (an axis), each have their directions as digital sources — `DragUp` / `Down` / `Left` / `Right`, `PinchIn` / `PinchOut` — see [Touch](#touch). An on-screen control is a source the same way — see [Virtual controls](#virtual-controls).

**Any source binds to any action; the read decides the interpretation.** A trigger bound to a
digital action crosses a threshold (`kTriggerThreshold`, 0.30); a stick on a digital read counts as
past-threshold deflection (`kStickDirThreshold`, 0.50); a key on a value read contributes 0/1. The
per-row `withThreshold` override wins over the per-kind default (`sourceThreshold` resolves it).

## The pad vocabulary: `PadButton` and `PadStick`

Bindings target device **classes**, never device instances — `PadButton::FaceSouth` means "a pad's
south button", so swapping controllers mid-game just works. Three naming layers cover every family:

- **Positional cardinals** — `FaceSouth` / `FaceEast` / `FaceWest` / `FaceNorth`. The ground truth;
  SDL reports positions, so these resolve identically on every pad.
- **Label aliases** — `FaceLabelA` / `FaceLabelB` / `FaceLabelX` / `FaceLabelY`: "the button
  **printed** that letter on the connected pad." The same four letters sit at different positions on
  Xbox vs Nintendo pads, so a label alias resolves per pad family at sample time (`resolvePadButton`).
  Families without letter labels (PlayStation, generic) resolve to the Xbox-convention position — the
  button a PlayStation player presses when a game says "Press A".
- **Sony symbol synonyms** — `FaceCross` / `FaceCircle` / `FaceSquare` / `FaceTriangle`: equal-value
  aliases of the cardinals (`FaceCross == FaceSouth`). Sony's symbols are positionally fixed, so
  these are pure spelling.

Everything else has one neutral name; per-family print is a glyph concern (see the active-device
signal):

| Platform name | Xbox | PlayStation | Nintendo |
|---|---|---|---|
| `ShoulderL` / `ShoulderR` | LB / RB | L1 / R1 | L / R |
| `TriggerL` / `TriggerR` (analog-backed) | LT / RT | L2 / R2 | ZL / ZR |
| `StickClickL` / `StickClickR` | LS / RS | L3 / R3 | stick click |
| `Start` / `Select` | Menu / View | Options / Share¹ | Plus / Minus |
| `Guide` | Xbox button | PS button | Home |
| `Share` | Share (Series) | Create / mic (PS5) | Capture |

¹ the PS4's Share sits where `Select` maps (SDL's Back); the PS5's Create is `Share` (SDL's MISC1).

`DpadUp/Down/Left/Right` are the d-pad; `LeftStickUp/Down/Left/Right` and `RightStickUp/…` are
**stick-direction pseudo-buttons** — digital sources that fire when the dead-zoned axis passes the
threshold. `PadStick::Left` / `PadStick::Right` are the whole-stick **vector** sources. The host OS
or Steam may intercept `Guide` before the platform sees it.

## Per-family rows: `onPad` and the suppression rule

A plain pad source applies on every family. A family-qualified source applies **only** on that
family — and it **suppresses** the action's unqualified pad rows there, so one action can name each
family's button explicitly without double-firing:

```cpp
ActionMap map{
    {Action::Confirm, {PadButton::FaceSouth,                              // Xbox / PS / generic
                       onPad(ControllerType::Nintendo, PadButton::FaceEast),  // Switch: printed A
                       SDL_SCANCODE_RETURN}},
    {Action::Cancel,  {PadButton::FaceEast,
                       onPad(ControllerType::Nintendo, PadButton::FaceSouth), // Switch: printed B
                       SDL_SCANCODE_BACKSPACE}},
};
```

On a Switch pad each physical button drives exactly one of the two actions; on every other family
the generic rows apply. The rule, precisely: for a given action on a pad of family F, if any
Pad/Stick row for that action is qualified with F, only those qualified rows sample on that pad;
unqualified Pad/Stick rows serve every family without qualified rows. Key/Mouse rows are never
affected. (`qualifiedFamilyMask` + `padRowAppliesTo` are the testable core of the rule.)

`FaceLabelA` is exactly shorthand for `{onPad(Nintendo, FaceEast), FaceSouth}` — use the alias when
the printed-letter convention is what you want, and explicit qualified rows when it isn't.

`onPad` has both a `PadButton` and a `PadStick` overload, so a whole-stick vector source qualifies to
one family too: `onPad(ControllerType::Nintendo, PadStick::Left)`.

## Presets

A preset is a merge-in bundle of conventional rows for actions **the caller names** — a preset
cannot know your vocabulary, so you supply the action side and it supplies the source side. The
result is ordinary rows you could have written by hand; edit them like any others.

```cpp
namespace presets {
ActionMap directional(A up, A down, A left, A right);  // arrows + WASD + d-pad, digital
ActionMap directionalVector(A move);                   // left stick + arrows/WASD/d-pad as ONE vector
}

map.add(presets::directional(Action::Up, Action::Down, Action::Left, Action::Right));
```

`directionalVector` binds `PadStick::Left` plus the twelve keys/d-pad rows component-tagged
(`asComponent`), so the stick gives proportional deflection and keys give unit steps through the
same `vector()` read. Presets never construct your map — you always construct it and `add` them in.

The virtual-control presets (`presets::gameBoy`, `snes`, `stick`) follow the same rule for on-screen controls — [Virtual controls](#virtual-controls).

## Reading input: `InputState`

Your tick callback receives a `const InputState&`: per-tick action state plus edges relative to the
previous tick, and the analog/pointer surface sampled at the same tick.

```cpp
loop.simTick([&](const InputState& in) {
    if (in.isHeld(Action::Left))       hero.walk(-1);      // active this tick (honest level)
    if (in.justPressed(Action::Fire))  spawnBullet();      // pressed since the last tick
    if (in.justReleased(Action::Jump)) hero.cutJump();     // active → inactive this tick
    hero.steer(in.vector(Action::Move));                   // Vec2, [-1,1] per axis
    ship.throttle(in.axis(Action::Throttle));              // float — the value's x component
});
```

Edges are **sim-tick-keyed** — deterministic and frame-rate-independent, never sampled at render
cadence. An action already active on the very first tick reads as `justPressed`.

**A press is never dropped.** `justPressed` fires for any action that went down since the previous
tick — even a tap so quick it was already released by the time the tick sampled (a fast fire-tap
while a direction is held, on a display whose refresh outruns the tick rate). The host pushes the
platform's sample every frame and the run loop keeps the per-slot union of those frames until the
next tick consumes it. `isHeld` and `justReleased` stay honest level edges off the current tick, so
a release is never latched and nothing sticks.

**Value reads.** `vector(a)` returns the action's summed analog value, clamped to [-1, 1] per axis:
stick sources contribute their dead-zoned vectors, component-tagged digital sources ±1 on their
axis, triggers their pull on x. `axis(a)` is the value's x component — the natural read for a
trigger-bound action. Values are absolute (latest at the tick), like the cursor and sticks.

## Player slots

Every device feeds **player slot 0** by default, so single-player games never see slots — the
`InputState` methods above are the `player(0)` view with the index elided. Multiplayer opts in:

```cpp
for (const GamepadInfo& pad : platform.connectedGamepads())   // {id, family, slot}
    std::printf("pad %u (%d)\n", pad.id, static_cast<int>(pad.family));
platform.assignGamepad(padId, /*player=*/1);   // route one pad (by SDL instance id) to a slot
platform.assignKeyboard(1);                    // the keyboard+mouse unit is one assignable device

loop.simTick([&](const InputState& in) {
    if (in.player(0).isHeld(Action::Thrust)) ships[0].thrust();
    if (in.player(1).isHeld(Action::Thrust)) ships[1].thrust();
});
```

`kMaxPlayers` is 4. `player(n)` returns a lightweight const view exposing the same read surface —
digital, values, active device, and the analog/pointer reads — per slot; each slot edges on its own
history. One `ActionMap` serves every slot. Routing is runtime device state on the platform object;
a reconnected pad re-enters at slot 0.

On Android the list holds controllers: a device with a stick or a hat-type D-pad. A keyboard with arrow keys, or a remote, is a keyboard — it is not in the list, its arrows are the arrow keys, its center button Enter and its back button Escape.

## The active-device signal

```cpp
struct ActiveDevice { DeviceKind kind; ControllerType family; };   // per slot
enum class DeviceKind : std::uint8_t { None, KeyboardMouse, Gamepad, Touch };
enum class ControllerType : std::uint8_t { Unknown, Xbox, PlayStation, Nintendo, Standard };
```

`in.activeDevice()` (per slot via `player(n)`) reports which device most recently produced input —
the signal a glyph layer reads to flip "Press Ⓐ" / "Press ✕" / "Press [E]" prompts:

```cpp
const ActiveDevice dev = in.activeDevice();
if (dev.kind == DeviceKind::Gamepad)    drawPadGlyph(dev.family, ...);
else if (dev.kind == DeviceKind::Touch) drawTouchPrompt(...);
else                                    drawKeyGlyph(...);
```

It moves on real activity (a bound row landing; key/mouse events; pad buttons or past-dead-zone axis motion; a finger on a touchscreen, which reads `Touch`) and persists otherwise. When a finger and the keyboard or mouse both produce input in one event pump, the finger wins. `ControllerType` is the detected physical pad family (`controllerTypeFrom` collapses SDL's fine-grained type); SDL normalizes button *positions* across families, so the family is never needed for input correctness — it drives glyphs and the label-alias/family-qualified resolution.

## Capturing a pressed source

A controls screen asks the player to press the input they want on an action, then binds it. The platform captures that press — a key, a mouse button, a pad button, a trigger, a stick direction or a touch gesture, bound or not — and answers it as the `Source` an `ActionMap` row takes, so capturing and binding are one step.

```cpp
// SdlPlatform (sdl_platform.h)
void captureRequest(int player = 0);                                       // arm the slot, clear its answer
std::optional<CapturedSource> capturedSource(int player = 0) const noexcept;  // the press, once it arrives

// input_actions.h
struct CapturedSource {
    Source       source;    // carries no family: binds on every pad family as it stands
    ActiveDevice device{};  // KeyboardMouse, Gamepad with the pad's family, or Touch
};
std::optional<PadButton> padButtonFrom(SDL_GamepadButton button) noexcept;  // SDL button → its position
```

A rebind: request the capture when the screen starts listening, and bind the press in the tick that
reads it.

```cpp
if (in.justPressed(Action::Rebind)) {
    platform.captureRequest();
    listening = true;
}

if (listening) {
    if (const std::optional<CapturedSource> press = platform.capturedSource()) {
        map.clearAction(action);        // the press replaces every binding the action had
        map.bind(action, press->source);
        platform.actions(map);
        listening = false;
    }
}
```

A game that keeps per-family rows binds a pad press qualified to the pad it came from instead:

```cpp
if (press->source.kind == Source::Kind::Pad) {
    map.bind(action, onPad(press->device.family, press->source.pad));   // this family only
}
```

**What counts as a press** — a down event, or a touch gesture, that arrives after the request:

| Input | Captured as |
|---|---|
| a key | its `SDL_Scancode`; a key repeat is not a press |
| the left, right or middle mouse button | its `MouseButton` |
| a pad button | its positional `PadButton` (`padButtonFrom`) |
| a trigger | `TriggerL` / `TriggerR`, when its pull rises to `kTriggerThreshold` |
| a stick direction | `LeftStickUp` … `RightStickRight`, when that direction's deflection rises to `kStickDirThreshold` |
| a touch | the gesture the finger made — `Gesture::Tap`, a swipe, `Gesture::LongPress` when its time elapses, `Gesture::PinchIn` / `PinchOut` as it passes its threshold; `Gesture::Hold` at the lift of a touch that made none of them |

The rules:

- **Pad buttons are positions.** A pad press answers the button the player physically pressed, the
  same on every family — the printed A on a Switch pad is `FaceEast`. The pad's family travels on
  `device`, so the captured source binds as a plain row that serves every family.
- **Triggers and sticks cross the sampler's own thresholds,** after the live `AnalogResponse`, so a
  captured analog source bound as returned reads held exactly while the movement that produced it
  is held. When one movement crosses two stick directions at once, the larger deflection names the
  press.
- **Anything already down at the request is not a press.** The Confirm press that opened the
  listening screen is never its own answer; a trigger already pulled or a stick already pushed counts
  once it is released and pressed again.
- **A touch answers as its gesture, never as the left button.** The finger's down would otherwise always win before the gesture completes; a game that binds `MouseButton::Left` and wants a finger on it binds `Gesture::Tap` beside it. A finger already down at the request makes no press until every finger down at the request has lifted.
- **The first press wins, and the answer stays.** `capturedSource` reads the same press on every
  call until the next `captureRequest`; it is empty before a request and while the request waits. A
  screen that stops listening without a press needs nothing further — the next `captureRequest`
  clears whatever the slot holds.
- **Presses are caught at the event pump,** so a tap shorter than a tick is captured, and the answer
  waits for whichever tick reads it.
- **A captured press still drives its actions.** A source already bound fires its action on the tick
  it is pressed, as always; a listening screen ignores its own actions while it listens.
- **Slots.** `captureRequest(n)` / `capturedSource(n)` capture for player slot `n`: a key, mouse or touch press belongs to the slot the keyboard+mouse unit feeds (`assignKeyboard`), a pad press to its pad's slot (`assignGamepad`). Slots capture independently.

`examples/input_probe/` shows it live: F1 / F3 move an amber outline across the digital blocks, F2
turns the selected block magenta while it listens, and the next press becomes that block's only
binding. Rebinding a direction block also replaces that direction on the dot's `Move` vector — the
rows a preset tagged with it (`asComponent`) give way to the captured source, tagged the same way.

## Typed text

A game that takes typed text — a name, a password, a chat line — declares it one tick at a time, exactly as it declares the pad's vibration ([Controller vibration](#controller-vibration)): a tick that calls `platform.textInput()` reads text, and a tick without the call has it off. What was typed since the previous tick is on `InputState`, as UTF-8, in order, once.

```cpp
// Platform (platform.h)
void textInput(int player = 0) noexcept;         // this tick reads typed text on that slot

// InputState and InputState::Player (input.h)
std::string_view textEntered() const noexcept;   // the UTF-8 typed since the previous tick
```

```cpp
loop.simTick([&](const InputState& in) {
    if (field.open) platform.textInput();             // each tick the field is open; slot 0 elided, textInput(n) for a slot

    if (field.open) {
        field.put(in.textEntered());                  // UTF-8 typed since the previous tick, Backspace as '\b', in order, once
        if (in.justPressed(Action::Commit)) field.commit();   // Enter
    }
});
```

`field` is the game's own: its places, its font, which characters it keeps. Polyrhythm hands over what was typed.

The game's `put` walks the text in order — a character is kept, a `'\b'` erases the last one kept:

```cpp
for (const char c : typed) {
    if (c == '\b') {
        if (!name.empty()) name.pop_back();   // Backspace
    } else {
        name.push_back(c);
    }
}
```

The rules:

- **Declared per tick.** A tick without `textInput()` has text input off, so leaving the text screen by any path turns it off without a call of its own. In a host frame that runs several ticks, a call in any of them keeps it on; a host frame that runs no tick keeps the declaration of the tick before it.
- **One call each way.** Polyrhythm starts the operating system's text input on the first tick that declares it and stops it on the first tick without the call; a tick that declares what the tick before it declared makes no call to the operating system.
- **Committed text.** `textEntered()` is the text after keyboard layout, modifiers, dead keys and any input method, as UTF-8; a held key's repeats arrive as repeated characters. Each Backspace press is `'\b'` (U+0008) in its place among the characters, a held Backspace's repeats included, so the game erases in the order the player did: `"a\bb"` leaves `b`. It is empty on a tick with nothing typed, and on every tick while text input is off. The view is valid until the next tick.
- **Typed between two ticks arrives on the next tick, in order, once** — the guarantee `justPressed` gives a press. In a catch-up batch the first tick receives it and the later ticks receive none.
- **A key that types is text.** While text input is on, a key that types — a letter, a digit, punctuation, space, Backspace, or any key whose press produced text, such as a keypad digit under Num Lock — drives no action, so typing a name never fires the game's Jump or Fire. The key returns to its actions once it is released, so a letter still held on the tick the field closes does not fire either. Enter, Tab, Escape, the arrows and the function keys type nothing and keep driving their actions — bind Commit and Cancel to them — and the mouse and every pad keep driving theirs.
- **The keyboard's slot.** Text belongs to the slot the keyboard feeds (`assignKeyboard`); declare `textInput(n)` for that slot. A declaration for a slot the keyboard does not feed takes effect when the keyboard is assigned to it.
- **The game draws the field.** The game draws its own places and keeps the characters its font has. An input method's text arrives when the player commits it. On Android the device's keyboard rises on the first tick that declares text input and goes on the first tick without the call; what the player types on it arrives as `textEntered()`, its Backspace as `'\b'`, and its Enter is the Return key, so a `Commit` row on `SDL_SCANCODE_RETURN` reads it. A hardware keyboard attached to the device types into the same field.

`examples/text_input/` shows it live: Tab opens a seven-place name field — a tap opens and closes the field on a touchscreen — typing fills it, Backspace erases and Enter saves the name, shows it under the field and closes the field. F flashes the label while the field is closed and types an F while it is open — the tick reads the Flash action with no check of the field.

## Pointer & analog input

Beside the action surface rides the **raw** analog/pointer surface (`analog_input.h`), for reads
that don't want to be actions — an absolute cursor, raw spinner motion, direct stick access:

```cpp
class InputState {   // also on player(n)
    // Pointer (the mouse, or the first finger on a touchscreen — on the slot the keyboard+mouse unit feeds)
    Vec2i cursor() const noexcept;          // ABSOLUTE position in VIEWPORT pixels
    bool  cursorOnScreen() const noexcept;  // pointer is over the picture
    Vec2i cursorDelta() const noexcept;     // viewport-pixel change since the last tick
    float rawDeltaX() const noexcept;       // raw device motion since the last tick (a spinner integrates this)
    float rawDeltaY() const noexcept;
    float wheel() const noexcept;           // wheel delta since the last tick
    bool  mouseHeld(MouseButton) const noexcept;
    bool  mouseJustPressed(MouseButton) const noexcept;   // edges mirror the digital ones
    bool  mouseJustReleased(MouseButton) const noexcept;
    // Gamepad analog (aggregated across the slot's pads, max magnitude per axis)
    Vec2  stick(Stick) const noexcept;         // {x, y} in [-1, 1], processed (dead-zone + gate)
    float trigger(Trigger) const noexcept;     // [0, 1], processed (dead-zone)
    Vec2  dpad() const noexcept;               // d-pad as a digital unit vector (each axis -1/0/+1, up = -y)
    Vec2  stickRaw(Stick) const noexcept;      // {x, y} in [-1, 1], untouched hardware value
    float triggerRaw(Trigger) const noexcept;  // [0, 1], untouched hardware value
};
```

The raw-surface selectors are small enums (`analog_input.h`):

```cpp
enum class MouseButton : std::uint8_t { Left, Right, Middle };
enum class Stick       : std::uint8_t { Left, Right };   // which gamepad stick
enum class Trigger     : std::uint8_t { Left, Right };   // which gamepad trigger
```

**The cursor is in VIEWPORT pixels.** The OS reports the mouse in window pixels; the renderer draws the internal viewport into a rect of the window — at whole multiples or at a fractional fit, under its scale mode — and publishes that rect and the viewport it drew after each frame it presents — ahead of a change of size, the ones the next tick draws with, in the window at the size it is about to have (`outputRect()` and `outputViewport()` in `output_rect.h`), so the platform maps the pointer against what the renderer drew (`windowToViewport` in `geometry.h`) to hand you a coordinate in the same space your sprites and tiles live in. Before a first frame is presented, it maps against the whole-multiple fit of its own window — on Android, against the fit of the screen's safe area under the active config's scale mode — placed by the active config's placement. With the canvas reaching the output ([rendering.md § The canvas](rendering.md#the-canvas)) a position beside the picture is its canvas pixel — negative left of or above it — and `cursorOnScreen()` is false there; otherwise it is clamped to the picture's edge. Gate a reticle on `cursorOnScreen()`. On a touchscreen the first finger is the pointer ([Touch](#touch)).

**Absolute vs relative.** `cursor()` / `cursorDelta()` is the absolute pointer — menus, RTS
selection, a light-gun. `rawDeltaX()/rawDeltaY()` is raw device motion, the thing a rotary spinner
or mouse-look integrates (independent of output scale). Relative quantities (`rawDelta`, `wheel`)
accumulate across every frame between two ticks and reset on the tick, so a fast flick is never lost
even on a frame that produces no tick.

**Relative pointer (spinner / mouse-look).** A tick that reads the pointer as motion declares `platform.relativePointer()`, exactly as it declares typed text: while declared, the OS cursor is hidden and confined, motion arrives as unbounded deltas (`rawDeltaX()/Y()`), and `cursorOnScreen()` reports false. A tick without the call has the pointer absolute again. `pointerCaptured(true)` / `pointerCaptured(false)` set the same mode outside a tick's declaration and stand until a declaration or another call changes it; a declaration ending turns the mode off whatever they set.

**The OS cursor.** A tick that draws its own cursor — a reticle, a paddle the mouse drives — declares `platform.cursorHidden()`: the OS arrow is hidden while absolute tracking (`cursor()`, `cursorOnScreen()`) stays live, and a tick without the call shows it again. `cursorVisible(false)` / `cursorVisible(true)` set it outside a tick's declaration, under the same rule. The two modes are independent: a tick declares either or both.

Under the hood the platform samples everything into one `InputSample` per pump (per-slot
`PlayerSample`s: the `ActionSet` level, per-action values, the `AnalogInput`, the `ActiveDevice`),
the host pushes it with `RunLoop::setRawInput`, and the loop accumulates per slot until the tick.
That sample is a plain value — tests (and anything else that wants to synthesize input) build one
and feed it directly; `tests/mock_platform.h` is the worked example.

**The live showcase is `examples/input_probe/`** — one block per digital action across every source kind, the Move/Aim twin-stick vectors, the throttle axis, the active-device swatch, a gate box that plots the left stick's raw vs. processed value, a numbered ring per finger, a rebind mode (F1 / F3 select a block, F2 captures the next press and binds it), and console edge prints. Run it with any controller, or on a touchscreen, to see the whole surface at once.

## Touch

Every finger on a touchscreen is on the seam, in the picture's pixels, and the first finger is the pointer, so whatever the mouse drives a finger drives. A touch gesture is a source an `ActionMap` row binds, recognized by Polyrhythm from the fingers.

```cpp
// the bindings — a gesture is one more payload a Source takes, so the row form stays a plain list
ActionMap map{
    {Action::Jump,  {SDL_SCANCODE_SPACE, PadButton::FaceSouth, Gesture::Tap}},
    {Action::Dash,  {PadButton::ShoulderR, Gesture::SwipeRight}},
    {Action::Pause, {SDL_SCANCODE_ESCAPE, PadButton::Start, Gesture::TwoFingerTap}},
    {Action::Move,  {PadStick::Left, Gesture::Drag}},        // a vector: the drag from the finger's down point, as a stick
    {Action::Fire,  {Gesture::Hold}},                         // a level: a finger is down
    {Action::Zoom,  {Gesture::Pinch}},                        // a value: the gap's change from where the pinch began, as an axis
    {Action::ZoomOut, {PadButton::ShoulderR, Gesture::PinchOut}},  // a level: held while the fingers stay spread past the threshold
};
map.add(presets::directional(Action::Up, Action::Down, Action::Left, Action::Right));
map.bind(Action::Up, Gesture::DragUp);                        // the drag's directions as digital sources, like LeftStickUp
platform.actions(map);
platform.touchResponse({.longPress = 400ms, .dragRadius = 48.0f});   // the thresholds, handed over like analogResponse

// the tick — every finger, and the mouse-sensitive reads under the first finger
loop.simTick([&](const InputState& in) {
    for (const Touch& t : in.touches()) {          // every finger on the picture this tick, and each one lifted since the previous tick
        if (t.began)      startStroke(t.id, t.pos);     // came down since the previous tick
        else if (t.ended) endStroke(t.id, t.canceled);  // lifted since the previous tick; canceled when the system took it
        else              moveStroke(t.id, t.pos);      // held: the latest position at the tick
        // t.onScreen — inside the picture; t.pressure — [0, 1] as the hardware reports it
    }
    camera.zoomBy(in.axis(Action::Zoom) * kZoomRate);   // every tick the pinch holds: negative closing, positive spreading
    if (in.mouseJustPressed(MouseButton::Left)) select(in.cursor());   // the first finger is the pointer
    if (in.activeDevice().kind == DeviceKind::Touch) drawTapPrompts();
});
```

### Every finger

```cpp
// analog_input.h
using TouchId = std::uint64_t;
inline constexpr int kMaxTouches = 10;

struct Touch {
    TouchId id;        // unique among the fingers on the screen; a lifted finger's id may return on a later finger
    Vec2i   pos;       // VIEWPORT pixels, through the mapping the cursor takes; beyond the picture under
                       // Canvas::Output, clamped to its edge under Canvas::Picture
    bool    onScreen;  // inside the picture; a finger beside it reads its canvas position with this false
    float   pressure;  // [0, 1], as the hardware reports it
    bool    began;     // came down since the previous tick
    bool    ended;     // lifted since the previous tick
    bool    canceled;  // the lift was the system taking the touch; implies ended
};

// InputState and InputState::Player (input.h)
std::span<const Touch> touches() const noexcept;   // in the order the fingers came down
```

A finger that is down is in the list every tick, with `began` on the first tick after it came down and both edges false after that. A finger lifted since the previous tick is in the list once more, with `ended`, at the position it lifted from, and gone from the tick after. A tap shorter than a tick is in the list once with `began` and `ended` both set — the rule the actions keep: a press is never dropped. `canceled` is the system taking the touch (an incoming call, a system gesture) rather than the player lifting. `kMaxTouches` is a capacity, not a filter: a finger that comes down while ten are tracked is not tracked. The fingers belong to the slot the keyboard and mouse feed (`assignKeyboard`); every other slot's list is empty. A finger beside the picture, with the canvas reaching the output, is in the list at its canvas position with `onScreen` false, so a control drawn in the room beside the picture is hit-tested in the same pixels it is drawn in ([rendering.md § The canvas](rendering.md#the-canvas)).

### The first finger is the pointer

The first finger down while no finger is the pointer becomes it, and stays it until it lifts; a finger already down does not take over at that lift, and the next finger down does. While it is down the mouse-sensitive reads follow it: `cursor()` and `cursorOnScreen()` are its position and `cursorDelta()` its change since the previous tick, `mouseHeld(MouseButton::Left)` and its edges are its contact, `rawDeltaX()` / `rawDeltaY()` are its motion in window points, and a `MouseButton::Left` row drives its action — a button a mouse clicks, a finger taps. The right and middle buttons, the wheel and hover have no touch equivalent.

When the pointer finger lifts, the cursor stays where it lifted. Under `relativePointer()` its motion arrives as `rawDeltaX()` / `rawDeltaY()`, so a spinner or mouse-look plays by a drag, and `touches()` is unaffected. A mouse is never a finger: moving or clicking it adds nothing to `touches()`, and either one hands the pointer to the mouse.

### Gestures

| `Gesture` | Kind | Reported when | Read with |
|---|---|---|---|
| `Hold` | level | at least one finger is down | `isHeld` |
| `LongPress` | level | the pointer has been down for `longPress` within `tapSlop` of its down point; held from then until it lifts, wherever it goes | `isHeld`; `justPressed` on the first tick after the time elapses |
| `Tap` | edge | the pointer lifts within `tapSlop` of its down point before `longPress` | `justPressed` |
| `DoubleTap` | edge | a `Tap` that came down within `doubleTap` of the previous `Tap`'s lift and within `tapSlop` of it; the first tap reports `Tap` on its own, and the next tap starts a new pair | `justPressed` |
| `TwoFingerTap` | edge | two fingers down within `doubleTap` of each other both lift within `longPress` of the first down, each within `tapSlop` of its down point | `justPressed` |
| `SwipeUp` / `SwipeDown` / `SwipeLeft` / `SwipeRight` | edge | the pointer travels `swipeDistance` from its down point within `swipeTime` of its down, in the direction of the displacement's larger axis at that moment; once per finger | `justPressed` |
| `Drag` | vector | the pointer's displacement from its down point over `dragRadius`, each component clamped to [-1, 1]; zero with no pointer; up is -y | `vector()`; `isHeld` past the row's threshold, as a stick |
| `DragUp` / `DragDown` / `DragLeft` / `DragRight` | digital | `Drag`'s component on that axis at or past the row's threshold (`kStickDirThreshold`, or `withThreshold`) | `isHeld` |
| `Pinch` | value | with two fingers down, the distance between the first two less the distance when the second came down, over `pinchDistance`, clamped to [-1, 1]: negative while they have closed, positive while they have spread; 0 with fewer than two fingers | `axis()`; `isHeld` past the row's threshold |
| `PinchIn` / `PinchOut` | digital | `Pinch`'s value at or past the row's threshold closing (`In`) or spreading (`Out`) (`kStickDirThreshold`, or `withThreshold`) | `isHeld` |

- **The pointer's gestures are its alone.** `Tap`, `DoubleTap`, the swipes and `LongPress` follow the pointer, and once a second finger comes down while the pointer is down, the pointer reports none of them and a `LongPress` it holds ends — a two-finger tap reports `TwoFingerTap` alone, and a pinch reports the pinch alone.
- **A tap, a long press and leaving the slop are exclusive.** A lift within `tapSlop` before `longPress` is a `Tap`; reaching `longPress` within the slop is a `LongPress`, and that finger cannot tap; leaving the slop before `longPress` is neither.
- **`Hold` runs under every other gesture** from the down; a finger that comes down and lifts inside one event pump holds it for that pump.
- **An edge is held for one event pump,** so `justPressed` reads it on the next tick and `isHeld` reads it for one tick at most.
- **A value is read every tick it holds.** `Drag` follows the pointer and `Pinch` the first two fingers for as long as they are down — a zoom reads `axis()` each tick and a camera follows the drag — and both return to 0 when their fingers lift. A picture that tracks the fingers one for one reads their positions from `touches()`.
- **A canceled finger** ends every gesture it was part of and reports none.
- **The keyboard's slot.** Gestures belong to the slot the keyboard and mouse feed, like the fingers.

### `TouchResponse`

```cpp
// touch_response.h
struct TouchResponse {
    std::chrono::milliseconds longPress{400};  // LongPress begins when the pointer has been down this long; a Tap lifts before it
    std::chrono::milliseconds doubleTap{300};  // the most between a Tap's lift and the next Tap's down, and between a TwoFingerTap's two downs
    std::chrono::milliseconds swipeTime{300};  // a swipe reaches swipeDistance within this long
    float tapSlop       = 8.0f;   // how far a finger may move from its down point and still tap or long-press
    float swipeDistance = 50.0f;  // how far the pointer travels for a swipe
    float pinchDistance = 40.0f;  // the change in the gap between two fingers at which Pinch reaches 1 on its axis
    float dragRadius    = 48.0f;  // the displacement at which Drag reaches 1 on an axis
};

// SdlPlatform (sdl_platform.h)
void touchResponse(const TouchResponse& response);           // submit; takes effect at the next pump
const TouchResponse& touchResponse() const noexcept;         // read back what is live
```

The distances are in density-independent points: a window point divided by the display's content scale, so a gesture is the same physical size on every screen — on a 160 dpi screen a point is a pixel, on a 480 dpi phone it is three. The times count from the finger's down. With no call the defaults above apply; a game changes the feel of a tap or a swipe by resubmitting, like the analog response.

`examples/mobile/common/touch/` draws every finger and lights a tile per gesture as it fires; `examples/input_probe/` binds the gestures beside the keys and pads of its actions. The engine's own touch controls — buttons, a D-pad and a stick placed in the room beside the picture or over it — are the next section.

## Virtual controls

On a touchscreen the engine draws standard on-screen controls — buttons, a D-pad and a stick — and a game's map binds them as it binds a key. The controls are a `VirtualControls` value (`virtual_controls.h`) the game owns: it hands the value to the platform, which places every control in the canvas and samples it each pump for the rows that name it, and it draws the same value as one sprite layer, so what the player sees is what the player hits. A program that never hands controls to the platform links none of their code.

```cpp
#include "retropp/input_actions.h"
#include "retropp/virtual_controls.h"

// The preset: the Game Boy's controls placed for its picture, and the rows binding each of them to the caller's
// actions — the directional pattern. The game merges the rows into its map beside its keys and pad buttons.
VirtualControlPreset gb = presets::gameBoy({.up = Action::Up,   .down = Action::Down,          // Action is the game's enum
                                            .left = Action::Left, .right = Action::Right,
                                            .a = Action::A,       .b = Action::B,
                                            .select = Action::Select, .start = Action::Start});

ActionMap map{
    {Action::A,     {SDL_SCANCODE_X, PadButton::FaceEast}},
    {Action::B,     {SDL_SCANCODE_Z, PadButton::FaceSouth}},
    {Action::Start, {SDL_SCANCODE_RETURN, PadButton::Start}},
    // …
};
map.add(gb.bindings);                       // Action::A ← VirtualControl{"a"}, Action::Up ← VirtualControl{"dpad", ControlPart::Up}, …

// A control stands in as many rows as the game wants, like any source — A rotates and confirms.
map.bind(Action::Confirm,  VirtualControl{"a"});
map.bind(Action::MenuDown, VirtualControl{"dpad", ControlPart::Down});

// A control the game adds beside the preset's, and its row.
gb.layout.controls.push_back(VirtualButton{.key = "menu", .shape = Pill{24, 10}, .label = "MENU",
                                           .landscape = {.anchor = ControlAnchor::TopRight, .offset = {-20, 10}},
                                           .portrait  = {.anchor = ControlAnchor::Bottom,   .offset = {0, -12}}});
map.bind(Action::Menu, VirtualControl{"menu"});

gb.layout.look.alpha = 0.6f;                                                         // the default look's colors and opacity
std::get<VirtualButton>(*gb.layout.find("a")).portrait.offset = Vec2i{-36, -84};    // a player's customization, which the game persists

platform.actions(map);
platform.virtualControls(gb.layout);       // handed over like the map; a finger on a control drives every row that names it

loop.simTick([&](const InputState& in) {
    gb.layout.update(in, renderer);         // which controls a finger holds and where the stick's knob is, for the look
    if (in.isHeld(Action::Confirm)) …       // read as from any source
});
loop.renderLoop([&] {
    gb.layout.draw(frame, renderer);        // one sprite layer at layout.z, shown while the active device is touch
    renderer.renderFrame(frame);
});
```

`find` takes a key and returns the control — an `AnyVirtualControl`, the `std::variant` of the three kinds below — or `nullptr`; a field is reached through `std::get` of the kind, or through `std::visit` for a field every kind has.

### The kinds

```cpp
struct VirtualButton { ObjectKey key; ControlShape shape = Disc{};      // Disc{radius}, Pill{w, h}, Rect{w, h}
                       std::string label; bool labelBelow = false;
                       std::optional<ControlArt> art; bool drawn = true;
                       ControlPlace landscape, portrait; };
struct VirtualDpad   { ObjectKey key; int radius = 26;
                       std::optional<ControlArt> art; ControlPlace landscape, portrait; };
struct VirtualStick  { ObjectKey key; int radius = 28; int knobRadius = 12;
                       std::optional<ControlArt> art, knobArt; ControlPlace landscape, portrait; };
using AnyVirtualControl = std::variant<VirtualButton, VirtualDpad, VirtualStick>;
```

Every size is in viewport pixels. The value says where a control sits and how it looks; what a control drives is the map's. A row names a control by its key and the part it reads, and a control no row names drives nothing and still draws:

```cpp
enum class ControlPart { Press, Up, Down, Left, Right, Vector };
struct VirtualControl { std::string control; ControlPart part = ControlPart::Press; };   // input_actions.h — a Source
```

A `Pill` is a rectangle with semicircular ends, a `Rect` keeps its square corners. `drawn = false` leaves a button undrawn and live — an invisible touch area over a part of the picture.

### Where a control sits

Each control carries two places, `landscape` and `portrait`. A canvas wider than tall takes every control's `landscape` place; a canvas taller than wide, or square, takes `portrait`. The canvas is the one the frame covers ([rendering.md § The canvas](rendering.md#the-canvas)), read each pump, so on a phone the controls rearrange as the screen turns.

```cpp
struct ControlPlace { ControlAnchor anchor = ControlAnchor::BottomLeft; AnchorTo to = AnchorTo::Canvas;
                      Vec2i offset{}; float scale = 1.0f; };
enum class ControlAnchor { TopLeft, Top, TopRight, Left, Center, Right, BottomLeft, Bottom, BottomRight };
enum class AnchorTo      { Canvas, Picture };
```

A control's center is the anchor's point of the rect `to` names — the canvas's bounds, or the picture at `{0, 0, width, height}` inside them — plus `offset`: `TopLeft` is the rect's corner, `Top` the middle of its top edge, `BottomRight` its far corner, a middle the origin plus half the size. `scale` multiplies every size of the control — radii, widths, heights, the label — about that center, rounded to whole pixels. A control placed partly off the canvas draws where it says and is hit where it is drawn.

### What a finger drives

- **A button** is held while any finger that is down lies in its shape, wherever that finger came down, so a thumb rolls from one button onto the next and a finger that slides off releases. Its part is `Press`; a row on it holds while the button is held and contributes as a key does — 1 on x, or on the axis `asComponent` tags.
- **A D-pad** is driven by the finger that came down on its disc, wherever it goes while it is down, or else by the first other finger inside the disc. Within a quarter of the radius of the center it drives nothing; beyond, the angle picks one of eight 45° sectors — a cardinal sector holds one direction, a diagonal sector the two it lies between. Its parts are `Up`, `Down`, `Left`, `Right` and `Vector`: a held direction contributes as a key does — 1 on x, or on its own axis when the row is tagged `asComponent(VirtualControl{"dpad", ControlPart::Up}, Dir::Up)` (up is −y) — and `Vector` adds the unit direction, a diagonal's components ±1, held while any direction is.
- **A stick** is driven by the finger that came down on its base, wherever it goes while it is down. Its deflection is the finger's offset over the radius, clamped to length 1, processed by the platform's left-stick response ([Analog processing](#analog-processing-dead-zone--stick-gate)). Its `Vector` part adds the processed value and holds past the row's threshold, as `PadStick::Left` does; each direction part holds while the value's component on its axis reaches the row's threshold and contributes as a key does. The threshold is `kStickDirThreshold` unless `withThreshold` overrides it for the row.

A part a control does not have — `Press` on a D-pad, `Up` on a button — and a key no control carries never hold. A row naming a control is an ordinary row: a control stands in as many rows as the game writes, and `unbind` removes one by its key and part.

Two controls that overlap both press. The controls belong to the slot the keyboard feeds, with the fingers; `assignKeyboard(n)` moves them.

A finger that came down on a control drives no gesture: a swipe across the D-pad is no `SwipeUp`, a held button is no `Hold` or `LongPress`, and a tap on A answers no capture. The finger is still in `touches()` as itself, and if it is the first finger it is still the pointer.

### The look

`draw` appends one sprite layer keyed `"virtual-controls"` at `pad.z` (the top of an ordinary frame by default; a game layer with that key collides with it), its opacity `look.alpha`. The engine draws every control in indexed pixel art at its scaled size and uploads it to the renderer on the first draw and whenever the look, a control's size or its scale changes. Three palettes color it from `ControlLook`:

| Index | At rest | Held | Labels |
|---|---|---|---|
| 1 — a body | `base` | `held` | — |
| 2 — a rim, the D-pad's cross | `rim` | `held` | — |
| 3 — a label, the D-pad's arrows | `label` | `label` | `label` |

A held button, a held arm of the D-pad and a driven stick's knob take the held palette; the rest stay at rest. A label is drawn from the engine's 5×7 glyph set — `A`–`Z` and `0`–`9`, any other character a blank — centered on the button, or under its shape when `labelBelow` is set, at the button's scale. A `ControlArt` on a control replaces the engine's drawing of it: one sprite of the art's size from the game's own atlas, centered on the control, colored by `palette` at rest and `heldPalette` while held; a stick's `knobArt` replaces the knob. A button's label still draws over its art; leave `label` empty for art that carries its own lettering.

The sprite keys are `virtual-controls/<key>` for a button, `…/<key>/disc` and `…/<key>/up` … `…/<key>/right` for a D-pad, `…/<key>/base` and `…/<key>/knob` for a stick, and `…/<key>/label/<n>` for a label's n-th character.

### When they are shown

```cpp
enum class ControlVisibility { WhileTouch, Always, Never };
```

Under `WhileTouch`, the default, the controls are drawn while the keyboard slot's active device is `DeviceKind::Touch` and are live for every finger: a finger's down makes touch the active device in its own pump, so the first tap lands in the pump the controls appear. The mouse never presses them. Under `Always` they are drawn on every device and the mouse with its left button held presses them as a finger that came down beside them — a layout can be tried on a desktop; the mouse is still never in `touches()`. Under `Never` nothing is drawn and nothing is live.

### `update` and `draw`

`update(in, renderer)` runs in the tick. It reads the canvas and the picture in force (`renderer.canvasBounds()`, `renderer.viewport()`) and the tick's fingers, and decides which controls a finger holds, where each knob is, and whether the controls are shown (`shown()`). The lit control is the one a finger holds — a key that holds the same action lights nothing. `draw(frame, renderer)` runs in the render callback and appends the layer; it draws nothing while the controls are hidden. The platform's sampling and `update` read the fingers through one sampler, so what a row reads from a control is what lights.

### Presets

A preset is the controls filled in for a console's picture and the rows that bind them, the `directional` pattern: the preset supplies the controls, their places and the rows, the game supplies the actions. It answers a `VirtualControlPreset` — `layout`, the `VirtualControls` the game hands to the platform, and `bindings`, the `ActionMap` the game merges into its own with `add` — and both are values the game edits like ones it wrote. A field of the `…Actions` left unnamed binds no row.

```cpp
struct VirtualControlPreset { VirtualControls layout; ActionMap bindings; };
```

| Preset | Picture | Controls (keys) | Rows its bindings carry |
|---|---|---|---|
| `presets::gameBoy(GameBoyActions)` | 160×144 | `dpad`; round `a`, `b`; pills `select`, `start`, labels under them | `up` ← `VirtualControl{"dpad", ControlPart::Up}`, and `down`, `left`, `right` likewise; `a` ← `VirtualControl{"a"}`, and `b`, `select`, `start` likewise |
| `presets::snes(SnesActions)` | 256×224 | `dpad`; the diamond `x`, `y`, `a`, `b`; shoulder pills `l`, `r`; pills `select`, `start` | the four directions on `dpad` as above; `a`, `b`, `x`, `y`, `l`, `r`, `select`, `start` ← the control of the same key |
| `presets::stick(StickActions)` | any | `stick` bottom left; round `a`, `b` bottom right | `move` ← `VirtualControl{"stick", ControlPart::Vector}`; `a`, `b` ← the control of the same key |

A preset is defined against its console's picture and the placement rule ([rendering.md § The canvas](rendering.md#the-canvas)): the picture sits centered in a wide canvas and at the top of a tall one, so one preset covers every output shape. On a 320×640 phone with the Game Boy Color picture the canvas is `{0, 0, 160, 296}` in portrait — the D-pad, A and B below the picture and the pills along the bottom — and `{-90, 0, 340, 144}` in landscape — the D-pad in the 90 pixels left of the picture, A and B in the room right of it. The SNES shoulders hang under the picture's bottom corners in portrait (`AnchorTo::Picture`) and sit at the canvas's top corners in landscape.

### Customization

Every field of the value is the game's: move a control by editing its `landscape` and `portrait` places, size it with `scale`, recolor the look, replace a control's drawing with art, add or remove controls — a control added gets its row with `map.bind` — and resubmit the value to the platform — it takes effect at the next pump. The player's customization is the places and scales; the game persists them itself, as it persists its map.

`examples/virtual_controls/` drives a hero with the three presets on the emulator's screen and, on the desktop, with the mouse.

## Analog processing: dead-zone + stick gate

Every analog input — both sticks, both triggers — is processed by a configurable `AnalogResponse`
(`analog_response.h`) before `stick()` / `trigger()` (and the action `vector()`) report it. The
config is handed to the platform like the action map, and `stick()`/`trigger()` return the processed
value while `stickRaw()`/`triggerRaw()` return the untouched hardware reading.

```cpp
#include "retropp/analog_response.h"

enum class DeadZoneShape : std::uint8_t { Radial, PerAxis };
enum class GateShape     : std::uint8_t { Round, Square, Scaled };

struct DeadZone       { float size = 0.15f; DeadZoneShape shape = DeadZoneShape::Radial; };
struct StickResponse  { DeadZone deadZone{}; GateShape gate = GateShape::Round; float gateScale = 1.0f; };
struct TriggerResponse{ float deadZone = 0.06f; };
struct AnalogResponse {
    StickResponse   leftStick{},   rightStick{};
    TriggerResponse leftTrigger{}, rightTrigger{};
};

platform.analogResponse({ .leftStick = { .gate = GateShape::Square } });  // takes effect next pump
```

**The pipeline** is `dead-zone → gate → clamp` for a stick, `dead-zone → clamp` for a trigger. The
dead-zone zeroes a center region and rescales so motion begins right at the edge (no jump); `size` is
the fraction of throw zeroed, and `size = 0` passes the input straight through.

**Dead-zone shape.** `Radial` (the default) applies one magnitude threshold to the whole stick and
keeps its direction. `PerAxis` zeroes each axis independently, so a small off-axis push on one axis is
dropped while the other is live. Triggers are one-dimensional — a `size` only.

**Gate shape** solves the round-throw problem: a physical stick caps its magnitude at 1, so a corner
push only reaches ~0.707 on each axis — a game reading `x` for one control and `y` for another can
never get a full diagonal.

| Gate | Effect |
|---|---|
| `Round` (default) | the raw radial throw, no remap — correct for radial aim |
| `Square` | stretch so corners reach `(±1, ±1)`; cardinals unchanged |
| `Scaled` | boost diagonals by `gateScale` (1.0 = Round, ~1.414 = Square) — a middle ground |

**Driving two controls off one stick.** A game reading `stick(Stick::Left).x` for turn and `.y` for
thrust selects `Square` (or `Scaled`) on the left stick and reads `stick()` as usual — full diagonals
work with no game-side math. The `input_probe` gate box shows it: under `Square` the processed dot
reaches the box corners; under `Round` it tracks the raw dot on the inscribed circle.

**Raw escape hatch.** `stickRaw()` / `triggerRaw()` return the hardware value before any dead-zone or
gate, so a game can read raw and processed at once — a calibration screen, or its own remap on one
axis while the platform processes the rest. Per-input scope: the config is per stick and per trigger.

## Controller vibration

Vibration is the pad's **output** channel — the only surface here that sends *to* the controller
rather than reading *from* it. You declare the motor state one tick at a time through a per-player
handle on the platform, exactly as you declare a frame through `renderer.renderFrame()`: strictly
declarative, resubmitted every tick, and **a tick with no call is silence**.

```cpp
#include "retropp/vibration.h"

// slot 0 elided for single-player; gamepad(n) for a specific slot
platform.gamepad().vibration({ .low = 200, .high = 60 });   // THIS tick's motor state
platform.gamepad().vibration({});                            // a silent tick
```

`gamepad(player)` names the device (a keyboard has nothing to vibrate, so a non-gamepad slot no-ops)
— the deliberate asymmetry with `input.player(n)`, which reads device-agnostically. The index clamps
into `[0, kMaxPlayers)`. It is the home for future gamepad output channels (LED color, adaptive
triggers).

**The value type — `MotorLevels`.** The same value is passed to the call, held by a pattern frame, and
returned by the resolver — no conversion at any step. Every motor is optional and defaults to 0 (`255`
= full), matching the audio mixer's `uint8` levels — output intensities are bytes, while input signals
(sticks, triggers) are `[0, 1]` floats.

```cpp
struct MotorLevels {
    std::uint8_t low          = 0;  // the big / heavy (low-frequency) motor
    std::uint8_t high         = 0;  // the small / light ("fine", high-frequency) motor
    std::uint8_t triggerLeft  = 0;  // left-trigger motor  (Xbox One+ and pads SDL reports it for)
    std::uint8_t triggerRight = 0;  // right-trigger motor
};
```

The two motors *are* the two fixed frequencies — SDL exposes amplitude only, no frequency control.
Trigger motors fire only on pads whose trigger-rumble capability SDL reports; a slot with no capable
pad no-ops. `float` fields are deliberately rejected (a literal `1` would read as `1/255` ≈ off).

**Patterns** reuse the animation grammar exactly (see [animation.md](animation.md)): a
`VibrationPattern` is a list of `VibrationFrame`s, a pure resolver reads it at an elapsed tick, and a
game-owned cursor plays it. How it plays — `single()` / `loopNTimes(n)` / `loopIndefinitely()` /
`playForDuration(d)` — is a `PlaybackMode` supplied at play time, never baked into the pattern.

```cpp
struct VibrationFrame {
    std::string_view         label{};     // optional symbolic id (empty = unnamed)
    MotorLevels              levels{};     // the motor state this frame holds
    std::chrono::nanoseconds duration{};   // real time; resolved to ticks via a TimingProfile
};
struct VibrationPattern {
    std::vector<VibrationFrame> frames;
    std::optional<std::size_t> indexOf(std::string_view) const noexcept;   // symbolic lookup
    const VibrationFrame*      find(std::string_view) const noexcept;
};

// the pure resolver — { levels, finished } at an elapsed tick (same shape as animation's sampleAnimation)
struct VibrationState { MotorLevels levels{}; bool finished = false; };
VibrationState sampleVibration(const VibrationPattern&, std::uint64_t elapsedTicks,
                               const TimingProfile&, PlaybackMode) noexcept;

// the game-owned cursor (mirrors AnimationPlayer field-for-field)
struct VibrationPlayer {
    static inline TimingProfile defaultTiming = TimingProfile::GameBoyColor;  // seeded by EngineConfig::setActive
    const VibrationPattern* pattern = nullptr;   // game-owned; must outlive the player
    TimingProfile           profile = defaultTiming;
    std::uint64_t           elapsedTicks = 0;
    bool                    playing = true;

    void advance(PlaybackMode mode = PlaybackMode::loopIndefinitely(), std::uint64_t deltaTicks = 1) noexcept;
    MotorLevels levels()   const noexcept;   // {} once a finished non-looping pattern ends (see below)
    bool        finished() const noexcept;
    void play() noexcept; void pause() noexcept; void stop() noexcept; void restart() noexcept;
    void seek(std::size_t frameIndex) noexcept; void seek(std::string_view label) noexcept;
};
```

Playing one is a cursor per tick, its levels fed to the call:

```cpp
VibrationPattern rumble{{ {"rise", {.low = 120}, 60ms}, {"peak", {.low = 255}, 90ms} }};
VibrationPlayer  buzz{.pattern = &rumble};
// each tick:
buzz.advance(PlaybackMode::single());
platform.gamepad().vibration(buzz.levels());
```

**Finished → silence.** Past a finite mode's end `levels()` returns `{}` (silence), *not* the last
frame the way animation holds its final frame — endless rumble reads as a broken game, so feeding a
finished player's `levels()` every tick auto-stops with no `finished()` check. The rule lives in the
resolver; the player is a thin cache over it.

**Gotcha — a frame needs a duration.** A frame with `.levels` but no `.duration` rounds to zero ticks
and is skipped over (never the resting frame, never a stall), so it silently does nothing. Give every
frame a duration.

**How the platform reaches the device.** You declare the full state every tick; the platform holds the last value flushed per slot and issues an SDL rumble call **only on a change**. A constant rumble declared every tick costs one call on the tick it changed, then zero device traffic until it changes again — the same idea as the renderer's "only draw what changed". Declaring `{}` (or making no call) is a change to silence, so pause / focus-loss need nothing special. The flush runs once per host frame that committed at least one tick, so a display outrunning the tick rate never resets a held rumble; the game does nothing beyond calling `vibration()`. On shutdown the platform zeroes the motors, so a held rumble never outlives the loop. A pad driver may hold a stop back to keep to its write rate (SDL's Switch Pro Controller driver writes at most once every 30 ms), so once any rumble has reached a pad the platform keeps the pads updating for 40 ms after the stop before it closes them; a program that rumbled takes that much longer to shut down, and one that never did closes at once.

**No master switch and no strength knob.** A game that wants no vibration simply never calls
`vibration()`; a user-facing rumble toggle is your own settings gating your own calls. Scale intensity
by scaling the `MotorLevels` you pass — the platform adds no multiplier.

The live showcase is the **`examples/input_probe/` vibration mode** (press `R`): while on, the left
stick drives the big motor, the right stick the small motor, and each trigger its own trigger motor —
the whole input→output loop in one object.

## Where to change things

- **Rebind / context-switch controls at runtime:** edit your map value (or keep one per context) and
  `platform.actions(map)` again — takes effect at the next pump. Learn the source the player wants
  with `platform.captureRequest()` / `platform.capturedSource()`.
- **Persist bindings:** serialize your map yourself; write the bytes through `SaveStore`
  ([persistence.md](persistence.md)).
- **Per-family button choices:** `FaceLabel*` for the printed-letter convention; explicit
  `onPad(family, …)` rows when you want different positions per family.
- **Tune an analog-to-digital feel:** `withThreshold(source, t)` per row; the defaults are
  `kTriggerThreshold` (0.30) and `kStickDirThreshold` (0.50).
- **Tune stick/trigger feel (dead-zone, gate):** build an `AnalogResponse` and
  `platform.analogResponse(...)` — per stick and per trigger, live-swappable like the map.
- **Drive controller vibration:** `platform.gamepad(player).vibration(MotorLevels)` each tick; author
  buzzes as a `VibrationPattern` played by a game-owned `VibrationPlayer` (mirrors animation).
- **Add a pad control the vocabulary lacks** (Elite paddles, PS touchpad click): one `PadButton`
  enumerator, one `resolvePadButton` case, and its entry in `padButtonFrom`'s candidates
  (`src/input_actions.cpp`) — additive.
- **Read what the player types:** `platform.textInput(player)` in each tick that reads text, and `in.textEntered()` in that tick — see [Typed text](#typed-text).
- **Read the mouse as a spinner:** `platform.relativePointer()` in each tick that reads it, then `in.rawDeltaX()/Y()`.
- **Read every finger:** `in.touches()` in the tick — see [Touch](#touch).
- **Bind a gesture:** a `Gesture::…` source in the row, like a key; `Gesture::Drag` for a stick-shaped read.
- **Tune a gesture's feel:** build a `TouchResponse` and `platform.touchResponse(...)` — live-swappable like the map.
- **Put touch controls on the screen:** a `VirtualControls` value — a preset's `layout` or your own — handed to `platform.virtualControls(...)`, `update` in the tick, `draw` in the render; a row of the map binds a control as it binds a key, and a preset's `bindings` merge in with `add` — see [Virtual controls](#virtual-controls).
- **Let the player move or resize the touch controls:** edit each control's `landscape` / `portrait` place and resubmit; persist the places yourself.
- **Hide the OS cursor while the game draws its own:** `platform.cursorHidden()` in each tick that hides it.
- **Multiplayer:** assign devices to slots (`assignGamepad` / `assignKeyboard`) and read
  `player(n)`; the map is shared.
