#pragma once

#include <algorithm>
#include <cstdint>

#include "retropp/output.h"  // PixelAspect

namespace retropp {

// A size in physical pixels. Used for the window's drawable surface and the internal
// viewport. Identity is the named fields — never a positional pair.
struct PixelSize {
    int width = 0;
    int height = 0;

    [[nodiscard]] constexpr bool operator==(const PixelSize&) const noexcept = default;
};

// An axis-aligned integer rectangle in pixels (origin top-left). The blit's destination
// region within the swapchain is one of these.
struct IntRect {
    int x = 0;
    int y = 0;
    int width = 0;
    int height = 0;

    [[nodiscard]] constexpr bool operator==(const IntRect&) const noexcept = default;
};

// An integer 2-D POSITION in pixels (origin top-left) — the int companion to PixelSize's
// dimensions. A pointer's cursor lives in these (viewport pixels); windowToViewport below
// takes a window-space one. Identity is the named fields — never a positional pair.
struct Vec2i {
    int x = 0;
    int y = 0;

    [[nodiscard]] constexpr bool operator==(const Vec2i&) const noexcept = default;
};

// Float vectors — the C++ image of HLSL float2/float3/float4. A custom post-process shader declares its
// own cbuffer in those HLSL types; the build reflects the cbuffer and surfaces each field on
// ScreenSpaceEffect with the matching type below (float→float, float2→Vec2, …), so the game sets the
// shader's own vector params inline. Plain layout-compatible PODs (tightly packed floats, no padding) so
// the generated packer can memcpy them straight into the cbuffer.
struct Vec2 {
    float x = 0.0f;
    float y = 0.0f;

    [[nodiscard]] constexpr bool operator==(const Vec2&) const noexcept = default;
};

struct Vec3 {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;

    [[nodiscard]] constexpr bool operator==(const Vec3&) const noexcept = default;
};

struct Vec4 {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
    float w = 0.0f;

    [[nodiscard]] constexpr bool operator==(const Vec4&) const noexcept = default;
};

// The pixel dimensions of ONE asset — the unit a sprite draws (Sprite::size) AND the unit the
// atlas slicer carves a loaded image into (sliceLayout / loadAtlas). It lives here in
// geometry.h (foundational, beside PixelSize) so both the draw-state layer and the asset-ingestion
// layer depend on it without image.h ever including draw_state.h. Identity is the named fields.
//
// Console asset sizes are named presets — static members of the type (AssetDimensions::GameBoy8x8,
// …), the self-type-constant idiom (declared in-class, defined inline constexpr just below) — the
// same pattern as ViewportResolution / TimingProfile. An asset size IS a {width, height} tuple,
// so a preset and a raw value are interchangeable. The preset names carry their dimensions
// (GameBoy8x16, not "GameBoyTall") so the value is legible at the call site. Not an exhaustive
// registry; the platform generalizes beyond the Game Boy, so an arbitrary AssetDimensions{w,h} covers
// anything not named.
struct AssetDimensions {
    int width  = 8;
    int height = 8;
    [[nodiscard]] constexpr bool operator==(const AssetDimensions&) const noexcept = default;

    static const AssetDimensions GameBoy8x8;        // default when nothing is specified
    static const AssetDimensions GameBoy8x16;
    static const AssetDimensions GameBoyColor8x8;
    static const AssetDimensions GameBoyColor8x16;
    static const AssetDimensions GameBoyAdvance8x8; // GBA base; OBJ range 8×8…64×64
    static const AssetDimensions Nes8x8;
    static const AssetDimensions Nes8x16;
    static const AssetDimensions MasterSystem8x8;
    static const AssetDimensions MasterSystem8x16;
    static const AssetDimensions Snes8x8;
    static const AssetDimensions Snes16x16;
    static const AssetDimensions Snes32x32;
    static const AssetDimensions Snes64x64;
    static const AssetDimensions Genesis32x32;      // max single sprite; MD composes 8px cells
};

inline constexpr AssetDimensions AssetDimensions::GameBoy8x8{8, 8};
inline constexpr AssetDimensions AssetDimensions::GameBoy8x16{8, 16};
inline constexpr AssetDimensions AssetDimensions::GameBoyColor8x8{8, 8};
inline constexpr AssetDimensions AssetDimensions::GameBoyColor8x16{8, 16};
inline constexpr AssetDimensions AssetDimensions::GameBoyAdvance8x8{8, 8};
inline constexpr AssetDimensions AssetDimensions::Nes8x8{8, 8};
inline constexpr AssetDimensions AssetDimensions::Nes8x16{8, 16};
inline constexpr AssetDimensions AssetDimensions::MasterSystem8x8{8, 8};
inline constexpr AssetDimensions AssetDimensions::MasterSystem8x16{8, 16};
inline constexpr AssetDimensions AssetDimensions::Snes8x8{8, 8};
inline constexpr AssetDimensions AssetDimensions::Snes16x16{16, 16};
inline constexpr AssetDimensions AssetDimensions::Snes32x32{32, 32};
inline constexpr AssetDimensions AssetDimensions::Snes64x64{64, 64};
inline constexpr AssetDimensions AssetDimensions::Genesis32x32{32, 32};

// Largest integer multiple of `viewport` that fits within `drawable`, centered (the negative-margin case
// below) — placePicture below moves the rect to where the placement puts it. This is
// ScaleMode::Integer's fill, the desktop's default; fractionalScaleToFitRect below is ScaleMode::Fractional's.
//
// Clamps the scale to a minimum of 1×: if the window is smaller than the viewport the
// content is shown at 1× and the centered rect's origin goes negative (it overflows the
// window) rather than collapsing to nothing. Degenerate (non-positive) sizes yield an
// empty rect.
[[nodiscard]] constexpr IntRect integerScaleToFitRect(PixelSize drawable,
                                                      PixelSize viewport) noexcept {
    if (drawable.width <= 0 || drawable.height <= 0 ||
        viewport.width <= 0 || viewport.height <= 0) {
        return IntRect{};
    }
    const int scale = std::max(1, std::min(drawable.width / viewport.width,
                                           drawable.height / viewport.height));
    const int width = viewport.width * scale;
    const int height = viewport.height * scale;
    return IntRect{(drawable.width - width) / 2, (drawable.height - height) / 2,
                   width, height};
}

// The compose scale for a window drawable under ScaleMode::Integer: the integer-scale-to-fit factor
// (composing at exactly the drawn-region size, so the blit is a 1:1 centering copy — fill parity with the
// faithful path), clamped to [1, maxScale]. The offscreen targets are sized at viewport × this. Above maxScale the blit
// integer-upscales the remainder as usual. Pure / constexpr so the clamp is unit-testable without a
// window; degenerate sizes yield 1. Mirrors integerScaleToFitRect's scale exactly (fit.width / viewport.width).
// ScaleMode::Fractional's compose scale is composeScaleForRect below.
[[nodiscard]] constexpr int composeScaleToFit(PixelSize drawable, PixelSize viewport,
                                              int maxScale) noexcept {
    if (viewport.width <= 0) return 1;
    const IntRect fit = integerScaleToFitRect(drawable, viewport);
    return std::clamp(fit.width / viewport.width, 1, std::max(1, maxScale));
}

// The largest picture of `viewport` that fits within `drawable` at any scale, whole or not, each viewport
// pixel `aspect.width : aspect.height` on the display; centered — placePicture below moves the rect to where the
// placement puts it. The axis the
// drawable binds fills it exactly; the other is the shape's length rounded to whole output pixels, half up, so
// the picture's edge lands on a pixel boundary and the scale on each axis is the rect's size over the
// viewport's — within half a pixel over the whole picture of the ideal ratio. A drawable smaller than the
// viewport yields a smaller picture. At a drawable that is a whole multiple of the viewport, with a square
// aspect, the result is integerScaleToFitRect's exactly. A non-positive size or aspect member yields an empty
// rect. Pure / constexpr, whole-number arithmetic throughout (64-bit: a PAL ratio × a drawable × a viewport).
[[nodiscard]] constexpr IntRect fractionalScaleToFitRect(PixelSize drawable, PixelSize viewport,
                                                         PixelAspect aspect) noexcept {
    if (drawable.width <= 0 || drawable.height <= 0 ||
        viewport.width <= 0 || viewport.height <= 0 ||
        aspect.width <= 0 || aspect.height <= 0) {
        return IntRect{};
    }
    // n / d rounded to the nearest whole number, a half rounding up (n and d positive).
    const auto roundHalfUp = [](long long n, long long d) { return (2 * n + d) / (2 * d); };
    const long long dw = drawable.width;
    const long long dh = drawable.height;
    const long long vw = viewport.width;
    const long long vh = viewport.height;
    const long long aw = aspect.width;
    const long long ah = aspect.height;
    long long width  = dw;
    long long height = dh;
    if (dh * vw * aw <= dw * vh * ah) {
        width = roundHalfUp(dh * vw * aw, vh * ah);  // height-bound: the height fills the drawable
    } else {
        height = roundHalfUp(dw * vh * ah, vw * aw);  // width-bound: the width fills the drawable
    }
    return IntRect{static_cast<int>((dw - width) / 2), static_cast<int>((dh - height) / 2),
                   static_cast<int>(width), static_cast<int>(height)};
}

// The compose scale for a picture drawn into `rect`: the smaller of the two axes' whole scales (the rect over
// the viewport, floored), clamped to [1, maxScale]. Composing at this grid makes the blit an upscale on both
// axes — by one whole number at a square aspect at a whole-multiple drawable, by a fraction otherwise — which
// is what keeps every viewport cell a solid block through the fractional blit. Equals composeScaleToFit at a
// square aspect for every landscape viewport. Pure / constexpr; a degenerate rect or viewport yields 1.
[[nodiscard]] constexpr int composeScaleForRect(IntRect rect, PixelSize viewport, int maxScale) noexcept {
    if (viewport.width <= 0 || viewport.height <= 0 || rect.width <= 0 || rect.height <= 0) return 1;
    return std::clamp(std::min(rect.width / viewport.width, rect.height / viewport.height), 1,
                      std::max(1, maxScale));
}

// The integer window scale to actually use, given a desired `target` multiple and the `usable`
// display area the window must fit inside (both in the SAME units — logical points, since window
// sizing and SDL_GetDisplayUsableBounds are both logical). The window is opened/resized to
// `viewport * scale`; this clamps that scale DOWN so the window never exceeds the usable display
// in either dimension:
//
//   • `target` if viewport*target fits the usable area in both width and height;
//   • otherwise the largest k in [1, target] whose viewport*k fits — the "nearest ratio";
//   • a floor of 1× even when the viewport is larger than the display (the window opens at the OS
//     max / the content letterboxes — never zero).
//
// Pure / constexpr so the clamp is unit-testable without a window. The default target (4×) and the
// huge-viewport guard both flow through here. Degenerate (non-positive) sizes yield max(1, target).
[[nodiscard]] constexpr int fitWindowScale(PixelSize viewport, PixelSize usable,
                                           int target) noexcept {
    const int want = std::max(1, target);
    if (viewport.width <= 0 || viewport.height <= 0 ||
        usable.width <= 0 || usable.height <= 0) {
        return want;  // nothing meaningful to clamp against
    }
    const int maxFitW = usable.width / viewport.width;
    const int maxFitH = usable.height / viewport.height;
    const int maxFit  = std::max(1, std::min(maxFitW, maxFitH));
    return std::min(want, maxFit);
}

// The result of mapping a window-space pixel into the internal viewport: the viewport pixel
// plus whether the source pixel landed inside the picture (false when it fell outside the picture).
// `pos` is clamped into [0, viewport) on both axes even when `inside` is false by windowToViewport,
// so a consumer can always read a usable coordinate; windowToCanvas leaves it where it is.
struct ViewportHit {
    Vec2i pos{};
    bool  inside = false;

    [[nodiscard]] constexpr bool operator==(const ViewportHit&) const noexcept = default;
};

// Invert the blit transform: map a pixel in WINDOW/drawable space (e.g. the OS mouse position, already in the
// same physical-pixel space as `blitRect`) back into VIEWPORT space. `blitRect` is the destination the renderer
// draws the viewport into — the rect it publishes through output_rect.h, whole multiples or a fractional fit —
// so the scale on each axis is the rect's size over the viewport's, and the two may differ. The map subtracts
// the rect's origin and divides each axis by its own scale in whole numbers (localX × viewport.width /
// blitRect.width, floored), so an integer rect maps exactly as a division by its whole scale does; it flags
// off-content when the pixel is outside `blitRect`. Pure / constexpr so the pointer→viewport mapping is
// unit-testable with no window. Degenerate inputs (non-positive viewport / empty blit rect) yield a false hit
// at the origin.
[[nodiscard]] constexpr ViewportHit windowToViewport(Vec2i windowPx, IntRect blitRect,
                                                     PixelSize viewport) noexcept {
    if (viewport.width <= 0 || viewport.height <= 0 ||
        blitRect.width <= 0 || blitRect.height <= 0) {
        return ViewportHit{};
    }
    const int localX = windowPx.x - blitRect.x;
    const int localY = windowPx.y - blitRect.y;
    const bool inside = localX >= 0 && localY >= 0 &&
                        localX < blitRect.width && localY < blitRect.height;
    // Integer division truncates toward zero; for inside pixels localX/Y are non-negative so this is
    // a floor. The clamp keeps the reported coordinate valid even for an off-content pixel.
    const int vx = std::clamp(static_cast<int>(static_cast<long long>(localX) * viewport.width / blitRect.width),
                              0, viewport.width - 1);
    const int vy = std::clamp(static_cast<int>(static_cast<long long>(localY) * viewport.height / blitRect.height),
                              0, viewport.height - 1);
    return ViewportHit{Vec2i{vx, vy}, inside};
}

// Where the picture's rect lands in the output. The fill (ScaleMode) decides the rect's size; this decides its
// place, and never changes the size.
//
//   Auto       — centered when the output is wider than tall; otherwise at the top, centered across. The default.
//   Center     — centered on both axes, whatever the output's shape.
//   Top        — at the top, centered across, whatever the output's shape.
//   at(origin) — the picture's top-left corner at these output pixels, relative to the output area's corner (the
//                drawable's corner on the desktop, the safe area's on Android). A picture placed partly off the
//                output draws where it says, and the part off the output is not drawn.
//
// Identity is the named constant or at(…) — the self-type-constant idiom; `kind` and `origin` are its fields, and
// `origin` is read only by the exact form.
struct PicturePlacement {
    enum class Kind : std::uint8_t { Auto, Center, Top, Exact };

    Kind  kind = Kind::Auto;
    Vec2i origin{};

    [[nodiscard]] constexpr bool operator==(const PicturePlacement&) const noexcept = default;

    static const PicturePlacement Auto;
    static const PicturePlacement Center;
    static const PicturePlacement Top;

    // The picture's top-left corner at `origin`, in output pixels from the output area's corner.
    [[nodiscard]] static constexpr PicturePlacement at(Vec2i origin) noexcept {
        return PicturePlacement{.kind = Kind::Exact, .origin = origin};
    }
};

inline constexpr PicturePlacement PicturePlacement::Auto{.kind = PicturePlacement::Kind::Auto};
inline constexpr PicturePlacement PicturePlacement::Center{.kind = PicturePlacement::Kind::Center};
inline constexpr PicturePlacement PicturePlacement::Top{.kind = PicturePlacement::Kind::Top};

// The rect a picture of `picture` pixels takes in an output of `output` pixels under `placement`, in output pixels
// from the output's corner. Center is the fit helpers' own centering, ((output − picture) / 2) on each axis; Top
// takes y = 0 and centers across; Auto is Center when output.width > output.height and Top otherwise, so a square
// output takes the top; the exact form is its origin as given. The size is `picture` under every placement. A
// picture larger than the output gets a negative origin under Center, as the fit helpers give it. Pure / constexpr.
[[nodiscard]] constexpr IntRect placePicture(PixelSize output, PixelSize picture,
                                             PicturePlacement placement) noexcept {
    const int centerX = (output.width - picture.width) / 2;
    const int centerY = (output.height - picture.height) / 2;
    switch (placement.kind) {
        case PicturePlacement::Kind::Exact:
            return IntRect{placement.origin.x, placement.origin.y, picture.width, picture.height};
        case PicturePlacement::Kind::Top:
            return IntRect{centerX, 0, picture.width, picture.height};
        case PicturePlacement::Kind::Center:
            return IntRect{centerX, centerY, picture.width, picture.height};
        case PicturePlacement::Kind::Auto:
            break;
    }
    return IntRect{centerX, output.width > output.height ? centerY : 0, picture.width, picture.height};
}

namespace detail {
// a / b rounded toward negative infinity and toward positive infinity, b positive — C++'s `/` rounds toward zero,
// which is the wrong side of zero for a negative quotient.
[[nodiscard]] constexpr long long floorDiv(long long a, long long b) noexcept {
    return a / b - ((a % b != 0 && a < 0) ? 1 : 0);
}
[[nodiscard]] constexpr long long ceilDiv(long long a, long long b) noexcept {
    return a / b + ((a % b != 0 && a > 0) ? 1 : 0);
}
}  // namespace detail

// The rect of an output of `output` pixels (its origin at 0) in viewport pixels, given the rect the picture takes
// in that output and the `viewport` the picture holds — the canvas (output.h: Canvas::Output) the frame composes
// into, with the picture at {0, 0, viewport.width, viewport.height} inside it. Each axis maps by its own scale
// (picture.width / viewport.width, picture.height / viewport.height); the near side is floored and the far side
// ceiled, so the canvas covers every output pixel and its first and last column or row may lie partly off the
// output — under ScaleMode::Fractional by a fraction of a viewport pixel, under ScaleMode::Integer by the output
// pixels the whole scale leaves over. Worked: a 640×272 output with a 160×144 picture at 1× at (240, 64) is
// {−240, −64, 640, 272}; a 640×320 output with the picture drawn 356×320 at (142, 0) is {−64, 0, 288, 144}. A
// non-positive size yields {0, 0, viewport.width, viewport.height}. Pure / constexpr, whole-number arithmetic
// throughout (64-bit).
[[nodiscard]] constexpr IntRect canvasBoundsOf(PixelSize output, IntRect picture, PixelSize viewport) noexcept {
    if (output.width <= 0 || output.height <= 0 || picture.width <= 0 || picture.height <= 0 ||
        viewport.width <= 0 || viewport.height <= 0) {
        return IntRect{0, 0, viewport.width, viewport.height};
    }
    const long long vw = viewport.width;
    const long long vh = viewport.height;
    const long long left   = detail::floorDiv(-static_cast<long long>(picture.x) * vw, picture.width);
    const long long top    = detail::floorDiv(-static_cast<long long>(picture.y) * vh, picture.height);
    const long long right  = detail::ceilDiv((static_cast<long long>(output.width) - picture.x) * vw, picture.width);
    const long long bottom = detail::ceilDiv((static_cast<long long>(output.height) - picture.y) * vh, picture.height);
    return IntRect{static_cast<int>(left), static_cast<int>(top), static_cast<int>(right - left),
                   static_cast<int>(bottom - top)};
}

// Invert the blit transform as windowToViewport does, with no clamp: `pos` is the canvas position of the window
// pixel — the viewport pixel it lands on with the viewport extended past the picture, negative left of or above
// the picture and past the viewport's size right of or below it — and `inside` is whether the pixel lies in
// `blitRect` (over the picture). The division floors on both sides of the picture's edge (window pixel −1 at a
// scale of 2 is canvas pixel −1, not 0), so the map is the exact inverse of the blit everywhere; a pixel inside
// `blitRect` maps exactly as windowToViewport maps it. Degenerate inputs (non-positive viewport / empty blit rect)
// yield a false hit at the origin. Pure / constexpr.
[[nodiscard]] constexpr ViewportHit windowToCanvas(Vec2i windowPx, IntRect blitRect, PixelSize viewport) noexcept {
    if (viewport.width <= 0 || viewport.height <= 0 || blitRect.width <= 0 || blitRect.height <= 0) {
        return ViewportHit{};
    }
    const long long localX = static_cast<long long>(windowPx.x) - blitRect.x;
    const long long localY = static_cast<long long>(windowPx.y) - blitRect.y;
    const bool inside = localX >= 0 && localY >= 0 && localX < blitRect.width && localY < blitRect.height;
    return ViewportHit{Vec2i{static_cast<int>(detail::floorDiv(localX * viewport.width, blitRect.width)),
                             static_cast<int>(detail::floorDiv(localY * viewport.height, blitRect.height))},
                       inside};
}

}  // namespace retropp
