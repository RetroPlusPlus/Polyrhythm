#include "retropp/output_rect.h"

namespace retropp {

namespace {
// Per-thread storage. A function-local thread_local so there is no global-init-order dependency.
IntRect& slot() noexcept {
    thread_local IntRect rect;
    return rect;
}
}  // namespace

void    publishOutputRect(IntRect rect) noexcept { slot() = rect; }
IntRect outputRect() noexcept { return slot(); }

}  // namespace retropp
