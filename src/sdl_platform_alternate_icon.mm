// The home screen's icon on iOS for a program that declares named icons (retropp_add_program's ALTERNATE_ICONS), which
// UIKit offers only to Objective-C. The Info.plist names each named icon's renditions under CFBundleAlternateIcons,
// and UIApplication shows the one it is handed by name, or the program's own for nil; iOS keeps the icon across
// launches. For each change iOS shows its own alert, which makes the app inactive until the player dismisses it, and
// reports the change done then. A change asked while the app is not active — a game's first tick comes before it
// first is — is made when the app becomes active (UIApplicationDidBecomeActiveNotification, the notification behind
// the app delegate's applicationDidBecomeActive:). The icon shown is the one UIKit last reported.
// UIApplication's alternateIconName waits for a change underway, and the change waits on the main thread, so the
// engine reads it once, before the first change is asked, and after that each change's completion handler records the
// icon the change shows.

#include "retropp/icon.h"

#import <UIKit/UIKit.h>

#include <SDL3/SDL_log.h>

#include <algorithm>
#include <mutex>
#include <string>
#include <vector>

namespace retropp::detail {

namespace {

// The named icon the home screen shows, empty for the program's own, and whether it has been read from UIKit. The
// completion handler writes it from UIKit's queue, hence the lock.
std::mutex  shownLock;
std::string shownName;
bool        shownRead = false;

// UIKit cancels a change asked while the app is not active, so a change asked then waits here until the app becomes
// active: whether one waits, and its icon's name, nil for the program's own. A later change takes the place of one
// that waits.
bool      waiting     = false;
NSString* waitingName = nil;
id        becameActive = nil;  // the observer of UIApplicationDidBecomeActiveNotification, added at the first wait

void change(UIApplication* application, NSString* name) {
    const std::string requested = name != nil ? std::string{name.UTF8String} : std::string{};
    [application setAlternateIconName:name
                    completionHandler:^(NSError* error) {
                      if (error != nil) {
                          SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "The window's icon was refused: %s",
                                      error.localizedDescription.UTF8String);
                          return;
                      }
                      const std::lock_guard<std::mutex> lock{shownLock};
                      shownName = requested;
                    }];
}

}  // namespace

const std::vector<std::string>& iosIconNames() noexcept {
    static const std::vector<std::string> names = [] {
        std::vector<std::string> read;
        NSDictionary* const icons = NSBundle.mainBundle.infoDictionary[@"CFBundleIcons"];
        if (![icons isKindOfClass:[NSDictionary class]]) return read;
        NSDictionary* const alternates = icons[@"CFBundleAlternateIcons"];
        if (![alternates isKindOfClass:[NSDictionary class]]) return read;
        for (NSString* name in alternates) read.emplace_back(name.UTF8String);
        // A dictionary's keys come in no order of their own.
        std::sort(read.begin(), read.end());
        return read;
    }();
    return names;
}

std::string alternateIconName() noexcept {
    const std::lock_guard<std::mutex> lock{shownLock};
    if (!shownRead) {
        NSString* const name = UIApplication.sharedApplication.alternateIconName;
        shownName = name != nil ? std::string{name.UTF8String} : std::string{};
        shownRead = true;
    }
    return shownName;
}

bool supportsAlternateIcons() noexcept { return UIApplication.sharedApplication.supportsAlternateIcons; }

void setAlternateIcon(const char* name) noexcept {
    UIApplication* const application = UIApplication.sharedApplication;
    if (!application.supportsAlternateIcons) {
        SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                    "The window's icon was refused: the system does not allow this app to change its icon");
        return;
    }
    (void)alternateIconName();  // UIKit's reading of the icon shown, taken while no change is underway
    NSString* const requested = name != nullptr ? @(name) : nil;
    if (application.applicationState == UIApplicationStateActive) {
        waiting     = false;
        waitingName = nil;
        change(application, requested);
        return;
    }
    waiting     = true;
    waitingName = requested;
    if (becameActive == nil) {
        // UIKit posts the notification on the main thread as the app becomes active, and the block runs there.
        becameActive = [NSNotificationCenter.defaultCenter addObserverForName:UIApplicationDidBecomeActiveNotification
                                                                       object:nil
                                                                        queue:nil
                                                                   usingBlock:^(NSNotification*) {
                                                                     if (!waiting) return;
                                                                     waiting = false;
                                                                     NSString* const waited = waitingName;
                                                                     waitingName = nil;
                                                                     change(UIApplication.sharedApplication, waited);
                                                                   }];
    }
}

}  // namespace retropp::detail
