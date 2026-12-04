#include "typing_keys.h"

#include <cstddef>

#include <SDL3/SDL_keyboard.h>
#include <SDL3/SDL_keycode.h>

namespace retropp::detail {

bool keyTypesText(SDL_Scancode key) noexcept {
    const SDL_Keycode code = SDL_GetKeyFromScancode(key, SDL_KMOD_NONE, false);
    if (code == SDLK_BACKSPACE || code == SDLK_KP_BACKSPACE) return true;
    return (code & SDLK_SCANCODE_MASK) == 0 && code >= SDLK_SPACE && code != SDLK_DELETE;
}

const bool* TypingKeys::actionKeys(const bool* keys, bool textInputOn,
                                   std::span<const SDL_Scancode> typed) noexcept {
    if (!textInputOn && typed.empty() && !anyHeldOut_) return keys;

    for (const SDL_Scancode key : typed) {
        if (key > SDL_SCANCODE_UNKNOWN && key < SDL_SCANCODE_COUNT) heldOut_[key] = true;
    }
    anyHeldOut_ = false;
    for (std::size_t i = 0; i < heldOut_.size(); ++i) {
        if (!keys[i]) {
            heldOut_[i] = false;  // released: back to the actions on its next press
        } else if (textInputOn && !heldOut_[i] && keyTypesText(static_cast<SDL_Scancode>(i))) {
            heldOut_[i] = true;
        }
        actionKeys_[i] = keys[i] && !heldOut_[i];
        anyHeldOut_    = anyHeldOut_ || heldOut_[i];
    }
    return actionKeys_.data();
}

}  // namespace retropp::detail
