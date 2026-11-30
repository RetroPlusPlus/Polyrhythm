#pragma once

#include "retropp/geometry.h"  // IntRect

namespace retropp {

// The channel the renderer uses to tell the platform where it drew the viewport, without either holding a
// reference to the other. After every frame it presents, the renderer publishes the destination rectangle of
// its blit — the viewport's place on the window in physical pixels, under the scale mode and pixel aspect it
// drew with. The platform reads it to map a pointer position and an OS hit-test point back into viewport
// pixels (windowToViewport), so the cursor lands on the pixel under it whatever the renderer is set to.
//
// Scoped to the calling thread, like the frame-timing channel: the thread that renders is the thread that
// pumps events. Before a first frame is presented on a thread the rect is empty, and the platform maps
// against the whole-multiple fit of its own window until then.
void                  publishOutputRect(IntRect rect) noexcept;
[[nodiscard]] IntRect outputRect() noexcept;

}  // namespace retropp
