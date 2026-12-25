// Late-frame example — a square crossing the screen one pixel a tick, placed at the time the display shows each
// frame.
//
// The windowed host renders one frame per refresh of the display and places the square at the time that frame is
// shown. Each frame takes the drawable it is drawn into before input is sampled, and at most one finished frame
// waits for the screen, so the square's step is the display's period every frame.
//
// The program runs for twenty seconds and closes itself. Given a file path as its argument, it writes one line a
// frame, stamped at the start of the render callback:
//
//   t_ms,tick,subTick,composeMs,presentMs,presented
//
// `tick + subTick` is where the frame placed the world, in ticks; its difference from the line before is the
// frame's rendered step. An even step is the refresh period over the tick period: 0.995 ticks at 60 Hz with the
// Game Boy profile, 0.50 at 120 Hz. At exit it prints the frame count and, over the frames after the first second
// and a half (the window opening), the longest frame interval, the longest present, the largest step and how many
// steps were over 1.3 ticks. The largest step reads the even step.

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <span>
#include <vector>

#include "retropp/clock.h"
#include "retropp/draw_state.h"
#include "retropp/engine_config.h"
#include "retropp/frame_timing.h"
#include "retropp/palette.h"
#include "retropp/renderer.h"
#include "retropp/run_loop.h"
#include "retropp/sdl_platform.h"
#include "retropp/windowed_host.h"

using namespace retropp;

int main(int argc, char** argv) {
    std::FILE* log = nullptr;
    if (argc >= 2) {
        log = std::fopen(argv[1], "w");
        if (!log) {
            std::fprintf(stderr, "late_frame: cannot open %s for writing\n", argv[1]);
            return 1;
        }
    }

    EngineConfig::setActive({.identity     = {.organization = "Retro++", .application = "LateFrame"},
                             .window       = {.title = "late frame"},
                             .viewport     = ViewportResolution::GameBoy,
                             .timing       = TimingProfile::GameBoy,
                             .enhancements = {.windowScale = 4}});
    SteadyClock clock;
    RunLoop     loop{clock};
    SdlPlatform platform;
    Renderer    renderer{platform.device(), platform.sdlWindow()};

    const std::array<std::uint8_t, 64> blank{};
    std::array<std::uint8_t, 64>       solid{};
    solid.fill(1);
    const std::array<Rgba8, 2>  colors{{{235, 235, 235}, {20, 20, 20}}};
    const PaletteId             palette = renderer.uploadPalette(std::span<const Rgba8>(colors));
    const AtlasId               ground  = renderer.uploadAtlas(blank.data(), 8, 8).atlasId;
    const AtlasId               square  = renderer.uploadAtlas(solid.data(), 8, 8).atlasId;
    const std::vector<TileCell> cells(20 * 18, TileCell{.atlas = ground, .tile = 0, .palette = palette});

    // One pixel a tick, from x = 8 to x = 136 and back.
    int x = 8, direction = 1;
    loop.simTick([&](const InputState&) {
        x += direction;
        if (x == 136 || x == 8) direction = -direction;
    });

    struct Row {
        double ms;
        double ticks;
        double presentMs;
    };
    std::vector<Row> rows;
    const auto       start = clock.now();
    if (log) std::fprintf(log, "t_ms,tick,subTick,composeMs,presentMs,presented\n");
    loop.renderLoop([&] {
        const double ms = std::chrono::duration<double, std::milli>(clock.now() - start).count();
        if (ms > 20000.0) {
            loop.exitRequest();
            return;
        }
        const std::array<Sprite, 1> sprites{
            Sprite{.key = "square", .x = x, .y = 64, .atlas = square, .tile = 0, .palette = palette}};
        FrameDrawState frame;
        frame.layers.push_back({.key     = "ground",
                                .z       = 0,
                                .size    = {160, 144},
                                .content = TileContent{.widthInTiles = 20, .heightInTiles = 18, .cells = cells}});
        frame.layers.push_back(
            {.key = "square", .z = 1, .size = {160, 144}, .content = SpriteContent{.sprites = sprites}});
        renderer.renderFrame(frame);
        const FrameTiming timing = frameTiming();
        const auto&       phase  = renderer.renderStats().lastFrame;
        if (log) {
            std::fprintf(log, "%.3f,%llu,%.4f,%.3f,%.3f,%d\n", ms, static_cast<unsigned long long>(timing.tick),
                         timing.subTick, phase.composeMs, phase.presentMs, phase.presented ? 1 : 0);
        }
        rows.push_back({.ms        = ms,
                        .ticks     = static_cast<double>(timing.tick) + timing.subTick,
                        .presentMs = phase.presentMs});
    });

    std::printf("late frame — a square crossing the screen one pixel a tick for twenty seconds%s\n",
                log ? ", one line a frame to the log" : "");
    WindowedHost{loop, platform}.run();
    if (log) std::fclose(log);

    double longest = 0, largest = 0, present = 0;
    int    hops = 0;
    for (std::size_t i = 1; i < rows.size(); ++i) {
        if (rows[i - 1].ms < 1500.0) continue;  // the first second and a half is the window opening
        longest = std::max(longest, rows[i].ms - rows[i - 1].ms);
        present = std::max(present, rows[i].presentMs);
        const double step = rows[i].ticks - rows[i - 1].ticks;
        largest = std::max(largest, step);
        if (step > 1.3) ++hops;
    }
    std::printf("%zu frames, longest %.1f ms, longest present %.1f ms, largest step %.2f ticks, steps over 1.3: %d\n",
                rows.size(), longest, present, largest, hops);
    return 0;
}
