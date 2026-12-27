// Every finger on the screen, and the touch gestures bound as actions.
//
// The Game Boy Color's 160×144 picture on a dark field. Every finger in InputState::touches() draws a filled disc
// at its position, its radius from its pressure (4 to 10 pixels), white on the tick it comes down, and its place
// in the list as a digit beside it. A finger that lifts leaves a ring that fades over 30 ticks — red when the
// system canceled the touch. Two rows of labeled tiles along the top edge stand for the gestures the map binds,
// each lit for 20 ticks when its gesture fires and for as long as a level holds: TAP, DBL (a double tap), 2TAP (a
// two-finger tap), LONG (a long press), HOLD, the four swipes, PIN- and PIN+ (lit while a pinch holds closed or
// spread past its threshold). A drag moves a small square from the center by Gesture::Drag's vector, and a ring
// around the center follows Gesture::Pinch's value as the fingers move — smaller as they close, larger as they
// spread, back to its size with one finger or none. Every gesture and every finger coming down, lifting or
// canceled prints one line to stdout, with the finger's id and position.
//
// The first finger on the screen is the pointer: the picture draws the cursor's crosshair, which follows the
// first finger on a touchscreen and the mouse on a desktop. A mouse is never a finger, so with a mouse alone the
// picture shows the crosshair and nothing else.
//
//   a finger        a disc while it is down, a ring when it lifts
//   a gesture       its tile lights
//   Escape          quit

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <SDL3/SDL.h>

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
constexpr int                kAdvance = 6;   // a 5-pixel glyph and a pixel of space
constexpr int                kLit     = 20;  // ticks a gesture's tile stays lit
constexpr int                kFade    = 30;  // ticks a lifted finger's ring takes to fade
constexpr ViewportResolution kPicture = ViewportResolution::GameBoyColor;  // 160×144

// ── A 5×7 font, one byte per row, the low five bits the columns (bit 4 = left): the characters the labels use;
//    '^', 'v', '<' and '>' draw as arrows ──
using Glyph = std::array<std::uint8_t, 7>;

struct Character {
    char  c;
    Glyph glyph;
};

constexpr std::array<Character, 31> kFont{{
    {'A', {0b01110, 0b10001, 0b10001, 0b11111, 0b10001, 0b10001, 0b10001}},
    {'B', {0b11110, 0b10001, 0b10001, 0b11110, 0b10001, 0b10001, 0b11110}},
    {'D', {0b11110, 0b10001, 0b10001, 0b10001, 0b10001, 0b10001, 0b11110}},
    {'G', {0b01110, 0b10001, 0b10000, 0b10111, 0b10001, 0b10001, 0b01111}},
    {'H', {0b10001, 0b10001, 0b10001, 0b11111, 0b10001, 0b10001, 0b10001}},
    {'I', {0b01110, 0b00100, 0b00100, 0b00100, 0b00100, 0b00100, 0b01110}},
    {'L', {0b10000, 0b10000, 0b10000, 0b10000, 0b10000, 0b10000, 0b11111}},
    {'N', {0b10001, 0b10001, 0b11001, 0b10101, 0b10011, 0b10001, 0b10001}},
    {'O', {0b01110, 0b10001, 0b10001, 0b10001, 0b10001, 0b10001, 0b01110}},
    {'P', {0b11110, 0b10001, 0b10001, 0b11110, 0b10000, 0b10000, 0b10000}},
    {'S', {0b01111, 0b10000, 0b10000, 0b01110, 0b00001, 0b00001, 0b11110}},
    {'T', {0b11111, 0b00100, 0b00100, 0b00100, 0b00100, 0b00100, 0b00100}},
    {'W', {0b10001, 0b10001, 0b10001, 0b10101, 0b10101, 0b10101, 0b01010}},
    {'-', {0b00000, 0b00000, 0b00000, 0b11111, 0b00000, 0b00000, 0b00000}},
    {'+', {0b00000, 0b00100, 0b00100, 0b11111, 0b00100, 0b00100, 0b00000}},
    {'^', {0b00100, 0b01110, 0b10101, 0b00100, 0b00100, 0b00100, 0b00100}},
    {'v', {0b00100, 0b00100, 0b00100, 0b00100, 0b10101, 0b01110, 0b00100}},
    {'<', {0b00000, 0b00100, 0b01000, 0b11111, 0b01000, 0b00100, 0b00000}},
    {'>', {0b00000, 0b00100, 0b00010, 0b11111, 0b00010, 0b00100, 0b00000}},
    {'0', {0b01110, 0b10001, 0b10011, 0b10101, 0b11001, 0b10001, 0b01110}},
    {'1', {0b00100, 0b01100, 0b00100, 0b00100, 0b00100, 0b00100, 0b01110}},
    {'2', {0b01110, 0b10001, 0b00001, 0b00010, 0b00100, 0b01000, 0b11111}},
    {'3', {0b11111, 0b00010, 0b00100, 0b00010, 0b00001, 0b10001, 0b01110}},
    {'4', {0b00010, 0b00110, 0b01010, 0b10010, 0b11111, 0b00010, 0b00010}},
    {'5', {0b11111, 0b10000, 0b11110, 0b00001, 0b00001, 0b10001, 0b01110}},
    {'6', {0b00110, 0b01000, 0b10000, 0b11110, 0b10001, 0b10001, 0b01110}},
    {'7', {0b11111, 0b00001, 0b00010, 0b00100, 0b01000, 0b01000, 0b01000}},
    {'8', {0b01110, 0b10001, 0b10001, 0b01110, 0b10001, 0b10001, 0b01110}},
    {'9', {0b01110, 0b10001, 0b10001, 0b01111, 0b00001, 0b00010, 0b01100}},
    {'#', {0b11111, 0b11111, 0b11111, 0b11111, 0b11111, 0b11111, 0b11111}},  // a tile's solid fill
    {' ', {0b00000, 0b00000, 0b00000, 0b00000, 0b00000, 0b00000, 0b00000}},
}};

// The glyph sheet, one 8×8 tile per character of kFont in its order: index 1 lit, index 0 see-through. The
// solid fill covers the whole 8×8 tile.
std::vector<std::uint8_t> glyphSheet() {
    const int                 width = kTile * static_cast<int>(kFont.size());
    std::vector<std::uint8_t> sheet(static_cast<std::size_t>(width) * kTile, 0);
    for (std::size_t tile = 0; tile < kFont.size(); ++tile) {
        const bool solid = kFont[tile].c == '#';
        for (int row = 0; row < kTile; ++row) {
            for (int col = 0; col < kTile; ++col) {
                const bool lit = solid || (row < 7 && col < 5 &&
                                           ((kFont[tile].glyph[static_cast<std::size_t>(row)] >> (4 - col)) & 1) != 0);
                if (!lit) continue;
                sheet[static_cast<std::size_t>(row) * static_cast<std::size_t>(width) + tile * kTile +
                      static_cast<std::size_t>(col)] = 1;
            }
        }
    }
    return sheet;
}

int glyphTile(char c) {
    for (std::size_t tile = 0; tile < kFont.size(); ++tile) {
        if (kFont[tile].c == c) return static_cast<int>(tile);
    }
    return -1;
}

enum class Action : std::uint8_t {
    Tap, DoubleTap, TwoFingerTap, LongPress, Hold,
    SwipeUp, SwipeDown, SwipeLeft, SwipeRight, PinchIn, PinchOut,
    Drag, Pinch, Quit,
};

// One tile along the top edge: its label, the gesture's name for stdout, and the action its gesture drives.
struct GestureTile {
    std::string_view label;
    std::string_view name;
    Action           action;
    Gesture          gesture;
};

constexpr std::array<GestureTile, 11> kTiles{{
    {"TAP", "Tap", Action::Tap, Gesture::Tap},
    {"DBL", "DoubleTap", Action::DoubleTap, Gesture::DoubleTap},
    {"2TAP", "TwoFingerTap", Action::TwoFingerTap, Gesture::TwoFingerTap},
    {"LONG", "LongPress", Action::LongPress, Gesture::LongPress},
    {"HOLD", "Hold", Action::Hold, Gesture::Hold},
    {"SW^", "SwipeUp", Action::SwipeUp, Gesture::SwipeUp},
    {"SWv", "SwipeDown", Action::SwipeDown, Gesture::SwipeDown},
    {"SW<", "SwipeLeft", Action::SwipeLeft, Gesture::SwipeLeft},
    {"SW>", "SwipeRight", Action::SwipeRight, Gesture::SwipeRight},
    {"PIN-", "PinchIn", Action::PinchIn, Gesture::PinchIn},
    {"PIN+", "PinchOut", Action::PinchOut, Gesture::PinchOut},
}};
constexpr std::size_t kFirstRow = 5;  // TAP … HOLD on the first row, the swipes and pinches on the second

// A finger that lifted, and the ticks its ring has left.
struct Ring {
    Vec2i pos{};
    bool  canceled = false;
    int   left     = kFade;
};

[[nodiscard]] ScreenSpaceEffect solidFill(Rgba8 color) {
    return ScreenSpaceEffect{.kind = ScreenSpaceEffectKind::ColorFill, .fill = color};
}

}  // namespace

int main() {
    const EngineConfig config{
        .identity     = {.organization = "Retro++", .application = "touch"},
        .viewport     = kPicture,
        .enhancements = {.windowScale = 4},
    };
    EngineConfig::setActive(config);

    SteadyClock clock;
    RunLoop     loop{clock};
    SdlPlatform platform;
    Renderer    renderer{platform.device(), platform.sdlWindow()};

    ActionMap map;
    for (const GestureTile& tile : kTiles) map.bind(tile.action, tile.gesture);
    map.bind(Action::Drag, Gesture::Drag);
    map.bind(Action::Pinch, Gesture::Pinch);
    map.bind(Action::Quit, SDL_SCANCODE_ESCAPE);
    platform.actions(map);

    // The field: one solid tile in a dark blue.
    const std::array<std::uint8_t, kTile * kTile> solidPx = [] {
        std::array<std::uint8_t, kTile * kTile> px{};
        px.fill(1);
        return px;
    }();
    const AtlasId              solid = renderer.uploadAtlas(solidPx.data(), kTile, kTile).atlasId;
    const std::array<Rgba8, 2> fieldInk{{{0, 0, 0}, {16, 20, 40}}};
    const PaletteId            fieldPal = renderer.uploadPalette(std::span<const Rgba8>(fieldInk));
    constexpr int              kCols    = kPicture.width / kTile;   // 20
    constexpr int              kRows    = kPicture.height / kTile;  // 18
    const std::vector<TileCell> cells(static_cast<std::size_t>(kCols) * kRows,
                                      TileCell{.atlas = solid, .tile = 0, .palette = fieldPal});

    const std::vector<std::uint8_t> glyphPx = glyphSheet();
    const AtlasId glyphs =
        renderer.uploadAtlas(glyphPx.data(), kTile * static_cast<int>(kFont.size()), kTile, TransparentIndices::GameBoy)
            .atlasId;
    const std::array<Rgba8, 2> whiteInk{{{0, 0, 0}, {240, 244, 255}}};
    const std::array<Rgba8, 2> dimInk{{{0, 0, 0}, {44, 50, 78}}};
    const std::array<Rgba8, 2> litInk{{{0, 0, 0}, {230, 120, 20}}};
    const PaletteId            whitePal = renderer.uploadPalette(std::span<const Rgba8>(whiteInk));
    const PaletteId            dimPal   = renderer.uploadPalette(std::span<const Rgba8>(dimInk));
    const PaletteId            litPal   = renderer.uploadPalette(std::span<const Rgba8>(litInk));

    // The state the tick writes and the frame reads.
    std::array<int, kTiles.size()> lit{};
    std::vector<Touch>             fingers;
    std::vector<Ring>              rings;
    Vec2                           drag{};
    float                          pinch = 0.0f;
    Vec2i                          cursor{};
    bool                           cursorOn = false;

    loop.simTick([&](const InputState& in) {
        if (in.justPressed(Action::Quit)) loop.exitRequest();

        for (std::size_t i = 0; i < kTiles.size(); ++i) {
            lit[i] = std::max(lit[i] - 1, 0);
            if (in.justPressed(kTiles[i].action)) {
                std::printf("gesture %.*s\n", static_cast<int>(kTiles[i].name.size()), kTiles[i].name.data());
            }
            if (in.justPressed(kTiles[i].action) || in.isHeld(kTiles[i].action)) lit[i] = kLit;
        }

        for (Ring& ring : rings) --ring.left;
        std::erase_if(rings, [](const Ring& ring) { return ring.left <= 0; });
        fingers.clear();
        for (const Touch& t : in.touches()) {
            const unsigned long long id = t.id;
            if (t.began) std::printf("finger %llu down at %d,%d\n", id, t.pos.x, t.pos.y);
            if (t.ended) {
                std::printf("finger %llu %s at %d,%d\n", id, t.canceled ? "canceled" : "up", t.pos.x, t.pos.y);
                rings.push_back(Ring{.pos = t.pos, .canceled = t.canceled});
            }
            fingers.push_back(t);
        }
        std::fflush(stdout);

        drag     = in.vector(Action::Drag);
        pinch    = in.axis(Action::Pinch);
        cursor   = in.cursor();
        cursorOn = in.cursorOnScreen();
    });

    FrameDrawState      frame;
    std::vector<Sprite> sprites;
    loop.renderLoop([&] {
        sprites.clear();
        const auto text = [&](std::string_view key, std::string_view s, int x, int y, PaletteId palette, int z) {
            for (std::size_t c = 0; c < s.size(); ++c) {
                const int tile = glyphTile(s[c]);
                if (tile < 0) continue;
                sprites.push_back(Sprite{.key     = ObjectKey{std::string{key} + "-" + std::to_string(c)},
                                         .x       = x + static_cast<int>(c) * kAdvance,
                                         .y       = y,
                                         .z       = z,
                                         .atlas   = glyphs,
                                         .tile    = static_cast<std::uint16_t>(tile),
                                         .palette = palette});
            }
        };

        // The gesture tiles: a solid fill three glyphs wide, dim or lit, and the label over it.
        for (std::size_t i = 0; i < kTiles.size(); ++i) {
            const bool        second = i >= kFirstRow;
            const int         column = static_cast<int>(second ? i - kFirstRow : i);
            const int         x      = 2 + column * 26;
            const int         y      = second ? 12 : 2;
            const std::string key    = "tile" + std::to_string(i);
            for (int f = 0; f < 3; ++f) {
                sprites.push_back(Sprite{.key     = ObjectKey{key + "-fill" + std::to_string(f)},
                                         .x       = x + f * kTile,
                                         .y       = y,
                                         .atlas   = glyphs,
                                         .tile    = static_cast<std::uint16_t>(glyphTile('#')),
                                         .palette = lit[i] > 0 ? litPal : dimPal});
            }
            text(key + "-label", kTiles[i].label, x + 1, y, whitePal, 1);
        }

        // Each finger's place in the list, beside its disc.
        for (std::size_t i = 0; i < fingers.size(); ++i) {
            text("finger" + std::to_string(i), std::to_string(i + 1), fingers[i].pos.x + 12, fingers[i].pos.y - 4,
                 whitePal, 1);
        }

        frame.layers.clear();
        DrawLayer field{.key = "field"};
        field.z       = 0;
        field.size    = kPicture.size();
        field.content = TileContent{.widthInTiles  = kCols,
                                    .heightInTiles = kRows,
                                    .cells         = std::span<const TileCell>(cells)};
        frame.layers.push_back(field);
        DrawLayer lettering{.key = "lettering"};
        lettering.z       = 10;
        lettering.size    = kPicture.size();
        lettering.content = SpriteContent{.sprites = std::span<const Sprite>(sprites)};
        frame.layers.push_back(lettering);

        frame.regions.clear();
        // The fingers: a disc each, white on the tick it came down.
        constexpr std::array<Rgba8, 4> kColors{{{80, 200, 255}, {120, 230, 120}, {255, 210, 80}, {220, 130, 255}}};
        for (std::size_t i = 0; i < fingers.size(); ++i) {
            const Touch& f      = fingers[i];
            const float  radius = 4.0f + 6.0f * std::clamp(f.pressure, 0.0f, 1.0f);
            frame.regions.push_back(Region{
                .key     = ObjectKey{"disc" + std::to_string(i)},
                .shape   = ShapePoints::circle(Point{static_cast<float>(f.pos.x), static_cast<float>(f.pos.y)}, radius),
                .effects = {solidFill(f.began ? Rgba8{255, 255, 255} : kColors[i % kColors.size()])}});
        }
        // The lifted fingers' rings, fading.
        for (std::size_t i = 0; i < rings.size(); ++i) {
            ShapePoints ring = ShapePoints::circle(
                Point{static_cast<float>(rings[i].pos.x), static_cast<float>(rings[i].pos.y)}, 9.0f);
            ring.strokeWidth = 1.5f;
            frame.regions.push_back(Region{
                .key     = ObjectKey{"ring" + std::to_string(i)},
                .shape   = ring,
                .effects = {solidFill(rings[i].canceled ? Rgba8{255, 60, 60} : Rgba8{200, 210, 230})},
                .alpha   = static_cast<float>(rings[i].left) / static_cast<float>(kFade)});
        }
        // The drag marker, from the center by the drag's vector, and the pinch ring around the center.
        const Point center{kPicture.width / 2.0f, kPicture.height / 2.0f + 8.0f};
        ShapePoints pinchRing = ShapePoints::circle(center, 16.0f + 12.0f * pinch);
        pinchRing.strokeWidth = 1.5f;
        frame.regions.push_back(Region{.key     = "pinch",
                                       .shape   = pinchRing,
                                       .effects = {solidFill(Rgba8{255, 200, 90})}});
        frame.regions.push_back(Region{
            .key     = "drag",
            .shape   = ShapePoints::rectangle(Point{center.x + drag.x * 48.0f - 3.0f, center.y + drag.y * 48.0f - 3.0f},
                                              6, 6),
            .effects = {solidFill(Rgba8{255, 120, 60})}});
        // The cursor's crosshair.
        if (cursorOn) {
            const float cx = static_cast<float>(cursor.x);
            const float cy = static_cast<float>(cursor.y);
            frame.regions.push_back(Region{.key     = "crossH",
                                           .shape   = ShapePoints::rectangle(Point{cx - 5.0f, cy}, 11, 1),
                                           .effects = {solidFill(Rgba8{120, 255, 120})}});
            frame.regions.push_back(Region{.key     = "crossV",
                                           .shape   = ShapePoints::rectangle(Point{cx, cy - 5.0f}, 1, 11),
                                           .effects = {solidFill(Rgba8{120, 255, 120})}});
        }

        renderer.renderFrame(frame);
    });

    std::printf("Touch: a disc per finger, numbered, a fading ring where one lifts; a tile per gesture along the top "
                "edge, lit when it fires or while it holds; a square the drag moves; a ring at the center the pinch "
                "shrinks and grows; the cursor's crosshair, which the first finger drives. Escape quits.\n");
    WindowedHost{loop, platform}.run();
    return 0;
}
