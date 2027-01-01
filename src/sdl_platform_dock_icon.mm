// The Dock tile on macOS, which AppKit offers only to Objective-C: a built-in icon's PNG shown on it, AppKit reading
// the PNG, and nil giving the tile back to the application's own icon. A picture a game hands the window shows in the
// Dock through SDL, which sets NSApplication.applicationIconImage.

#include "retropp/icon.h"

#import <AppKit/AppKit.h>

namespace retropp::detail {

bool setDockIcon(std::span<const std::uint8_t> png) noexcept {
    NSData* const  data  = [NSData dataWithBytes:png.data() length:png.size()];
    NSImage* const image = [[NSImage alloc] initWithData:data];
    if (image == nil) return false;
    [NSApp setApplicationIconImage:image];
    return true;
}

void resetDockIcon() noexcept {
    [NSApp setApplicationIconImage:nil];
}

}  // namespace retropp::detail
