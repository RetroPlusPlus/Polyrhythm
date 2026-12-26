#pragma once

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <functional>
#include <mutex>
#include <vector>

// The gate every machine thread and the audio production thread check at their look, closed while the
// program is off the screen. Engine-internal, Android only.
//
// The platform closes it when the program leaves the screen and opens it when the program returns. A
// machine running on a thread of its own registers with the gate as its loop starts; at every look it
// asks whether the gate is closed, and while it is, the machine parks untimed on its own condition
// variable instead of stepping. Closing the gate wakes every registered thread, so a parked or stepping
// machine looks at once, and suspend() returns only when every running machine thread has parked — so
// what the platform does next sees every machine still. Opening the gate wakes them all, and each steps
// on from where it parked. The audio production thread registers its wake with the gate as a machine
// thread does, and is not among the machines suspend() waits for.
//
// The gate holds no thread's own lock: it reaches a thread only through the wake that thread registered,
// and a thread never calls into the gate while holding its own lock.

namespace retropp::detail {

class AppLifecycle {
public:
    // The one gate of the process.
    [[nodiscard]] static AppLifecycle& shared();

    // ── The platform's side ──────────────────────────────────────────────────────
    // Close the gate, wake every registered thread, and wait until every running machine thread has
    // parked. The wait is unbounded: a step is one guest frame, and a machine reaches its look when the
    // step in flight ends.
    void suspend();

    // Open the gate and wake every registered thread.
    void resume();

    // ── A thread's side ──────────────────────────────────────────────────────────
    // Whether the gate is closed — a thread's one check at its look.
    [[nodiscard]] bool suspended() const noexcept { return suspended_.load(std::memory_order_acquire); }

    // A machine thread's loop has started (counted among the running) and how the gate wakes it; and
    // the loop has left. `runner` keys the registration.
    void runnerStarted(const void* runner, std::function<void()> wake);
    void runnerLeft(const void* runner);

    // A machine thread has parked for the closed gate, and has left that park.
    void runnerParked();
    void runnerUnparked();

    // A thread that parks on the gate without being a machine — the audio production thread — and how
    // the gate wakes it; and its loop has left. suspend() does not wait for it.
    void listen(const void* thread, std::function<void()> wake);
    void unlisten(const void* thread);

private:
    struct Registered {
        const void*           who;
        std::function<void()> wake;
    };

    void wakeAll();  // under mtx_

    std::mutex              mtx_;
    std::condition_variable settled_;  // suspend()'s wait: every running machine thread parked
    std::atomic<bool>       suspended_{false};
    std::size_t             running_ = 0;
    std::size_t             parked_  = 0;
    std::vector<Registered> registered_;
};

}  // namespace retropp::detail
