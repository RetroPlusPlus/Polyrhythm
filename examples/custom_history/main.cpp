// Custom-history demo — a game-registered custom stage reads what it wrote on the previous frame.
//
// A custom stage becomes a history stage with one declaration line in its .hlsl, `// @retropp:history`. The
// platform keeps what the stage wrote on the previous frame and hands it back through `sampleHistory(uv)`, which
// takes the same uv `sampleSource(uv)` does. The demo registers two history stages and runs one of them at a time:
//
//   • lcd_ghost.frag.hlsl retains its own output, so its blend decays exponentially by `persistence` per tick of
//     game time, raised to `historySpan()`: a trail.
//   • frame_echo.frag.hlsl has a `history()` body that retains its input, so its blend by `mix` lays the previous
//     frame's picture over the current one: one echo.
//
// The running stage sits at two sites at once. On the frame (FrameDrawState::postEffects) its history is the
// screen, so the falling piece leaves its trail or its echo behind on the backdrop. On the crossing piece (a
// Sprite's own `effects`, Layer scope) its history is the sprite's own pixels: the piece switches between two
// frames of art every eight ticks, the stage blends each new frame with what it retained of the one before, and
// that blend travels with the piece as it crosses.
//
// Space swaps both sites between the two stages, Up and Down move the factor in steps of 0.1 within [0, 0.9],
// Tab (while held) submits the frame with neither stage, Backspace toggles fullscreen. Close the window to quit.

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
#include "retropp/image.h"  // TransparentIndices
#include "retropp/input.h"
#include "retropp/input_actions.h"
#include "retropp/palette.h"
#include "retropp/renderer.h"
#include "retropp/run_loop.h"
#include "retropp/sdl_platform.h"
#include "retropp/windowed_host.h"

namespace {

using namespace retropp;

constexpr int kViewW = 160, kViewH = 144;
constexpr int kMapW = 20, kMapH = 18;  // 8×8 backdrop tiles covering the viewport

constexpr int kPieceW = 8, kPieceH = 16;  // the falling piece
constexpr int kBlink = 16;                // each of the crossing piece's two frames is kBlink × kBlink
constexpr int kBlinkTicks = 8;            // ticks each of the crossing piece's frames is shown

enum class Action : std::uint8_t { SwapStage, Longer, Shorter, Bare, Fullscreen };

// The falling piece: index 1 inside a one-pixel rim of index 2.
[[nodiscard]] std::vector<std::uint8_t> pieceArt() {
    std::vector<std::uint8_t> a(static_cast<std::size_t>(kPieceW) * kPieceH, 1);
    for (int y = 0; y < kPieceH; ++y)
        for (int x = 0; x < kPieceW; ++x)
            if (x == 0 || y == 0 || x == kPieceW - 1 || y == kPieceH - 1)
                a[static_cast<std::size_t>(y) * kPieceW + x] = 2;
    return a;
}

// The crossing piece's sheet, two frames side by side on a transparent (index 0) field: a filled disc of index 1
// in cells 0–1, a diamond outline of index 2 in cells 2–3. A frame's `tile` is its top-left cell: 0 or 2.
[[nodiscard]] std::vector<std::uint8_t> blinkArt() {
    constexpr int kSheetW = 2 * kBlink;
    std::vector<std::uint8_t> a(static_cast<std::size_t>(kSheetW) * kBlink, 0);
    const float c = (kBlink - 1) * 0.5f;
    for (int y = 0; y < kBlink; ++y)
        for (int x = 0; x < kBlink; ++x) {
            const float dx = x - c, dy = y - c;
            if (dx * dx + dy * dy <= 6.5f * 6.5f) a[static_cast<std::size_t>(y) * kSheetW + x] = 1;
            const float l1 = (dx < 0 ? -dx : dx) + (dy < 0 ? -dy : dy);
            if (l1 >= 5.0f && l1 <= 7.5f) a[static_cast<std::size_t>(y) * kSheetW + kBlink + x] = 2;
        }
    return a;
}

}  // namespace

int main() {

    const EngineConfig config{
        .identity = {.organization = "Retro++", .application = "CustomHistory"},
        .window   = {.title = "Polyrhythm — custom history demo (a trail and an echo, on the frame and on a sprite)"},
        .viewport = ViewportResolution{kViewW, kViewH}};
    EngineConfig::setActive(config);
    SteadyClock clock;
    RunLoop     loop{clock};
    SdlPlatform platform;
    Renderer    renderer{platform.device(), platform.sdlWindow()};

    ActionMap map{
        {Action::SwapStage, {SDL_SCANCODE_SPACE, PadButton::FaceSouth}},
        {Action::Longer, {SDL_SCANCODE_UP, PadButton::DpadUp}},
        {Action::Shorter, {SDL_SCANCODE_DOWN, PadButton::DpadDown}},
        {Action::Bare, {SDL_SCANCODE_TAB, PadButton::FaceEast}},
        {Action::Fullscreen, {SDL_SCANCODE_BACKSPACE, PadButton::Select}},
    };
    platform.actions(map);

    // The two stages, registered by path: the build scans this source for the .hlsl literals, compiles each, reads
    // its `// @retropp:history` line, and builds the stage's history variants. A Custom effect names the handle.
    const PostProcessStageId ghostStage =
        renderer.registerPostProcessStage("examples/custom_history/lcd_ghost.frag.hlsl");
    const PostProcessStageId echoStage =
        renderer.registerPostProcessStage("examples/custom_history/frame_echo.frag.hlsl");

    // ── Scene art, built in code ──
    std::array<std::uint8_t, 64> darkTile{};
    const AtlasId               bgAtlas = renderer.uploadAtlas(darkTile.data(), 8, 8).atlasId;
    const std::array<Rgba8, 1>  bgPal{{{12, 14, 22}}};
    const PaletteId             bgPalId = renderer.uploadPalette(std::span<const Rgba8>(bgPal));
    const std::vector<TileCell> bgCells(static_cast<std::size_t>(kMapW) * kMapH,
                                        TileCell{.atlas = bgAtlas, .tile = 0, .palette = bgPalId});

    const auto                 piecePx    = pieceArt();
    const AtlasId              pieceAtlas = renderer.uploadAtlas(piecePx.data(), kPieceW, kPieceH).atlasId;
    const std::array<Rgba8, 3> piecePal{{{0, 0, 0}, {250, 214, 92}, {255, 250, 214}}};  // 1 = fill, 2 = rim
    const PaletteId            piecePalId = renderer.uploadPalette(std::span<const Rgba8>(piecePal));

    const auto    blinkPx    = blinkArt();
    const AtlasId blinkAtlas =
        renderer.uploadAtlas(blinkPx.data(), 2 * kBlink, kBlink, TransparentIndices::GameBoy).atlasId;
    const std::array<Rgba8, 3> blinkPal{{{0, 0, 0}, {240, 84, 60}, {80, 224, 240}}};  // 1 = the disc, 2 = the diamond
    const PaletteId            blinkPalId = renderer.uploadPalette(std::span<const Rgba8>(blinkPal));

    // ── State, advanced on the tick ──
    bool useGhost     = true;  // which stage both sites run: lcd_ghost (trail) or frame_echo (echo)
    int  factorTenths = 6;     // the stage's factor in tenths: persistence for lcd_ghost, mix for frame_echo
    bool bare         = false; // Tab held: the frame goes out with neither stage
    int  pieceY       = -kPieceH;
    int  blinkX       = -kBlink;
    int  pieceLap     = 0;  // passes down the screen; part of the falling piece's key
    int  blinkLap     = 0;  // passes across the screen; part of the crossing piece's key
    int  blinkTick    = 0;  // ticks since the crossing piece last switched frames
    bool blinkSecond  = false;  // the crossing piece's frame: the disc, or the diamond

    loop.simTick([&](const InputState& in) {
        if (in.justPressed(Action::SwapStage)) {
            useGhost = !useGhost;
            std::printf("[demo] stage: %s\n",
                        useGhost ? "lcd_ghost — retains its own output; a trail"
                                 : "frame_echo — a history() body retains its input; one echo");
        }
        if (in.justPressed(Action::Longer) && factorTenths < 9) ++factorTenths;
        if (in.justPressed(Action::Shorter) && factorTenths > 0) --factorTenths;
        if (in.justPressed(Action::Longer) || in.justPressed(Action::Shorter))
            std::printf("[demo] factor: 0.%d\n", factorTenths);
        if (in.justPressed(Action::Fullscreen)) platform.window().fullscreen(!platform.window().fullscreen());
        bare = in.isHeld(Action::Bare);

        // One row per tick, and two pixels per tick. A piece that leaves the screen starts a new pass at the top
        // or the left, which counts its lap.
        if (++pieceY >= kViewH) { pieceY = -kPieceH; ++pieceLap; }
        if ((blinkX += 2) >= kViewW) { blinkX = -kBlink; ++blinkLap; }
        // The crossing piece holds each frame for kBlinkTicks ticks. A display whose refresh is not the tick rate
        // shows a frame now and then that carries no tick, where the art holds while the eased position moves on;
        // inside an eight-tick frame that held frame cannot be seen.
        if (++blinkTick == kBlinkTicks) { blinkTick = 0; blinkSecond = !blinkSecond; }
    });

    FrameDrawState      frame;
    std::vector<Sprite> pieces;
    loop.renderLoop([&]() {
        frame.layers.clear();
        frame.postEffects.clear();
        pieces.clear();

        const float factor = static_cast<float>(factorTenths) / 10.0f;
        const ScreenSpaceEffect history =
            useGhost ? ScreenSpaceEffect{.kind = ScreenSpaceEffectKind::Custom, .customShader = ghostStage,
                                         .persistence = factor}
                     : ScreenSpaceEffect{.kind = ScreenSpaceEffectKind::Custom, .customShader = echoStage,
                                         .mix = factor};

        DrawLayer backdrop{.key = "backdrop"};
        backdrop.z       = 0;
        backdrop.size    = PixelSize{kViewW, kViewH};
        backdrop.content = TileContent{.widthInTiles = kMapW, .heightInTiles = kMapH,
                                       .cells = std::span<const TileCell>(bgCells)};
        frame.layers.push_back(backdrop);

        // Each pass of a piece is its own object, keyed by its lap: the interpolator places a new pass where it
        // enters rather than easing it back across the screen from where the last pass left, and the crossing
        // piece's history starts from its art on each pass.
        //
        // The falling piece carries no effect of its own; the frame's stage draws its trail or its echo.
        pieces.push_back(Sprite{.key = "falling-" + std::to_string(pieceLap), .x = 36, .y = pieceY,
                                .size = AssetDimensions{.width = kPieceW, .height = kPieceH},
                                .atlas = pieceAtlas, .tile = 0, .palette = piecePalId});

        // The crossing piece carries the stage in its own effects: at Layer scope sampleSource reads the sprite's
        // art and sampleHistory reads what the stage wrote over that art on the previous frame, so the blend of its
        // two frames is kept in the sprite's own pixels and moves with it.
        Sprite crossing{.key = "crossing-" + std::to_string(blinkLap), .x = blinkX, .y = 96,
                        .size = AssetDimensions{.width = kBlink, .height = kBlink},
                        .atlas = blinkAtlas, .tile = static_cast<std::uint16_t>(blinkSecond ? 2 : 0),
                        .palette = blinkPalId};
        if (!bare) crossing.effects = {history};
        pieces.push_back(crossing);

        DrawLayer actors{.key = "actors"};
        actors.z       = 10;
        actors.size    = PixelSize{kViewW, kViewH};
        actors.content = SpriteContent{.sprites = std::span<const Sprite>(pieces)};
        frame.layers.push_back(actors);

        // The frame's stage, over the composited image: its history is the screen.
        if (!bare) frame.postEffects.push_back(history);

        renderer.renderFrame(frame);
    });

    std::printf("custom-history demo — a game shader reads what it wrote on the previous frame with one line:\n"
                "  // @retropp:history   (declares the stage a history stage; sampleHistory(uv) reads it)\n"
                "lcd_ghost retains its own output, so a change decays by its factor per tick: a trail.\n"
                "frame_echo defines float4 history(float2 uv) to retain its input, so the previous frame shows\n"
                "once: an echo. The stage runs on the frame (a trail behind the falling piece) and on the crossing\n"
                "piece itself (the blend of its two frames, moving with it).\n");
    std::printf("[demo] Space = swap lcd_ghost / frame_echo, Up/Down = the factor (0.6 at start), "
                "Tab (held) = neither stage, Backspace = fullscreen. Close to quit.\n");
    WindowedHost host{loop, platform};
    host.run();
    return 0;
}
