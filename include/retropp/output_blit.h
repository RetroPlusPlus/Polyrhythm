#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "retropp/geometry.h"  // PixelSize, IntRect, integerScaleToFitRect, fractionalScaleToFitRect
#include "retropp/output.h"    // ScaleMode, PixelAspect, SamplingMode
#include "retropp/palette.h"   // Rgba8

// The blit that puts the composed viewport on the window, computed on the CPU. Engine-internal: the renderer
// draws the blit on the GPU, and these functions state, pixel for pixel, what that draw produces, so a test
// compares the GPU's output against them.

namespace retropp::detail {

// The fractional blit's filter, one axis: where the bilinear fetch for an output pixel lands in compose
// texels. `t` is the pixel's center in texels; `pixelsPerTexel` the output pixels one texel spans (clamped to
// 1 and above). For a footprint of at most one texel the result is area-exact: a pixel inside one texel lands
// on that texel's center, a pixel across a boundary lands where the bilinear weights equal the two covered
// areas. At one pixel per texel the result is `t`. The shader blit_fractional.frag evaluates the same formula.
[[nodiscard]] constexpr float fractionalBlitTexel(float t, float pixelsPerTexel) noexcept {
    const float r      = std::max(pixelsPerTexel, 1.0f);
    const float region = 0.5f - 0.5f / r;  // half the span of a texel no output footprint crosses
    // floor(t), written out so the function stays constexpr.
    const float truncated = static_cast<float>(static_cast<long long>(t));
    const float whole     = truncated > t ? truncated - 1.0f : truncated;
    const float cd        = (t - whole) - 0.5f;  // the pixel center's offset from its texel's center
    const float f         = (cd - std::clamp(cd, -region, region)) * r + 0.5f;
    return whole + f;
}

// The blit, on the CPU: `composed` (the compose grid's pixels, composedSize) drawn into an `output`-sized image
// under `mode`, `aspect` and `sampling` — the rect as the renderer computes it, opaque black bars, and nearest,
// the area-exact fetch, or plain bilinear per pixel, each channel rounded half up to 8 bits. The oracle a
// device case compares Renderer::captureOutput against.
[[nodiscard]] inline std::vector<Rgba8> blitToOutput(std::span<const Rgba8> composed, PixelSize composedSize,
                                                     PixelSize viewport, PixelSize output, ScaleMode mode,
                                                     PixelAspect aspect, SamplingMode sampling) {
    std::vector<Rgba8> image(static_cast<std::size_t>(std::max(0, output.width)) *
                                 static_cast<std::size_t>(std::max(0, output.height)),
                             Rgba8{.r = 0, .g = 0, .b = 0, .a = 255});
    if (composedSize.width <= 0 || composedSize.height <= 0 ||
        composed.size() < static_cast<std::size_t>(composedSize.width) *
                              static_cast<std::size_t>(composedSize.height)) {
        return image;
    }
    const IntRect dest = mode == ScaleMode::Integer ? integerScaleToFitRect(output, composedSize)
                                                    : fractionalScaleToFitRect(output, viewport, aspect);
    if (dest.width <= 0 || dest.height <= 0) return image;

    const float pixelsPerTexelX = static_cast<float>(dest.width) / static_cast<float>(composedSize.width);
    const float pixelsPerTexelY = static_cast<float>(dest.height) / static_cast<float>(composedSize.height);
    const float texelsPerPixelX = 1.0f / pixelsPerTexelX;
    const float texelsPerPixelY = 1.0f / pixelsPerTexelY;

    const auto texel = [&](int x, int y) -> const Rgba8& {
        x = std::clamp(x, 0, composedSize.width - 1);
        y = std::clamp(y, 0, composedSize.height - 1);
        return composed[static_cast<std::size_t>(y) * static_cast<std::size_t>(composedSize.width) +
                        static_cast<std::size_t>(x)];
    };
    const auto round8 = [](float v) {
        return static_cast<std::uint8_t>(std::clamp(std::floor(v + 0.5f), 0.0f, 255.0f));
    };
    // A bilinear fetch at (tx, ty) in texels, texel centers at the half-integers, clamped to the edge.
    const auto bilinear = [&](float tx, float ty) {
        const float sx = tx - 0.5f;
        const float sy = ty - 0.5f;
        const float fx = std::floor(sx);
        const float fy = std::floor(sy);
        const float wx = sx - fx;
        const float wy = sy - fy;
        const int   x0 = static_cast<int>(fx);
        const int   y0 = static_cast<int>(fy);
        const Rgba8& c00 = texel(x0, y0);
        const Rgba8& c10 = texel(x0 + 1, y0);
        const Rgba8& c01 = texel(x0, y0 + 1);
        const Rgba8& c11 = texel(x0 + 1, y0 + 1);
        const auto mix = [&](std::uint8_t a, std::uint8_t b, std::uint8_t c, std::uint8_t d) {
            const float top    = static_cast<float>(a) + (static_cast<float>(b) - static_cast<float>(a)) * wx;
            const float bottom = static_cast<float>(c) + (static_cast<float>(d) - static_cast<float>(c)) * wx;
            return round8(top + (bottom - top) * wy);
        };
        return Rgba8{.r = mix(c00.r, c10.r, c01.r, c11.r),
                     .g = mix(c00.g, c10.g, c01.g, c11.g),
                     .b = mix(c00.b, c10.b, c01.b, c11.b),
                     .a = mix(c00.a, c10.a, c01.a, c11.a)};
    };

    const int x0 = std::max(0, dest.x);
    const int y0 = std::max(0, dest.y);
    const int x1 = std::min(output.width, dest.x + dest.width);
    const int y1 = std::min(output.height, dest.y + dest.height);
    for (int py = y0; py < y1; ++py) {
        // The output pixel's center, in compose texels.
        const float ty = (static_cast<float>(py) + 0.5f - static_cast<float>(dest.y)) * texelsPerPixelY;
        for (int px = x0; px < x1; ++px) {
            const float tx = (static_cast<float>(px) + 0.5f - static_cast<float>(dest.x)) * texelsPerPixelX;
            Rgba8 out{};
            if (sampling == SamplingMode::Bilinear) {
                out = bilinear(tx, ty);
            } else if (mode == ScaleMode::Fractional) {
                out = bilinear(fractionalBlitTexel(tx, pixelsPerTexelX), fractionalBlitTexel(ty, pixelsPerTexelY));
            } else {
                out = texel(static_cast<int>(std::floor(tx)), static_cast<int>(std::floor(ty)));
            }
            image[static_cast<std::size_t>(py) * static_cast<std::size_t>(output.width) +
                  static_cast<std::size_t>(px)] = out;
        }
    }
    return image;
}

}  // namespace retropp::detail
