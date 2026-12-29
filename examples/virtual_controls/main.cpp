// The virtual controls: the engine's on-screen buttons, D-pad and stick, placed by preset and bound in the map like
// any input.
//
// A hero square sits in a dark field in the picture. The controls are handed to the platform and drawn by the engine
// in the canvas, in the room beside the picture when the canvas is wider than tall and below it when it is taller
// than wide. The D-pad moves the hero, or the stick does at its deflection, so a knob pushed halfway moves it at half
// speed; A doubles its speed, B puts it back in the middle, and X, Y, L, R, START and SELECT each light their name
// along the picture's top edge while held. Each control drives the example's actions through the rows its preset
// binds, merged into the map beside the keyboard's. A MODE button — the example's own control beside the preset's,
// with a row of its own — steps the preset: the Game Boy's on the Game Boy Color picture, the SNES pad's on the SNES picture, and a stick with two
// buttons on the Game Boy Color picture. Two lines at the picture's top-left corner read the preset, the controls'
// scale, the canvas's bounds and whether the controls are shown, and print to the console whenever they change.
//
// On Android the controls are shown while a finger is the active device, and the screen's rotation rearranges them.
// On the desktop they are shown on every device and the mouse with its left button presses them.
//
//   the controls     a finger, or the mouse with the left button (desktop)
//   + / -            scale every control by 0.1, from 0.5 to 2.0
//   W                the window: wide / tall (desktop)
//   C                the canvas: the output / the picture alone
//   V                the visibility: while touch, always, never
//   Escape           quit

#include <algorithm>
#include <array>
#include <cmath>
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
#include "retropp/palette.h"
#include "retropp/renderer.h"
#include "retropp/run_loop.h"
#include "retropp/sdl_platform.h"
#include "retropp/viewport.h"
#include "retropp/virtual_controls.h"
#include "retropp/windowed_host.h"

namespace {

using namespace retropp;

constexpr int kTile = 8;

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
constexpr Glyph kPeriod{0b00000, 0b00000, 0b00000, 0b00000, 0b00000, 0b01100, 0b01100};

// The text atlas, one 8×8 tile per entry: blank, A–Z, 0–9, minus, comma, period. Index 0 is see-through.
constexpr int kTextBlank   = 0;
constexpr int kTextLetterA = 1;
constexpr int kTextDigit0  = kTextLetterA + 26;
constexpr int kTextMinus   = kTextDigit0 + 10;
constexpr int kTextComma   = kTextMinus + 1;
constexpr int kTextPeriod  = kTextComma + 1;
constexpr int kTextTiles   = kTextPeriod + 1;

int textTile(char c) {
    if (c >= 'A' && c <= 'Z') return kTextLetterA + (c - 'A');
    if (c >= '0' && c <= '9') return kTextDigit0 + (c - '0');
    if (c == '-') return kTextMinus;
    if (c == ',') return kTextComma;
    if (c == '.') return kTextPeriod;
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
    stamp(kTextPeriod, kPeriod);
    return atlas;
}

// The art atlas, one 8×8 tile per entry: the hero, a solid tile. Index 0 is see-through.
constexpr int kArtHero  = 0;
constexpr int kArtSolid = 1;
constexpr int kArtTiles = 2;

std::vector<std::uint8_t> artAtlas() {
    const int                 width = kTile * kArtTiles;
    std::vector<std::uint8_t> atlas(static_cast<std::size_t>(width) * kTile, 0);
    for (int y = 0; y < kTile; ++y) {
        for (int x = 0; x < kTile; ++x) {
            const bool edge = x == 0 || y == 0 || x == 7 || y == 7;
            atlas[static_cast<std::size_t>(y * width + kArtHero * kTile + x)]  = edge ? 2 : 1;
            atlas[static_cast<std::size_t>(y * width + kArtSolid * kTile + x)] = 1;
        }
    }
    return atlas;
}

enum class Action : std::uint8_t {
    Up, Down, Left, Right, A, B, X, Y, L, R, Start, Select, Move, Mode,
    Bigger, Smaller, Window, Canvas, Visibility, Quit,
};

enum class Preset : std::uint8_t { GameBoy, Snes, Stick };

const char* presetName(Preset p) {
    switch (p) {
        case Preset::GameBoy: return "GAMEBOY";
        case Preset::Snes: return "SNES";
        case Preset::Stick: return "STICK";
    }
    return "";
}

// The preset's controls and their rows for the example's actions, the MODE button and its row beside them, every
// control at `scale`.
VirtualControlPreset controlsFor(Preset preset, float scale, ControlVisibility visibility) {
    VirtualControlPreset pad;
    switch (preset) {
        case Preset::GameBoy:
            pad = presets::gameBoy({.up     = Action::Up,
                                    .down   = Action::Down,
                                    .left   = Action::Left,
                                    .right  = Action::Right,
                                    .a      = Action::A,
                                    .b      = Action::B,
                                    .select = Action::Select,
                                    .start  = Action::Start});
            break;
        case Preset::Snes:
            pad = presets::snes({.b      = Action::B,
                                 .y      = Action::Y,
                                 .select = Action::Select,
                                 .start  = Action::Start,
                                 .up     = Action::Up,
                                 .down   = Action::Down,
                                 .left   = Action::Left,
                                 .right  = Action::Right,
                                 .a      = Action::A,
                                 .x      = Action::X,
                                 .l      = Action::L,
                                 .r      = Action::R});
            break;
        case Preset::Stick:
            pad = presets::stick({.move = Action::Move, .a = Action::A, .b = Action::B});
            break;
    }
    pad.layout.controls.push_back(VirtualButton{.key       = "mode",
                                                .shape     = Pill{36, 12},
                                                .label     = "MODE",
                                                .landscape = {.anchor = ControlAnchor::TopRight, .offset = {-24, 32}},
                                                .portrait  = {.anchor = ControlAnchor::Bottom, .to = AnchorTo::Picture,
                                                              .offset = {0, 14}}});
    pad.bindings.bind(Action::Mode, VirtualControl{"mode"});
    for (AnyVirtualControl& control : pad.layout.controls) {
        std::visit(
            [&](auto& c) {
                c.landscape.scale = scale;
                c.portrait.scale  = scale;
            },
            control);
    }
    pad.layout.visibility = visibility;
    return pad;
}

const char* visibilityName(ControlVisibility v) {
    switch (v) {
        case ControlVisibility::WhileTouch: return "WHILE TOUCH";
        case ControlVisibility::Always: return "ALWAYS";
        case ControlVisibility::Never: return "NEVER";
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
        .identity     = {.organization = "Retro++", .application = "virtual_controls"},
        .viewport     = ViewportResolution::GameBoyColor,
        .enhancements = {.canvas = Canvas::Output, .picturePlacement = PicturePlacement::Auto},
    };
    EngineConfig::setActive(config);

    SteadyClock clock;
    RunLoop     loop{clock};
    SdlPlatform platform;
    Renderer    renderer{platform.device(), platform.sdlWindow()};

    // The keyboard's rows; the controls' rows are merged in beside them for each preset.
    const ActionMap keys{
        {Action::Bigger, {SDL_SCANCODE_EQUALS, SDL_SCANCODE_KP_PLUS}},
        {Action::Smaller, {SDL_SCANCODE_MINUS, SDL_SCANCODE_KP_MINUS}},
        {Action::Window, {SDL_SCANCODE_W}},
        {Action::Canvas, {SDL_SCANCODE_C}},
        {Action::Visibility, {SDL_SCANCODE_V}},
        {Action::Quit, {SDL_SCANCODE_ESCAPE}},
    };

    const std::vector<std::uint8_t> textPx = textAtlas();
    const AtlasId text = renderer.uploadAtlas(textPx.data(), kTile * kTextTiles, kTile, TransparentIndices::GameBoy).atlasId;
    const std::vector<std::uint8_t> artPx = artAtlas();
    const AtlasId art = renderer.uploadAtlas(artPx.data(), kTile * kArtTiles, kTile, TransparentIndices::GameBoy).atlasId;

    const std::array<Rgba8, 2> textColors{{{0, 0, 0}, {236, 238, 250}}};
    const std::array<Rgba8, 2> dimColors{{{0, 0, 0}, {70, 76, 104}}};
    const std::array<Rgba8, 2> litColors{{{0, 0, 0}, {255, 210, 90}}};
    const std::array<Rgba8, 2> roomColors{{{0, 0, 0}, {18, 20, 32}}};
    const std::array<Rgba8, 2> fieldColors{{{0, 0, 0}, {34, 40, 62}}};
    const std::array<Rgba8, 3> heroColors{{{0, 0, 0}, {255, 200, 80}, {120, 70, 20}}};
    const PaletteId textPal  = renderer.uploadPalette(std::span<const Rgba8>(textColors));
    const PaletteId dimPal   = renderer.uploadPalette(std::span<const Rgba8>(dimColors));
    const PaletteId litPal   = renderer.uploadPalette(std::span<const Rgba8>(litColors));
    const PaletteId roomPal  = renderer.uploadPalette(std::span<const Rgba8>(roomColors));
    const PaletteId fieldPal = renderer.uploadPalette(std::span<const Rgba8>(fieldColors));
    const PaletteId heroPal  = renderer.uploadPalette(std::span<const Rgba8>(heroColors));

#if defined(__ANDROID__)
    ControlVisibility visibility = ControlVisibility::WhileTouch;
#else
    ControlVisibility visibility = ControlVisibility::Always;
    bool              tallWindow = false;
    platform.window().size({kWideWindow.width, kWideWindow.height});
#endif

    Preset          preset = Preset::GameBoy;
    float           scale  = 1.0f;
    VirtualControls pad;

    PixelSize picture = ViewportResolution::GameBoyColor.size();
    float     heroX   = static_cast<float>(picture.width - kTile) / 2.0f;
    float     heroY   = static_cast<float>(picture.height - kTile) / 2.0f;
    IntRect   bounds{};

    // The buttons whose names light along the picture's top edge while held.
    struct Lamp {
        Action      action;
        const char* name;
    };
    constexpr std::array<Lamp, 6> kLamps{{{Action::X, "X"},
                                          {Action::Y, "Y"},
                                          {Action::L, "L"},
                                          {Action::R, "R"},
                                          {Action::Start, "START"},
                                          {Action::Select, "SELECT"}}};
    std::array<bool, kLamps.size()> lit{};

    std::string lines[2];
    std::string printed;

    // Hands the platform the controls for the current preset, scale and visibility, and the map with their rows.
    const auto resubmit = [&] {
        VirtualControlPreset controls = controlsFor(preset, scale, visibility);
        ActionMap            map      = keys;
        map.add(controls.bindings);
        platform.actions(map);
        pad = std::move(controls.layout);
        platform.virtualControls(pad);
    };
    resubmit();

    loop.simTick([&](const InputState& in) {
        if (in.justPressed(Action::Quit)) loop.exitRequest();
        if (in.justPressed(Action::Mode)) {
            preset = preset == Preset::GameBoy ? Preset::Snes : preset == Preset::Snes ? Preset::Stick : Preset::GameBoy;
            renderer.viewport(preset == Preset::Snes ? ViewportResolution::Snes : ViewportResolution::GameBoyColor);
            picture = preset == Preset::Snes ? ViewportResolution::Snes.size() : ViewportResolution::GameBoyColor.size();
            heroX   = static_cast<float>(picture.width - kTile) / 2.0f;
            heroY   = static_cast<float>(picture.height - kTile) / 2.0f;
            resubmit();
        }
        if (in.justPressed(Action::Bigger) || in.justPressed(Action::Smaller)) {
            const float step = in.justPressed(Action::Bigger) ? 0.1f : -0.1f;
            scale            = std::clamp(std::round((scale + step) * 10.0f) / 10.0f, 0.5f, 2.0f);
            resubmit();
        }
        if (in.justPressed(Action::Visibility)) {
            visibility = visibility == ControlVisibility::WhileTouch ? ControlVisibility::Always
                         : visibility == ControlVisibility::Always   ? ControlVisibility::Never
                                                                     : ControlVisibility::WhileTouch;
            resubmit();
        }
        if (in.justPressed(Action::Canvas)) {
            renderer.canvas(renderer.canvas() == Canvas::Output ? Canvas::Picture : Canvas::Output);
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

        // The D-pad moves the hero a pixel a tick, two with A held; the stick moves it at its deflection.
        const float speed = in.isHeld(Action::A) ? 2.0f : 1.0f;
        if (in.isHeld(Action::Left)) heroX -= speed;
        if (in.isHeld(Action::Right)) heroX += speed;
        if (in.isHeld(Action::Up)) heroY -= speed;
        if (in.isHeld(Action::Down)) heroY += speed;
        const Vec2 move = in.vector(Action::Move);
        heroX += move.x * speed;
        heroY += move.y * speed;
        if (in.isHeld(Action::B)) {
            heroX = static_cast<float>(picture.width - kTile) / 2.0f;
            heroY = static_cast<float>(picture.height - kTile) / 2.0f;
        }
        heroX = std::clamp(heroX, 0.0f, static_cast<float>(picture.width - kTile));
        heroY = std::clamp(heroY, 0.0f, static_cast<float>(picture.height - kTile));
        for (std::size_t i = 0; i < kLamps.size(); ++i) lit[i] = in.isHeld(kLamps[i].action);

        char scaleText[8];
        std::snprintf(scaleText, sizeof(scaleText), "%.1f", static_cast<double>(scale));
        lines[0] = std::string("MODE ") + presetName(preset) + "  SCALE " + scaleText;
        lines[1] = "CANVAS " + describe(bounds) + "  " + (pad.shown() ? "SHOWN" : "HIDDEN");
        const std::string status = lines[0] + "  " + lines[1] + "  " + visibilityName(visibility);
        if (status != printed) {
            printed = status;
            std::printf("%s\n", status.c_str());
        }
    });

    std::vector<TileCell> roomCells;
    std::vector<TileCell> fieldCells;
    std::vector<Sprite>   sprites;
    std::vector<Sprite>   textSprites;
    FrameDrawState        frame;
    loop.renderLoop([&] {
        frame.layers.clear();

        // The room: one solid tile repeating over every pixel of the canvas; the field over the picture alone.
        roomCells.assign(1, TileCell{.atlas = art, .tile = kArtSolid, .palette = roomPal});
        frame.layers.push_back(DrawLayer{
            .key = "room", .z = 0, .size = picture,
            .content = TileContent{.widthInTiles = 1, .heightInTiles = 1, .cells = std::span<const TileCell>(roomCells)}});
        const int cols = picture.width / kTile;
        const int rows = picture.height / kTile;
        fieldCells.assign(static_cast<std::size_t>(cols * rows),
                          TileCell{.atlas = art, .tile = kArtSolid, .palette = fieldPal});
        frame.layers.push_back(DrawLayer{.key     = "field",
                                         .z       = 1,
                                         .size    = picture,
                                         .content = TileContent{.widthInTiles  = cols,
                                                                .heightInTiles = rows,
                                                                .cells = std::span<const TileCell>(fieldCells),
                                                                .wrap  = TileWrap::Blank}});

        // The hero, and each lamp's name along the picture's top edge, bright while its button is held.
        sprites.clear();
        sprites.push_back(Sprite{.key     = "hero",
                                 .x       = static_cast<int>(heroX),
                                 .y       = static_cast<int>(heroY),
                                 .atlas   = art,
                                 .tile    = kArtHero,
                                 .palette = heroPal});
        int lampX = 4;
        for (std::size_t i = 0; i < kLamps.size(); ++i) {
            int n = 0;
            for (const char* c = kLamps[i].name; *c != '\0'; ++c, ++n) {
                sprites.push_back(Sprite{.key     = std::string("lamp-") + kLamps[i].name + "-" + std::to_string(n),
                                         .x       = lampX + 6 * n - 1,
                                         .y       = 28,
                                         .atlas   = text,
                                         .tile    = static_cast<std::uint16_t>(textTile(*c)),
                                         .palette = lit[i] ? litPal : dimPal});
            }
            lampX += 6 * n + 8;
        }
        frame.layers.push_back(DrawLayer{.key = "actors", .z = 10, .size = picture,
                                         .content = SpriteContent{.sprites = std::span<const Sprite>(sprites)}});

        // The two lines at the picture's top-left corner, a glyph every 6 pixels.
        textSprites.clear();
        for (std::size_t row = 0; row < 2; ++row) {
            int col = 0;
            for (const char c : lines[row]) {
                const int tile = textTile(c);
                if (tile != kTextBlank) {
                    textSprites.push_back(Sprite{.key     = "line-" + std::to_string(row) + "-" + std::to_string(col),
                                                 .x       = 1 + 6 * col,
                                                 .y       = 2 + 10 * static_cast<int>(row),
                                                 .atlas   = text,
                                                 .tile    = static_cast<std::uint16_t>(tile),
                                                 .palette = textPal});
                }
                ++col;
            }
        }
        frame.layers.push_back(DrawLayer{.key = "lines", .z = 20, .size = picture,
                                         .content = SpriteContent{.sprites = std::span<const Sprite>(textSprites)}});

        // The controls: one layer above the rest.
        pad.draw(frame, renderer);
        renderer.renderFrame(frame);
    });

    std::printf("Virtual controls: the D-pad or the stick moves the hero, A doubles its speed, B centers it, X Y L R "
                "START SELECT light their names, MODE steps the preset; + and - scale the controls, W the window's "
                "shape, C the canvas, V the visibility; Escape quits.\n");
    WindowedHost{loop, platform}.run();
    return 0;
}
