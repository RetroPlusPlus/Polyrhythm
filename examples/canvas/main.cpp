// The canvas: the frame reaches the window's edges, and the room beside the picture is drawn and touched like the
// rest of it.
//
// The Game Boy Color picture — a checker field with a square in it — is placed in the window by the rule: centered
// when the window is wider than tall, at the top when it is taller than wide. With the canvas reaching the output
// (Canvas::Output) the whole window is drawn in the picture's pixels: a dim field fills it to the glass's edges, and
// in the room beside the picture sit a D-pad — a cross on a disc — and the two round buttons A and B, placed each
// tick from renderer.canvasBounds() — left and right of the picture in a wide window, below it in a tall one. Every
// finger and the mouse with its left button held hit-test them in the same pixels as the picture, negative left of
// or above it: a press on an arm of the cross steers the square that way, a press on the disc between two arms
// steers it both ways at once, A holds it at double speed, B puts it back in the middle, and an arm or a button
// brightens while it is held. Four lines at the canvas's top-left corner read the canvas's bounds, the picture's
// rect in output pixels, the placement and the orientation, and print to the console whenever they change.
//
// C switches the canvas between the output and the picture alone (Canvas::Picture): under the picture alone the
// room is bars, the controls are not drawn, and the cursor and a finger read the picture's nearest edge. P steps
// the placement through Auto, Center, Top and an exact origin at the output's corner. O steps the orientation through
// Any, Landscape and Portrait with window().orientations(): on Android the window is the screen, and under Any it
// turns as the device does, while Landscape or Portrait turns it to that kind and holds it; on the desktop the line
// reads the kind and the window keeps its shape. On the desktop the window opens wide, and W switches it between
// wide and tall.
//
//   D-pad / A / B    the controls (a finger, or the mouse with the left button)
//   C                the canvas: the output / the picture alone
//   P                the placement: Auto, Center, Top, at(0, 0)
//   O                the orientation: Any, Landscape, Portrait
//   W                the window: wide / tall (desktop)
//   Escape           quit

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <span>
#include <string>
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

// The art atlas, one 8×8 tile per entry: a solid square, the checker cell of the picture's field, and the solid tile
// of the dim field. Index 0 is see-through.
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

enum class Action : std::uint8_t { Canvas, Placement, Orientation, Window, Quit };

// The controls, placed each tick in canvas pixels.
enum class Control : std::uint8_t { Up, Down, Left, Right, A, B };
constexpr std::size_t kControls = 6;

// The D-pad: a cross of four arms, each kArm long and kArm wide, on a disc of radius kPadDisc; the cross spans
// 3 × kArm. The buttons: a disc of radius kButton each.
constexpr int kArm     = 16;
constexpr int kPadDisc = 26;
constexpr int kButton  = 13;

struct Layout {
    Vec2i pad{};  // the center of the cross
    Vec2i a{};
    Vec2i b{};
};

// The room beside the picture in `bounds`: left and right of it when the canvas is wider than tall, below it
// otherwise. A and B sit on a diagonal, A upper right.
Layout layoutIn(IntRect bounds) {
    const bool wide  = bounds.width > bounds.height;
    const int  right = bounds.x + bounds.width;
    const int  below = bounds.y + bounds.height;
    Vec2i      pad{};
    Vec2i      buttons{};
    if (wide) {
        pad     = Vec2i{bounds.x / 2, kPicture.height / 2 + 18};
        buttons = Vec2i{(kPicture.width + right) / 2, kPicture.height / 2 + 18};
    } else {
        pad     = Vec2i{kPicture.width / 4, (kPicture.height + below) / 2};
        buttons = Vec2i{kPicture.width * 3 / 4, (kPicture.height + below) / 2};
    }
    return Layout{.pad = pad, .a = Vec2i{buttons.x + 15, buttons.y - 9}, .b = Vec2i{buttons.x - 15, buttons.y + 9}};
}

// The controls a canvas position presses. On the D-pad, within the cross's span: an arm drives its direction, the
// disc between two arms drives both, the middle of the cross drives nothing. A button is its disc.
void press(const Layout& l, Vec2i at, std::array<bool, kControls>& held) {
    const int dx = at.x - l.pad.x;
    const int dy = at.y - l.pad.y;
    if (std::abs(dx) <= kArm * 3 / 2 && std::abs(dy) <= kArm * 3 / 2) {
        if (dx < -kArm / 2) held[static_cast<std::size_t>(Control::Left)] = true;
        if (dx > kArm / 2) held[static_cast<std::size_t>(Control::Right)] = true;
        if (dy < -kArm / 2) held[static_cast<std::size_t>(Control::Up)] = true;
        if (dy > kArm / 2) held[static_cast<std::size_t>(Control::Down)] = true;
    }
    const auto on = [&](Vec2i c) {
        const int bx = at.x - c.x;
        const int by = at.y - c.y;
        return bx * bx + by * by <= kButton * kButton;
    };
    if (on(l.a)) held[static_cast<std::size_t>(Control::A)] = true;
    if (on(l.b)) held[static_cast<std::size_t>(Control::B)] = true;
}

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

    platform.actions(ActionMap{
        {Action::Canvas, {SDL_SCANCODE_C}},
        {Action::Placement, {SDL_SCANCODE_P}},
        {Action::Orientation, {SDL_SCANCODE_O}},
        {Action::Window, {SDL_SCANCODE_W}},
        {Action::Quit, {SDL_SCANCODE_ESCAPE}},
    });

    const std::vector<std::uint8_t> textPx = textAtlas();
    const AtlasId text = renderer.uploadAtlas(textPx.data(), kTile * kTextTiles, kTile, TransparentIndices::GameBoy).atlasId;
    const std::vector<std::uint8_t> artPx = artAtlas();
    const AtlasId art = renderer.uploadAtlas(artPx.data(), kTile * kArtTiles, kTile, TransparentIndices::GameBoy).atlasId;

    const std::array<Rgba8, 2> textColors{{{0, 0, 0}, {236, 238, 250}}};
    const std::array<Rgba8, 3> checkerColors{{{0, 0, 0}, {58, 92, 70}, {84, 128, 98}}};
    const std::array<Rgba8, 2> roomColors{{{0, 0, 0}, {26, 28, 44}}};
    const std::array<Rgba8, 3> squareColors{{{0, 0, 0}, {255, 200, 80}, {120, 70, 20}}};
    const PaletteId textPal    = renderer.uploadPalette(std::span<const Rgba8>(textColors));
    const PaletteId checkerPal = renderer.uploadPalette(std::span<const Rgba8>(checkerColors));
    const PaletteId roomPal    = renderer.uploadPalette(std::span<const Rgba8>(roomColors));
    const PaletteId squarePal  = renderer.uploadPalette(std::span<const Rgba8>(squareColors));

    // The controls' colors: the pad's disc, an arm of the cross at rest and held, the arrow cut into each arm, a
    // button at rest and held.
    constexpr Rgba8 kDisc{44, 46, 66};
    constexpr Rgba8 kArmRest{110, 120, 160};
    constexpr Rgba8 kArmHeld{240, 244, 255};
    constexpr Rgba8 kArrow{26, 28, 44};
    constexpr Rgba8 kButtonRest{150, 50, 60};
    constexpr Rgba8 kButtonHeld{250, 120, 120};

#if !defined(__ANDROID__)
    bool tallWindow = false;
    platform.window().size({kWideWindow.width, kWideWindow.height});
#endif

    constexpr std::array<PicturePlacement, 4> kPlacements{PicturePlacement::Auto, PicturePlacement::Center,
                                                          PicturePlacement::Top, PicturePlacement::at(Vec2i{0, 0})};
    std::size_t placement = 0;
    Layout      layout    = layoutIn(IntRect{0, 0, kPicture.width, kPicture.height});
    IntRect     bounds{};
    std::array<bool, kControls> held{};
    int         squareX = kPicture.width / 2 - kTile / 2;
    int         squareY = kPicture.height / 2 - kTile / 2;
    constexpr std::array<Orientations, 3> kOrientations{Orientations::Any, Orientations::Landscape,
                                                        Orientations::Portrait};
    std::size_t orientation = 0;
    std::string lines[4];
    std::string printed;

    loop.simTick([&](const InputState& in) {
        if (in.justPressed(Action::Quit)) loop.exitRequest();
        if (in.justPressed(Action::Canvas)) {
            renderer.canvas(renderer.canvas() == Canvas::Output ? Canvas::Picture : Canvas::Output);
        }
        if (in.justPressed(Action::Placement)) {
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

        // The room follows the canvas while it reaches the output; under the picture alone the controls stay where
        // the room was, outside the picture, and are not drawn.
        bounds = renderer.canvasBounds();
        if (renderer.canvas() == Canvas::Output) layout = layoutIn(bounds);

        held.fill(false);
        for (const Touch& t : in.touches()) {
            if (!t.ended && !t.canceled) press(layout, t.pos, held);
        }
        if (in.mouseHeld(MouseButton::Left)) press(layout, in.cursor(), held);

        const int step = held[static_cast<std::size_t>(Control::A)] ? 2 : 1;
        if (held[static_cast<std::size_t>(Control::Left)]) squareX -= step;
        if (held[static_cast<std::size_t>(Control::Right)]) squareX += step;
        if (held[static_cast<std::size_t>(Control::Up)]) squareY -= step;
        if (held[static_cast<std::size_t>(Control::Down)]) squareY += step;
        if (held[static_cast<std::size_t>(Control::B)]) {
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

    std::vector<TileCell> roomCells;
    std::vector<TileCell> checkerCells;
    std::vector<TileCell> textCells;
    std::vector<Sprite>   sprites;
    FrameDrawState        frame;
    loop.renderLoop([&] {
        frame.layers.clear();
        frame.regions.clear();

        // The dim field: one solid tile repeating over every pixel of the canvas.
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

        // The square, and the letter under each button.
        sprites.clear();
        sprites.push_back(Sprite{.key = "square", .x = squareX, .y = squareY, .atlas = art, .tile = kArtSquare,
                                 .palette = squarePal});
        const auto letter = [&](const char* key, Vec2i button, char c) {
            sprites.push_back(Sprite{.key     = key,
                                     .x       = button.x - kTile / 2,
                                     .y       = button.y + kButton + 2,
                                     .atlas   = text,
                                     .tile    = static_cast<std::uint16_t>(textTile(c)),
                                     .palette = textPal});
        };
        letter("letter-a", layout.a, 'A');
        letter("letter-b", layout.b, 'B');
        frame.layers.push_back(DrawLayer{.key = "actors", .z = 10, .size = kPicture.size(),
                                         .content = SpriteContent{.sprites = std::span<const Sprite>(sprites)}});

        // The controls, each a filled shape over the room, in the order they stack: the pad's disc, the cross
        // (its middle and four arms, an arm brighter while held), the arrow cut into each arm, and the two buttons.
        const auto fill = [&](const char* key, ShapePoints shape, Rgba8 color) {
            frame.regions.push_back(
                Region{.key     = key,
                       .shape   = std::move(shape),
                       .effects = {ScreenSpaceEffect{.kind = ScreenSpaceEffectKind::ColorFill, .fill = color}}});
        };
        const auto pt = [](int x, int y) { return Point{static_cast<float>(x), static_cast<float>(y)}; };
        const auto armColor = [&](Control c) { return held[static_cast<std::size_t>(c)] ? kArmHeld : kArmRest; };
        const Vec2i p = layout.pad;
        const int   h = kArm / 2;
        fill("pad-disc", ShapePoints::circle(pt(p.x, p.y), static_cast<float>(kPadDisc)), kDisc);
        fill("pad-middle", ShapePoints::rectangle(pt(p.x - h, p.y - h), kArm, kArm), kArmRest);
        fill("pad-up", ShapePoints::rectangle(pt(p.x - h, p.y - h - kArm), kArm, kArm), armColor(Control::Up));
        fill("pad-down", ShapePoints::rectangle(pt(p.x - h, p.y + h), kArm, kArm), armColor(Control::Down));
        fill("pad-left", ShapePoints::rectangle(pt(p.x - h - kArm, p.y - h), kArm, kArm), armColor(Control::Left));
        fill("pad-right", ShapePoints::rectangle(pt(p.x + h, p.y - h), kArm, kArm), armColor(Control::Right));
        // Each arrow points along its arm: its tip 4 pixels in from the arm's end, its base 5 pixels either side of
        // the arm's axis, 6 pixels back from the tip.
        fill("arrow-up", ShapePoints::triangle(pt(p.x, p.y - h - kArm + 4), pt(p.x - 5, p.y - h - kArm + 10),
                                               pt(p.x + 5, p.y - h - kArm + 10)), kArrow);
        fill("arrow-down", ShapePoints::triangle(pt(p.x, p.y + h + kArm - 4), pt(p.x + 5, p.y + h + kArm - 10),
                                                 pt(p.x - 5, p.y + h + kArm - 10)), kArrow);
        fill("arrow-left", ShapePoints::triangle(pt(p.x - h - kArm + 4, p.y), pt(p.x - h - kArm + 10, p.y + 5),
                                                 pt(p.x - h - kArm + 10, p.y - 5)), kArrow);
        fill("arrow-right", ShapePoints::triangle(pt(p.x + h + kArm - 4, p.y), pt(p.x + h + kArm - 10, p.y - 5),
                                                  pt(p.x + h + kArm - 10, p.y + 5)), kArrow);
        fill("button-a", ShapePoints::circle(pt(layout.a.x, layout.a.y), static_cast<float>(kButton)),
             held[static_cast<std::size_t>(Control::A)] ? kButtonHeld : kButtonRest);
        fill("button-b", ShapePoints::circle(pt(layout.b.x, layout.b.y), static_cast<float>(kButton)),
             held[static_cast<std::size_t>(Control::B)] ? kButtonHeld : kButtonRest);

        // The four lines at the canvas's top-left corner: tile (0, 0) of the text map lands on the corner when the
        // layer scrolls by the corner's negative.
        const int textCols = 24;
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
                                         .scroll  = LayerScroll{-bounds.x - 2, -bounds.y - 2},
                                         .content = TileContent{.widthInTiles  = textCols,
                                                                .heightInTiles = 4,
                                                                .cells = std::span<const TileCell>(textCells),
                                                                .wrap  = TileWrap::Blank}});

        renderer.renderFrame(frame);
    });

    std::printf("Canvas: the room beside the picture is drawn and touched like the picture. The D-pad steers the "
                "square, A doubles its speed, B centers it; C switches the canvas, P the placement, O the "
                "orientation, W the window's shape; Escape quits.\n");
    WindowedHost{loop, platform}.run();
    return 0;
}
