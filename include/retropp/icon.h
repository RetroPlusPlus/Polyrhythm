#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "retropp/image.h"    // LoadedImage — what iconFrom reads
#include "retropp/palette.h"  // Rgba8 — one pixel of an icon

namespace retropp {

// The window's icon (Window::icon), one of three things. The empty icon, Icon{} — no name, width 0, height 0, no
// pixels — is the program's own icon, on every platform. An icon with a name and nothing else, Icon{.name = "night"},
// is the built-in icon of that name: one the program declares with retropp_add_program's ALTERNATE_ICONS, named after
// its file. An icon with pixels is a picture: `width` × `height` pixels, row-major from the top-left, 8 bits per
// channel with straight alpha, with a positive width and height and exactly width × height pixels. The window throws
// std::invalid_argument for any other icon, a name that comes with a width, a height or pixels among them. At a call
// the program's own icon is written Icon{}: the braces alone, icon({}), fit both of Window::icon's setters and do not
// compile.
struct Icon {
    std::string        name = {};  // the built-in icon's name; empty for the program's own icon and for a picture
    int                width  = 0;
    int                height = 0;
    std::vector<Rgba8> pixels = {};  // row-major from the top-left
    [[nodiscard]] bool operator==(const Icon&) const = default;
};

// The icon a decoded image draws (loadPng, loadPngFromMemory). An RGBA image takes the high byte of each 16-bit
// channel. An indexed image takes each index's color from its palette; with no palette (a grayscale PNG) each index
// is its gray level, opaque, as an 8-bit grayscale PNG carries it. Throws std::invalid_argument naming the index and
// the palette's size when an index falls past the palette.
[[nodiscard]] Icon iconFrom(const LoadedImage& image);

namespace detail {

// The icons the build bakes into a program (retropp_add_program), each a 256-pixel PNG registered before main() from
// the file the build generates for the program. programIconPng() is the program's own icon on Linux and Windows, in a
// program that declares ICON, and is empty in a program that declares none and on every other platform.
void registerProgramIcon(const std::uint8_t* png, std::size_t size) noexcept;
[[nodiscard]] std::span<const std::uint8_t> programIconPng() noexcept;

// One of the program's named icons: its name and its PNG.
struct AlternateIcon {
    const char*                   name = nullptr;
    std::span<const std::uint8_t> png  = {};
};

// The program's named icons (ALTERNATE_ICONS) on macOS, Windows and Linux, registered once, in the order the program
// declares them. alternateIconNames() holds them, and is empty in a program that declares none and on Android and iOS;
// alternateIconPng(name) is the PNG of the one named, and is empty for a name none of them has.
void registerAlternateIcons(std::span<const AlternateIcon> icons) noexcept;
[[nodiscard]] std::span<const std::uint8_t> alternateIconPng(std::string_view name) noexcept;
[[nodiscard]] std::span<const AlternateIcon> alternateIconNames() noexcept;

// The Dock tile on macOS (NSApplication.applicationIconImage), which AppKit offers only to Objective-C:
// src/sdl_platform_dock_icon.mm. setDockIcon(png) shows a PNG's picture on the tile, AppKit reading the PNG, and is
// false when AppKit reads no picture from the bytes; resetDockIcon() hands the tile back to the application's own
// icon.
[[nodiscard]] bool setDockIcon(std::span<const std::uint8_t> png) noexcept;
void resetDockIcon() noexcept;

// The home screen's icon on iOS (UIApplication's alternate icon), which UIKit offers only to Objective-C:
// src/sdl_platform_alternate_icon.mm. Each is called on the main thread. iosIconNames() is the program's named icons,
// the keys of the Info.plist's CFBundleAlternateIcons in alphabetical order, read once; alternateIconName() is the
// named icon the home screen shows, empty while it shows the program's own — read from UIKit before the first change
// is asked and, after that, the icon of the last change UIKit reports done; supportsAlternateIcons() is whether the
// system lets the app change its icon. setAlternateIcon(name) asks UIKit to show the icon named, or the program's own
// for nullptr; iOS shows its alert, and UIKit reports the change done once the player dismisses it. A refusal is
// logged with the system's reason. Asked while the app is not active — before it first is, or while the alert shows —
// the change is made when the app becomes active, the latest one asked in the meantime.
[[nodiscard]] const std::vector<std::string>& iosIconNames() noexcept;
[[nodiscard]] std::string alternateIconName() noexcept;
[[nodiscard]] bool supportsAlternateIcons() noexcept;
void setAlternateIcon(const char* name) noexcept;

}  // namespace detail

}  // namespace retropp
