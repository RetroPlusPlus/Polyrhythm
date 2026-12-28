#pragma once

#include "retropp/geometry.h"  // IntRect, PixelSize
#include "retropp/output.h"    // Canvas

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
// the screen's safe area. With them goes what the frame covers (Canvas, output.h): under Canvas::Output the platform
// maps a position beyond the picture to its canvas pixel (windowToCanvas) rather than clamping it to the picture's
// edge.
//
// Scoped to the calling thread, like the frame-timing channel: the thread that renders is the thread that pumps
// events. The channel holds exactly what the last publish said: a rect published alone states no viewport
// (outputViewport() is {}), and a publish that names no canvas states Canvas::Picture. Before a first frame is
// presented on a thread the rect and viewport are empty and the canvas is Canvas::Picture, and the platform maps
// against the whole-multiple fit of its own window and its startup viewport until then, placed by the active
// config's placement — on Android, against the fit of the screen's safe area under the active config's scale mode
// and placement.
void                    publishOutputRect(IntRect rect, PixelSize viewport = {}) noexcept;
void                    publishOutputRect(IntRect rect, PixelSize viewport, Canvas canvas) noexcept;
[[nodiscard]] IntRect   outputRect() noexcept;
[[nodiscard]] PixelSize outputViewport() noexcept;
[[nodiscard]] Canvas    outputCanvas() noexcept;

}  // namespace retropp
