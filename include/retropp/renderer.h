#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <unordered_map>
#include <vector>

#include <SDL3/SDL.h>

#include "retropp/atlas_manifest.h"  // AtlasManifest (loadAtlas's return type; re-exported here)
#include "retropp/asset_policy.h"  // AssetPolicy (loadAtlas's optional embed/load override)
#include "retropp/atlas_pack.h"  // detail::AtlasShelves (where the next sheet lands in the store)
#include "retropp/draw_state.h"
#include "retropp/frame_timing.h"  // FrameTiming (the last compose's, which historySpan_ is measured from)
#include "retropp/image.h"        // AssetSlot, ContentKind, ReadOrder, sliceLayout
#include "retropp/interpolation.h"  // Interpolator (the per-id retained mirror)
#include "retropp/literal_path.h"  // LiteralPath (registerPostProcessStage path must be a string literal)
#include "retropp/output.h"
#include "retropp/output_change.h"  // detail::PendingOutputChange (a size change waiting for its frame)
#include "retropp/palette.h"
#include "retropp/shader_format.h"
#include "retropp/shader_registry.h"  // EffectPacker (custom-shader cbuffer packers)
#include "retropp/viewport.h"

namespace retropp {

// The GPU renderer: owns the offscreen internal viewport (an SDL_GPU color target the game
// draws into), the tile-compositing pipeline + indexed-atlas/tilemap/palette textures that
// fill it from submitted draw state, the blit pipeline + sampler that scale it onto the
// swapchain, and the per-frame submission. It is constructed from a live device + window
// (handed out by SdlPlatform) — drawing is the renderer's job, the platform owns
// window/device/input.
//
// Color model: the atlas is INDEXED (one palette index per pixel); palettes are a separate
// amortized resource (uploadPalette → a row of a renderer-owned palette store); each tile cell
// selects a palette within its layer's set; the tile shader applies the color per-pixel. This
// is the faithful GB/C model — color = index + selected palette at render time — not a
// baked-RGBA atlas and not a hardware palette-RAM poke.
//
// renderFrame() composites the submitted FrameDrawState into the offscreen viewport (z-sorted,
// alpha-blended; indexed TILES layers and SPRITES layers — instanced per-sprite quads with
// color-index-0 transparency — interleave by z; frame-level color modifiers fold into the
// final blit) and then blits it onto the swapchain, scaled to the window under the scale mode with
// the leftover as bars. Atlas index
// data and palette color data are each uploaded once (amortized); the draw state references
// them by handle and is rebuilt fresh each frame.
//
// Like SdlPlatform, the renderer needs a live GPU device/swapchain — and so a display the
// headless CI runners lack — so it is exercised by the demos and runtime-verified on a dev
// machine, while its device-free math (draw order, tilemap coordinates, shader-format
// selection) is unit-tested.
class Renderer {
public:
    // The settable default viewport — seeded by EngineConfig::setActive() so a bare
    // `Renderer{device, window}` inherits the host's configured resolution instead of having it
    // threaded to every ctor. ViewportResolution lives in viewport.h (already included). Initializes
    // to GameBoyColor (160×144) — the faithful default until setActive() changes it.
    // viewport(ViewportResolution) is the per-renderer runtime override.
    static inline ViewportResolution defaultViewport = ViewportResolution::GameBoyColor;

    // The settable default blit sampling mode — seeded by EngineConfig::setActive() so a bare
    // `Renderer{device, window}` inherits the host's configured sampling instead of the call site having
    // to apply it. Initializes to Nearest (the faithful crisp-pixel default until setActive() changes it).
    // samplingMode() remains the per-renderer runtime override.
    static inline SamplingMode defaultSamplingMode = SamplingMode::Nearest;

    // The settable default fill — seeded by EngineConfig::setActive() from config.enhancements.scale so a bare
    // `Renderer{device, window}` inherits the host's configured fill. Initializes to Integer (whole multiples
    // until setActive() changes it), on Android to Fractional. scaleMode() remains the per-renderer runtime
    // override.
#if defined(__ANDROID__)
    static inline ScaleMode defaultScaleMode = ScaleMode::Fractional;
#else
    static inline ScaleMode defaultScaleMode = ScaleMode::Integer;
#endif

    // The settable default pixel aspect — seeded by EngineConfig::setActive() from
    // config.enhancements.pixelAspect, honored under ScaleMode::Fractional. Initializes to Square (until
    // setActive() changes it). pixelAspect() remains the per-renderer runtime override.
    static inline PixelAspect defaultPixelAspect = PixelAspect::Square;

    // The settable default canvas — seeded by EngineConfig::setActive() from config.enhancements.canvas.
    // Initializes to Picture (the frame is the picture, until setActive() changes it). canvas() remains the
    // per-renderer runtime override.
    static inline Canvas defaultCanvas = Canvas::Picture;

    // The settable default picture placement — seeded by EngineConfig::setActive() from
    // config.enhancements.picturePlacement. Initializes to Auto (centered on an output wider than tall, at the top
    // of one taller than wide, until setActive() changes it). picturePlacement() remains the per-renderer runtime
    // override.
    static inline PicturePlacement defaultPicturePlacement = PicturePlacement::Auto;

    // The settable default for automatic interpolation — seeded by EngineConfig::setActive() from
    // EngineConfig::interpolation so a bare `Renderer{device, window}` inherits the host's choice.
    // Initializes to true (the smooth baseline). automaticInterpolation() is the per-renderer runtime override.
    static inline bool defaultInterpolation = true;

    // The settable default evaluation grid — seeded by EngineConfig::setActive() from
    // EngineConfig::evaluationGrid so a bare `Renderer{device, window}` inherits the host's choice.
    // Initializes to Viewport (crisp — the analytic paths evaluate on the viewport grid, so the upscaled
    // image is pixel-identical to the viewport-resolution rasterization). evaluationGrid() is the
    // per-renderer runtime override. (EvaluationGrid lives in output.h beside SamplingMode.)
    static inline EvaluationGrid defaultEvaluationGrid = EvaluationGrid::Viewport;

    // Creates the offscreen viewport target, the tile + blit pipelines (selecting the
    // bytecode format the device accepts), and a nearest sampler. Throws std::runtime_error
    // on any GPU resource-creation failure. The window must already be claimed for the
    // device (SdlPlatform does this at construction). `viewport` defaults to `defaultViewport`
    // (GameBoyColor until setActive() changes it).
    //
    // `window == nullptr` builds a COMPOSE-ONLY renderer: it creates the device-side compose
    // resources but no blit pipeline and never acquires a swapchain, so it composes + captures the
    // viewport offscreen (captureViewport) but cannot present (renderFrame's blit is skipped). The
    // only thing the windowed path needs the window for is the swapchain-format query the blit
    // pipeline is built against; compose needs only the device. This is the offscreen-capture seam.
    Renderer(SDL_GPUDevice* device, SDL_Window* window, ViewportResolution viewport = defaultViewport);
    ~Renderer();

    Renderer(const Renderer&)            = delete;
    Renderer& operator=(const Renderer&) = delete;

    // Upload an INDEXED tile/sprite atlas once (amortized — at load time / tileset swap), returning
    // its AtlasManifest — the sheet: the uploaded-atlas handle plus the carved slots (where only the
    // handle is wanted, write the projection explicitly: `sheet.atlasId`). ONE palette index per
    // pixel, stored as R32_UINT so a pixel can address an arbitrary palette — NOT RGBA; color comes
    // from a palette at render time. 8-bit and 16-bit source indices are widened into the 32-bit
    // texel; a 32-bit source uploads directly. The renderer owns the GPU texture; the handle stays
    // valid until releaseAtlas retires it or the renderer is destroyed. Throws std::runtime_error on a GPU
    // failure, on a sheet the store cannot hold at its largest size (16384 × 16384), and on a 16385th
    // sheet held at once, with nothing minted.
    //
    // Every upload declares the sheet's CARVE — the meaning slot resolution (atlasSlot, an
    // AnimationFrame's tile()/size()) reads the sheet through. The three-argument form carves Single:
    // the whole image is one asset (slot 0). The assetSize/kind form declares a grid, in the same
    // sentence loadAtlas speaks minus the decode — one carve per sheet, stated at upload.
    //
    // `transparent` is this sheet's structural transparent-index set: the palette indices that render
    // as HOLES (discarded, revealing whatever is behind them). BOTH the tile and sprite paths honor
    // it. The default TransparentIndices::None ({}) declares no structural hole → every index draws
    // (subject only to its palette entry's own alpha — material transparency). Game-Boy-style art opts
    // its OBJ hole in with TransparentIndices::GameBoy ({0}); an arbitrary set is
    // TransparentIndices::of({...}).
    AtlasManifest uploadAtlas(const std::uint8_t*  indices, int width, int height, TransparentIndices transparent = TransparentIndices::None);
    AtlasManifest uploadAtlas(const std::uint16_t* indices, int width, int height, TransparentIndices transparent = TransparentIndices::None);
    AtlasManifest uploadAtlas(const std::uint32_t* indices, int width, int height, TransparentIndices transparent = TransparentIndices::None);
    AtlasManifest uploadAtlas(const std::uint8_t* indices, int width, int height,
                              AssetDimensions assetSize, ContentKind kind,
                              ReadOrder order = ReadOrder::LeftRightThenDown, int count = 0,
                              TransparentIndices transparent = TransparentIndices::None,
                              int framesPerAnimation = 0);
    AtlasManifest uploadAtlas(const std::uint16_t* indices, int width, int height,
                              AssetDimensions assetSize, ContentKind kind,
                              ReadOrder order = ReadOrder::LeftRightThenDown, int count = 0,
                              TransparentIndices transparent = TransparentIndices::None,
                              int framesPerAnimation = 0);
    AtlasManifest uploadAtlas(const std::uint32_t* indices, int width, int height,
                              AssetDimensions assetSize, ContentKind kind,
                              ReadOrder order = ReadOrder::LeftRightThenDown, int count = 0,
                              TransparentIndices transparent = TransparentIndices::None,
                              int framesPerAnimation = 0);

    // A loaded PNG must NOT be pushed straight to uploadAtlas — that bypasses the slicing system. Load
    // an image via loadAtlas() (below), which slices it into an addressable AtlasManifest; uploadAtlas
    // is only for raw index arrays you author yourself. This overload exists solely to make the
    // image → uploadAtlas route an error: it always throws std::logic_error. (Taking a LoadedImage's
    // .indices.data() and calling a raw-pointer overload can't be caught at the type level — that path
    // is, by construction, the deliberate "I'm specifying the bytes myself" escape hatch — but handing
    // a whole LoadedImage to uploadAtlas is the obvious mistake, and it now fails loudly.)
    AtlasManifest uploadAtlas(const LoadedImage&);

    // Load an indexed PNG, upload it as ONE atlas, and slice it into addressable sub-asset slots —
    // the ergonomic chain over loadPng → uploadAtlas → sliceLayout. Returns an
    // AtlasManifest { atlas, slots } whose `slots[i]` carries the i-th carved asset's top-left atlas
    // cell + dimensions (in `order`, per `kind`). `order` defaults to the western LeftRightThenDown.
    // `count` caps how many assets are carved (0 = the whole grid; a positive count emits only the
    // first `count` in read order — for a sheet with room for more cells than the art uses, so the
    // manifest holds exactly the real assets, not trailing empties; see sliceLayout). `transparent`
    // passes straight through to uploadAtlas (the structural transparent-index set — None = no hole).
    // A degenerate slice yields an empty `slots` (sliceLayout never throws); a load / decode /
    // GPU failure throws std::runtime_error (loadPng's + uploadAtlas's contract).
    //
    // `framesPerAnimation` is recorded on the returned manifest (AtlasManifest::framesPerAnimation) for
    // an AnimationSeries sheet — the grid holds multiple animations, this many frames each, so
    // manifest.animation(g) yields each animation's run. It is consulted ONLY for ContentKind::AnimationSeries
    // (grouping is a manifest concern, not a carve concern — the slot carve is identical for every grid
    // kind); 0 (the default) leaves the manifest ungrouped. `count`, if set, caps the flat carve first;
    // grouping then applies to the capped result.
    //
    // The path is a LITERAL, project-root-relative logical path (a string literal — the build-time scan
    // reads it to bake or copy the asset, so a runtime/computed path is a compile error; load a runtime
    // file with loadAtlasFromMemory(readFile(...)) instead). `policy` selects whether the
    // atlas image is read from disk (LoadFromPath) or decoded from bytes baked into the binary at build
    // time (Embed). nullopt (the default) falls through to loadAtlas's per-type default (LoadFromPath —
    // atlases are the copyright surface). A LoadFromPath asset resolves against the runtime asset root
    // (assetRoot()); an Embed asset the build did not bake falls through to that disk read.
    AtlasManifest loadAtlas(LiteralPath path, AssetDimensions assetSize,
                            ContentKind kind, ReadOrder order = ReadOrder::LeftRightThenDown,
                            int count = 0, TransparentIndices transparent = TransparentIndices::None,
                            int framesPerAnimation = 0, std::optional<AssetPolicy> policy = {});
    // Same, from an in-memory PNG byte span (headless tests, embeddable assets).
    AtlasManifest loadAtlasFromMemory(std::span<const std::uint8_t> bytes, AssetDimensions assetSize,
                                      ContentKind kind, ReadOrder order = ReadOrder::LeftRightThenDown,
                                      int count = 0, TransparentIndices transparent = TransparentIndices::None,
                                      int framesPerAnimation = 0);

    // Release an uploaded sheet. Its room in the store is reclaimed, its handle is retired, and a cell or
    // sprite that still names it draws nothing — what a handle nobody minted draws. The next upload may take
    // the retired handle, so a game that uploads what a scene needs and releases it when the scene ends holds
    // the scene's sheets and no more. Throws std::invalid_argument when `id` names no uploaded sheet, a
    // released one included.
    void releaseAtlas(AtlasId id);

    // Upload one palette's colors once (amortized — on change), returning the handle the draw
    // state's palette set references. ARBITRARY entry count — no cap: the colors are
    // written to a flat, contiguous renderer-owned palette store — into the entries a released palette
    // held when they fit, else at its end (the returned PaletteId IS this palette's flat offset into it),
    // and the store texture grows to fit. Valid until releasePalette frees it or the renderer is destroyed.
    // Throws std::runtime_error on a GPU failure.
    //
    // The store keeps 16-bit-per-channel color. The Rgba8 overload widens each entry losslessly
    // (×257, so 255 → 65535); the Rgba16 overload (for a 16-bit color source) is written direct. Both
    // produce identical output for an 8-bit palette — the shader samples the UNORM store as float4
    // either way.
    PaletteId uploadPalette(std::span<const Rgba8> colors);
    PaletteId uploadPalette(std::span<const Rgba16> colors);

    // Change an uploaded palette's colors in place. The palette keeps its PaletteId: every cell and
    // sprite that names it draws the new colors from the next frame on, a frame whose structure has not
    // otherwise changed included. `colors` holds exactly the palette's entry count as uploaded — a cell
    // may index any entry, so the count is part of what the handle means. Rgba8 widens ×257 as
    // uploadPalette does; Rgba16 is written direct. Throws std::invalid_argument, with nothing written,
    // when `id` is not the first entry of an uploaded palette or `colors.size()` differs from that
    // palette's count; std::runtime_error on a GPU failure.
    //
    // The colors travel in the next frame's copy pass, so a set of palettes changed between two frames
    // costs one submission for the set, and the store does not grow — a palette edited live, a color at
    // a time, is this call once per change.
    void updatePalette(PaletteId id, std::span<const Rgba8> colors);
    void updatePalette(PaletteId id, std::span<const Rgba16> colors);

    // Release an uploaded palette. Its entries are free for a palette uploaded later that fits them, so a
    // game that uploads a scene's palettes and releases them when the scene ends does not grow the store.
    // The colors stay as they were, so a cell or sprite that still names the handle draws whatever is written
    // there next. Throws std::invalid_argument when `id` is not the first entry of an uploaded palette.
    void releasePalette(PaletteId id);

    // Load a color PNG as a palette: decode it, slice it one-pixel-per-entry in `order`, and upload the
    // entries to the palette store — the color-store sibling of loadAtlas (which uploads to the atlas
    // store). Returns the PaletteId of the first entry; the entries are contiguous, so a cell/sprite that
    // names this palette selects entry k by index k (no manifest — palette entries don't scatter the way
    // sliced atlas sub-assets do). `order` defaults to the western LeftRightThenDown; `count` caps how
    // many entries are taken (0 = every pixel; past capacity clamps + logs, per readOrderCells). A
    // truecolor (RGBA) PNG is required — an indexed source throws std::runtime_error (slicePaletteImage's
    // contract); a load / decode / GPU failure throws std::runtime_error.
    //
    // The path is a LITERAL, project-root-relative logical path (a string literal — the build-time scan
    // reads it to bake or copy the asset, so a runtime/computed path is a compile error). `policy` selects
    // whether the image is read from disk (LoadFromPath) or decoded from bytes baked into the binary at
    // build time (Embed). nullopt (the default) falls through to loadPaletteImage's per-type default
    // (Embed — a palette image is bespoke build-time color data, like a map PNG). A LoadFromPath asset
    // resolves against the runtime asset root (assetRoot()); an Embed asset the build did not bake falls
    // through to that disk read.
    //
    // There is no FromMemory sibling: a palette is already buildable directly from color data via
    // uploadPalette (which takes Rgba8 / Rgba16 spans). For a runtime-supplied palette PNG, compose the
    // public primitives — uploadPalette(slicePaletteImage(loadPngFromMemory(bytes), order, count)).
    PaletteId loadPaletteImage(LiteralPath path,
                               ReadOrder order = ReadOrder::LeftRightThenDown,
                               int count = 0,
                               std::optional<AssetPolicy> policy = {});

    // Upload one truecolor image once, returning the handle a raster layer names (RasterContent::image)
    // to show it. The renderer owns one texture per image, at the depth the pixels need: the Rgba8 form
    // lands in an 8-bit texture; the Rgba16 form lands in a 16-bit texture, or in an 8-bit one when every
    // channel of every pixel is an 8-bit value widened ×257 (the depth loadPng gives an 8-bit source),
    // which draws identically and holds half the memory. `pixels` is row-major, `width * height` entries,
    // read during the call and not kept. Valid until the renderer is destroyed (no eviction). Throws
    // std::invalid_argument, with nothing minted, on a non-positive dimension or a span shorter than
    // `width * height`; std::runtime_error on a GPU failure.
    //
    // A raster layer that names an image uploads nothing per frame: the texture is bound as it is, so
    // many image layers cost their composites and no transfer. A raster the program redraws stays the
    // `pixels` form, with its generation.
    ImageId uploadImage(std::span<const Rgba8>  pixels, int width, int height);
    ImageId uploadImage(std::span<const Rgba16> pixels, int width, int height);

    // Load a truecolor PNG as an image: decode it and upload it — the image sibling of loadPaletteImage
    // (which slices a color PNG into palette entries) and loadAtlas (which uploads an indexed PNG as a
    // sheet). Returns the ImageId a raster layer names. A truecolor (RGB / RGBA) PNG is required — an
    // indexed or grayscale source is atlas art and throws std::runtime_error (load it with loadAtlas);
    // a load / decode / GPU failure throws std::runtime_error. An 8-bit PNG lands in an 8-bit texture, a
    // 16-bit PNG in a 16-bit one; alpha is carried per pixel and composites over the layers beneath.
    //
    // The path is a LITERAL, project-root-relative logical path (a string literal — the build-time scan
    // reads it to bake or copy the asset, so a runtime/computed path is a compile error; load a runtime
    // file with loadImageFromMemory(readFile(...)) instead). `policy` selects whether the image is read
    // from disk (LoadFromPath) or decoded from bytes baked into the binary at build time (Embed). nullopt
    // (the default) falls through to loadImage's per-type default (LoadFromPath — an image is art, the
    // copyright surface, as an atlas is). A LoadFromPath asset resolves against the runtime asset root
    // (assetRoot()); an Embed asset the build did not bake falls through to that disk read.
    ImageId loadImage(LiteralPath path, std::optional<AssetPolicy> policy = {});
    // Same, from an in-memory PNG byte span (headless tests, a file read at runtime).
    ImageId loadImageFromMemory(std::span<const std::uint8_t> bytes);

    // Bake a closed curve boundary into a signed-distance mask once, returning a handle a region references
    // via ShapePoints::curveMask. A cubic / Catmull-Rom / arbitrary boundary has no closed-form GPU distance;
    // Curve::signedDistance is sampled over the boundary's bounding box (inflated by `padding` px so radius /
    // stroke inflation up to that margin reads a valid distance) into an R16_FLOAT field, uploaded as a
    // bilinear-sampled texture. `maxResolution` caps the field's longer axis (the shorter scales by aspect).
    // Bake once at setup; a region samples it every frame, and the region transform moves / scales / skews it
    // with no re-bake. The renderer owns the texture; the handle stays valid until the renderer is destroyed
    // (no eviction). Linear + quadratic boundaries do not need a mask — they are exact analytically. Throws
    // std::runtime_error on a GPU failure.
    CurveMaskId bakeCurveMask(const Curve& boundary, float padding = 8.0f, int maxResolution = 256);

    // The one-call ergonomic over bakeCurveMask: bake `boundary`'s mask and return a ready region shape whose
    // boundary IS the curve and whose curveMask is the baked handle (`radius` inflates it, `t` warps it). The
    // default authoring path for a cubic / arbitrary curved region — equivalent to
    // ShapePoints::fromCurve(boundary, radius, t) with .curveMask set from bakeCurveMask(boundary, ...).
    [[nodiscard]] ShapePoints bakeCurveRegion(const Curve& boundary, float radius = 0.0f, Transform t = {},
                                              float padding = 8.0f, int maxResolution = 256);

    // Register a game-authored custom shader stage BY PATH, returning a handle the draw state
    // references via ScreenSpaceEffect{ .kind = Custom, .customShader = <handle> } at EITHER scope — per-
    // layer (DrawLayer::effect) or frame-level (postEffects). A custom shader is a first-class effect kind,
    // composing with the built-ins in the same machinery and driven by the SAME inline parameter fields:
    //
    //   auto stage = renderer.registerPostProcessStage("game/shaders/my_effect.frag.hlsl");
    //
    // That path is the whole registration — no ShaderVariants, no generated-header include, no CMake rule,
    // no uniform struct or size. A build-time source scan (CMake retropp_autocompile_shaders) sees the
    // `.hlsl` path referenced in the code, INJECTS the standard preamble (the source texture + sampler +
    // sampleSource() + the platform edge-mode cbuffer at b0; shaders/include/retropp_effect.hlsli), compiles
    // it to this platform's GPU bytecode, embeds it, REFLECTS the shader's OWN parameter cbuffer (its own
    // named fields at b1/space3) into a generated packer, and registers it under that exact path string.
    // The game's shader is therefore its OWN cbuffer + a `main()` body that samples through sampleSource();
    // the game sets the shader's OWN reflected params as inline fields on the effect (.kind = Custom,
    // .customShader = <handle>, .<param> = …), exactly like a built-in. Two pipelines are built once
    // (no-blend replace for frame-level / Below, premultiplied-over for Layer); handles stay valid until
    // the renderer is destroyed.
    //
    // The path is a LiteralPath: it MUST be a string literal, because the build-time scan reads it out of
    // the source verbatim. Passing a runtime variable / std::string / computed path is a COMPILE error
    // (see literal_path.h) — not a runtime surprise. The runtime std::runtime_error below is the residual
    // backstop for a literal referenced from a source the scan does not read (e.g. a header): no shader
    // was compiled for it. The ShaderVariants overload is the lower-level seam the path form resolves to.
    PostProcessStageId registerPostProcessStage(LiteralPath shaderPath);
    PostProcessStageId registerPostProcessStage(const ShaderVariants& fragment);

    // One frame: composite the submitted INDEXED TILES + SPRITES layers into the offscreen
    // viewport (z-sorted, alpha-blended; per-tile palette-select + flip applied in-shader from
    // the layer's palette set), run the frame-level post-process chain (frame.postEffects; an
    // empty chain is a no-op), then blit the result to the swapchain, scaled to the window under the
    // scale mode with the leftover as bars, with the frame-level color transform. A frame it presents
    // publishes the rect it drew the viewport into (output_rect.h), which the platform maps the pointer
    // against. Throws std::invalid_argument on a layer-key collision
    // when the collision policy is Throw (the default in debug builds; see setLayerCollisionPolicy).
    //
    // When interpolation is on (the default), the renderer reads the
    // run loop's sub-tick factor + tick signal from the frame-timing channel (frame_timing.h), reconciles
    // this submission into its per-id retained mirror once per tick, and composites each layer/sprite eased
    // between its previous and current tick state — so the game submits its latest state and the platform
    // blends. With interpolation off (automaticInterpolation(false)) the submission composites verbatim.
    void renderFrame(const FrameDrawState& frame);

    // Automatic interpolation, runtime-dynamic. A renderer starts at defaultInterpolation (seeded from
    // EngineConfig::interpolation by setActive()); this toggles it on the fly. On: ease each object between
    // its previous and current sim-tick state by the loop's sub-tick factor (the per-id mirror tracks the
    // last two ticks). Off: composite each submission exactly as given (no mirror, no blend).
    void               automaticInterpolation(bool enabled) noexcept { interpolation_ = enabled; }
    [[nodiscard]] bool automaticInterpolation() const noexcept { return interpolation_; }

    // Evaluation grid, runtime-dynamic. A renderer starts at defaultEvaluationGrid (seeded from
    // EngineConfig::evaluationGrid by setActive()); this is the runtime override — call it to switch the
    // analytic paths' evaluation granularity on the fly (e.g. a settings toggle). Viewport = the analytic
    // math (transformed tiles, effect regions, displace/ripple) evaluates on the viewport grid, so the
    // upscaled image is pixel-identical to the viewport-resolution rasterization (crisp); Output = evaluate
    // per output pixel (smooth edges/displacement under upscale). A mathematical no-op when the compositor
    // runs at viewport resolution — the choice only bites once placement composites onto a finer grid.
    void                 evaluationGrid(EvaluationGrid grid) noexcept { evaluationGrid_ = grid; }
    [[nodiscard]] EvaluationGrid evaluationGrid() const noexcept { return evaluationGrid_; }

    // Compose `frame` and download the finished viewport image as packed Rgba8 (viewport width × height,
    // row-major, top-to-bottom). Runs the same compose path renderFrame blits — copy pass, layer
    // composite, post-process chain — then downloads the composed offscreen image instead of presenting
    // it (the swapchain blit is skipped; the composed viewport is the captured subject). Blocks on a fence
    // until the download lands. The offscreen intermediates are R16G16B16A16_FLOAT (a color channel may
    // exceed 1); the download quantizes each channel with round(clamp(v,0,1)·255) — the same 8-bit clamp
    // the swapchain blit applies — so the result matches what a present would show. This is the
    // offscreen-capture seam for the golden-readback harness, not part of the runtime render loop. Works
    // on any renderer (windowed or compose-only).
    [[nodiscard]] std::vector<Rgba8> captureViewport(const FrameDrawState& frame);

    // Compose `frame` at an explicit compose scale and download the finished image (composeScale·viewport
    // wide × tall, packed Rgba8, row-major top-to-bottom). captureViewport(frame) is exactly this at scale 1
    // — the byte-identical golden-capture path. A scale > 1 composes on the finer grid the interpolation path
    // uses, so it captures the output-resolution image the current evaluation grid produces (Viewport →
    // pixel-identical to the scale-1 capture nearest-upscaled; Output → the smooth output-res evaluation).
    // The parity seam for the crisp harness — not part of the runtime render loop; works on any renderer.
    [[nodiscard]] std::vector<Rgba8> captureViewport(const FrameDrawState& frame, int composeScale);

    // What a window of `output` pixels would show: the frame composed as captureViewport composes it — the
    // submission as given, no interpolation — at the compose scale the window path would use for a drawable of
    // this size, then drawn into an offscreen target of this size under the current scale mode, pixel aspect,
    // placement and sampling, the bars opaque black, and downloaded as packed Rgba8: output.width × output.height
    // pixels, row-major, top row first. Under Canvas::Output the result is the canvas: the picture where the
    // placement puts it, the virtual controls drawn, the rest black. Works on any renderer, a windowless one included.
    // Blocks until the download lands; a capture, not part of the per-frame loop. A non-positive size returns no
    // pixels.
    [[nodiscard]] std::vector<Rgba8> captureOutput(const FrameDrawState& frame, PixelSize output);

    // The platform renderer. A program constructs exactly one, and Sprite::mask / freezeMask / maskShape
    // resolve a sprite's AtlasId against its already-uploaded atlas pixels through this handle. Throws
    // std::logic_error if called before the renderer is constructed.
    [[nodiscard]] static const Renderer& instance();

    // The uploaded pixel size of an atlas, or {0, 0} for an unknown id. Reads the CPU atlas mirror the
    // upload already keeps; the sprite shape query's cell math uses it.
    [[nodiscard]] PixelSize atlasPixelSize(AtlasId atlas) const noexcept;

    // Is the atlas pixel at (x, y) VISIBLE — its palette index is not a structural hole for that sheet? An
    // out-of-bounds coordinate or an unknown atlas is not visible. This is the device-free coverage read the
    // sprite shape query answers contains() with, off the same CPU atlas mirror the upload keeps — no GPU.
    [[nodiscard]] bool atlasVisibleAt(AtlasId atlas, int x, int y) const noexcept;

    // Slot `slotIndex` of a sheet — its top-left atlas cell + pixel size, exactly the values the
    // sheet's AtlasManifest carries at [slotIndex], resolved arithmetically from the slice geometry
    // recorded at upload (no slot list is consulted). This is how a sheet named only by its AtlasId
    // answers slot → cell/size — an AnimationFrame's tile()/size() read. Returns AssetSlot{} (and
    // logs a warning) for an unknown atlas or an index at/past the carved slot count.
    [[nodiscard]] AssetSlot atlasSlot(AtlasId atlas, std::size_t slotIndex) const noexcept;

    // The runtime reaction when a frame submits colliding layer keys (duplicate z or label).
    // Defaults to kDefaultCollisionPolicy (Throw in debug, WarnAndResolve in release); a host
    // can override it (e.g. force Throw in a soak test, or WarnAndResolve in a kiosk build).
    void setLayerCollisionPolicy(LayerKeyCollisionPolicy policy) noexcept { collisionPolicy_ = policy; }
    [[nodiscard]] LayerKeyCollisionPolicy layerCollisionPolicy() const noexcept { return collisionPolicy_; }

    // Blit sampling, runtime-dynamic. A renderer starts at defaultSamplingMode (seeded from
    // config.enhancements.sampling by EngineConfig::setActive(), so the call site doesn't apply it); this
    // is the runtime override — call it to switch sampling on the fly (e.g. a settings toggle).
    // Nearest = crisp pixels (the faithful default); Bilinear = a softer picture — output.h says what each is
    // under each scale mode. Both samplers are created at construction; the blit binds the one this selects.
    // How the viewport fills the window is scaleMode below.
    void samplingMode(SamplingMode mode) noexcept { sampling_ = mode; }
    [[nodiscard]] SamplingMode samplingMode() const noexcept { return sampling_; }

    // The fill, runtime-dynamic. A renderer starts at defaultScaleMode / defaultPixelAspect (seeded from
    // config.enhancements by EngineConfig::setActive()); these are the runtime overrides — a settings toggle.
    // Integer draws the viewport at the largest whole multiple that fits; Fractional at the largest scale that
    // fits with the pixel aspect applied, each viewport pixel a solid block whose edges one output pixel carries
    // in proportion (output.h). The pixel aspect is honored under Fractional. Output SIZE is the window's,
    // owned by the platform (window().size()), under either mode. On Android the output is the screen's safe area.
    // The picture's place in the output is picturePlacement below; what the frame covers is canvas below.
    void scaleMode(ScaleMode mode) noexcept { scaleMode_ = mode; }
    [[nodiscard]] ScaleMode scaleMode() const noexcept { return scaleMode_; }
    void pixelAspect(PixelAspect aspect) noexcept { pixelAspect_ = aspect; }
    [[nodiscard]] PixelAspect pixelAspect() const noexcept { return pixelAspect_; }

    // What the frame covers, runtime-dynamic. A renderer starts at defaultCanvas (seeded from
    // config.enhancements.canvas by EngineConfig::setActive()). Under Canvas::Output the picture is placed in the
    // output and the virtual controls' layer is composed over the canvas, above the picture; Canvas::Picture is the
    // picture alone. A change takes effect at the next frame.
    void canvas(Canvas canvas) noexcept { canvas_ = canvas; }
    [[nodiscard]] Canvas canvas() const noexcept { return canvas_; }

    // Where the picture lands in the output, runtime-dynamic (geometry.h: PicturePlacement). A renderer starts at
    // defaultPicturePlacement (seeded from config.enhancements.picturePlacement by EngineConfig::setActive()). The
    // fill's size is unchanged by it. A change takes effect at the next frame.
    void picturePlacement(PicturePlacement placement) noexcept { picturePlacement_ = placement; }
    [[nodiscard]] PicturePlacement picturePlacement() const noexcept { return picturePlacement_; }

    // The output in viewport pixels, the picture at {0, 0, width, height} inside it, in force for the tick or frame
    // it is called from: under Canvas::Output the rect the output covers (canvasBoundsOf, geometry.h — its first
    // and last column or row may lie partly off the glass), the one the frame drawn from the previous tick
    // published, or with a size or window size waiting, the one the first frame at those sizes will draw with;
    // before a first frame, the rect of the window as it is. Under Canvas::Picture, and with no window, the
    // viewport's own rect.
    [[nodiscard]] IntRect canvasBounds() const noexcept;

    // The picture's size, runtime-dynamic beside the fill and the sampling. A renderer starts at the viewport it
    // is constructed with (defaultViewport unless the constructor is given one). A size set during a tick goes
    // into force with the next tick, together with a window size asked for in the same tick through
    // platform.window().size(…): the picture and the window change on one frame. The rest of the setting tick,
    // and every frame drawn from it, keep the sizes they were built for, so nothing the tick laid out or read is
    // drawn into a picture of another shape. The frame drawn from the setting tick publishes (output_rect.h) the
    // rect and viewport the new sizes draw with, so the next tick reads the pointer in the new picture's pixels,
    // under the window size it is about to have; once that frame is submitted, the window takes its new size.
    // Every frame until the next tick draws the picture in force where the last frame drew it. The next tick reads
    // the size from viewport(), and the frame drawn from it, the first in the resized window, recreates the
    // compose targets and composes whatever the submission. Every object in that frame is placed where its tick
    // puts it, with no ease from the previous picture's pixels; easing resumes from there. The same value as the
    // size in force changes nothing, and drops a waiting size. A change of size releases every
    // `// @retropp:history` stage's retained image, so the first frame at the new size reads the source. Without
    // a window size asked for, the window keeps its size and the fill draws the picture set into it. The setter
    // allocates and submits nothing; a GPU resource-creation failure at the first frame at the new size throws
    // std::runtime_error, as at construction. The renderer reads the tick count from the frame-timing channel
    // (frame_timing.h), which RunLoop publishes; a program that drives renderFrame without RunLoop publishes it
    // itself with publishFrameTiming. viewport() reads the size in force for the tick or frame it is called from.
    void viewport(ViewportResolution viewport) noexcept;
    [[nodiscard]] ViewportResolution viewport() const noexcept;

    // The renderer's diagnostic surface: cumulative work counters since construction, plus what the most
    // recent frame spent phase by phase.
    //
    // The counters say how much per-layer upload and full-frame compose work the renderer issued versus
    // skipped as redundant. A game reads these to confirm the redundant-work elimination is engaging — on a
    // still screen the skip counters climb while the issued counters hold steady; under motion they invert.
    // Each `*Skips` is meaningful against its issued counterpart (the pair is the ratio).
    //
    // Snapshot by value — the caller reads a copy, not a live handle.
    struct RenderStats {
        std::uint64_t tilemapUploads = 0;  // per-layer tilemap-texture uploads issued
        std::uint64_t tilemapSkips   = 0;  // ...skipped (cell content unchanged since the last upload)
        std::uint64_t spriteUploads  = 0;  // per-layer sprite-record buffer uploads issued
        std::uint64_t spriteSkips    = 0;  // ...skipped (built records unchanged)
        std::uint64_t rasterUploads  = 0;  // per-layer raster uploads issued
        std::uint64_t rasterSkips    = 0;  // ...skipped (the raster's generation had not moved)
        std::uint64_t composePasses  = 0;  // full-frame composes run (both renderFrame and captureViewport)
        std::uint64_t composeSkips   = 0;  // ...skipped (frame bit-identical → retained output re-blitted)
        std::uint64_t presentPasses  = 0;  // renderFrame calls that blitted a swapchain texture
        std::uint64_t presentSkips   = 0;  // ...that had none to blit (no window, or not ready this frame)
        std::uint64_t acquiredAhead  = 0;  // presentPasses whose swapchain texture was taken at the top of the
                                           // host's iteration (frame_acquire.h)

        // What the last renderFrame spent, in milliseconds of CPU time, split by phase. Read alongside the
        // counters: a phase that grows while its counter holds steady is doing more work per unit, not more
        // units of work.
        //
        // `presented` is the honest source of frame rate. The Metal path acquires the swapchain
        // non-blocking, so the render callback keeps firing at full rate while presents are silently
        // skipped — counting callbacks reports 60 for a scene the eye sees as frozen. Count presented
        // frames instead, and read the callback rate beside it: callbacks far above presents is a GPU that
        // has fallen behind, both falling together is a CPU or callback stall.
        struct PhaseTimings {
            double acquireMs      = 0.0;    // acquiring the command buffer; ~0 when acquireFrame() took it at the
                                            // top of the iteration
            double interpMs       = 0.0;    // interpolation reconcile + interpolate
            double composeMs      = 0.0;    // composing the viewport image; 0 when the frame skipped it
            double presentMs      = 0.0;    // swapchain acquire (none when the texture was taken at the top of
                                            // the iteration), blit and submit
            bool   presented      = false;  // this frame reached the screen
            bool   composeSkipped = false;  // the retained output was re-blitted instead of recomposed
        };
        PhaseTimings lastFrame{};

        // The atlas store's texture, in texels. A game that uploads a scene's sheets and releases them when
        // the scene ends reads a size that holds steady from one scene to the next.
        int atlasStoreWidth  = 0;
        int atlasStoreHeight = 0;
    };

    // A snapshot of the diagnostic surface, by value.
    [[nodiscard]] RenderStats renderStats() const noexcept { return renderStats_; }

private:
    // An uploaded indexed atlas: not its own texture — every atlas lives as a region of the single
    // atlas store (atlasStore_), laid out on shelves, exactly as every palette lives in the flat palette
    // store. `data` is the CPU mirror of this atlas's R32_UINT pixels (kept so the store can be rewritten
    // when the sheets are laid out afresh, mirroring paletteData_); `width`/`height` are its pixel
    // dimensions (tile-grid addressing); `transparent` its structural transparent-index set ({} = none);
    // `storeY` its top row and `storeX` its left column in the store. AtlasId = index. A released entry
    // keeps its index with nothing in it, so the handle can be minted again.
    // One atlas's row of the region table: where it sits in the store (its column in the low 16 bits of
    // `place`, its row in the high 16), how many tile columns it has, and its transparent-index set as a
    // 64-bit mask split across two words (bit i set => index i is a hole). Four R32_UINT words, which is
    // the texel both frag stages Load by atlas handle.
    struct AtlasRegionWords {
        std::uint32_t place         = 0;
        std::uint32_t cols          = 0;
        std::uint32_t transparentLo = 0;
        std::uint32_t transparentHi = 0;
    };

    struct AtlasEntry {
        std::vector<std::uint32_t> data;
        int                width = 0, height = 0, storeY = 0;
        TransparentIndices transparent{};
        // The slice geometry loadAtlas carved this sheet with — upload-time asset metadata, like
        // width/height/transparent above (slotCount 0 = uploaded without slicing, e.g. bare uploadAtlas).
        // atlasSlot() resolves a slot index arithmetically from these, so a sheet named only by its
        // AtlasId (an AnimationFrame's `.sheet`) answers slot → cell/size with no manifest retained.
        AssetDimensions    slotSize{};
        ContentKind        slotKind  = ContentKind::Single;
        ReadOrder          slotOrder{};
        int                slotCount = 0;
        int                storeX    = 0;
        bool               released  = false;
    };
    // A baked curve signed-distance mask: its own R16_FLOAT texture (sampled, bilinear) plus the shape-local
    // bake box the shader maps fragments into. CurveMaskId is 1-based (0 = none); curveMasks_[id − 1] is this.
    struct CurveMaskEntry {
        SDL_GPUTexture* texture = nullptr;
        Vec2            bakeMin{};      // bake box min corner (shape-local px)
        Vec2            bakeExtent{};   // bake box size (shape-local px)
        int             width = 0, height = 0;
    };
    // An uploaded image: its own texture (R8G8B8A8_UNORM or R16G16B16A16_UNORM, whichever its pixels
    // need), at the image's dimensions. ImageId is 1-based (0 = none); images_[id − 1] is this. A raster
    // layer that names it binds the texture as it is — there is no transfer beside it, because nothing is
    // uploaded after the call that made it.
    struct ImageTex {
        SDL_GPUTexture* texture = nullptr;
        int             width   = 0;
        int             height  = 0;
    };
    // A per-layer tilemap cell texture (R32_UINT, packTileCell'd), recreated when its tile
    // dimensions change, and the state that lets the slot skip re-uploading unchanged content.
    struct TilemapTex {
        SDL_GPUTexture*             texture = nullptr;
        int                         widthInTiles  = 0;
        int                         heightInTiles = 0;
        // Upload-skip state. `staging` is the retained CPU pack target (reused every frame — no
        // per-frame allocation); `transfer` is the slot's pooled transfer buffer (sized to content,
        // released + recreated with the texture on a dims change, mapped with cycle=true). `sig`
        // records what the last upload stored: None never skips (fresh slot / just recreated), Hashed
        // skips when the packed-cell hash matches (the auto path), Manual holds a caller-declared upload
        // (the contentChanged path) whose content is valid but whose hash was never computed. Storing the
        // KIND keeps a Manual slot from ever producing a false auto-path skip against its stale hash.
        enum class TileSig : std::uint8_t { None, Hashed, Manual };
        TileSig                     sig = TileSig::None;
        std::uint64_t               contentHash = 0;
        std::vector<PackedTileCell> staging;
        SDL_GPUTransferBuffer*      transfer = nullptr;
    };
    // A per-layer raster texture (RGBA8, the raster's own dimensions), recreated when its dimensions
    // or pixel layout change. There is no hash beside it: a full-color raster differs every time its
    // source draws, so hashing one costs more than the upload it could save. `uploadedGeneration` is
    // which generation this texture holds — a submission carrying that same generation is already
    // resident and skips, and 0 means nothing has landed here.
    struct RasterTex {
        SDL_GPUTexture*        texture = nullptr;
        int                    width   = 0;
        int                    height  = 0;
        RasterPixelFormat      format  = RasterPixelFormat::Rgba8888;
        std::uint64_t          uploadedGeneration = 0;
        SDL_GPUTransferBuffer* transfer = nullptr;
    };
    // A per-layer sprite storage buffer (GpuSprite records). Grow-only: recreated only when a
    // frame's sprite count exceeds its capacity (in sprites), reused across frames otherwise.
    // `count` is the number of GpuSprite records actually uploaded (the art-drawing sprites — a Below-scope
    // lens draws no art, so it is excluded), which is the instance count drawLayer issues; `capacity` is the
    // buffer's allocated record capacity (grow-only).
    struct SpriteBuf {
        SDL_GPUBuffer* buffer = nullptr;
        int            capacity = 0;
        int            count = 0;
        // Upload-skip state, mirroring TilemapTex's. `transfer` is the slot's pooled transfer buffer, sized
        // to `capacity` records and released + recreated with the buffer when it grows, mapped with
        // cycle=true (it may still be in-flight from a prior frame's copy). `hashed` is false on a fresh or
        // just-recreated slot so a new buffer is never skipped against stale state; once true, a frame whose
        // built records hash to `contentHash` at `contentCount` records is already in the buffer and skips.
        bool                   hashed = false;
        std::uint64_t          contentHash  = 0;
        int                    contentCount = 0;
        SDL_GPUTransferBuffer* transfer = nullptr;
    };

    // The GPU resources one compose stages and hands back for the caller to release AFTER the command
    // buffer is submitted: the per-upload transfer buffers, plus any transient textures/buffers a
    // degenerate-keyed layer needed this frame (see the tilemaps_/spriteBufs_ note). Both are used by the
    // frame's command buffer, so — unlike a persistent slot evicted for a despawn (safe to release the
    // instant it stops being submitted) — they must outlive the submit. renderFrame and captureViewport
    // each own one, pass it to composeViewport, and drain all three lists post-submit.
    struct FrameScratch {
        std::vector<SDL_GPUTransferBuffer*> transfers;
        std::vector<SDL_GPUTexture*>        textures;
        std::vector<SDL_GPUBuffer*>         buffers;
    };

    // Core indexed-atlas upload (R32_UINT); the public uploadAtlas overloads widen into it.
    AtlasId uploadAtlas32(const std::uint32_t* indices, int width, int height, TransparentIndices transparent);

    // One image texture of `format` at `width` × `height`, filled from `texels` (`bytesPerTexel` each,
    // row-major) on its own command buffer, submitted at the call; the entry is pushed and its 1-based id
    // returned. The upload every uploadImage form ends in.
    ImageId uploadImageTexture(const void* texels, std::size_t bytesPerTexel, SDL_GPUTextureFormat format,
                               int width, int height);
    // The ImageId of a decoded PNG: refuses an indexed or grayscale image, uploads a truecolor one.
    ImageId uploadDecodedImage(const LoadedImage& img);

    // Carve an uploaded atlas into its manifest and record the slice geometry on the sheet's
    // AtlasEntry (atlasSlot resolves from it) — the shared carve step every upload/load door runs.
    AtlasManifest carveUploaded(AtlasId atlas, AssetDimensions assetSize, ContentKind kind,
                                ReadOrder order, int count, int framesPerAnimation);

    // Write the atlas `id` just appended to atlases_ into the store, and give it its row in the region
    // table. A sheet the shelves hold is written over its own texels, and its row of the table travels in
    // the same submission; one they do not goes through rebuildAtlasStore.
    void appendAtlasToStore(AtlasId id);

    // The region-table row describing one atlas.
    static AtlasRegionWords atlasRegionWords(const AtlasEntry& atlas);

    // Lay every live sheet out afresh — at the store's current size when that holds them, else at the next
    // size up until one does or the cap is reached, and one size larger again when it grows, so the sheets
    // uploaded next have room — assign each entry's placement, upload every live atlas, and rebuild the
    // region table beside it. Throws std::runtime_error, with every entry as it was, when no
    // size up to the cap holds them.
    void rebuildAtlasStore();

    // Send every store write an upload has recorded through `copy`, opening it on `cmd` if it is not open
    // yet, and record each transfer buffer in `scratch` for release after the frame is submitted.
    void flushStoreWrites(SDL_GPUCommandBuffer* cmd, SDL_GPUCopyPass*& copy, FrameScratch& scratch);

    // Recreate atlasRegionStore_ with a texel per atlas, allocated with room past the current count.
    void rebuildAtlasRegions();

    // The entry `id` names, for a release: std::invalid_argument when no uploaded sheet has that handle.
    [[nodiscard]] AtlasEntry& atlasToRelease(AtlasId id);

    // Write the `count` colors at flat offset `first` of the mirror into the palette store: one upload
    // of those colors, or two when the run crosses a row edge. A run past the allocated rows, or one
    // long enough to cover a whole row, goes through rebuildPaletteStore, which writes the mirror whole.
    void writePaletteColors(std::size_t first, std::size_t count);

    // Recreate paletteStore_ from the flat paletteData_ mirror: a kPaletteStoreWidth-wide
    // R16G16B16A16_UNORM texture holding every entry, the whole store uploaded. The texture is allocated
    // with rows past what the entries need, so the palettes uploaded next are appended rather than
    // rewritten.
    void rebuildPaletteStore();

    // Compose the finished viewport image for `frame` into an offscreen target and return which texture
    // holds it (target_ when the post-process chain is empty, else the chain's final ping-pong scratch).
    // This is everything renderFrame does up to the blit: the copy pass (tilemap/sprite/row-data uploads,
    // recording transfer buffers in `scratch` for the caller to release after submit), the layer
    // composite, and the post-process chain. renderFrame = composeViewport + blit; captureViewport =
    // composeViewport + download. The composed bytes are identical in both — one compose path, no drift.
    // When `interpolate` is set, each layer's / sprite's placement position is read as the eased float
    // (interpolatedLayerScroll / interpolatedSpritePos) at `timing` — the sub-pixel position on the
    // output-resolution grid; the frame's integer fields are the fallback for an id with no history.
    // Off (captureViewport, interpolation disabled) places at the frame's integer positions.
    // `kind` is what the compose is for:
    //   Frame   — renderFrame's: it counts in composePasses, advances every custom-stage history and retains what
    //             each history stage writes, and releases each cached tilemap, sprite buffer and raster whose
    //             layer the frame no longer carries.
    //   Capture — captureViewport's and captureOutput's: it counts in composePasses and leaves every custom-stage
    //             history as it is — a history stage's pass reads its site's retained image, or the 1×1 stand-ins
    //             where the site has none, and the last frame's historySpan(), and writes textures released with
    //             `scratch`, so no slot is made, written or advanced and the span stays as the last frame measured
    //             it. It releases cached layers as Frame does.
    //   Overlay — the virtual controls' layer over the canvas (overlayControls): as Capture, except that target_
    //             already holds the picture copied into the canvas, so the first draw loads it rather than clearing
    //             it; it counts in nothing and releases no cached layer.
    // `lifted` names a layer of the frame that this compose leaves out: every walk of the draw order skips it, and
    // its cached sprite buffer, tilemap and raster are kept.
    enum class ComposeKind : std::uint8_t { Frame, Capture, Overlay };
    SDL_GPUTexture* composeViewport(SDL_GPUCommandBuffer* cmd, const FrameDrawState& frame,
                                    FrameScratch& scratch, const FrameTiming& timing, bool interpolate,
                                    ComposeKind kind, std::string_view lifted = {});

    // The compose scale for a drawable of `drawable` pixels, clamped to [1, kMaxComposeScale], when
    // interpolation is on: under ScaleMode::Integer the drawable's integer-scale-to-fit factor
    // (composeScaleToFit), under ScaleMode::Fractional the smaller axis's whole scale of the fractional fit
    // (composeScaleForRect). 1 when interpolation is off or the drawable is degenerate — the faithful path
    // (compose at viewport res, blit upscales), which the byte-identical guarantee attaches to. renderFrame
    // passes the window's pixel size ({} with no window) and captureOutput its output size; captureViewport
    // does not call this (it composes at the scale it is given).
    [[nodiscard]] int resolveComposeScale(PixelSize drawable) const;
    // The same for `viewport` in place of viewport_: the scale the first frame of the waiting change will compose
    // at.
    [[nodiscard]] int resolveComposeScale(PixelSize drawable, ViewportResolution viewport) const;

    // Point composeScale_/composeW_/composeH_ at `scale` and (re)create the four offscreen targets
    // (target_/post0_/post1_/layerScratch_) at the compose grid, the viewport × `scale`. A no-op when `scale`
    // already matches composeScale_, the grid's dimensions already match composeW_ × composeH_ and the targets
    // exist — guarded so a steady window at a steady viewport never reallocates, while a window resize or a
    // viewport put in force through viewport(ViewportResolution) does. Called from the ctor (scale 1), from
    // renderFrame and captureOutput after resolveComposeScale, and from captureViewport (at the scale it is
    // given).
    void resizeComposeTargets(int scale);

    // When the waiting change (change_) is due for the tick the frame-timing channel names, put it in force:
    // viewport_ takes its picture size, releasing every custom-stage history and the interpolator's retained
    // positions when that size differs; its window size was applied at the end of its first frame. Called by the
    // setter before it records a size, and at the top of renderFrame, captureViewport and captureOutput; a no-op
    // unless a change is due.
    void settleDueChange();

    // The pipelines one blit target format takes: the passthrough blit (blit.frag) and the fractional fill's
    // crisp filter (blit_fractional.frag). The swapchain has one pair, captureOutput's offscreen target another.
    struct BlitPipelines {
        SDL_GPUGraphicsPipeline* passthrough = nullptr;
        SDL_GPUGraphicsPipeline* fractional  = nullptr;
    };

    // Where the blit draws the picture on a target of `target` pixels: the size of integerScaleToFitRect of the
    // compose grid under ScaleMode::Integer, of fractionalScaleToFitRect of the viewport under the pixel aspect
    // under ScaleMode::Fractional, placed by picturePlacement_ (placePicture). Under PicturePlacement::Center
    // detail::blitToOutput (output_blit.h) computes the same rect.
    [[nodiscard]] IntRect blitDestination(PixelSize target) const noexcept;
    // The same for a picture of `viewport` composed at `composeScale`: where the first frame of the waiting change
    // will draw, which renderFrame publishes ahead of that frame.
    [[nodiscard]] IntRect blitDestination(PixelSize target, ViewportResolution viewport,
                                          int composeScale) const noexcept;

    // Draw `source` (the composed viewport, composeW_ × composeH_) into the open render pass's color target of
    // `target` pixels, at `dest`: the GPU viewport and scissor set to `dest`, then the pipeline and sampler the
    // scale mode and sampling select from `pipelines`, the fractional filter's uniforms pushed when it is the
    // one bound, and one fullscreen triangle. renderFrame and captureOutput both blit through it.
    void drawBlit(SDL_GPURenderPass* pass, SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* source,
                  BlitPipelines pipelines, IntRect dest, PixelSize target);

    // (Re)create the Bloom / Glow emission scratch at the current compose grid, on first use and after a
    // resize. Returns false if any allocation fails, in which case the caller falls back to the identity
    // passthrough rather than dropping the effect's source.
    [[nodiscard]] bool ensureEmissionTargets();
    void releaseEmissionTargets();

    // (Re)create the emission atlas and its reduction chain at `width` × `height`, and the rect side-table
    // at `rows` fields. Grows to hold a frame's peak demand and steps back down a power of two once demand
    // has stayed under half for a sustained run — growth alone would ratchet, so one heavy scene would size
    // the atlas for the rest of the process. Returns false if any allocation fails, in which case the layer
    // binds the idle pair and its Bloom / Glow fields add no light.
    [[nodiscard]] bool ensureEmissionAtlas(int width, int height, int sheets, int rows);
    void releaseEmissionAtlas();

    // (Re)create the 1×1 idle atlas and its 1-texel rect table — what a layer binds when it authors no
    // field. Both bindings are declared unconditionally in every sprite fragment variant, so something valid
    // is always bound; a layer that does not glow pays one texel each.
    [[nodiscard]] bool ensureIdleEmissionAtlas();

    void releaseAtlases();
    void releaseTilemaps();
    void releaseRasters();
    void releaseImages();
    void releaseSpriteBuffers();
    void releaseCustomStages();
    void releaseBatchResources();

    // Build the instanced-additive region pipeline for a custom stage whose shader carries the
    // `// @retropp:additive` declaration: the platform's region_batch vertex stage + the shader's BATCHED
    // fragment variant, with ADDITIVE color blend (ONE / ONE) and destination-alpha-preserving alpha
    // blend (ZERO / ONE) — so many same-shader additive regions accumulate in ONE pass. Called by the
    // path-registering overload when findBatchedShaderVariants(path) is non-null; returns nullptr on
    // failure (the stage then stays on the per-region path). `historyConsumer` builds it for a
    // `// @retropp:history` stage: three storage textures and three color targets (historyColorTargets).
    [[nodiscard]] SDL_GPUGraphicsPipeline* buildBatchedStagePipeline(const ShaderVariants& batchedFragment,
                                                                     bool historyConsumer = false);

    // Build ONE gathered-region pipeline for a custom stage whose shader has a gather variant: the
    // shared fullscreen-triangle vertex stage + the shader's GATHER fragment variant (1 sampler + 1 storage
    // texture + 2 uniforms + 1 fragment storage buffer of per-region records). `blend` picks the replace
    // pipeline (no blend, frame-level / Below / mid-chain) or the premultiplied-over pipeline (ONE /
    // ONE_MINUS_SRC_ALPHA — the Normal-layer last-step composite onto target_). Returns nullptr on failure
    // (the stage then stays on the per-region path). Registered as the pair customGather_/customGatherBlend_.
    // `historyConsumer` builds it for a `// @retropp:history` stage: three storage textures, three color targets
    // (historyColorTargets), and four uniform slots of which the shader reads two — Metal numbers a fragment
    // storage buffer after the uniform buffers and the shader toolchain numbers it after the textures, and
    // four uniform slots make both number it 4.
    [[nodiscard]] SDL_GPUGraphicsPipeline* buildGatherStagePipeline(const ShaderVariants& gatherFragment,
                                                                    bool blend, bool historyConsumer = false);

    // Build the sprite-inline pipeline for a custom stage whose shader has a sprite variant: the platform's
    // sprite vertex stage + the shader's SPRITE fragment variant (the sprite fragment with the custom body
    // injected), with the SAME resource contract and alpha blend as the stock sprite pipeline. Called by the
    // path-registering overload when findSpriteShaderVariants(path) is non-null; returns nullptr on failure
    // (the stage then can't run inline on a sprite). Registered as customSprite_. `historyConsumer` builds it for a
    // `// @retropp:history` stage: three more storage textures, the sprite-history store, its coverage and its
    // rect table.
    [[nodiscard]] SDL_GPUGraphicsPipeline* buildSpriteStagePipeline(const ShaderVariants& spriteFragment,
                                                                    bool historyConsumer = false);

    // Build the below-custom pipeline for a custom stage whose shader has a sprite-below variant: the platform's
    // sprite vertex stage + the shader's SPRITE_BELOW fragment variant (the below sprite fragment with the
    // custom body injected, sampleSource reading the scene), with the SAME resource contract and blend as the
    // built-in spriteBelow_ pipeline. Called by the path-registering overload when
    // findSpriteBelowShaderVariants(path) is non-null; the built-in spriteBelow_ is built from this too (the
    // stock fragment). Registered as customSpriteBelow_. `historyConsumer` builds it for a `// @retropp:history`
    // stage: three more storage textures, the sprite-history store, its coverage and its rect table.
    [[nodiscard]] SDL_GPUGraphicsPipeline* buildSpriteBelowStagePipeline(const ShaderVariants& belowFragment,
                                                                         bool historyConsumer = false);

    // Build a custom stage's replace/blend pipeline pair from `fragment` and push it (plus default entries in
    // every parallel vector) at the next stage id, returning that id. `numSourceSamplers` is 1 for a stock
    // custom stage (SourceTexture at t0/s0) and 2 for an emission consumer (SourceTexture at t0/s0 +
    // EmissionTexture at t1/s1) — the only difference between the two builds, so both the public ShaderVariants
    // overload (which passes 1 — a direct registration carries no emission declaration) and the path overload
    // (which passes 2 when isEmissionConsumer(path)) share this one seam. `historyConsumer` (the path overload
    // passes isHistoryConsumer(path)) builds the pair for a `// @retropp:history` stage: three storage textures
    // (the row-data store, the retained image, its coverage) and three color targets (historyColorTargets).
    PostProcessStageId registerCustomStagePipelines(const ShaderVariants& fragment,
                                                    std::uint32_t numSourceSamplers, bool historyConsumer = false);

    // Build a custom stage's emission EXTRACT pipeline from its `<ns>_emission` variant: a fullscreen replace
    // pipeline at the stock (1 sampler, 1 storage, 2 uniforms) layout targeting the emission scratch. Called
    // by the path overload when findEmissionShaderVariants(path) is non-null; nullptr on failure (the demand
    // then extracts through the stock brightpass). Registered as customEmission_. `historyConsumer` builds it
    // with three storage textures, so the stage's emission() body reads sampleHistory(); it keeps one target.
    [[nodiscard]] SDL_GPUGraphicsPipeline* buildCustomEmissionExtractPipeline(const ShaderVariants& extractFragment,
                                                                              bool historyConsumer = false);
    // The below WRITE pipeline for a Below-scope Custom lens: the stage's emission() body injected into the
    // rect-instanced below extract fragment (1 sampler [scene] + 1 storage [uFxStore] + 1 uniform). Built by the
    // path overload when findEmissionRectShaderVariants(path) is non-null; nullptr on failure (the lens then
    // fills its field through the stock rect brightpass). Registered as customEmissionRect_. `historyConsumer` builds
    // it for a `// @retropp:history` stage: three more storage textures, the sprite-history store, its coverage and
    // its rect table.
    [[nodiscard]] SDL_GPUGraphicsPipeline* buildCustomEmissionRectPipeline(const ShaderVariants& rectFragment,
                                                                           bool historyConsumer = false);
    // The pipeline that writes a `// @retropp:history` stage's retained value for a sprite into the sprite-history
    // store: the sprite_history vertex stage + the stage's `<ns>_history_rect` fragment (`below` false: one
    // sampler, the sprite fragment's five storage textures and the retained store's three, one uniform) or its
    // `<ns>_history_rect_below` fragment (`below` true: the lens fragment's two samplers and eight storage
    // textures). Two color targets, neither blended: the retained value and its coverage. Registered as
    // customHistoryRect_ / customHistoryRectBelow_.
    [[nodiscard]] SDL_GPUGraphicsPipeline* buildHistoryRectPipeline(const ShaderVariants& rectFragment, bool below);

    // Whether `frame` carries a Custom effect whose stage declares `// @retropp:history` anywhere a custom stage
    // runs: the frame's postEffects and regions, each layer's effects and regions, each sprite's effects and
    // regions. renderFrame composes such a frame on every frame: what the stage reads is the frame before it.
    [[nodiscard]] bool frameCarriesHistoryStage(const FrameDrawState& frame) const;

    // Once per compose that is not a capture: every history slot written by the previous compose swaps its
    // retained and pending pair, so what that compose wrote is what this one reads; a slot it did not write is
    // released, since nothing the viewer saw came from it. Every slot's `written` clears, and the sprite-history
    // store swaps its halves. composeViewport calls it before any site runs.
    void advanceHistories();
    void releaseHistories();

    SDL_GPUDevice*           device_;
    SDL_Window*              window_;
    // The size in force: the constructor's until a size set through viewport(ViewportResolution) is due.
    ViewportResolution       viewport_;
    // What a compose bakes against: the picture (viewport_) under either canvas, set by useCanvas; for the virtual
    // controls' pass over the canvas (overlayControls) the canvas's extent in viewport pixels, the picture's origin
    // at canvasOffset_ inside it. The compose grid, every clip-space and normalized measure, and every target size
    // read it in place of viewport_.
    ViewportResolution       composeView_ = viewport_;
    Vec2i                    canvasOffset_{};
    // The compose grid content is rasterized onto: the viewport × composeScale_ (composeView_ above). Held distinct
    // from the viewport's normalization role — effects and regions measure against the viewport (invViewportW/H,
    // region radii), while offscreen-target sizing and content placement use the compose grid. At
    // composeScale_ == 1 the two coincide. Resolved per frame from the window drawable size when
    // interpolation is on (so sub-pixel motion has a finer grid to land on) — the integer fit's scale under
    // ScaleMode::Integer, the smaller axis's whole scale of the fractional fit under ScaleMode::Fractional —
    // pinned to 1 otherwise (interpolation off, no window / headless, or captureViewport — the faithful,
    // byte-identical path). resolveComposeScale() computes it; resizeComposeTargets() reallocates the
    // offscreen targets when the grid's dimensions change. composeW_/composeH_ are composeView_ × composeScale_.
    int                      composeScale_ = 1;
    int                      composeW_     = 0;   // composeView_.width  * composeScale_
    int                      composeH_     = 0;   // composeView_.height * composeScale_
    // The compose grid's ceiling. Sub-pixel placement is already visually continuous well below this;
    // the cap bounds the four float16 offscreen targets' memory (viewport×N)² · 8 B · 4 — at 16× and a
    // 160×144 viewport that is 2560×2304 ≈ 189 MB, reached only by a >4K drawable. Under ScaleMode::Integer,
    // below the cap the compose scale equals the window's integer-scale-to-fit factor, so the blit is a 1:1
    // centering copy (fill parity with the faithful path); above it the blit integer-upscales the remainder
    // as usual. Under ScaleMode::Fractional the blit upscales the compose grid by the fraction each axis
    // leaves over.
    static constexpr int     kMaxComposeScale = 16;
    // macOS/Metal ONLY: SDL's Metal GPU backend implements the BLOCKING swapchain wait as a CPU
    // busy-wait spin (SDL_gpu_metal.m METAL_WaitForFences: `while(!complete) // Spin!`), so the
    // blocking acquire burns a core while VSYNC holds the fence to vblank. On Metal the renderer uses the
    // NON-blocking acquire (a single fence check, skip-if-not-ready), and takes the swapchain texture at the
    // top of the host's iteration (acquireFrame, frame_acquire.h) — before input and the tick — so the wait
    // for a free drawable falls before input is sampled. Vulkan/D3D12 OS-block correctly, so they keep the
    // blocking acquire at the blit. Set once at ctor.
    bool                     acquireNonBlocking_ = false;
    // The command buffer, swapchain texture and its size acquireFrame() took at the top of the iteration, for
    // the next renderFrame() to draw into; empty when nothing is held.
    SDL_GPUCommandBuffer*    heldCmd_       = nullptr;
    SDL_GPUTexture*          heldSwapchain_ = nullptr;
    PixelSize                heldSize_{};
    // Takes the command buffer and the swapchain texture the next renderFrame() draws into; does nothing while
    // a buffer is held. A null texture (the frames-in-flight fence not yet signaled) leaves the buffer held
    // alone, and the blit acquires on it as a frame with nothing held does.
    void                     acquireFrame();
    // The function the constructor publishes on the frame-acquire channel: acquireFrame() on `renderer`.
    static void              acquireFrameOn(void* renderer);
    SDL_GPUTexture*          target_       = nullptr;  // offscreen viewport color target
    SDL_GPUTexture*          post0_        = nullptr;  // post-process scratch A (viewport-sized)
    SDL_GPUTexture*          post1_        = nullptr;  // post-process scratch B (ping-ponged with A)
    SDL_GPUTexture*          layerScratch_ = nullptr;  // per-layer effect scratch; swapped with target_ for Below
    // The Bloom / Glow emission scratch, allocated on first use and released with the compose targets: two
    // at the compose grid (the extract writes one, the full-resolution blur ping-pongs the pair), one at
    // half and two at quarter for the reduced path. A game that never glows never pays for them.
    SDL_GPUTexture*          emission0_    = nullptr;  // extract output; the full-resolution blur's V target
    SDL_GPUTexture*          emission1_    = nullptr;  // the full-resolution blur's H target
    SDL_GPUTexture*          emissionHalf_ = nullptr;  // first ½ reduction
    SDL_GPUTexture*          emissionLow0_ = nullptr;  // second ½ reduction; the reduced blur's V target
    SDL_GPUTexture*          emissionLow1_ = nullptr;  // the reduced blur's H target
    // Every finished halo, both paths': footprint-sized fields packed into one atlas, so a layer's capacity is
    // atlas area rather than a count. The chain mirrors the scratch above — atlas0 takes the raster and the
    // full-resolution blur's second axis, atlas1 its first, and the reduced trio serves a wide reach — but
    // every pass is scissored to one page, the fields sharing a reach, so passes track the reaches a layer
    // authors and never its field count. `rects` is the side-table a field's record indexes to find where its
    // own rect sits; the two idle stand-ins keep both bindings valid on a layer that authors none.
    SDL_GPUTexture*          emissionAtlas0_    = nullptr;
    SDL_GPUTexture*          emissionAtlas1_    = nullptr;
    SDL_GPUTexture*          emissionAtlasHalf_ = nullptr;
    SDL_GPUTexture*          emissionAtlasLow0_ = nullptr;
    SDL_GPUTexture*          emissionAtlasLow1_ = nullptr;
    // The finished sheets the art and below fragments read: one array layer per sheet, so a layer needing more
    // fields than one sheet holds simply takes another. The scratch above is 2-D because the blur SAMPLES it,
    // and a sampled bind is a whole texture — so a sheet is blurred in 2-D and copied into its layer here.
    SDL_GPUTexture*          emissionAtlasStore_ = nullptr;
    SDL_GPUTexture*          emissionAtlasIdle_ = nullptr;
    SDL_GPUTexture*          emissionRects_     = nullptr;
    SDL_GPUTexture*          emissionRectsIdle_ = nullptr;
    int                      emissionAtlasW_    = 0;   // the allocated sheet, texels
    int                      emissionAtlasH_    = 0;
    int                      emissionAtlasSheets_ = 0; // array layers in the store
    int                      emissionRectRows_  = 0;   // fields the side-table can address
    int                      emissionAtlasQuiet_ = 0;  // consecutive frames whose demand fits half the atlas
    // The last over-capacity count reported. A layer over capacity is over it on every frame, and a per-frame
    // log would bury everything else in the console, so the report tracks the number rather than the frame.
    int                      emissionDropReported_ = 0;
    SDL_GPUGraphicsPipeline* tile_         = nullptr;  // indexed tilemap → atlas → palette compositor
    SDL_GPUGraphicsPipeline* raster_       = nullptr;  // a raster layer, one Load per pixel
    SDL_GPUGraphicsPipeline* sprite_       = nullptr;  // instanced per-sprite-quad → atlas → palette
    SDL_GPUGraphicsPipeline* spriteBelow_  = nullptr;  // Below-scope sprites: scene-reading, coverage-masked
    SDL_GPUGraphicsPipeline* displace_     = nullptr;  // row-displacement post-process stage
    SDL_GPUGraphicsPipeline* displaceBlend_ = nullptr; // displace + premultiplied-over composite (Layer scope)
    SDL_GPUGraphicsPipeline* ripple_       = nullptr;  // built-in radial ripple post-process stage
    SDL_GPUGraphicsPipeline* rippleBlend_  = nullptr;  // ripple + premultiplied-over composite (Layer scope)
    SDL_GPUGraphicsPipeline* swirl_        = nullptr;  // built-in angular-twist post-process stage
    SDL_GPUGraphicsPipeline* swirlBlend_   = nullptr;  // swirl + premultiplied-over composite (Layer scope)
    SDL_GPUGraphicsPipeline* colorFill_      = nullptr; // built-in color fill / tint post-process stage
    SDL_GPUGraphicsPipeline* colorFillBlend_ = nullptr; // colorFill + premultiplied-over composite (Layer scope)
    SDL_GPUGraphicsPipeline* colorFillGather_      = nullptr; // N ColorFill regions in ONE pass, replace
    SDL_GPUGraphicsPipeline* colorFillGatherBlend_ = nullptr; // ColorFill gather + premultiplied-over composite
    SDL_GPUGraphicsPipeline* gleam_          = nullptr; // built-in gleam (diagonal sheen sweep) post-process stage
    SDL_GPUGraphicsPipeline* gleamBlend_     = nullptr; // gleam + premultiplied-over composite (Layer scope)
    SDL_GPUGraphicsPipeline* saturation_      = nullptr; // built-in color-saturation (desaturate toward luma) post-process stage
    SDL_GPUGraphicsPipeline* saturationBlend_ = nullptr; // saturation + premultiplied-over composite (Layer scope)
    // The Bloom / Glow emission chain: extract → [reduce ×½ ×2] → blur H → blur V → composite. One
    // pipeline per stage, plus the premultiplied-over composite variant for the Layer scope. emissionCopy_
    // is the plain passthrough the reductions sample through and the identity path writes.
    SDL_GPUGraphicsPipeline* emissionExtract_        = nullptr; // per-pixel emission (threshold/intensity/tint folded)
    SDL_GPUGraphicsPipeline* emissionExtractRect_    = nullptr; // the scene's emission into each below field's rect
    SDL_GPUGraphicsPipeline* emissionBlur_           = nullptr; // one axis of the separable Gaussian
    SDL_GPUGraphicsPipeline* emissionComposite_      = nullptr; // source + blurred emission, replace
    SDL_GPUGraphicsPipeline* emissionCompositeBlend_ = nullptr; // composite + premultiplied-over (Layer scope)
    SDL_GPUGraphicsPipeline* emissionCopy_           = nullptr; // passthrough: the ½ reductions + identity, replace
    SDL_GPUGraphicsPipeline* emissionCopyBlend_      = nullptr; // passthrough + premultiplied-over (Layer scope identity)
    SDL_GPUGraphicsPipeline* spriteEmission_         = nullptr; // glowing sprites → their fields on the emission atlas, additive
    SDL_GPUGraphicsPipeline* haloComposite_ = nullptr;          // a sprite layer's halo fields over its content, in place, replace
    SDL_GPUGraphicsPipeline* regionSelect_      = nullptr; // region gate: inside?eff:src, replace
    SDL_GPUGraphicsPipeline* regionSelectBlend_ = nullptr; // region gate + premultiplied-over composite (Layer scope)
    SDL_GPUGraphicsPipeline* regionSelectCurve_      = nullptr; // curve-boundary region gate (analytic), replace
    SDL_GPUGraphicsPipeline* regionSelectCurveBlend_ = nullptr; // curve-boundary region gate + premultiplied-over composite
    SDL_GPUGraphicsPipeline* regionStencil_      = nullptr; // region see-through (source × survival), replace
    SDL_GPUGraphicsPipeline* regionStencilBlend_ = nullptr; // region see-through + premultiplied-over composite (Layer scope)
    SDL_GPUGraphicsPipeline* regionStencilCurve_      = nullptr; // curve-boundary region see-through (analytic), replace
    SDL_GPUGraphicsPipeline* regionStencilCurveBlend_ = nullptr; // curve-boundary region see-through + premultiplied-over composite
    SDL_GPUGraphicsPipeline* regionSelectCurveMask_       = nullptr; // curve-boundary region gate (baked SDF mask), replace
    SDL_GPUGraphicsPipeline* regionSelectCurveMaskBlend_  = nullptr; // curve-mask region gate + premultiplied-over composite
    SDL_GPUGraphicsPipeline* regionStencilCurveMask_      = nullptr; // curve-boundary region see-through (baked SDF mask), replace
    SDL_GPUGraphicsPipeline* regionStencilCurveMaskBlend_ = nullptr; // curve-mask region see-through + premultiplied-over composite
    SDL_GPUGraphicsPipeline* blend_        = nullptr;  // programmable blend composite: applyBlendMode(dst, src, mode), replace
    SDL_GPUGraphicsPipeline* blit_         = nullptr;  // viewport → swapchain blit pipeline
    SDL_GPUGraphicsPipeline* blitFractional_ = nullptr;  // viewport → swapchain, the fractional fill's crisp filter
    SDL_GPUGraphicsPipeline* blitOutput_   = nullptr;  // viewport → captureOutput's target (made on its first call)
    SDL_GPUGraphicsPipeline* blitFractionalOutput_ = nullptr;  // the fractional filter → captureOutput's target
    SDL_GPUSampler*          sampler_      = nullptr;  // nearest, clamped (tile atlas + faithful blit)
    SDL_GPUSampler*          bilinear_     = nullptr;  // linear, clamped (the Bilinear blit, the fractional
                                                       // filter's fetch, the emission and mask passes' reads)
    SDL_GPUTexture*          paletteStore_ = nullptr;  // R16G16B16A16_UNORM store; PaletteId = flat color offset
    int                      paletteStoreRows_ = 0;    // rows the store texture holds; the entries fill as many
                                                       // as they need and an upload appends into the rest
    SDL_GPUTexture*          atlasStore_   = nullptr;  // R32_UINT atlas store: every live atlas laid out
                                                       // on shelves; AtlasId → AtlasEntry::storeX / storeY
    int                      atlasCapW_    = 0;         // store texture width (px)
    int                      atlasCapH_    = 0;         // store texture height (px)
    detail::AtlasShelves     atlasShelves_;             // where the next sheet lands in the store texture
    SDL_GPUTexture*          atlasRegionStore_ = nullptr; // R32G32B32A32_UINT, one texel per AtlasId =
                                                          // (place, cols, transpMaskLo, transpMaskHi) — place
                                                          // is the column | row << 16; the
                                                          // transparent-index set is a 64-bit bitmask split
                                                          // across .z (0–31) and .w (32–63). The global region
                                                          // table both frag stages index by a cell's / sprite's
                                                          // atlas handle
    int                      atlasRegionCap_ = 0;         // texels the region table holds; one per atlas is
                                                          // used and an upload appends into the rest
    // What has been written to the CPU mirrors — uploaded, or changed in place — and not yet to the GPU.
    // The writes travel in the copy pass the next compose opens, so a game uploading a set of palettes
    // pays one submission for the set rather than one apiece — and nothing reads a store outside compose,
    // so they land before any draw that could see them. Recreating a store writes it whole and drops the
    // notes it makes redundant.
    struct PendingColors {
        std::size_t first = 0;
        std::size_t count = 0;
    };
    std::vector<PendingColors> pendingPaletteWrites_;
    std::vector<AtlasId>       pendingAtlasWrites_;
    std::vector<int>           pendingRegionWrites_;
    std::vector<AtlasId>       freeAtlasIds_;             // retired handles, minted again last-in first-out
    std::vector<AtlasEntry>  atlases_;                 // indexed by AtlasId (region within atlasStore_)
    static const Renderer*   instance_;                // the one renderer (instance()), set at
                                                       // construction; the sprite shape query reads its atlases_
    std::vector<CurveMaskEntry> curveMasks_;           // indexed by CurveMaskId − 1 (1-based; 0 = none)
    std::vector<ImageTex>       images_;               // indexed by ImageId − 1 (1-based; 0 = none)
    // Per-layer GPU caches keyed by the layer's ObjectKey (DrawLayer::key), not its position in
    // frame.layers — so a slot follows its layer across reorders/spawns/despawns and is reused by
    // identity. Layer counts are small (compositing planes, tens at most), so a string-keyed map is the
    // right shape. A slot is created on first sight of its key, reused across frames, and evicted the
    // frame its key stops appearing (the unmountGone pattern; its GPU resource released then). A
    // degenerate-keyed layer — empty key, or a duplicate within one frame (only reachable under
    // WarnAndResolve; Throw rejects both before compose) — never touches these maps: it gets a per-frame
    // transient slot (released with the frame scratch) so two colliding keys can't share one texture/buffer.
    std::unordered_map<std::string, TilemapTex>    tilemaps_;
    std::unordered_map<std::string, SpriteBuf>     spriteBufs_;
    std::unordered_map<std::string, RasterTex>     rasters_;
    // Per-run sprite-record buffers for MIXED-blend sprite layers (a layer whose sprites don't all share
    // BlendMode::Normal). An all-Normal layer keeps the single spriteBufs_ buffer + one instanced draw
    // (byte-identical); a mixed layer splits its draw order into contiguous same-blend runs (spriteBlendRuns)
    // and uploads each run's records to its own pool buffer, drawn with first_instance 0 — the region_batch
    // precedent: the sprite vertex stage carries no base-instance uniform, so uSprites[SV_InstanceID] is
    // 0-based and correct on every backend. A grow-on-demand pool assigned by a per-frame slot counter;
    // capacities in BYTES. Released with the sprite buffers.
    std::vector<SDL_GPUBuffer*> spriteRunBufs_;
    std::vector<int>            spriteRunCaps_;
    // One per-frame storage TEXTURE holding every sprite's flattened effect run (its effects chain + its
    // regions, packed as SpriteFxRecords). Each record is ten RGBA32F texels on one row (10 wide); a sprite's
    // GpuSprite.fxOffset/fxCount slice it by row, and the sprite fragment loops the slice inline. A storage
    // texture, not a storage buffer: a fragment storage buffer sits in Metal's [[buffer]] namespace after the
    // uniforms, so its index only matches the toolchain's when the texture and uniform counts coincide — a
    // storage texture (its own [[texture]] namespace) avoids that. Bound (t3 space2) on every sprite draw —
    // always at least one row (a dummy when the frame carries no sprite effects; never read, since those
    // sprites have fxCount 0), so the binding is always valid. Grow-on-demand by row count. Released with the
    // sprite buffers.
    SDL_GPUTexture*            spriteFxStore_ = nullptr;
    int                        spriteFxStoreRows_ = 0;
    // The store's upload-skip state, per SpriteBuf's: `spriteFxHashed_` is false until an upload has landed
    // (and again after a grow recreates the texture), so a fresh texture is never skipped against a stale
    // hash; a frame whose packed texels hash to `spriteFxHash_` over `spriteFxHashRows_` rows is already
    // resident and skips.
    bool                       spriteFxHashed_ = false;
    std::uint64_t              spriteFxHash_ = 0;
    int                        spriteFxHashRows_ = 0;
    std::vector<Rgba16>      paletteData_;             // CPU mirror of the store; flat, contiguous 16-bit palette colors (PaletteId = flat offset)
    // The entries each uploaded palette occupies, in `first` order, so a PaletteId finds its palette by
    // binary search. An upload of no colors occupies nothing and is not recorded.
    struct PaletteExtent {
        std::size_t first = 0;
        std::size_t count = 0;
    };
    std::vector<PaletteExtent> paletteExtents_;
    // The extents released palettes held, free for a later palette that fits one; taken first fit, the
    // remainder staying free.
    std::vector<PaletteExtent> freePaletteExtents_;

    // The palette `id` names, checked against the `count` colors an update brings: std::invalid_argument
    // when no uploaded palette begins at `id`, or when `count` is not that palette's entry count.
    [[nodiscard]] const PaletteExtent& paletteToUpdate(PaletteId id, std::size_t count) const;

    // Where the next `count` colors land: the first free extent that holds them, split so the remainder
    // stays free, else the end of the mirror (grown to hold them). The extent is recorded in `first` order
    // so a PaletteId still finds its palette by binary search.
    [[nodiscard]] std::size_t paletteHome(std::size_t count);
    SDL_GPUTexture*          rowDataStore_ = nullptr;  // per-frame RGBA32F data store: every effect's
                                                       // paramTable stacked vertically (width 1, one Vec4
                                                       // per row); a Custom effect Loads its rows from it.
                                                       // A 1×1 default always exists so the pipeline binds.
    std::vector<Vec4>        rowData_;                 // CPU mirror rebuilt each frame (the rows uploaded)
    int                      rowDataStoreH_ = 0;       // store texture height in rows; grows to fit
    // Registered custom shader stages, indexed by PostProcessStageId. Each stage builds
    // a pipeline PAIR from the game's fragment — replace (frame-level / Below scope) + premultiplied-over
    // blend (Layer scope) — mirroring displace_/displaceBlend_. A custom shader declares its OWN cbuffer;
    // customPackers_[id] (generated, custom_effect_packers.h) fills it from the effect's inline param
    // fields. Null packer = a parameterless shader (no uniform pushed). All three vectors stay parallel.
    std::vector<SDL_GPUGraphicsPipeline*> customReplace_;       // no-blend; one per registered stage
    std::vector<SDL_GPUGraphicsPipeline*> customBlend_;         // premultiplied-over; one per registered stage
    std::vector<EffectPacker>             customPackers_;       // cbuffer packer; one per registered stage
    // Instanced-additive region batching. customBatched_[id] is the stage's batched pipeline when its
    // shader carries `// @retropp:additive`, else nullptr (nullptr IS the "not additive" flag — the
    // renderer routes eligible same-shader regions through the batched pass only when it exists). Parallel
    // to the three vectors above. batchZeroSource_ is a 1×1 transparent-black texture bound as the batched
    // pass's SourceTexture — with a zero source, an additive shader returns exactly its source-independent
    // delta D, which the additive blend accumulates. batchInstanceBufs_ is a grow-on-demand pool of
    // per-run instance-record storage buffers (one bound per batched pass; first_instance 0, so
    // uRecords[SV_InstanceID] is correct on every backend — no vertex uniform, avoiding the Metal
    // storage+uniform [[buffer]] collision the sprite path documents).
    std::vector<SDL_GPUGraphicsPipeline*> customBatched_;       // instanced-additive; nullptr = not additive
    // Gathered-region rendering: customGather_[id] is the stage's union-shape REPLACE pipeline when its
    // shader has a gather variant (every custom shader EXCEPT additive- / no-gather-declared), else nullptr
    // (nullptr IS the "stage does not gather" flag). customGatherBlend_[id] is its premultiplied-over peer
    // (the Normal-layer last-step composite onto target_). Parallel to customReplace_/customBatched_. A
    // gather pass reads the previous image (real SourceTexture) + a fragment storage buffer of per-region
    // records (claimed from the SAME batchInstanceBufs_ pool as the additive runs) and writes the next image.
    std::vector<SDL_GPUGraphicsPipeline*> customGather_;        // replace; nullptr = stage does not gather
    std::vector<SDL_GPUGraphicsPipeline*> customGatherBlend_;   // premultiplied-over; parallel to customGather_
    // Sprite-inline rendering: customSprite_[id] is the stage's sprite-inline pipeline (the sprite fragment
    // with the custom body injected) when its shader has a sprite variant (every custom shader EXCEPT
    // no-sprite- / int-uint-param ones), else nullptr (the "stage can't run on a sprite" flag). Parallel to
    // customReplace_. A sprite carrying a Custom effect through this stage draws through this pipeline.
    std::vector<SDL_GPUGraphicsPipeline*> customSprite_;        // sprite-inline; nullptr = not on the sprite path
    // Below-custom rendering: customSpriteBelow_[id] is the stage's scene-facing sprite-inline pipeline (the
    // below sprite fragment with the custom body injected, sampleSource reading the scene) when its shader has
    // a sprite-below variant, else nullptr (the "no below-custom variant" flag). Parallel to customSprite_. A
    // sprite carrying a Below-scope Custom effect through this stage draws its lens through this pipeline.
    std::vector<SDL_GPUGraphicsPipeline*> customSpriteBelow_;    // below-custom; nullptr = no scene-read variant
    // Emission-declared custom stages (`// @retropp:emission`). customEmissionConsumer_[id] is 1 when the
    // stage carries the declaration — THE dispatch flag: runEffect runs the extract → blur → stage chain for
    // it instead of a single pass, and its customReplace_/customBlend_ pipelines were built at (2 samplers,
    // 1 storage, 2 uniforms) so the stage's final pass reads the source at slot 0 and the blurred emission at
    // slot 1. customEmission_[id] is the stage's own extract pipeline (its emission() body at the stock
    // (1,1,2) layout) when the shader defines one, else nullptr (the demand extracts through the stock
    // brightpass at `.threshold`). Parallel to customReplace_.
    std::vector<unsigned char>            customEmissionConsumer_;  // 1 = emission consumer (the dispatch flag)
    std::vector<SDL_GPUGraphicsPipeline*> customEmission_;          // custom extract; nullptr = stock brightpass
    // A Below-scope Custom lens's field is authored by the stage's emission() body over the field's RECT:
    // customEmissionRect_[id] is that rect-extract pipeline (the emission() body injected into
    // emission_extract_rect.frag, at 1 sampler [scene] + 1 storage [uFxStore] + 1 uniform) when the shader
    // defines an emission() body, else nullptr (the lens fills its field through the stock rect brightpass at
    // `.threshold`). Parallel to customReplace_. Non-null iff customEmission_ is non-null (same body detection).
    std::vector<SDL_GPUGraphicsPipeline*> customEmissionRect_;      // below custom extract; nullptr = stock rect
    SDL_GPUTexture*                       batchZeroSource_ = nullptr;  // 1×1 transparent-black source
    std::vector<SDL_GPUBuffer*>           batchInstanceBufs_;    // per-run instance/gather records (pooled, grown)
    std::vector<int>                      batchInstanceCaps_;    // each pool buffer's capacity in BYTES (additive
                                                                 // records + gather blobs share the pool)
    LayerKeyCollisionPolicy  collisionPolicy_ = kDefaultCollisionPolicy;
    SamplingMode             sampling_     = defaultSamplingMode;  // blit sampler; seeded by setActive()
    ScaleMode                scaleMode_    = defaultScaleMode;     // the fill; seeded by setActive()
    PixelAspect              pixelAspect_  = defaultPixelAspect;   // a pixel's shape (Fractional); seeded too
    Canvas                   canvas_       = defaultCanvas;        // what the frame covers; seeded by setActive()
    PicturePlacement         picturePlacement_ = defaultPicturePlacement;  // the picture's place; seeded by setActive()
    bool                     interpolation_ = defaultInterpolation;  // automatic interpolation; seeded by setActive()
    EvaluationGrid           evaluationGrid_ = defaultEvaluationGrid; // analytic-path evaluation grid; seeded by setActive()
    Interpolator             interp_;        // the per-id retained mirror (prev/cur tick state, by id)
    RenderStats              renderStats_{};  // work counters + the last frame's phase split

    // ── Frame-level compose-skip state ───────────────────────────────────────────────────────────
    // renderFrame skips composeViewport entirely and re-blits `lastComposed_` when the submission is provably
    // bit-identical to the frame that produced it. `storeGeneration_` ticks on every out-of-frame upload the
    // compose reads (atlas/palette store rebuild, a palette's colors changed in place, curve-mask bake,
    // custom-shader registration); a bump since the retained compose forces a recompose. `lastComposed_` is
    // the retained blit source (target_ or a post-chain scratch — persistent textures, nulled on a target
    // recreate so a stale pointer never blits).
    // `lastFingerprint_` is hashFrameStructure of the last SETTLED compose; `lastComposeSettled_` records
    // whether that retained frame was composed settled — a mid-ease frame is never re-blitted as if settled.
    // A frame that carries a `// @retropp:history` stage (frameCarriesHistoryStage) is never skipped: what the
    // stage reads is the frame before it, so its output can change on every frame.
    std::uint64_t   storeGeneration_       = 0;
    SDL_GPUTexture* lastComposed_          = nullptr;
    std::uint64_t   lastFingerprint_       = 0;
    std::uint64_t   lastComposeGeneration_ = 0;
    bool            lastComposeSettled_    = false;

    // ── Custom-stage history (`// @retropp:history`) ─────────────────────────────────────────────────
    // customHistoryConsumer_[id] is 1 when stage `id` declares history — the dispatch flag: its fullscreen
    // pipelines were built with three storage textures and three color targets, and every pass that runs it
    // binds and writes its site's slot. Parallel to customReplace_.
    std::vector<unsigned char> customHistoryConsumer_;
    // One history per site and stage: the frame (its chain and its regions) or a layer by its key (its chain
    // at either scope and its regions). `retained` and `retainedCoverage` are what the stage wrote at the site
    // in the previous compose — the image sampleHistory() reads and the mask of the pixels it wrote — read at
    // their own size, `retainedSize`. `pending` and `pendingCoverage` are what the current
    // compose writes: at a slot's first write in a compose both are made at the compose size, or made again
    // when that differs, and cleared (transparent black; 0), and every later write in the same compose loads
    // them, so pending holds exactly what this compose wrote. `written` records a write by the current compose.
    // advanceHistories() swaps the pairs at each compose; the destructor releases every slot (releaseHistories). A
    // layer whose key is degenerate keeps no slot: its passes write per-frame textures released with the frame.
    // A capture (composeViewport's `capture`) reads the slots and makes, writes and advances none of them.
    struct HistoryKey {
        bool          frame = true;   // the frame's site; false = the layer keyed `layer`
        std::string   layer;
        std::uint32_t stage = 0;      // PostProcessStageId
        [[nodiscard]] bool operator<(const HistoryKey& other) const noexcept {
            if (frame != other.frame) return frame;
            if (layer != other.layer) return layer < other.layer;
            return stage < other.stage;
        }
    };
    struct HistorySlot {
        SDL_GPUTexture* retained         = nullptr;
        SDL_GPUTexture* retainedCoverage = nullptr;
        SDL_GPUTexture* pending          = nullptr;
        SDL_GPUTexture* pendingCoverage  = nullptr;
        PixelSize       retainedSize{};
        PixelSize       pendingSize{};
        bool            written          = false;
    };
    std::map<HistoryKey, HistorySlot> histories_;
    // What a slot with nothing retained binds in place of its pair: a 1×1 transparent-black image and a 1×1
    // zero coverage, so every pixel reads as unwritten and sampleHistory() answers the source (zero on an
    // additive stage). Both are made and cleared in the constructor and released in the destructor.
    SDL_GPUTexture* zeroCoverage_ = nullptr;
    SDL_GPUTexture* zeroRetained_ = nullptr;
    // customHistoryRect_[id] / customHistoryRectBelow_[id] are a history stage's fill pipelines
    // (buildHistoryRectPipeline), which write what the stage retains for a sprite at Layer scope and at Below
    // scope, when the stage has a sprite variant; else nullptr. Parallel to customReplace_.
    std::vector<SDL_GPUGraphicsPipeline*> customHistoryRect_;
    std::vector<SDL_GPUGraphicsPipeline*> customHistoryRectBelow_;
    // A history stage on a sprite keeps its history in the sprite-history store, one image per (sprite key, stage,
    // scope): a rect at viewport resolution over the sprite's drawn footprint, packed the way emission fields are
    // and found through a rect table (retropp::HistoryRectEntry). `retained` is what the previous compose wrote —
    // the half every sprite pass reads — and `pending` is what the current compose writes: each compose packs
    // every history sprite of the frame into it afresh, `rowOf` naming each key's row, and a fill pass per layer
    // writes its images. At each compose the halves swap, so a key absent from the previous compose's pack has no
    // row and its stage reads the source; a half the previous compose did not pack holds no rows when it swaps
    // in. Each half's store grows to the pack and steps back down after `kSpriteHistoryQuietFrames`
    // composes that fit in half of it; a capture reads `retained` and writes neither half. A sprite whose key is
    // empty or shared frame-wide retains nothing.
    struct SpriteHistoryKey {
        std::string   sprite;
        std::uint32_t stage = 0;      // PostProcessStageId
        bool          below = false;  // the stage's scope on the sprite
        [[nodiscard]] bool operator==(const SpriteHistoryKey&) const noexcept = default;
    };
    struct SpriteHistoryKeyHash {
        [[nodiscard]] std::size_t operator()(const SpriteHistoryKey& k) const noexcept {
            return std::hash<std::string>{}(k.sprite) ^ (std::size_t{k.stage} << 1) ^ (k.below ? 0x9e3779b9u : 0u);
        }
    };
    struct SpriteHistoryHalf {
        SDL_GPUTexture* store    = nullptr;  // kViewportColorFormat, a 2-D array of `sheets`
        SDL_GPUTexture* coverage = nullptr;  // R8_UNORM, the same shape
        SDL_GPUTexture* rects    = nullptr;  // R32G32B32A32_FLOAT, kHistoryRectTexels × `rows`
        int             width = 0, height = 0, sheets = 0, rows = 0;
        std::unordered_map<SpriteHistoryKey, int, SpriteHistoryKeyHash> rowOf;
        bool            written = false;     // packed by the current compose
    };
    struct SpriteHistoryStore {
        SpriteHistoryHalf retained;
        SpriteHistoryHalf pending;
        int               quiet        = 0;  // consecutive packs that fit in half of the pending store
        int               dropReported = 0;  // the count of images too large for a sheet, last reported
    };
    SpriteHistoryStore spriteHistory_;
    // What a sprite pass binds for a half that does not exist yet: a 1×1 store and coverage of one sheet and a
    // one-row rect table, made and cleared in the constructor. A record seated with no row never reads them.
    SDL_GPUTexture* spriteHistoryIdleStore_    = nullptr;
    SDL_GPUTexture* spriteHistoryIdleCoverage_ = nullptr;
    SDL_GPUTexture* spriteHistoryIdleRects_    = nullptr;

    // The picture size set through viewport(ViewportResolution) and the window size the platform was asked for
    // (window_size_request.h), waiting together for the frame drawn for them (output_change.h). Every presented
    // frame while they wait publishes the rect and viewport that frame will draw with.
    detail::PendingOutputChange change_;
    // The window size the waiting change's first frame applied once it was submitted, so the event pump puts the
    // resized window on screen before the first frame at the change's sizes; cleared when the change is in force.
    std::optional<PixelSize> windowSizeApplied_;
    // Where the last frame before a window resize drew the picture: the frames between the resize and the first
    // frame at the change's sizes draw there.
    IntRect heldDest_{};

    // ── The canvas (Canvas::Output) ─────────────────────────────────────────────────────────────────────
    // What the last frame covered and the canvas's bounds then: a change of either forces a recompose.
    Canvas  composedCanvas_ = Canvas::Picture;
    IntRect composedBounds_{};
    // The canvas bounds the last presented frame published beside its rect, for canvasBounds(); unset before the
    // first frame drawn under Canvas::Output, and by a frame drawn under Canvas::Picture.
    std::optional<IntRect> publishedCanvas_;
    // The key of the layer VirtualControls::draw appended to the frame being built, so the compose can lift it out of
    // the picture and draw it over the canvas; empty when the frame carries none. renderFrame and captureOutput clear
    // it once they have drawn.
    friend class VirtualControls;
    std::string controlsLayer_;
    // The virtual controls' layer as the overlay compose reads it: the one layer, its scroll moved by canvasOffset_
    // (onCanvas). Kept across frames so a steady frame reuses its storage.
    FrameDrawState canvasFrame_;
    // The canvas the virtual controls compose onto under Canvas::Output: four targets as the compose's own
    // (target_/post0_/post1_/layerScratch_), at the canvas's bounds × the compose scale, swapped into the compose's
    // places for the overlay compose and back. `bounds` and `scale` are what they were last sized for; `composed` is
    // the texture holding the last overlay's image.
    struct CanvasTargets {
        SDL_GPUTexture* target       = nullptr;
        SDL_GPUTexture* post0        = nullptr;
        SDL_GPUTexture* post1        = nullptr;
        SDL_GPUTexture* layerScratch = nullptr;
        int             width        = 0;
        int             height       = 0;
        IntRect         bounds{};
        int             scale        = 0;
        SDL_GPUTexture* composed     = nullptr;
    };
    CanvasTargets canvasTargets_;

    // The canvas a frame is drawn for: composeView_ is the picture and canvasOffset_ zero for the frame's compose.
    // `bounds` is the canvas's rect in viewport pixels, the picture at the origin; under Canvas::Picture the
    // viewport's own rect. Outside a capture, a change of the canvas or its bounds from the last frame drops the
    // retained compose, and leaving Canvas::Output releases the canvas targets; a capture changes neither and leaves
    // the last frame's canvas as the one compared.
    void useCanvas(Canvas canvas, IntRect bounds, bool capture = false);
    // The virtual controls' layer as the overlay compose reads it, in canvasFrame_: `layer` alone, its scroll moved
    // by canvasOffset_, so everything in it lands at its place in the canvas.
    [[nodiscard]] const FrameDrawState& onCanvas(const DrawLayer& layer, const FrameDrawState& frame);
    // The index of the frame's layer keyed controlsLayer_, when controlsLayer_ is set and the frame carries it.
    [[nodiscard]] std::optional<std::size_t> liftedLayer(const FrameDrawState& frame) const noexcept;
    // Size the canvas targets for `bounds` at `scale`: recreated when the size they cover changes or one is missing,
    // dropping the retained compose; `bounds` and `scale` recorded on every call.
    void resizeCanvasTargets(IntRect bounds, int scale);
    void releaseCanvasTargets();
    // Compose the virtual controls' `layer` over the canvas of `bounds` (viewport pixels, the picture at the origin):
    // the canvas targets cleared to black, the finished `picture` copied into them at the picture's offset, and the
    // layer composed over it at the canvas's offset (ComposeKind::Overlay). Returns the texture holding the image,
    // which canvasTargets_.composed names.
    SDL_GPUTexture* overlayControls(SDL_GPUCommandBuffer* cmd, const DrawLayer& layer, IntRect bounds,
                                    SDL_GPUTexture* picture, const FrameDrawState& frame, FrameScratch& scratch,
                                    const FrameTiming& timing, bool interpolate);
    // The canvas bounds for an output area of `output` pixels with the picture of `picture` drawn at `rect` in it.
    [[nodiscard]] static IntRect canvasIn(PixelSize output, IntRect rect, ViewportResolution picture) noexcept;
    // Draw the canvas set's composed image (canvasTargets_) so the picture's pixels land at `picture` on a target of
    // `target` pixels: the canvas drawn at the picture's scale with its origin the picture's offset in it before the
    // picture's, clipped to `clip`. The fractional filter's scales are the picture's own, so every picture pixel
    // lands where drawBlit puts it under Canvas::Picture.
    void drawCanvasBlit(SDL_GPURenderPass* pass, SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* source,
                        BlitPipelines pipelines, IntRect picture, IntRect clip, PixelSize target);
    // The timing the last compose that was not a capture rendered at, and the game time between the compose
    // before it and that one, in ticks — the difference of their rendered sim times, tick − 1 + subTick. Every
    // pass of a compose pushes historySpan_ for historySpan(); a capture pushes it as it stands and changes
    // neither. It is 0 until a renderer has composed twice.
    std::optional<FrameTiming> lastComposeTiming_;
    float                      historySpan_ = 0.0f;
};

// Order-sensitive structural fingerprint of a frame's draw state: every compose-consumed field — per-layer
// key/z/size/scroll/alpha/blend/transform/wrap and tile-cell or sprite content, each layer's and the frame's
// effect chains and regions (kind, params, paramTable contents, shape points/curve/stroke/mask) — folded into
// one 64-bit hash. Excludes what the compose does NOT read from the submission: sub-tick timing/alpha (the
// compose skip gates settledness separately), the blit-stage sampling mode and window size, and out-of-frame
// GPU store state (tracked by the renderer's store generation). Two frames with an equal fingerprint compose to
// the same image given equal store generation. Device-free and pure — the headless fingerprint-sensitivity
// tests build FrameDrawStates and call it directly. A tile layer that declares `contentChanged` (the huge-map
// opt-out) contributes only its declaration, not a cell hash — the renderer forces a recompose on a `true`.
[[nodiscard]] std::uint64_t hashFrameStructure(const FrameDrawState& frame) noexcept;

}  // namespace retropp
