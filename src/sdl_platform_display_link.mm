// The realization of the display's refresh signal on Apple platforms: a per-window CADisplayLink on its own run-loop
// thread. Each callback latches the display's target time for the frame being prepared and wakes the host waiting
// in SdlPlatform::waitForRefresh(). On macOS the link is made from the window's NSWindow, so it follows the window
// to whichever display it is on and runs at that display's refresh rate; on iOS it is made from the window's
// UIScreen and runs at the rate the screen gives a link. setMetalDrawableCount and metalDrawableCount set and read
// how many drawables the window's Metal layer keeps.

#include "retropp/sdl_platform.h"

#import <TargetConditionals.h>
#if TARGET_OS_IPHONE
#import <UIKit/UIKit.h>
#else
#import <AppKit/AppKit.h>
#endif
#import <QuartzCore/QuartzCore.h>

#include <atomic>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <future>
#include <memory>
#include <mutex>
#include <thread>

namespace {

// What the link's callback writes and wait() reads: the latest target time and how many refreshes have
// been reported, under one mutex, with a condition variable to wake the waiter.
struct Latch {
    std::mutex               mutex;
    std::condition_variable  refreshed;
    std::uint64_t            sequence = 0;  // refreshes reported so far
    std::chrono::nanoseconds target{};      // the latest one's target time, CACurrentMediaTime()'s clock

    void publish(std::chrono::nanoseconds at) {
        {
            const std::lock_guard<std::mutex> lock(mutex);
            target = at;
            ++sequence;
        }
        refreshed.notify_one();
    }
};

}  // namespace

// The link's target: one method, called on the link's thread once per refresh of the display.
@interface RetroppDisplayLinkTarget : NSObject
- (instancetype)initWithLatch:(std::shared_ptr<Latch>)latch;
- (void)refresh:(CADisplayLink*)link API_AVAILABLE(macos(14.0));
@end

@implementation RetroppDisplayLinkTarget {
    std::shared_ptr<Latch> latch_;
}

- (instancetype)initWithLatch:(std::shared_ptr<Latch>)latch {
    if ((self = [super init])) latch_ = std::move(latch);
    return self;
}

- (void)refresh:(CADisplayLink*)link {
    latch_->publish(std::chrono::nanoseconds{std::llround(link.targetTimestamp * 1e9)});
}

@end

namespace retropp::detail {

struct DisplayLink::State {
    std::shared_ptr<Latch> latch   = std::make_shared<Latch>();
    std::uint64_t          taken   = 0;        // the sequence wait() last returned
    id                     link    = nil;      // the CADisplayLink
    CFRunLoopRef           runLoop = nullptr;  // the link thread's run loop, retained
    std::atomic<bool>      stopping{false};
    std::thread            thread;
};

DisplayLink::DisplayLink() = default;

DisplayLink::~DisplayLink() { stop(); }

bool DisplayLink::start(SDL_Window* window) {
    if (state_) return true;
    if (@available(macOS 14.0, *)) {
#if TARGET_OS_IPHONE
        UIWindow* uiwindow = (__bridge UIWindow*)SDL_GetPointerProperty(
            SDL_GetWindowProperties(window), SDL_PROP_WINDOW_UIKIT_WINDOW_POINTER, nullptr);
        if (uiwindow == nil) return false;
        UIScreen* const screen = uiwindow.screen != nil ? uiwindow.screen : UIScreen.mainScreen;

        auto                      state  = std::make_unique<State>();
        RetroppDisplayLinkTarget* target = [[RetroppDisplayLinkTarget alloc] initWithLatch:state->latch];
        CADisplayLink*            link   = [screen displayLinkWithTarget:target selector:@selector(refresh:)];
        if (link == nil) return false;
        state->link = link;
#else
        NSWindow* nswindow = (__bridge NSWindow*)SDL_GetPointerProperty(
            SDL_GetWindowProperties(window), SDL_PROP_WINDOW_COCOA_WINDOW_POINTER, nullptr);
        if (nswindow == nil) return false;

        auto                      state  = std::make_unique<State>();
        RetroppDisplayLinkTarget* target = [[RetroppDisplayLinkTarget alloc] initWithLatch:state->latch];
        CADisplayLink*            link   = [nswindow displayLinkWithTarget:target selector:@selector(refresh:)];
        if (link == nil) return false;
        state->link = link;
#endif

        // The link runs on a thread of its own, so its callback never waits on the host's frame. The thread
        // hands back its run loop before it starts running, so stop() can wake it.
        std::promise<CFRunLoopRef> started;
        std::future<CFRunLoopRef>  runLoop = started.get_future();
        State* const               s       = state.get();
        s->thread = std::thread([s, &started] {
            @autoreleasepool {
                [s->link addToRunLoop:[NSRunLoop currentRunLoop] forMode:NSRunLoopCommonModes];
                started.set_value((CFRunLoopRef)CFRetain(CFRunLoopGetCurrent()));
                while (!s->stopping.load(std::memory_order_acquire)) {
                    @autoreleasepool {
                        [[NSRunLoop currentRunLoop] runMode:NSDefaultRunLoopMode
                                                 beforeDate:[NSDate dateWithTimeIntervalSinceNow:0.25]];
                    }
                }
                [s->link invalidate];
            }
        });
        s->runLoop = runLoop.get();
        state_     = std::move(state);
        return true;
    }
    return false;
}

void DisplayLink::stop() {
    if (!state_) return;
    state_->stopping.store(true, std::memory_order_release);
    CFRunLoopWakeUp(state_->runLoop);
    state_->thread.join();
    CFRelease(state_->runLoop);
    state_.reset();
}

std::optional<std::chrono::nanoseconds> DisplayLink::wait(std::chrono::nanoseconds timeout) {
    if (!state_) return std::nullopt;
    Latch&                       latch = *state_->latch;
    std::unique_lock<std::mutex> lock(latch.mutex);
    if (!latch.refreshed.wait_for(lock, timeout, [&] { return latch.sequence != state_->taken; })) {
        return std::nullopt;
    }
    state_->taken = latch.sequence;
    return latch.target;
}

namespace {
// The window's Metal layer: the layer of the view SDL adds to the window's content view, found by the tag SDL
// gives it. nil with no window pointer or no Metal view.
CAMetalLayer* metalLayer(SDL_Window* window) {
    const SDL_PropertiesID properties = SDL_GetWindowProperties(window);
#if TARGET_OS_IPHONE
    UIWindow* uiwindow = (__bridge UIWindow*)SDL_GetPointerProperty(
        properties, SDL_PROP_WINDOW_UIKIT_WINDOW_POINTER, nullptr);
    const auto tag = static_cast<NSInteger>(
        SDL_GetNumberProperty(properties, SDL_PROP_WINDOW_UIKIT_METAL_VIEW_TAG_NUMBER, 0));
    if (uiwindow == nil || tag == 0) return nil;
    UIView* const view = [uiwindow viewWithTag:tag];
#else
    NSWindow*              nswindow   = (__bridge NSWindow*)SDL_GetPointerProperty(
        properties, SDL_PROP_WINDOW_COCOA_WINDOW_POINTER, nullptr);
    const auto tag = static_cast<NSInteger>(
        SDL_GetNumberProperty(properties, SDL_PROP_WINDOW_COCOA_METAL_VIEW_TAG_NUMBER, 0));
    if (nswindow == nil || tag == 0) return nil;
    NSView* const view = [[nswindow contentView] viewWithTag:tag];
#endif
    if (view == nil || ![view.layer isKindOfClass:[CAMetalLayer class]]) return nil;
    return (CAMetalLayer*)view.layer;
}
}  // namespace

bool setMetalDrawableCount(SDL_Window* window, int count) noexcept {
    if (count != 2 && count != 3) return false;
    CAMetalLayer* const layer = metalLayer(window);
    if (layer == nil) return false;
    layer.maximumDrawableCount = static_cast<NSUInteger>(count);
    return true;
}

int metalDrawableCount(SDL_Window* window) noexcept {
    CAMetalLayer* const layer = metalLayer(window);
    return layer == nil ? 0 : static_cast<int>(layer.maximumDrawableCount);
}

}  // namespace retropp::detail
