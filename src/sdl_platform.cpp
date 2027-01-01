#include "retropp/sdl_platform.h"

#include <SDL3/SDL_main.h>  // SDL_SetMainReady — the engine owns the entry-point handshake (SDL_MAIN_HANDLED)

#include "retropp/frame_acquire.h"
#include "retropp/icon.h"
#include "retropp/image.h"  // loadPngFromMemory — the program's baked icon
#include "retropp/output_rect.h"
#include "control_sampling.h"
#include "sdl_platform_testing.h"
#include "source_capture.h"
#include "touch_recognizer.h"
#include "typing_keys.h"
#include "window_size_request.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>
#include <stdexcept>
#include <string>
#include <utility>

#if defined(__ANDROID__)
#include <SDL3/SDL_system.h>  // SDL_GetAndroidJNIEnv, SDL_GetAndroidActivity
#include <jni.h>

#include "android_icon.h"
#include "app_lifecycle.h"
#endif

#if defined(__APPLE__)
#include <QuartzCore/CABase.h>  // CACurrentMediaTime — the clock the display link reports in
#include <objc/message.h>
#include <objc/runtime.h>
#endif

namespace retropp {

namespace {
[[noreturn]] void fail(const char* what) {
    throw std::runtime_error(std::string{what} + ": " + SDL_GetError());
}

// Ends a construction that failed: the reason is read before anything is torn down, since SDL_Quit clears it, then
// whatever exists is destroyed and the reason is thrown with the step's name.
[[noreturn]] void quitAndFail(const char* what, SDL_GPUDevice* gpu, SDL_Window* window) {
    const std::string why = SDL_GetError();
    if (gpu != nullptr) SDL_DestroyGPUDevice(gpu);
    if (window != nullptr) SDL_DestroyWindow(window);
    SDL_Quit();
    throw std::runtime_error(std::string{what} + ": " + why);
}

// Linux and Windows show the program's declared icon on the window from its first frame; the build bakes it into
// the program there (retropp_add_program's ICON), and bakes the program's named icons (ALTERNATE_ICONS) into it on
// macOS, Windows and Linux.
#if (defined(SDL_PLATFORM_LINUX) && !defined(SDL_PLATFORM_ANDROID)) || defined(SDL_PLATFORM_WINDOWS)
constexpr bool kWindowShowsDeclaredIcon = true;
#else
constexpr bool kWindowShowsDeclaredIcon = false;
#endif

// Hands a well-formed, non-empty icon to SDL, which converts it into a copy of its own. On a refusal the system's
// reason is logged and false returned.
bool setSdlWindowIcon(SDL_Window* window, const Icon& icon) {
    // SDL reads the pixels and never writes them; the surface wraps them without a copy.
    SDL_Surface* const surface = SDL_CreateSurfaceFrom(icon.width, icon.height, SDL_PIXELFORMAT_RGBA32,
                                                       const_cast<Rgba8*>(icon.pixels.data()), icon.width * 4);
    const bool set = surface != nullptr && SDL_SetWindowIcon(window, surface);
    if (!set) SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "The window's icon was refused: %s", SDL_GetError());
    SDL_DestroySurface(surface);
    return set;
}

// The names of the icons the program declares (retropp_add_program's ALTERNATE_ICONS), for the message that refuses a
// name it does not declare: in the program's order, and on iOS in alphabetical order.
#if defined(SDL_PLATFORM_ANDROID) || defined(SDL_PLATFORM_IOS)
// On a phone the system's record of the program holds them: on Android the launcher's aliases, on iOS the keys of the
// Info.plist's CFBundleAlternateIcons.
const std::vector<std::string>& phoneIconNames() noexcept {
#if defined(SDL_PLATFORM_ANDROID)
    return detail::androidIconNames();
#else
    return detail::iosIconNames();
#endif
}

std::string declaredIconNames() {
    std::string names;
    for (const std::string& name : phoneIconNames()) {
        if (!names.empty()) names += ", ";
        names += name;
    }
    return names.empty() ? std::string{"none"} : names;
}
#else
std::string declaredIconNames() {
    std::string names;
    for (const detail::AlternateIcon& icon : detail::alternateIconNames()) {
        if (!names.empty()) names += ", ";
        names += icon.name;
    }
    return names.empty() ? std::string{"none"} : names;
}
#endif

// How long the destructor keeps updating the pads after its stop, and how often: SDL's Switch driver
// writes a held-back stop on the first update 30 ms after its last write, and closing a pad then waits
// for the written packet.
constexpr std::chrono::milliseconds kStopSettle{40};
constexpr std::chrono::milliseconds kStopSettleStep{5};

// Raw normalized readings: a stick axis (SDL Sint16, [-32768, 32767]) to [-1, 1]; a trigger to [0, 1].
// These are the untouched hardware values — the configured AnalogResponse (dead-zone + gate) is applied
// on top, by applyStickResponse / applyTriggerResponse. Y follows SDL: down is positive.
float rawStickAxis(Sint16 raw) noexcept {
    return std::clamp(static_cast<float>(raw) / 32767.0f, -1.0f, 1.0f);
}
float rawTriggerAxis(Sint16 raw) noexcept {
    return std::clamp(static_cast<float>(raw) / 32767.0f, 0.0f, 1.0f);
}

// The raw-axis magnitude past which a gamepad axis event counts as device ACTIVITY for the
// active-device signal (matches the stick dead-zone: 0.15 × 32767).
constexpr Sint16 kAxisActivity = 4915;

// Keep the larger-magnitude value — the per-axis aggregation across a slot's pads for the raw
// stick/trigger reads (deterministic; no "first pad wins" surprise).
float maxMagnitude(float a, float b) noexcept {
    return std::abs(b) > std::abs(a) ? b : a;
}

using detail::stickDirValue;

// One open pad as the capture reads it: its routing, its family, and its six raw analog readings.
detail::CapturePad capturePad(SDL_Gamepad* handle, SDL_JoystickID id, int slot,
                              ControllerType family) noexcept {
    return detail::CapturePad{
        .id          = id,
        .slot        = slot,
        .family      = family,
        .rawLeftX    = rawStickAxis(SDL_GetGamepadAxis(handle, SDL_GAMEPAD_AXIS_LEFTX)),
        .rawLeftY    = rawStickAxis(SDL_GetGamepadAxis(handle, SDL_GAMEPAD_AXIS_LEFTY)),
        .rawRightX   = rawStickAxis(SDL_GetGamepadAxis(handle, SDL_GAMEPAD_AXIS_RIGHTX)),
        .rawRightY   = rawStickAxis(SDL_GetGamepadAxis(handle, SDL_GAMEPAD_AXIS_RIGHTY)),
        .rawTriggerL = rawTriggerAxis(SDL_GetGamepadAxis(handle, SDL_GAMEPAD_AXIS_LEFT_TRIGGER)),
        .rawTriggerR = rawTriggerAxis(SDL_GetGamepadAxis(handle, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER)),
    };
}

// Fold one down/valued source into a per-action value: a plain digital source contributes 1 on x, a
// trigger its pull on x; a component-tagged source contributes ±magnitude on its axis (up = -y, the
// stick convention).
void contribute(Vec2& value, Dir component, float magnitude) noexcept {
    switch (component) {
        case Dir::None:  value.x += magnitude; break;
        case Dir::Up:    value.y -= magnitude; break;
        case Dir::Down:  value.y += magnitude; break;
        case Dir::Left:  value.x -= magnitude; break;
        case Dir::Right: value.x += magnitude; break;
    }
}

// A virtual control's value on the axis of the direction `part` names (up is −y); 0 for Press and Vector.
float partComponent(Vec2 value, ControlPart part) noexcept {
    switch (part) {
        case ControlPart::Up:    return -value.y;
        case ControlPart::Down:  return value.y;
        case ControlPart::Left:  return -value.x;
        case ControlPart::Right: return value.x;
        case ControlPart::Press:
        case ControlPart::Vector: return 0.0f;
    }
    return 0.0f;
}

// While a window changes size, macOS shows the last frame drawn into it until the first frame at the new size
// arrives, and by default stretches that frame to the window's new size. NSViewLayerContentsPlacementTopLeft keeps it
// at its own size, pinned to the top-left corner, the corner a resize leaves in place. Set on the window's content
// view and every view in it, the Metal view the GPU device draws into included. On other platforms the call does
// nothing.
void holdContentsAtTopLeftWhileResizing(SDL_Window* window) noexcept {
#if defined(__APPLE__)
    constexpr long kTopLeft = 11;  // NSViewLayerContentsPlacementTopLeft
    void* const nswindow =
        SDL_GetPointerProperty(SDL_GetWindowProperties(window), SDL_PROP_WINDOW_COCOA_WINDOW_POINTER, nullptr);
    if (nswindow == nullptr) return;
    const auto send      = reinterpret_cast<id (*)(id, SEL)>(objc_msgSend);
    const auto count     = reinterpret_cast<unsigned long (*)(id, SEL)>(objc_msgSend);
    const auto at        = reinterpret_cast<id (*)(id, SEL, unsigned long)>(objc_msgSend);
    const auto placement = reinterpret_cast<void (*)(id, SEL, long)>(objc_msgSend);
    const SEL  setPlacement = sel_registerName("setLayerContentsPlacement:");
    const id   content      = send(static_cast<id>(nswindow), sel_registerName("contentView"));
    if (content == nullptr) return;
    placement(content, setPlacement, kTopLeft);
    const id subviews = send(content, sel_registerName("subviews"));
    const unsigned long n = count(subviews, sel_registerName("count"));
    for (unsigned long i = 0; i < n; ++i) {
        placement(at(subviews, sel_registerName("objectAtIndex:"), i), setPlacement, kTopLeft);
    }
#else
    (void)window;
#endif
}

#if defined(__ANDROID__)
// The kind as SDL's orientation hint names it: both landscape values, or both portrait values; Any names none, and
// with the window resizable SDL's activity then asks for every orientation under the device's rotation lock.
const char* orientationHint(Orientations kind) noexcept {
    switch (kind) {
        case Orientations::Landscape: return "LandscapeLeft LandscapeRight";
        case Orientations::Portrait:  return "Portrait PortraitUpsideDown";
        case Orientations::Any:       break;
    }
    return "";
}

// The kind as Android's ActivityInfo names the request: the values SDL's activity derives from the hint above on a
// resizable window.
constexpr int kScreenOrientationUserLandscape = 11;  // ActivityInfo.SCREEN_ORIENTATION_USER_LANDSCAPE
constexpr int kScreenOrientationUserPortrait  = 12;  // ActivityInfo.SCREEN_ORIENTATION_USER_PORTRAIT
constexpr int kScreenOrientationFullUser      = 13;  // ActivityInfo.SCREEN_ORIENTATION_FULL_USER

int screenOrientation(Orientations kind) noexcept {
    switch (kind) {
        case Orientations::Landscape: return kScreenOrientationUserLandscape;
        case Orientations::Portrait:  return kScreenOrientationUserPortrait;
        case Orientations::Any:       break;
    }
    return kScreenOrientationFullUser;
}

// Asks the activity for the kind through Activity.setRequestedOrientation, the call SDL's activity makes for it when
// the window opens. The screen turns at the next event pump.
void requestScreenOrientation(Orientations kind) noexcept {
    auto* const env      = static_cast<JNIEnv*>(SDL_GetAndroidJNIEnv());
    auto* const activity = static_cast<jobject>(SDL_GetAndroidActivity());
    if (env == nullptr || activity == nullptr) return;
    const jclass    cls    = env->GetObjectClass(activity);
    const jmethodID method = env->GetMethodID(cls, "setRequestedOrientation", "(I)V");
    if (method != nullptr) env->CallVoidMethod(activity, method, screenOrientation(kind));
    if (env->ExceptionCheck()) env->ExceptionClear();  // a refused request leaves the screen as it was
    env->DeleteLocalRef(cls);
    env->DeleteLocalRef(activity);
}
#endif
}  // namespace

SdlPlatform::SdlPlatform(const EngineConfig& config) : SdlPlatform(config, Devices::All) {}

std::unique_ptr<SdlPlatform> detail::SdlPlatformTestAccess::inputOnly(const EngineConfig& config) {
    return std::unique_ptr<SdlPlatform>(new SdlPlatform(config, SdlPlatform::Devices::InputOnly));
}

std::span<const SDL_Scancode> detail::SdlPlatformTestAccess::typedKeys(const SdlPlatform& platform) noexcept {
    return platform.pumpTypedKeys_;
}

SdlPlatform::SdlPlatform(const EngineConfig& config, Devices devices)
    : viewport_{config.viewport.width, config.viewport.height},
      capture_{std::make_unique<detail::SourceCapture>()},
      recognizer_{std::make_unique<detail::TouchRecognizer>()},
      typingKeys_{std::make_unique<detail::TypingKeys>()} {
    // The engine owns SDL's entry-point handshake: with SDL_MAIN_HANDLED defined (engine build), a game
    // writes a plain main() and the engine acknowledges main-thread readiness here, once, before SDL_Init.
    [[maybe_unused]] static const bool mainReady = [] { SDL_SetMainReady(); return true; }();
    SDL_SetHint(SDL_HINT_TOUCH_MOUSE_EVENTS, "0");  // a finger is the pointer by the platform's own rule (fingerEvent)
    SDL_SetHint(SDL_HINT_MOUSE_TOUCH_EVENTS, "0");  // a mouse is never a finger
#if defined(__ANDROID__)
    // A device with no stick and no hat — a keyboard with arrow keys, a remote — is a keyboard: it is never
    // announced as a pad, and its arrows, Enter and Escape arrive as keys. SDL reads the hint as it announces a
    // device, and SDL_Init announces the first ones.
    SDL_SetHint(SDL_HINT_TV_REMOTE_AS_JOYSTICK, "0");
#endif
    const SDL_InitFlags subsystems = devices == Devices::InputOnly
                                         ? SDL_INIT_VIDEO | SDL_INIT_GAMEPAD
                                         : SDL_INIT_VIDEO | SDL_INIT_GAMEPAD | SDL_INIT_AUDIO;
    if (!SDL_Init(subsystems)) {
        quitAndFail("SDL_Init failed", nullptr, nullptr);
    }

    // Window size = viewport × windowScale in LOGICAL points, clamped down so it fits the primary
    // display's usable area (fitWindowScale) — so the window is always an integer multiple of the
    // game's native resolution and never opens larger than the screen, even for a large viewport.
    // The usable bounds are queried before the window exists, off the primary display; a query
    // failure passes a degenerate {0,0} so fitWindowScale falls back to the unclamped target.
    // On Android the window is the screen; it is made resizable so the screen turns as the device does, and
    // WindowConfig::orientations holds one kind through SDL's orientation hint.
    PixelSize usable{};
    if (const SDL_DisplayID disp = SDL_GetPrimaryDisplay(); disp != 0) {
        if (SDL_Rect bounds{}; SDL_GetDisplayUsableBounds(disp, &bounds)) {
            usable = PixelSize{bounds.w, bounds.h};
        }
    }
    const PixelSize vp{config.viewport.width, config.viewport.height};
    const int scale = fitWindowScale(vp, usable, config.enhancements.windowScale);

    // HIGH_PIXEL_DENSITY: the window's drawable is created at the display's PHYSICAL pixel
    // resolution (on a 2× Retina panel, a 640-logical-point window has a 1280-pixel drawable).
    // drawableSize() reports SDL_GetWindowSizeInPixels (true physical pixels) and the renderer fills the
    // drawable under its scale mode, so the art renders crisp at native resolution.
    // BORDERLESS is OR-ed in at creation (never applied after the fact) when the config asks for it, so
    // an app drawing its own chrome never sees the native title bar/border flash for even one frame.
    SDL_WindowFlags flags = SDL_WINDOW_HIGH_PIXEL_DENSITY;
    if (config.window.suppressNativeWindowChrome) {
        flags |= SDL_WINDOW_BORDERLESS;
        chromeSuppressed_ = true;
    }
    orientations_ = config.window.orientations;
#if defined(__ANDROID__)
    // On Android a resizable window asks for every orientation under the device's own rotation lock, and the
    // hint, set only for a declared kind, holds that kind either way up.
    flags |= SDL_WINDOW_RESIZABLE;
    if (orientations_ != Orientations::Any) SDL_SetHint(SDL_HINT_ORIENTATIONS, orientationHint(orientations_));
#endif
    window_ = SDL_CreateWindow(config.window.title.c_str(), vp.width * scale, vp.height * scale, flags);
    if (!window_) {
        quitAndFail("SDL_CreateWindow failed", nullptr, nullptr);
    }
#if defined(__ANDROID__)
    // The window is the screen and is fullscreen from the start; its chrome is the system bars, which a program
    // that declares no chrome hides before its first frame.
    fullscreen_       = true;
    chromeSuppressed_ = false;
    if (config.window.suppressNativeWindowChrome) suppressNativeWindowChrome(true);
    // The named icon Android kept from the last run shows on the launcher; the task's card among the recent apps shows
    // it from the first frame, and icon() reads it from the first tick.
    if (std::string kept = detail::androidShownIcon(); !kept.empty()) {
        detail::androidTaskIcon(kept);
        shownIcon_ = Icon{.name = std::move(kept)};
    }
#endif
    // On Linux and Windows the window and its taskbar button show the program's declared icon from the first frame.
    if constexpr (kWindowShowsDeclaredIcon) {
        if (!detail::programIconPng().empty()) windowIcon(Icon{});
    }

    // The window and the input are all an input-only platform has: no GPU device, nothing drawn. Its
    // window is paced by the display all the same.
    if (devices == Devices::InputOnly) {
        SDL_SetWindowHitTest(window_, &SdlPlatform::hitTest, this);
        startDisplayLink();
#if defined(__ANDROID__)
        SDL_AddEventWatch(&SdlPlatform::appEvent, this);  // the program leaving the screen and coming back
#endif
        return;
    }

    // Created with every shader format the supported backends accept so SDL picks an
    // available backend (Vulkan/SPIRV, D3D12/DXIL, Metal/MSL). The device requires a
    // valid format set at creation even before any pipeline is bound.
    gpu_ = SDL_CreateGPUDevice(
        SDL_GPU_SHADERFORMAT_SPIRV | SDL_GPU_SHADERFORMAT_DXIL | SDL_GPU_SHADERFORMAT_METALLIB,
        /*debug_mode=*/false, /*name=*/nullptr);
    if (!gpu_) {
        quitAndFail("SDL_CreateGPUDevice failed", nullptr, window_);
    }

    if (!SDL_ClaimWindowForGPUDevice(gpu_, window_)) {
        quitAndFail("SDL_ClaimWindowForGPUDevice failed", gpu_, window_);
    }

    holdContentsAtTopLeftWhileResizing(window_);
    detail::setMetalDrawableCount(window_, 2);
    startDisplayLink();

    // Present at the display's refresh. VSYNC is SDL_GPU's default and guaranteed supported; it is set explicitly
    // because the host's pacing rests on it: each present is shown at a refresh, and on Metal the drawable the next
    // frame takes at the top of the iteration comes free when the display has shown one.
    SDL_SetGPUSwapchainParameters(gpu_, window_, SDL_GPU_SWAPCHAINCOMPOSITION_SDR,
                                  SDL_GPU_PRESENTMODE_VSYNC);

    // Install the draggable-region hit-test once, with `this` as the userdata. The OS window manager
    // consults it during event processing and drags the window when a press lands in a game-declared
    // region. draggableRegions_ is empty until the game declares a set, so this is inert by default.
    SDL_SetWindowHitTest(window_, &SdlPlatform::hitTest, this);

    // Apply the startup fullscreen toggle once. Default (false) leaves the faithful windowed
    // baseline untouched; a host that opts in opens straight into fullscreen.
    if (config.enhancements.fullscreen) {
        fullscreen(true);
    }
#if defined(__ANDROID__)
    SDL_AddEventWatch(&SdlPlatform::appEvent, this);  // the program leaving the screen and coming back
#endif
}

SdlPlatform::~SdlPlatform() {
#if defined(__ANDROID__)
    SDL_RemoveEventWatch(&SdlPlatform::appEvent, this);  // first: no event reaches a platform going away
#endif
    // Reverse construction order. Stop every pad's motors first, so a rumble never outlives the program;
    // a game never sends a stop of its own at shutdown. A pad driver may hold a stop back to keep to its
    // write rate and send it on a later device update (SDL's Switch driver writes at most once every
    // 30 ms), and a closed pad gets no update, so when a rumble call has reached a pad the platform
    // updates the pads for kStopSettle before closing them. A program that never rumbled closes at once.
    for (const OpenPad& pad : pads_) {
        SDL_RumbleGamepad(pad.handle, 0, 0, 0);
        SDL_RumbleGamepadTriggers(pad.handle, 0, 0, 0);
    }
    if (rumbleSent_ && !pads_.empty()) {
        const Uint64 settled = SDL_GetTicks() + static_cast<Uint64>(kStopSettle.count());
        do {
            SDL_UpdateGamepads();
            SDL_Delay(static_cast<Uint32>(kStopSettleStep.count()));
        } while (SDL_GetTicks() < settled);
    }
    for (const OpenPad& pad : pads_) {
        SDL_CloseGamepad(pad.handle);
    }
    displayLink_.stop();  // the link holds the window, so it stops before the window goes
    if (gpu_ && window_) SDL_ReleaseWindowFromGPUDevice(gpu_, window_);
    if (gpu_) SDL_DestroyGPUDevice(gpu_);
    if (window_) SDL_DestroyWindow(window_);
    SDL_Quit();
}

void SdlPlatform::openGamepad(SDL_JoystickID id) {
    for (const OpenPad& pad : pads_) {
        if (pad.id == id) return;  // already open
    }
    if (SDL_Gamepad* handle = SDL_OpenGamepad(id)) {
        // Detect the family so labeled sources, family-qualified rows, and glyph prompts adapt.
        // Every pad enters at slot 0 (the all-devices-to-player-0 default); assignGamepad re-routes.
        pads_.push_back(OpenPad{handle, id, controllerTypeFrom(SDL_GetGamepadType(handle)), 0});
    }
}

void SdlPlatform::closeGamepad(SDL_JoystickID id) {
    std::erase_if(pads_, [&](OpenPad& pad) {
        if (pad.id != id) return false;
        SDL_CloseGamepad(pad.handle);
        return true;
    });
}

void SdlPlatform::assignGamepad(SDL_JoystickID id, int player) {
    const int slot = std::clamp(player, 0, kMaxPlayers - 1);
    for (OpenPad& pad : pads_) {
        if (pad.id == id) pad.slot = slot;
    }
}

void SdlPlatform::assignKeyboard(int player) {
    keyboardSlot_ = std::clamp(player, 0, kMaxPlayers - 1);
    applyTextInput();  // the window's text input follows the keyboard to its new slot
}

std::vector<GamepadInfo> SdlPlatform::connectedGamepads() const {
    std::vector<GamepadInfo> out;
    out.reserve(pads_.size());
    for (const OpenPad& pad : pads_) {
        out.push_back(GamepadInfo{pad.id, pad.family, pad.slot});
    }
    return out;
}

void SdlPlatform::captureRequest(int player) {
    const int slot = std::clamp(player, 0, kMaxPlayers - 1);
    std::vector<detail::CapturePad> onSlot;
    for (const OpenPad& pad : pads_) {
        if (pad.slot == slot) onSlot.push_back(capturePad(pad.handle, pad.id, pad.slot, pad.family));
    }
    // A finger already down at the request is not a press.
    const bool fingerDown = slot == keyboardSlot_ &&
                            std::any_of(fingers_.begin(), fingers_.end(),
                                        [](const FingerState& f) { return !f.ended; });
    capture_->request(slot, onSlot, analogResponse_, fingerDown);
}

std::optional<CapturedSource> SdlPlatform::capturedSource(int player) const noexcept {
    return capture_->answer(std::clamp(player, 0, kMaxPlayers - 1));
}

void SdlPlatform::forwardToCapture(const SDL_Event& event) {
    SDL_JoystickID which = 0;
    switch (event.type) {
        case SDL_EVENT_KEY_DOWN:
        case SDL_EVENT_MOUSE_BUTTON_DOWN:
            capture_->event(event, keyboardSlot_, nullptr, analogResponse_);
            return;
        case SDL_EVENT_GAMEPAD_BUTTON_DOWN: which = event.gbutton.which; break;
        case SDL_EVENT_GAMEPAD_AXIS_MOTION: which = event.gaxis.which;   break;
        default: return;
    }
    for (const OpenPad& pad : pads_) {
        if (pad.id != which) continue;
        const detail::CapturePad readings = capturePad(pad.handle, pad.id, pad.slot, pad.family);
        capture_->event(event, keyboardSlot_, &readings, analogResponse_);
        return;
    }
}

void SdlPlatform::emitVibration(int player, const MotorLevels& levels) noexcept {
    // Effectively "until changed": the flush re-issues on the next diff, and a stop is a declared-silence
    // diff, so a held value must not time out on its own. SDL_RumbleGamepad cancels-and-replaces
    // atomically, so a value change is seamless (no stop-then-start gap).
    constexpr Uint32 kHoldMs = 0xFFFFFFFFu;
    const auto scale = [](std::uint8_t v) noexcept -> Uint16 {
        return static_cast<Uint16>(static_cast<int>(v) * 257);  // 0..255 → 0..65535 exactly
    };
    for (const OpenPad& pad : pads_) {
        if (pad.slot != player) continue;
        const SDL_PropertiesID props = SDL_GetGamepadProperties(pad.handle);
        if (SDL_GetBooleanProperty(props, SDL_PROP_GAMEPAD_CAP_RUMBLE_BOOLEAN, false)) {
            SDL_RumbleGamepad(pad.handle, scale(levels.low), scale(levels.high), kHoldMs);
            rumbleSent_ = true;
        }
        if (SDL_GetBooleanProperty(props, SDL_PROP_GAMEPAD_CAP_TRIGGER_RUMBLE_BOOLEAN, false)) {
            SDL_RumbleGamepadTriggers(pad.handle, scale(levels.triggerLeft), scale(levels.triggerRight),
                                      kHoldMs);
            rumbleSent_ = true;
        }
    }
}

void SdlPlatform::emitTextInput(int player, bool on) noexcept {
    textWanted_[static_cast<std::size_t>(player)] = on;
    applyTextInput();
}

void SdlPlatform::applyTextInput() noexcept {
    const bool wanted = textWanted_[static_cast<std::size_t>(keyboardSlot_)];
    if (wanted == SDL_TextInputActive(window_)) return;
    if (wanted) {
        SDL_StartTextInput(window_);
    } else {
        SDL_StopTextInput(window_);
    }
}

void SdlPlatform::pumpEvents() {
    // Relative quantities are per-PUMP: reset, accumulate from this pump's events, and the run loop
    // sums them across pumps between ticks (so motion is never lost on a zero-tick frame). The
    // device-activity flags are per-pump too — the active-device signal persists on the sample and
    // only moves when a device actually produces input. A finger's edges are per pump as the relative
    // quantities are: a finger lifted in this pump is in this pump's sample with `ended` and gone from the
    // next.
    std::erase_if(fingers_, [](const FingerState& f) { return f.ended; });
    for (FingerState& f : fingers_) f.began = false;
    touchActivityThisPump_ = false;
    frameRawDX_ = 0.0f;
    frameRawDY_ = 0.0f;
    frameWheel_ = 0.0f;
    kbActivityThisPump_ = false;
    padActivityThisPump_.fill(false);
    pumpText_.clear();
    pumpTypedKeys_.clear();
    lastKeyDown_ = SDL_SCANCODE_UNKNOWN;

    // A window size recorded since the last pump and not taken by a renderer's frame: a window no renderer draws
    // takes it here.
    detail::applyRequestedWindowSize(window_);

    int windowW = 0;
    int windowH = 0;
    SDL_GetWindowSize(window_, &windowW, &windowH);  // the fingers' normalized positions scale by it

    SDL_Event event;
    while (SDL_PollEvent(&event)) {
        switch (event.type) {
            case SDL_EVENT_QUIT:
            case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
                quit_ = true;
                break;
            case SDL_EVENT_GAMEPAD_ADDED:
                openGamepad(event.gdevice.which);
                break;
            case SDL_EVENT_GAMEPAD_REMOVED:
                closeGamepad(event.gdevice.which);
                break;
            case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
            case SDL_EVENT_GAMEPAD_AXIS_MOTION:
                // Device activity for the active-device signal. A button press always counts; axis
                // motion counts past the dead-zone (so stick drift doesn't steal the glyphs).
                if (event.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN ||
                    std::abs(static_cast<int>(event.gaxis.value)) > kAxisActivity) {
                    const SDL_JoystickID which = (event.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN)
                                                     ? event.gbutton.which
                                                     : event.gaxis.which;
                    for (const OpenPad& pad : pads_) {
                        if (pad.id == which) {
                            padActivityThisPump_[static_cast<std::size_t>(pad.slot)] = true;
                            padActivityFamily_[static_cast<std::size_t>(pad.slot)]   = pad.family;
                            break;
                        }
                    }
                }
                break;
            case SDL_EVENT_KEY_DOWN:
                kbActivityThisPump_ = true;
                lastKeyDown_        = event.key.scancode;
                // Backspace edits the text, so while text input is on each press — a held key's repeats
                // included — is '\b' in the text, in its place among the characters typed around it.
                if ((event.key.key == SDLK_BACKSPACE || event.key.key == SDLK_KP_BACKSPACE) &&
                    SDL_TextInputActive(window_)) {
                    pumpText_ += '\b';
                }
                break;
            case SDL_EVENT_TEXT_INPUT:
                // Committed text, for the keyboard's slot. SDL posts it only while text input is on, and
                // never for a control character. The text was typed by the key pressed last before this
                // event, so that key is kept out of the action map while it stays down. The event's text is
                // valid until the next poll, so it is copied here.
                if (event.text.text) pumpText_ += event.text.text;
                if (lastKeyDown_ != SDL_SCANCODE_UNKNOWN) pumpTypedKeys_.push_back(lastKeyDown_);
                break;
            case SDL_EVENT_MOUSE_MOTION:
                // Absolute position (window logical points) for the cursor map; relative motion (raw
                // device delta) accumulated for the spinner. In relative-capture mode SDL keeps the
                // position pinned and reports only the deltas — exactly what a spinner integrates.
                mouseWinX_  = event.motion.x;
                mouseWinY_  = event.motion.y;
                frameRawDX_ += event.motion.xrel;
                frameRawDY_ += event.motion.yrel;
                kbActivityThisPump_ = true;
                if (event.motion.which != SDL_TOUCH_MOUSEID) pointerSource_ = PointerSource::Mouse;
                break;
            case SDL_EVENT_MOUSE_BUTTON_DOWN:
            case SDL_EVENT_MOUSE_BUTTON_UP: {
                // The event's own position updates the cursor too: over an OS-drag (hit-test) region
                // the system suppresses motion events, so a click there would otherwise be judged at
                // wherever the cursor last moved inside app territory — not where it happened.
                mouseWinX_ = event.button.x;
                mouseWinY_ = event.button.y;
                if (event.button.which != SDL_TOUCH_MOUSEID) pointerSource_ = PointerSource::Mouse;
                const bool down = (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN);
                std::uint8_t bit = 0;
                switch (event.button.button) {
                    case SDL_BUTTON_LEFT:   bit = std::uint8_t{1} << static_cast<int>(MouseButton::Left);   break;
                    case SDL_BUTTON_RIGHT:  bit = std::uint8_t{1} << static_cast<int>(MouseButton::Right);  break;
                    case SDL_BUTTON_MIDDLE: bit = std::uint8_t{1} << static_cast<int>(MouseButton::Middle); break;
                    default: break;
                }
                if (down) {
                    mouseHeld_ |= bit;
                    kbActivityThisPump_ = true;
                } else {
                    mouseHeld_ = static_cast<std::uint8_t>(mouseHeld_ & ~bit);
                }
                break;
            }
            case SDL_EVENT_MOUSE_WHEEL:
                frameWheel_ += event.wheel.y;
                kbActivityThisPump_ = true;
                break;
            case SDL_EVENT_FINGER_DOWN:
            case SDL_EVENT_FINGER_MOTION:
            case SDL_EVENT_FINGER_UP:
            case SDL_EVENT_FINGER_CANCELED:
                fingerEvent(event.tfinger, static_cast<float>(windowW), static_cast<float>(windowH));
                break;
            default:
                break;
        }
        if (capture_->anyArmed()) forwardToCapture(event);
    }

    // Poll the absolute pointer position once per pump: the OS suppresses pointer events over
    // chrome-claimed areas (hit-test drag regions), so the event stream alone leaves the cursor
    // frozen at its last delivered position there. The global query minus the window origin is
    // ground truth every pump, in the same logical points the events carry. Skipped while captured —
    // the OS position is pinned in relative mode and the deltas are the signal. The poll runs only while
    // the pointer's most recent source is the mouse: a finger's position is never overwritten by SDL's
    // mouse, and a real mouse moving takes the pointer back.
    if (!pointerCaptured_ && pointerSource_ == PointerSource::Mouse) {
        float gx = 0.0f;
        float gy = 0.0f;
        SDL_GetGlobalMouseState(&gx, &gy);
        int wx = 0;
        int wy = 0;
        SDL_GetWindowPosition(window_, &wx, &wy);
        mouseWinX_ = gx - static_cast<float>(wx);
        mouseWinY_ = gy - static_cast<float>(wy);
    }
    recognizeGestures();
    buildSample();
}

void SdlPlatform::fingerEvent(const SDL_TouchFingerEvent& finger, float windowW, float windowH) {
    const float x  = finger.x * windowW;
    const float y  = finger.y * windowH;
    auto        it = std::find_if(fingers_.begin(), fingers_.end(),
                                  [&](const FingerState& f) { return f.id == finger.fingerID && !f.ended; });
    if (finger.type == SDL_EVENT_FINGER_DOWN && it == fingers_.end()) {
        if (fingers_.size() >= static_cast<std::size_t>(kMaxTouches)) return;  // capacity: not tracked
        // The first finger down while no finger is the pointer becomes it, and stays it until it lifts: a
        // finger already down does not take over at that lift, and the next finger down does.
        const bool pointer = !pointerFinger_.has_value();
        if (pointer) pointerFinger_ = finger.fingerID;
        fingers_.push_back(FingerState{.id = finger.fingerID, .winX = x, .winY = y,
                                       .pressure = finger.pressure, .began = true, .pointer = pointer,
                                       .downAt = std::chrono::nanoseconds{finger.timestamp}});
        it = std::prev(fingers_.end());
        // The control it came down on, decided once, against the controls in force and the canvas the renderer drew.
        if (controlsLive()) {
            const IntRect   blit     = blitRect();
            const PixelSize viewport = blitViewport();
            const float     density  = SDL_GetWindowPixelDensity(window_);
            const Vec2i     px{static_cast<int>(x * density), static_cast<int>(y * density)};
            it->control = controlSampler_->controlAt(controlCanvas(), viewport, windowToCanvas(px, blit, viewport).pos);
        }
    }
    if (it == fingers_.end()) return;  // a finger the platform does not track
    it->winX     = x;
    it->winY     = y;
    it->pressure = finger.pressure;
    const bool lifted = finger.type == SDL_EVENT_FINGER_UP || finger.type == SDL_EVENT_FINGER_CANCELED;
    if (lifted) {
        it->ended    = true;
        it->canceled = finger.type == SDL_EVENT_FINGER_CANCELED;
        it->endedAt  = std::chrono::nanoseconds{finger.timestamp};
    }
    touchActivityThisPump_ = true;

    // The pointer finger drives the pointer: its position, the left button, and the raw delta.
    if (!it->pointer || pointerFinger_ != finger.fingerID) return;
    constexpr auto kLeft = static_cast<std::uint8_t>(1u << static_cast<int>(MouseButton::Left));
    mouseWinX_     = x;
    mouseWinY_     = y;
    pointerSource_ = PointerSource::Finger;
    if (finger.type == SDL_EVENT_FINGER_DOWN) mouseHeld_ |= kLeft;
    if (finger.type == SDL_EVENT_FINGER_MOTION) {
        frameRawDX_ += finger.dx * windowW;
        frameRawDY_ += finger.dy * windowH;
    }
    if (lifted) {
        mouseHeld_ = static_cast<std::uint8_t>(mouseHeld_ & ~kLeft);
        pointerFinger_.reset();
    }
}

void SdlPlatform::recognizeGestures() {
    // The recognizer reads distances in density-independent points: a window logical point over the
    // display's content scale. A finger that came down on a virtual control is left out: it drives the control and
    // no gesture.
    const float scale = SDL_GetWindowDisplayScale(window_);
    std::array<detail::FingerSample, kMaxTouches> samples{};
    std::size_t                                   count      = 0;
    bool                                          fingerDown = false;
    for (const FingerState& f : fingers_) {
        if (f.control.has_value()) continue;
        samples[count++] = detail::FingerSample{
            .id       = f.id,
            .pos      = detail::densityIndependent(Vec2{f.winX, f.winY}, scale),
            .began    = f.began,
            .ended    = f.ended,
            .canceled = f.canceled,
            .pointer  = f.pointer,
            .downAt   = f.downAt,
            .endedAt  = f.endedAt,
        };
        fingerDown = fingerDown || !f.ended;
    }
    // The levels a capture reads: the recognizer's, and the pinch's two directions at their default
    // threshold, as a row with no override samples them.
    const auto captureLevels = [&] {
        detail::GestureSet levels = recognizer_->levels();
        const float        pinch  = recognizer_->pinch();
        if (-pinch >= sourceThreshold(Source{Gesture::PinchIn})) levels |= detail::gestureBit(Gesture::PinchIn);
        if (pinch >= sourceThreshold(Source{Gesture::PinchOut})) levels |= detail::gestureBit(Gesture::PinchOut);
        return levels;
    };
    const detail::GestureSet levelsBefore = captureLevels();
    recognizer_->update(std::span<const detail::FingerSample>{samples.data(), count},
                        std::chrono::nanoseconds{SDL_GetTicksNS()}, touchResponse_);
    if (capture_->anyArmed()) {
        capture_->event(keyboardSlot_, recognizer_->edges(), captureLevels() & ~levelsBefore, fingerDown);
    }
}

void SdlPlatform::buildSample() {
    const bool* keys = SDL_GetKeyboardState(nullptr);

    // The suppression rule's per-action family masks, computed once per pump: which families have
    // family-qualified Pad/Stick rows for each action (see input_actions.h).
    std::array<std::uint8_t, kMaxActions> qualifiedMasks{};
    for (const ActionBinding& row : actions_.rows()) {
        if (!row.source.family.has_value()) continue;
        if (row.source.kind != Source::Kind::Pad && row.source.kind != Source::Kind::Stick) continue;
        qualifiedMasks[row.action] |= static_cast<std::uint8_t>(
            1u << static_cast<unsigned>(*row.source.family));
    }

    // While text input is on, a key that types is text and drives no action (see typing_keys.h); with it
    // off, the keyboard state is sampled as it is.
    const bool* actionKeys = typingKeys_->actionKeys(keys, SDL_TextInputActive(window_), pumpTypedKeys_);

    for (int slot = 0; slot < kMaxPlayers; ++slot) {
        sampleSlot(slot, actionKeys, qualifiedMasks);
    }
}

IntRect SdlPlatform::blitRect() const {
    const IntRect drawn = outputRect();
    const EnhancementToggles& fill = EngineConfig::active.enhancements;
#if defined(__ANDROID__)
    // Before the first frame is drawn, the fit of the screen's safe area under the active config's scale mode,
    // placed by the active config's placement.
    if (drawn.width > 0 && drawn.height > 0) return drawn;
    SDL_Rect safe{};
    if (!SDL_GetWindowSafeArea(window_, &safe) || safe.w <= 0 || safe.h <= 0) {
        const PixelSize screen = drawableSize();
        safe                   = SDL_Rect{0, 0, screen.width, screen.height};
    }
    const PixelSize area{safe.w, safe.h};
    const IntRect   fit = fill.scale == ScaleMode::Fractional
                              ? fractionalScaleToFitRect(area, viewport_, fill.pixelAspect)
                              : integerScaleToFitRect(area, viewport_);
    const IntRect   placed = placePicture(area, PixelSize{fit.width, fit.height}, fill.picturePlacement);
    return IntRect{.x = safe.x + placed.x, .y = safe.y + placed.y, .width = placed.width, .height = placed.height};
#else
    // Before the first frame is drawn, the whole-multiple fit of the window, placed by the active config's placement.
    if (drawn.width > 0 && drawn.height > 0) return drawn;
    const PixelSize window = drawableSize();
    const IntRect   fit    = integerScaleToFitRect(window, viewport_);
    return placePicture(window, PixelSize{fit.width, fit.height}, fill.picturePlacement);
#endif
}

PixelSize SdlPlatform::blitViewport() const {
    const PixelSize drawn = outputViewport();
    return drawn.width > 0 && drawn.height > 0 ? drawn : viewport_;
}

IntRect SdlPlatform::controlCanvas() const {
    const IntRect bounds = outputCanvasBounds();
    if (bounds.width > 0 && bounds.height > 0) return bounds;
    const PixelSize viewport = blitViewport();
    return IntRect{0, 0, viewport.width, viewport.height};
}

bool SdlPlatform::controlsLive() const noexcept {
    if (!controlSampler_) return false;
    const VirtualControls& controls = controlSampler_->controls();
    return controls.visibility != ControlVisibility::Never && !controls.controls.empty();
}

void SdlPlatform::sampleSlot(int slot, const bool* keys,
                             const std::array<std::uint8_t, kMaxActions>& qualifiedMasks) {
    PlayerSample& out = sample_.players[static_cast<std::size_t>(slot)];
    out.held = ActionSet{};
    bool controlsSampled = false;  // the virtual controls read this slot's fingers in this pump
    out.values.fill(Vec2{0.0f, 0.0f});
    if (slot == keyboardSlot_) {
        out.text = pumpText_;
    } else {
        out.text.clear();
    }

    // ── The raw analog/pointer surface for this slot ──
    AnalogInput a;
    if (slot == keyboardSlot_) {
        a.rawDeltaX = frameRawDX_;
        a.rawDeltaY = frameRawDY_;
        a.wheel     = frameWheel_;
        a.mouseHeld = mouseHeld_;

        // Map the pointer into viewport space by inverting the renderer's blit. The blit destination is
        // the rect the renderer published for the frame it drew (blitRect(), read from output_rect.h),
        // whole multiples or a fractional fit, and the viewport is the one it published with that rect
        // (blitViewport()), so the mapped coordinate matches what is actually drawn at whatever size the
        // picture is. The rect is PHYSICAL pixels (HIGH_PIXEL_DENSITY window); the mouse event position is
        // LOGICAL points, so it is scaled by the window's pixel density before inversion. Under Canvas::Output
        // the map is unclamped: a position beyond the picture is its canvas pixel.
        const IntRect   blit     = blitRect();
        const PixelSize viewport = blitViewport();
        const auto      map      = outputCanvas() == Canvas::Output ? &windowToCanvas : &windowToViewport;
        const float density = SDL_GetWindowPixelDensity(window_);
        const Vec2i winPx{static_cast<int>(mouseWinX_ * density),
                          static_cast<int>(mouseWinY_ * density)};
        const ViewportHit hit = map(winPx, blit, viewport);
        a.cursor = hit.pos;
        // There is no meaningful absolute cursor while captured (the OS position is pinned); report
        // off-screen so a consumer doesn't draw a stale reticle during a spinner level.
        a.cursorOnScreen = hit.inside && !pointerCaptured_;

        // Every finger through the same inversion. A finger has a position while the pointer is captured.
        for (const FingerState& f : fingers_) {
            const Vec2i       px{static_cast<int>(f.winX * density), static_cast<int>(f.winY * density)};
            const ViewportHit at = map(px, blit, viewport);
            a.touches[static_cast<std::size_t>(a.touchCount++)] = Touch{
                .id       = f.id,
                .pos      = at.pos,
                .onScreen = at.inside,
                .pressure = f.pressure,
                .began    = f.began,
                .ended    = f.ended,
                .canceled = f.canceled,
            };
        }

        // The virtual controls' fingers, in canvas pixels under either canvas, so a control straddling the picture's
        // edge is hit where it is drawn — and, under ControlVisibility::Always, the mouse's pointer with the left
        // button held.
        if (controlsLive()) {
            std::array<detail::FingerAt, kMaxTouches + 1> at{};
            std::size_t                                   count = 0;
            for (const FingerState& f : fingers_) {
                const Vec2i px{static_cast<int>(f.winX * density), static_cast<int>(f.winY * density)};
                at[count++] = detail::FingerAt{.pos     = windowToCanvas(px, blit, viewport).pos,
                                               .id      = f.id,
                                               .down    = !f.ended,
                                               .control = f.control};
            }
            constexpr auto kLeft = static_cast<std::uint8_t>(1u << static_cast<int>(MouseButton::Left));
            if (controlSampler_->controls().visibility == ControlVisibility::Always && (mouseHeld_ & kLeft) != 0 &&
                pointerSource_ == PointerSource::Mouse) {
                at[count++] =
                    detail::FingerAt{.pos = windowToCanvas(winPx, blit, viewport).pos, .id = ~TouchId{0}, .down = true};
            }
            controlSampler_->sample(controlCanvas(), viewport, std::span<const detail::FingerAt>{at.data(), count},
                                    analogResponse_.leftStick);
            controlsSampled = true;
        }
    }
    // Raw sticks/triggers aggregate across the slot's pads by max magnitude per axis; the configured
    // dead-zone + gate then resolve each whole stick (a two-axis operation) once on the aggregate.
    for (const OpenPad& pad : pads_) {
        if (pad.slot != slot) continue;
        a.rawLeftX  = maxMagnitude(a.rawLeftX,  rawStickAxis(SDL_GetGamepadAxis(pad.handle, SDL_GAMEPAD_AXIS_LEFTX)));
        a.rawLeftY  = maxMagnitude(a.rawLeftY,  rawStickAxis(SDL_GetGamepadAxis(pad.handle, SDL_GAMEPAD_AXIS_LEFTY)));
        a.rawRightX = maxMagnitude(a.rawRightX, rawStickAxis(SDL_GetGamepadAxis(pad.handle, SDL_GAMEPAD_AXIS_RIGHTX)));
        a.rawRightY = maxMagnitude(a.rawRightY, rawStickAxis(SDL_GetGamepadAxis(pad.handle, SDL_GAMEPAD_AXIS_RIGHTY)));
        a.rawTriggerL = std::max(a.rawTriggerL, rawTriggerAxis(SDL_GetGamepadAxis(pad.handle, SDL_GAMEPAD_AXIS_LEFT_TRIGGER)));
        a.rawTriggerR = std::max(a.rawTriggerR, rawTriggerAxis(SDL_GetGamepadAxis(pad.handle, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER)));
        // The d-pad as a digital unit vector (up = -y, the stick convention), aggregated like the sticks.
        const float dx = (SDL_GetGamepadButton(pad.handle, SDL_GAMEPAD_BUTTON_DPAD_RIGHT) ? 1.0f : 0.0f) -
                         (SDL_GetGamepadButton(pad.handle, SDL_GAMEPAD_BUTTON_DPAD_LEFT) ? 1.0f : 0.0f);
        const float dy = (SDL_GetGamepadButton(pad.handle, SDL_GAMEPAD_BUTTON_DPAD_DOWN) ? 1.0f : 0.0f) -
                         (SDL_GetGamepadButton(pad.handle, SDL_GAMEPAD_BUTTON_DPAD_UP) ? 1.0f : 0.0f);
        a.dpadX = maxMagnitude(a.dpadX, dx);
        a.dpadY = maxMagnitude(a.dpadY, dy);
    }
    const Vec2 leftProcessed  = applyStickResponse(a.rawLeftX, a.rawLeftY, analogResponse_.leftStick);
    const Vec2 rightProcessed = applyStickResponse(a.rawRightX, a.rawRightY, analogResponse_.rightStick);
    a.leftX = leftProcessed.x;   a.leftY = leftProcessed.y;
    a.rightX = rightProcessed.x; a.rightY = rightProcessed.y;
    a.triggerL = applyTriggerResponse(a.rawTriggerL, analogResponse_.leftTrigger);
    a.triggerR = applyTriggerResponse(a.rawTriggerR, analogResponse_.rightTrigger);
    out.analog = a;

    // ── Sample the map: one pass over the rows; any active source sets its action's bit and folds
    //    into the action's value. Every row the game wrote samples; while text input is on, `keys`
    //    reads every key that types as up (see buildSample). ──
    for (const ActionBinding& row : actions_.rows()) {
        const Source& src = row.source;
        switch (src.kind) {
            case Source::Kind::Key:
                if (slot == keyboardSlot_ && keys && keys[src.key]) {
                    out.held.set(row.action, true);
                    contribute(out.values[row.action], src.component, 1.0f);
                }
                break;
            case Source::Kind::Mouse:
                if (slot == keyboardSlot_ &&
                    (mouseHeld_ & (std::uint8_t{1} << static_cast<int>(src.mouse))) != 0) {
                    out.held.set(row.action, true);
                    contribute(out.values[row.action], src.component, 1.0f);
                }
                break;
            case Source::Kind::Pad:
                for (const OpenPad& pad : pads_) {
                    if (pad.slot != slot) continue;
                    if (!padRowAppliesTo(src, pad.family, qualifiedMasks[row.action])) continue;
                    if (src.pad == PadButton::TriggerL || src.pad == PadButton::TriggerR) {
                        const auto axis = (src.pad == PadButton::TriggerL)
                                              ? SDL_GAMEPAD_AXIS_LEFT_TRIGGER
                                              : SDL_GAMEPAD_AXIS_RIGHT_TRIGGER;
                        const auto trig =
                            (src.pad == PadButton::TriggerL) ? analogResponse_.leftTrigger
                                                             : analogResponse_.rightTrigger;
                        const float v = applyTriggerResponse(
                            rawTriggerAxis(SDL_GetGamepadAxis(pad.handle, axis)), trig);
                        if (v > 0.0f) contribute(out.values[row.action], src.component, v);
                        if (v >= sourceThreshold(src)) out.held.set(row.action, true);
                    } else if (padButtonIsAnalog(src.pad)) {
                        // A stick-direction pseudo-button: digital past the threshold on that pad's own
                        // processed axis; contributes as a unit while down.
                        const Vec2 lv = applyStickResponse(
                            rawStickAxis(SDL_GetGamepadAxis(pad.handle, SDL_GAMEPAD_AXIS_LEFTX)),
                            rawStickAxis(SDL_GetGamepadAxis(pad.handle, SDL_GAMEPAD_AXIS_LEFTY)),
                            analogResponse_.leftStick);
                        const Vec2 rv = applyStickResponse(
                            rawStickAxis(SDL_GetGamepadAxis(pad.handle, SDL_GAMEPAD_AXIS_RIGHTX)),
                            rawStickAxis(SDL_GetGamepadAxis(pad.handle, SDL_GAMEPAD_AXIS_RIGHTY)),
                            analogResponse_.rightStick);
                        if (stickDirValue(src.pad, lv.x, lv.y, rv.x, rv.y) >= sourceThreshold(src)) {
                            out.held.set(row.action, true);
                            contribute(out.values[row.action], src.component, 1.0f);
                        }
                    } else if (SDL_GetGamepadButton(pad.handle,
                                                    resolvePadButton(src.pad, pad.family))) {
                        out.held.set(row.action, true);
                        contribute(out.values[row.action], src.component, 1.0f);
                    }
                }
                break;
            case Source::Kind::Stick:
                for (const OpenPad& pad : pads_) {
                    if (pad.slot != slot) continue;
                    if (!padRowAppliesTo(src, pad.family, qualifiedMasks[row.action])) continue;
                    const bool left = (src.stick == PadStick::Left);
                    const Vec2 v = applyStickResponse(
                        rawStickAxis(SDL_GetGamepadAxis(
                            pad.handle, left ? SDL_GAMEPAD_AXIS_LEFTX : SDL_GAMEPAD_AXIS_RIGHTX)),
                        rawStickAxis(SDL_GetGamepadAxis(
                            pad.handle, left ? SDL_GAMEPAD_AXIS_LEFTY : SDL_GAMEPAD_AXIS_RIGHTY)),
                        left ? analogResponse_.leftStick : analogResponse_.rightStick);
                    out.values[row.action].x += v.x;
                    out.values[row.action].y += v.y;
                    const float threshold = sourceThreshold(src);
                    if (v.x * v.x + v.y * v.y >= threshold * threshold) {
                        out.held.set(row.action, true);
                    }
                }
                break;
            case Source::Kind::Gesture: {
                // A level is held while it holds, an edge for the one pump the recognizer reports it,
                // Drag contributes its vector as a stick does and Pinch its value on x as a trigger does,
                // and their directions cross the row's threshold as a stick direction does.
                if (slot != keyboardSlot_) break;
                const Vec2  drag      = recognizer_->drag();
                const float pinch     = recognizer_->pinch();
                const float threshold = sourceThreshold(src);
                switch (src.gesture) {
                    case Gesture::Pinch:
                        out.values[row.action].x += pinch;
                        if (std::abs(pinch) >= threshold) out.held.set(row.action, true);
                        break;
                    case Gesture::PinchIn:
                    case Gesture::PinchOut:
                        if ((src.gesture == Gesture::PinchIn ? -pinch : pinch) >= threshold) {
                            out.held.set(row.action, true);
                            contribute(out.values[row.action], src.component, 1.0f);
                        }
                        break;
                    case Gesture::Drag:
                        out.values[row.action].x += drag.x;
                        out.values[row.action].y += drag.y;
                        if (drag.x * drag.x + drag.y * drag.y >= threshold * threshold) {
                            out.held.set(row.action, true);
                        }
                        break;
                    case Gesture::DragUp:
                    case Gesture::DragDown:
                    case Gesture::DragLeft:
                    case Gesture::DragRight: {
                        const float v = src.gesture == Gesture::DragUp     ? -drag.y
                                        : src.gesture == Gesture::DragDown ? drag.y
                                        : src.gesture == Gesture::DragLeft ? -drag.x
                                                                           : drag.x;
                        if (v >= threshold) {
                            out.held.set(row.action, true);
                            contribute(out.values[row.action], src.component, 1.0f);
                        }
                        break;
                    }
                    default: {
                        const bool level = src.gesture == Gesture::Hold || src.gesture == Gesture::LongPress;
                        const detail::GestureSet set = level ? recognizer_->levels() : recognizer_->edges();
                        if ((set & detail::gestureBit(src.gesture)) != 0) {
                            out.held.set(row.action, true);
                            contribute(out.values[row.action], src.component, 1.0f);
                        }
                        break;
                    }
                }
                break;
            }
            case Source::Kind::VirtualControl: {
                // The part from the controls sampled for the keyboard's slot this pump. Vector adds the D-pad's unit
                // direction or the stick's deflection, held past the row's threshold as a stick is; a press or a
                // direction holds and contributes as a key does, and a row with a threshold reads a direction from
                // the control's value against it.
                if (!controlsSampled) break;
                const detail::PartReading r = controlSampler_->reading(src.control, src.part);
                if (src.part == ControlPart::Vector) {
                    out.values[row.action].x += r.value.x;
                    out.values[row.action].y += r.value.y;
                    const float threshold = sourceThreshold(src);
                    if (r.value.x * r.value.x + r.value.y * r.value.y >= threshold * threshold) {
                        out.held.set(row.action, true);
                    }
                    break;
                }
                const bool down = src.threshold > 0.0f && src.part != ControlPart::Press
                                      ? partComponent(r.value, src.part) >= src.threshold
                                      : r.held;
                if (down) {
                    out.held.set(row.action, true);
                    contribute(out.values[row.action], src.component, 1.0f);
                }
                break;
            }
        }
    }

    // Contributions sum, then clamp to the unit box (a stick plus a held key never overdrives).
    for (Vec2& v : out.values) {
        v.x = std::clamp(v.x, -1.0f, 1.0f);
        v.y = std::clamp(v.y, -1.0f, 1.0f);
    }

    // ── Active device: moves only when a device produced input this pump; persists otherwise.
    //    Pads are evaluated first, then the keyboard and mouse, then a finger, so simultaneous activity
    //    resolves to the last of them deterministically. ──
    if (padActivityThisPump_[static_cast<std::size_t>(slot)]) {
        out.device = ActiveDevice{DeviceKind::Gamepad,
                                  padActivityFamily_[static_cast<std::size_t>(slot)]};
    }
    if (kbActivityThisPump_ && slot == keyboardSlot_) {
        out.device = ActiveDevice{DeviceKind::KeyboardMouse, ControllerType::Unknown};
    }
    if (touchActivityThisPump_ && slot == keyboardSlot_) {  // a finger wins over the keyboard in one pump
        out.device = ActiveDevice{DeviceKind::Touch, ControllerType::Unknown};
    }
}

// ── SdlAudioSink ──────────────────────────────────────────────────────────────────────────────────

SdlAudioSink::~SdlAudioSink() { stop(); }

void SdlAudioSink::audioCallback(void* userdata, SDL_AudioStream* stream, int additionalAmount,
                                 int /*totalAmount*/) {
    auto* self = static_cast<SdlAudioSink*>(userdata);
    if (additionalAmount <= 0 || !self->pull_) {
        return;
    }
    // additionalAmount is bytes; a stereo S16 frame is sizeof(AudioFrame) (4) bytes. Pull in fixed
    // chunks, silence-filling any underflow, and feed each chunk to the stream.
    constexpr int kFrameBytes = static_cast<int>(sizeof(AudioFrame));
    int framesNeeded = additionalAmount / kFrameBytes;
    std::array<AudioFrame, 512> buf{};
    while (framesNeeded > 0) {
        const int n = std::min(framesNeeded, static_cast<int>(buf.size()));
        const std::size_t got = self->pull_(std::span<AudioFrame>(buf.data(), static_cast<std::size_t>(n)));
        for (std::size_t i = got; i < static_cast<std::size_t>(n); ++i) {
            buf[i] = AudioFrame{};  // underflow → silence
        }
        SDL_PutAudioStreamData(stream, buf.data(), n * kFrameBytes);
        framesNeeded -= n;
    }
}

void SdlAudioSink::start(unsigned rate, int channels, AudioPullFn pull) {
    stop();  // idempotent restart
    pull_ = std::move(pull);
    // Request a small device buffer so a freshly-played note reaches the speakers promptly. A note's
    // onset latency is dominated by the device buffer (the ring is empty while idle), so SDL's larger
    // default would make presses feel late; ~256 frames ≈ 5 ms at 48 kHz. The ring still absorbs jitter
    // behind it. (CoreAudio's own output latency remains a floor below this.)
    SDL_SetHint(SDL_HINT_AUDIO_DEVICE_SAMPLE_FRAMES, "256");
    SDL_AudioSpec spec{};
    spec.format = SDL_AUDIO_S16;  // native-endian signed 16-bit — matches AudioFrame's int16 L/R
    spec.channels = channels;
    spec.freq = static_cast<int>(rate);
    stream_ = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, &audioCallback, this);
    if (!stream_) {
        pull_ = nullptr;
        fail("SDL_OpenAudioDeviceStream failed");
    }
    SDL_ResumeAudioStreamDevice(stream_);  // the device starts paused; begin draining
}

void SdlAudioSink::stop() {
    if (stream_ != nullptr) {
        SDL_DestroyAudioStream(stream_);  // guarantees the callback is not running afterward
        stream_ = nullptr;
    }
    pull_ = nullptr;  // safe to clear: the callback cannot fire past the destroy
}

void SdlPlatform::pointerCaptured(bool captured) {
    // SDL relative-mouse mode: hides + confines the OS cursor and reports unbounded relative motion.
    // On failure the tracked state stays as it was (the window mode is unchanged).
    if (SDL_SetWindowRelativeMouseMode(window_, captured)) {
        pointerCaptured_ = captured;
    }
}

void SdlPlatform::cursorVisible(bool visible) {
    // SDL show/hide of the OS cursor — independent of relative-mouse capture (which hides the cursor as
    // a side effect of confining it). Absolute cursor tracking is unaffected: input() keeps reporting
    // the position. On failure the tracked state is unchanged.
    if (visible ? SDL_ShowCursor() : SDL_HideCursor()) {
        cursorVisible_ = visible;
    }
}

PixelSize SdlPlatform::drawableSize() const {
    int width = 0;
    int height = 0;
    SDL_GetWindowSizeInPixels(window_, &width, &height);
    return PixelSize{width, height};
}

PixelSize SdlPlatform::windowSize() const {
    // Logical points (SDL window size is logical); user resizes and OS clamps are reflected here.
    int width  = 0;
    int height = 0;
    SDL_GetWindowSize(window_, &width, &height);
    return PixelSize{width, height};
}

void SdlPlatform::windowSize(PixelSize size) {
    // Logical points (SDL window size is logical); the drawable follows at × the display density. In fullscreen
    // SDL holds the size for the windowed state, so it is applied at once. Otherwise it is recorded
    // (window_size_request.h): the renderer drawing the window takes it into the change that waits for its first
    // frame, together with a picture size set in the same tick, and applies it once that frame is submitted, so
    // the frame drawn from the next tick is the first in the resized window (Renderer::viewport); on a window no
    // renderer draws, the next pump applies it.
#if defined(__ANDROID__)
    // On Android the window is the screen: a size asked for changes nothing.
    static_cast<void>(size);
#else
    if (fullscreen_) {
        SDL_SetWindowSize(window_, size.width, size.height);
        return;
    }
    detail::requestWindowSize(window_, size);
#endif
}

PixelSize SdlPlatform::usableDisplaySize() const {
#if defined(__ANDROID__)
    // On Android the screen's safe area: the screen less the system bars and the camera cutout.
    if (SDL_Rect safe{}; SDL_GetWindowSafeArea(window_, &safe) && safe.w > 0 && safe.h > 0) {
        return PixelSize{safe.w, safe.h};
    }
    return drawableSize();
#else
    SDL_Rect bounds{};
    const SDL_DisplayID disp = SDL_GetDisplayForWindow(window_);
    if (disp != 0 && SDL_GetDisplayUsableBounds(disp, &bounds)) {
        return PixelSize{bounds.w, bounds.h};
    }
    return drawableSize();  // safe fallback when the display can't be queried
#endif
}

void SdlPlatform::fullscreen(bool enabled) {
#if defined(__ANDROID__)
    // On Android the window is the screen and is fullscreen from the start: the set changes nothing.
    static_cast<void>(enabled);
#else
    // NULL fullscreen-mode = SDL3 borderless desktop fullscreen (a real macOS fullscreen Space;
    // a borderless desktop fill elsewhere). The window's fullscreen display mode is left unset, so
    // SDL keeps the desktop resolution; the renderer's fill handles the new drawable size. On
    // failure the tracked state stays as it was (the window is unchanged).
    if (SDL_SetWindowFullscreen(window_, enabled)) {
        fullscreen_ = enabled;
    }
#endif
}

void SdlPlatform::orientations(Orientations kind) {
    orientations_ = kind;
#if defined(__ANDROID__)
    // The hint names the same kind, so a request SDL sends on its own later (a change of the window's resizable
    // flag) asks for what this one did.
    SDL_SetHint(SDL_HINT_ORIENTATIONS, orientationHint(kind));
    requestScreenOrientation(kind);
#endif
}

void SdlPlatform::suppressNativeWindowChrome(bool suppress) {
#if defined(__ANDROID__)
    // On Android the chrome is the system bars, hidden and shown through SDL's immersive mode; the picture takes
    // the safe area that results at the next frame. On failure the tracked state stays as it was.
    if (SDL_SetWindowFullscreen(window_, suppress)) {
        chromeSuppressed_ = suppress;
    }
#else
    // SDL_SetWindowBordered adds/removes the native decorations live (bordered = !suppress). Runtime
    // toggle only — the no-flash-at-launch guarantee is the BORDERLESS creation flag in the ctor. On
    // failure the tracked state stays as it was (the window is unchanged), mirroring fullscreen.
    if (SDL_SetWindowBordered(window_, /*bordered=*/!suppress)) {
        chromeSuppressed_ = suppress;
    }
#endif
}

// ── Window placement + draggable regions ──────────────────────────────────────────

Vec2i SdlPlatform::windowPosition() const {
    int x = 0;
    int y = 0;
    SDL_GetWindowPosition(window_, &x, &y);  // logical points; top-left corner
    return Vec2i{x, y};
}

void SdlPlatform::windowPosition(Vec2i pos) {
    SDL_SetWindowPosition(window_, pos.x, pos.y);  // logical points, handed to the OS as given
}

// ── The window's icon ─────────────────────────────────────────────────────────────

void SdlPlatform::windowIcon(const Icon& icon) {
    const bool empty = icon.width == 0 && icon.height == 0 && icon.pixels.empty();
    if (!icon.name.empty() && !empty) {
        throw std::invalid_argument("Window::icon: an icon is a name or a picture; \"" + icon.name +
                                    "\" comes with a " + std::to_string(icon.width) + " x " +
                                    std::to_string(icon.height) + " picture");
    }
    if (!empty && (icon.width <= 0 || icon.height <= 0 ||
                   icon.pixels.size() != static_cast<std::size_t>(icon.width) * static_cast<std::size_t>(icon.height))) {
        throw std::invalid_argument("Window::icon: a " + std::to_string(icon.width) + " x " +
                                    std::to_string(icon.height) + " icon needs width x height pixels; it holds " +
                                    std::to_string(icon.pixels.size()));
    }
    if (!icon.name.empty()) {
#if defined(SDL_PLATFORM_ANDROID) || defined(SDL_PLATFORM_IOS)
        const std::vector<std::string>& names = phoneIconNames();
        if (std::find(names.begin(), names.end(), icon.name) == names.end()) {
            throw std::invalid_argument("Window::icon: no icon named \"" + icon.name +
                                        "\" is declared; the program declares " + declaredIconNames());
        }
#if defined(SDL_PLATFORM_ANDROID)
        // The launcher's icon: the named icon's alias enabled, then the shown one's disabled.
        if (detail::androidIcon(icon.name, shownIcon_.name)) shownIcon_ = Icon{.name = icon.name};
#else
        // The home screen's icon, which UIKit changes on its own queue; windowIcon() follows once it has.
        detail::setAlternateIcon(icon.name.c_str());
#endif
        return;
#else
        // The rendition the build baked of the declared file.
        const std::span<const std::uint8_t> png = detail::alternateIconPng(icon.name);
        if (png.empty()) {
            throw std::invalid_argument("Window::icon: no icon named \"" + icon.name +
                                        "\" is declared; the program declares " + declaredIconNames());
        }
#if defined(SDL_PLATFORM_MACOS)
        // AppKit reads the PNG for the Dock tile, so a program on macOS links no PNG decoder for it.
        const bool shown = detail::setDockIcon(png);
        if (!shown) {
            SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                        "The window's icon was refused: AppKit reads no picture from the icon named %s",
                        icon.name.c_str());
        }
#else
        const bool shown = setSdlWindowIcon(window_, iconFrom(loadPngFromMemory(png)));
#endif
        if (shown) shownIcon_ = Icon{.name = icon.name};
        return;
#endif
    }
    if (!empty) {
        if (setSdlWindowIcon(window_, icon)) shownIcon_ = icon;
        return;
    }
#if defined(SDL_PLATFORM_MACOS)
    // The Dock tile shows the application's own icon.
    detail::resetDockIcon();
    shownIcon_ = Icon{};
#elif defined(SDL_PLATFORM_ANDROID)
    // The program's own icon on the launcher: its alias enabled, then the named icon's disabled. A program that
    // declares no named icons shows its own there already.
    if (!detail::androidIconNames().empty() && detail::androidIcon("", shownIcon_.name)) shownIcon_ = Icon{};
#elif defined(SDL_PLATFORM_IOS)
    // The program's own icon on the home screen. A program that declares no named icons shows its own there already.
    if (!detail::iosIconNames().empty()) detail::setAlternateIcon(nullptr);
#else
    // On Linux and Windows the program's own icon is the declared one, which the build bakes in. With none declared
    // there is nothing to put back, and the window keeps the picture it shows.
    if constexpr (kWindowShowsDeclaredIcon) {
        if (const std::span<const std::uint8_t> png = detail::programIconPng(); !png.empty()) {
            Icon declared = iconFrom(loadPngFromMemory(png));
            if (setSdlWindowIcon(window_, declared)) shownIcon_ = std::move(declared);
        }
    }
#endif
}

#if defined(SDL_PLATFORM_IOS)
// The home screen's icon as UIKit last reported it: the named icon, or the program's own while UIKit names none. It is
// the icon iOS kept from the last run until a change, and the icon a change shows once iOS has applied it.
const Icon& SdlPlatform::windowIcon() const {
    shownIcon_ = Icon{.name = detail::alternateIconName()};
    return shownIcon_;
}
#endif

#if defined(__ANDROID__)
// The program leaving the screen: the gate closes and every machine thread parks — its battery save
// landed, audio production parked — and only then does the game's suspend action run, so what it reads
// is a machine standing still. The program back on the screen: the gate opens, the two pacing anchors
// clear so the next refresh covers no time, and the game's resume action runs before the next tick.
bool SDLCALL SdlPlatform::appEvent(void* userdata, SDL_Event* event) {
    auto* self = static_cast<SdlPlatform*>(userdata);
    switch (event->type) {
    case SDL_EVENT_WILL_ENTER_BACKGROUND:
        detail::AppLifecycle::shared().suspend();
        self->enterBackground();
        break;
    case SDL_EVENT_DID_ENTER_FOREGROUND:
        detail::AppLifecycle::shared().resume();
        self->pacingDeadline_ = std::chrono::nanoseconds::min();
        self->lastRefreshAt_  = std::chrono::nanoseconds::min();
        self->enterForeground();
        break;
    default:
        break;
    }
    return true;  // a watch's answer is ignored; the event stays queued
}
#endif

SDL_HitTestResult SDLCALL SdlPlatform::hitTest(SDL_Window* /*window*/, const SDL_Point* area, void* data) {
    auto* self = static_cast<SdlPlatform*>(data);
    // The hit-test point arrives in window LOGICAL points, exactly like a mouse-motion event. Map it into
    // viewport space through the same blit inversion the cursor uses: scale by the window's pixel density
    // to physical pixels, then invert the rect the renderer drew (blitRect(), read from output_rect.h) into
    // the viewport it published with it (blitViewport()), unclamped under Canvas::Output as the cursor is. A press
    // beyond the picture maps off-content (hit.inside == false) and never drags; a press in the content asks the
    // registered drag predicate (WindowLoop's shape containment) through the seam's dragHit.
    const IntRect   blit    = self->blitRect();
    const float     density = SDL_GetWindowPixelDensity(self->window_);
    const Vec2i     winPx{static_cast<int>(static_cast<float>(area->x) * density),
                          static_cast<int>(static_cast<float>(area->y) * density)};
    const ViewportHit hit = outputCanvas() == Canvas::Output ? windowToCanvas(winPx, blit, self->blitViewport())
                                                             : windowToViewport(winPx, blit, self->blitViewport());
    return (hit.inside && self->dragHit(hit.pos)) ? SDL_HITTEST_DRAGGABLE : SDL_HITTEST_NORMAL;
}

// ── Frame pacing ────────────────────────────────────────────────────────────────

std::chrono::nanoseconds SdlPlatform::nowMonotonic() const {
    // SDL_GetTicksNS: monotonic nanoseconds since SDL init — the same clock domain SDL_DelayPrecise
    // sleeps in, so the timer realization's deadline arithmetic and its sleep agree.
    return std::chrono::nanoseconds{static_cast<std::int64_t>(SDL_GetTicksNS())};
}

std::chrono::nanoseconds SdlPlatform::displayRefreshPeriod() const {
    // Live query of the display the window is currently on, so dragging the window to a different-refresh
    // monitor re-paces with no event handling. Period = 1 / refresh_rate; fall back to 60 Hz when the
    // rate is unknown (0) or the query fails, reusing the canonical Hz60 period constant.
    if (const SDL_DisplayID disp = SDL_GetDisplayForWindow(window_); disp != 0) {
        if (const SDL_DisplayMode* mode = SDL_GetCurrentDisplayMode(disp);
            mode && mode->refresh_rate > 0.0f) {
            return std::chrono::nanoseconds{
                static_cast<std::int64_t>(1'000'000'000.0 / mode->refresh_rate + 0.5)};
        }
    }
    return std::chrono::nanoseconds{static_cast<std::int64_t>(TickPeriodNs::Hz60)};
}

void SdlPlatform::sleepPrecise(std::chrono::nanoseconds duration) {
    // Guard > 0 before the Uint64 cast — a non-positive remainder must not underflow into a multi-century
    // sleep. SDL_DelayPrecise high-resolution-sleeps the bulk and busy-waits only the sub-ms tail.
    if (duration > std::chrono::nanoseconds::zero()) {
        SDL_DelayPrecise(static_cast<Uint64>(duration.count()));
    }
}

void SdlPlatform::startDisplayLink() {
#if defined(__APPLE__)
    if (displayLink_.start(window_)) {
        // CACurrentMediaTime() and SDL_GetTicksNS() both count mach_absolute_time, so the distance
        // between them is one constant, read once here.
        const auto media = std::chrono::nanoseconds{std::llround(CACurrentMediaTime() * 1e9)};
        offset_          = media - nowMonotonic();
    }
#endif
}

Refresh SdlPlatform::waitForRefresh() {
    // The renderer takes the drawable the frame draws into before anything else, so its wait for a free one falls
    // ahead of the event pump and input. When that wait ran across a refresh, the link has the refresh already and
    // the wait below returns at once; otherwise it waits for the next one.
    acquireFrame();

    // A window's display link does not fire for a window on no display, which a minimized or hidden window is,
    // so that window paces by timer.
    if ((SDL_GetWindowFlags(window_) & (SDL_WINDOW_MINIMIZED | SDL_WINDOW_HIDDEN)) != 0) {
        return Platform::waitForRefresh();
    }

    // A shown window waits for the display, however late the link's callback runs on a busy machine. A quarter
    // second with no refresh at all ends the wait with a timer frame, so the loop's quit path stays alive if the
    // display stops driving a window SDL reports shown.
    constexpr std::chrono::nanoseconds kLinkSilence = std::chrono::milliseconds{250};
    const std::chrono::nanoseconds     deadline     = nowMonotonic() + kLinkSilence;
    for (;;) {
        const std::chrono::nanoseconds                remaining = deadline - nowMonotonic();
        const std::optional<std::chrono::nanoseconds> target =
            remaining > std::chrono::nanoseconds::zero() ? displayLink_.wait(remaining) : std::nullopt;
        if (!target) return Platform::waitForRefresh();

        // A refresh whose time has gone by, or that is not past the previous frame's, cannot show this frame;
        // the next refresh does, and its frame time spans the ones the host was too late for.
        const std::chrono::nanoseconds displayAt = *target - offset_;
        if (displayAt <= nowMonotonic()) continue;
        if (lastRefreshAt_ != std::chrono::nanoseconds::min() && displayAt <= lastRefreshAt_) continue;

        const std::chrono::nanoseconds frameTime =
            lastRefreshAt_ == std::chrono::nanoseconds::min() ? std::chrono::nanoseconds::zero()
                                                              : displayAt - lastRefreshAt_;
        lastRefreshAt_ = displayAt;
        return Refresh{.displayAt = displayAt, .frameTime = frameTime, .fromDisplay = true};
    }
}

#if !defined(__APPLE__)
// No display link and no Metal layer here: the platform paces by timer (Platform::waitForRefresh()).
namespace detail {
struct DisplayLink::State {};
DisplayLink::DisplayLink()  = default;
DisplayLink::~DisplayLink() = default;
bool DisplayLink::start(SDL_Window*) { return false; }
void DisplayLink::stop() {}
std::optional<std::chrono::nanoseconds> DisplayLink::wait(std::chrono::nanoseconds) { return std::nullopt; }
bool setMetalDrawableCount(SDL_Window*, int) noexcept { return false; }
int  metalDrawableCount(SDL_Window*) noexcept { return 0; }
}  // namespace detail
#endif

// ── Threads ─────────────────────────────────────────────────────────────────────────

std::size_t SdlPlatform::coreCount() const {
    const int cores = SDL_GetNumLogicalCPUCores();
    return cores > 0 ? static_cast<std::size_t>(cores) : 0;
}

}  // namespace retropp
