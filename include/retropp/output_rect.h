#pragma once

#include "retropp/geometry.h"  // IntRect, PixelSize

namespace retropp {

// The channel the renderer uses to tell the platform what it drew, without either holding a reference to the
// other. After every frame it presents, the renderer publishes two values: the destination rectangle of its blit —
// the viewport's place on the window in physical pixels, under the scale mode and pixel aspect it drew with — and
// the viewport that rectangle holds, the size in force for that frame. The platform maps a pointer position and an
// OS hit-test point through both back into viewport pixels (windowToViewport), so the cursor lands on the pixel
// under it whatever the renderer is set to and whatever size the picture is. With a size set through
// Renderer::viewport, or a window size asked for, waiting to go into force, the renderer publishes the rect and
// viewport the first frame at those sizes draws with, in the window at the size it is about to have, so the tick
// that draws it samples the pointer in that picture's pixels. On Android the rect is the viewport's place inside
// the screen's safe area.
//
// Scoped to the calling thread, like the frame-timing channel: the thread that renders is the thread that pumps
// events. The channel holds exactly what the last publish said, and a rect published alone states no viewport
// (outputViewport() is {}). Before a first frame is presented on a thread both are empty, and the platform maps
// against the whole-multiple fit of its own window and its startup viewport until then — on Android, against the
// fit of the screen's safe area under the active config's scale mode.
void                    publishOutputRect(IntRect rect, PixelSize viewport = {}) noexcept;
[[nodiscard]] IntRect   outputRect() noexcept;
[[nodiscard]] PixelSize outputViewport() noexcept;

}  // namespace retropp
