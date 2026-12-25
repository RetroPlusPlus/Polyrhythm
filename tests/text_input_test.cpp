// Typed text: a tick declares Platform::textInput(player) and reads InputState::textEntered().
//
// TextEntered drives the run loop directly over a ManualClock: text pushed between two ticks reaches the
// next tick once, in order, on its own slot. TextInputFlush drives the windowed host over MockPlatform,
// which records each text-input change the flush emits. TypingKeys pins the keyboard state the action map
// samples while text input is on, over keyboard-state arrays built in the case. TextInputSdl runs an
// SdlPlatform with its window and input alone on SDL's dummy video driver: the window's text input
// follows the keyboard's slot, and a text event reaches that slot's sample.

#include <gtest/gtest.h>

#include <SDL3/SDL.h>

#include <array>
#include <memory>
#include <span>
#include <string>
#include <vector>

#include "retropp/engine_config.h"
#include "retropp/input.h"
#include "retropp/run_loop.h"
#include "retropp/sdl_platform.h"
#include "retropp/timing.h"
#include "retropp/vibration.h"
#include "retropp/windowed_host.h"
#include "src/sdl_platform_testing.h"  // detail::SdlPlatformTestAccess — a platform with input and no GPU device
#include "src/typing_keys.h"

#include "manual_clock.h"
#include "mock_platform.h"

namespace retropp {
namespace {

using test::ManualClock;
using test::MockPlatform;

constexpr auto kTickPeriod = TimingProfile::GameBoyColor.tickPeriod();

// A sample whose `slot` carries `text` and whose other slots carry none.
InputSample typed(std::string text, int slot = 0) {
    InputSample sample;
    sample.players[static_cast<std::size_t>(slot)].text = std::move(text);
    return sample;
}

// ── TextEntered — the run loop and InputState ────────────────────────────────────────────────────────

TEST(TextEntered, TypedAcrossTwoPumpsArrivesOnTheNextTickInOrder) {
    ManualClock clock;
    RunLoop     loop{clock};
    loop.advance();  // the lazy baseline
    std::vector<std::string> seen;
    loop.simTick([&](const InputState& in) { seen.emplace_back(in.textEntered()); });

    loop.setRawInput(typed("ab"));
    loop.setRawInput(typed("c"));
    clock.advanceBy(kTickPeriod);
    loop.advance();

    ASSERT_EQ(seen.size(), 1u);
    EXPECT_EQ(seen[0], "abc");
}

TEST(TextEntered, ACatchUpBatchDeliversTheTextToItsFirstTickOnly) {
    ManualClock clock;
    RunLoop     loop{clock};
    loop.advance();
    std::vector<std::string> seen;
    loop.simTick([&](const InputState& in) { seen.emplace_back(in.textEntered()); });

    loop.setRawInput(typed("x"));
    clock.advanceBy(kTickPeriod * 3);
    loop.advance();

    ASSERT_EQ(seen.size(), 3u);
    EXPECT_EQ(seen[0], "x");
    EXPECT_EQ(seen[1], "");
    EXPECT_EQ(seen[2], "");
}

TEST(TextEntered, ATickWithNothingTypedReadsEmptyAndTheTextDoesNotCarry) {
    ManualClock clock;
    RunLoop     loop{clock};
    loop.advance();
    std::vector<std::string> seen;
    loop.simTick([&](const InputState& in) { seen.emplace_back(in.textEntered()); });

    loop.setRawInput(typed("q"));
    clock.advanceBy(kTickPeriod);
    loop.advance();
    loop.setRawInput(InputSample{});
    clock.advanceBy(kTickPeriod);
    loop.advance();

    ASSERT_EQ(seen.size(), 2u);
    EXPECT_EQ(seen[0], "q");
    EXPECT_EQ(seen[1], "");

    const InputState fresh;
    for (int slot = 0; slot < kMaxPlayers; ++slot) {
        EXPECT_TRUE(fresh.player(slot).textEntered().empty()) << "slot " << slot;
    }
}

TEST(TextEntered, TextBelongsToItsSlot) {
    ManualClock clock;
    RunLoop     loop{clock};
    loop.advance();
    std::string slot0, slot1, single;
    loop.simTick([&](const InputState& in) {
        slot0  = in.player(0).textEntered();
        slot1  = in.player(1).textEntered();
        single = in.textEntered();
    });

    loop.setRawInput(typed("k", 1));
    clock.advanceBy(kTickPeriod);
    loop.advance();

    EXPECT_EQ(slot1, "k");
    EXPECT_EQ(slot0, "");
    EXPECT_EQ(single, "");
}

TEST(TextEntered, AZeroTickHostFrameKeepsTheTextForTheNextTick) {
    ManualClock clock;
    RunLoop     loop{clock};
    loop.advance();
    MockPlatform platform{2};
    // The first host frame covers no time and the second one tick period: the text is typed on a frame that
    // runs no tick.
    platform.scriptFrameTimes({std::chrono::nanoseconds::zero(), kTickPeriod});
    int pump = 0;
    platform.setOnPump([&] {
        ++pump;
        if (pump == 1) {
            platform.setSample(typed("a"));  // typed on a frame that runs no tick
        } else {
            platform.setSample(InputSample{});
        }
    });
    std::vector<std::string> seen;
    loop.simTick([&](const InputState& in) { seen.emplace_back(in.textEntered()); });

    WindowedHost{loop, platform}.run();

    ASSERT_EQ(seen.size(), 1u);
    EXPECT_EQ(seen[0], "a");
}

// ── TextInputFlush — the declaration, reconciled once per host frame that ran a tick ──────────────────
//
// Each case consumes the run loop's lazy baseline first, so the host's first iteration already ticks, and
// scripts the game time every host frame covers (MockPlatform::scriptFrameTimes): one tick period, so each
// iteration runs one tick.

TEST(TextInputFlush, ADeclarationEveryTickEmitsOnOnceThenDiffsAway) {
    ManualClock clock;
    RunLoop     loop{clock};
    loop.advance();
    MockPlatform platform{3};
    platform.scriptFrameTimes({kTickPeriod, kTickPeriod, kTickPeriod});
    loop.simTick([&](const InputState&) { platform.textInput(); });

    WindowedHost{loop, platform}.run();

    ASSERT_EQ(platform.flushedTextInputs().size(), 1u);
    EXPECT_EQ(platform.flushedTextInputs()[0].player, 0);
    EXPECT_TRUE(platform.flushedTextInputs()[0].on);
}

TEST(TextInputFlush, ATickWithoutTheCallEmitsOff) {
    ManualClock clock;
    RunLoop     loop{clock};
    loop.advance();
    MockPlatform platform{2};
    platform.scriptFrameTimes({kTickPeriod, kTickPeriod});
    int tick = 0;
    loop.simTick([&](const InputState&) {
        if (++tick == 1) platform.textInput();
    });

    WindowedHost{loop, platform}.run();

    ASSERT_EQ(platform.flushedTextInputs().size(), 2u);
    EXPECT_TRUE(platform.flushedTextInputs()[0].on);
    EXPECT_EQ(platform.flushedTextInputs()[1].player, 0);
    EXPECT_FALSE(platform.flushedTextInputs()[1].on);
}

TEST(TextInputFlush, AZeroTickHostFrameHoldsTheDeclaration) {
    ManualClock clock;
    RunLoop     loop{clock};
    loop.advance();
    MockPlatform platform{3};
    platform.scriptFrameTimes(
        {kTickPeriod, std::chrono::nanoseconds::zero(), kTickPeriod});  // the second frame runs no tick
    loop.simTick([&](const InputState&) { platform.textInput(); });

    WindowedHost{loop, platform}.run();

    ASSERT_EQ(platform.flushedTextInputs().size(), 1u);
    EXPECT_TRUE(platform.flushedTextInputs()[0].on);
}

TEST(TextInputFlush, TheSlotIndexClampsAndRoutesPerSlot) {
    MockPlatform platform{1};
    Platform&    seam = platform;

    seam.textInput(99);  // clamps to the last slot
    seam.flushDeclarations();
    ASSERT_EQ(platform.flushedTextInputs().size(), 1u);
    EXPECT_EQ(platform.flushedTextInputs()[0].player, kMaxPlayers - 1);
    EXPECT_TRUE(platform.flushedTextInputs()[0].on);

    seam.textInput(1);
    seam.flushDeclarations();
    ASSERT_EQ(platform.flushedTextInputs().size(), 3u);
    EXPECT_EQ(platform.flushedTextInputs()[1].player, 1);
    EXPECT_TRUE(platform.flushedTextInputs()[1].on);
    EXPECT_EQ(platform.flushedTextInputs()[2].player, kMaxPlayers - 1);
    EXPECT_FALSE(platform.flushedTextInputs()[2].on);
}

TEST(TextInputFlush, FlushDeclarationsFlushesVibrationToo) {
    ManualClock clock;
    RunLoop     loop{clock};
    loop.advance();
    MockPlatform platform{1};
    platform.scriptFrameTimes({kTickPeriod});
    loop.simTick([&](const InputState&) {
        platform.gamepad().vibration({.low = 200});
        platform.textInput();
    });

    WindowedHost{loop, platform}.run();

    ASSERT_EQ(platform.flushedVibrations().size(), 1u);
    EXPECT_EQ(platform.flushedVibrations()[0].levels, (MotorLevels{.low = 200}));
    ASSERT_EQ(platform.flushedTextInputs().size(), 1u);
    EXPECT_TRUE(platform.flushedTextInputs()[0].on);
}

// ── TypingKeys — the keyboard state the action map samples while text input is on ───────────────────

using KeyState = std::array<bool, SDL_SCANCODE_COUNT>;

TEST(TypingKeys, ALetterHeldWhileTextInputIsOnDrivesNoAction) {
    KeyState keys{};
    keys[SDL_SCANCODE_A] = true;

    detail::TypingKeys typing;
    EXPECT_FALSE(typing.actionKeys(keys.data(), true, {})[SDL_SCANCODE_A]);

    detail::TypingKeys off;
    EXPECT_TRUE(off.actionKeys(keys.data(), false, {})[SDL_SCANCODE_A]);
}

TEST(TypingKeys, KeysThatTypeNothingKeepDrivingActions) {
    constexpr std::array kNotTyping{SDL_SCANCODE_RETURN, SDL_SCANCODE_TAB,    SDL_SCANCODE_ESCAPE,
                                    SDL_SCANCODE_LEFT,   SDL_SCANCODE_F1,     SDL_SCANCODE_LSHIFT,
                                    SDL_SCANCODE_KP_ENTER, SDL_SCANCODE_DELETE};
    KeyState keys{};
    for (const SDL_Scancode key : kNotTyping) keys[key] = true;

    detail::TypingKeys typing;
    const bool*        sampled = typing.actionKeys(keys.data(), true, {});
    for (const SDL_Scancode key : kNotTyping) {
        EXPECT_FALSE(detail::keyTypesText(key)) << SDL_GetScancodeName(key);
        EXPECT_TRUE(sampled[key]) << SDL_GetScancodeName(key);
    }
}

TEST(TypingKeys, BackspaceIsATypingKey) {
    EXPECT_TRUE(detail::keyTypesText(SDL_SCANCODE_BACKSPACE));
    KeyState keys{};
    keys[SDL_SCANCODE_BACKSPACE] = true;

    detail::TypingKeys typing;
    EXPECT_FALSE(typing.actionKeys(keys.data(), true, {})[SDL_SCANCODE_BACKSPACE]);

    detail::TypingKeys off;
    EXPECT_TRUE(off.actionKeys(keys.data(), false, {})[SDL_SCANCODE_BACKSPACE]);
}

TEST(TypingKeys, AKeyThatTypedTextStaysOutUntilReleased) {
    ASSERT_FALSE(detail::keyTypesText(SDL_SCANCODE_KP_1));  // the layout test alone does not hold it out
    KeyState keys{};
    keys[SDL_SCANCODE_KP_1] = true;
    const std::array typedNow{SDL_SCANCODE_KP_1};

    detail::TypingKeys typing;
    EXPECT_FALSE(typing.actionKeys(keys.data(), true, typedNow)[SDL_SCANCODE_KP_1]);
    EXPECT_FALSE(typing.actionKeys(keys.data(), true, {})[SDL_SCANCODE_KP_1]);  // still down, still out

    keys[SDL_SCANCODE_KP_1] = false;
    EXPECT_FALSE(typing.actionKeys(keys.data(), true, {})[SDL_SCANCODE_KP_1]);
    keys[SDL_SCANCODE_KP_1] = true;
    EXPECT_TRUE(typing.actionKeys(keys.data(), false, {})[SDL_SCANCODE_KP_1]);  // released, then pressed with text off
}

TEST(TypingKeys, ATypingKeyHeldWhenTextInputStopsStaysOutUntilReleased) {
    KeyState keys{};
    keys[SDL_SCANCODE_A] = true;

    detail::TypingKeys typing;
    EXPECT_FALSE(typing.actionKeys(keys.data(), true, {})[SDL_SCANCODE_A]);
    EXPECT_FALSE(typing.actionKeys(keys.data(), false, {})[SDL_SCANCODE_A]);  // text off, still held

    keys[SDL_SCANCODE_A] = false;
    EXPECT_FALSE(typing.actionKeys(keys.data(), false, {})[SDL_SCANCODE_A]);
    keys[SDL_SCANCODE_A] = true;
    EXPECT_TRUE(typing.actionKeys(keys.data(), false, {})[SDL_SCANCODE_A]);
}

TEST(TypingKeys, WithTextInputOffAndNothingHeldOutTheStateIsPassedThrough) {
    KeyState keys{};
    keys[SDL_SCANCODE_A] = true;

    detail::TypingKeys typing;
    EXPECT_EQ(typing.actionKeys(keys.data(), false, {}), keys.data());
}

// ── TextInputSdl — an SdlPlatform on SDL's dummy video driver ─────────────────────────────────────────

// A platform with its window and input alone. Override priority, since the environment may name another
// video driver.
std::unique_ptr<SdlPlatform> inputOnlyPlatform() {
    SDL_SetHintWithPriority(SDL_HINT_VIDEO_DRIVER, "dummy", SDL_HINT_OVERRIDE);
    return detail::SdlPlatformTestAccess::inputOnly(EngineConfig{});
}

void pushText(SdlPlatform& platform, const char* text) {
    SDL_Event event{};
    event.text.type     = SDL_EVENT_TEXT_INPUT;
    event.text.windowID = SDL_GetWindowID(platform.sdlWindow());
    event.text.text     = text;
    ASSERT_TRUE(SDL_PushEvent(&event)) << SDL_GetError();
}

void pushKeyDown(SdlPlatform& platform, SDL_Scancode key, SDL_Keycode code = SDLK_UNKNOWN, bool repeat = false) {
    SDL_Event event{};
    event.key.type     = SDL_EVENT_KEY_DOWN;
    event.key.windowID = SDL_GetWindowID(platform.sdlWindow());
    event.key.scancode = key;
    event.key.key      = code;
    event.key.down     = true;
    event.key.repeat   = repeat;
    ASSERT_TRUE(SDL_PushEvent(&event)) << SDL_GetError();
}

TEST(TextInputSdl, TheKeyboardsSlotDeclaredStartsTextInputOnTheWindowAndUndeclaredStopsIt) {
    std::unique_ptr<SdlPlatform> platform = inputOnlyPlatform();
    SDL_Window* const            window   = platform->sdlWindow();
    EXPECT_FALSE(SDL_TextInputActive(window));

    platform->textInput();
    platform->flushDeclarations();
    EXPECT_TRUE(SDL_TextInputActive(window));

    platform->flushDeclarations();  // a tick without the call
    EXPECT_FALSE(SDL_TextInputActive(window));

    platform->textInput(2);  // the keyboard feeds slot 0
    platform->flushDeclarations();
    EXPECT_FALSE(SDL_TextInputActive(window));

    platform->assignKeyboard(2);
    EXPECT_TRUE(SDL_TextInputActive(window));
    platform->assignKeyboard(0);
    EXPECT_FALSE(SDL_TextInputActive(window));
}

TEST(TextInputSdl, APushedTextEventReachesTheKeyboardsSlotsSampleInOrderOnce) {
    std::unique_ptr<SdlPlatform> platform = inputOnlyPlatform();

    pushText(*platform, "\xC3\xA9!");  // a two-byte character and a one-byte one
    platform->pumpEvents();
    EXPECT_EQ(platform->input().players[0].text, "\xC3\xA9!");
    for (int slot = 1; slot < kMaxPlayers; ++slot) {
        EXPECT_TRUE(platform->input().players[static_cast<std::size_t>(slot)].text.empty()) << "slot " << slot;
    }

    pushText(*platform, "ab");
    pushText(*platform, "c");
    platform->pumpEvents();
    EXPECT_EQ(platform->input().players[0].text, "abc");

    platform->pumpEvents();
    EXPECT_TRUE(platform->input().players[0].text.empty());

    platform->assignKeyboard(1);
    pushText(*platform, "z");
    platform->pumpEvents();
    EXPECT_EQ(platform->input().players[1].text, "z");
    EXPECT_TRUE(platform->input().players[0].text.empty());
}

TEST(TextInputSdl, BackspaceIsInTheTextInTheOrderItWasPressed) {
    std::unique_ptr<SdlPlatform> platform = inputOnlyPlatform();
    platform->textInput();
    platform->flushDeclarations();

    pushText(*platform, "a");
    pushKeyDown(*platform, SDL_SCANCODE_BACKSPACE, SDLK_BACKSPACE);
    pushText(*platform, "b");
    pushKeyDown(*platform, SDL_SCANCODE_BACKSPACE, SDLK_BACKSPACE, /*repeat=*/true);  // a held key's repeat
    platform->pumpEvents();
    EXPECT_EQ(platform->input().players[0].text, "a\bb\b");

    platform->flushDeclarations();  // a tick without the call: text input off
    pushKeyDown(*platform, SDL_SCANCODE_BACKSPACE, SDLK_BACKSPACE);
    platform->pumpEvents();
    EXPECT_TRUE(platform->input().players[0].text.empty());
}

TEST(TextInputSdl, APumpRecordsTheKeyWhoseTextFollowedIt) {
    std::unique_ptr<SdlPlatform> platform = inputOnlyPlatform();

    pushKeyDown(*platform, SDL_SCANCODE_KP_1);
    pushText(*platform, "1");
    platform->pumpEvents();
    const std::span<const SDL_Scancode> typedKeys = detail::SdlPlatformTestAccess::typedKeys(*platform);
    ASSERT_EQ(typedKeys.size(), 1u);
    EXPECT_EQ(typedKeys[0], SDL_SCANCODE_KP_1);

    platform->pumpEvents();
    EXPECT_TRUE(detail::SdlPlatformTestAccess::typedKeys(*platform).empty());

    pushText(*platform, "2");  // no key down before it in this pump
    platform->pumpEvents();
    EXPECT_TRUE(detail::SdlPlatformTestAccess::typedKeys(*platform).empty());
}

}  // namespace
}  // namespace retropp
