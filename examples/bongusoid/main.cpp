// ============================================================================================
//  Bongusoid — an Arkanoid-style brick-breaker on Polyrhythm, and the engine's broad reference example.
//
//  This is the ENTRY POINT only. As of S2 the example is MULTI-FILE — one translation unit per concern,
//  so each stays small and the audio/feel work lands on clean files:
//    • layout.h          — shared constants + the small value types (no engine deps).
//    • assets.{h,cpp}    — the loader: slice the two committed indexed PNGs, upload the palettes.
//    • game.{h,cpp}      — the simulation: board / ball / paddle, emitting a GameEvent stream each tick.
//    • audio.{h,cpp}     — (S2) chiptune SFX registered on the AudioLibrary, cued per GameEvent.
//    • feel.{h,cpp}      — (S2) tweened score popups + paddle squash, ball spin, gentle screen shake.
//    • render.{h,cpp}    — the draw step: text/HUD tile layer + the sprite layer.
//  main() below wires them together and runs the loop; it holds no game logic itself.
//
//  "Bongusoid" is an ORIGINAL homage — original art, layouts, and SFX; no Taito assets or names.
//
//  ASSET POLICY (S2): EVERY asset/routine is Embed, stated explicitly at its own call site — Bongusoid
//  sets and relies on no global default. So build/bongusoid_demo/ is the binary alone; nothing rides along.
//
// The demo never auto-launches a window; you run it yourself.
//
//  QUIT: close the window. (The game-facing quit API — RunLoop::exitRequest() plus the exitAction
//  close-out guard — exists; this demo predates it and simply doesn't wire a menu item to it.)
//
//  CI: like the other example hosts it instantiates SdlPlatform + Renderer + AudioSystem for real, so the
//  live GPU + image-load + analog-input + audio path keeps compiling/linking on every CI platform.
// ============================================================================================

#include <cstdio>
#include <exception>

#include "retropp/clock.h"           // SteadyClock
#include "retropp/engine_config.h"   // EngineConfig
#include "retropp/input.h"           // InputState
#include "retropp/input_actions.h"   // ActionMap, PadButton — the binding surface
#include "retropp/renderer.h"        // Renderer
#include "retropp/run_loop.h"        // RunLoop
#include "retropp/sdl_platform.h"    // SdlPlatform
#include "retropp/timing.h"          // TimingProfile, TickPeriodNs (Hz60)
#include "retropp/viewport.h"        // ViewportResolution
#include "retropp/windowed_host.h"   // WindowedHost

#include "assets.h"
#include "audio.h"
#include "feel.h"
#include "game.h"
#include "render.h"

int main() {
    using namespace retropp;

    // Startup configuration — a raw 640×480 viewport at 60 Hz.
    const EngineConfig config{
        .identity = {.organization = "Retro++", .application = "Bongusoid"},
        .window   = {.title = "Polyrhythm — Bongusoid (640×480, 60 Hz)"},
        .viewport = ViewportResolution{640, 480},
        .timing   = TimingProfile{TickPeriodNs::Hz60}};
    EngineConfig::setActive(config);

    // Core engine objects.
    SteadyClock clock;
    RunLoop     loop{clock};
    SdlPlatform platform;
    Renderer    renderer{platform.device(), platform.sdlWindow()};

    // The paddle vocabulary, every source per action in one row: arrows AND A/D move, X or the
    // pad's south face serves, Return/Start starts, Backspace/Select toggles fullscreen. The stick
    // and the mouse need no rows — the sim reads them raw.
    const ActionMap actions{
        {bong::Action::MoveLeft,   {SDL_SCANCODE_LEFT, SDL_SCANCODE_A, PadButton::DpadLeft}},
        {bong::Action::MoveRight,  {SDL_SCANCODE_RIGHT, SDL_SCANCODE_D, PadButton::DpadRight}},
        {bong::Action::Serve,      {SDL_SCANCODE_X, PadButton::FaceSouth}},
        {bong::Action::Start,      {SDL_SCANCODE_RETURN, PadButton::Start}},
        {bong::Action::Fullscreen, {SDL_SCANCODE_BACKSPACE, PadButton::Select}},
    };
    platform.actions(actions);

    // Load + slice the committed indexed PNGs (both Embed) and upload the palettes.
    bong::BongAssets assets;
    try {
        assets = bong::loadBongAssets(renderer);
    } catch (const std::exception& e) {
        std::printf("bongusoid: could not load assets: %s\n", e.what());
        return 1;
    }

    bong::BongGame     game;
    bong::BongRenderer bongRenderer;
    bong::BongAudio    audio;  // registers the SFX + owns the AudioSystems (after the platform: needs SDL audio)
    bong::BongFeel     feel;   // tweened popups / paddle squash / ball spin / screen shake

    loop.simTick([&](const InputState& in) {
        if (in.justPressed(bong::Action::Fullscreen))
            platform.window().fullscreen(!platform.window().fullscreen());
        game.tick(in);
        for (const bong::GameEvent& e : game.events()) {
            audio.onEvent(e.kind);  // voice each event
            feel.onEvent(e);        // and react with the game-feel layer
        }
        feel.update(game);          // accumulate ball spin from the current english
        feel.tick();                // advance tween cursors, reap finished popups
        // Audio needs no per-tick step — each AudioSystem produces on its own thread; the
        // game just cues via audio.onEvent() above.

        // The mouse drives the paddle, so a tick of play declares the OS cursor hidden while absolute
        // tracking keeps the paddle following it. A title-screen tick makes no call, and the cursor shows.
        if (game.state == bong::GameState::Playing) platform.cursorHidden();
    });
    loop.renderLoop([&] { bongRenderer.render(renderer, game, assets, feel); });

    std::printf("Bongusoid (640×480, 60 Hz) — ENTER to start; Left/Right or the mouse move the paddle, "
                "A serves; SELECT toggles fullscreen. Silver takes two hits, gold never breaks. "
                "Close the window to quit.\n");
    WindowedHost{loop, platform}.run();
    return 0;
}
