// Typed text: a seven-place name field.
//
// A tick that reads what the player types calls platform.textInput(); a tick without the call has text
// input off. The field is the game's own — its places, its font, which characters it keeps — and each
// tick it takes InputState::textEntered(), the UTF-8 typed since the previous tick.
//
// While the field is open, a key that types is text: F types an F and does not flash the label, though
// the tick reads the Flash action with no check of the field. Backspace is a typing key: it arrives in the
// text as '\b', in its place among the letters, and the field erases the last place there. Tab, Enter and
// Escape type nothing, so they keep driving their actions while the player types. With the field closed
// nothing declares text input, so letters type nothing and F flashes the label.
//
//   Tab        open / close the field
//   a tap      open / close the field, on a touchscreen
//   letters    type (A–Z, 0–9, '.', '-', space; lowercase is shown as uppercase)
//   Backspace  erase the last place
//   Enter      save the name (shown under the field and printed), clear the field and close it
//   F          flash the label (while the field is closed)
//   Escape     quit

#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "retropp/clock.h"
#include "retropp/draw_state.h"
#include "retropp/engine_config.h"
#include "retropp/input.h"          // InputState — justPressed, textEntered
#include "retropp/input_actions.h"  // ActionMap
#include "retropp/palette.h"
#include "retropp/renderer.h"
#include "retropp/run_loop.h"
#include "retropp/sdl_platform.h"   // SdlPlatform — textInput, the window and the input
#include "retropp/windowed_host.h"

namespace {

using namespace retropp;
using namespace std::chrono_literals;

constexpr int kTile   = 8;
constexpr int kPlaces = 7;  // the field holds seven characters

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

constexpr Glyph kPeriod{0b00000, 0b00000, 0b00000, 0b00000, 0b00000, 0b01100, 0b01100};
constexpr Glyph kHyphen{0b00000, 0b00000, 0b00000, 0b11111, 0b00000, 0b00000, 0b00000};

// The atlas, one 8×8 tile per entry: blank, A–Z, 0–9, '.', '-', and the cursor's underline.
constexpr int kTileBlank     = 0;
constexpr int kTileLetterA   = 1;
constexpr int kTileDigit0    = kTileLetterA + 26;
constexpr int kTilePeriod    = kTileDigit0 + 10;
constexpr int kTileHyphen    = kTilePeriod + 1;
constexpr int kTileUnderline = kTileHyphen + 1;
constexpr int kAtlasTiles    = kTileUnderline + 1;

// The tile for a character the font draws, or -1 for one it does not. Space is the blank tile.
int tileFor(char c) {
    if (c >= 'A' && c <= 'Z') return kTileLetterA + (c - 'A');
    if (c >= '0' && c <= '9') return kTileDigit0 + (c - '0');
    if (c == '.') return kTilePeriod;
    if (c == '-') return kTileHyphen;
    if (c == ' ') return kTileBlank;
    return -1;
}

std::vector<std::uint8_t> buildFontAtlas() {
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
    stamp(kTilePeriod, kPeriod);
    stamp(kTileHyphen, kHyphen);
    for (int col = 1; col <= 5; ++col) lit(kTileUnderline, col, 7);
    return atlas;
}

// The game's name field. It keeps the characters its font draws, shows lowercase as uppercase, and stops
// at seven places. Committing keeps the name as the saved one, shown under the field.
struct NameField {
    bool        open = false;
    std::string name;
    std::string saved;

    void put(std::string_view typed) {
        for (char c : typed) {
            if (c == '\b') {  // Backspace, in the order the player pressed it
                erase();
                continue;
            }
            if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
            if (tileFor(c) < 0 || name.size() >= kPlaces) continue;
            name.push_back(c);
        }
    }
    void erase() {
        if (!name.empty()) name.pop_back();
    }
    void commit() {
        std::printf("name: %s\n", name.c_str());
        saved = name;
        name.clear();
        open = false;
    }
};

enum class Action : std::uint8_t { Toggle, Commit, Quit, Flash };

}  // namespace

int main() {
    const EngineConfig config{
        .identity = {.organization = "Retro++", .application = "Text Input"},
        .window   = {.title = "Polyrhythm — Typed text"}};
    EngineConfig::setActive(config);

    SteadyClock clock;
    RunLoop     loop{clock};
    SdlPlatform platform;
    Renderer    renderer{platform.device(), platform.sdlWindow()};

    platform.actions(ActionMap{
        {Action::Toggle, {SDL_SCANCODE_TAB, Gesture::Tap}},
        {Action::Commit, {SDL_SCANCODE_RETURN}},
        {Action::Quit,   {SDL_SCANCODE_ESCAPE}},
        {Action::Flash,  {SDL_SCANCODE_F}},
    });

    const std::vector<std::uint8_t> fontPx = buildFontAtlas();
    const AtlasId font = renderer.uploadAtlas(fontPx.data(), kTile * kAtlasTiles, kTile).atlasId;
    const std::array<Rgba8, 2> bright{{{16, 20, 36}, {236, 240, 255}}};
    const std::array<Rgba8, 2> dim{{{16, 20, 36}, {84, 92, 128}}};
    const std::array<Rgba8, 2> flash{{{16, 20, 36}, {255, 196, 64}}};
    const std::array<Rgba8, 2> accent{{{16, 20, 36}, {110, 220, 160}}};
    const PaletteId brightPal = renderer.uploadPalette(std::span<const Rgba8>(bright));
    const PaletteId dimPal    = renderer.uploadPalette(std::span<const Rgba8>(dim));
    const PaletteId flashPal  = renderer.uploadPalette(std::span<const Rgba8>(flash));
    const PaletteId accentPal = renderer.uploadPalette(std::span<const Rgba8>(accent));

    const int mapW = config.viewport.width / kTile;
    const int mapH = config.viewport.height / kTile;

    NameField                field;
    std::uint64_t            flashTicks = 0;
    const std::uint64_t      kFlashTicks = config.timing.ticksForDuration(250ms);

    loop.simTick([&](const InputState& in) {
        if (in.justPressed(Action::Quit)) loop.exitRequest();
        if (in.justPressed(Action::Toggle)) field.open = !field.open;

        // The one line that turns typing on: a tick that leaves the field open declares it, and a tick
        // after the field closes — by Tab, by Enter or any other path — does not declare it, which turns it off.
        if (field.open) platform.textInput();

        if (field.open) {
            field.put(in.textEntered());  // letters, digits and Backspace, in the order they were typed
            if (in.justPressed(Action::Commit)) field.commit();
        }

        // Read with no check of the field: while it is open, F is text and this action does not fire.
        if (in.justPressed(Action::Flash)) flashTicks = kFlashTicks;
        if (flashTicks > 0) --flashTicks;
    });

    std::vector<TileCell> cells(static_cast<std::size_t>(mapW) * static_cast<std::size_t>(mapH));
    auto put = [&](int col, int row, int tile, PaletteId palette) {
        if (col < 0 || col >= mapW || row < 0 || row >= mapH) return;
        TileCell& cell = cells[static_cast<std::size_t>(row * mapW + col)];
        cell.tile    = static_cast<std::uint16_t>(tile);
        cell.palette = palette;
    };
    auto write = [&](int col, int row, std::string_view text, PaletteId palette) {
        for (const char c : text) {
            const int tile = tileFor(c);
            put(col++, row, tile < 0 ? kTileBlank : tile, palette);
        }
    };

    FrameDrawState frame;
    loop.renderLoop([&] {
        for (TileCell& cell : cells) {
            cell = TileCell{.atlas = font, .tile = kTileBlank, .palette = brightPal};
        }

        write(2, 2, "NAME", flashTicks > 0 ? flashPal : brightPal);

        const int       first  = (mapW - kPlaces) / 2;
        const PaletteId places = field.open ? brightPal : dimPal;
        for (int i = 0; i < kPlaces; ++i) {
            const char c = i < static_cast<int>(field.name.size()) ? field.name[static_cast<std::size_t>(i)] : ' ';
            put(first + i, 5, tileFor(c), places);
            put(first + i, 6, kTileUnderline, dimPal);
        }
        if (field.open && static_cast<int>(field.name.size()) < kPlaces) {
            put(first + static_cast<int>(field.name.size()), 6, kTileUnderline, accentPal);
        }
        if (field.open) write(first, 8, "TYPING", accentPal);
        if (!field.saved.empty()) {
            write(first, 9, "SAVED", dimPal);
            write(first, 10, field.saved, brightPal);
        }

        write(1, 12, "TAB   OPEN-CLOSE", dimPal);
        write(1, 13, "TAP   OPEN-CLOSE", dimPal);
        write(1, 14, "ENTER SAVE", dimPal);
        write(1, 15, "BKSP  ERASE", dimPal);
        write(1, 16, "F     FLASH", dimPal);
        write(1, 17, "ESC   QUIT", dimPal);

        frame.layers.clear();
        DrawLayer text{.key = "text"};
        text.size    = PixelSize{config.viewport.width, config.viewport.height};
        text.content = TileContent{.widthInTiles  = mapW,
                                   .heightInTiles = mapH,
                                   .cells         = std::span<const TileCell>(cells)};
        frame.layers.push_back(text);
        renderer.renderFrame(frame);
    });

    std::printf("Typed text — Tab, or a tap on a touchscreen, opens and closes the name field; type letters, digits, "
                "'.', '-' or space; Backspace erases; Enter saves the name, shows it under the field and closes the field. "
                "F flashes the label while the field is closed and types an F while it is open. Escape quits.\n");
    WindowedHost{loop, platform}.run();
    return 0;
}
