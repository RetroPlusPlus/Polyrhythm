#pragma once

#include <array>
#include <span>

#include <SDL3/SDL_scancode.h>

namespace retropp::detail {

// Whether a key types on the current keyboard layout: its unmodified keycode is printable (a letter, a
// digit, punctuation or space), or it is Backspace, which the text carries as '\b'. Enter, Tab, Escape,
// Delete, the arrows, the function keys, the modifiers and the keypad's other keycodes type nothing by
// this test.
[[nodiscard]] bool keyTypesText(SDL_Scancode key) noexcept;

// The keyboard state the action map samples while text input is on: a key that types is text, so it
// drives no action. A key is held out while it is down and either text input is on and the layout says
// it types (keyTypesText), or its press produced text this pump (`typed` — this covers a keypad digit
// under Num Lock, and an Enter that commits an input method's text). A held-out key returns to the
// actions only once it is released, so a key still down when text input stops stays out until it is let
// go. With text input off and no key held out, the keyboard state is used as it is.
class TypingKeys {
public:
    // The state to sample: `keys` itself when text input is off and no key is held out, otherwise a copy
    // with every held-out key up. `keys` is SDL_GetKeyboardState's array, indexed by SDL_Scancode; the
    // copy is valid until the next call.
    [[nodiscard]] const bool* actionKeys(const bool* keys, bool textInputOn,
                                         std::span<const SDL_Scancode> typed) noexcept;

private:
    std::array<bool, SDL_SCANCODE_COUNT> heldOut_{};     // keys out of the actions until released
    std::array<bool, SDL_SCANCODE_COUNT> actionKeys_{};  // the state handed back while any key is held out
    bool                                 anyHeldOut_ = false;
};

}  // namespace retropp::detail
