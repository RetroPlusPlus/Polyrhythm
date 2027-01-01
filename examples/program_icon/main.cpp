// Program-icon example — the picture the system shows for the running program, changed while it runs.
//
// Every second the program draws its icon, a 32 × 32 picture of a border and a diamond, in the next of six color
// pairs and hands it to platform.window().icon(...): the Dock tile shows it on macOS, the window and its taskbar
// button on Windows, the window on Linux. The window draws what platform.window().icon() reads, at four times its
// size, with the name of what it shows beneath it.
//
// R hands over the empty icon, Icon{}, which puts the program's own back: on Linux and Windows the icon the example
// declares (examples/program_icon/icon.png, the first pair), which the window shows from its first frame; on macOS
// the application's own in the Dock. The program's own stays until R again, which returns to the colors. A system
// that refuses a picture keeps the icon it shows — a Wayland compositor without the toplevel-icon protocol, and a
// phone, where the program's icon is the launcher's or the home screen's — and the window says so.
//
// N, or a tap on a touchscreen, steps through the two icons the example declares by name (ALTERNATE_ICONS:
// purple.png and red.png, drawn in the second and third pairs) and back to the program's own, with
// platform.window().icon("purple"), icon("red") and icon(Icon{}). A named icon shows where the pictures do on the
// desktop; on Android on the launcher and the program's card among the recent apps, which follow within about two
// seconds while the program keeps running; on iOS on the home screen, with the system's alert for each change. The
// window reads icon() every tick — on iOS it names the new icon once the player dismisses the alert — and draws a
// named icon in its pair, with its name beneath. The colors stop while a named icon shows, and the program's own
// stays until the next second's pair. A phone refuses every picture, so there the names are what a tap changes, and
// the icon the system kept from the last run shows from the first tick.
//
//   R        the program's own icon / the colors again
//   N, tap   the next named icon
//   Escape   quit

#include <array>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <SDL3/SDL.h>

#include "retropp/asset_policy.h"
#include "retropp/clock.h"
#include "retropp/draw_state.h"
#include "retropp/engine_config.h"
#include "retropp/icon.h"
#include "retropp/input.h"
#include "retropp/input_actions.h"
#include "retropp/palette.h"
#include "retropp/raster_content.h"
#include "retropp/renderer.h"
#include "retropp/run_loop.h"
#include "retropp/sdl_platform.h"
#include "retropp/viewport.h"
#include "retropp/window.h"
#include "retropp/windowed_host.h"

namespace {

using namespace retropp;

constexpr int kViewW   = 384;
constexpr int kViewH   = 256;
constexpr int kTile    = 8;
constexpr int kGlyphPx = 16;

constexpr int kCells  = 32;                       // the icon is 32 × 32
constexpr int kShown  = kCells * 4;               // the window draws it at four times its size
constexpr int kShownX = (kViewW - kShown) / 2;
constexpr int kShownY = 48;
constexpr int kPlate  = kShown + 2 * kTile;       // the plate behind it, a tile wider on every side

struct Pair {
    Rgba8            rim;
    Rgba8            diamond;
    std::string_view name;
};

// The six color pairs; the first is the one examples/program_icon/icon.png is drawn in (make_icon.py).
constexpr std::array<Pair, 6> kPairs{{
    {.rim = {.r = 0x0F, .g = 0x5E, .b = 0x63}, .diamond = {.r = 0xFF, .g = 0x6F, .b = 0x59},
     .name = "BLUE GREEN AND ORANGE"},
    {.rim = {.r = 0x4A, .g = 0x1F, .b = 0x5C}, .diamond = {.r = 0xB8, .g = 0xE0, .b = 0x3C},
     .name = "PURPLE AND LIGHT GREEN"},
    {.rim = {.r = 0x9E, .g = 0x1B, .b = 0x32}, .diamond = {.r = 0x9F, .g = 0xE2, .b = 0xF5},
     .name = "RED AND LIGHT BLUE"},
    {.rim = {.r = 0x1F, .g = 0x5C, .b = 0x2E}, .diamond = {.r = 0xFF, .g = 0xC2, .b = 0x3D},
     .name = "GREEN AND YELLOW"},
    {.rim = {.r = 0x2B, .g = 0x2D, .b = 0x8C}, .diamond = {.r = 0xFF, .g = 0x8F, .b = 0xC7},
     .name = "BLUE AND PINK"},
    {.rim = {.r = 0x2A, .g = 0x2A, .b = 0x2E}, .diamond = {.r = 0x3D, .g = 0xE0, .b = 0xD0},
     .name = "GRAY AND BLUE GREEN"},
}};

// The icon in one pair: a two-pixel border, a centered diamond and a transparent ground, the picture make_icon.py
// draws.
[[nodiscard]] Icon drawIcon(const Pair& pair) {
    Icon icon{.width  = kCells,
              .height = kCells,
              .pixels = std::vector<Rgba8>(static_cast<std::size_t>(kCells) * kCells,
                                           Rgba8{.r = 0, .g = 0, .b = 0, .a = 0})};
    for (int y = 0; y < kCells; ++y) {
        for (int x = 0; x < kCells; ++x) {
            Rgba8& px = icon.pixels[static_cast<std::size_t>(y) * kCells + static_cast<std::size_t>(x)];
            if (x < 2 || y < 2 || x >= kCells - 2 || y >= kCells - 2) {
                px = pair.rim;
            } else if (std::abs(x + 0.5 - kCells / 2.0) + std::abs(y + 0.5 - kCells / 2.0) <= 12.0) {
                px = pair.diamond;
            }
        }
    }
    return icon;
}

// An icon's pixels as the bytes a raster layer reads: red, green, blue, alpha.
[[nodiscard]] std::vector<std::uint8_t> rasterBytes(const Icon& icon) {
    std::vector<std::uint8_t> bytes;
    bytes.reserve(icon.pixels.size() * 4);
    for (const Rgba8& px : icon.pixels) bytes.insert(bytes.end(), {px.r, px.g, px.b, px.a});
    return bytes;
}

// The font's cell for a character: digits, then capitals; 36 is a space.
[[nodiscard]] std::size_t glyphCell(char ch) {
    if (ch >= '0' && ch <= '9') return static_cast<std::size_t>(ch - '0');
    if (ch >= 'A' && ch <= 'Z') return static_cast<std::size_t>(10 + (ch - 'A'));
    return 36;
}

// One line of text centered across the picture at `y`; `keyPrefix` gives each glyph slot a stable key.
void writeCentered(std::vector<Sprite>& out, const AtlasManifest& font, PaletteId palette, int y,
                   std::string_view text, std::string_view keyPrefix) {
    const int x = (kViewW - static_cast<int>(text.size()) * kGlyphPx) / 2;
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (glyphCell(text[i]) == 36) continue;
        out.push_back(Sprite{.key     = std::string(keyPrefix) + std::to_string(i),
                             .x       = x + static_cast<int>(i) * kGlyphPx,
                             .y       = y,
                             .size    = AssetDimensions{.width = kGlyphPx, .height = kGlyphPx},
                             .atlas   = font.atlasId,
                             .tile    = static_cast<std::uint16_t>(font[glyphCell(text[i])].tile),
                             .palette = palette});
    }
}

// An icon the example declares by name (ALTERNATE_ICONS) and the pair its file is drawn in (make_icon.py).
struct Named {
    std::string_view name;
    std::size_t      pair;
};
constexpr std::array<Named, 2> kNamed{{{.name = "purple", .pair = 1}, {.name = "red", .pair = 2}}};

// A name as the font writes it, in capitals.
[[nodiscard]] std::string capitals(std::string_view name) {
    std::string out(name);
    for (char& ch : out) ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
    return out;
}

enum class Action : std::uint8_t { Own, Named, Quit };

}  // namespace

int main() {
    const EngineConfig config{.identity     = {.organization = "Retro++", .application = "ProgramIcon"},
                              .window       = {.title = "Polyrhythm — program icon"},
                              .viewport     = ViewportResolution{.width = kViewW, .height = kViewH},
                              .enhancements = {.windowScale = 2}};
    EngineConfig::setActive(config);

    SteadyClock clock;
    RunLoop     loop{clock};
    SdlPlatform platform;
    Renderer    renderer{platform.device(), platform.sdlWindow()};
    platform.actions(ActionMap{{Action::Own, {SDL_SCANCODE_R}},
                               {Action::Named, {SDL_SCANCODE_N, Gesture::Tap}},
                               {Action::Quit, {SDL_SCANCODE_ESCAPE}}});

    const AtlasManifest font = renderer.loadAtlas(
        "examples/program_icon/assets/art/font.png", AssetDimensions{.width = kGlyphPx, .height = kGlyphPx},
        ContentKind::Tileset, ReadOrder::LeftRightThenDown, 64, TransparentIndices::None, 0, AssetPolicy::Embed);
    const PaletteId text = renderer.loadPaletteImage("examples/program_icon/assets/palettes/font.png",
                                                     ReadOrder::LeftRightThenDown, 0, AssetPolicy::Embed);

    // The backdrop, with a lighter plate behind the icon so its transparent ground reads.
    const std::array<std::uint8_t, kTile * kTile> blank{};
    const AtlasId                                 ground = renderer.uploadAtlas(blank.data(), kTile, kTile).atlasId;
    const std::array<Rgba8, 1>                    backdropColor{{Rgba8{.r = 18, .g = 20, .b = 28}}};
    const std::array<Rgba8, 1>                    plateColor{{Rgba8{.r = 44, .g = 48, .b = 60}}};
    const PaletteId backdrop = renderer.uploadPalette(std::span<const Rgba8>(backdropColor));
    const PaletteId plate    = renderer.uploadPalette(std::span<const Rgba8>(plateColor));
    constexpr int   kMapW    = kViewW / kTile;
    std::vector<TileCell> cells(static_cast<std::size_t>(kMapW) * (kViewH / kTile),
                                TileCell{.atlas = ground, .tile = 0, .palette = backdrop});
    for (int ty = (kShownY - kTile) / kTile; ty < (kShownY - kTile + kPlate) / kTile; ++ty) {
        for (int tx = (kShownX - kTile) / kTile; tx < (kShownX - kTile + kPlate) / kTile; ++tx) {
            cells[static_cast<std::size_t>(ty) * kMapW + static_cast<std::size_t>(tx)].palette = plate;
        }
    }

    std::vector<Icon> pictures;
    for (const Pair& pair : kPairs) pictures.push_back(drawIcon(pair));
    const std::uint64_t ticksPerPair = config.timing.ticksForDuration(std::chrono::seconds{1});
    constexpr std::size_t kNone      = kPairs.size();

    bool        own     = false;  // the program's own icon, until R again
    bool        refused = false;  // the system kept its icon when handed a picture
    std::size_t handed  = kNone;  // the pair last handed over
    std::string shownName;        // what the window's icon is, in words
    Icon        shown;            // what platform.window().icon() reads
    Icon        drawn;            // the picture the window draws: the one shown, or a named icon's pair
    std::vector<std::uint8_t> raster;
    std::uint64_t             generation = 0;

    // The named icon last asked for: 0 the program's own, then kNamed's in order. It starts at the one that shows —
    // on a phone the icon the system kept from the last run.
    std::size_t named = 0;
    for (std::size_t i = 0; i < kNamed.size(); ++i) {
        if (platform.window().icon().name == kNamed[i].name) named = i + 1;
    }

    // Reads the icon the system shows into the picture the window draws and the name beneath it. A named icon
    // carries no pixels, so the window draws the pair its file is drawn in.
    const auto readShown = [&] {
        shown     = platform.window().icon();
        drawn     = shown;
        shownName = "THE PROGRAMS OWN";
        for (std::size_t i = 0; i < pictures.size(); ++i) {
            if (shown == pictures[i]) shownName = kPairs[i].name;
        }
        for (const Named& icon : kNamed) {
            if (shown.name == icon.name) {
                drawn     = pictures[icon.pair];
                shownName = capitals(icon.name);
            }
        }
        raster = rasterBytes(drawn);
        ++generation;
    };
    // Hands one pair's picture to the window. A system that refuses it leaves icon() as it was.
    const auto hand = [&](std::size_t pair) {
        platform.window().icon(pictures[pair]);
        handed  = pair;
        refused = platform.window().icon() != pictures[pair];
        readShown();
    };
    readShown();  // on Linux and Windows the declared icon, shown from the first frame

    loop.simTick([&](const InputState& in) {
        const std::size_t due = (loop.tickCount() / ticksPerPair) % kPairs.size();
        if (in.justPressed(Action::Quit)) loop.exitRequest();
        if (in.justPressed(Action::Own)) {
            own   = !own || named != 0;  // while a named icon shows, R puts the program's own back
            named = 0;
            if (own) {
                platform.window().icon(Icon{});
            } else {
                refused = false;  // the colors again, from the pair the second names
                handed  = kNone;
            }
        }
        if (in.justPressed(Action::Named)) {
            named = (named + 1) % (kNamed.size() + 1);  // the program's own, purple, red, the program's own
            if (named == 0) {
                platform.window().icon(Icon{});
                handed = due;  // the program's own until the next second's pair
            } else {
                platform.window().icon(kNamed[named - 1].name);
            }
        }
        if (platform.window().icon() != shown) readShown();
        if (!own && !refused && named == 0 && shown.name.empty() && due != handed) hand(due);
    });

    FrameDrawState frame;
    loop.renderLoop([&] {
        std::vector<Sprite> words;
        writeCentered(words, font, text, 12, "PROGRAM ICON", "title");
        writeCentered(words, font, text, kShownY + kPlate, shownName, "shown");
        const std::string_view keys = refused                  ? "THE SYSTEM KEPT ITS OWN"
                                      : own && named == 0      ? "R  THE COLORS AGAIN"
                                                               : "R  THE PROGRAMS OWN";
        writeCentered(words, font, text, kViewH - 40, keys, "keys");
        writeCentered(words, font, text, kViewH - 20, "N  THE NEXT NAMED ICON", "named");

        frame.layers.clear();
        frame.layers.push_back({.key     = "backdrop",
                                .z       = 0,
                                .size    = {.width = kViewW, .height = kViewH},
                                .content = TileContent{.widthInTiles  = kMapW,
                                                       .heightInTiles = kViewH / kTile,
                                                       .cells         = std::span<const TileCell>(cells)}});
        if (!raster.empty()) {
            frame.layers.push_back({.key     = "icon",
                                    .z       = 1,
                                    .size    = {.width = kViewW, .height = kViewH},
                                    .scroll  = {.x = -kShownX, .y = -kShownY},
                                    .content = RasterContent{.pixels     = raster,
                                                             .width      = drawn.width,
                                                             .height     = drawn.height,
                                                             .format     = RasterPixelFormat::Rgba8888,
                                                             .fit        = {.width = kShown, .height = kShown},
                                                             .generation = generation}});
        }
        frame.layers.push_back({.key     = "words",
                                .z       = 2,
                                .size    = {.width = kViewW, .height = kViewH},
                                .content = SpriteContent{.sprites = std::span<const Sprite>(words)}});
        renderer.renderFrame(frame);
    });

    std::printf(
        "Program icon: every second the program's icon changes to the next of six color pairs — the Dock tile on\n"
        "macOS, the window and its taskbar button on Windows, the window on Linux — and the window draws the icon\n"
        "the system shows. R puts the program's own icon back, and R again returns to the colors. N, or a tap on a\n"
        "touchscreen, steps through the icons the program declares by name, purple and red, and the program's own —\n"
        "on Android the launcher's icon and the recents card, on iOS the home screen's, with the system's alert.\n"
        "Escape quits.\n\n");

    WindowedHost{loop, platform}.run();
    return 0;
}
