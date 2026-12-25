#include "retropp/windowed_host.h"

#include <cstdint>

namespace retropp {

void WindowedHost::run() {
    while (!loop_.exitResolved()) {  // stop when a guard resolves the exit to Proceed (OS-close or programmatic)
        // Wait for the display's next refresh: the frame drawn now is shown at refresh.displayAt, and the
        // world covers the time since the previous one.
        const Refresh refresh = platform_.waitForRefresh();
        platform_.pumpEvents();

        // Route the OS window-close through the same exit guard as a programmatic exit: union it into
        // the loop's pending state so the X button runs the close-out too. Idempotent while pending.
        if (platform_.quitRequested()) loop_.exitRequest();

        loop_.setRawInput(platform_.input());  // per-slot actions + analog/pointer, one sample

        const bool wasPending = loop_.exitPending();
        const std::uint64_t ticksBefore = loop_.tickCount();
        // The world covers exactly what the display will show; the render callback presents inside
        // advance(), and the guard resolves at the boundary.
        loop_.advance(refresh.frameTime);

        // A VETO — the guard cleared the pending exit without resolving — must also clear the OS quit
        // latch, else quitRequested() stays true and re-raises the exit next iteration so the guard
        // could never be answered "No". Proceed needs no clear (we are stopping); a still-pending
        // NotYet keeps both the pending state and the latch for the next boundary.
        if (wasPending && !loop_.exitPending() && !loop_.exitResolved()) {
            platform_.clearQuitRequest();
        }

        // Flush the per-tick declarations — vibration, text input, the pointer mode and the cursor — once
        // per host frame that committed ≥ 1 tick: the game declared them inside advance()'s tick
        // callback(s), so reconcile them against the devices now (diff → emit only changes). A zero-tick
        // host frame does NOT flush — the game had no tick to declare in, so a held declaration must not be
        // reset to off (see Platform::flushDeclarations).
        if (loop_.tickCount() != ticksBefore) {
            platform_.flushDeclarations();
        }

        // Drive the platform's window once per frame, unconditionally: the pointer's raw delta is a
        // per-pump quantity, so skipping a zero-tick frame would silently drop that frame's drag
        // motion. The frame period gives the automatic movement its per-second speed base.
        platform_.window().update(platform_.input(), platform_.displayRefreshPeriod());
    }
}

}  // namespace retropp
