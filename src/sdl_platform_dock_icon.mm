// The Dock tile's reset on macOS, which AppKit offers only to Objective-C: the picture a game hands the window shows
// in the Dock (SDL sets NSApplication.applicationIconImage), and nil gives the tile back to the application's own
// icon.

#include "retropp/icon.h"

#import <AppKit/AppKit.h>

namespace retropp::detail {

void resetDockIcon() noexcept {
    [NSApp setApplicationIconImage:nil];
}

}  // namespace retropp::detail
