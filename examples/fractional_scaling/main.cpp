// Fractional scaling — a picture that fills a window no whole multiple fits, its pixels at the console's shape.
//
// A Super NES-sized viewport (256×224) opens in a window 1100×700 points. Under ScaleMode::Integer the picture
// sits at the largest whole multiple that fits, with wide bars around it. Under ScaleMode::Fractional it fills the
// window's height at the largest scale that fits, each pixel drawn 8:7, the Super NES's shape on a television. The
// picture is a checker of 8×8 tiles, each outlined by a one-pixel grid line, with a diagonal through every fourth
// tile, and a row of sprites walking across it half a pixel a tick. Under the fractional fill every viewport pixel
// is a solid block, and the one output pixel on each block edge carries the two pixels it covers in proportion to
// its coverage, so the grid lines keep one width across the window and the walkers' edges move without shimmer.
//
// The window opens under the fractional fill with the Super NES's pixel aspect, both set on the config
// (config.enhancements.scale, config.enhancements.pixelAspect); the keys change them on the renderer at runtime.
//
// Keys (each change prints the fill, the pixel aspect, the sampling and the rect the renderer drew into):
//   1        whole multiples (ScaleMode::Integer)
//   2        the largest scale that fits (ScaleMode::Fractional)
//   A        the next pixel aspect: Square, Snes (8:7), Genesis (32:35), SnesPal — drawn under 2
//   S        the sampling: Nearest (crisp) or Bilinear (softer)
//   F        fullscreen
//   ARROWS   scroll the checker

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include <SDL3/SDL.h>

#include "retropp/clock.h"
#include "retropp/draw_state.h"
#include "retropp/engine_config.h"
#include "retropp/geometry.h"
#include "retropp/image.h"
#include "retropp/input.h"
#include "retropp/input_actions.h"
#include "retropp/output.h"
#include "retropp/output_rect.h"
#include "retropp/palette.h"
#include "retropp/renderer.h"
#include "retropp/run_loop.h"
#include "retropp/sdl_platform.h"
#include "retropp/timing.h"
#include "retropp/viewport.h"
#include "retropp/windowed_host.h"

namespace {

using namespace retropp;

constexpr int kViewW    = 256;  // ViewportResolution::Snes
constexpr int kViewH    = 224;
constexpr int kCell     = 8;
constexpr int kMapW     = kViewW / kCell;  // the map repeats as it scrolls
constexpr int kMapH     = kViewH / kCell;
constexpr int kWalkers  = 6;
constexpr int kWalkerPx = 16;
constexpr int kWalkerY  = 104;

// The checker's palette indices.
constexpr std::uint8_t kToneA    = 1;
constexpr std::uint8_t kToneB    = 2;
constexpr std::uint8_t kGrid     = 3;
constexpr std::uint8_t kDiagonal = 4;

// Three 8×8 tiles side by side: the checker's two tones, each with a one-pixel grid line along its top and left
// edges, then the first tone again with a diagonal across it.
std::vector<std::uint8_t> checkerTiles() {
    constexpr int             kSheetW = 3 * kCell;
    std::vector<std::uint8_t> px(static_cast<std::size_t>(kSheetW) * kCell);
    for (int tile = 0; tile < 3; ++tile) {
        for (int y = 0; y < kCell; ++y) {
            for (int x = 0; x < kCell; ++x) {
                std::uint8_t index = tile == 1 ? kToneB : kToneA;
                if (x == 0 || y == 0) index = kGrid;
                else if (tile == 2 && x == y) index = kDiagonal;
                px[static_cast<std::size_t>(y) * kSheetW + static_cast<std::size_t>(tile * kCell + x)] = index;
            }
        }
    }
    return px;
}

// One 16×16 walker: a disc with a one-pixel outline and a highlight; index 0 around it is see-through.
std::vector<std::uint8_t> walkerArt() {
    std::vector<std::uint8_t> px(static_cast<std::size_t>(kWalkerPx) * kWalkerPx, 0);
    for (int y = 0; y < kWalkerPx; ++y) {
        for (int x = 0; x < kWalkerPx; ++x) {
            const int dx = 2 * x + 1 - kWalkerPx;  // twice the offset from the disc's center
            const int dy = 2 * y + 1 - kWalkerPx;
            const int d2 = dx * dx + dy * dy;
            std::uint8_t index = 0;
            if (d2 <= 11 * 11) index = 2;                                             // the body
            if (d2 > 11 * 11 && d2 <= 15 * 15) index = 1;                             // the outline
            if (d2 <= 11 * 11 && dx < -2 && dy < -2 && dx > -10 && dy > -10) index = 3;  // the highlight
            px[static_cast<std::size_t>(y) * kWalkerPx + static_cast<std::size_t>(x)] = index;
        }
    }
    return px;
}

enum class Action : std::uint8_t { Left, Right, Up, Down, Integer, Fractional, Aspect, Sampling, Fullscreen };

struct NamedAspect {
    PixelAspect aspect;
    const char* name;
};
constexpr std::array<NamedAspect, 4> kAspects{{{.aspect = PixelAspect::Square, .name = "Square"},
                                               {.aspect = PixelAspect::Snes, .name = "Snes (8:7)"},
                                               {.aspect = PixelAspect::Genesis, .name = "Genesis (32:35)"},
                                               {.aspect = PixelAspect::SnesPal, .name = "SnesPal"}}};
constexpr std::size_t kSnesAspect = 1;

struct View {
    std::uint64_t ticks  = 0;
    LayerScroll   scroll{};
    std::size_t   aspect = kSnesAspect;  // kAspects index
};

// What a status line reports; a line prints whenever any of it differs from the last one printed — a key, or a
// window that changed size.
struct Shown {
    ScaleMode    mode     = ScaleMode::Integer;
    std::size_t  aspect   = 0;
    SamplingMode sampling = SamplingMode::Nearest;
    IntRect      rect{};
    [[nodiscard]] bool operator==(const Shown&) const noexcept = default;
};

void printShown(const Shown& s) {
    std::printf("%-10s  aspect %-15s  sampling %-8s  drawn into %d x %d at (%d, %d)\n",
                s.mode == ScaleMode::Integer ? "Integer" : "Fractional", kAspects[s.aspect].name,
                s.sampling == SamplingMode::Nearest ? "Nearest" : "Bilinear", s.rect.width, s.rect.height, s.rect.x,
                s.rect.y);
    std::fflush(stdout);
}

// The walkers, each one viewport pixel further every second tick — half a pixel a tick. A walker that leaves the
// right edge comes back in at the left under a new key, so it enters as a new sprite instead of easing back across.
std::vector<Sprite> walkers(const View& view, AtlasId atlas, PaletteId palette) {
    constexpr int       kLane = kViewW + kWalkerPx;
    std::vector<Sprite> sprites;
    sprites.reserve(kWalkers);
    for (int i = 0; i < kWalkers; ++i) {
        const std::uint64_t travelled = view.ticks / 2 + static_cast<std::uint64_t>(i) * (kLane / kWalkers);
        const std::uint64_t lap       = travelled / kLane;
        sprites.push_back(Sprite{.key     = ObjectKey{"walker-" + std::to_string(i) + "-" + std::to_string(lap)},
                                 .x       = static_cast<int>(travelled % kLane) - kWalkerPx,
                                 .y       = kWalkerY,
                                 .size    = AssetDimensions{.width = kWalkerPx, .height = kWalkerPx},
                                 .atlas   = atlas,
                                 .tile    = 0,
                                 .palette = palette});
    }
    return sprites;
}

}  // namespace

int main() {
    const EngineConfig config{
        .identity     = {.organization = "Retro++", .application = "FractionalScaling"},
        .window       = {.title = "Fractional scaling"},
        .viewport     = ViewportResolution::Snes,
        .timing       = TimingProfile::Snes,
        .enhancements = {.scale = ScaleMode::Fractional, .pixelAspect = PixelAspect::Snes},
    };
    EngineConfig::setActive(config);

    SteadyClock clock;
    RunLoop     loop{clock};
    SdlPlatform platform;
    Renderer    renderer{platform.device(), platform.sdlWindow()};

    // A window no whole multiple of the viewport fits snugly, so the two fills differ from the first frame.
    platform.window().size(PixelSize{1100, 700});

    ActionMap map{{Action::Left, {SDL_SCANCODE_LEFT}},       {Action::Right, {SDL_SCANCODE_RIGHT}},
                  {Action::Up, {SDL_SCANCODE_UP}},           {Action::Down, {SDL_SCANCODE_DOWN}},
                  {Action::Integer, {SDL_SCANCODE_1}},       {Action::Fractional, {SDL_SCANCODE_2}},
                  {Action::Aspect, {SDL_SCANCODE_A}},        {Action::Sampling, {SDL_SCANCODE_S}},
                  {Action::Fullscreen, {SDL_SCANCODE_F}}};
    platform.actions(map);

    // The checker: three tiles, five colors, a map the size of the viewport that repeats as it scrolls.
    const std::vector<std::uint8_t> tilePx = checkerTiles();
    const AtlasId                   tiles  = renderer.uploadAtlas(tilePx.data(), 3 * kCell, kCell).atlasId;
    const std::array<Rgba8, 5>      checkerColors{{Rgba8{.r = 0, .g = 0, .b = 0},
                                                   Rgba8{.r = 40, .g = 60, .b = 120},
                                                   Rgba8{.r = 70, .g = 100, .b = 170},
                                                   Rgba8{.r = 230, .g = 230, .b = 240},
                                                   Rgba8{.r = 250, .g = 200, .b = 60}}};
    const PaletteId checkerPalette = renderer.uploadPalette(std::span<const Rgba8>(checkerColors));
    std::vector<TileCell> cells;
    cells.reserve(static_cast<std::size_t>(kMapW) * kMapH);
    for (int y = 0; y < kMapH; ++y) {
        for (int x = 0; x < kMapW; ++x) {
            const bool diagonal = x % 2 == 0 && y % 2 == 0;  // one tile in four
            const int  tile     = diagonal ? 2 : (x + y) % 2;
            cells.push_back(
                TileCell{.atlas = tiles, .tile = static_cast<std::uint16_t>(tile), .palette = checkerPalette});
        }
    }

    // The walker: one 16×16 sheet, its outline, body and highlight.
    const std::vector<std::uint8_t> walkerPx = walkerArt();
    const AtlasId walker = renderer.uploadAtlas(walkerPx.data(), kWalkerPx, kWalkerPx, TransparentIndices::GameBoy)
                               .atlasId;
    const std::array<Rgba8, 4> walkerColors{{Rgba8{.r = 0, .g = 0, .b = 0}, Rgba8{.r = 20, .g = 16, .b = 30},
                                             Rgba8{.r = 220, .g = 70, .b = 90}, Rgba8{.r = 255, .g = 210, .b = 200}}};
    const PaletteId walkerPalette = renderer.uploadPalette(std::span<const Rgba8>(walkerColors));

    View view;
    loop.simTick([&](const InputState& in) {
        ++view.ticks;
        if (in.isHeld(Action::Left)) view.scroll.x -= 1;
        if (in.isHeld(Action::Right)) view.scroll.x += 1;
        if (in.isHeld(Action::Up)) view.scroll.y -= 1;
        if (in.isHeld(Action::Down)) view.scroll.y += 1;
        if (in.justPressed(Action::Integer)) renderer.scaleMode(ScaleMode::Integer);
        if (in.justPressed(Action::Fractional)) renderer.scaleMode(ScaleMode::Fractional);
        if (in.justPressed(Action::Aspect)) {
            view.aspect = (view.aspect + 1) % kAspects.size();
            renderer.pixelAspect(kAspects[view.aspect].aspect);
        }
        if (in.justPressed(Action::Sampling)) {
            renderer.samplingMode(renderer.samplingMode() == SamplingMode::Nearest ? SamplingMode::Bilinear
                                                                                    : SamplingMode::Nearest);
        }
        if (in.justPressed(Action::Fullscreen)) platform.window().fullscreen(!platform.window().fullscreen());
    });

    FrameDrawState       frame;
    std::optional<Shown> shown;
    loop.renderLoop([&]() {
        frame.layers.clear();

        DrawLayer checker{.key = "checker"};
        checker.z       = 0;
        checker.size    = PixelSize{kViewW, kViewH};
        checker.scroll  = view.scroll;
        checker.content = TileContent{.widthInTiles  = kMapW,
                                      .heightInTiles = kMapH,
                                      .cells         = std::span<const TileCell>(cells)};
        frame.layers.push_back(checker);

        const std::vector<Sprite> sprites = walkers(view, walker, walkerPalette);
        DrawLayer                 walking{.key = "walkers"};
        walking.z       = 10;
        walking.size    = PixelSize{kViewW, kViewH};
        walking.content = SpriteContent{.sprites = std::span<const Sprite>(sprites)};
        frame.layers.push_back(walking);

        renderer.renderFrame(frame);

        // The rect this frame was drawn into, read back from the renderer's channel (output_rect.h).
        const Shown now{.mode     = renderer.scaleMode(),
                        .aspect   = view.aspect,
                        .sampling = renderer.samplingMode(),
                        .rect     = outputRect()};
        if (!shown || !(*shown == now)) {
            printShown(now);
            shown = now;
        }
    });

    std::printf(
        "Fractional scaling: a 256x224 picture in a 1100x700 window. 1 whole multiples, 2 the largest scale that\n"
        "fits, A the next pixel aspect (drawn under 2), S the sampling, F fullscreen, ARROWS scroll the checker.\n"
        "Close to quit.\n\n");

    WindowedHost host{loop, platform};
    host.run();
    return 0;
}
