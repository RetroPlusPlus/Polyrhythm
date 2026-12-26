#include "app_lifecycle.h"

#include <utility>

namespace retropp::detail {

AppLifecycle& AppLifecycle::shared() {
    static AppLifecycle gate;
    return gate;
}

// Each wake takes its own thread's lock, which that thread never holds while calling in here, so waking
// under the gate's lock orders the gate before every thread's lock and a registration cannot leave while
// its wake runs.
void AppLifecycle::wakeAll() {
    for (const Registered& r : registered_) {
        r.wake();
    }
}

void AppLifecycle::suspend() {
    std::unique_lock<std::mutex> lock(mtx_);
    suspended_.store(true, std::memory_order_release);
    wakeAll();
    settled_.wait(lock, [this] { return parked_ >= running_; });
}

void AppLifecycle::resume() {
    std::lock_guard<std::mutex> lock(mtx_);
    suspended_.store(false, std::memory_order_release);
    wakeAll();
}

void AppLifecycle::runnerStarted(const void* runner, std::function<void()> wake) {
    std::lock_guard<std::mutex> lock(mtx_);
    ++running_;
    registered_.push_back(Registered{.who = runner, .wake = std::move(wake)});
}

void AppLifecycle::runnerLeft(const void* runner) {
    {
        std::lock_guard<std::mutex> lock(mtx_);
        --running_;
        std::erase_if(registered_, [runner](const Registered& r) { return r.who == runner; });
    }
    settled_.notify_all();  // one fewer to wait for
}

void AppLifecycle::runnerParked() {
    {
        std::lock_guard<std::mutex> lock(mtx_);
        ++parked_;
    }
    settled_.notify_all();
}

void AppLifecycle::runnerUnparked() {
    std::lock_guard<std::mutex> lock(mtx_);
    --parked_;
}

void AppLifecycle::listen(const void* thread, std::function<void()> wake) {
    std::lock_guard<std::mutex> lock(mtx_);
    registered_.push_back(Registered{.who = thread, .wake = std::move(wake)});
}

void AppLifecycle::unlisten(const void* thread) {
    std::lock_guard<std::mutex> lock(mtx_);
    std::erase_if(registered_, [thread](const Registered& r) { return r.who == thread; });
}

}  // namespace retropp::detail
