#pragma once

namespace retropp {

// The channel a renderer uses to have the platform start each frame by taking the drawable the frame is drawn
// into, before the platform pumps events and the host samples input — so the wait for a free drawable falls ahead
// of input, never between input and the screen. A renderer with a window publishes its acquire when it is
// constructed (a function and the argument it is called with) and publishes nullptr when it is destroyed;
// SdlPlatform calls acquireFrame() as the first statement of its waitForRefresh().
//
// Scoped to the calling thread, like the output-rect channel: the thread that renders is the thread that pumps
// events. A publish replaces what the slot held. acquireFrame() calls the published function with its argument,
// and does nothing while the slot is empty or holds a null function.
void publishFrameAcquire(void (*acquire)(void*), void* renderer) noexcept;
void acquireFrame() noexcept;

}  // namespace retropp
