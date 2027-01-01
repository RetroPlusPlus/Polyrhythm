#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "retropp/image.h"    // LoadedImage — what iconFrom reads
#include "retropp/palette.h"  // Rgba8 — one pixel of an icon

namespace retropp {

// A picture for the window's icon (Window::icon): `width` × `height` pixels, row-major from the top-left, 8 bits per
// channel with straight alpha. A non-empty icon has a positive width and height and exactly width × height pixels;
// the window throws std::invalid_argument for any other. The empty icon, Icon{} — width 0, height 0, no pixels — is
// the program's own icon.
struct Icon {
    int                width  = 0;
    int                height = 0;
    std::vector<Rgba8> pixels;  // row-major from the top-left
    [[nodiscard]] bool operator==(const Icon&) const = default;
};

// The icon a decoded image draws (loadPng, loadPngFromMemory). An RGBA image takes the high byte of each 16-bit
// channel. An indexed image takes each index's color from its palette; with no palette (a grayscale PNG) each index
// is its gray level, opaque, as an 8-bit grayscale PNG carries it. Throws std::invalid_argument naming the index and
// the palette's size when an index falls past the palette.
[[nodiscard]] Icon iconFrom(const LoadedImage& image);

namespace detail {

// The program's own icon on Linux and Windows: the 256-pixel PNG the build bakes into a program that declares ICON
// (retropp_add_program) and registers before main() from the file it generates for it. programIconPng() is empty in
// a program that declares no icon and on every other platform.
void registerProgramIcon(const std::uint8_t* png, std::size_t size) noexcept;
[[nodiscard]] std::span<const std::uint8_t> programIconPng() noexcept;

// Hands the Dock tile back to the application's own icon (NSApplication.applicationIconImage set to nil). macOS
// only: src/sdl_platform_dock_icon.mm.
void resetDockIcon() noexcept;

}  // namespace detail

}  // namespace retropp
