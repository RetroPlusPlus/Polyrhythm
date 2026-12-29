#pragma once

namespace retropp {

// How the internal viewport is sampled when it is blitted onto the window.
//
//   Nearest  — crisp pixels. Under ScaleMode::Integer, point sampling: every viewport pixel a square block of
//              whole output pixels. Under ScaleMode::Fractional, the area-exact blit: every viewport pixel a
//              solid block, and the one output pixel on each block edge carries the two pixels it covers in
//              proportion. The default.
//   Bilinear — linear filtering: a softer picture. Under Fractional, the plain bilinear blit of the composed
//              image, where Nearest is the area-exact one.
//
// Identity is the named enumerator — never a raw filter constant at the call site. Richer post-process
// filtering (CRT and friends) is a separate post-process stage, not a sampler mode, and attaches in the
// post-process chain — it is deliberately NOT a SamplingMode here.
enum class SamplingMode {
    Nearest,   // crisp — the default
    Bilinear,  // softened
};

// How the composed viewport fills the window. The picture keeps its shape under both; what differs is the
// scale it is drawn at and what is left over as bars.
//
//   Integer    — the largest whole multiple of the viewport that fits, centered, the leftover as bars. Every
//                viewport pixel is a square block of whole output pixels. The default on the desktop.
//   Fractional — the largest scale that fits, whole or not, with the pixel aspect applied, centered, the bars
//                what the window's shape leaves. Each viewport pixel is a solid block and the one output pixel
//                on each block edge carries the two pixels in proportion to its coverage, so a scrolling edge
//                moves without shimmer. A window smaller than the viewport shows the picture shrunk. The
//                default on Android.
//
// Identity is the named enumerator. Lives here beside SamplingMode so the SDL-free config layer carries it.
enum class ScaleMode {
    Integer,     // whole multiples — the default on the desktop
    Fractional,  // the largest scale that fits, the pixel aspect applied — the default on Android
};

// What the frame covers.
//
//   Picture — the frame is the picture: the viewport composed and drawn into its place in the output, the rest of
//             the output black. The default.
//   Output  — the frame reaches the output's edges: the canvas is the output in the picture's pixels, the picture
//             at the origin. The frame is the picture; the room beside it holds the virtual controls
//             (virtual_controls.h), drawn in the same pixels over the picture or beside it, and the rest of the
//             canvas is black. Renderer::canvasBounds() is the canvas's rect in viewport pixels; PicturePlacement
//             (geometry.h) places the picture in the output.
//
// Identity is the named enumerator.
enum class Canvas {
    Picture,  // the frame is the picture — the default
    Output,   // the frame reaches the output's edges
};

// The shape of one viewport pixel on the display, as the ratio of its width to its height. {1, 1} is a square
// pixel. A console that drew to a television set its pixels wider or narrower than square — a 256-pixel NTSC
// line fills the width of about 293 square pixels — and the preset named for the console carries that ratio.
// Honored under ScaleMode::Fractional, where the horizontal and vertical scales are free to differ; under
// Integer both scales are the one whole number. A ratio IS a {width, height} pair, so a preset and a raw pair
// are interchangeable: PixelAspect::Snes or PixelAspect{8, 7}.
//
// Each preset is the display standard's square-pixel sampling rate over twice the console's dot clock — twice
// because a console draws one line where the standard counts two — reduced to whole numbers. The 256-pixel
// NTSC consoles (NES, Super NES, Master System) share one dot clock, so their pixel is 8:7; the Genesis's
// 320-pixel line gives 32:35; the PAL machines' pixels are taller still.
struct PixelAspect {
    int width  = 1;
    int height = 1;

    [[nodiscard]] constexpr bool operator==(const PixelAspect&) const noexcept = default;

    static const PixelAspect Square;           // {1, 1}
    static const PixelAspect GameBoy;          // LCD, square
    static const PixelAspect GameBoyColor;
    static const PixelAspect GameBoyAdvance;
    static const PixelAspect Nes;              // 8:7, NTSC
    static const PixelAspect NesPal;
    static const PixelAspect Snes;             // 8:7, NTSC
    static const PixelAspect SnesPal;
    static const PixelAspect MasterSystem;     // 8:7, NTSC
    static const PixelAspect MasterSystemPal;
    static const PixelAspect Genesis;          // 32:35, NTSC — the 320-pixel line
    static const PixelAspect GenesisPal;
};

inline constexpr PixelAspect PixelAspect::Square{1, 1};
inline constexpr PixelAspect PixelAspect::GameBoy{1, 1};
inline constexpr PixelAspect PixelAspect::GameBoyColor{1, 1};
inline constexpr PixelAspect PixelAspect::GameBoyAdvance{1, 1};
inline constexpr PixelAspect PixelAspect::Nes{8, 7};
inline constexpr PixelAspect PixelAspect::NesPal{2950000, 2128137};
inline constexpr PixelAspect PixelAspect::Snes{8, 7};
inline constexpr PixelAspect PixelAspect::SnesPal{2950000, 2128137};
inline constexpr PixelAspect PixelAspect::MasterSystem{8, 7};
inline constexpr PixelAspect PixelAspect::MasterSystemPal{2950000, 2128137};
inline constexpr PixelAspect PixelAspect::Genesis{32, 35};
inline constexpr PixelAspect PixelAspect::GenesisPal{2360000, 2128137};

// The grid the analytic render paths (transformed tiles, effect regions, the sampling effects) evaluate
// their spatial math on when the compositor runs above viewport resolution (sub-pixel interpolated
// placement composites onto a finer grid). Evaluation granularity is separate from placement granularity:
// placement stays sub-pixel for steady motion regardless of this choice; this chooses only where the
// geometry is sampled.
//
//   Viewport — evaluate on the viewport grid: the image is pixel-identical to the viewport-resolution
//              rasterization, nearest-upscaled (crisp, square pixels). The default. A mathematical no-op
//              when the compositor runs at viewport resolution.
//   Output   — evaluate on the output grid: the geometry is sampled per output pixel, so edges and
//              displacement resolve smoothly at the higher resolution (softer under upscale).
//
// Identity is the named enumerator — never a raw flag at the call site. Lives here beside SamplingMode so
// the SDL-free config layer (EngineConfig) can carry it without reaching into the GPU renderer header.
enum class EvaluationGrid {
    Viewport,  // crisp default — evaluate on the viewport grid
    Output,    // evaluate on the output grid — smooth
};

}  // namespace retropp
