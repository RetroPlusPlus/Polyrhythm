// Background example — a running machine across the program leaving the screen and coming back.
//
// A cartridge runs on a machine of its own thread, its picture filling the window: each frame it counts
// one, stores the count in its battery-backed RAM, and sets the screen's color from it, so the picture
// changes color every frame. Once a second the program prints its uptime, the loop's tick count and the
// cartridge's frame count. On the desktop the three climb together for as long as the window is open.
//
// On Android, when the program leaves the screen — Home, another app, the screen locking — the platform
// parks the machine and writes its battery save, then runs the suspend action, which prints the frame it
// left at. Nothing steps while the program is away: no line is printed, and the tick and frame counts
// hold. When it returns, the resume action prints the frame it came back at — the same one — pauses the
// cartridge and shows the pause screen: the held picture dimmed, two bars over it. A press of Enter, Space,
// a pad's Start or its A button lifts the pause, and the cartridge steps on at the hardware's rate from the
// first second, with no burst of frames to catch up on the time away. Closing the program prints the frame it
// closed at.

#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <span>
#include <string>
#include <vector>

#include "retropp/clock.h"
#include "retropp/draw_state.h"
#include "retropp/engine_config.h"
#include "retropp/input_actions.h"
#include "retropp/memory_region.h"
#include "retropp/palette.h"
#include "retropp/renderer.h"
#include "retropp/run_loop.h"
#include "retropp/sdl_platform.h"
#include "retropp/vm.h"
#include "retropp/windowed_host.h"

using namespace retropp;

namespace {

// The cartridge's program, at $0150. Each VBlank wakes it from halt: it adds one to the 16-bit frame
// count at $FF80-$FF81, stores the low byte as the first byte of its battery-backed RAM, and writes the
// count into the first color of background palette 0 — the color of the whole screen, since every tile
// is blank.
constexpr const char* kCartridgeSource = R"(
    ld a, $0A
    ld [$0000], a       ; unlock the cartridge's RAM
    ld a, $01
    ldh [$FFFF], a      ; IE: VBlank only
    xor a
    ldh [$FF80], a      ; the frame count, low byte
    ldh [$FF81], a      ; the frame count, high byte
    ldh [$FF0F], a
    ei
loop:
    halt
    nop
    ldh a, [$FF80]
    inc a
    ldh [$FF80], a
    jr nz, store
    ldh a, [$FF81]
    inc a
    ldh [$FF81], a
store:
    ldh a, [$FF80]
    ld [$A000], a       ; the battery's first byte
    ld b, a
    ld a, $80
    ldh [$FF68], a      ; BCPS: palette 0, color 0, advancing
    ld a, b
    ldh [$FF69], a      ; the color's low byte
    ldh [$FF69], a      ; and its high byte
    jr loop
)";

// The authored cartridge: CGB-flagged, an MBC3 with 8 KiB of battery-backed RAM, the entry jumping to the
// program, the VBlank vector returning.
std::vector<std::uint8_t> cartridge(Vm& assembler) {
    std::vector<std::uint8_t> rom(0x8000, 0x00);
    rom[0x0143] = 0x80;  // CGB-flagged, so a Color machine boots it in CGB mode
    rom[0x0147] = 0x13;  // MBC3 + RAM + battery
    rom[0x0148] = 0x00;  // 32 KiB
    rom[0x0149] = 0x02;  // 8 KiB of RAM
    rom[0x0040] = 0xD9;  // VBlank vector: reti
    rom[0x0100] = 0x00;  // entry: nop
    rom[0x0101] = 0xC3;
    rom[0x0102] = 0x50;
    rom[0x0103] = 0x01;  // jp $0150
    const std::vector<std::uint8_t> code = assembler.assemble(kCartridgeSource);
    std::copy(code.begin(), code.end(), rom.begin() + 0x150);
    return rom;
}

struct Places {
    MemoryRegion frames;
};

enum class Act : std::uint8_t { Resume };

}  // namespace

int main() {
    EngineConfig::setActive({.identity     = {.organization = "Retro++", .application = "Background"},
                             .window       = {.title = "background"},
                             .viewport     = ViewportResolution::GameBoy,
                             .timing       = TimingProfile::GameBoyColor,
                             .enhancements = {.windowScale = 4}});
    SteadyClock clock;
    RunLoop     loop{clock};
    SdlPlatform platform;
    Renderer    renderer{platform.device(), platform.sdlWindow()};

    platform.actions(ActionMap{
        {Act::Resume, {SDL_SCANCODE_RETURN, SDL_SCANCODE_SPACE, PadButton::Start, PadButton::FaceLabelA}},
    });

    Vm machine{VMPlatform::GameBoyColor, VmConfig{.key = "background", .video = true}};
    machine.hostRom(cartridge(machine));
    const RegionMapId<Places> places = machine.registerRegions(
        regions(region(&Places::frames, MemoryRegion{.at = 0xFF80, .size = 2, .count = 1}, "frames")));
    const auto frames = [&] {
        const std::vector<std::uint8_t> bytes = machine.read(places, &Places::frames, 0);
        return static_cast<unsigned>(bytes.at(0) | (bytes.at(1) << 8));
    };

    // The pause screen's art: a black ground behind the picture, and an 8×8 white tile the two bars are
    // built from.
    const std::array<std::uint8_t, 64> blank{};
    std::array<std::uint8_t, 64>       solid{};
    solid.fill(1);
    const std::array<Rgba8, 2>  black{{{0, 0, 0}, {0, 0, 0}}};
    const std::array<Rgba8, 2>  white{{{0, 0, 0}, {245, 245, 245}}};
    const PaletteId             blackPalette = renderer.uploadPalette(std::span<const Rgba8>(black));
    const PaletteId             whitePalette = renderer.uploadPalette(std::span<const Rgba8>(white));
    const AtlasId               groundTile   = renderer.uploadAtlas(blank.data(), 8, 8).atlasId;
    const AtlasId               barTile      = renderer.uploadAtlas(solid.data(), 8, 8).atlasId;
    const std::vector<TileCell> ground(20 * 18, TileCell{.atlas = groundTile, .tile = 0, .palette = blackPalette});
    std::vector<Sprite>         bars;
    for (int bar = 0; bar < 2; ++bar) {
        for (int row = 0; row < 3; ++row) {
            bars.push_back(Sprite{.key     = "bar-" + std::to_string(bar) + "-" + std::to_string(row),
                                  .x       = 68 + bar * 16,
                                  .y       = 60 + row * 8,
                                  .atlas   = barTile,
                                  .tile    = 0,
                                  .palette = whitePalette});
        }
    }

    // The two moments the program leaves the screen and comes back. When the suspend action runs, the
    // machine is parked and its battery save is on disk; the resume action holds the cartridge until a
    // press.
    bool paused = false;
    platform.suspendAction([&] { std::printf("leaving the screen at frame %u\n", frames()); });
    platform.resumeAction([&] {
        std::printf("back at frame %u\n", frames());
        machine.speed(0, 1);
        paused = true;
    });
    loop.exitAction([&] {
        std::printf("closing at frame %u\n", frames());
        return ExitVerdict::Proceed;
    });

    const auto start     = clock.now();
    auto       lastPrint = start;
    loop.simTick([&](const InputState& input) {
        if (paused && input.justPressed(Act::Resume)) {
            machine.speed(1, 1);
            paused = false;
        }
        const auto now = clock.now();
        if (now - lastPrint >= std::chrono::seconds{1}) {
            lastPrint = now;
            std::printf("uptime %lld s, tick %llu, frame %u\n",
                        static_cast<long long>(std::chrono::duration_cast<std::chrono::seconds>(now - start).count()),
                        static_cast<unsigned long long>(loop.tickCount()), frames());
        }
    });

    FrameDrawState frame;
    loop.renderLoop([&] {
        frame.layers.clear();
        frame.layers.push_back({.key     = "ground",
                                .z       = 0,
                                .size    = {160, 144},
                                .content = TileContent{.widthInTiles = 20, .heightInTiles = 18, .cells = ground}});
        frame.layers.push_back(
            {.key = "picture", .z = 1, .size = {160, 144}, .alpha = paused ? 0.5f : 1.0f, .content = machine.video()});
        if (paused) {
            frame.layers.push_back({.key = "pause", .z = 2, .size = {160, 144}, .content = SpriteContent{.sprites = bars}});
        }
        renderer.renderFrame(frame);
    });

    std::printf("background — a cartridge on its own thread; leave the screen and come back\n");
    machine.run();
    WindowedHost{loop, platform}.run();
    machine.stop();
    return 0;
}
