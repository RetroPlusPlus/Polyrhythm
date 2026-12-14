// The viewport changed during play: a second well appears beside the first, and the picture narrows back.
//
// The picture opens at the Game Boy's 160×144: one ten-column well with a block falling in it, and a panel beside
// it. Space widens the picture to 256×144 — the same well at its place, a divider, and a second well beside it to
// the right, each with its own falling block — and Space again narrows it back. Each press calls
// renderer.viewport(…) and, outside fullscreen, sizes the window to the picture through fitWindowScale, as a game
// does for a scale setting; both go into force with the next tick: the window resizes once the frame drawn from
// the pressing tick is out, and the next frame is the first at the new picture, drawn into the resized window.
// Every frame lays itself out against renderer.viewport(), the size of the tick it draws.
// In fullscreen the window keeps the display, and the fill draws each picture into it with the bars moving to the
// shape; leaving fullscreen sizes the window to the picture in force.
//
// A crosshair follows the mouse, its center pixel on the viewport pixel under the pointer, in both pictures:
// the renderer publishes the size it draws beside the rect it draws into, and the platform maps the pointer
// through both, so the tick the picture changes on already reads the cursor in the pixels of the picture it
// builds, in the window at the size it is about to have. The crosshair hides when the pointer is over the bars or
// outside the window.
//
//   Space    widen / narrow the picture
//   F        fullscreen
//   Escape   quit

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
#include "retropp/geometry.h"       // fitWindowScale
#include "retropp/image.h"          // TransparentIndices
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

constexpr int kTile     = 8;
constexpr int kWellCols = 10;
constexpr int kBlockPx  = 16;

constexpr ViewportResolution kNarrow = ViewportResolution::GameBoy;  // 160×144
constexpr ViewportResolution kWide{256, 144};

// The columns of each picture's tile map: the first well, the divider and the second well (wide only), the panel.
constexpr int kFirstWell  = 0;
constexpr int kDivider    = kFirstWell + kWellCols;  // column 10
constexpr int kSecondWell = kDivider + 1;            // columns 11–20
constexpr int panelColumn(bool wide) { return wide ? kSecondWell + kWellCols : kDivider; }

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

// The map's atlas, one 8×8 tile per entry: blank, A–Z, 0–9, and a solid tile the wells and the divider are
// drawn in (every pixel index 1, colored by its cell's palette).
constexpr int kTileBlank   = 0;
constexpr int kTileLetterA = 1;
constexpr int kTileDigit0  = kTileLetterA + 26;
constexpr int kTileSolid   = kTileDigit0 + 10;
constexpr int kAtlasTiles  = kTileSolid + 1;

// The tile for a character the font draws; anything else, space included, is the blank tile.
int tileFor(char c) {
    if (c >= 'A' && c <= 'Z') return kTileLetterA + (c - 'A');
    if (c >= '0' && c <= '9') return kTileDigit0 + (c - '0');
    return kTileBlank;
}

std::vector<std::uint8_t> mapAtlas() {
    const int                 width = kTile * kAtlasTiles;
    std::vector<std::uint8_t> atlas(static_cast<std::size_t>(width) * kTile, 0);
    auto lit = [&](int tile, int col, int row) {
        atlas[static_cast<std::size_t>(row) * static_cast<std::size_t>(width) +
              static_cast<std::size_t>(tile * kTile + col)] = 1;
    };
    auto stamp = [&](int tile, const Glyph& glyph) {
        for (int row = 0; row < 7; ++row) {
            for (int col = 0; col < 5; ++col) {
                if ((glyph[static_cast<std::size_t>(row)] >> (4 - col)) & 1) lit(tile, 1 + col, row);
            }
        }
    };
    for (int i = 0; i < 26; ++i) stamp(kTileLetterA + i, kLetters[static_cast<std::size_t>(i)]);
    for (int i = 0; i < 10; ++i) stamp(kTileDigit0 + i, kDigits[static_cast<std::size_t>(i)]);
    for (int row = 0; row < kTile; ++row) {
        for (int col = 0; col < kTile; ++col) lit(kTileSolid, col, row);
    }
    return atlas;
}

// One 16×16 block: a one-pixel outline (index 1), a body (index 2) and a two-pixel highlight along its top and
// left inside the outline (index 3).
std::vector<std::uint8_t> blockArt() {
    std::vector<std::uint8_t> px(static_cast<std::size_t>(kBlockPx) * kBlockPx);
    for (int y = 0; y < kBlockPx; ++y) {
        for (int x = 0; x < kBlockPx; ++x) {
            std::uint8_t index = 2;
            if (x == 0 || y == 0 || x == kBlockPx - 1 || y == kBlockPx - 1) index = 1;
            else if (x <= 2 || y <= 2) index = 3;
            px[static_cast<std::size_t>(y) * kBlockPx + static_cast<std::size_t>(x)] = index;
        }
    }
    return px;
}

// One 8×8 crosshair: a plus whose arms are index 1 and whose center, at (3, 3), is index 2; index 0 around it
// is see-through.
std::vector<std::uint8_t> crosshairArt() {
    std::vector<std::uint8_t> px(static_cast<std::size_t>(kTile) * kTile, 0);
    for (int i = 0; i < 7; ++i) {
        px[static_cast<std::size_t>(3) * kTile + static_cast<std::size_t>(i)] = 1;
        px[static_cast<std::size_t>(i) * kTile + 3]                           = 1;
    }
    px[static_cast<std::size_t>(3) * kTile + 3] = 2;
    return px;
}

// A block falling down a well, one viewport pixel a tick, starting `offset` pixels into its fall. A block that
// leaves the bottom comes back in at the top under a key of its own lap: a key the frame has not carried before is
// placed where the frame puts it, with no easing from the bottom.
Sprite fallingBlock(std::string_view name, int wellColumn, std::uint64_t ticks, std::uint64_t offset, AtlasId atlas,
                    PaletteId palette, int pictureHeight) {
    const std::uint64_t lane   = static_cast<std::uint64_t>(pictureHeight + kBlockPx);
    const std::uint64_t fallen = ticks + offset;
    return Sprite{.key     = ObjectKey{std::string(name) + "-" + std::to_string(fallen / lane)},
                  .x       = (wellColumn + 4) * kTile,  // the well's middle two columns
                  .y       = static_cast<int>(fallen % lane) - kBlockPx,
                  .size    = AssetDimensions{.width = kBlockPx, .height = kBlockPx},
                  .atlas   = atlas,
                  .tile    = 0,
                  .palette = palette};
}

enum class Action : std::uint8_t { Toggle, Fullscreen, Quit };

}  // namespace

int main() {
    const EngineConfig config{
        .identity     = {.organization = "Retro++", .application = "viewport_resize"},
        .viewport     = kNarrow,
        .enhancements = {.windowScale = 4},
    };
    EngineConfig::setActive(config);

    SteadyClock clock;
    RunLoop     loop{clock};
    SdlPlatform platform;
    Renderer    renderer{platform.device(), platform.sdlWindow()};

    platform.actions(ActionMap{
        {Action::Toggle, {SDL_SCANCODE_SPACE}},
        {Action::Fullscreen, {SDL_SCANCODE_F}},
        {Action::Quit, {SDL_SCANCODE_ESCAPE}},
    });

    // The map: the font, the solid tile, and a palette for each thing drawn in them.
    const std::vector<std::uint8_t> mapPx = mapAtlas();
    const AtlasId map = renderer.uploadAtlas(mapPx.data(), kTile * kAtlasTiles, kTile).atlasId;
    const std::array<Rgba8, 2> panelText{{{24, 26, 44}, {226, 230, 246}}};
    const std::array<Rgba8, 2> panelKey{{{24, 26, 44}, {255, 200, 80}}};
    const std::array<Rgba8, 2> well{{{0, 0, 0}, {12, 34, 52}}};
    const std::array<Rgba8, 2> divider{{{0, 0, 0}, {120, 132, 170}}};
    const PaletteId textPal    = renderer.uploadPalette(std::span<const Rgba8>(panelText));
    const PaletteId keyPal     = renderer.uploadPalette(std::span<const Rgba8>(panelKey));
    const PaletteId wellPal    = renderer.uploadPalette(std::span<const Rgba8>(well));
    const PaletteId dividerPal = renderer.uploadPalette(std::span<const Rgba8>(divider));

    const std::vector<std::uint8_t> blockPx = blockArt();
    const AtlasId block = renderer.uploadAtlas(blockPx.data(), kBlockPx, kBlockPx).atlasId;
    const std::array<Rgba8, 4> firstBlock{{{0, 0, 0}, {16, 10, 24}, {220, 80, 96}, {255, 180, 170}}};
    const std::array<Rgba8, 4> secondBlock{{{0, 0, 0}, {10, 16, 24}, {70, 170, 220}, {180, 230, 255}}};
    const PaletteId firstBlockPal  = renderer.uploadPalette(std::span<const Rgba8>(firstBlock));
    const PaletteId secondBlockPal = renderer.uploadPalette(std::span<const Rgba8>(secondBlock));

    const std::vector<std::uint8_t> crossPx = crosshairArt();
    const AtlasId crosshair = renderer.uploadAtlas(crossPx.data(), kTile, kTile, TransparentIndices::GameBoy).atlasId;
    const std::array<Rgba8, 3> crossColors{{{0, 0, 0}, {255, 255, 255}, {255, 40, 200}}};
    const PaletteId crossPal = renderer.uploadPalette(std::span<const Rgba8>(crossColors));

    bool               wide  = false;    // the picture Space last asked for
    ViewportResolution sized = kNarrow;  // the picture the window was last sized to
    std::uint64_t      ticks = 0;
    Vec2i              cursor{};
    bool               cursorShown = false;

    // The window is the game's: sized to the picture at the window scale, as for a scale setting.
    auto sizeWindowTo = [&](ViewportResolution picture) {
        sized       = picture;
        const int n = fitWindowScale(picture.size(), platform.usableDisplaySize(), config.enhancements.windowScale);
        platform.window().size({picture.width * n, picture.height * n});
    };

    loop.simTick([&](const InputState& in) {
        ++ticks;
        if (in.justPressed(Action::Quit)) loop.exitRequest();
        const ViewportResolution picture = wide ? kWide : kNarrow;
        if (in.justPressed(Action::Fullscreen)) {
            const bool leaving = platform.window().fullscreen();
            platform.window().fullscreen(!leaving);
            if (leaving && !(sized == picture)) sizeWindowTo(picture);  // the window back at the picture's shape
        }
        if (in.justPressed(Action::Toggle)) {
            wide                          = !wide;
            const ViewportResolution next = wide ? kWide : kNarrow;
            // Both sizes go into force with the next tick, on one frame.
            renderer.viewport(next);
            if (!platform.window().fullscreen()) sizeWindowTo(next);
        }
        cursor      = in.cursor();  // in the pixels of the picture this tick builds
        cursorShown = in.cursorOnScreen();
    });

    std::vector<TileCell> cells;
    FrameDrawState        frame;
    loop.renderLoop([&] {
        // The game lays its frame out against the size in force for the tick it draws.
        const ViewportResolution now     = renderer.viewport();
        const bool               wideNow = now == kWide;
        const int                cols    = now.width / kTile;
        const int                rows = now.height / kTile;
        cells.assign(static_cast<std::size_t>(cols) * static_cast<std::size_t>(rows),
                     TileCell{.atlas = map, .tile = kTileBlank, .palette = textPal});
        auto put = [&](int col, int row, int tile, PaletteId palette) {
            if (col < 0 || col >= cols || row < 0 || row >= rows) return;
            cells[static_cast<std::size_t>(row * cols + col)] =
                TileCell{.atlas = map, .tile = static_cast<std::uint16_t>(tile), .palette = palette};
        };
        auto write = [&](int col, int row, std::string_view text, PaletteId palette) {
            for (const char c : text) put(col++, row, tileFor(c), palette);
        };
        auto fillWell = [&](int first) {
            for (int row = 0; row < rows; ++row) {
                for (int col = first; col < first + kWellCols; ++col) put(col, row, kTileSolid, wellPal);
            }
        };

        fillWell(kFirstWell);
        if (wideNow) {
            for (int row = 0; row < rows; ++row) put(kDivider, row, kTileSolid, dividerPal);
            fillWell(kSecondWell);
        }
        const int panel = panelColumn(wideNow);
        write(panel, 1, wideNow ? "WIDE" : "NARROW", textPal);
        write(panel, 4, "SPACE", keyPal);
        write(panel, 5, wideNow ? "NARROW" : "WIDEN", textPal);
        write(panel, 8, "F", keyPal);
        write(panel, 9, "FULLSCREEN", textPal);

        frame.layers.clear();
        DrawLayer field{.key = "field"};
        field.z       = 0;
        field.size    = now.size();
        field.content = TileContent{.widthInTiles  = cols,
                                    .heightInTiles = rows,
                                    .cells         = std::span<const TileCell>(cells)};
        frame.layers.push_back(field);

        std::vector<Sprite> blocks{fallingBlock("first", kFirstWell, ticks, 0, block, firstBlockPal, now.height)};
        if (wideNow) {
            blocks.push_back(fallingBlock("second", kSecondWell, ticks, 72, block, secondBlockPal, now.height));
        }
        DrawLayer falling{.key = "blocks"};
        falling.z       = 10;
        falling.size    = now.size();
        falling.content = SpriteContent{.sprites = std::span<const Sprite>(blocks)};
        frame.layers.push_back(falling);

        std::vector<Sprite> pointer;
        if (cursorShown) {
            pointer.push_back(Sprite{.key     = ObjectKey{"crosshair"},
                                     .x       = cursor.x - 3,  // the center pixel on the cursor's pixel
                                     .y       = cursor.y - 3,
                                     .atlas   = crosshair,
                                     .tile    = 0,
                                     .palette = crossPal});
        }
        DrawLayer pointing{.key = "pointer"};
        pointing.z       = 20;
        pointing.size    = now.size();
        pointing.content = SpriteContent{.sprites = std::span<const Sprite>(pointer)};
        frame.layers.push_back(pointing);

        renderer.renderFrame(frame);
    });

    std::printf("Viewport resize: Space widens the 160x144 picture to 256x144, a second well beside the first, and "
                "narrows it back; F fullscreen; Escape quits. The crosshair follows the mouse in both pictures.\n");
    WindowedHost{loop, platform}.run();
    return 0;
}
