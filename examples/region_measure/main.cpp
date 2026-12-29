// What a region's effects measure: the frame they run in, or the region's own shape.
//
// The Game Boy Color picture — a checker field with a square the arrow keys steer (or, on a touchscreen, a finger
// places) — fills the window under Canvas::Output, the room beside it a dim field. Over the picture a region
// shaped ShapePoints::rectangle({0, 0}, 160, 144) carries a panel look, this example's own stage
// (shaders/panel.frag.hlsl): a light falling from the top-left corner to the bottom-right, a dark seam along the
// top and left edge of every pixel, and a faint grain, all written against the stage's `uv` and its size uniforms.
// In the room — left of the picture in a wide window, below it in a tall one — a second region carries a Gleam
// whose sweep advances every tick.
//
// M switches both regions between RegionMeasure::Frame and RegionMeasure::Shape. At Shape each region's effects
// measure its own box: the light runs corner to corner across the picture, the seams and the grain are the
// picture's pixels', and the sheen's crest crosses the room's region on every cycle. At Frame they measure the
// canvas: the light's fall spans the whole window, so the picture sits in a slice of it, the grain is the canvas's,
// and the crest sweeps across the whole canvas and crosses the room's region for only part of the cycle. C switches
// the canvas between the output and the picture alone (Canvas::Picture), where the picture is the frame and the
// two measures draw the picture's look alike. Whenever the measure or the canvas changes, one line prints.
//
//   Arrows / a finger   steer the square
//   M                   the measure: Frame / Shape
//   C                   the canvas: the output / the picture alone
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
#include "retropp/output.h"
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

#if !defined(__ANDROID__)
constexpr PixelSize kWindow{864, 432};  // room left and right of the picture
#endif

// The art atlas, one 8×8 tile per entry: a solid square with a dark rim, the checker cell of the picture's field,
// and the solid tile of the room. Index 0 is see-through.
constexpr int kArtSquare  = 0;
constexpr int kArtChecker = 1;
constexpr int kArtSolid   = 2;
constexpr int kArtTiles   = 3;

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
            set(kArtSolid, x, y, 1);
        }
    }
    return atlas;
}

enum class Action : std::uint8_t { Left, Right, Up, Down, Measure, Canvas, Quit };

const char* measureName(RegionMeasure m) { return m == RegionMeasure::Shape ? "Shape" : "Frame"; }
const char* canvasName(Canvas c) { return c == Canvas::Output ? "Output" : "Picture"; }

// The room's region in `bounds` (canvas pixels): left of the picture when the canvas is wider than tall, below it
// otherwise, inset by 8 pixels; an empty shape when there is no room.
ShapePoints roomShape(IntRect bounds) {
    constexpr float kInset = 8.0f;
    if (bounds.width > bounds.height) {
        const float w = static_cast<float>(-bounds.x) - 2.0f * kInset;
        if (w <= 0.0f) return ShapePoints{};
        return ShapePoints::rectangle(Point{static_cast<float>(bounds.x) + kInset, kInset}, w,
                                      static_cast<float>(kPicture.height) - 2.0f * kInset);
    }
    const float h = static_cast<float>(bounds.y + bounds.height - kPicture.height) - 2.0f * kInset;
    if (h <= 0.0f) return ShapePoints{};
    return ShapePoints::rectangle(Point{kInset, static_cast<float>(kPicture.height) + kInset},
                                  static_cast<float>(kPicture.width) - 2.0f * kInset, h);
}

}  // namespace

int main() {
    const EngineConfig config{
        .identity     = {.organization = "Retro++", .application = "region_measure"},
        .viewport     = kPicture,
        .enhancements = {.canvas = Canvas::Output, .picturePlacement = PicturePlacement::Auto},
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
        {Action::Canvas, {SDL_SCANCODE_C}},
        {Action::Quit, {SDL_SCANCODE_ESCAPE}},
    });

    // The panel look: the stage's handle, named by a Custom effect.
    const PostProcessStageId panel = renderer.registerPostProcessStage("examples/region_measure/shaders/panel.frag.hlsl");

    const std::vector<std::uint8_t> artPx = artAtlas();
    const AtlasId art = renderer.uploadAtlas(artPx.data(), kTile * kArtTiles, kTile, TransparentIndices::GameBoy).atlasId;
    const std::array<Rgba8, 3> checkerColors{{{0, 0, 0}, {124, 170, 118}, {176, 214, 150}}};
    const std::array<Rgba8, 2> roomColors{{{0, 0, 0}, {70, 78, 120}}};
    const std::array<Rgba8, 3> squareColors{{{0, 0, 0}, {255, 200, 80}, {120, 70, 20}}};
    const PaletteId checkerPal = renderer.uploadPalette(std::span<const Rgba8>(checkerColors));
    const PaletteId roomPal    = renderer.uploadPalette(std::span<const Rgba8>(roomColors));
    const PaletteId squarePal  = renderer.uploadPalette(std::span<const Rgba8>(squareColors));

#if !defined(__ANDROID__)
    platform.window().size({kWindow.width, kWindow.height});
#endif

    RegionMeasure measure = RegionMeasure::Shape;
    IntRect       bounds{0, 0, kPicture.width, kPicture.height};
    int           squareX = kPicture.width / 2 - kTile / 2;
    int           squareY = kPicture.height / 2 - kTile / 2;
    float         sweep   = -0.3f;
    std::string   printed;

    loop.simTick([&](const InputState& in) {
        if (in.justPressed(Action::Quit)) loop.exitRequest();
        if (in.justPressed(Action::Measure))
            measure = measure == RegionMeasure::Shape ? RegionMeasure::Frame : RegionMeasure::Shape;
        if (in.justPressed(Action::Canvas))
            renderer.canvas(renderer.canvas() == Canvas::Output ? Canvas::Picture : Canvas::Output);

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
        bounds = renderer.canvasBounds();

        const std::string status = std::string("MEASURE ") + measureName(measure) + "  CANVAS " +
                                   canvasName(renderer.canvas());
        if (status != printed) {
            printed = status;
            std::printf("%s\n", status.c_str());
        }
    });

    std::vector<TileCell> roomCells;
    std::vector<TileCell> checkerCells;
    std::vector<Sprite>   sprites;
    FrameDrawState        frame;
    loop.renderLoop([&] {
        frame.layers.clear();
        frame.regions.clear();

        // The room: one solid tile repeating over every pixel of the canvas.
        roomCells.assign(1, TileCell{.atlas = art, .tile = kArtSolid, .palette = roomPal});
        frame.layers.push_back(DrawLayer{
            .key = "room", .z = 0, .size = kPicture.size(),
            .content = TileContent{.widthInTiles = 1, .heightInTiles = 1, .cells = std::span<const TileCell>(roomCells)}});

        // The picture's field: checker cells over the picture alone.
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

        // The panel look over the picture, and the sheen in the room — both measuring what M chose.
        frame.regions.push_back(Region{.key     = "panel",
                                       .shape   = ShapePoints::rectangle(Point{0.0f, 0.0f}, 160.0f, 144.0f),
                                       .effects = {ScreenSpaceEffect{.kind         = ScreenSpaceEffectKind::Custom,
                                                                     .customShader = panel}},
                                       .measure = measure});
        if (ShapePoints room = roomShape(bounds); room.hasRegion()) {
            frame.regions.push_back(
                Region{.key     = "shine",
                       .shape   = std::move(room),
                       .effects = {ScreenSpaceEffect{.kind  = ScreenSpaceEffectKind::Gleam,
                                                     .sweep = sweep, .width = 0.12f, .gain = 1.2f, .slant = 0.4f}},
                       .measure = measure});
        }

        renderer.renderFrame(frame);
    });

    std::printf("Region measure: a region's effects measure the frame or the region's own shape. The arrows steer "
                "the square; M switches the measure between Frame and Shape, C the canvas; Escape quits.\n");
    WindowedHost{loop, platform}.run();
    return 0;
}
