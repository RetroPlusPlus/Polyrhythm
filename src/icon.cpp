#include "retropp/icon.h"

#include <cstdint>
#include <stdexcept>
#include <string>

namespace retropp {

namespace {

// The high byte of a 16-bit channel: an 8-bit source widened ×257 gives back its own byte.
constexpr std::uint8_t highByte(std::uint16_t channel) noexcept {
    return static_cast<std::uint8_t>(channel >> 8);
}

}  // namespace

Icon iconFrom(const LoadedImage& image) {
    Icon icon{.width = image.width, .height = image.height, .pixels = {}};
    if (image.kind == ImageColorKind::Rgba) {
        icon.pixels.reserve(image.pixels.size());
        for (const Rgba16& pixel : image.pixels) {
            icon.pixels.push_back(Rgba8{.r = highByte(pixel.r),
                                        .g = highByte(pixel.g),
                                        .b = highByte(pixel.b),
                                        .a = highByte(pixel.a)});
        }
        return icon;
    }
    icon.pixels.reserve(image.indices.size());
    for (const std::uint8_t index : image.indices) {
        if (image.palette.empty()) {
            icon.pixels.push_back(Rgba8{.r = index, .g = index, .b = index, .a = 255});
        } else if (index < image.palette.size()) {
            icon.pixels.push_back(image.palette[index]);
        } else {
            throw std::invalid_argument("iconFrom: index " + std::to_string(index) + " falls past a palette of " +
                                        std::to_string(image.palette.size()) + " colors");
        }
    }
    return icon;
}

}  // namespace retropp
