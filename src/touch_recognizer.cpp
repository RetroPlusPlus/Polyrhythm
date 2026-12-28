#include "touch_recognizer.h"

#include <algorithm>
#include <cmath>
#include <cstddef>

namespace retropp::detail {

namespace {

[[nodiscard]] float distance(Vec2 a, Vec2 b) noexcept {
    return std::hypot(b.x - a.x, b.y - a.y);
}

// The swipe a displacement makes: the direction of its larger axis, horizontal on a tie. Up is -y.
[[nodiscard]] Gesture swipeOf(Vec2 d) noexcept {
    if (std::abs(d.x) >= std::abs(d.y)) return d.x >= 0.0f ? Gesture::SwipeRight : Gesture::SwipeLeft;
    return d.y >= 0.0f ? Gesture::SwipeDown : Gesture::SwipeUp;
}

}  // namespace

TouchRecognizer::Tracked* TouchRecognizer::find(TouchId id) noexcept {
    const auto it = std::find_if(fingers_.begin(), fingers_.end(), [&](const Tracked& t) { return t.id == id; });
    return it == fingers_.end() ? nullptr : &*it;
}

void TouchRecognizer::update(std::span<const FingerSample> fingers, std::chrono::nanoseconds now,
                             const TouchResponse& response) {
    edges_ = 0;
    bool tappedWithinTheUpdate = false;  // a finger came down and lifted in this update

    // ── Every finger's position, its slop and its long press, a swipe; a new finger joins the list ──
    for (const FingerSample& s : fingers) {
        Tracked* t = find(s.id);
        if (t == nullptr) {
            if (!s.began || fingers_.size() >= static_cast<std::size_t>(kMaxTouches)) continue;
            fingers_.push_back(Tracked{.id = s.id, .down = s.pos, .pos = s.pos, .downAt = s.downAt,
                                       .pointer = s.pointer});
            for (Tracked& other : fingers_) other.alone = false;  // every finger down shares the screen
            t = &fingers_.back();
            t->alone = fingers_.size() == 1;

            // A TwoFingerTap begins with a finger down alone; the next finger down within doubleTap of it
            // completes the pair, and any other finger down spoils it.
            if (fingers_.size() == 1) {
                twoFinger_ = TwoFingerCandidate{.first = s.id, .second = std::nullopt, .firstDown = s.downAt};
            } else if (twoFinger_ && !twoFinger_->second && fingers_.size() == 2 &&
                       s.downAt - twoFinger_->firstDown <= response.doubleTap) {
                twoFinger_->second = s.id;
            } else if (twoFinger_) {
                twoFinger_->spoiled = true;
            }
        }
        t->pos = s.pos;
        if (!t->longPressed && distance(t->down, t->pos) > response.tapSlop) t->leftSlop = true;
        if (!s.ended && t->alone && !t->leftSlop && !t->longPressed && now - t->downAt >= response.longPress) {
            t->longPressed = true;
        }
        if (t->pointer && t->alone && !t->swiped && !s.canceled && now - t->downAt <= response.swipeTime) {
            const Vec2 d{t->pos.x - t->down.x, t->pos.y - t->down.y};
            if (std::hypot(d.x, d.y) >= response.swipeDistance) {
                t->swiped = true;
                edges_ |= gestureBit(swipeOf(d));
            }
        }
    }

    // ── A pinch: the first two fingers down, against the distance between them when the pair formed ──
    const auto endedNow = [&](TouchId id) {
        return std::any_of(fingers.begin(), fingers.end(),
                           [&](const FingerSample& s) { return s.id == id && s.ended; });
    };
    pinchValue_ = 0.0f;
    if (pinch_) {
        const Tracked* a = find(pinch_->first);
        const Tracked* b = find(pinch_->second);
        if (a == nullptr || b == nullptr || endedNow(pinch_->first) || endedNow(pinch_->second)) {
            pinch_.reset();  // a finger of the pair lifted or was canceled: the value is 0 from this update
        } else {
            const float scale = response.pinchDistance > 0.0f ? response.pinchDistance : 1.0f;
            pinchValue_ = std::clamp((distance(a->pos, b->pos) - pinch_->start) / scale, -1.0f, 1.0f);
        }
    }

    // ── The lifts: a Tap, a DoubleTap, a TwoFingerTap; a canceled finger reports none ──
    for (const FingerSample& s : fingers) {
        if (!s.ended) continue;
        Tracked* t = find(s.id);
        if (t == nullptr) continue;
        const bool partOfPair =
            twoFinger_ && (twoFinger_->first == s.id || twoFinger_->second == s.id);
        if (s.canceled) {
            if (partOfPair) twoFinger_->spoiled = true;
        } else {
            if (s.began) tappedWithinTheUpdate = true;
            if (t->pointer && t->alone && !t->leftSlop && !t->longPressed &&
                s.endedAt - t->downAt < response.longPress) {
                edges_ |= gestureBit(Gesture::Tap);
                if (lastTapAt_ && t->downAt - *lastTapAt_ <= response.doubleTap &&
                    distance(t->down, lastTapPos_) <= response.tapSlop) {
                    edges_ |= gestureBit(Gesture::DoubleTap);
                    lastTapAt_.reset();
                } else {
                    lastTapAt_  = s.endedAt;
                    lastTapPos_ = t->pos;
                }
            }
            if (partOfPair && (t->leftSlop || t->longPressed)) twoFinger_->spoiled = true;
        }
        if (partOfPair) {
            ++twoFinger_->lifted;
            if (!twoFinger_->second) {
                twoFinger_.reset();  // the first finger lifted alone
            } else if (twoFinger_->lifted == 2) {
                if (!twoFinger_->spoiled && s.endedAt - twoFinger_->firstDown <= response.longPress) {
                    edges_ |= gestureBit(Gesture::TwoFingerTap);
                }
                twoFinger_.reset();
            }
        }
        std::erase_if(fingers_, [&](const Tracked& f) { return f.id == s.id; });
    }
    if (fingers_.empty()) twoFinger_.reset();

    // The pair forms once two fingers are down, at their positions after this update.
    if (!pinch_ && fingers_.size() >= 2) {
        pinch_ = PinchPair{.first = fingers_[0].id, .second = fingers_[1].id,
                           .start = distance(fingers_[0].pos, fingers_[1].pos)};
    }

    // ── The levels and the vector ──
    levels_ = 0;
    if (!fingers_.empty() || tappedWithinTheUpdate) levels_ |= gestureBit(Gesture::Hold);
    drag_ = Vec2{};
    for (const Tracked& t : fingers_) {
        if (!t.pointer) continue;
        if (t.longPressed && t.alone) levels_ |= gestureBit(Gesture::LongPress);
        const float radius = response.dragRadius > 0.0f ? response.dragRadius : 1.0f;
        drag_ = Vec2{std::clamp((t.pos.x - t.down.x) / radius, -1.0f, 1.0f),
                     std::clamp((t.pos.y - t.down.y) / radius, -1.0f, 1.0f)};
    }
}

}  // namespace retropp::detail
