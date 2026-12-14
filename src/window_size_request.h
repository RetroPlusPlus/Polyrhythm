#pragma once

#include <SDL3/SDL.h>

#include <cmath>
#include <optional>

#include "retropp/geometry.h"  // PixelSize

namespace retropp::detail {

// A window size the platform has been asked for, on its way to the renderer that draws the window.
// SdlPlatform::windowSize records it here; the renderer drawing that window takes it at the top of its next frame
// into its waiting change (output_change.h), together with a picture size set in the same tick, and applies it once
// that frame is submitted, so the first frame at both sizes is drawn into the resized window. A window no renderer
// draws takes it at the platform's next event pump. Scoped to the calling thread: the thread that ticks is the
// thread that renders and pumps.
struct WindowSizeRequest {
    SDL_Window* window = nullptr;
    PixelSize   size{};  // logical points, as SDL_SetWindowSize takes them
};

inline std::optional<WindowSizeRequest>& windowSizeRequestSlot() noexcept {
    thread_local std::optional<WindowSizeRequest> request;
    return request;
}

// Record `size` for `window`, replacing any size recorded and still untaken.
inline void requestWindowSize(SDL_Window* window, PixelSize size) noexcept {
    windowSizeRequestSlot() = WindowSizeRequest{.window = window, .size = size};
}

// The size recorded for `window`, cleared from the slot; nothing when none is recorded for it.
[[nodiscard]] inline std::optional<PixelSize> takeRequestedWindowSize(SDL_Window* window) noexcept {
    std::optional<WindowSizeRequest>& request = windowSizeRequestSlot();
    if (!request || request->window != window) return std::nullopt;
    const PixelSize size = request->size;
    request.reset();
    return size;
}

// Apply the size recorded for `window`, if any, and clear it. SDL_SetWindowSize resizes the window and its drawable
// before it returns.
inline void applyRequestedWindowSize(SDL_Window* window) noexcept {
    if (const std::optional<PixelSize> size = takeRequestedWindowSize(window)) {
        SDL_SetWindowSize(window, size->width, size->height);
    }
}

// The drawable `window` has at logical size `size`, in physical pixels: the size × the window's pixel density.
[[nodiscard]] inline PixelSize drawableAt(SDL_Window* window, PixelSize size) noexcept {
    const float density = SDL_GetWindowPixelDensity(window);
    return PixelSize{static_cast<int>(std::lround(static_cast<float>(size.width) * density)),
                     static_cast<int>(std::lround(static_cast<float>(size.height) * density))};
}

}  // namespace retropp::detail
