#include "retropp/output_rect.h"

namespace retropp {

namespace {
// What the last publish on a thread said: the rect and the viewport it holds.
struct Published {
    IntRect   rect;
    PixelSize viewport;
};

// Per-thread storage. A function-local thread_local so there is no global-init-order dependency.
Published& slot() noexcept {
    thread_local Published published;
    return published;
}
}  // namespace

void publishOutputRect(IntRect rect, PixelSize viewport) noexcept {
    slot() = Published{.rect = rect, .viewport = viewport};
}
IntRect   outputRect() noexcept { return slot().rect; }
PixelSize outputViewport() noexcept { return slot().viewport; }

}  // namespace retropp
