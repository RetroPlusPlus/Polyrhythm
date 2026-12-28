// Touch: every finger on the seam, the first finger as the pointer, and the gestures a map binds.
//
// TouchSurface drives the run loop over a ManualClock: the fingers pushed between two ticks reach the next tick
// merged by id, with every edge kept, and a lifted finger leaves the list after the tick that read it.
// TouchGestures feeds the recognizer scripted finger paths at times the case chooses, with no SDL and no pump.
// TouchSdl runs an SdlPlatform with its window and input alone on SDL's dummy video driver and pushes finger
// events onto SDL's queue: the pump tracks every finger, the first finger drives the pointer, and a gesture row
// drives its action and answers a capture. Every case runs on every platform: the surface is std-only, the
// recognizer is a pure state machine, and the dummy driver takes pushed finger events everywhere.

#include <gtest/gtest.h>

#include <SDL3/SDL.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <memory>
#include <optional>
#include <span>
#include <utility>
#include <vector>

#include "retropp/analog_input.h"
#include "retropp/engine_config.h"
#include "retropp/geometry.h"
#include "retropp/input.h"
#include "retropp/input_actions.h"
#include "retropp/output_rect.h"
#include "retropp/run_loop.h"
#include "retropp/sdl_platform.h"
#include "retropp/timing.h"
#include "retropp/touch_response.h"
#include "src/sdl_platform_testing.h"  // detail::SdlPlatformTestAccess — a platform with input and no GPU device
#include "src/touch_recognizer.h"

#include "manual_clock.h"

namespace retropp {
namespace {

using namespace std::chrono_literals;
using test::ManualClock;

constexpr auto kTickPeriod = TimingProfile::GameBoyColor.tickPeriod();

// ── TouchSurface — the run loop and InputState ───────────────────────────────────────────────────────

Touch finger(TouchId id, int x, int y, bool began = false, bool ended = false, bool canceled = false) {
    return Touch{.id = id, .pos = Vec2i{x, y}, .onScreen = true, .pressure = 1.0f,
                 .began = began, .ended = ended, .canceled = canceled};
}

// A sample whose `slot` carries `touches` in its analog surface.
InputSample touching(std::initializer_list<Touch> touches, int slot = 0) {
    InputSample sample;
    AnalogInput& a = sample.players[static_cast<std::size_t>(slot)].analog;
    for (const Touch& t : touches) a.touches[static_cast<std::size_t>(a.touchCount++)] = t;
    return sample;
}

// The merge and the clear are usable in a constant expression.
constexpr bool mergesAtCompileTime() {
    AnalogInput pending;
    AnalogInput frame;
    frame.touches[0] = Touch{.id = 7, .began = true};
    frame.touchCount = 1;
    pending.accumulateFrom(frame);
    frame.touches[0] = Touch{.id = 7, .ended = true};
    pending.accumulateFrom(frame);
    const bool both = pending.touchCount == 1 && pending.touches[0].began && pending.touches[0].ended;
    pending.clearRelatives();
    return both && pending.touchCount == 0;
}
static_assert(mergesAtCompileTime());

// A run loop whose ticks copy the touches each player reads.
struct TouchLoop {
    ManualClock                                     clock;
    RunLoop                                         loop{clock};
    std::array<std::vector<Touch>, kMaxPlayers>     seen{};
    int                                             ticks = 0;

    TouchLoop() {
        loop.advance();  // the lazy baseline
        loop.simTick([this](const InputState& in) {
            ++ticks;
            for (int p = 0; p < kMaxPlayers; ++p) {
                const std::span<const Touch> list = in.player(p).touches();
                seen[static_cast<std::size_t>(p)].assign(list.begin(), list.end());
            }
        });
    }
    void tick() {
        clock.advanceBy(kTickPeriod);
        loop.advance();
    }
    [[nodiscard]] const std::vector<Touch>& touches(int player = 0) const {
        return seen[static_cast<std::size_t>(player)];
    }
};

TEST(TouchSurface, AFingerDownIsInTheListWithBegan) {
    TouchLoop t;
    t.loop.setRawInput(touching({finger(1, 10, 20, /*began=*/true)}));
    t.tick();
    ASSERT_EQ(t.touches().size(), 1u);
    EXPECT_EQ(t.touches()[0].id, 1u);
    EXPECT_EQ(t.touches()[0].pos, (Vec2i{10, 20}));
    EXPECT_TRUE(t.touches()[0].began);
    EXPECT_FALSE(t.touches()[0].ended);
}

TEST(TouchSurface, AHeldFingerStaysWithoutEdges) {
    TouchLoop t;
    t.loop.setRawInput(touching({finger(1, 10, 20, /*began=*/true)}));
    t.tick();
    t.loop.setRawInput(touching({finger(1, 30, 40)}));
    t.tick();
    ASSERT_EQ(t.touches().size(), 1u);
    EXPECT_EQ(t.touches()[0].pos, (Vec2i{30, 40}));
    EXPECT_FALSE(t.touches()[0].began);
    EXPECT_FALSE(t.touches()[0].ended);

    t.tick();  // no pump between the two ticks: the finger is still down where it was
    ASSERT_EQ(t.touches().size(), 1u);
    EXPECT_EQ(t.touches()[0].pos, (Vec2i{30, 40}));
    EXPECT_FALSE(t.touches()[0].began);
}

TEST(TouchSurface, ALiftedFingerAppearsOnceWithEndedThenIsGone) {
    TouchLoop t;
    t.loop.setRawInput(touching({finger(1, 10, 20, /*began=*/true)}));
    t.tick();
    t.loop.setRawInput(touching({finger(1, 12, 22, false, /*ended=*/true)}));
    t.tick();
    ASSERT_EQ(t.touches().size(), 1u);
    EXPECT_TRUE(t.touches()[0].ended);
    EXPECT_FALSE(t.touches()[0].canceled);
    EXPECT_EQ(t.touches()[0].pos, (Vec2i{12, 22}));
    t.tick();
    EXPECT_TRUE(t.touches().empty());
}

TEST(TouchSurface, ATapInsideOneTickReadsBeganAndEnded) {
    TouchLoop t;
    t.loop.setRawInput(touching({finger(1, 10, 20, /*began=*/true)}));
    t.loop.setRawInput(touching({finger(1, 10, 20, false, /*ended=*/true)}));
    t.tick();
    ASSERT_EQ(t.touches().size(), 1u);
    EXPECT_TRUE(t.touches()[0].began);
    EXPECT_TRUE(t.touches()[0].ended);
    t.tick();
    EXPECT_TRUE(t.touches().empty());
}

TEST(TouchSurface, ACanceledFingerReadsEndedAndCanceled) {
    TouchLoop t;
    t.loop.setRawInput(touching({finger(1, 10, 20, /*began=*/true)}));
    t.tick();
    t.loop.setRawInput(touching({finger(1, 10, 20, false, /*ended=*/true, /*canceled=*/true)}));
    t.tick();
    ASSERT_EQ(t.touches().size(), 1u);
    EXPECT_TRUE(t.touches()[0].ended);
    EXPECT_TRUE(t.touches()[0].canceled);
}

TEST(TouchSurface, FramesMergeByIdPositionLatestEdgesKept) {
    TouchLoop t;
    t.loop.setRawInput(touching({finger(1, 1, 1, /*began=*/true), finger(2, 50, 50, /*began=*/true)}));
    t.loop.setRawInput(touching({finger(1, 5, 5), finger(2, 60, 60, false, /*ended=*/true)}));
    t.tick();
    ASSERT_EQ(t.touches().size(), 2u);
    EXPECT_EQ(t.touches()[0].id, 1u);
    EXPECT_EQ(t.touches()[0].pos, (Vec2i{5, 5}));
    EXPECT_TRUE(t.touches()[0].began);
    EXPECT_FALSE(t.touches()[0].ended);
    EXPECT_EQ(t.touches()[1].id, 2u);
    EXPECT_EQ(t.touches()[1].pos, (Vec2i{60, 60}));
    EXPECT_TRUE(t.touches()[1].began);
    EXPECT_TRUE(t.touches()[1].ended);
}

TEST(TouchSurface, AnEndedIdReturningIsANewFinger) {
    TouchLoop t;
    t.loop.setRawInput(touching({finger(1, 10, 10, /*began=*/true)}));
    t.loop.setRawInput(touching({finger(1, 10, 10, false, /*ended=*/true)}));
    t.loop.setRawInput(touching({finger(1, 90, 90, /*began=*/true)}));
    t.tick();
    ASSERT_EQ(t.touches().size(), 2u);
    EXPECT_TRUE(t.touches()[0].ended);
    EXPECT_EQ(t.touches()[0].pos, (Vec2i{10, 10}));
    EXPECT_TRUE(t.touches()[1].began);
    EXPECT_FALSE(t.touches()[1].ended);
    EXPECT_EQ(t.touches()[1].pos, (Vec2i{90, 90}));
    t.tick();
    ASSERT_EQ(t.touches().size(), 1u);
    EXPECT_EQ(t.touches()[0].pos, (Vec2i{90, 90}));
}

TEST(TouchSurface, TheEleventhFingerIsNotTracked) {
    TouchLoop   t;
    InputSample ten;
    AnalogInput& a = ten.players[0].analog;
    for (int i = 0; i < kMaxTouches; ++i) {
        a.touches[static_cast<std::size_t>(a.touchCount++)] = finger(static_cast<TouchId>(i + 1), i, i, true);
    }
    t.loop.setRawInput(ten);
    t.loop.setRawInput(touching({finger(99, 70, 70, /*began=*/true)}));
    t.tick();
    ASSERT_EQ(t.touches().size(), static_cast<std::size_t>(kMaxTouches));
    EXPECT_TRUE(std::none_of(t.touches().begin(), t.touches().end(), [](const Touch& f) { return f.id == 99; }));
}

TEST(TouchSurface, AnotherSlotCarriesNoTouches) {
    TouchLoop t;
    t.loop.setRawInput(touching({finger(1, 10, 20, /*began=*/true)}));
    t.tick();
    EXPECT_EQ(t.touches(0).size(), 1u);
    EXPECT_TRUE(t.touches(1).empty());
}

TEST(TouchSurface, PlayerNReadsItsOwnList) {
    TouchLoop t;
    t.loop.setRawInput(touching({finger(4, 33, 44, /*began=*/true)}, /*slot=*/2));
    t.tick();
    EXPECT_TRUE(t.touches(0).empty());
    ASSERT_EQ(t.touches(2).size(), 1u);
    EXPECT_EQ(t.touches(2)[0].id, 4u);
    EXPECT_EQ(t.touches(2)[0].pos, (Vec2i{33, 44}));
}

// ── TouchGestures — the recognizer alone ─────────────────────────────────────────────────────────────

// Scripted fingers for the recognizer: each call stages an event for the next update, in order, and update()
// hands the recognizer every finger the update saw at the time given, in milliseconds. The pointer is the
// first finger down while no finger is the pointer, held until it lifts — the platform's rule.
class Fingers {
public:
    explicit Fingers(TouchResponse response = {}) : response_(response) {}

    void down(TouchId id, float x, float y) {
        const bool pointer = !pointer_.has_value();
        if (pointer) pointer_ = id;
        live_.push_back(detail::FingerSample{.id = id, .pos = Vec2{x, y}, .began = true, .pointer = pointer,
                                             .downAt = std::chrono::milliseconds{at_}});
    }
    void move(TouchId id, float x, float y) { find(id).pos = Vec2{x, y}; }
    void up(TouchId id) { lift(id, false); }
    void cancel(TouchId id) { lift(id, true); }
    // A lift stamped at `ms`, ahead of the update that reads it — a pump that runs late.
    void upAt(TouchId id, int ms) {
        lift(id, false);
        find(id, /*ended=*/true).endedAt = std::chrono::milliseconds{ms};
    }

    // Sets the time the next down is stamped with and the update runs at.
    void at(int ms) { at_ = ms; }

    void update(int ms) {
        at_ = ms;
        for (detail::FingerSample& s : live_) {
            if (s.ended && s.endedAt < std::chrono::nanoseconds{0}) s.endedAt = std::chrono::milliseconds{ms};
        }
        recognizer_.update(live_, std::chrono::milliseconds{ms}, response_);
        std::erase_if(live_, [](const detail::FingerSample& s) { return s.ended; });
        for (detail::FingerSample& s : live_) s.began = false;
    }

    [[nodiscard]] bool edge(Gesture g) const { return (recognizer_.edges() & detail::gestureBit(g)) != 0; }
    [[nodiscard]] bool level(Gesture g) const { return (recognizer_.levels() & detail::gestureBit(g)) != 0; }
    [[nodiscard]] detail::GestureSet edges() const { return recognizer_.edges(); }
    [[nodiscard]] Vec2 drag() const { return recognizer_.drag(); }
    [[nodiscard]] float pinch() const { return recognizer_.pinch(); }

private:
    detail::FingerSample& find(TouchId id, bool ended = false) {
        return *std::find_if(live_.begin(), live_.end(),
                             [&](const detail::FingerSample& s) { return s.id == id && s.ended == ended; });
    }
    // A lift with no stamp of its own is stamped at the update that reads it.
    void lift(TouchId id, bool canceled) {
        detail::FingerSample& s = find(id);
        s.ended                 = true;
        s.canceled              = canceled;
        s.endedAt               = std::chrono::nanoseconds{-1};
        if (pointer_ == id) pointer_.reset();
    }

    TouchResponse                     response_;
    detail::TouchRecognizer           recognizer_;
    std::vector<detail::FingerSample> live_;
    std::optional<TouchId>            pointer_;
    int                               at_ = 0;
};

TEST(TouchGestures, HoldIsALevelWhileAnyFingerIsDown) {
    Fingers f;
    f.update(0);
    EXPECT_FALSE(f.level(Gesture::Hold));
    f.down(1, 100, 100);
    f.update(0);
    EXPECT_TRUE(f.level(Gesture::Hold));
    f.down(2, 200, 100);
    f.update(16);
    f.up(1);
    f.update(32);
    EXPECT_TRUE(f.level(Gesture::Hold));  // the second finger is still down
    f.up(2);
    f.update(48);
    EXPECT_FALSE(f.level(Gesture::Hold));

    f.at(64);
    f.down(3, 100, 100);  // down and up inside one update: held for that update
    f.up(3);
    f.update(64);
    EXPECT_TRUE(f.level(Gesture::Hold));
    f.update(80);
    EXPECT_FALSE(f.level(Gesture::Hold));
}

TEST(TouchGestures, ATapIsALiftWithinTheSlopBeforeTheLongPressTime) {
    Fingers f;
    f.down(1, 100, 100);
    f.update(0);
    EXPECT_FALSE(f.edge(Gesture::Tap));
    f.move(1, 105, 104);  // 6.4 points: within the 8-point slop
    f.update(50);
    EXPECT_FALSE(f.edge(Gesture::Tap));
    f.up(1);
    f.update(100);
    EXPECT_TRUE(f.edge(Gesture::Tap));
    EXPECT_EQ(f.edges(), detail::gestureBit(Gesture::Tap));
    f.update(116);
    EXPECT_FALSE(f.edge(Gesture::Tap));  // reported once
}

TEST(TouchGestures, ALiftIsJudgedAtItsOwnTimeNotAtTheUpdate) {
    // Down at 0 and up at 100, read together by an update that runs at 1000: a Tap, and no long press.
    Fingers f;
    f.down(1, 100, 100);
    f.upAt(1, 100);
    f.update(1000);
    EXPECT_EQ(f.edges(), detail::gestureBit(Gesture::Tap));
    EXPECT_FALSE(f.level(Gesture::LongPress));

    // Down read at 2000, up at 2100, the update reading the lift at 3000: a Tap.
    f.at(2000);
    f.down(2, 100, 100);
    f.update(2000);
    f.upAt(2, 2100);
    f.update(3000);
    EXPECT_TRUE(f.edge(Gesture::Tap));

    // Down at 4000 and up at 4500, 500 ms, past the 400 ms long press: no Tap.
    f.at(4000);
    f.down(3, 100, 100);
    f.upAt(3, 4500);
    f.update(4500);
    EXPECT_FALSE(f.edge(Gesture::Tap));

    // A Tap's time for a DoubleTap is its lift's: lifted at 5100 and read at 5600, the next down at 5700 is 600 ms
    // after it — a second Tap, no DoubleTap.
    {
        Fingers g;
        g.at(5000);
        g.down(4, 100, 100);
        g.upAt(4, 5100);
        g.update(5600);
        ASSERT_TRUE(g.edge(Gesture::Tap));
        g.at(5700);
        g.down(5, 100, 100);
        g.up(5);
        g.update(5750);
        EXPECT_TRUE(g.edge(Gesture::Tap));
        EXPECT_FALSE(g.edge(Gesture::DoubleTap));
    }

    // Two fingers down at 0 and 50 and lifted at 150 and 200, read by an update at 1000: a TwoFingerTap.
    {
        Fingers g;
        g.down(1, 100, 100);
        g.update(0);
        g.at(50);
        g.down(2, 200, 100);
        g.update(50);
        g.upAt(1, 150);
        g.upAt(2, 200);
        g.update(1000);
        EXPECT_TRUE(g.edge(Gesture::TwoFingerTap));
    }
}

TEST(TouchGestures, LeavingTheSlopIsNotATap) {
    Fingers f;
    f.down(1, 100, 100);
    f.update(0);
    f.move(1, 109, 100);  // 9 points out
    f.update(30);
    f.move(1, 100, 100);  // and back to the down point
    f.update(60);
    f.up(1);
    f.update(90);
    EXPECT_FALSE(f.edge(Gesture::Tap));
    EXPECT_FALSE(f.level(Gesture::LongPress));
}

TEST(TouchGestures, ALongPressBeginsWhenTheTimeElapsesAndHoldsToTheLift) {
    Fingers f;
    f.down(1, 100, 100);
    f.update(0);
    f.update(399);
    EXPECT_FALSE(f.level(Gesture::LongPress));
    f.update(400);
    EXPECT_TRUE(f.level(Gesture::LongPress));
    f.move(1, 260, 180);  // anywhere after it began
    f.update(500);
    EXPECT_TRUE(f.level(Gesture::LongPress));
    f.up(1);
    f.update(600);
    EXPECT_FALSE(f.level(Gesture::LongPress));
}

TEST(TouchGestures, ALongPressedFingerCannotTap) {
    Fingers f;
    f.down(1, 100, 100);
    f.update(0);
    f.update(450);
    ASSERT_TRUE(f.level(Gesture::LongPress));
    f.up(1);  // still within the slop
    f.update(460);
    EXPECT_FALSE(f.edge(Gesture::Tap));
}

TEST(TouchGestures, ADoubleTapIsTwoTapsWithinTheIntervalAndTheSlop) {
    Fingers f;
    f.down(1, 100, 100);
    f.update(0);
    f.up(1);
    f.update(50);
    EXPECT_TRUE(f.edge(Gesture::Tap));
    EXPECT_FALSE(f.edge(Gesture::DoubleTap));
    f.at(200);
    f.down(2, 103, 102);
    f.update(200);
    f.up(2);
    f.update(250);
    EXPECT_TRUE(f.edge(Gesture::Tap));
    EXPECT_TRUE(f.edge(Gesture::DoubleTap));

    // The next tap starts a new pair.
    f.at(300);
    f.down(3, 100, 100);
    f.update(300);
    f.up(3);
    f.update(320);
    EXPECT_TRUE(f.edge(Gesture::Tap));
    EXPECT_FALSE(f.edge(Gesture::DoubleTap));

    // Too late after the previous lift: a tap of its own.
    f.at(321 + 300);
    f.down(4, 100, 100);
    f.update(321 + 300);
    f.up(4);
    f.update(321 + 320);
    EXPECT_TRUE(f.edge(Gesture::Tap));
    EXPECT_FALSE(f.edge(Gesture::DoubleTap));

    // In time but too far from the previous tap.
    f.at(700);
    f.down(5, 130, 100);
    f.update(700);
    f.up(5);
    f.update(720);
    EXPECT_TRUE(f.edge(Gesture::Tap));
    EXPECT_FALSE(f.edge(Gesture::DoubleTap));
}

TEST(TouchGestures, ATwoFingerTapNeedsBothWithinTheTime) {
    {
        Fingers f;
        f.down(1, 100, 100);
        f.update(0);
        f.at(50);
        f.down(2, 200, 100);
        f.update(50);
        f.up(1);
        f.update(150);
        EXPECT_FALSE(f.edge(Gesture::TwoFingerTap));
        EXPECT_FALSE(f.edge(Gesture::Tap));  // the pointer's tap is its alone, and a second finger came down
        f.up(2);
        f.update(200);
        EXPECT_TRUE(f.edge(Gesture::TwoFingerTap));
        EXPECT_EQ(f.edges(), detail::gestureBit(Gesture::TwoFingerTap));
    }
    {
        Fingers f;  // a long press ends when a second finger comes down
        f.down(1, 100, 100);
        f.update(0);
        f.update(450);
        ASSERT_TRUE(f.level(Gesture::LongPress));
        f.at(460);
        f.down(2, 200, 100);
        f.update(460);
        EXPECT_FALSE(f.level(Gesture::LongPress));
    }
    {
        Fingers f;  // the second finger down too long after the first
        f.down(1, 100, 100);
        f.update(0);
        f.at(301);
        f.down(2, 200, 100);
        f.update(301);
        f.up(1);
        f.up(2);
        f.update(350);
        EXPECT_FALSE(f.edge(Gesture::TwoFingerTap));
    }
    {
        Fingers f;  // both down in time, the last lift too long after the first down
        f.down(1, 100, 100);
        f.update(0);
        f.at(50);
        f.down(2, 200, 100);
        f.update(50);
        f.up(1);
        f.update(380);
        f.up(2);
        f.update(401);
        EXPECT_FALSE(f.edge(Gesture::TwoFingerTap));
    }
}

TEST(TouchGestures, ASwipeReportsItsDominantAxisOnce) {
    const auto swipe = [](float dx, float dy) {
        Fingers f;
        f.down(1, 200, 200);
        f.update(0);
        f.move(1, 200 + dx, 200 + dy);
        f.update(100);
        const detail::GestureSet reported = f.edges();
        f.move(1, 200 + dx * 2, 200 + dy * 2);
        f.update(150);
        const detail::GestureSet later = f.edges();
        return std::pair{reported, later};
    };
    EXPECT_EQ(swipe(60, 10), (std::pair{detail::gestureBit(Gesture::SwipeRight), detail::GestureSet{0}}));
    EXPECT_EQ(swipe(-60, -20), (std::pair{detail::gestureBit(Gesture::SwipeLeft), detail::GestureSet{0}}));
    EXPECT_EQ(swipe(15, -55), (std::pair{detail::gestureBit(Gesture::SwipeUp), detail::GestureSet{0}}));
    EXPECT_EQ(swipe(-5, 70), (std::pair{detail::gestureBit(Gesture::SwipeDown), detail::GestureSet{0}}));
}

TEST(TouchGestures, ASwipeTooSlowIsNotASwipe) {
    Fingers f;
    f.down(1, 200, 200);
    f.update(0);
    f.move(1, 230, 200);
    f.update(200);
    f.move(1, 260, 200);  // 60 points, 350 ms after the down
    f.update(350);
    EXPECT_EQ(f.edges(), detail::GestureSet{0});
}

TEST(TouchGestures, PinchInAndOutFromTheSecondFingersDown) {
    {
        Fingers f;
        f.down(1, 100, 100);
        f.down(2, 200, 100);  // 100 points apart when the pair forms
        f.update(0);
        EXPECT_FLOAT_EQ(f.pinch(), 0.0f);
        f.move(2, 170, 100);
        f.update(50);
        EXPECT_FLOAT_EQ(f.pinch(), -0.75f);  // 30 points closed, over 40
        f.move(2, 150, 100);
        f.update(100);
        EXPECT_FLOAT_EQ(f.pinch(), -1.0f);  // 50 points closed: clamped
        f.update(150);
        EXPECT_FLOAT_EQ(f.pinch(), -1.0f);  // still closed: the value holds while the pinch does
        f.move(2, 200, 100);
        f.update(200);
        EXPECT_FLOAT_EQ(f.pinch(), 0.0f);   // the gap back where it began
        f.move(2, 220, 100);
        f.update(250);
        EXPECT_FLOAT_EQ(f.pinch(), 0.5f);   // 20 points spread
        EXPECT_EQ(f.edges(), detail::GestureSet{0});  // a pinch reports no edge
        f.up(2);
        f.update(300);
        EXPECT_FLOAT_EQ(f.pinch(), 0.0f);   // fewer than two fingers
    }
    {
        Fingers f;  // a canceled finger ends the pair
        f.down(1, 100, 100);
        f.down(2, 200, 100);
        f.update(0);
        f.move(2, 230, 100);
        f.update(50);
        ASSERT_FLOAT_EQ(f.pinch(), 0.75f);
        f.cancel(2);
        f.update(100);
        EXPECT_FLOAT_EQ(f.pinch(), 0.0f);
    }
    {
        Fingers f;  // the pointer travels a swipe's distance in a swipe's time: the pinch alone
        f.down(1, 100, 100);
        f.down(2, 300, 100);
        f.update(0);
        f.move(1, 160, 100);
        f.update(50);
        EXPECT_EQ(f.edges(), detail::GestureSet{0});
        EXPECT_FLOAT_EQ(f.pinch(), -1.0f);  // 60 points closed: clamped
    }
}

TEST(TouchGestures, DragIsTheDisplacementOverTheRadiusClamped) {
    Fingers f;
    f.update(0);
    EXPECT_EQ(f.drag(), (Vec2{0.0f, 0.0f}));  // no pointer
    f.down(1, 100, 100);
    f.update(0);
    EXPECT_EQ(f.drag(), (Vec2{0.0f, 0.0f}));
    f.move(1, 124, 52);  // +24 / -48 over a 48-point radius
    f.update(500);
    EXPECT_FLOAT_EQ(f.drag().x, 0.5f);
    EXPECT_FLOAT_EQ(f.drag().y, -1.0f);
    f.move(1, 300, 100);
    f.update(600);
    EXPECT_FLOAT_EQ(f.drag().x, 1.0f);  // clamped
    EXPECT_FLOAT_EQ(f.drag().y, 0.0f);
    f.up(1);
    f.update(700);
    EXPECT_EQ(f.drag(), (Vec2{0.0f, 0.0f}));
}

TEST(TouchGestures, ACanceledFingerReportsNoEdge) {
    {
        Fingers f;  // canceled where it would have tapped
        f.down(1, 100, 100);
        f.update(0);
        f.cancel(1);
        f.update(50);
        EXPECT_EQ(f.edges(), detail::GestureSet{0});
        EXPECT_FALSE(f.level(Gesture::Hold));
    }
    {
        Fingers f;  // canceled on the update its swipe would complete
        f.down(1, 100, 100);
        f.update(0);
        f.move(1, 180, 100);
        f.cancel(1);
        f.update(50);
        EXPECT_EQ(f.edges(), detail::GestureSet{0});
    }
    {
        Fingers f;  // one of a two-finger tap canceled
        f.down(1, 100, 100);
        f.down(2, 200, 100);
        f.update(0);
        f.cancel(2);
        f.update(50);
        f.up(1);
        f.update(100);
        EXPECT_FALSE(f.edge(Gesture::TwoFingerTap));
    }
}

TEST(TouchGestures, TheResponseChangesTheThresholds) {
    Fingers quick{TouchResponse{.longPress = 50ms}};
    quick.down(1, 100, 100);
    quick.update(0);
    quick.update(60);
    EXPECT_TRUE(quick.level(Gesture::LongPress));

    Fingers standard;
    standard.down(1, 100, 100);
    standard.update(0);
    standard.update(60);
    EXPECT_FALSE(standard.level(Gesture::LongPress));
}

TEST(TouchGestures, DistancesAreInDensityIndependentPoints) {
    EXPECT_EQ(detail::densityIndependent(Vec2{120.0f, 60.0f}, 2.0f), (Vec2{60.0f, 30.0f}));
    EXPECT_EQ(detail::densityIndependent(Vec2{120.0f, 60.0f}, 0.0f), (Vec2{120.0f, 60.0f}));  // read as 1

    // The same 60-point path in window points: a swipe at scale 1, 30 points and no swipe at scale 2.
    const auto swipes = [](float scale) {
        Fingers f;
        f.down(1, detail::densityIndependent(Vec2{100, 100}, scale).x,
               detail::densityIndependent(Vec2{100, 100}, scale).y);
        f.update(0);
        const Vec2 to = detail::densityIndependent(Vec2{160, 100}, scale);
        f.move(1, to.x, to.y);
        f.update(100);
        return f.edge(Gesture::SwipeRight);
    };
    EXPECT_TRUE(swipes(1.0f));
    EXPECT_FALSE(swipes(2.0f));
}

// ── TouchSdl — an SdlPlatform on SDL's dummy video driver ─────────────────────────────────────────────

enum class Act : std::uint8_t { Tap, Hold, Move, Zoom, Close, Spread };

constexpr PixelSize kView{160, 144};

// A platform with its window and input alone, and the picture published as the whole drawable at 160×144,
// so a finger's normalized position maps to the same fraction of the picture. Override priority, since the
// environment may name another video driver.
std::unique_ptr<SdlPlatform> inputOnlyPlatform() {
    SDL_SetHintWithPriority(SDL_HINT_VIDEO_DRIVER, "dummy", SDL_HINT_OVERRIDE);
    std::unique_ptr<SdlPlatform> platform = detail::SdlPlatformTestAccess::inputOnly(EngineConfig{});
    const PixelSize drawable = platform->drawableSize();
    publishOutputRect(IntRect{.x = 0, .y = 0, .width = drawable.width, .height = drawable.height}, kView);
    return platform;
}

// Where the platform maps a window position in logical points into the published picture.
Vec2i mappedPoint(SdlPlatform& platform, float x, float y) {
    const float density = SDL_GetWindowPixelDensity(platform.sdlWindow());
    const Vec2i px{static_cast<int>(x * density), static_cast<int>(y * density)};
    return windowToViewport(px, outputRect(), outputViewport()).pos;
}

// The same for a normalized window position, as a finger event carries it.
Vec2i mapped(SdlPlatform& platform, float nx, float ny) {
    int w = 0;
    int h = 0;
    SDL_GetWindowSize(platform.sdlWindow(), &w, &h);
    return mappedPoint(platform, nx * static_cast<float>(w), ny * static_cast<float>(h));
}

void pushFinger(SdlPlatform& platform, SDL_EventType type, SDL_FingerID id, float nx, float ny, float dx = 0.0f,
                float dy = 0.0f) {
    SDL_Event event{};
    event.tfinger.type     = type;
    event.tfinger.touchID  = 1;
    event.tfinger.fingerID = id;
    event.tfinger.x        = nx;
    event.tfinger.y        = ny;
    event.tfinger.dx       = dx;
    event.tfinger.dy       = dy;
    event.tfinger.pressure = 1.0f;
    event.tfinger.windowID = SDL_GetWindowID(platform.sdlWindow());
    ASSERT_TRUE(SDL_PushEvent(&event)) << SDL_GetError();
}

void pushMouseMotion(SdlPlatform& platform, float x, float y) {
    SDL_Event event{};
    event.motion.type     = SDL_EVENT_MOUSE_MOTION;
    event.motion.which    = 1;
    event.motion.x        = x;
    event.motion.y        = y;
    event.motion.windowID = SDL_GetWindowID(platform.sdlWindow());
    ASSERT_TRUE(SDL_PushEvent(&event)) << SDL_GetError();
}

void pushMouseButton(SdlPlatform& platform, bool down) {
    SDL_Event event{};
    event.button.type     = down ? SDL_EVENT_MOUSE_BUTTON_DOWN : SDL_EVENT_MOUSE_BUTTON_UP;
    event.button.which    = 1;
    event.button.button   = SDL_BUTTON_LEFT;
    event.button.down     = down;
    event.button.windowID = SDL_GetWindowID(platform.sdlWindow());
    ASSERT_TRUE(SDL_PushEvent(&event)) << SDL_GetError();
}

const AnalogInput& analog(const SdlPlatform& platform) { return platform.input().players[0].analog; }

TEST(TouchSdl, TheFirstFingerIsThePointer) {
    std::unique_ptr<SdlPlatform> platform = inputOnlyPlatform();
    pushFinger(*platform, SDL_EVENT_FINGER_DOWN, 10, 0.5f, 0.5f);
    platform->pumpEvents();
    EXPECT_EQ(analog(*platform).cursor, (Vec2i{80, 72}));
    EXPECT_TRUE(analog(*platform).cursorOnScreen);
    EXPECT_TRUE(analog(*platform).mouseDown(MouseButton::Left));
}

TEST(TouchSdl, TheLiftReleasesTheLeftButtonAndLeavesTheCursor) {
    std::unique_ptr<SdlPlatform> platform = inputOnlyPlatform();
    pushFinger(*platform, SDL_EVENT_FINGER_DOWN, 10, 0.5f, 0.5f);
    platform->pumpEvents();
    pushFinger(*platform, SDL_EVENT_FINGER_UP, 10, 0.25f, 0.75f);
    platform->pumpEvents();
    EXPECT_FALSE(analog(*platform).mouseDown(MouseButton::Left));
    EXPECT_EQ(analog(*platform).cursor, mapped(*platform, 0.25f, 0.75f));
    platform->pumpEvents();
    EXPECT_EQ(analog(*platform).cursor, mapped(*platform, 0.25f, 0.75f));
}

TEST(TouchSdl, MotionOfThePointerFingerIsTheRawDelta) {
    std::unique_ptr<SdlPlatform> platform = inputOnlyPlatform();
    int w = 0;
    int h = 0;
    SDL_GetWindowSize(platform->sdlWindow(), &w, &h);
    pushFinger(*platform, SDL_EVENT_FINGER_DOWN, 10, 0.5f, 0.5f);
    platform->pumpEvents();
    pushFinger(*platform, SDL_EVENT_FINGER_MOTION, 10, 0.6f, 0.45f, 0.1f, -0.05f);
    platform->pumpEvents();
    EXPECT_FLOAT_EQ(analog(*platform).rawDeltaX, 0.1f * static_cast<float>(w));
    EXPECT_FLOAT_EQ(analog(*platform).rawDeltaY, -0.05f * static_cast<float>(h));
    EXPECT_EQ(analog(*platform).cursor, mapped(*platform, 0.6f, 0.45f));
}

TEST(TouchSdl, ASecondFingerDoesNotTakeThePointer) {
    std::unique_ptr<SdlPlatform> platform = inputOnlyPlatform();
    pushFinger(*platform, SDL_EVENT_FINGER_DOWN, 10, 0.5f, 0.5f);
    pushFinger(*platform, SDL_EVENT_FINGER_DOWN, 11, 0.25f, 0.25f);
    platform->pumpEvents();
    EXPECT_EQ(analog(*platform).cursor, (Vec2i{80, 72}));
    pushFinger(*platform, SDL_EVENT_FINGER_UP, 10, 0.5f, 0.5f);
    platform->pumpEvents();
    pushFinger(*platform, SDL_EVENT_FINGER_MOTION, 11, 0.75f, 0.75f, 0.5f, 0.5f);
    platform->pumpEvents();
    EXPECT_EQ(analog(*platform).cursor, (Vec2i{80, 72}));
    EXPECT_FALSE(analog(*platform).mouseDown(MouseButton::Left));
    EXPECT_FLOAT_EQ(analog(*platform).rawDeltaX, 0.0f);
}

TEST(TouchSdl, TheNextFingerAfterALiftIsThePointer) {
    std::unique_ptr<SdlPlatform> platform = inputOnlyPlatform();
    pushFinger(*platform, SDL_EVENT_FINGER_DOWN, 10, 0.5f, 0.5f);
    platform->pumpEvents();
    pushFinger(*platform, SDL_EVENT_FINGER_UP, 10, 0.5f, 0.5f);
    platform->pumpEvents();
    pushFinger(*platform, SDL_EVENT_FINGER_DOWN, 12, 0.25f, 0.25f);
    platform->pumpEvents();
    EXPECT_EQ(analog(*platform).cursor, mapped(*platform, 0.25f, 0.25f));
    EXPECT_TRUE(analog(*platform).mouseDown(MouseButton::Left));
}

TEST(TouchSdl, TheMousePollDoesNotOverwriteAFinger) {
    std::unique_ptr<SdlPlatform> platform = inputOnlyPlatform();
    pushFinger(*platform, SDL_EVENT_FINGER_DOWN, 10, 0.75f, 0.75f);
    platform->pumpEvents();
    platform->pumpEvents();
    platform->pumpEvents();
    EXPECT_EQ(analog(*platform).cursor, mapped(*platform, 0.75f, 0.75f));
}

TEST(TouchSdl, ARealMouseMotionTakesThePointerBack) {
    std::unique_ptr<SdlPlatform> platform = inputOnlyPlatform();
    pushFinger(*platform, SDL_EVENT_FINGER_DOWN, 10, 0.75f, 0.75f);
    pushFinger(*platform, SDL_EVENT_FINGER_UP, 10, 0.75f, 0.75f);
    platform->pumpEvents();
    ASSERT_EQ(analog(*platform).cursor, mapped(*platform, 0.75f, 0.75f));

    pushMouseMotion(*platform, 5.0f, 5.0f);
    platform->pumpEvents();
    // The mouse is the pointer's source, so the pump polls SDL's mouse.
    float gx = 0.0f;
    float gy = 0.0f;
    SDL_GetGlobalMouseState(&gx, &gy);
    int wx = 0;
    int wy = 0;
    SDL_GetWindowPosition(platform->sdlWindow(), &wx, &wy);
    const Vec2i polled = mappedPoint(*platform, gx - static_cast<float>(wx), gy - static_cast<float>(wy));
    EXPECT_NE(polled, mapped(*platform, 0.75f, 0.75f));
    EXPECT_EQ(analog(*platform).cursor, polled);
}

TEST(TouchSdl, TheActiveDeviceReadsTouch) {
    std::unique_ptr<SdlPlatform> platform = inputOnlyPlatform();
    pushMouseMotion(*platform, 5.0f, 5.0f);
    platform->pumpEvents();
    EXPECT_EQ(platform->input().players[0].device.kind, DeviceKind::KeyboardMouse);
    pushFinger(*platform, SDL_EVENT_FINGER_DOWN, 10, 0.5f, 0.5f);
    platform->pumpEvents();
    EXPECT_EQ(platform->input().players[0].device,
              (ActiveDevice{.kind = DeviceKind::Touch, .family = ControllerType::Unknown}));
    platform->pumpEvents();  // no input: the signal persists
    EXPECT_EQ(platform->input().players[0].device.kind, DeviceKind::Touch);
}

TEST(TouchSdl, EveryFingerIsInTouchesInViewportPixels) {
    std::unique_ptr<SdlPlatform> platform = inputOnlyPlatform();
    pushFinger(*platform, SDL_EVENT_FINGER_DOWN, 10, 0.5f, 0.5f);
    pushFinger(*platform, SDL_EVENT_FINGER_DOWN, 11, 0.25f, 0.75f);
    pushFinger(*platform, SDL_EVENT_FINGER_DOWN, 12, 0.75f, 0.25f);
    platform->pumpEvents();
    const AnalogInput& a = analog(*platform);
    ASSERT_EQ(a.touchCount, 3);
    EXPECT_EQ(a.touches[0].id, 10u);
    EXPECT_EQ(a.touches[0].pos, (Vec2i{80, 72}));
    EXPECT_EQ(a.touches[1].id, 11u);
    EXPECT_EQ(a.touches[1].pos, mapped(*platform, 0.25f, 0.75f));
    EXPECT_EQ(a.touches[2].id, 12u);
    EXPECT_EQ(a.touches[2].pos, mapped(*platform, 0.75f, 0.25f));
    for (int i = 0; i < 3; ++i) {
        EXPECT_TRUE(a.touches[static_cast<std::size_t>(i)].began);
        EXPECT_TRUE(a.touches[static_cast<std::size_t>(i)].onScreen);
        EXPECT_FLOAT_EQ(a.touches[static_cast<std::size_t>(i)].pressure, 1.0f);
    }
    EXPECT_EQ(platform->input().players[1].analog.touchCount, 0);

    pushFinger(*platform, SDL_EVENT_FINGER_UP, 11, 0.25f, 0.75f);
    platform->pumpEvents();
    ASSERT_EQ(analog(*platform).touchCount, 3);
    EXPECT_TRUE(analog(*platform).touches[1].ended);
    EXPECT_FALSE(analog(*platform).touches[0].began);
    platform->pumpEvents();
    EXPECT_EQ(analog(*platform).touchCount, 2);  // the lifted finger is gone from the next pump
}

TEST(TouchSdl, AGestureRowFiresItsAction) {
    std::unique_ptr<SdlPlatform> platform = inputOnlyPlatform();
    platform->actions(ActionMap{{Act::Tap, {Gesture::Tap}}});
    pushFinger(*platform, SDL_EVENT_FINGER_DOWN, 10, 0.5f, 0.5f);
    pushFinger(*platform, SDL_EVENT_FINGER_UP, 10, 0.5f, 0.5f);
    platform->pumpEvents();
    EXPECT_TRUE(platform->input().players[0].held.test(actionId(Act::Tap)));
    platform->pumpEvents();
    EXPECT_FALSE(platform->input().players[0].held.test(actionId(Act::Tap)));
}

TEST(TouchSdl, AHoldRowIsHeldWhileAFingerIsDown) {
    std::unique_ptr<SdlPlatform> platform = inputOnlyPlatform();
    platform->actions(ActionMap{{Act::Hold, {Gesture::Hold}}});
    platform->pumpEvents();
    EXPECT_FALSE(platform->input().players[0].held.test(actionId(Act::Hold)));
    pushFinger(*platform, SDL_EVENT_FINGER_DOWN, 10, 0.5f, 0.5f);
    platform->pumpEvents();
    EXPECT_TRUE(platform->input().players[0].held.test(actionId(Act::Hold)));
    platform->pumpEvents();
    EXPECT_TRUE(platform->input().players[0].held.test(actionId(Act::Hold)));
    pushFinger(*platform, SDL_EVENT_FINGER_UP, 10, 0.5f, 0.5f);
    platform->pumpEvents();
    EXPECT_FALSE(platform->input().players[0].held.test(actionId(Act::Hold)));
}

TEST(TouchSdl, ADragRowContributesTheVector) {
    std::unique_ptr<SdlPlatform> platform = inputOnlyPlatform();
    platform->actions(ActionMap{{Act::Move, {Gesture::Drag}}});
    int w = 0;
    int h = 0;
    SDL_GetWindowSize(platform->sdlWindow(), &w, &h);
    const float scale = SDL_GetWindowDisplayScale(platform->sdlWindow());
    const float points = 24.0f * (scale > 0.0f ? scale : 1.0f);  // 24 density-independent points
    const float nx     = 0.25f + points / static_cast<float>(w);

    pushFinger(*platform, SDL_EVENT_FINGER_DOWN, 10, 0.25f, 0.5f);
    platform->pumpEvents();
    pushFinger(*platform, SDL_EVENT_FINGER_MOTION, 10, nx, 0.5f, nx - 0.25f, 0.0f);
    platform->pumpEvents();
    const Vec2 v = platform->input().players[0].values[actionId(Act::Move)];
    EXPECT_NEAR(v.x, 0.5f, 1e-4f);  // 24 of the 48-point radius
    EXPECT_FLOAT_EQ(v.y, 0.0f);
    EXPECT_TRUE(platform->input().players[0].held.test(actionId(Act::Move)));  // past the 0.5 threshold
}

TEST(TouchSdl, APinchRowContributesTheAxisAndItsDirectionsHold) {
    std::unique_ptr<SdlPlatform> platform = inputOnlyPlatform();
    platform->actions(ActionMap{
        {Act::Zoom, {Gesture::Pinch}},
        {Act::Close, {Gesture::PinchIn}},
        {Act::Spread, {Gesture::PinchOut}},
    });
    int w = 0;
    int h = 0;
    SDL_GetWindowSize(platform->sdlWindow(), &w, &h);
    const float scale = SDL_GetWindowDisplayScale(platform->sdlWindow());
    const float apart = 30.0f * (scale > 0.0f ? scale : 1.0f) / static_cast<float>(w);  // 30 points

    pushFinger(*platform, SDL_EVENT_FINGER_DOWN, 10, 0.25f, 0.5f);
    pushFinger(*platform, SDL_EVENT_FINGER_DOWN, 11, 0.5f, 0.5f);
    platform->pumpEvents();
    pushFinger(*platform, SDL_EVENT_FINGER_MOTION, 11, 0.5f + apart, 0.5f, apart, 0.0f);
    platform->pumpEvents();
    const PlayerSample& spread = platform->input().players[0];
    EXPECT_NEAR(spread.values[actionId(Act::Zoom)].x, 0.75f, 1e-4f);  // 30 of 40 points
    EXPECT_FLOAT_EQ(spread.values[actionId(Act::Zoom)].y, 0.0f);
    EXPECT_TRUE(spread.held.test(actionId(Act::Zoom)));
    EXPECT_TRUE(spread.held.test(actionId(Act::Spread)));
    EXPECT_FALSE(spread.held.test(actionId(Act::Close)));
    platform->pumpEvents();  // no event: the pinch is still spread, and still held
    EXPECT_TRUE(platform->input().players[0].held.test(actionId(Act::Spread)));

    pushFinger(*platform, SDL_EVENT_FINGER_MOTION, 11, 0.5f, 0.5f, -apart, 0.0f);
    platform->pumpEvents();
    const PlayerSample& back = platform->input().players[0];
    EXPECT_NEAR(back.values[actionId(Act::Zoom)].x, 0.0f, 1e-4f);
    EXPECT_FALSE(back.held.test(actionId(Act::Spread)));
    EXPECT_FALSE(back.held.test(actionId(Act::Close)));
}

TEST(TouchSdl, ACapturedTouchAnswersTheGesture) {
    std::unique_ptr<SdlPlatform> platform = inputOnlyPlatform();
    platform->captureRequest();
    pushFinger(*platform, SDL_EVENT_FINGER_DOWN, 10, 0.5f, 0.5f);
    pushFinger(*platform, SDL_EVENT_FINGER_UP, 10, 0.5f, 0.5f);
    platform->pumpEvents();
    const std::optional<CapturedSource> press = platform->capturedSource();
    ASSERT_TRUE(press.has_value());
    EXPECT_EQ(press->source, Source{Gesture::Tap});
    EXPECT_NE(press->source, Source{MouseButton::Left});
    EXPECT_EQ(press->device, (ActiveDevice{.kind = DeviceKind::Touch, .family = ControllerType::Unknown}));

    // A tap across pumps, as a finger makes one: the Tap, not the Hold that began at its down.
    platform->captureRequest();
    pushFinger(*platform, SDL_EVENT_FINGER_DOWN, 12, 0.5f, 0.5f);
    platform->pumpEvents();
    EXPECT_FALSE(platform->capturedSource().has_value());
    pushFinger(*platform, SDL_EVENT_FINGER_UP, 12, 0.5f, 0.5f);
    platform->pumpEvents();
    EXPECT_EQ(platform->capturedSource().value_or(CapturedSource{.source = Source{Gesture::Drag}}).source,
              Source{Gesture::Tap});

    // A touch that made no other gesture answers Hold at its lift.
    int w = 0;
    int h = 0;
    SDL_GetWindowSize(platform->sdlWindow(), &w, &h);
    const float scale = SDL_GetWindowDisplayScale(platform->sdlWindow());
    const float slop  = 20.0f * (scale > 0.0f ? scale : 1.0f) / static_cast<float>(w);  // past the 8-point slop
    platform->captureRequest();
    pushFinger(*platform, SDL_EVENT_FINGER_DOWN, 13, 0.5f, 0.5f);
    platform->pumpEvents();
    pushFinger(*platform, SDL_EVENT_FINGER_MOTION, 13, 0.5f + slop, 0.5f, slop, 0.0f);
    platform->pumpEvents();
    EXPECT_FALSE(platform->capturedSource().has_value());
    pushFinger(*platform, SDL_EVENT_FINGER_UP, 13, 0.5f + slop, 0.5f);
    platform->pumpEvents();
    EXPECT_EQ(platform->capturedSource().value_or(CapturedSource{.source = Source{Gesture::Drag}}).source,
              Source{Gesture::Hold});

    // A pinch answers as its direction, as it passes its threshold.
    const float pinchStep = 25.0f * (scale > 0.0f ? scale : 1.0f) / static_cast<float>(w);  // past 20 points
    platform->captureRequest();
    pushFinger(*platform, SDL_EVENT_FINGER_DOWN, 20, 0.25f, 0.5f);
    pushFinger(*platform, SDL_EVENT_FINGER_DOWN, 21, 0.5f, 0.5f);
    platform->pumpEvents();
    EXPECT_FALSE(platform->capturedSource().has_value());
    pushFinger(*platform, SDL_EVENT_FINGER_MOTION, 21, 0.5f + pinchStep, 0.5f, pinchStep, 0.0f);
    platform->pumpEvents();
    const std::optional<CapturedSource> pinch = platform->capturedSource();
    ASSERT_TRUE(pinch.has_value());
    EXPECT_EQ(pinch->source, Source{Gesture::PinchOut});
    EXPECT_EQ(pinch->device, (ActiveDevice{.kind = DeviceKind::Touch, .family = ControllerType::Unknown}));
    pushFinger(*platform, SDL_EVENT_FINGER_UP, 20, 0.25f, 0.5f);
    pushFinger(*platform, SDL_EVENT_FINGER_UP, 21, 0.5f + pinchStep, 0.5f);
    platform->pumpEvents();

    // A finger already down at the request is not a press.
    pushFinger(*platform, SDL_EVENT_FINGER_DOWN, 11, 0.5f, 0.5f);
    platform->pumpEvents();
    platform->captureRequest();
    pushFinger(*platform, SDL_EVENT_FINGER_UP, 11, 0.5f, 0.5f);
    platform->pumpEvents();
    EXPECT_FALSE(platform->capturedSource().has_value());
}

TEST(TouchSdl, AMouseIsNeverAFinger) {
    std::unique_ptr<SdlPlatform> platform = inputOnlyPlatform();
    pushMouseMotion(*platform, 40.0f, 40.0f);
    pushMouseButton(*platform, true);
    platform->pumpEvents();
    EXPECT_EQ(analog(*platform).touchCount, 0);
    pushMouseButton(*platform, false);
    platform->pumpEvents();
    EXPECT_EQ(analog(*platform).touchCount, 0);
    EXPECT_NE(platform->input().players[0].device.kind, DeviceKind::Touch);
}

}  // namespace
}  // namespace retropp
