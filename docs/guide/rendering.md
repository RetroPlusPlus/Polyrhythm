# Rondo — the renderer

**Rondo** is the platform's renderer. The `Renderer` object: the internal viewport it draws into, how that viewport is scaled onto the window — at whole multiples or at the largest scale that fits, with the console's pixel aspect — the once-per-frame submission entry point, the amortized atlas/palette uploads, and how shaders reach the GPU. The *content* model a frame carries (layers, tiles, sprites, color) is [draw-state.md](draw-state.md) + [tiles-and-color.md](tiles-and-color.md); this page is the object and the output path.

```cpp
#include "retropp/renderer.h"       // Renderer
#include "retropp/viewport.h"       // ViewportResolution
#include "retropp/geometry.h"       // PixelSize, IntRect, integerScaleToFitRect, fractionalScaleToFitRect, fitWindowScale,
                                    // PicturePlacement, placePicture, canvasBoundsOf
#include "retropp/output.h"         // SamplingMode, ScaleMode, PixelAspect, Canvas
#include "retropp/output_rect.h"    // outputRect — the rect the renderer drew the viewport into
```

## Contents

- [The model](#the-model)
- [The internal viewport: `ViewportResolution`](#the-internal-viewport-viewportresolution)
- [Filling the window: `ScaleMode`](#filling-the-window-scalemode)
- [The canvas](#the-canvas)
- [Pixel aspect: `PixelAspect`](#pixel-aspect-pixelaspect)
- [Sampling: `SamplingMode`](#sampling-samplingmode)
- [Evaluation grid: `EvaluationGrid`](#evaluation-grid-evaluationgrid)
- [Per-frame submission: `renderFrame`](#per-frame-submission-renderframe)
- [Offscreen capture: `captureViewport` / `captureOutput`](#offscreen-capture-captureviewport--captureoutput)
- [Post-process effects: `postEffects`](#post-process-effects-posteffects)
  - [Built-in effect library](#built-in-effect-library)
- [Custom shader stages: register a shader by path](#custom-shader-stages-register-a-shader-by-path)
  - [Emission: a custom stage's own glow](#emission-a-custom-stages-own-glow)
  - [History: a custom stage's previous frame](#history-a-custom-stages-previous-frame)
- [Amortized resources: `uploadAtlas` / `uploadPalette`](#amortized-resources-uploadatlas--uploadpalette)
- [Render statistics: `renderStats`](#render-statistics-renderstats)
- [Layer-key collision policy](#layer-key-collision-policy)
- [How shaders reach the GPU](#how-shaders-reach-the-gpu)
- [Where to change things](#where-to-change-things)

## The model

The renderer draws every frame into an **offscreen internal viewport** at its internal resolution (160×144 by default), then **draws it into the window where the placement puts it**, the leftover bars — or, with the canvas reaching the output ([The canvas](#the-canvas)), the whole window drawn in the picture's pixels — at the largest whole multiple that fits by default on the desktop (`ScaleMode::Integer`), or at the largest scale that fits, whole or not, with the console's pixel aspect (`ScaleMode::Fractional`, the default on Android). Game content is authored once at the small native resolution; the renderer fills whatever window it's given. This two-stage path (render small → fill window) is what keeps every viewport pixel a solid block at any window size. The presentation *size* — how big that window is — is the window-scale concern owned by the platform (`EngineConfig::enhancements.windowScale` + `window().size()`, see [platform-and-windowing.md](platform-and-windowing.md)); the renderer's output knobs are the **fill**, the **pixel aspect**, the **placement**, the **canvas** and the **sampling** (nearest/bilinear), below. Post-process display filters (CRT and friends) are a later stage (planned — see the Coverage table in the [guide index](README.md)).

The renderer is constructed from a live device + window (handed out by `SdlPlatform`) — drawing is
the renderer's job, the platform owns the window/device/input.

```cpp
class Renderer {
public:
    // Settable defaults — EngineConfig::setActive() seeds each from the host config so a bare
    // Renderer{device, window} inherits them (see platform-and-windowing.md).
    static inline ViewportResolution defaultViewport      = ViewportResolution::GameBoyColor;  // 160×144
    static inline SamplingMode       defaultSamplingMode  = SamplingMode::Nearest;             // crisp
    static inline ScaleMode          defaultScaleMode     = ScaleMode::Integer;                // whole multiples; on Android Fractional
    static inline PixelAspect        defaultPixelAspect   = PixelAspect::Square;               // square pixels
    static inline Canvas             defaultCanvas        = Canvas::Picture;                   // the frame is the picture
    static inline PicturePlacement   defaultPicturePlacement = PicturePlacement::Auto;         // centered wide, at the top tall
    static inline bool               defaultInterpolation = true;                              // smooth motion
    static inline EvaluationGrid     defaultEvaluationGrid = EvaluationGrid::Viewport;          // crisp analytic paths

    Renderer(SDL_GPUDevice* device, SDL_Window* window,
             ViewportResolution viewport = defaultViewport);   // window == nullptr → compose-only

    // Amortized indexed-atlas + palette uploads (see "Amortized resources" below).
    AtlasManifest uploadAtlas(const std::uint8_t* indices, int width, int height,
                              TransparentIndices transparent = TransparentIndices::None);
                              // also uint16_t / uint32_t overloads, and assetSize/kind carve
                              // overloads declaring the sheet's grid (tiles-and-color.md)
    AtlasManifest uploadAtlas(const LoadedImage&);             // always throws — load PNGs via loadAtlas()
    PaletteId uploadPalette(std::span<const Rgba8>  colors);   // 8-bit source, widened ×257 into the store
    PaletteId uploadPalette(std::span<const Rgba16> colors);   // 16-bit color source, written direct
    void updatePalette(PaletteId id, std::span<const Rgba8> colors);   // the same handle, new colors (also Rgba16)
    void releaseAtlas(AtlasId id);                             // the sheet's room reclaimed, its handle retired
    void releasePalette(PaletteId id);                         // the palette's entries free for the next that fits
    // PNG loading + slicing (loadAtlas / loadAtlasFromMemory / loadPaletteImage / loadImage) lives in
    // images-and-transparency.md and tiles-and-color.md.

    // Bake a cubic / arbitrary curved boundary into an SDF mask a Region samples (see draw-state.md).
    CurveMaskId bakeCurveMask(const Curve& boundary, float padding = 8.0f, int maxResolution = 256);
    ShapePoints bakeCurveRegion(const Curve& boundary, float radius = 0.0f, Transform t = {},
                                float padding = 8.0f, int maxResolution = 256);

    PostProcessStageId registerPostProcessStage(LiteralPath shaderPath);         // custom shader, by .hlsl path (string literal)
    PostProcessStageId registerPostProcessStage(const ShaderVariants& fragment); // lower-level seam the path form resolves to

    void renderFrame(const FrameDrawState& frame);   // composite + present; auto-interpolates (default)

    std::vector<Rgba8> captureViewport(const FrameDrawState& frame);                   // compose offscreen, download pixels (scale 1)
    std::vector<Rgba8> captureViewport(const FrameDrawState& frame, int composeScale); // same, at an explicit compose scale
    std::vector<Rgba8> captureOutput(const FrameDrawState& frame, PixelSize output);   // what a window this size shows

    void setLayerCollisionPolicy(LayerKeyCollisionPolicy) noexcept;
    LayerKeyCollisionPolicy layerCollisionPolicy() const noexcept;

    void automaticInterpolation(bool enabled) noexcept;          // automatic per-object easing; default on
    bool automaticInterpolation() const noexcept;

    void           evaluationGrid(EvaluationGrid) noexcept;   // analytic-path grid: Viewport / Output
    EvaluationGrid evaluationGrid() const noexcept;

    void         samplingMode(SamplingMode) noexcept;   // blit sampler: Nearest / Bilinear
    SamplingMode samplingMode() const noexcept;

    void        scaleMode(ScaleMode) noexcept;          // the fill: Integer / Fractional
    ScaleMode   scaleMode() const noexcept;
    void        pixelAspect(PixelAspect) noexcept;      // a viewport pixel's shape, under Fractional
    PixelAspect pixelAspect() const noexcept;

    void             canvas(Canvas) noexcept;                      // what the frame covers: Picture / Output
    Canvas           canvas() const noexcept;
    void             picturePlacement(PicturePlacement) noexcept;  // where the picture lands in the output
    PicturePlacement picturePlacement() const noexcept;
    IntRect          canvasBounds() const noexcept;                // the output in viewport pixels

    void               viewport(ViewportResolution) noexcept;  // the picture's size, in force from the next tick
    ViewportResolution viewport() const noexcept;
};
```

## The internal viewport: `ViewportResolution`

```cpp
struct ViewportResolution {
    int width = 160, height = 144;

    PixelSize size()   const;   // {width, height} — always integer pixels
    Vec2      center() const;   // {width/2, height/2} — float; a half-pixel on odd dimensions

    static const ViewportResolution GameBoy, GameBoyColor, GameBoyAdvance,
                                    Nes, Snes, SnesHiRes, SnesInterlaced, SnesHiResInterlaced,
                                    Genesis, MasterSystem;
};
```

The internal render resolution defaults to the original Game Boy 160×144 (the faithful default) and
is configurable so a game can request a larger internal viewport — e.g. a wider visible world for a
zoom-out feature — without the platform assuming a fixed size. Common-platform resolutions are named
presets (the self-type-constant idiom shared with `PaletteSize` / `TimingProfile`); a resolution **is**
a `{width, height}` tuple, so a preset and a raw value are interchangeable:

```cpp
Renderer{dev, win, ViewportResolution::Nes};   // a preset (256×240)
Renderer{dev, win, {256, 224}};                // or any raw {width, height}
```

`size()` returns the dimensions as a `PixelSize` — always integer, since a render target is a whole count
of pixels. `center()` returns the geometric middle as a `Vec2`: a float, because an arbitrary odd-width
viewport centers on a half-pixel (a 257-wide viewport at 128.5). Feed it to a sprite's placement to sit
content dead-center on the viewport; even dimensions (every preset) give a whole number.

It is not an exhaustive registry — add platforms as needed. The platform generalizes beyond the Game
Boy, so a fixed resolution baked into the type would be the hardcoded-dimensions mistake the project
avoids elsewhere.

A console whose picture comes in more than one size names each: `Snes` is 256×224, `SnesHiRes` 512×224 —
the picture drawn in half-pixels — `SnesInterlaced` 256×448 — two fields woven — and `SnesHiResInterlaced`
512×448. A viewport that holds the largest shows every size such a cartridge draws exactly, through a
raster layer's `fit` ([draw-state.md](draw-state.md#rastercontent--a-raster-of-pixels)).

**The viewport changes during play.** `renderer.viewport({256, 144})`, called in a tick, sets the size the next tick draws at: the rest of that tick and every frame drawn from it keep the size they were built for, so nothing the tick laid out or read lands in a picture of another shape. `viewport()` reads the size in force for the tick or frame it is called from, so a game that lays its frame out against it lays out each frame for the picture it is drawn into. A window size asked for in the same tick with `platform.window().size(…)` goes into force with it: the window takes the new size once the frame drawn from the setting tick is submitted, and the frame drawn from the next tick is the first at both sizes ([platform-and-windowing.md](platform-and-windowing.md)). The setting tick's frame publishes the rect and viewport the new sizes draw with, so the next tick reads the cursor in the new picture's pixels. The first frame at the new size composes into a target of that size, `captureViewport` returns that many pixels, effect regions and `center()` measure against it, and every object in it is placed where its tick puts it, with no ease from the previous picture's pixels; easing resumes from there. Without a window size asked for — in fullscreen, for one — the window keeps its size and the fill draws the new picture into it, the bars changing with the shape. A stage declaring `// @retropp:history` retains nothing across the change: its first frame at the size set reads the source. Setting the size in force again changes nothing, and drops a waiting size. A program that drives `renderFrame` without `RunLoop` publishes the tick count itself with `publishFrameTiming` (`FrameTiming::tick`).

## Filling the window: `ScaleMode`

```cpp
enum class ScaleMode { Integer, Fractional };                                                          // output.h
IntRect integerScaleToFitRect(PixelSize drawable, PixelSize viewport) noexcept;                        // geometry.h
IntRect fractionalScaleToFitRect(PixelSize drawable, PixelSize viewport, PixelAspect aspect) noexcept; // geometry.h
void      Renderer::scaleMode(ScaleMode) noexcept;   // runtime-dynamic
ScaleMode Renderer::scaleMode() const noexcept;
IntRect   outputRect() noexcept;                     // output_rect.h — the rect the last presented frame drew into
PixelSize outputViewport() noexcept;                 // output_rect.h — the viewport that rect holds
Canvas    outputCanvas() noexcept;                   // output_rect.h — what that frame covers
```

Each frame the renderer reads the window's `drawableSize()` and fills it with the viewport, the leftover split into bars. The picture lands where `picturePlacement` puts it — centered on an output wider than tall, at the top of one taller than wide, or at an exact origin ([The canvas](#the-canvas)). On Android the area the fill covers is the screen's safe area, and the band outside it is bars ([platform-and-windowing.md § The window on Android: the screen](platform-and-windowing.md#the-window-on-android-the-screen)). It tracks resizes, so the content follows the window live. There are two fills:

- **`ScaleMode::Integer`** (the default on the desktop) — the **largest whole multiple of the viewport that fits** (`integerScaleToFitRect`). Every viewport pixel is a square block of whole output pixels.
- **`ScaleMode::Fractional`** (the default on Android) — the **largest scale that fits, whole or not**, with the [pixel aspect](#pixel-aspect-pixelaspect) applied (`fractionalScaleToFitRect`). The axis the window binds is filled exactly; the other is the picture's shape rounded to whole output pixels, so the picture's edge never blends with the bars. Each viewport pixel is a solid block, and the one output pixel on each block edge carries the two pixels it covers in proportion to its coverage — so a scrolling edge or a walking sprite moves without the shimmer of blocks alternating between two widths. A window smaller than the viewport shows the picture shrunk to fit it.

```cpp
config.enhancements.scale = ScaleMode::Fractional;   // the startup fill; setActive() seeds Renderer::defaultScaleMode
renderer.scaleMode(ScaleMode::Fractional);           // or switch it live, from a settings menu
```

For a 160×144 viewport in a 1920×1080 drawable, `Integer` draws 1120×1008 (7×) with bars of 400 pixels left and right and 36 above and below; `Fractional` draws 1200×1080 (7.5×) with bars of 360 pixels left and right and none above or below.

Both helpers are pure and GPU-independent, so a program can compute where the picture lands without a window. After each frame it presents, the renderer publishes the rect it drew into and the viewport it drew — or, with a change of size waiting (a size set through `viewport`, a window size asked for, or both), the rect and viewport the first frame at the new sizes draws with, in the window at the size it is about to have — on the rendering thread, and `outputRect()` and `outputViewport()` return them — what the platform maps the pointer against ([input.md](input.md)); `outputCanvas()` returns what that frame covers. Before a first frame is presented the rect and viewport are empty and the canvas is `Canvas::Picture`.

This is *fill*, not *size* — the renderer fills whatever window it's handed. Choosing how big that window is (the presentation scale) is `windowScale` on the platform side; see [platform-and-windowing.md](platform-and-windowing.md). The two compose: the window opens at an integer multiple of the viewport, which `Integer` — and `Fractional` at a square pixel aspect — fills exactly with no bars, and under `Fractional` a window resized to any size is still filled at the largest scale that fits.

## The canvas

```cpp
enum class Canvas { Picture, Output };                                                     // output.h
struct PicturePlacement {                                                                  // geometry.h
    enum class Kind : std::uint8_t { Auto, Center, Top, Exact };
    Kind  kind = Kind::Auto;
    Vec2i origin{};                                          // read by the exact form
    static const PicturePlacement Auto, Center, Top;
    static constexpr PicturePlacement at(Vec2i origin) noexcept;
};
IntRect placePicture(PixelSize output, PixelSize picture, PicturePlacement) noexcept;      // geometry.h
IntRect canvasBoundsOf(PixelSize output, IntRect picture, PixelSize viewport) noexcept;    // geometry.h
void    Renderer::canvas(Canvas) noexcept;                       // runtime-dynamic
void    Renderer::picturePlacement(PicturePlacement) noexcept;   // runtime-dynamic
IntRect Renderer::canvasBounds() const noexcept;                 // the output in viewport pixels
```

With `Canvas::Output` the frame reaches the output's edges. The canvas is the whole output in the picture's pixels with the picture at the origin: `{0, 0, 160, 144}` is a Game Boy Color picture, a negative position lies left of or above it, and a position past the viewport's size lies right of or below it. One compositing path draws every layer, sprite, region and effect wherever it is placed in the canvas, in the same pixels as the picture — an 8×8 sprite beside the picture is the size of an 8×8 tile inside it. The undrawn canvas is black. `Canvas::Picture`, the default, is the picture alone, the rest of the output bars, exactly as a renderer draws with no canvas set.

```cpp
EngineConfig config{
    .identity     = {.organization = "Studio", .application = "game"},
    .window       = {.orientations = Orientations::Any},            // the default at startup: a phone turns as the device does
    .viewport     = ViewportResolution::GameBoyColor,
    .enhancements = {.canvas           = Canvas::Output,            // the default is Canvas::Picture
                     .picturePlacement = PicturePlacement::Auto},   // the default: centered wide, at the top tall
};
EngineConfig::setActive(config);

renderer.canvas(Canvas::Output);                               // or switch it live
renderer.picturePlacement(PicturePlacement::at({0, 96}));     // the picture's corner at these output pixels

loop.simTick([&](const InputState& in) {
    const IntRect c = renderer.canvasBounds();   // the output in viewport pixels; the picture is {0, 0, 160, 144}
    hud.place(c.x, c.y);                         // the glass's top-left corner, wherever it is this frame
    pad.place(c.x + 8, c.y + c.height - 56);     // bottom-left: below the picture in portrait, left of it in landscape
    for (const Touch& t : in.touches()) if (pad.hit(t.pos)) pad.press();   // t.pos in the same pixels
    if (in.cursorOnScreen()) aim(in.cursor());   // over the picture
});
```

`canvasBounds()` is the canvas's rect in viewport pixels for the tick or frame it is called from: the output the last presented frame covered, or, with a size or a window size waiting, the output the first frame at those sizes draws ([the viewport changes during play](#the-internal-viewport-viewportresolution)). Under `Canvas::Picture`, and on a renderer with no window, it is the viewport's own rect. Each axis maps by the picture's scale on that axis, the near side floored and the far side ceiled (`canvasBoundsOf`), so the canvas covers every output pixel and its first or last column or row may lie partly off the glass — under `Integer` by the output pixels the whole scale leaves over, under `Fractional` by a fraction of a viewport pixel. A 640×272 output holding a 160×144 picture at 1× at (240, 64) is `{-240, -64, 640, 272}`; a 640×320 output under `Fractional`, the picture drawn 356×320 at (142, 0), is `{-64, 0, 288, 144}`.

**The placement.** The fill decides how big the picture is; `picturePlacement` decides where it lands in the output (`placePicture`), under either canvas, and never changes its size. `PicturePlacement::Auto`, the default, centers the picture on an output wider than tall, and puts it at the top, centered across, on an output taller than wide or square — so a portrait phone shows a Game Boy picture at the top with the room below it. `Center` and `Top` hold one of the two whatever the output's shape. `PicturePlacement::at({x, y})` puts the picture's top-left corner at exactly those output pixels, counted from the output area's corner — the drawable's on the desktop, the safe area's on Android — and a picture placed partly off the output draws where it says. `config.enhancements.picturePlacement` seeds `Renderer::defaultPicturePlacement` through `setActive()`.

**Effects.** A whole-frame `postEffect`, a frame `Region` with an empty shape, a layer's whole-reach `effects` and a `// @retropp:history` stage cover the canvas, and a measure normalized to the frame — a `Gleam`'s sweep, a `RowDisplacement`'s cycles across its axis, a custom shader's `sampleSource` coordinates and its `paramTable` rows — runs across the canvas. A region's shape and a `Ripple`'s or `Swirl`'s `center` are viewport pixels, so a shape placed beyond the picture confines there. To keep a whole-frame effect to the picture, put it in a `Region` shaped over the picture, and let it measure the picture too: `Region{…, .shape = ShapePoints::rectangle({0, 0}, 160, 144), .measure = RegionMeasure::Shape}` for a Game Boy Color picture — the stage's `uv` runs across the picture and its size uniforms read the picture's, so a stage written for the picture is unchanged by the canvas ([draw-state.md](draw-state.md#confining-an-effect-to-a-shape-region)).

**Input.** Under `Canvas::Output` the platform maps the cursor and every finger to its canvas position: `in.cursor()` and `Touch::pos` read negative left of or above the picture, and `cursorOnScreen()` and `Touch::onScreen` are true over the picture alone ([input.md](input.md)). Under `Canvas::Picture` a position beside the picture is clamped to the picture's nearest edge.

**Capture.** Under `Canvas::Output`, `captureOutput` returns the canvas: the room drawn, the picture where the placement puts it, the undrawn canvas black. `captureViewport` composes the viewport alone under either canvas.

**Orientation.** On Android the screen turns as the device does; each rotation lands as a resize, and the next frame's canvas and placement follow the screen's new shape. `WindowConfig::orientations` holds a game to one kind from startup, and `window().orientations(kind)` changes the kind during play ([platform-and-windowing.md § The window on Android: the screen](platform-and-windowing.md#the-window-on-android-the-screen)).

**Switching.** `config.enhancements.canvas` seeds `Renderer::defaultCanvas` through `setActive()`; `renderer.canvas(…)` switches it from the next frame, which composes into targets of the new size and releases every `// @retropp:history` stage's retained image, as a change of viewport does. `examples/canvas` shows it: a D-pad and two buttons in the room beside a Game Boy Color picture, placed from `canvasBounds()` each tick and driven by a finger or the mouse; `C` switches the canvas, `P` steps the placement and `O` steps the orientation. The engine's virtual controls are placed in the canvas by this rule — [input.md § Virtual controls](input.md#virtual-controls).

## Pixel aspect: `PixelAspect`

```cpp
struct PixelAspect {                                      // output.h
    int width = 1, height = 1;                            // one viewport pixel's width : height on the display
    static const PixelAspect Square, GameBoy, GameBoyColor, GameBoyAdvance,
                             Nes, NesPal, Snes, SnesPal, MasterSystem, MasterSystemPal,
                             Genesis, GenesisPal;
};
void        Renderer::pixelAspect(PixelAspect) noexcept;   // runtime-dynamic
PixelAspect Renderer::pixelAspect() const noexcept;
```

A console that drew to a television set its pixels wider or narrower than square: a 256-pixel NTSC line fills the width of about 293 square pixels. `PixelAspect` is that shape as a width : height ratio, honored under `ScaleMode::Fractional`, where the horizontal and vertical scales are free to differ; under `Integer` both scales are the one whole number and the pixels stay square. A ratio is a `{width, height}` pair, so a preset and a raw pair are interchangeable:

```cpp
config.enhancements.pixelAspect = PixelAspect::Snes;   // the startup aspect; setActive() seeds Renderer::defaultPixelAspect
renderer.pixelAspect(PixelAspect{8, 7});               // the same ratio, written raw
```

| Preset | Ratio |
|---|---|
| `Square`, `GameBoy`, `GameBoyColor`, `GameBoyAdvance` | 1 : 1 — LCD panels with square pixels |
| `Nes`, `Snes`, `MasterSystem` | 8 : 7 — the 256-pixel NTSC line, one dot clock shared by the three |
| `Genesis` | 32 : 35 — the 320-pixel NTSC line |
| `NesPal`, `SnesPal`, `MasterSystemPal` | 2950000 : 2128137 (about 1.386) |
| `GenesisPal` | 2360000 : 2128137 (about 1.109) |

Each preset is the display standard's square-pixel sampling rate (ITU-R BT.601: 12 + 3/11 MHz for 525-line video, 14.75 MHz for 625-line) over twice the console's dot clock — twice because a console draws one line where the standard counts two — reduced to whole numbers. A picture mode no preset names takes a raw pair by the same derivation: a 256-wide Genesis picture is `{8, 7}`. In a 1920×1080 drawable, a 256×224 viewport at `PixelAspect::Snes` draws 1411×1080 where `Square` draws 1234×1080.

## Sampling: `SamplingMode`

```cpp
enum class SamplingMode { Nearest, Bilinear };                     // output.h
void         Renderer::samplingMode(SamplingMode) noexcept;     // runtime-dynamic
SamplingMode Renderer::samplingMode() const noexcept;
```

`Nearest` (the default) is point sampling — crisp, square pixels, the faithful look. `Bilinear` smooths the upscale. Under `ScaleMode::Integer` this is a blit **sampler** swap, not a shader change: the renderer builds both samplers up front and binds the one the current mode selects. The tile/atlas path always samples nearest; only the final viewport→window blit honors the mode. The default (`Nearest`) reproduces the faithful crisp-pixel output value-for-value; a consumer reads `EngineConfig::enhancements.sampling` and calls the setter, then toggles it live from a settings menu.

Under `ScaleMode::Fractional`, `Nearest` is the area-exact blit described under [Filling the window](#filling-the-window-scalemode) — its own fragment shader, fetching through the linear sampler at the coordinate it computes — and `Bilinear` is the plain bilinear blit of the composed image.

**Native fullscreen** is a `Platform`-seam concern, not a renderer one — see [platform-and-windowing.md](platform-and-windowing.md). The fill absorbs the fullscreen target size with no renderer change. **High-DPI** is automatic: the window opts into `SDL_WINDOW_HIGH_PIXEL_DENSITY`, `drawableSize()` reports physical pixels, and the fill reads the larger drawable, so the art renders at the display's native resolution.

## Evaluation grid: `EvaluationGrid`

```cpp
enum class EvaluationGrid { Viewport, Output };                       // output.h
void           Renderer::evaluationGrid(EvaluationGrid) noexcept;  // runtime-dynamic
EvaluationGrid Renderer::evaluationGrid() const noexcept;
```

`Viewport` (the default) evaluates every analytic render path on the viewport grid — transformed tile
layers, the effect regions (select / stencil, in polygon / analytic-curve / baked-mask form), the
sampling effects (`RowDisplacement` / `Ripple` / `Swirl`), **geometrically-transformed sprites** (`Sprite::transform`
/ `DrawLayer::transform`), **a `Bloom` or `Glow` halo read from a field** — a region `Bloom`'s, a Below
lens's, and a sprite's own whole-silhouette halo (the field is held per viewport pixel and read back through the grid, so the glow quantizes to whole
viewport pixels along with the content it grades), and
**custom shader stages** (automatically — see
[Custom shader stages](#custom-shader-stages-register-a-shader-by-path)). The image is then
pixel-identical to the viewport-resolution rasterization,
nearest-upscaled: crisp, square pixels — even when placement composites onto a finer grid for steady
motion. `Output` evaluates each path per output pixel instead, so edges and displacement resolve smoothly
at the higher resolution (softer under upscale). The setting is a mathematical no-op when the compositor
runs at viewport resolution — it only bites once compositing runs above it.

A transformed sprite resolves its coverage per viewport cell: the rotated / scaled / foreshortened
silhouette AND the internal texel stairs land on the viewport grid, so a spun sprite reads as chunky
blocks that upscale cleanly rather than resampled edges. An untransformed sprite is unaffected either way
— its texels are already solid blocks and its sub-pixel placement is the steady-motion mechanism.

Evaluation granularity is independent of **placement** granularity: object placement stays sub-pixel on
either setting (the steady-motion mechanism), so `EvaluationGrid` chooses only where the geometry is
*sampled*, not where whole objects *land*. Seed it from `EngineConfig::evaluationGrid` (which `setActive()`
fans into `Renderer::defaultEvaluationGrid`), then flip it live from a settings menu.

## Per-frame submission: `renderFrame`

```cpp
void renderFrame(const FrameDrawState& frame);
```

Call this once per render callback. The game hands a whole `FrameDrawState` (the Z-sorted layer stack — see [draw-state.md](draw-state.md)); the renderer composites the layers back-to-front into the offscreen viewport — applying any **per-layer screen-space effects** (`DrawLayer::effects`, `Layer` / `Below` scope) as it goes — then runs the **frame-level post-process chain** (`postEffects`, below) and the frame's shape-confined `regions`, and draws the frame into the swapchain under the [scale mode](#filling-the-window-scalemode) — the picture where the placement puts it, the leftover bars, or the whole canvas ([The canvas](#the-canvas)) — and presents. There is **no mid-frame state-change API** — a frame is computed whole and submitted whole, every frame. A frame with no per-layer effects composites in a single pass — the per-layer path is paid for only where used.

**Ordering.** Layers stack by `DrawLayer::z` (unique within the frame, ascending, back-to-front).
*Within* one sprite layer, sprites stack by `Sprite::z` — non-unique, ascending, equal values keeping
submission order (a stable sort) — so one layer holds an articulated creature or a Y-sorted crowd
without a layer per rank. See
[draw-state.md](draw-state.md#spritecontent--sprite--placed-sprites) for the field and
[anchors-and-articulation.md](anchors-and-articulation.md) for the articulated use.

**Automatic interpolation.** With interpolation on (the default),
the renderer eases each layer and sprite between its previous and current simulation-tick state by the
run loop's sub-tick factor, matching each object to its prior tick by its `key` (see
[draw-state.md](draw-state.md)); motion stays smooth when the display refreshes faster than the
simulation ticks. The game submits its latest state each frame and the platform blends.
`automaticInterpolation(false)` (or `EngineConfig::interpolation = false`) turns it off, and each submission
composites verbatim — the game then owns any blending itself. The full model, including the
developer-owned path, is in [run-loop-and-timing.md](run-loop-and-timing.md#interpolation).

## Offscreen capture: `captureViewport` / `captureOutput`

```cpp
std::vector<Rgba8> captureViewport(const FrameDrawState& frame);
std::vector<Rgba8> captureOutput(const FrameDrawState& frame, PixelSize output);
```

`captureViewport` composites `frame` exactly as `renderFrame` does — the copy pass, the layer
composite, the post-process chain — but **downloads** the finished viewport as packed `Rgba8` instead
of blitting it to the window. The result is `viewport.width × viewport.height` pixels, row-major, top
row first; the bytes are what `renderFrame` would have shown. Use it for a thumbnail, a screenshot, a
server-side render, or an image-diff test.

It works on any renderer, **including a windowless one**. A `Renderer` built with `nullptr` for the
window is *compose-only*: it builds the device-side compose resources but no blit pipeline and never
acquires a swapchain, so it composites and captures but cannot present.

```cpp
Renderer offscreen{device, /*window=*/nullptr, ViewportResolution::GameBoyColor};
std::vector<Rgba8> pixels = offscreen.captureViewport(frame);   // composes on the GPU, no window
```

A compose-only renderer needs a GPU **device** but no display, so it runs on a headless machine. The
call **blocks** until the download lands (a fence wait); it is a capture, not part of the per-frame
loop, so keep it off the hot path.

`captureOutput` returns what a window of `output` pixels would show: the frame composed as `captureViewport` composes it — the submission as given, not eased — at the compose scale a window of that size would use, then drawn into an offscreen target of that size under the current scale mode, pixel aspect, placement and sampling, the bars opaque black; under `Canvas::Output` the result is the canvas, the room drawn and the undrawn rest black. The result is `output.width × output.height` pixels, row-major, top row first; a non-positive size returns none. Reach for it for a screenshot at the window's size, or to see what a fill makes of a size no window is open at. It works on a windowless renderer and blocks the same way.

```cpp
renderer.scaleMode(ScaleMode::Fractional);
std::vector<Rgba8> shot = renderer.captureOutput(frame, PixelSize{1920, 1080});   // what a 1920×1080 window shows
```

## Post-process effects: `postEffects`

After compositing, the renderer runs `FrameDrawState::postEffects` — a list of screen-space effects
applied to the **whole composited viewport** — the whole canvas under `Canvas::Output` ([The canvas](#the-canvas)) — before the blit. Each effect is one full-viewport pass;
the renderer ping-pongs two internal scratch targets so any number of effects chain in submission
order. An **empty list is the faithful path** — the blit samples the composited viewport
directly. To **confine** an effect to a shape, put it in a `Region` (which owns the shape and the
effect) on `FrameDrawState::regions` or `DrawLayer::regions` — the renderer gates it with an extra
select pass that leaves the rest of the image untouched; see
[draw-state.md](draw-state.md#confining-an-effect-to-a-shape-region).

By default these effects and their region gates evaluate on the **viewport grid** (crisp — the result is
pixel-identical to the viewport-resolution rasterization, nearest-upscaled); switch to per-output-pixel
(smooth) evaluation with `EvaluationGrid::Output` — see [Evaluation grid](#evaluation-grid-evaluationgrid).

### Built-in effect library

The platform ships a growing set of **built-in effects** behind `ScreenSpaceEffectKind` — you name the
kind and set parameters; the platform owns the shader (no registration, no shader authoring). Shipped:

- **`RowDisplacement`** — wavy water / heat haze / per-line scroll (axis-aligned), with a developer-
  selectable frame-edge (`Blank` default / `Stretch`).
- **`Ripple`** — a radial concentric ripple (a water droplet): rings expand outward from a `center`,
  faded with radius by `decay`. Aspect-corrected so the rings stay circular.
- **`Swirl`** — an angular twist about a `center` (a whirlpool): content within `radius` rotates, the
  full turn at the center easing smoothly to nothing at the rim, content outside the disc untouched.
  Ripple's angular sibling — Ripple pushes the sample along the radius, Swirl carries it around. The turn
  is `amplitude` + `phase` in **degrees** (advance `phase` to spin it); positive turns the content
  clockwise, matching `Transform::rotation`. A zero turn or a zero `radius` is an exact identity.
- **`ColorFill`** — paint a color (`Rgba8 fill`, scaled by `float fillIntensity`) into the effect's
  region: `out.rgb = fill · fillIntensity`. A filled region is a solid shape, a stroked region a drawn
  colored line/path; a `Region`'s `alpha` makes its fill translucent. (Writes over existing pixels — see
  [draw-state.md](draw-state.md#painting-a-color-into-a-region-colorfill) for the opaque-source scopes.)
- **`Transparency`** — make the effect's region **see-through** (reveal what's behind it) instead of
  painting a color — the subtractive sibling of `ColorFill`. `stencil` (`TransparentInside` default /
  `TransparentOutside`) chooses which side of the shape clears; `feather` softens the edge. The `stencil()`
  free helper is its shorthand (see [draw-state.md](draw-state.md)).
- **`Gleam`** — a luminance-keyed diagonal **sheen sweep** (a marquee "shine"): `sweep` slides the band
  across, `width` sets its extent, `slant` its diagonal angle, and `gain` its strength (`gain = 0` is an
  exact identity). Bright content catches the light; dark stays dark.
- **`ColorSaturation`** — a cross-channel **color drain**: pull each pixel toward its own luminance. The
  `saturation` field is a `uint8` — `255` is full color (the exact identity), `0` is grayscale, values
  between desaturate partway. A mood/pause grade a `ColorFill` cannot express (it works per-channel toward a
  solid color; this pulls every channel toward the pixel's own brightness).
- **`Bloom`** — a threshold-blur-add **glow**: pixels brighter than `threshold` (a `uint8` luminance
  floor; `0` blooms everything) blur outward by `radius` (a Gaussian blur, in the site's own pixels)
  and add back over the source scaled by `intensity` (a `uint8`; `0` is the exact identity default,
  `255` full strength) — bright content radiates its OWN light as a soft halo. On a sprite the radius is
  in the sprite's own art pixels, scaled by the placement's transform.
- **`Glow`** — an **authored-color aura**, Bloom's sibling: the content radiates a color YOU pick
  (`fill` × `fillIntensity`, per channel; `fillIntensity > 1` is an HDR-hot aura), not its own light —
  the halo's chroma is the tint, never the source hue, so dark art radiates gold or ember at full
  strength. `radius` / `intensity` behave as Bloom's (`intensity` or `radius` at `0` is the exact
  identity); `threshold` is the emission floor — `0` makes the WHOLE silhouette emit (dark pixels
  included), higher keys the emission on brightness like Bloom's floor. On a sprite it is chain-only
  (whole-silhouette or a Below lens; a sprite-region `Glow` is skipped with a warning — layer and frame
  regions confine it fully).

**`radius` means something different once a halo is confined.** Unconfined — a frame or layer `postEffects`
entry, or a sprite's own chain — the halo spills past the content that emits it, and `radius` is how far it
reaches: widen it and the glow grows. Confined — inside a `Region`, or through a sprite's silhouette at
`Below` scope — everything outside the shape is clipped away and never drawn, so the light cannot leave. The
blur still spreads a fixed amount of light over a larger area, and the part that lands outside is discarded
rather than shown, so **widening `radius` there softens and dims the halo instead of growing it.**

Author it accordingly: inside a shape, `radius` is a softness control and `intensity` is the strength one.
Reach for `intensity` when a confined halo should read stronger, and expect a wide `radius` to give a faint,
diffuse interior light. This is what a bloom becomes when it cannot spill — the spill is the part `radius`
normally buys, and a confined halo does not have it.

**What a halo costs.** `Bloom` and `Glow` are the only built-ins that read a neighborhood, and both
realize as a fixed chain of cheap passes rather than one expensive gather: the emission is extracted (or,
on sprites, rasterized) into a field, reduced when the radius is wide, blurred separately on each axis, and
added back. The consequence is that **radius is nearly free** — a reach of 20 costs about what a
reach of 2 does. Author the radius the scene wants.

On sprites the blur work tracks the **distinct reaches** a layer authors rather than its sprite count: every
halo at one radius blurs together in a single pass, however many sprites or lenses carry it and however far
apart they sit. Two radii cost two passes.

Each halo on a sprite occupies a field sized to that sprite's own drawn footprint — grown by the reach for a
whole-silhouette `Bloom` / `Glow`, whose light spills past the quad, and shared by the sprites of one kind and
radius whose halos meet — packed with the layer's others into a shared atlas, so a halo costs the area it
covers rather than a screenful. Every site runs the
chain — frame, layer, region, sprite chain, sprite `Below` lens, and both `Layer`- and `Below`-scope sprite
regions; none gathers.

A game's own `Custom` stage reaches this same chain by declaration: mark it an emission consumer and it
gets an extracted, blurred field of its own, read back through `sampleEmission()`, at the same cost — no
per-pixel gather. See [Emission: a custom stage's own glow](#emission-a-custom-stages-own-glow) below.

You build one with plain designated-init — set `.kind` and the fields that kind consults; every field is
settable inline, nothing is hidden:

```cpp
frame.postEffects.push_back(ScreenSpaceEffect{
    .kind = ScreenSpaceEffectKind::Ripple, .amplitude = 6.0f, .frequency = 6.0f,
    .phase = t * 0.012f, .center = {80, 72}, .decay = 2.5f});
frame.postEffects.push_back(ScreenSpaceEffect{
    .kind = ScreenSpaceEffectKind::RowDisplacement, .amplitude = 3.0f, .frequency = 3.0f,
    .phase = t * 0.01f, .axis = Axis::Horizontal});
```

`center` is in **viewport pixels** (the platform normalizes to UV); advance `phase` slowly off your frame
counter to animate (slow expansion — no strobing). The effect type, its scopes (frame-level here vs.
per-layer), the edge choice, and which fields each kind consults are documented in
[draw-state.md](draw-state.md#screen-space-effects). These are *content* effects declared on the
draw state — distinct from output-side display filters (CRT/scanlines), a separate planned stage (below).

## Custom shader stages: register a shader by path

When the built-in effect vocabulary stops, a game writes its **own fragment shader** and uses it as a
first-class screen-space effect. Registration is just the shader's **path**:

```cpp
auto stage = renderer.registerPostProcessStage("game/shaders/my_effect.frag.hlsl");
```

That is the whole thing — **no `ShaderVariants`, no uniform type, no generated-header include, no CMake
rule.** A build-time source scan sees that `.hlsl` path referenced in your code, compiles it to this
platform's GPU bytecode, embeds it in the executable, and registers it under the path string; the call
resolves the path against the embedded registry at load time and builds the pipeline pair.

> **The path must be a string literal.** Because the scan reads it out of your source verbatim, a path
> passed as a variable, a `std::string`, or a computed/concatenated value is invisible to it. The
> parameter type enforces this: a non-literal is a **compile error**, not a runtime surprise. Write the
> literal directly at the call — `registerPostProcessStage("game/shaders/my_effect.frag.hlsl")`.

Your shader declares its **own parameters** in a cbuffer — its own names — and writes only `main()`; the
platform supplies the source texture and sampler:

```hlsl
// game/shaders/my_effect.frag.hlsl — you write only the cbuffer + main()
cbuffer Params : register(b1, space3) {
    float2 center;
    float  strength;
};
float4 main(float2 uv : TEXCOORD0) : SV_Target0 {
    return sampleSource(uv + (center - uv) * strength);  // sampleSource() honors the effect's edge policy
}
```

The build **reflects that cbuffer** and surfaces its fields on `ScreenSpaceEffect` by name, so you set them
inline — exactly like a built-in's named params, with **no uniform struct, no `as_bytes`, no size**:

```cpp
frame.postEffects.push_back(ScreenSpaceEffect{
    .kind = ScreenSpaceEffectKind::Custom, .customShader = stage,
    .center = {0.5f, 0.5f}, .strength = 0.2f});   // your shader's OWN params, mutated live per frame
```

It composes with the built-ins in submission order, at either attachment point (`postEffects` or
`DrawLayer::effects`), and is region-gateable — wherever a built-in works, a custom shader does too.

**The fragment contract.** The game supplies a *fragment only* — the platform's shared fullscreen-triangle
`postprocess.vert` is the vertex stage. The `uv` your `main()` receives runs 0 to 1 across the frame the stage measures — the picture, the canvas under `Canvas::Output`, or the box of a region at `RegionMeasure::Shape` — and `uViewportW` / `uViewportH` are that frame's size in viewport pixels. The platform supplies **`sampleSource(uv)`** (the
composited image, or the prior chain pass, at that point of the frame) plus a platform cbuffer (`b0`, `space3`). Your shader adds its own
parameter cbuffer at **`b1`, `space3`**, which the build reflects into the effect's inline fields and fills
per frame from them. **Always sample through `sampleSource()`** — it obeys the effect's **edge policy**
(`ScreenSpaceEffect::edge`): `Blank` (the default) returns transparent outside `[0,1]` so an effect that
displaces past the frame edge reveals the backdrop / layers below; `Stretch` clamps (smears) the frame's border.
The edge behavior is the **layer/effect's** choice, not the shader's — sampling `SourceTexture` directly
opts out and always clamps. **No runtime shader compiler** — the bytecode is built and embedded; nothing is
loaded from disk at run time. Handles live until the renderer is destroyed.

**Crisp automatically.** A custom shader written to this contract — spatial math on the `uv` your
`main()` receives, sampling through `sampleSource()` — is crisp on the default
[`EvaluationGrid::Viewport`](#evaluation-grid-evaluationgrid) with **no shader-side work**. The platform's
generated entry point hands your `main()` the center of the viewport cell its fragment falls in, so your
math evaluates once per viewport pixel; `sampleSource()` quantizes the displacement you request to whole
viewport pixels; `paramRowAtUv()` lands on the row the viewport-resolution rasterization reads. The
result upscales as solid square pixels even when the compositor runs at output resolution for steady
motion. `EvaluationGrid::Output` hands `main()` the raw output-resolution uv and samples exactly what you
request — smooth evaluation, wholesale.

**Build wiring.** The platform's own examples get the source scan automatically. A standalone game applies it **once
per target** — `retropp_autocompile_shaders(<target>)` after defining the target — and then never touches
CMake again, however many shaders it adds; re-run CMake after adding a *new* path reference (the scan is a
configure-time read of your sources). The custom path is for the long tail the built-in library doesn't
cover — effects that *do* have a use case are built-ins that need none of this. The `custom_stage_test`
exercises the reflection + packing device-free.

### Emission: a custom stage's own glow

`Bloom` and `Glow` are cheap because the platform extracts the emission into a scratch field, blurs it once,
and hands it back — rather than gathering a neighborhood per pixel ([What a halo costs](#built-in-effect-library)).
A custom stage joins that same chain with **one declaration line** near the top of its `.hlsl`:

```hlsl
// @retropp:emission
```

That marks the stage an **emission consumer**: the platform extracts a field for it, blurs the field by the
effect's `.radius`, and hands it back to `main()` through `sampleEmission(uv)`. The reach is *declared* — it
rides the submission — never computed in the shader. Demand rides the same `.radius` / `.threshold` a built-in
`Bloom` / `Glow` reads, so there are **no new effect fields and no API call**:

```cpp
frame.postEffects.push_back(ScreenSpaceEffect{
    .kind = ScreenSpaceEffectKind::Custom, .customShader = stage,
    .radius = 15.0f, .threshold = 200});   // the reach, and the stock brightpass floor
```

There are two ways to fill the field:

- **Stock brightpass — declaration only.** With no `emission()` body, the platform fills the field with the
  built-in brightpass at `.threshold` (`threshold` 0 = the whole content emits). That is a `Bloom` of the
  source's own bright light, obtained in one line:

  ```hlsl
  // @retropp:emission
  float4 main(float2 uv : TEXCOORD0) : SV_Target0 {
      return sampleSource(uv) + sampleEmission(uv);   // the source plus its own bloomed light
  }
  ```

- **Authored — an `emission()` body.** Define `float4 emission(float2 uv)` beside `main()` and it authors the
  field itself, so it can emit a signal the luminance brightpass cannot single out. The platform runs the body
  in the extract pass, reading the scene through the same `sampleSource()` the stock extract has:

  ```hlsl
  // @retropp:emission
  float4 emission(float2 uv) {
      float3 c = sampleSource(uv).rgb;
      float  e = saturate(c.b - max(c.r, c.g));   // a blue-dominant mask a luminance key would miss
      return float4(e, e, e, e);
  }
  float4 main(float2 uv : TEXCOORD0) : SV_Target0 {
      return sampleSource(uv) + sampleEmission(uv);   // the source plus its authored glow
  }
  ```

`sampleEmission(uv)` takes the same `uv` `sampleSource(uv)` does, and the stage works at **every site a
built-in `Glow` / `Bloom` does** — a frame `postEffect`, a `DrawLayer::effects` (either scope), a region, a
sprite effect chain, and a `Below`-scope sprite lens. On the **Layer-scope sprite chain** there is no
composited scene to hand an `emission()` body, so the field content there is the sprite's own art brightpass
at `.threshold`; a body is used at the scene-facing sites — the frame chain and the below lens.
`examples/custom_emission/` shows both fill modes, at a frame stage and on a below lens.

Two things follow from the chain being the platform's, not the shader's. An emission stage has **no gather
variant**, so declaring both `// @retropp:emission` and `// @retropp:additive` on one shader is a build error
(an additive delta and a retained-scratch consumer are different contracts). And the blur is **obtained by
declaration, never computed** — the platform cannot verify a hand-rolled blur any more than it can verify the
additive promise, so declaring the stage an emission consumer is the whole surface.

**Fast path for many additive regions — one declaration line.** When a custom shader is used across *many*
region-confined effects on one frame (e.g. a glow per pickup, a light per particle), the naive cost is two
full-frame passes per region — a serialized cliff as the count grows. If your shader's output is its source
**plus a term that does not depend on the source's contents** — `out = sampleSource(uv) + D(uv)` (a bloom, a
light, an additive tint) — declare it additive with a single comment line near the top of the `.hlsl`:

```hlsl
// @retropp:additive
```

That is the **entire** opt-in — no API call, no `Region` field, no build rule. The platform compiles a second
variant and collapses all eligible same-shader regions into **one** instanced additive pass (pass count
becomes independent of region count). It engages automatically for a region on `Normal` blend at full
`alpha` whose shape is a circle or capsule; any other region silently keeps the per-region path with
identical output, so you never structure your scene around it. The declaration is a *promise*: a shader that
multiplies the source, samples its neighbors, or otherwise depends on the source contents will render
incorrectly on the fast path — the platform cannot verify additivity, which is exactly why the safe (per-
region) path is the default and the fast path is the thing you vouch for. Built-in additive effects need no
declaration (the platform already knows their math). An additive glow that tints and adds without reading
what is beneath it is the worked case.

**Fast path for many source-dependent regions — automatic.** The additive declaration above only covers
effects whose output does *not* read the source's contents. A shader that *does* read the source — a
displacement, a refraction, a hue rotation of the sampled image (`out = sampleSource(uv + duv)`) — has no
source-independent term to extract, so it cannot use the additive path. For these, the platform collapses many
same-shader region-confined effects into **one union-shape pass** that reads the previous image once and, per
pixel, applies the effect with the winning region's own params (each region's inline params ride the pass, so
they may differ — a warp whose amplitude tapers per segment gathers fine). This engages **automatically** — a
custom stage can only see `sampleSource` and its own params, so the gathered result is always well-defined;
you write **nothing**. It applies to a region on `Normal` blend at full `alpha` whose shape is a circle or
capsule; any other region keeps the per-region path. The worked case is Ferryman's mutant reality-warp
wake — many trailing warp circles on one layer, now one pass regardless of count.

Two things to know about the semantics:

- **Where same-shader regions overlap, the effect applies once with the last (topmost) region's params** —
  not once per overlapping region compounded. The union of the shapes reads as a single region; displaced
  samples always read the pristine previous image, never a neighboring region's output. For most animated
  content this is invisible, and it is the more predictable behavior; but if you *want* an effect to compound
  where two regions overlap (`eff(eff(src))`), opt out:

  ```hlsl
  // @retropp:no-gather
  ```

  which keeps every region on the sequential per-region path.

- **The same effect chained twice on one region also gathers to a single application.** Intentional
  re-application of one shader needs the `no-gather` line (or a second shader file).

**Fast path for many `ColorFill` regions — automatic, and wider.** Drawing UI as `ColorFill` regions —
panels, swatches, meters, whole-frame grades — is the built-in case of the same cliff, and it collapses
the same way: a contiguous run of ColorFill-confined regions renders as **one** pass regardless of count.
Nothing to declare, and unlike the custom fast paths there are no shape or blend carve-outs to design
around: any `Region::alpha`, any blend mode, inverted regions, stroked outlines, transformed shapes, and
polygons all take the fast path (only a curve-boundary shape keeps the per-region path). The output is
pixel-identical to the sequential per-region result — overlapping grades still compound, and translucent
fills still stack, because the pass composites every covering region in submission order rather than
picking a winner. A lone ColorFill region keeps the per-region path at identical cost. The worked case is
`examples/input_probe/` — its ~30 solid-rectangle UI regions render as one pass per frame.

### History: a custom stage's previous frame

A stage that wants the previous frame declares it with one line near the top of its `.hlsl`: `// @retropp:history`. The platform keeps what the stage wrote on the previous frame and hands it back through `sampleHistory(uv)`, which takes the same `uv` `sampleSource(uv)` does and obeys the same edge rule. The declaration is the whole surface — no effect field, no call.

```hlsl
// game/shaders/lcd_ghost.frag.hlsl — the panel lags its own previous state
// @retropp:history
cbuffer Params : register(b1, space3) { float persistence; };
float4 main(float2 uv : TEXCOORD0) : SV_Target0 {
    // what this stage retained on the previous frame, held by the factor per tick of game time
    return lerp(sampleSource(uv), sampleHistory(uv), pow(persistence, historySpan()));
}
```

```cpp
const PostProcessStageId ghost = renderer.registerPostProcessStage("game/shaders/lcd_ghost.frag.hlsl");
frame.postEffects.push_back(ScreenSpaceEffect{.kind = ScreenSpaceEffectKind::Custom, .customShader = ghost, .persistence = 0.6f});
piece.effects.push_back(ScreenSpaceEffect{.kind = ScreenSpaceEffectKind::Custom, .customShader = ghost, .persistence = 0.6f});  // the same stage on a sprite: its history moves with it
```

`persistence` 0 is the source itself; the higher it is, the longer a change lingers — a panel's lag, a trail behind whatever moves.

By default the stage retains its own output, so a blend with `sampleHistory` decays exponentially from one factor. A `float4 history(float2 uv)` body beside `main()` retains what it returns in place of the stage's output — the previous frame's input, or any state the stage computes and never displays:

```hlsl
// game/shaders/frame_echo.frag.hlsl — the previous frame's input, retained by a body
// @retropp:history
cbuffer Params : register(b1, space3) { float mix; };
float4 history(float2 uv) { return sampleSource(uv); }   // retain the input, not the output
float4 main(float2 uv : TEXCOORD0) : SV_Target0 {
    return lerp(sampleSource(uv), sampleHistory(uv), mix);
}
```

`sampleHistory` reads the same image in every function of the shader, `history()` and `emission()` included.

The history advances with every frame: `sampleHistory` reads what the stage retained on the previous frame, every object at its eased position, so a trail follows its object by one frame at any refresh. `historySpan()` is the game time between that frame and this one, in ticks — about one at a display refreshing at the tick rate, about a half at twice it, about two on a frame that carried two ticks, 0 on the first frame a renderer draws — so a factor raised to it, as `lcd_ghost` does, decays at one rate in game time on every display, and a factor used bare decays once per frame. `renderFrame` composes a frame carrying a history stage on every frame, since the stage's output can change on every frame until its decay runs out. `captureViewport` and `captureOutput` read the history and the last frame's span and never advance or write either, so the next `renderFrame` reads what the last one wrote.

Where the stage retained nothing — the first frame it runs, a pixel it did not write on the previous frame, a region that moved onto new ground — `sampleHistory` answers `sampleSource` at that `uv`, so the first frame shows the source as it is and a moving region has no edge. A window resize keeps the history: the retained image is read at its own size until the next frame replaces it. A change of viewport retains nothing: the first frame at the new size reads the source.

A history stage runs wherever a custom stage runs: in the frame's `postEffects`, in a `DrawLayer::effects` chain at either scope, in a region on either, gathered or batched. Each layer keeps its own history per stage, and the frame its own; two uses of one stage at one site share one, and where they overlap the next frame reads what the last of them wrote. `historySpan()` reads the same span at every site. A region-confined stage runs over its shape's bounding box and retains what it wrote there, and, at `RegionMeasure::Shape`, measures that box. An additive stage retains its delta: the retained value is evaluated with `sampleSource` reading zero, which is what its batched pass binds, and `sampleHistory` answers zero where the stage retained nothing, so the delta is the same on every path. On a sprite, a Layer-scope history stage keeps its history in the sprite's own pixels — it moves with the sprite, as its `sampleSource` reads the sprite's art — and a Below-scope lens keeps its history on the screen, as its `sampleSource` reads the scene; a sprite stage that retains its own output evaluates `main()` a second time per pixel to write it.

The cost: a compose on every frame for a frame that carries a history stage, as a moving picture pays; two compose-sized textures and a coverage mask per site and stage that declares history, written as the stage's own pass's second and third targets — no extra pass; a gathered run is preceded by one copy of the running image, and a gathered run that is a layer's last step is followed by one composite onto the layers beneath. A sprite's history is a rect of viewport-resolution pixels over the sprite, in one store every history sprite shares, sized to what they cover and written by a pass of its own in each layer that carries them.

`examples/custom_history/` runs a falling piece under a history stage on the frame and a blinking piece carrying the stage itself: Space swaps both between the trail and the one-frame echo, Up and Down move the factor, and while Tab is held the picture runs without the stages.

## Amortized resources: `uploadAtlas` / `uploadPalette`

Pixel art and color are uploaded **once** (at load time / on change), not per frame; the draw state
then references them by handle each frame. See [tiles-and-color.md](tiles-and-color.md) for the
color model and [images-and-transparency.md](images-and-transparency.md) for loading art from PNG.

- `uploadAtlas(indices, w, h, transparent = TransparentIndices::None)` → `AtlasManifest` (the sheet;
  take the handle explicitly via `sheet.atlasId`). An **indexed** atlas: one palette index per pixel (not RGBA).
  Every upload declares the sheet's carve — this form carves `Single`; the `assetSize`/`kind`
  overloads declare a grid (see [tiles-and-color.md](tiles-and-color.md)). The optional
  `TransparentIndices` set declares that source's structural index holes (default `None` = every
  index draws) — see [images-and-transparency.md](images-and-transparency.md).
- `uploadPalette(colors)` → `PaletteId`. One palette's colors, written to a row of the renderer-owned
  palette store.
- `updatePalette(id, colors)`. The palette at `id` takes new colors and keeps its handle; the next frame
  draws them.
- `releaseAtlas(id)` / `releasePalette(id)`. The sheet's room in the store is reclaimed and its handle
  retired, so a cell or sprite still naming it draws nothing; the palette's entries are free for the next
  palette that fits them. A game uploads a scene's art and releases it when the scene ends — see
  [tiles-and-color.md](tiles-and-color.md#releasing-a-palette-or-a-sheet-releasepalette--releaseatlas).
- `uploadImage(pixels, w, h)` → `ImageId` (and `loadImage` / `loadImageFromMemory` over a PNG). A truecolor image, one renderer-owned texture at the depth the pixels need; a raster layer names it with `RasterContent{.image = …}` and uploads nothing per frame — see [draw-state.md](draw-state.md#an-image-the-renderer-holds).

Each upload writes only what it adds, and an update only the palette it changes, so uploading or editing
color during play costs the new colors or pixels rather than everything already in the store; a store
texture is recreated only when what is uploaded fits none of the room it has.

An atlas or palette handle stays valid until it is released; an image handle until the renderer is
destroyed.

## The renderer only uploads what changed <a id="upload-skip"></a>

You describe the whole frame every time. The renderer does **not** send the whole frame to the GPU
every time — it compares what you submitted against what it last uploaded and skips the transfer when
nothing moved. This happens at four levels, all automatic:

- **Tile layers.** The packed cells are hashed each frame; an unchanged map costs no DMA. A huge map
  can skip even the hash by answering the question itself with `TileContent::contentChanged` — see
  [tilemaps.md](tilemaps.md#mixing-sheets-in-one-layer).
- **Sprite layers.** The built sprite records are hashed the same way, so a layer of stationary
  sprites re-uploads nothing. Sprites that actually move upload every frame, by correctness.
- **Raster layers.** A raster the program draws is sent when its `generation` moves and not otherwise; a raster that names an image is never sent — the image's texture is bound as it is.
- **The whole frame.** When a submission is bit-identical to the last one and every interpolated
  value has settled, the composite is not re-run at all — the retained output is re-blitted instead.
  An idle screen composes zero times per second while still presenting at the refresh rate. A
  palette's colors changed in place (`updatePalette`) recompose the next frame, handles unchanged.

Each layer is tracked by its `key`, which is why the key is required and why it must be stable across
frames: it is the identity the comparison is keyed on. A layer whose key changes every frame looks
like a new layer each time and cannot be skipped.

**The consequence worth knowing:** whether you rebuild your `FrameDrawState` from scratch every frame
or retain it and mutate what changed, the GPU traffic is the same, because the decision to upload is
made from the content rather than from how you assembled it. That choice is about how you prefer to
write your game — see [Retained vs rebuilt frame state](how-to.md#retained-vs-rebuilt-frame) — not
about render cost. What it does not cover is the CPU work *you* do assembling the frame; rebuilding a
very large cell array every frame still costs you the rebuild, whatever the renderer then decides.

`renderStats()` reports how often each skip fired, which is how you confirm it rather than assume it.

## Render statistics: `renderStats`

`renderStats()` returns a by-value `RenderStats` — cumulative counters of how much work the renderer
issued versus skipped as redundant, since construction, and the atlas store's size. Read two snapshots
of the counters and diff them to measure a window (one frame, or a run of frames):

```cpp
const RenderStats before = renderer.renderStats();
// ... run a while ...
const RenderStats now = renderer.renderStats();
const auto composed = now.composePasses - before.composePasses;
const auto skipped  = now.composeSkips  - before.composeSkips;   // idle screen -> composed 0, skipped ~refresh rate
```

| Field | Meaning |
|---|---|
| `tilemapUploads` / `tilemapSkips` | per-layer tilemap uploads issued / skipped (cell content unchanged) |
| `spriteUploads` / `spriteSkips`   | per-layer sprite-record uploads issued / skipped (built records unchanged) |
| `rasterUploads` / `rasterSkips`   | per-layer raster uploads issued / skipped (the raster's generation had not moved) |
| `composePasses` / `composeSkips`  | full-frame composes run / skipped (frame bit-identical, retained output re-blitted) |
| `presentPasses` / `presentSkips`  | `renderFrame` calls that blitted a swapchain texture / had none to blit |
| `acquiredAhead` | `presentPasses` whose swapchain texture was taken at the top of the host's iteration (Metal) |
| `atlasStoreWidth` / `atlasStoreHeight` | the atlas store's texture, in texels — a size, not a counter; it holds steady while a game releases a scene's sheets as it uploads the next (see [Releasing a palette or a sheet](tiles-and-color.md#releasing-a-palette-or-a-sheet-releasepalette--releaseatlas)) |
| `lastFrame`                       | the most recent frame's phase split (below) |

Each skip counter reads against its issued counterpart — the pair is the ratio. On a still screen the
skip counters climb while the issued counters hold steady; under motion they invert. `composePasses`
counts both `renderFrame` and `captureViewport` composes; only `renderFrame` skips — `captureViewport`
always composes. A headless renderer (no window) presents nothing, so `presentSkips` counts every frame.

### Where a frame's time went — `lastFrame`

`lastFrame` is a `RenderStats::PhaseTimings`: the CPU milliseconds the most recent `renderFrame` spent,
split by phase, plus two flags describing what that frame did.

| Field | Meaning |
|---|---|
| `acquireMs` | acquiring the command buffer; ~0 when `acquireFrame()` took it at the top of the iteration |
| `interpMs` | interpolation — reconciling the submission and easing it |
| `composeMs` | composing the viewport image; `0` when the frame skipped it |
| `presentMs` | swapchain acquire (none when the texture was taken at the top of the iteration), blit and submit |
| `presented` | this frame reached the screen |
| `composeSkipped` | the retained output was re-blitted instead of recomposed |

Read it alongside the counters: a phase that grows while its counter holds steady is doing more work per
unit rather than more units of work.

**Count presented frames, not render calls.** On Metal the swapchain is acquired non-blocking, so when the
GPU falls behind the render callback keeps firing at full rate while presents are silently skipped. A frame
rate computed from callbacks reports 60 for a scene the eye sees as frozen. Diff `presentPasses` for the
true rate and read the callback rate beside it — callbacks far above presents means the GPU is behind,
both falling together means a CPU or callback stall.

```cpp
const RenderStats a = renderer.renderStats();
// ... one second of frames ...
const RenderStats b = renderer.renderStats();
const auto fps = b.presentPasses - a.presentPasses;         // what the viewer actually saw
const auto missed = b.presentSkips - a.presentSkips;
if (b.lastFrame.composeMs > 8.0) { /* the image is expensive to draw */ }
```

## Layer-key collision policy

A frame's layers must have unique `z` and unique `key` (see [draw-state.md](draw-state.md)). The
renderer validates this each frame and reacts per a policy you can override:

```cpp
renderer.setLayerCollisionPolicy(LayerKeyCollisionPolicy::Throw);          // fail fast (dev default)
renderer.setLayerCollisionPolicy(LayerKeyCollisionPolicy::WarnAndResolve); // keep a shipped game up
```

The default is `Throw` in debug builds (a collision surfaces the instant its frame runs) and
`WarnAndResolve` in release (a deterministic order is still produced, the game stays up).

## How shaders reach the GPU

The platform authors its shaders once in HLSL and **compiles them to the running platform's native
format at build time** — metallib on macOS (Metal), SPIR-V on Linux (Vulkan), DXIL on Windows (D3D12) —
using that platform's standard tools (`glslang` / `spirv-cross` + the Metal toolchain / `dxc`). Nothing is cross-compiled
and no bytecode is committed; a clone builds its own shaders. At runtime the renderer picks the
variant the live device accepts:

```cpp
std::optional<std::pair<ShaderBytecode, SDL_GPUShaderFormat>>
selectShader(SDL_GPUShaderFormat supported, const ShaderVariants& variants) noexcept;
```

A device never reports a format its backend can't run, and a variant not generated on this platform
is a null entry `selectShader` treats as absent — so the renderer code is identical on every
platform. This is internal plumbing; a consumer never calls it. The shader source and the build-time
generator live under `shaders/` (see `shaders/README.md`); the build-time tools are dependencies of
*building the platform*, never of the shipped binary.

### Two directories of `.hlsli`, and which one is yours

`shaders/` holds shared shader text in two places, working in opposite directions:

- **`shaders/include/`** — the **preambles the build prepends** to a custom shader you register. This is
  what hands your shader `sampleSource()` and the platform cbuffer without you declaring anything. You never
  `#include` these; they are already at the top of your translation unit. See "Custom shader stages" above.
- **`shaders/common/`** — the **platform's own shared kernels**, reached by a real `#include` from
  `shaders/src/`. Only this directory is on the HLSL include search path, which is what stops a custom
  shader from `#include`-ing a declaration it has already been handed.

A custom shader stage neither includes nor is included by anything in `shaders/common/` — the plumbing it gets comes from `shaders/include/` as a prepended preamble, not an `#include`. That includes the emission grammar: a `// @retropp:emission` stage receives `sampleEmission()` the same way (see [Emission: a custom stage's own glow](#emission-a-custom-stages-own-glow)), while the multi-pass blur behind it is the platform's, run before the stage's own fragment, and a `// @retropp:history` stage receives `sampleHistory()` as part of that preamble ([History: a custom stage's previous frame](#history-a-custom-stages-previous-frame)). The layout, and the rule for headers that read shader-declared state, are in [`shaders/README.md`](../../shaders/README.md).

## Where to change things

- **Internal render resolution:** the `Renderer` constructor's `ViewportResolution` (or `EngineConfig::viewport`); during play, `Renderer::viewport`.
- **A new shader / shader edit:** edit the HLSL under `shaders/src/` — the next build regenerates the
  affected per-platform header automatically (`shaders/README.md`).
- **Sampling (crisp vs smoothed):** `Renderer::samplingMode` (`Nearest` / `Bilinear`), or seed it
  from `EngineConfig::enhancements.sampling`.
- **The fill (whole multiples vs the largest scale that fits):** `Renderer::scaleMode` (`Integer` / `Fractional`), or seed it from `EngineConfig::enhancements.scale` — see "Filling the window" above.
- **The frame reaching the window's edges, and where the picture lands:** `Renderer::canvas` (`Picture` / `Output`) and `Renderer::picturePlacement` (`Auto` / `Center` / `Top` / `at(origin)`), or seed them from `EngineConfig::enhancements.canvas` / `.picturePlacement` — see "The canvas" above.
- **The pixel aspect (a console's pixel shape on a television):** `Renderer::pixelAspect` (a `PixelAspect` preset or a raw `{width, height}`), or seed it from `EngineConfig::enhancements.pixelAspect`; honored under `ScaleMode::Fractional` — see "Pixel aspect" above.
- **Analytic-path evaluation (crisp vs smooth edges/displacement):** `Renderer::evaluationGrid`
  (`Viewport` / `Output`), or seed it from `EngineConfig::evaluationGrid` — see "Evaluation grid" above.
- **Window size / presentation scale:** that's `windowScale` + `window().size()` /
  `window().fullscreen()`, on the platform side ([platform-and-windowing.md](platform-and-windowing.md)) —
  the renderer always fills whatever window it's given.
- **Screen-space content effects (wavy water, heat haze):** `FrameDrawState::postEffects` for the
  whole frame, or `DrawLayer::effects` (`Layer` / `Below` scope) for a single layer / everything below a
  layer — see `postEffects` above and [draw-state.md](draw-state.md#screen-space-effects).
- **Scale / rotate / skew / perspective a layer (Mode-7-style floors):** `DrawLayer::transform` (a
  `Transform`) + `DrawLayer::transformEdge` — see [draw-state.md](draw-state.md#transforms).
- **Transform a single sprite (spin/scale/foreshorten about its own pivot):** `Sprite::transform`,
  composing with the layer transform — see [draw-state.md](draw-state.md#per-sprite-transforms).
- **Capture a frame offscreen (thumbnail, screenshot, headless render):** `Renderer::captureViewport`
  on a windowless (`nullptr`-window) renderer — composes on the GPU and downloads pixels, no display
  needed; see "Offscreen capture" above.
- **A screenshot of what the window shows, at any size:** `Renderer::captureOutput` — the frame drawn under the current fill, pixel aspect, placement, canvas and sampling into a target of the size you name; see "Offscreen capture" above.
- **Your own shader effect (the built-ins don't cover it):** `registerPostProcessStage` + a
  `Custom`-kind effect — see "Custom shader stages" above.
- **Post-process display filters (CRT, scanlines):** author them as a `Custom` stage today (a
  full-frame fragment over the composited image), or wait for a planned built-in stage on the
  same chain machinery; the fill + sampling above is the faithful default it builds on.
