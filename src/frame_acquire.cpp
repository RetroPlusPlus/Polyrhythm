#include "retropp/frame_acquire.h"

namespace retropp {

namespace {
// What the last publish on a thread said: the acquire and the argument it is called with.
struct Published {
    void (*acquire)(void*) = nullptr;
    void* renderer         = nullptr;
};

// Per-thread storage. A function-local thread_local so there is no global-init-order dependency.
Published& slot() noexcept {
    thread_local Published published;
    return published;
}
}  // namespace

void publishFrameAcquire(void (*acquire)(void*), void* renderer) noexcept {
    slot() = Published{.acquire = acquire, .renderer = renderer};
}

void acquireFrame() noexcept {
    const Published& published = slot();
    if (published.acquire != nullptr) published.acquire(published.renderer);
}

}  // namespace retropp
