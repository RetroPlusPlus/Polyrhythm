// The picture inside the screen's safe area, under both fills, and the window's chrome hidden and shown.
//
// The Game Boy Color's 160×144 picture: a checker of 8×8 tiles in two grays, framed by a one-tile orange border
// all the way round so the picture's edge reads at a glance, and four lines rewritten every frame — WINDOW, the
// window's size; USABLE, the usable display size; PICTURE, the rect the renderer drew the picture into
// (outputRect()), in pixels; FILL, the renderer's scale mode. S, or a press on the lines, switches the fill
// between the largest scale that fits and the largest whole multiple. F, or a press anywhere else, hides the
// window's chrome or shows it. Whenever a line or the chrome changes, all of them go to stdout.
//
// On the desktop the window opens at a whole multiple of the picture, which both fills cover, and the chrome is
// its title bar and border. On Android the window is the screen and the picture is drawn inside its safe area,
// beside the status bar rather than under it; it opens under ScaleMode::Fractional, the default there, and reaches
// the safe area's edges. The first finger is the pointer, so a tap is the press. The chrome is the system bars, and
// the picture grows into the room they leave at the next frame.
//
//   S, a press on the lines   switch the fill
//   F, a press elsewhere      hide / show the window's chrome
//   Escape                    quit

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
#include "retropp/output.h"  // ScaleMode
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
constexpr int                kAdvance = 6;  // a 5-pixel glyph and a pixel of space
constexpr int                kPanelRows = 6;  // the tile rows under the border the lines sit on
constexpr ViewportResolution kPicture = ViewportResolution::GameBoyColor;  // 160×144

// ── A 5×7 font, one byte per row, the low five bits the columns (bit 4 = left): the characters the lines use ──
using Glyph = std::array<std::uint8_t, 7>;

struct Character {
    char  c;
    Glyph glyph;
};

constexpr std::array<Character, 29> kFont{{
    {'A', {0b01110, 0b10001, 0b10001, 0b11111, 0b10001, 0b10001, 0b10001}},
    {'B', {0b11110, 0b10001, 0b10001, 0b11110, 0b10001, 0b10001, 0b11110}},
    {'C', {0b01110, 0b10001, 0b10000, 0b10000, 0b10000, 0b10001, 0b01110}},
    {'D', {0b11110, 0b10001, 0b10001, 0b10001, 0b10001, 0b10001, 0b11110}},
    {'E', {0b11111, 0b10000, 0b10000, 0b11110, 0b10000, 0b10000, 0b11111}},
    {'F', {0b11111, 0b10000, 0b10000, 0b11110, 0b10000, 0b10000, 0b10000}},
    {'G', {0b01110, 0b10001, 0b10000, 0b10111, 0b10001, 0b10001, 0b01111}},
    {'I', {0b01110, 0b00100, 0b00100, 0b00100, 0b00100, 0b00100, 0b01110}},
    {'L', {0b10000, 0b10000, 0b10000, 0b10000, 0b10000, 0b10000, 0b11111}},
    {'N', {0b10001, 0b10001, 0b11001, 0b10101, 0b10011, 0b10001, 0b10001}},
    {'O', {0b01110, 0b10001, 0b10001, 0b10001, 0b10001, 0b10001, 0b01110}},
    {'P', {0b11110, 0b10001, 0b10001, 0b11110, 0b10000, 0b10000, 0b10000}},
    {'R', {0b11110, 0b10001, 0b10001, 0b11110, 0b10100, 0b10010, 0b10001}},
    {'S', {0b01111, 0b10000, 0b10000, 0b01110, 0b00001, 0b00001, 0b11110}},
    {'T', {0b11111, 0b00100, 0b00100, 0b00100, 0b00100, 0b00100, 0b00100}},
    {'U', {0b10001, 0b10001, 0b10001, 0b10001, 0b10001, 0b10001, 0b01110}},
    {'W', {0b10001, 0b10001, 0b10001, 0b10101, 0b10101, 0b10101, 0b01010}},
    {'X', {0b00000, 0b00000, 0b10001, 0b01010, 0b00100, 0b01010, 0b10001}},
    {',', {0b00000, 0b00000, 0b00000, 0b00000, 0b00110, 0b00100, 0b01000}},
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
}};

// The glyph sheet, one 8×8 tile per character of kFont in its order: index 1 lit, index 0 see-through.
std::vector<std::uint8_t> glyphSheet() {
    const int                 width = kTile * static_cast<int>(kFont.size());
    std::vector<std::uint8_t> sheet(static_cast<std::size_t>(width) * kTile, 0);
    for (std::size_t tile = 0; tile < kFont.size(); ++tile) {
        for (int row = 0; row < 7; ++row) {
            for (int col = 0; col < 5; ++col) {
                if (((kFont[tile].glyph[static_cast<std::size_t>(row)] >> (4 - col)) & 1) == 0) continue;
                sheet[static_cast<std::size_t>(row) * static_cast<std::size_t>(width) + tile * kTile +
                      static_cast<std::size_t>(col)] = 1;
            }
        }
    }
    return sheet;
}

// The glyph's tile in the sheet, or -1 for a character the font does not draw (a space).
int glyphTile(char c) {
    for (std::size_t tile = 0; tile < kFont.size(); ++tile) {
        if (kFont[tile].c == c) return static_cast<int>(tile);
    }
    return -1;
}

std::string sizeText(PixelSize size) { return std::to_string(size.width) + "X" + std::to_string(size.height); }

std::string rectText(IntRect rect) {
    return std::to_string(rect.x) + "," + std::to_string(rect.y) + " " + std::to_string(rect.width) + "X" +
           std::to_string(rect.height);
}

enum class Action : std::uint8_t { Fill, Chrome, Press, Quit };

}  // namespace

int main() {
    const EngineConfig config{
        .identity     = {.organization = "Retro++", .application = "safe_area"},
        .viewport     = kPicture,
        .enhancements = {.windowScale = 4},
    };
    EngineConfig::setActive(config);

    SteadyClock clock;
    RunLoop     loop{clock};
    SdlPlatform platform;
    Renderer    renderer{platform.device(), platform.sdlWindow()};

    platform.actions(ActionMap{
        {Action::Fill, {SDL_SCANCODE_S}},
        {Action::Chrome, {SDL_SCANCODE_F}},
        {Action::Press, {MouseButton::Left}},
        {Action::Quit, {SDL_SCANCODE_ESCAPE}},
    });

    // The field: one solid tile, colored by its cell's palette — the checker's two grays, the border, the panel the
    // lines sit on.
    const std::array<std::uint8_t, kTile * kTile> solidPx = [] {
        std::array<std::uint8_t, kTile * kTile> px{};
        px.fill(1);
        return px;
    }();
    const AtlasId solid = renderer.uploadAtlas(solidPx.data(), kTile, kTile).atlasId;
    const std::array<Rgba8, 2> lightGray{{{0, 0, 0}, {150, 154, 164}}};
    const std::array<Rgba8, 2> darkGray{{{0, 0, 0}, {96, 100, 112}}};
    const std::array<Rgba8, 2> border{{{0, 0, 0}, {255, 112, 24}}};
    const std::array<Rgba8, 2> panel{{{0, 0, 0}, {18, 20, 34}}};
    const PaletteId lightPal  = renderer.uploadPalette(std::span<const Rgba8>(lightGray));
    const PaletteId darkPal   = renderer.uploadPalette(std::span<const Rgba8>(darkGray));
    const PaletteId borderPal = renderer.uploadPalette(std::span<const Rgba8>(border));
    const PaletteId panelPal  = renderer.uploadPalette(std::span<const Rgba8>(panel));

    const std::vector<std::uint8_t> glyphPx = glyphSheet();
    const AtlasId glyphs =
        renderer.uploadAtlas(glyphPx.data(), kTile * static_cast<int>(kFont.size()), kTile, TransparentIndices::GameBoy)
            .atlasId;
    const std::array<Rgba8, 2> ink{{{0, 0, 0}, {240, 244, 255}}};
    const PaletteId inkPal = renderer.uploadPalette(std::span<const Rgba8>(ink));

    // The field never changes: the border round the edge, the panel behind the lines, the checker everywhere else.
    constexpr int         kCols = kPicture.width / kTile;   // 20
    constexpr int         kRows = kPicture.height / kTile;  // 18
    std::vector<TileCell> cells;
    cells.reserve(static_cast<std::size_t>(kCols) * kRows);
    for (int row = 0; row < kRows; ++row) {
        for (int col = 0; col < kCols; ++col) {
            PaletteId palette = (row + col) % 2 == 0 ? lightPal : darkPal;
            if (row >= 1 && row <= kPanelRows && col >= 1 && col <= kCols - 2) palette = panelPal;
            if (row == 0 || col == 0 || row == kRows - 1 || col == kCols - 1) palette = borderPal;
            cells.push_back(TileCell{.atlas = solid, .tile = 0, .palette = palette});
        }
    }

    bool        chromeHidden = platform.suppressNativeWindowChrome();
    std::string printed;  // the last lines written to stdout

    loop.simTick([&](const InputState& in) {
        if (in.justPressed(Action::Quit)) loop.exitRequest();
        // A press on the panel is the fill's; anywhere else, the chrome's.
        const bool pressed = in.justPressed(Action::Press);
        const bool onLines = in.cursorOnScreen() && in.cursor().y < (1 + kPanelRows) * kTile;
        if (in.justPressed(Action::Fill) || (pressed && onLines)) {
            renderer.scaleMode(renderer.scaleMode() == ScaleMode::Fractional ? ScaleMode::Integer
                                                                             : ScaleMode::Fractional);
        }
        if (in.justPressed(Action::Chrome) || (pressed && !onLines)) {
            platform.suppressNativeWindowChrome(!platform.suppressNativeWindowChrome());
            chromeHidden = platform.suppressNativeWindowChrome();
        }
    });

    FrameDrawState      frame;
    std::vector<Sprite> text;
    loop.renderLoop([&] {
        // The rect the renderer published for the frame before this one: where the picture is on the window.
        const std::array<std::string, 4> lines{
            "WINDOW " + sizeText(platform.windowSize()),
            "USABLE " + sizeText(platform.usableDisplaySize()),
            "PICTURE " + rectText(outputRect()),
            std::string{"FILL "} + (renderer.scaleMode() == ScaleMode::Fractional ? "FRACTIONAL" : "INTEGER"),
        };
        const std::string report = lines[0] + "\n" + lines[1] + "\n" + lines[2] + "\n" + lines[3] + "\nCHROME " +
                                   (chromeHidden ? "hidden" : "shown") + "\n";
        if (report != printed) {
            std::fputs(report.c_str(), stdout);
            std::fflush(stdout);
            printed = report;
        }

        text.clear();
        for (std::size_t line = 0; line < lines.size(); ++line) {
            for (std::size_t i = 0; i < lines[line].size(); ++i) {
                const int tile = glyphTile(lines[line][i]);
                if (tile < 0) continue;
                text.push_back(Sprite{.key     = ObjectKey{"glyph-" + std::to_string(line) + "-" + std::to_string(i)},
                                      .x       = 12 + static_cast<int>(i) * kAdvance,
                                      .y       = 12 + static_cast<int>(line) * 11,
                                      .atlas   = glyphs,
                                      .tile    = static_cast<std::uint16_t>(tile),
                                      .palette = inkPal});
            }
        }

        frame.layers.clear();
        DrawLayer field{.key = "field"};
        field.z       = 0;
        field.size    = kPicture.size();
        field.content = TileContent{.widthInTiles  = kCols,
                                    .heightInTiles = kRows,
                                    .cells         = std::span<const TileCell>(cells)};
        frame.layers.push_back(field);

        DrawLayer lettering{.key = "lines"};
        lettering.z       = 10;
        lettering.size    = kPicture.size();
        lettering.content = SpriteContent{.sprites = std::span<const Sprite>(text)};
        frame.layers.push_back(lettering);

        renderer.renderFrame(frame);
    });

    std::printf("Safe area: the 160x144 picture with its edge bordered, and the window's size, the usable display size, "
                "the picture's rect and the fill written on it; S or a press on the lines switches the fill; F or a "
                "press elsewhere hides or shows the window's chrome; Escape quits.\n");
    WindowedHost{loop, platform}.run();
    return 0;
}
