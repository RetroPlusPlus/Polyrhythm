// The canvas: the frame reaches the window's edges, the picture is placed in it, and the room beside the picture holds
// the engine's virtual controls.
//
// The Game Boy Color picture — a checker field with a square in it — is placed in the window by the rule: centered
// when the window is wider than tall, at the top when it is taller than wide. With the canvas reaching the output
// (Canvas::Output) the room beside the picture is black, and the Game Boy preset's controls sit in it, placed from
// renderer.canvasBounds(): the D-pad left of the picture and A and B right of it in a wide window, all of them below it
// in a tall one, SELECT and START with them. A finger, or the mouse with its left button held, presses them in the
// same pixels as the picture. The D-pad steers the square, A holds it at double speed, B puts it back in the middle,
// SELECT switches the canvas and START steps the placement. Four lines at the picture's top-left corner read the
// canvas's bounds, the picture's rect in output pixels, the placement and the orientation, and print to the console
// whenever they change.
//
// Under the picture alone (Canvas::Picture) the canvas is the picture: the room is bars and the controls sit over the
// picture's own edges; SELECT or C switches the canvas back. P steps the placement through Auto, Center, Top and an
// exact origin at the output's corner. O steps the orientation through Any, Landscape and Portrait with
// window().orientations(): on Android the window is the screen, and under Any it turns as the device does, while
// Landscape or Portrait turns it to that kind and holds it; on the desktop the line reads the kind and the window keeps
// its shape. On the desktop the window opens wide, and W switches it between wide and tall.
//
//   D-pad / A / B    the square (a finger, or the mouse with the left button)
//   SELECT / C       the canvas: the output / the picture alone
//   START / P        the placement: Auto, Center, Top, at(0, 0)
//   O                the orientation: Any, Landscape, Portrait
//   W                the window: wide / tall (desktop)
//   Escape           quit

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include <SDL3/SDL.h>

#include "retropp/clock.h"
#include "retropp/draw_state.h"
#include "retropp/engine_config.h"
#include "retropp/geometry.h"
#include "retropp/image.h"  // TransparentIndices
#include "retropp/input.h"
#include "retropp/input_actions.h"
#include "retropp/output.h"
#include "retropp/output_rect.h"
#include "retropp/palette.h"
#include "retropp/renderer.h"
#include "retropp/run_loop.h"
#include "retropp/sdl_platform.h"
#include "retropp/viewport.h"
#include "retropp/virtual_controls.h"
#include "retropp/windowed_host.h"

namespace {

using namespace retropp;

constexpr int                kTile    = 8;
constexpr ViewportResolution kPicture = ViewportResolution::GameBoyColor;  // 160×144

#if !defined(__ANDROID__)
// The desktop window's two shapes, in logical points: room beside the picture, or below it.
constexpr PixelSize kWideWindow{864, 432};
constexpr PixelSize kTallWindow{432, 720};
#endif

// ── A 5×7 font, one byte per row, the low five bits the columns (bit 4 = left) ──
using Glyph = std::array<std::uint8_t, 7>;

constexpr std::array<Glyph, 26> kLetters{{
    {0b01110, 0b10001, 0b10001, 0b11111, 0b10001, 0b10001, 0b10001},  // A
    {0b11110, 0b10001, 0b10001, 0b11110, 0b10001, 0b10001, 0b11110},  // B
    {0b01110, 0b10001, 0b10000, 0b10000, 0b10000, 0b10001, 0b01110},  // C
    {0b11110, 0b10001, 0b10001, 0b10001, 0b10001, 0b10001, 0b11110},  // D
    {0b11111, 0b10000, 0b10000, 0b11110, 0b10000, 0b10000, 0b11111},  // E
    {0b11111, 0b10000, 0b10000, 0b11110, 0b10000, 0b10000, 0b10000},  // F
    {0b01110, 0b10001, 0b10000, 0b10111, 0b10001, 0b10001, 0b01111},  // G
    {0b10001, 0b10001, 0b10001, 0b11111, 0b10001, 0b10001, 0b10001},  // H
    {0b01110, 0b00100, 0b00100, 0b00100, 0b00100, 0b00100, 0b01110},  // I
    {0b00111, 0b00010, 0b00010, 0b00010, 0b00010, 0b10010, 0b01100},  // J
    {0b10001, 0b10010, 0b10100, 0b11000, 0b10100, 0b10010, 0b10001},  // K
    {0b10000, 0b10000, 0b10000, 0b10000, 0b10000, 0b10000, 0b11111},  // L
    {0b10001, 0b11011, 0b10101, 0b10101, 0b10001, 0b10001, 0b10001},  // M
    {0b10001, 0b10001, 0b11001, 0b10101, 0b10011, 0b10001, 0b10001},  // N
    {0b01110, 0b10001, 0b10001, 0b10001, 0b10001, 0b10001, 0b01110},  // O
    {0b11110, 0b10001, 0b10001, 0b11110, 0b10000, 0b10000, 0b10000},  // P
    {0b01110, 0b10001, 0b10001, 0b10001, 0b10101, 0b10010, 0b01101},  // Q
    {0b11110, 0b10001, 0b10001, 0b11110, 0b10100, 0b10010, 0b10001},  // R
    {0b01111, 0b10000, 0b10000, 0b01110, 0b00001, 0b00001, 0b11110},  // S
    {0b11111, 0b00100, 0b00100, 0b00100, 0b00100, 0b00100, 0b00100},  // T
    {0b10001, 0b10001, 0b10001, 0b10001, 0b10001, 0b10001, 0b01110},  // U
    {0b10001, 0b10001, 0b10001, 0b10001, 0b10001, 0b01010, 0b00100},  // V
    {0b10001, 0b10001, 0b10001, 0b10101, 0b10101, 0b10101, 0b01010},  // W
    {0b10001, 0b10001, 0b01010, 0b00100, 0b01010, 0b10001, 0b10001},  // X
    {0b10001, 0b10001, 0b10001, 0b01010, 0b00100, 0b00100, 0b00100},  // Y
    {0b11111, 0b00001, 0b00010, 0b00100, 0b01000, 0b10000, 0b11111},  // Z
}};

constexpr std::array<Glyph, 10> kDigits{{
    {0b01110, 0b10001, 0b10011, 0b10101, 0b11001, 0b10001, 0b01110},  // 0
    {0b00100, 0b01100, 0b00100, 0b00100, 0b00100, 0b00100, 0b01110},  // 1
    {0b01110, 0b10001, 0b00001, 0b00010, 0b00100, 0b01000, 0b11111},  // 2
    {0b11111, 0b00010, 0b00100, 0b00010, 0b00001, 0b10001, 0b01110},  // 3
    {0b00010, 0b00110, 0b01010, 0b10010, 0b11111, 0b00010, 0b00010},  // 4
    {0b11111, 0b10000, 0b11110, 0b00001, 0b00001, 0b10001, 0b01110},  // 5
    {0b00110, 0b01000, 0b10000, 0b11110, 0b10001, 0b10001, 0b01110},  // 6
    {0b11111, 0b00001, 0b00010, 0b00100, 0b01000, 0b01000, 0b01000},  // 7
    {0b01110, 0b10001, 0b10001, 0b01110, 0b10001, 0b10001, 0b01110},  // 8
    {0b01110, 0b10001, 0b10001, 0b01111, 0b00001, 0b00010, 0b01100},  // 9
}};

constexpr Glyph kMinus{0b00000, 0b00000, 0b00000, 0b11111, 0b00000, 0b00000, 0b00000};
constexpr Glyph kComma{0b00000, 0b00000, 0b00000, 0b00000, 0b00110, 0b00100, 0b01000};

// The text atlas, one 8×8 tile per entry: blank, A–Z, 0–9, minus, comma. Index 0 is see-through.
constexpr int kTextBlank   = 0;
constexpr int kTextLetterA = 1;
constexpr int kTextDigit0  = kTextLetterA + 26;
constexpr int kTextMinus   = kTextDigit0 + 10;
constexpr int kTextComma   = kTextMinus + 1;
constexpr int kTextTiles   = kTextComma + 1;

int textTile(char c) {
    if (c >= 'A' && c <= 'Z') return kTextLetterA + (c - 'A');
    if (c >= 'a' && c <= 'z') return kTextLetterA + (c - 'a');
    if (c >= '0' && c <= '9') return kTextDigit0 + (c - '0');
    if (c == '-') return kTextMinus;
    if (c == ',') return kTextComma;
    return kTextBlank;
}

std::vector<std::uint8_t> textAtlas() {
    const int                 width = kTile * kTextTiles;
    std::vector<std::uint8_t> atlas(static_cast<std::size_t>(width) * kTile, 0);
    auto stamp = [&](int tile, const Glyph& glyph) {
        for (int row = 0; row < 7; ++row) {
            for (int col = 0; col < 5; ++col) {
                if ((glyph[static_cast<std::size_t>(row)] >> (4 - col)) & 1) {
                    atlas[static_cast<std::size_t>(row) * static_cast<std::size_t>(width) +
                          static_cast<std::size_t>(tile * kTile + 1 + col)] = 1;
                }
            }
        }
    };
    for (int i = 0; i < 26; ++i) stamp(kTextLetterA + i, kLetters[static_cast<std::size_t>(i)]);
    for (int i = 0; i < 10; ++i) stamp(kTextDigit0 + i, kDigits[static_cast<std::size_t>(i)]);
    stamp(kTextMinus, kMinus);
    stamp(kTextComma, kComma);
    return atlas;
}

// The art atlas, one 8×8 tile per entry: a solid square and the checker cell of the picture's field. Index 0 is
// see-through.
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

enum class Action : std::uint8_t {
    Up, Down, Left, Right, A, B, Select, Start, Canvas, Placement, Orientation, Window, Quit,
};

const char* placementName(PicturePlacement p) {
    switch (p.kind) {
        case PicturePlacement::Kind::Auto: return "AUTO";
        case PicturePlacement::Kind::Center: return "CENTER";
        case PicturePlacement::Kind::Top: return "TOP";
        case PicturePlacement::Kind::Exact: return "EXACT";
    }
    return "";
}

const char* orientationName(Orientations o) {
    switch (o) {
        case Orientations::Any: return "ANY";
        case Orientations::Landscape: return "LANDSCAPE";
        case Orientations::Portrait: return "PORTRAIT";
    }
    return "";
}

std::string describe(IntRect r) {
    return std::to_string(r.x) + "," + std::to_string(r.y) + " " + std::to_string(r.width) + "X" +
           std::to_string(r.height);
}

}  // namespace

int main() {
    const EngineConfig config{
        .identity     = {.organization = "Retro++", .application = "canvas"},
        .viewport     = kPicture,
        .enhancements = {.canvas = Canvas::Output, .picturePlacement = PicturePlacement::Auto},
    };
    EngineConfig::setActive(config);

    SteadyClock clock;
    RunLoop     loop{clock};
    SdlPlatform platform;
    Renderer    renderer{platform.device(), platform.sdlWindow()};

    // The Game Boy preset's controls, bound to the example's actions beside the keyboard's rows. On Android they are
    // shown while a finger is the active device; on the desktop on every device, so the mouse presses them.
    VirtualControlPreset gameBoy = presets::gameBoy({.up     = Action::Up,
                                                     .down   = Action::Down,
                                                     .left   = Action::Left,
                                                     .right  = Action::Right,
                                                     .a      = Action::A,
                                                     .b      = Action::B,
                                                     .select = Action::Select,
                                                     .start  = Action::Start});
#if !defined(__ANDROID__)
    gameBoy.layout.visibility = ControlVisibility::Always;
#endif
    ActionMap map{
        {Action::Canvas, {SDL_SCANCODE_C}},
        {Action::Placement, {SDL_SCANCODE_P}},
        {Action::Orientation, {SDL_SCANCODE_O}},
        {Action::Window, {SDL_SCANCODE_W}},
        {Action::Quit, {SDL_SCANCODE_ESCAPE}},
    };
    map.add(gameBoy.bindings);
    platform.actions(map);
    VirtualControls pad = std::move(gameBoy.layout);
    platform.virtualControls(pad);

    const std::vector<std::uint8_t> textPx = textAtlas();
    const AtlasId text = renderer.uploadAtlas(textPx.data(), kTile * kTextTiles, kTile, TransparentIndices::GameBoy).atlasId;
    const std::vector<std::uint8_t> artPx = artAtlas();
    const AtlasId art = renderer.uploadAtlas(artPx.data(), kTile * kArtTiles, kTile, TransparentIndices::GameBoy).atlasId;

    const std::array<Rgba8, 2> textColors{{{0, 0, 0}, {236, 238, 250}}};
    const std::array<Rgba8, 3> checkerColors{{{0, 0, 0}, {58, 92, 70}, {84, 128, 98}}};
    const std::array<Rgba8, 3> squareColors{{{0, 0, 0}, {255, 200, 80}, {120, 70, 20}}};
    const PaletteId textPal    = renderer.uploadPalette(std::span<const Rgba8>(textColors));
    const PaletteId checkerPal = renderer.uploadPalette(std::span<const Rgba8>(checkerColors));
    const PaletteId squarePal  = renderer.uploadPalette(std::span<const Rgba8>(squareColors));

#if !defined(__ANDROID__)
    bool tallWindow = false;
    platform.window().size({kWideWindow.width, kWideWindow.height});
#endif

    constexpr std::array<PicturePlacement, 4> kPlacements{PicturePlacement::Auto, PicturePlacement::Center,
                                                          PicturePlacement::Top, PicturePlacement::at(Vec2i{0, 0})};
    std::size_t placement = 0;
    IntRect     bounds{};
    int         squareX = kPicture.width / 2 - kTile / 2;
    int         squareY = kPicture.height / 2 - kTile / 2;
    constexpr std::array<Orientations, 3> kOrientations{Orientations::Any, Orientations::Landscape,
                                                        Orientations::Portrait};
    std::size_t orientation = 0;
    std::string lines[4];
    std::string printed;

    loop.simTick([&](const InputState& in) {
        if (in.justPressed(Action::Quit)) loop.exitRequest();
        if (in.justPressed(Action::Canvas) || in.justPressed(Action::Select)) {
            renderer.canvas(renderer.canvas() == Canvas::Output ? Canvas::Picture : Canvas::Output);
        }
        if (in.justPressed(Action::Placement) || in.justPressed(Action::Start)) {
            placement = (placement + 1) % kPlacements.size();
            renderer.picturePlacement(kPlacements[placement]);
        }
        if (in.justPressed(Action::Orientation)) {
            orientation = (orientation + 1) % kOrientations.size();
            platform.window().orientations(kOrientations[orientation]);
        }
#if !defined(__ANDROID__)
        if (in.justPressed(Action::Window)) {
            tallWindow             = !tallWindow;
            const PixelSize window = tallWindow ? kTallWindow : kWideWindow;
            platform.window().size({window.width, window.height});
        }
#endif

        pad.update(in, renderer);
        bounds = renderer.canvasBounds();

        const int step = in.isHeld(Action::A) ? 2 : 1;
        if (in.isHeld(Action::Left)) squareX -= step;
        if (in.isHeld(Action::Right)) squareX += step;
        if (in.isHeld(Action::Up)) squareY -= step;
        if (in.isHeld(Action::Down)) squareY += step;
        if (in.isHeld(Action::B)) {
            squareX = kPicture.width / 2 - kTile / 2;
            squareY = kPicture.height / 2 - kTile / 2;
        }
        squareX = std::clamp(squareX, 0, kPicture.width - kTile);
        squareY = std::clamp(squareY, 0, kPicture.height - kTile);

        lines[0] = "CANVAS " + describe(bounds);
        lines[1] = "PICTURE " + describe(outputRect());
        lines[2] = std::string("PLACEMENT ") + placementName(kPlacements[placement]);
        lines[3] = std::string("ORIENTATION ") + orientationName(platform.window().orientations());
        const std::string status = lines[0] + "  " + lines[1] + "  " + lines[2] + "  " + lines[3];
        if (status != printed) {
            printed = status;
            std::printf("%s\n", status.c_str());
        }
    });

    std::vector<TileCell> checkerCells;
    std::vector<TileCell> textCells;
    std::vector<Sprite>   sprites;
    FrameDrawState        frame;
    loop.renderLoop([&] {
        frame.layers.clear();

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

        // The square.
        sprites.assign(1, Sprite{.key = "square", .x = squareX, .y = squareY, .atlas = art, .tile = kArtSquare,
                                 .palette = squarePal});
        frame.layers.push_back(DrawLayer{.key = "actors", .z = 10, .size = kPicture.size(),
                                         .content = SpriteContent{.sprites = std::span<const Sprite>(sprites)}});

        // The four lines at the picture's top-left corner, 2 pixels in, as wide as the picture.
        const int textCols = 20;
        textCells.assign(static_cast<std::size_t>(textCols * 4),
                         TileCell{.atlas = text, .tile = kTextBlank, .palette = textPal});
        for (int row = 0; row < 4; ++row) {
            int col = 0;
            for (const char c : lines[static_cast<std::size_t>(row)]) {
                if (col >= textCols) break;
                textCells[static_cast<std::size_t>(row * textCols + col++)] =
                    TileCell{.atlas = text, .tile = static_cast<std::uint16_t>(textTile(c)), .palette = textPal};
            }
        }
        frame.layers.push_back(DrawLayer{.key     = "lines",
                                         .z       = 20,
                                         .size    = kPicture.size(),
                                         .scroll  = LayerScroll{-2, -2},
                                         .content = TileContent{.widthInTiles  = textCols,
                                                                .heightInTiles = 4,
                                                                .cells = std::span<const TileCell>(textCells),
                                                                .wrap  = TileWrap::Blank}});

        // The controls: one layer, drawn in the room beside the picture.
        pad.draw(frame, renderer);
        renderer.renderFrame(frame);
    });

    std::printf("Canvas: the picture placed in the window, the Game Boy controls in the room beside it. The D-pad "
                "steers the square, A doubles its speed, B centers it; SELECT or C switches the canvas, START or P the "
                "placement, O the orientation, W the window's shape; Escape quits.\n");
    WindowedHost{loop, platform}.run();
    return 0;
}
