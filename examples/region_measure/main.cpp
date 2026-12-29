// What a region's effects measure: the frame they run in, or the region's own shape.
//
// The Game Boy Color picture is a checker field with a square the arrow keys steer (or, on a touchscreen, a finger
// places). Over its lower-right quarter a region shaped ShapePoints::rectangle({80, 72}, 80, 72) carries a panel look,
// this example's own stage (shaders/panel.frag.hlsl): a light falling from the top-left corner to the bottom-right, a
// dark seam along the top and left edge of every pixel, and a faint grain, all written against the stage's `uv` and
// its size uniforms. Over a band near the top-left corner, ShapePoints::rectangle({16, 16}, 64, 24), a second region
// carries a Gleam whose sweep advances every tick.
//
// M switches both regions between RegionMeasure::Frame and RegionMeasure::Shape. At Shape each region's effects
// measure its own box: the light falls corner to corner across the panel, the seams and the grain are the panel's
// pixels', and the sheen's crest crosses the band on every cycle. At Frame they measure the picture: the panel shows a
// slice of a fall across the whole picture, the grain is the picture's, and the crest sweeps across the whole picture
// and crosses the band for only part of each cycle. Whenever the measure changes, one line prints.
//
//   Arrows / a finger   steer the square
//   M                   the measure: Frame / Shape
//   Escape              quit

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <span>
#include <string>
#include <vector>

#include "retropp/clock.h"
#include "retropp/draw_state.h"
#include "retropp/engine_config.h"
#include "retropp/geometry.h"
#include "retropp/image.h"  // TransparentIndices
#include "retropp/input.h"
#include "retropp/input_actions.h"
#include "retropp/palette.h"
#include "retropp/renderer.h"
#include "retropp/run_loop.h"
#include "retropp/sdl_platform.h"
#include "retropp/viewport.h"
#include "retropp/windowed_host.h"

namespace {

using namespace retropp;

constexpr int                kTile    = 8;
constexpr ViewportResolution kPicture = ViewportResolution::GameBoyColor;  // 160×144

// The art atlas, one 8×8 tile per entry: a solid square with a dark rim and the checker cell of the picture's field.
// Index 0 is see-through.
constexpr int kArtSquare  = 0;
constexpr int kArtChecker = 1;
constexpr int kArtTiles   = 2;

std::vector<std::uint8_t> artAtlas() {
    const int                 width = kTile * kArtTiles;
    std::vector<std::uint8_t> atlas(static_cast<std::size_t>(width) * kTile, 0);
    auto set = [&](int tile, int x, int y, std::uint8_t index) {
        atlas[static_cast<std::size_t>(y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(tile * kTile + x)] =
            index;
    };
    for (int y = 0; y < kTile; ++y) {
        for (int x = 0; x < kTile; ++x) {
            set(kArtSquare, x, y, (x == 0 || y == 0 || x == 7 || y == 7) ? 2 : 1);
            set(kArtChecker, x, y, ((x / 4) + (y / 4)) % 2 == 0 ? 1 : 2);
        }
    }
    return atlas;
}

enum class Action : std::uint8_t { Left, Right, Up, Down, Measure, Quit };

const char* measureName(RegionMeasure m) { return m == RegionMeasure::Shape ? "Shape" : "Frame"; }

}  // namespace

int main() {
    const EngineConfig config{
        .identity     = {.organization = "Retro++", .application = "region_measure"},
        .viewport     = kPicture,
        // The panel's seams sit inside each picture pixel, so the stage evaluates at every output pixel.
        .evaluationGrid = EvaluationGrid::Output,
    };
    EngineConfig::setActive(config);

    SteadyClock clock;
    RunLoop     loop{clock};
    SdlPlatform platform;
    Renderer    renderer{platform.device(), platform.sdlWindow()};

    platform.actions(ActionMap{
        {Action::Left, {SDL_SCANCODE_LEFT}},
        {Action::Right, {SDL_SCANCODE_RIGHT}},
        {Action::Up, {SDL_SCANCODE_UP}},
        {Action::Down, {SDL_SCANCODE_DOWN}},
        {Action::Measure, {SDL_SCANCODE_M}},
        {Action::Quit, {SDL_SCANCODE_ESCAPE}},
    });

    // The panel look: the stage's handle, named by a Custom effect.
    const PostProcessStageId panel = renderer.registerPostProcessStage("examples/region_measure/shaders/panel.frag.hlsl");

    const std::vector<std::uint8_t> artPx = artAtlas();
    const AtlasId art = renderer.uploadAtlas(artPx.data(), kTile * kArtTiles, kTile, TransparentIndices::GameBoy).atlasId;
    const std::array<Rgba8, 3> checkerColors{{{0, 0, 0}, {124, 170, 118}, {176, 214, 150}}};
    const std::array<Rgba8, 3> squareColors{{{0, 0, 0}, {255, 200, 80}, {120, 70, 20}}};
    const PaletteId checkerPal = renderer.uploadPalette(std::span<const Rgba8>(checkerColors));
    const PaletteId squarePal  = renderer.uploadPalette(std::span<const Rgba8>(squareColors));

    RegionMeasure measure = RegionMeasure::Shape;
    int           squareX = kPicture.width / 2 - kTile / 2;
    int           squareY = kPicture.height / 2 - kTile / 2;
    float         sweep   = -0.3f;
    std::string   printed;

    loop.simTick([&](const InputState& in) {
        if (in.justPressed(Action::Quit)) loop.exitRequest();
        if (in.justPressed(Action::Measure))
            measure = measure == RegionMeasure::Shape ? RegionMeasure::Frame : RegionMeasure::Shape;

        if (in.isHeld(Action::Left)) --squareX;
        if (in.isHeld(Action::Right)) ++squareX;
        if (in.isHeld(Action::Up)) --squareY;
        if (in.isHeld(Action::Down)) ++squareY;
        for (const Touch& t : in.touches()) {
            if (!t.ended && !t.canceled) {
                squareX = t.pos.x - kTile / 2;
                squareY = t.pos.y - kTile / 2;
            }
        }
        squareX = std::clamp(squareX, 0, kPicture.width - kTile);
        squareY = std::clamp(squareY, 0, kPicture.height - kTile);

        // The sheen's crest crosses 0..1 of whatever it measures, from just before it to just past it.
        sweep += 0.01f;
        if (sweep > 1.3f) sweep = -0.3f;

        const std::string status = std::string("MEASURE ") + measureName(measure);
        if (status != printed) {
            printed = status;
            std::printf("%s\n", status.c_str());
        }
    });

    std::vector<TileCell> checkerCells;
    std::vector<Sprite>   sprites;
    FrameDrawState        frame;
    loop.renderLoop([&] {
        frame.layers.clear();
        frame.regions.clear();

        // The picture's field: checker cells over the picture.
        constexpr int cols = kPicture.width / kTile;
        constexpr int rows = kPicture.height / kTile;
        checkerCells.assign(static_cast<std::size_t>(cols * rows),
                            TileCell{.atlas = art, .tile = kArtChecker, .palette = checkerPal});
        frame.layers.push_back(DrawLayer{.key     = "field",
                                         .z       = 1,
                                         .size    = kPicture.size(),
                                         .content = TileContent{.widthInTiles  = cols,
                                                                .heightInTiles = rows,
                                                                .cells = std::span<const TileCell>(checkerCells),
                                                                .wrap  = TileWrap::Blank}});

        sprites.assign(1, Sprite{.key = "square", .x = squareX, .y = squareY, .atlas = art, .tile = kArtSquare,
                                 .palette = squarePal});
        frame.layers.push_back(DrawLayer{.key = "actors", .z = 10, .size = kPicture.size(),
                                         .content = SpriteContent{.sprites = std::span<const Sprite>(sprites)}});

        // The panel look over the lower-right quarter, and the sheen over the band — both measuring what M chose.
        frame.regions.push_back(Region{.key     = "panel",
                                       .shape   = ShapePoints::rectangle(Point{80.0f, 72.0f}, 80.0f, 72.0f),
                                       .effects = {ScreenSpaceEffect{.kind         = ScreenSpaceEffectKind::Custom,
                                                                     .customShader = panel}},
                                       .measure = measure});
        frame.regions.push_back(
            Region{.key     = "shine",
                   .shape   = ShapePoints::rectangle(Point{16.0f, 16.0f}, 64.0f, 24.0f),
                   .effects = {ScreenSpaceEffect{.kind  = ScreenSpaceEffectKind::Gleam,
                                                 .sweep = sweep, .width = 0.12f, .gain = 1.2f, .slant = 0.4f}},
                   .measure = measure});

        renderer.renderFrame(frame);
    });

    std::printf("Region measure: a region's effects measure the frame or the region's own shape. The arrows steer "
                "the square; M switches the measure between Frame and Shape; Escape quits.\n");
    WindowedHost{loop, platform}.run();
    return 0;
}
