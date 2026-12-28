#include "retropp/output_rect.h"

namespace retropp {

namespace {
// What the last publish on a thread said: the rect, the viewport it holds, and what the frame covers.
struct Published {
    IntRect   rect;
    PixelSize viewport;
    Canvas    canvas = Canvas::Picture;
};

// Per-thread storage. A function-local thread_local so there is no global-init-order dependency.
Published& slot() noexcept {
    thread_local Published published;
    return published;
}
}  // namespace

void publishOutputRect(IntRect rect, PixelSize viewport) noexcept {
    publishOutputRect(rect, viewport, Canvas::Picture);
}
void publishOutputRect(IntRect rect, PixelSize viewport, Canvas canvas) noexcept {
    slot() = Published{.rect = rect, .viewport = viewport, .canvas = canvas};
}
IntRect   outputRect() noexcept { return slot().rect; }
PixelSize outputViewport() noexcept { return slot().viewport; }
Canvas    outputCanvas() noexcept { return slot().canvas; }

}  // namespace retropp
