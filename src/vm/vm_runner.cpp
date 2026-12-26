#include "src/vm/vm_runner.h"

#include "src/vm/machine_threads.h"

#if defined(__ANDROID__)
#include "src/app_lifecycle.h"
#endif

#include <algorithm>
#include <span>
#include <stdexcept>
#include <utility>

namespace retropp::vm {

VmRunner::VmRunner(Vm machine, StepKind kind, std::uint64_t cyclesPerStep, Mode mode)
    : owned_(std::move(machine)),
      machine_(&*owned_),
      kind_(kind),
      mode_(mode),
      cyclesPerStep_(cyclesPerStep),
      mailbox_(kMailboxCapacity),
      // The landing buffer is sized once and reused: a drain writes over its front and the step reads
      // the count the drain returned, so no step allocates.
      drained_(kMailboxCapacity) {}

VmRunner::VmRunner(Vm* machine, StepKind kind, std::uint64_t cyclesPerStep, Mode mode)
    : machine_(machine),
      kind_(kind),
      mode_(mode),
      cyclesPerStep_(cyclesPerStep),
      mailbox_(kMailboxCapacity),
      drained_(kMailboxCapacity) {}

VmRunner::~VmRunner() {
    requestStop();
    wake();
    if (thread_.joinable()) {
        thread_.join();
    }
}

bool VmRunner::enqueue(const Instruction& gesture) {
    if (kind_ != StepKind::Resident) {
        throw std::logic_error(
            "VmRunner::enqueue: a gesture is performed through a resident machine's declared entries — "
            "this runner drives a started driver, which has none");
    }
    return mailbox_.push(gesture);
}

std::uint64_t VmRunner::stepOnce() { return stepOnce(cyclesPerStep_); }

std::uint64_t VmRunner::stepOnce(std::uint64_t cycles) {
    if (beforeStep_) {
        beforeStep_();
    }
    std::uint64_t spent = 0;
    if (kind_ == StepKind::Resident) {
        // Drain first: the gestures this step performs are the ones already offered, and a gesture
        // arriving during the step waits for the next one.
        const std::size_t queued = mailbox_.pop(std::span<Instruction>(drained_));
        spent = machine_->tickDriver(std::span<const Instruction>(drained_.data(), queued), cycles);
    } else {
        spent = machine_->stepDriver(cycles);
    }
    cyclesRun_.fetch_add(spent, std::memory_order_relaxed);
    if (afterStep_) {
        afterStep_();
    }
    return spent;
}

void VmRunner::afterEachStep(std::function<void()> hook) { afterStep_ = std::move(hook); }

void VmRunner::beforeEachStep(std::function<void()> hook) { beforeStep_ = std::move(hook); }

void VmRunner::onEachLook(std::function<void()> hook) { look_ = std::move(hook); }

#if defined(__ANDROID__)
void VmRunner::onSuspend(std::function<void()> hook) { suspend_ = std::move(hook); }

void VmRunner::onResume(std::function<void()> hook) { resume_ = std::move(hook); }
#endif

void VmRunner::beforeFirstStep(std::function<void()> work) {
    if (mode_ == Mode::Inline) {
        work();  // the calling thread is the stepping thread — placement happens here and now
        return;
    }
    place_ = std::move(work);
}

void VmRunner::start(std::function<std::size_t()> backlog, std::size_t highWater,
                     std::function<std::chrono::nanoseconds()> untilNext) {
    backlog_   = std::move(backlog);
    untilNext_ = std::move(untilNext);
    highWater_ = highWater;
    finished_.store(false, std::memory_order_relaxed);
    ++machineThreads;  // counted from before its thread exists until its loop leaves
#if defined(__ANDROID__)
    detail::AppLifecycle::shared().runnerStarted(this, [this] { wake(); });
#endif
    thread_ = std::thread([this] { loop(); });
}

void VmRunner::requestStop() noexcept { stop_.store(true, std::memory_order_relaxed); }

bool VmRunner::finished() const noexcept { return finished_.load(std::memory_order_acquire); }

void VmRunner::wake() noexcept {
    {
        std::lock_guard<std::mutex> lock(mtx_);  // order the state the waker changed before the
        wakes_.fetch_add(1, std::memory_order_relaxed);  // loop's next look at it, and count the wake
    }                                                    // so a park entered after it ends at once
    cv_.notify_one();
}

void VmRunner::loop() {
    if (place_) {
        place_();
    }
#if defined(__ANDROID__)
    detail::AppLifecycle& gate   = detail::AppLifecycle::shared();
    bool                  parked = false;  // parked for the closed gate
#endif
    for (;;) {
        // The wakes seen as of this look. A wake that lands after this point — while the look runs,
        // while the backlog is asked, while the lock is being taken — is one the park below must not
        // sleep through, and the predicate compares against this count to make sure of it.
        const std::uint64_t seen = wakes_.load(std::memory_order_relaxed);
        if (stop_.load(std::memory_order_relaxed)) {
            break;
        }
        if (look_) {
            look_();
        }
#if defined(__ANDROID__)
        // While the program is off the screen the machine steps nothing: the first look that finds the
        // gate closed runs the suspend hook and counts the machine parked, and every look parks untimed
        // until a wake — served by the look above, as from any park — or the gate opening.
        if (gate.suspended()) {
            if (!parked) {
                if (suspend_) {
                    suspend_();
                }
                parked = true;
                gate.runnerParked();
            }
            std::unique_lock<std::mutex> lock(mtx_);
            if (stop_.load(std::memory_order_relaxed)) {
                break;
            }
            cv_.wait(lock, [this, seen, &gate] {
                return stop_.load(std::memory_order_relaxed) ||
                       wakes_.load(std::memory_order_relaxed) != seen || !gate.suspended();
            });
            continue;
        }
        if (parked) {
            parked = false;
            gate.runnerUnparked();
            if (resume_) {
                resume_();
            }
        }
#endif
        if (!backlog_ || backlog_() < highWater_) {
            stepOnce();
            continue;
        }
        // Asked before the lock is taken, so the deadline is read on the same terms the backlog was
        // and no closure runs under the mutex.
        const std::chrono::nanoseconds park =
            untilNext_ ? std::min<std::chrono::nanoseconds>(untilNext_(), kParkInterval)
                       : std::chrono::nanoseconds{kParkInterval};
        std::unique_lock<std::mutex> lock(mtx_);
        if (stop_.load(std::memory_order_relaxed)) {
            break;
        }
        cv_.wait_for(lock, park, [this, seen] {
            return stop_.load(std::memory_order_relaxed) ||
                   wakes_.load(std::memory_order_relaxed) != seen;
        });
    }
#if defined(__ANDROID__)
    if (parked) {
        gate.runnerUnparked();
    }
    gate.runnerLeft(this);
#endif
    --machineThreads;
    finished_.store(true, std::memory_order_release);
}

}  // namespace retropp::vm
