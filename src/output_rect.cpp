#include "retropp/output_rect.h"

namespace retropp {

namespace {
// What the last publish on a thread said: the rect, the viewport it holds, what the frame covers, and the canvas's
// bounds in viewport pixels.
struct Published {
    IntRect   rect;
    PixelSize viewport;
    Canvas    canvas = Canvas::Picture;
    IntRect   canvasBounds;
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
    publishOutputRect(rect, viewport, canvas, IntRect{0, 0, viewport.width, viewport.height});
}
void publishOutputRect(IntRect rect, PixelSize viewport, Canvas canvas, IntRect canvasBounds) noexcept {
    slot() = Published{.rect = rect, .viewport = viewport, .canvas = canvas, .canvasBounds = canvasBounds};
}
IntRect   outputRect() noexcept { return slot().rect; }
PixelSize outputViewport() noexcept { return slot().viewport; }
Canvas    outputCanvas() noexcept { return slot().canvas; }
IntRect   outputCanvasBounds() noexcept { return slot().canvasBounds; }

}  // namespace retropp
