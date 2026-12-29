// The virtual controls: touch areas as buttons, a D-pad and a stick, placed in the canvas by the arrangement its shape
// selects, read by the rows of the map that name them and drawn as one sprite layer.
//
// VirtualControlsPlacement pins where a control sits: the nine anchors as points of the canvas or of the picture, the
// offset from them, the landscape place on a wide canvas and the portrait place on a tall or square one, the scale
// about the center, and the Game Boy and SNES presets on the emulator's two canvases.
//
// VirtualControlsShapes pins what a control contains and what a finger on it drives, on the pure sampler: a disc, a
// pill and a rectangle; the D-pad's eight sectors and its dead center; the stick's offset over its radius.
//
// VirtualControlsLook pins the engine's drawing, on the pure rasterizer: a disc's body, rim and see-through corners;
// the label glyphs; the D-pad's arms with their arrows; a control drawn at its scaled size.
//
// VirtualControlsSdl drives an input-only SdlPlatform on SDL's dummy video driver with the canvas published through the
// output channel and the preset's rows in the map: a finger on a control holds the action its row names and a finger
// beside them holds nothing; the D-pad's diagonals and vector; a finger sliding from one button onto another; the
// stick's finger kept past the rim and its vector through the platform's stick response; a control's finger driving no
// gesture while it stays in touches() and is the pointer; the mouse under each visibility; the keyboard's slot; the
// arrangement following the published canvas; a control named in two rows holding both actions, and one row unbound;
// a key or a part no control has holding nothing; a stick direction against its row's threshold; the preset's rows as
// the rows a hand writes; a direction tagged as a component contributing on its axis.
//
// VirtualControlsDraw reads the layer draw() appends and the pixels it puts on the output through a windowless
// Renderer, whose canvas is the picture's own rect. Device-backed — a GPU device, no display — like the other capture
// cases; the one skip is Windows on ARM.
//
// VirtualControlsAndroid asserts the screen's answer — the Game Boy preset below the picture on a portrait screen and
// beside it once the screen turns — which exists on Android alone; on the desktop the window is not the screen, and the
// case skips.
#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <thread>
#include <vector>

#include <SDL3/SDL.h>

#include "retropp/analog_response.h"
#include "retropp/draw_state.h"
#include "retropp/engine_config.h"
#include "retropp/frame_timing.h"
#include "retropp/geometry.h"
#include "retropp/input.h"
#include "retropp/input_actions.h"
#include "retropp/output.h"
#include "retropp/output_rect.h"
#include "retropp/renderer.h"
#include "retropp/sdl_platform.h"
#include "retropp/viewport.h"
#include "retropp/virtual_controls.h"
#include "retropp/window.h"
#include "src/control_glyphs.h"
#include "src/control_sampling.h"
#include "src/sdl_platform_testing.h"

namespace retropp {
namespace {

using namespace std::chrono_literals;

// A game's actions, for the presets and the rows to bind.
enum class Pad : std::uint8_t {
    Up, Down, Left, Right, A, B, Select, Start, Move, Tap, Jump, Fire,
    RotateClockwise, Confirm, SoftDrop, MenuDown, Climb,
};

constexpr PixelSize kGbc{160, 144};
constexpr PixelSize kSnes{256, 224};

// The emulator's two canvases under Canvas::Output with the Game Boy Color picture: portrait and landscape.
constexpr IntRect kPortrait{0, 0, 160, 296};
constexpr IntRect kLandscape{-90, 0, 340, 144};

VirtualControlPreset gameBoyPad() {
    return presets::gameBoy({.up     = Pad::Up,
                             .down   = Pad::Down,
                             .left   = Pad::Left,
                             .right  = Pad::Right,
                             .a      = Pad::A,
                             .b      = Pad::B,
                             .select = Pad::Select,
                             .start  = Pad::Start});
}

VirtualControlPreset stickPad() { return presets::stick({.move = Pad::Move, .a = Pad::Jump, .b = Pad::Fire}); }

// The center of the control keyed `key` on `canvas`.
Vec2i centerOf(const VirtualControls& pad, const char* key, IntRect canvas, PixelSize picture = kGbc) {
    const AnyVirtualControl* control = pad.find(key);
    if (control == nullptr) {
        ADD_FAILURE() << "no control keyed " << key;
        return Vec2i{};
    }
    return detail::placeControl(detail::placeOf(*control, detail::arrangementFor(canvas)), canvas, picture);
}

Vec2i plus(Vec2i a, int dx, int dy) { return Vec2i{a.x + dx, a.y + dy}; }

// ── VirtualControlsPlacement ────────────────────────────────────────────────────────────────────────────────

TEST(VirtualControlsPlacement, TheNineAnchorsArePointsOfTheCanvas) {
    struct Case {
        ControlAnchor anchor;
        Vec2i         point;
    };
    for (const Case c : {Case{ControlAnchor::TopLeft, {-90, 0}}, Case{ControlAnchor::Top, {80, 0}},
                         Case{ControlAnchor::TopRight, {250, 0}}, Case{ControlAnchor::Left, {-90, 72}},
                         Case{ControlAnchor::Center, {80, 72}}, Case{ControlAnchor::Right, {250, 72}},
                         Case{ControlAnchor::BottomLeft, {-90, 144}}, Case{ControlAnchor::Bottom, {80, 144}},
                         Case{ControlAnchor::BottomRight, {250, 144}}}) {
        EXPECT_EQ(detail::placeControl(ControlPlace{.anchor = c.anchor}, kLandscape, kGbc), c.point)
            << "anchor " << static_cast<int>(c.anchor);
    }
}

TEST(VirtualControlsPlacement, AnOffsetMovesTheCenterFromTheAnchor) {
    EXPECT_EQ(detail::placeControl(ControlPlace{.anchor = ControlAnchor::BottomRight, .offset = {-25, -81}}, kPortrait,
                                   kGbc),
              (Vec2i{135, 215}));
    EXPECT_EQ(detail::placeControl(ControlPlace{.anchor = ControlAnchor::Left, .offset = {45, 0}}, kLandscape, kGbc),
              (Vec2i{-45, 72}));
}

TEST(VirtualControlsPlacement, AnchorToPictureReadsThePicturesRect) {
    const ControlPlace place{.anchor = ControlAnchor::BottomLeft, .to = AnchorTo::Picture, .offset = {28, 14}};
    EXPECT_EQ(detail::placeControl(place, kPortrait, kGbc), (Vec2i{28, 158}));
    EXPECT_EQ(detail::placeControl(place, kLandscape, kGbc), (Vec2i{28, 158})) << "the picture is where it is";
}

TEST(VirtualControlsPlacement, AWideCanvasTakesLandscapeATallOrSquareOnePortrait) {
    EXPECT_TRUE(detail::arrangementFor(kLandscape));
    EXPECT_FALSE(detail::arrangementFor(kPortrait));
    EXPECT_FALSE(detail::arrangementFor(IntRect{0, 0, 200, 200}));
    const AnyVirtualControl button = VirtualButton{.key       = "a",
                                                   .landscape = {.anchor = ControlAnchor::Right},
                                                   .portrait  = {.anchor = ControlAnchor::Bottom}};
    EXPECT_EQ(detail::placeOf(button, detail::arrangementFor(kLandscape)).anchor, ControlAnchor::Right);
    EXPECT_EQ(detail::placeOf(button, detail::arrangementFor(IntRect{0, 0, 200, 200})).anchor, ControlAnchor::Bottom);
}

TEST(VirtualControlsPlacement, ScaleGrowsTheControlAboutItsCenter) {
    const Vec2i c{50, 50};
    EXPECT_TRUE(detail::shapeContains(Disc{13}, 2.0f, c, plus(c, 25, 0)));
    EXPECT_FALSE(detail::shapeContains(Disc{13}, 2.0f, c, plus(c, 27, 0)));
    EXPECT_FALSE(detail::shapeContains(Disc{13}, 1.0f, c, plus(c, 25, 0)));
    EXPECT_TRUE(detail::shapeContains(Disc{13}, 2.0f, c, plus(c, -26, 0))) << "about the center, on both sides";
}

TEST(VirtualControlsPlacement, TheGameBoyPresetSitsBelowAPortraitPictureAndBesideALandscapeOne) {
    const VirtualControls pad = gameBoyPad().layout;
    const Vec2i portraitPad   = centerOf(pad, "dpad", kPortrait);
    EXPECT_GT(portraitPad.y - 26, kGbc.height) << "the D-pad's disc below the picture";
    EXPECT_GT(centerOf(pad, "a", kPortrait).y - 13, kGbc.height);
    EXPECT_GT(centerOf(pad, "b", kPortrait).y - 13, kGbc.height);
    EXPECT_EQ(centerOf(pad, "a", kPortrait), (Vec2i{131, 215}));
    EXPECT_EQ(centerOf(pad, "b", kPortrait), (Vec2i{105, 233}));

    const Vec2i landscapePad = centerOf(pad, "dpad", kLandscape);
    EXPECT_LT(landscapePad.x + 26, 0) << "the D-pad's disc left of the picture";
    for (const char* key : {"a", "b"}) {
        const Vec2i c = centerOf(pad, key, kLandscape);
        EXPECT_GE(c.x - 13, kGbc.width) << key << " right of the picture";
        EXPECT_LE(c.x + 13, kLandscape.x + kLandscape.width) << key << " inside the canvas";
    }
}

TEST(VirtualControlsPlacement, TheSnesShouldersHangUnderThePictureInPortraitAndAtTheTopInLandscape) {
    const VirtualControls pad = presets::snes({.l = Pad::A, .r = Pad::B}).layout;
    constexpr IntRect portrait{0, 0, 256, 493};
    constexpr IntRect landscape{-135, 0, 527, 224};
    EXPECT_EQ(centerOf(pad, "l", portrait, kSnes), (Vec2i{54, 238}));
    EXPECT_EQ(centerOf(pad, "r", portrait, kSnes), (Vec2i{202, 238}));
    EXPECT_EQ(centerOf(pad, "l", landscape, kSnes), (Vec2i{-81, 14}));
    EXPECT_EQ(centerOf(pad, "r", landscape, kSnes), (Vec2i{338, 14}));
    EXPECT_EQ(centerOf(pad, "dpad", landscape, kSnes).x, -67);
    EXPECT_EQ(centerOf(pad, "x", landscape, kSnes), (Vec2i{313, 80}));
}

// ── VirtualControlsShapes ───────────────────────────────────────────────────────────────────────────────────

TEST(VirtualControlsShapes, ADiscContainsItsInteriorAndNotItsCorner) {
    const Vec2i c{0, 0};
    EXPECT_TRUE(detail::shapeContains(Disc{13}, 1.0f, c, c));
    EXPECT_TRUE(detail::shapeContains(Disc{13}, 1.0f, c, Vec2i{12, 0}));
    EXPECT_TRUE(detail::shapeContains(Disc{13}, 1.0f, c, Vec2i{8, 8}));
    EXPECT_FALSE(detail::shapeContains(Disc{13}, 1.0f, c, Vec2i{12, 12})) << "the corner of its square";
    EXPECT_FALSE(detail::shapeContains(Disc{13}, 1.0f, c, Vec2i{13, 0}));
}

TEST(VirtualControlsShapes, APillAndARectContainTheirInteriors) {
    const Vec2i c{0, 0};
    EXPECT_TRUE(detail::shapeContains(Pill{20, 8}, 1.0f, c, Vec2i{9, 0})) << "the middle of its end";
    EXPECT_FALSE(detail::shapeContains(Pill{20, 8}, 1.0f, c, Vec2i{9, 3})) << "the corner its end rounds off";
    EXPECT_FALSE(detail::shapeContains(Pill{20, 8}, 1.0f, c, Vec2i{10, 0}));
    EXPECT_TRUE(detail::shapeContains(Pill{20, 8}, 1.0f, c, Vec2i{5, -4}));
    EXPECT_TRUE(detail::shapeContains(Rect{24, 12}, 1.0f, c, Vec2i{11, 5})) << "a rectangle keeps its corner";
    EXPECT_TRUE(detail::shapeContains(Rect{24, 12}, 1.0f, c, Vec2i{-12, -6}));
    EXPECT_FALSE(detail::shapeContains(Rect{24, 12}, 1.0f, c, Vec2i{12, 0}));
    EXPECT_FALSE(detail::shapeContains(Rect{24, 12}, 1.0f, c, Vec2i{0, 6}));
}

TEST(VirtualControlsShapes, TheDpadsEightSectorsAndItsDeadCenter) {
    using D = detail::DpadDirections;
    const auto is = [](D got, bool up, bool down, bool left, bool right) {
        return got.up == up && got.down == down && got.left == left && got.right == right;
    };
    EXPECT_TRUE(is(detail::dpadDirections(Vec2i{10, 0}, 26), false, false, false, true));
    EXPECT_TRUE(is(detail::dpadDirections(Vec2i{-10, 0}, 26), false, false, true, false));
    EXPECT_TRUE(is(detail::dpadDirections(Vec2i{0, -10}, 26), true, false, false, false));
    EXPECT_TRUE(is(detail::dpadDirections(Vec2i{0, 10}, 26), false, true, false, false));
    EXPECT_TRUE(is(detail::dpadDirections(Vec2i{10, -10}, 26), true, false, false, true));
    EXPECT_TRUE(is(detail::dpadDirections(Vec2i{10, 10}, 26), false, true, false, true));
    EXPECT_TRUE(is(detail::dpadDirections(Vec2i{-10, 10}, 26), false, true, true, false));
    EXPECT_TRUE(is(detail::dpadDirections(Vec2i{-10, -10}, 26), true, false, true, false));
    EXPECT_TRUE(is(detail::dpadDirections(Vec2i{10, -3}, 26), false, false, false, true)) << "inside ±22.5°";
    EXPECT_TRUE(is(detail::dpadDirections(Vec2i{4, 4}, 26), false, false, false, false)) << "the dead center";

    // Outside the disc a finger that came down elsewhere drives nothing; the finger that came down on it does.
    const VirtualControls pad = gameBoyPad().layout;
    const Vec2i           c   = centerOf(pad, "dpad", kLandscape);
    const std::array<detail::FingerAt, 1> beside{{{.pos = plus(c, 40, 0), .id = 1, .down = true}}};
    EXPECT_FALSE(detail::sampleControls(pad, kLandscape, kGbc, beside, StickResponse{})[0].held);
    const std::array<detail::FingerAt, 1> rolled{{{.pos = plus(c, 40, 0), .id = 1, .down = true, .control = 0}}};
    EXPECT_TRUE(detail::sampleControls(pad, kLandscape, kGbc, rolled, StickResponse{})[0].right);
}

TEST(VirtualControlsShapes, TheSticksVectorIsTheOffsetOverTheRadiusClamped) {
    const VirtualControls pad = stickPad().layout;
    const Vec2i           c   = centerOf(pad, "stick", kLandscape);
    const StickResponse   identity{.deadZone = {.size = 0.0f}};
    const std::array<detail::FingerAt, 1> half{{{.pos = plus(c, 14, 0), .id = 1, .down = true, .control = 0}}};
    const detail::ControlReading at = detail::sampleControls(pad, kLandscape, kGbc, half, identity)[0];
    EXPECT_FLOAT_EQ(at.raw.x, 0.5f);
    EXPECT_FLOAT_EQ(at.vector.x, 0.5f);
    EXPECT_FLOAT_EQ(at.vector.y, 0.0f);
    const std::array<detail::FingerAt, 1> twice{{{.pos = plus(c, 0, 56), .id = 1, .down = true, .control = 0}}};
    const detail::ControlReading far = detail::sampleControls(pad, kLandscape, kGbc, twice, identity)[0];
    EXPECT_FLOAT_EQ(far.raw.y, 1.0f);
    EXPECT_FLOAT_EQ(far.vector.y, 1.0f);
}

// ── VirtualControlsLook ─────────────────────────────────────────────────────────────────────────────────────

TEST(VirtualControlsLook, ADiscRasterizesABodyARimAndTransparentCorners) {
    const detail::ControlPixels px = detail::rasterShape(Disc{13}, 1.0f);
    ASSERT_EQ(px.width, 26);
    ASSERT_EQ(px.height, 26);
    EXPECT_EQ(px.at(13, 13), 1) << "the body";
    EXPECT_EQ(px.at(0, 13), 2) << "the rim at the left edge";
    EXPECT_EQ(px.at(25, 12), 2) << "the rim at the right edge";
    EXPECT_EQ(px.at(0, 0), 0) << "a corner";
    EXPECT_EQ(px.at(25, 25), 0) << "a corner";
    // Every pixel the rasterizer draws is a pixel the hit test answers, and only those.
    for (int y = 0; y < 26; ++y) {
        for (int x = 0; x < 26; ++x) {
            EXPECT_EQ(px.at(x, y) != 0, detail::shapeContains(Disc{13}, 1.0f, Vec2i{13, 13}, Vec2i{x, y}))
                << "pixel " << x << "," << y;
        }
    }
}

TEST(VirtualControlsLook, ALabelsGlyphsAreTheGlyphSet) {
    const detail::ControlPixels px = detail::rasterGlyph(detail::controlGlyphIndex('A'));
    ASSERT_EQ(px.width, 8);
    constexpr std::array<std::uint8_t, 7> kA{0b01110, 0b10001, 0b10001, 0b11111, 0b10001, 0b10001, 0b10001};
    for (int row = 0; row < 8; ++row) {
        for (int col = 0; col < 8; ++col) {
            const bool lit = row < 7 && col >= 1 && col <= 5 &&
                             ((kA[static_cast<std::size_t>(row)] >> (5 - col)) & 1) != 0;
            EXPECT_EQ(px.at(col, row), lit ? 3 : 0) << "row " << row << ", column " << col;
        }
    }
    EXPECT_EQ(detail::controlGlyphIndex('a'), detail::kControlGlyphCount) << "a lowercase letter is a blank";
    EXPECT_EQ(detail::controlGlyphIndex('7'), 33u);
}

TEST(VirtualControlsLook, TheDpadRasterizesFourArmsWithArrowsOnADisc) {
    const detail::ControlPixels disc = detail::rasterDpadDisc(26);
    EXPECT_EQ(disc.at(26, 26), 2) << "the cross's middle";
    EXPECT_EQ(disc.at(26, 4), 1) << "the disc's body above the middle";
    const std::array<detail::ControlPixels, 4> arms = detail::rasterDpadArms(26, 1.0f);
    const detail::ControlPixels& up    = arms[0];
    const detail::ControlPixels& down  = arms[1];
    const detail::ControlPixels& left  = arms[2];
    const detail::ControlPixels& right = arms[3];
    ASSERT_EQ(up.width, 16);
    EXPECT_EQ(up.at(8, 0), 2) << "the arm's end";
    EXPECT_EQ(up.at(8, 3), 2) << "above the tip";
    EXPECT_EQ(up.at(8, 4), 3) << "the arrow's tip, 4 pixels in";
    EXPECT_EQ(up.at(7, 4), 3);
    EXPECT_EQ(up.at(6, 4), 2) << "the tip is two pixels wide";
    EXPECT_EQ(up.at(3, 9), 3) << "the base, 10 pixels wide";
    EXPECT_EQ(up.at(12, 9), 3);
    EXPECT_EQ(up.at(2, 9), 2);
    EXPECT_EQ(up.at(8, 10), 2) << "behind the base";
    EXPECT_EQ(down.at(8, 11), 3) << "the down arm's tip, 4 pixels in from its end";
    EXPECT_EQ(down.at(8, 12), 2);
    EXPECT_EQ(left.at(4, 8), 3) << "the left arm's tip";
    EXPECT_EQ(right.at(11, 8), 3) << "the right arm's tip";
}

TEST(VirtualControlsLook, AScaledControlRasterizesAtItsScaledSize) {
    const detail::ControlPixels disc = detail::rasterShape(Disc{13}, 2.0f);
    EXPECT_EQ(disc.width, 52);
    const detail::ControlPixels pill = detail::rasterShape(Pill{20, 8}, 2.0f);
    EXPECT_EQ(pill.width, 40);
    EXPECT_EQ(pill.height, 16);
    const std::array<detail::ControlPixels, 4> arms = detail::rasterDpadArms(detail::scaledSize(26, 2.0f), 2.0f);
    ASSERT_EQ(arms[0].width, 32);
    EXPECT_EQ(arms[0].at(16, 8), 3) << "the tip, 8 pixels in";
    EXPECT_EQ(arms[0].at(16, 7), 2);
}

// ── VirtualControlsSdl — an SdlPlatform on SDL's dummy video driver ─────────────────────────────────────────

// The picture drawn at 1× at x 100 of the window, so canvas pixel (x, y) is window pixel (100 + x, y).
constexpr IntRect kPictureRect{100, 0, 160, 144};

// A platform with its window and input alone. Override priority, since the environment may name another driver.
std::unique_ptr<SdlPlatform> inputOnlyPlatform() {
    SDL_SetHintWithPriority(SDL_HINT_VIDEO_DRIVER, "dummy", SDL_HINT_OVERRIDE);
    return detail::SdlPlatformTestAccess::inputOnly(EngineConfig{});
}

PixelSize windowPoints(SdlPlatform& platform) {
    int w = 0;
    int h = 0;
    SDL_GetWindowSize(platform.sdlWindow(), &w, &h);
    return PixelSize{w, h};
}

// A finger event at canvas pixel `at`, as a finger event carries it: normalized to the window, at the pixel's middle.
void pushFinger(SdlPlatform& platform, SDL_EventType type, SDL_FingerID id, Vec2i at) {
    const PixelSize window = windowPoints(platform);
    SDL_Event       event{};
    event.tfinger.type     = type;
    event.tfinger.touchID  = 1;
    event.tfinger.fingerID = id;
    event.tfinger.x        = (static_cast<float>(kPictureRect.x + at.x) + 0.5f) / static_cast<float>(window.width);
    event.tfinger.y        = (static_cast<float>(kPictureRect.y + at.y) + 0.5f) / static_cast<float>(window.height);
    event.tfinger.pressure = 1.0f;
    event.tfinger.windowID = SDL_GetWindowID(platform.sdlWindow());
    ASSERT_TRUE(SDL_PushEvent(&event)) << SDL_GetError();
}

void pushMouseButton(SdlPlatform& platform, bool down) {
    SDL_Event event{};
    event.button.type     = down ? SDL_EVENT_MOUSE_BUTTON_DOWN : SDL_EVENT_MOUSE_BUTTON_UP;
    event.button.which    = 1;
    event.button.button   = SDL_BUTTON_LEFT;
    event.button.down     = down;
    event.button.windowID = SDL_GetWindowID(platform.sdlWindow());
    ASSERT_TRUE(SDL_PushEvent(&event)) << SDL_GetError();
}

// The platform with the preset's layout handed over, its bindings and `rows` as the map, and `canvas` published as the
// canvas the renderer drew.
std::unique_ptr<SdlPlatform> padPlatform(const VirtualControlPreset& preset, IntRect canvas = kLandscape,
                                         const ActionMap& rows = {}) {
    std::unique_ptr<SdlPlatform> platform = inputOnlyPlatform();
    EXPECT_EQ(SDL_GetWindowPixelDensity(platform->sdlWindow()), 1.0f) << "the dummy driver's window";
    const PixelSize window = windowPoints(*platform);
    EXPECT_GE(window.width, kPictureRect.x + kLandscape.x + kLandscape.width + 1) << "the canvas fits the window";
    EXPECT_GE(window.height, kPortrait.height + 1) << "the canvas fits the window";
    publishOutputRect(kPictureRect, kGbc, Canvas::Output, canvas);
    ActionMap map = preset.bindings;
    map.add(rows);
    platform->actions(map);
    platform->virtualControls(preset.layout);
    return platform;
}

bool held(const SdlPlatform& platform, Pad action, int slot = 0) {
    return platform.input().players[static_cast<std::size_t>(slot)].held.test(actionId(action));
}

// The set holding exactly `actions`.
ActionSet only(std::initializer_list<Pad> actions) {
    ActionSet set;
    for (const Pad a : actions) set.set(actionId(a), true);
    return set;
}

TEST(VirtualControlsSdl, AFingerOnAButtonHoldsItsAction) {
    const VirtualControlPreset   gb       = gameBoyPad();
    std::unique_ptr<SdlPlatform> platform = padPlatform(gb);
    const Vec2i                  a        = centerOf(gb.layout, "a", kLandscape);
    pushFinger(*platform, SDL_EVENT_FINGER_DOWN, 10, a);
    platform->pumpEvents();
    EXPECT_TRUE(held(*platform, Pad::A));
    EXPECT_FALSE(held(*platform, Pad::B));
    EXPECT_FLOAT_EQ(platform->input().players[0].values[actionId(Pad::A)].x, 1.0f);
    pushFinger(*platform, SDL_EVENT_FINGER_UP, 10, a);
    platform->pumpEvents();
    EXPECT_FALSE(held(*platform, Pad::A));
}

TEST(VirtualControlsSdl, AFingerOffEveryControlHoldsNothing) {
    std::unique_ptr<SdlPlatform> platform = padPlatform(gameBoyPad());
    pushFinger(*platform, SDL_EVENT_FINGER_DOWN, 10, Vec2i{80, 72});
    platform->pumpEvents();
    EXPECT_EQ(platform->input().players[0].held, ActionSet{});
}

TEST(VirtualControlsSdl, ADiagonalOnTheDpadHoldsTwoDirections) {
    const VirtualControlPreset   gb       = gameBoyPad();
    std::unique_ptr<SdlPlatform> platform = padPlatform(gb);
    pushFinger(*platform, SDL_EVENT_FINGER_DOWN, 10, plus(centerOf(gb.layout, "dpad", kLandscape), 10, -10));
    platform->pumpEvents();
    EXPECT_TRUE(held(*platform, Pad::Up));
    EXPECT_TRUE(held(*platform, Pad::Right));
    EXPECT_FALSE(held(*platform, Pad::Down));
    EXPECT_FALSE(held(*platform, Pad::Left));
    EXPECT_FLOAT_EQ(platform->input().players[0].values[actionId(Pad::Up)].x, 1.0f) << "an untagged row adds 1 on x";
    EXPECT_FLOAT_EQ(platform->input().players[0].values[actionId(Pad::Right)].x, 1.0f);
}

TEST(VirtualControlsSdl, TheDpadContributesItsVectorAction) {
    const VirtualControlPreset   gb       = gameBoyPad();
    std::unique_ptr<SdlPlatform> platform =
        padPlatform(gb, kLandscape, ActionMap{{Pad::Move, {VirtualControl{"dpad", ControlPart::Vector}}}});
    pushFinger(*platform, SDL_EVENT_FINGER_DOWN, 10, plus(centerOf(gb.layout, "dpad", kLandscape), 10, -10));
    platform->pumpEvents();
    EXPECT_TRUE(held(*platform, Pad::Move));
    EXPECT_EQ(platform->input().players[0].values[actionId(Pad::Move)], (Vec2{1.0f, -1.0f}));
}

TEST(VirtualControlsSdl, SlidingOffAButtonReleasesItAndOntoOnePressesIt) {
    const VirtualControlPreset   gb       = gameBoyPad();
    std::unique_ptr<SdlPlatform> platform = padPlatform(gb);
    pushFinger(*platform, SDL_EVENT_FINGER_DOWN, 10, centerOf(gb.layout, "a", kLandscape));
    platform->pumpEvents();
    ASSERT_TRUE(held(*platform, Pad::A));
    pushFinger(*platform, SDL_EVENT_FINGER_MOTION, 10, centerOf(gb.layout, "b", kLandscape));
    platform->pumpEvents();
    EXPECT_TRUE(held(*platform, Pad::B));
    EXPECT_FALSE(held(*platform, Pad::A));
}

TEST(VirtualControlsSdl, TheSticksFingerKeepsItPastTheRimAndItsVectorGoesThroughTheResponse) {
    const VirtualControlPreset   pad      = stickPad();
    std::unique_ptr<SdlPlatform> platform =
        padPlatform(pad, kLandscape, ActionMap{{Pad::Right, {VirtualControl{"stick", ControlPart::Right}}}});
    const Vec2i c = centerOf(pad.layout, "stick", kLandscape);
    pushFinger(*platform, SDL_EVENT_FINGER_DOWN, 10, c);
    platform->pumpEvents();
    pushFinger(*platform, SDL_EVENT_FINGER_MOTION, 10, plus(c, 3 * 28, 0));
    platform->pumpEvents();
    const Vec2 move = platform->input().players[0].values[actionId(Pad::Move)];
    EXPECT_NEAR(move.x, applyStickResponse(1.0f, 0.0f, StickResponse{}).x, 1e-4f);
    EXPECT_FLOAT_EQ(move.x, 1.0f);
    EXPECT_TRUE(held(*platform, Pad::Right));
    EXPECT_TRUE(held(*platform, Pad::Move));

    platform->analogResponse(AnalogResponse{.leftStick = {.deadZone = {.size = 0.5f}}});
    pushFinger(*platform, SDL_EVENT_FINGER_MOTION, 10, plus(c, 3, 0));
    platform->pumpEvents();
    EXPECT_EQ(platform->input().players[0].values[actionId(Pad::Move)], (Vec2{0.0f, 0.0f}));
    EXPECT_EQ(platform->input().players[0].held, ActionSet{});
}

TEST(VirtualControlsSdl, AFingerOnAControlDrivesNoGesture) {
    const VirtualControlPreset   gb       = gameBoyPad();
    std::unique_ptr<SdlPlatform> platform = padPlatform(gb, kLandscape, ActionMap{{Pad::Tap, {Gesture::Tap}}});
    const Vec2i                  a        = centerOf(gb.layout, "a", kLandscape);
    pushFinger(*platform, SDL_EVENT_FINGER_DOWN, 10, a);
    platform->pumpEvents();
    EXPECT_TRUE(held(*platform, Pad::A));
    EXPECT_FALSE(held(*platform, Pad::Tap));
    pushFinger(*platform, SDL_EVENT_FINGER_UP, 10, a);
    platform->pumpEvents();
    EXPECT_FALSE(held(*platform, Pad::Tap)) << "a tap on A is no tap";

    pushFinger(*platform, SDL_EVENT_FINGER_DOWN, 11, Vec2i{80, 72});
    platform->pumpEvents();
    pushFinger(*platform, SDL_EVENT_FINGER_UP, 11, Vec2i{80, 72});
    platform->pumpEvents();
    EXPECT_TRUE(held(*platform, Pad::Tap)) << "a tap beside the controls";
}

TEST(VirtualControlsSdl, AFingerOnAControlIsStillInTouchesAndIsThePointer) {
    const VirtualControlPreset   gb       = gameBoyPad();
    std::unique_ptr<SdlPlatform> platform = padPlatform(gb);
    const Vec2i                  a        = centerOf(gb.layout, "a", kLandscape);
    pushFinger(*platform, SDL_EVENT_FINGER_DOWN, 10, a);
    platform->pumpEvents();
    const AnalogInput& analog = platform->input().players[0].analog;
    ASSERT_EQ(analog.touchCount, 1);
    EXPECT_EQ(analog.touches[0].pos, a);
    EXPECT_EQ(analog.cursor, a);
    EXPECT_TRUE(analog.mouseDown(MouseButton::Left));
}

// The pointer placed on canvas pixel `at` through SDL's own mouse, which the pump reads.
void pointAt(SdlPlatform& platform, Vec2i at) {
    platform.windowPosition(Vec2i{0, 0});
    SDL_WarpMouseInWindow(platform.sdlWindow(), static_cast<float>(kPictureRect.x + at.x) + 0.5f,
                          static_cast<float>(kPictureRect.y + at.y) + 0.5f);
}

TEST(VirtualControlsSdl, UnderWhileTouchAMouseClickPressesNothing) {
    const VirtualControlPreset   gb       = gameBoyPad();
    std::unique_ptr<SdlPlatform> platform = padPlatform(gb);
    pointAt(*platform, centerOf(gb.layout, "a", kLandscape));
    pushMouseButton(*platform, true);
    platform->pumpEvents();
    ASSERT_EQ(platform->input().players[0].analog.cursor, centerOf(gb.layout, "a", kLandscape)) << "the pointer on A";
    EXPECT_EQ(platform->input().players[0].held, ActionSet{});
    EXPECT_EQ(platform->input().players[0].device.kind, DeviceKind::KeyboardMouse);
}

TEST(VirtualControlsSdl, UnderAlwaysThePointerWithTheLeftButtonPresses) {
    VirtualControlPreset gb = gameBoyPad();
    gb.layout.visibility    = ControlVisibility::Always;
    std::unique_ptr<SdlPlatform> platform = padPlatform(gb);
    pointAt(*platform, centerOf(gb.layout, "a", kLandscape));
    pushMouseButton(*platform, true);
    platform->pumpEvents();
    EXPECT_TRUE(held(*platform, Pad::A));
    pushMouseButton(*platform, false);
    platform->pumpEvents();
    EXPECT_FALSE(held(*platform, Pad::A));
}

TEST(VirtualControlsSdl, UnderNeverNothingIsLive) {
    VirtualControlPreset gb = gameBoyPad();
    gb.layout.visibility    = ControlVisibility::Never;
    std::unique_ptr<SdlPlatform> platform = padPlatform(gb);
    pushFinger(*platform, SDL_EVENT_FINGER_DOWN, 10, centerOf(gb.layout, "a", kLandscape));
    platform->pumpEvents();
    EXPECT_EQ(platform->input().players[0].held, ActionSet{});
}

TEST(VirtualControlsSdl, TheControlsBelongToTheKeyboardsSlot) {
    const VirtualControlPreset   gb       = gameBoyPad();
    std::unique_ptr<SdlPlatform> platform = padPlatform(gb);
    platform->assignKeyboard(1);
    pushFinger(*platform, SDL_EVENT_FINGER_DOWN, 10, centerOf(gb.layout, "a", kLandscape));
    platform->pumpEvents();
    EXPECT_TRUE(held(*platform, Pad::A, 1));
    EXPECT_FALSE(held(*platform, Pad::A, 0));
}

TEST(VirtualControlsSdl, TheArrangementFollowsThePublishedCanvas) {
    std::unique_ptr<SdlPlatform> platform = padPlatform(gameBoyPad(), kPortrait);
    // The D-pad's two centers, as the preset places them: BottomLeft + (42, -72) on the tall canvas, Left + (42, 0) on
    // the wide one.
    const Vec2i tall{42, 224};
    const Vec2i wide{-48, 72};
    pushFinger(*platform, SDL_EVENT_FINGER_DOWN, 10, tall);
    platform->pumpEvents();
    pushFinger(*platform, SDL_EVENT_FINGER_MOTION, 10, plus(tall, 0, -10));
    platform->pumpEvents();
    EXPECT_TRUE(held(*platform, Pad::Up)) << "the portrait D-pad";
    pushFinger(*platform, SDL_EVENT_FINGER_UP, 10, plus(tall, 0, -10));
    platform->pumpEvents();

    publishOutputRect(kPictureRect, kGbc, Canvas::Output, kLandscape);
    pushFinger(*platform, SDL_EVENT_FINGER_DOWN, 11, plus(tall, 0, -10));
    platform->pumpEvents();
    EXPECT_EQ(platform->input().players[0].held, ActionSet{}) << "the portrait place, on the wide canvas";
    pushFinger(*platform, SDL_EVENT_FINGER_UP, 11, plus(tall, 0, -10));
    platform->pumpEvents();
    pushFinger(*platform, SDL_EVENT_FINGER_DOWN, 12, plus(wide, 0, -10));
    platform->pumpEvents();
    EXPECT_TRUE(held(*platform, Pad::Up)) << "the landscape D-pad";
}

// The Game Boy preset as a falling-block game binds it — A rotates, the D-pad's down drops — with a menu's rows beside
// the preset's: A confirms and the D-pad's down moves down the menu.
VirtualControlPreset fallingBlockPad() {
    return presets::gameBoy({.up     = Pad::Up,
                             .down   = Pad::SoftDrop,
                             .left   = Pad::Left,
                             .right  = Pad::Right,
                             .a      = Pad::RotateClockwise,
                             .b      = Pad::B,
                             .select = Pad::Select,
                             .start  = Pad::Start});
}

ActionMap menuRows() {
    ActionMap rows;
    rows.bind(Pad::Confirm, VirtualControl{"a"});
    rows.bind(Pad::MenuDown, VirtualControl{"dpad", ControlPart::Down});
    return rows;
}

TEST(VirtualControlsSdl, AControlNamedInTwoRowsHoldsBothActions) {
    const VirtualControlPreset   gb       = fallingBlockPad();
    std::unique_ptr<SdlPlatform> platform = padPlatform(gb, kLandscape, menuRows());
    const Vec2i                  dpad     = centerOf(gb.layout, "dpad", kLandscape);
    const auto press = [&](SDL_FingerID id, Vec2i at) {
        pushFinger(*platform, SDL_EVENT_FINGER_DOWN, id, at);
        platform->pumpEvents();
        const PlayerSample sample = platform->input().players[0];
        pushFinger(*platform, SDL_EVENT_FINGER_UP, id, at);
        platform->pumpEvents();
        return sample;
    };

    const PlayerSample onA = press(10, centerOf(gb.layout, "a", kLandscape));
    EXPECT_EQ(onA.held, only({Pad::RotateClockwise, Pad::Confirm}));
    EXPECT_FLOAT_EQ(onA.values[actionId(Pad::RotateClockwise)].x, 1.0f);
    EXPECT_FLOAT_EQ(onA.values[actionId(Pad::Confirm)].x, 1.0f);
    EXPECT_EQ(press(11, plus(dpad, 0, 12)).held, only({Pad::SoftDrop, Pad::MenuDown})) << "below the D-pad's center";
    EXPECT_EQ(press(12, plus(dpad, 0, -12)).held, only({Pad::Up})) << "above it";
    EXPECT_EQ(press(13, centerOf(gb.layout, "start", kLandscape)).held, only({Pad::Start}));
    EXPECT_EQ(press(14, centerOf(gb.layout, "select", kLandscape)).held, only({Pad::Select}));
}

TEST(VirtualControlsSdl, UnbindingAVirtualControlRowReleasesItAndLeavesTheOthers) {
    const VirtualControlPreset   gb       = fallingBlockPad();
    std::unique_ptr<SdlPlatform> platform = padPlatform(gb, kLandscape, menuRows());
    ActionMap                    map      = gb.bindings;
    map.add(menuRows());
    map.bind(Pad::Confirm, VirtualControl{"start"});
    map.unbind(Pad::Confirm, VirtualControl{"a"});
    platform->actions(map);
    pushFinger(*platform, SDL_EVENT_FINGER_DOWN, 10, centerOf(gb.layout, "a", kLandscape));
    platform->pumpEvents();
    EXPECT_EQ(platform->input().players[0].held, only({Pad::RotateClockwise}));
    pushFinger(*platform, SDL_EVENT_FINGER_UP, 10, centerOf(gb.layout, "a", kLandscape));
    platform->pumpEvents();
    pushFinger(*platform, SDL_EVENT_FINGER_DOWN, 11, centerOf(gb.layout, "start", kLandscape));
    platform->pumpEvents();
    EXPECT_EQ(platform->input().players[0].held, only({Pad::Start, Pad::Confirm})) << "Confirm's other row stays";
}

TEST(VirtualControlsSdl, AKeyNoControlCarriesHoldsNothing) {
    const VirtualControlPreset   gb       = gameBoyPad();
    std::unique_ptr<SdlPlatform> platform = padPlatform(
        gb, kLandscape,
        ActionMap{{Pad::Tap, {VirtualControl{"zz"}}},
                  {Pad::Fire, {VirtualControl{"ab"}}},  // a key beginning with A's
                  {Pad::Jump, {VirtualControl{"a", ControlPart::Up}}}});
    pushFinger(*platform, SDL_EVENT_FINGER_DOWN, 10, centerOf(gb.layout, "a", kLandscape));
    platform->pumpEvents();
    EXPECT_EQ(platform->input().players[0].held, only({Pad::A})) << "the finger is on A";
    EXPECT_EQ(platform->input().players[0].values[actionId(Pad::Tap)], (Vec2{0.0f, 0.0f}));
    EXPECT_EQ(platform->input().players[0].values[actionId(Pad::Fire)], (Vec2{0.0f, 0.0f}));
    EXPECT_EQ(platform->input().players[0].values[actionId(Pad::Jump)], (Vec2{0.0f, 0.0f}));
}

TEST(VirtualControlsSdl, AStickDirectionHonorsTheRowsThreshold) {
    const VirtualControlPreset   pad      = stickPad();
    std::unique_ptr<SdlPlatform> platform = padPlatform(
        pad, kLandscape,
        ActionMap{{Pad::Up, {VirtualControl{"stick", ControlPart::Up}}},
                  {Pad::Climb, {withThreshold(VirtualControl{"stick", ControlPart::Up}, 0.9f)}}});
    platform->analogResponse(AnalogResponse{.leftStick = {.deadZone = {.size = 0.0f}}});
    const Vec2i c = centerOf(pad.layout, "stick", kLandscape);
    pushFinger(*platform, SDL_EVENT_FINGER_DOWN, 10, c);
    platform->pumpEvents();
    pushFinger(*platform, SDL_EVENT_FINGER_MOTION, 10, plus(c, 0, -17));  // 17 / 28, about 0.6 up
    platform->pumpEvents();
    EXPECT_TRUE(held(*platform, Pad::Up)) << "the default threshold, 0.5";
    EXPECT_FALSE(held(*platform, Pad::Climb)) << "the row's own, 0.9";
    pushFinger(*platform, SDL_EVENT_FINGER_MOTION, 10, plus(c, 0, -26));  // 26 / 28, about 0.93 up
    platform->pumpEvents();
    EXPECT_TRUE(held(*platform, Pad::Up));
    EXPECT_TRUE(held(*platform, Pad::Climb));
}

// How many of `rows` are (action, source).
std::size_t countOf(std::span<const ActionBinding> rows, ActionId action, const Source& source) {
    return static_cast<std::size_t>(std::count_if(rows.begin(), rows.end(), [&](const ActionBinding& row) {
        return row.action == action && row.source == source;
    }));
}

TEST(VirtualControlsSdl, ThePresetsRowsAreTheRowsAHandWrites) {
    const ActionMap preset = gameBoyPad().bindings;
    const ActionMap hand{
        {Pad::Up, {VirtualControl{"dpad", ControlPart::Up}}},
        {Pad::Down, {VirtualControl{"dpad", ControlPart::Down}}},
        {Pad::Left, {VirtualControl{"dpad", ControlPart::Left}}},
        {Pad::Right, {VirtualControl{"dpad", ControlPart::Right}}},
        {Pad::A, {VirtualControl{"a"}}},
        {Pad::B, {VirtualControl{"b"}}},
        {Pad::Select, {VirtualControl{"select"}}},
        {Pad::Start, {VirtualControl{"start"}}},
    };
    ASSERT_EQ(preset.rows().size(), hand.rows().size());
    for (const ActionBinding& row : hand.rows()) {
        EXPECT_EQ(countOf(preset.rows(), row.action, row.source), countOf(hand.rows(), row.action, row.source))
            << "the row for action " << static_cast<int>(row.action) << " on " << row.source.control;
    }

    const ActionMap one = presets::gameBoy({.a = Pad::A}).bindings;
    ASSERT_EQ(one.rows().size(), 1u) << "an action left unnamed binds no row";
    EXPECT_EQ(one.rows()[0].action, actionId(Pad::A));
    EXPECT_EQ(one.rows()[0].source, Source{VirtualControl{"a"}});
}

TEST(VirtualControlsSdl, ADirectionTaggedAsAComponentContributesOnItsAxis) {
    const VirtualControlPreset   gb       = gameBoyPad();
    std::unique_ptr<SdlPlatform> platform = padPlatform(
        gb, kLandscape, ActionMap{{Pad::Move, {asComponent(VirtualControl{"dpad", ControlPart::Up}, Dir::Up)}}});
    pushFinger(*platform, SDL_EVENT_FINGER_DOWN, 10, plus(centerOf(gb.layout, "dpad", kLandscape), 0, -12));
    platform->pumpEvents();
    EXPECT_TRUE(held(*platform, Pad::Move));
    EXPECT_EQ(platform->input().players[0].values[actionId(Pad::Move)], (Vec2{0.0f, -1.0f}));
}

// ── VirtualControlsDraw ─────────────────────────────────────────────────────────────────────────────────────

#if defined(_WIN32) && (defined(_M_ARM64) || defined(__aarch64__))
inline constexpr bool kDeviceOptional = true;
#else
inline constexpr bool kDeviceOptional = false;
#endif

class VirtualControlsDraw : public ::testing::Test {
protected:
    static inline SDL_GPUDevice* device_ = nullptr;
    static inline std::string    initError_;

    static void SetUpTestSuite() {
        if (!SDL_Init(SDL_INIT_VIDEO)) {
            initError_ = std::string("SDL_Init(SDL_INIT_VIDEO) failed: ") + SDL_GetError();
            return;
        }
        device_ = SDL_CreateGPUDevice(
            SDL_GPU_SHADERFORMAT_SPIRV | SDL_GPU_SHADERFORMAT_DXIL | SDL_GPU_SHADERFORMAT_METALLIB,
            /*debug_mode=*/false, /*name=*/nullptr);
        if (!device_) initError_ = std::string("SDL_CreateGPUDevice failed: ") + SDL_GetError();
    }

    static void TearDownTestSuite() {
        if (device_) {
            SDL_DestroyGPUDevice(device_);
            device_ = nullptr;
        }
        SDL_Quit();
    }

    void SetUp() override {
        if (!device_) {
            if (kDeviceOptional) {
                GTEST_SKIP() << "Windows on ARM is a courtesy runner with no production-representative GPU "
                                "backend in CI; its production path (D3D12 + DXIL) is covered by the Windows "
                                "x64 job. ("
                             << initError_ << ")";
            }
            FAIL() << "no GPU device reachable — " << initError_
                   << ". This device-backed test requires a GPU device on every production-representative "
                      "platform (macOS/Metal, Windows-x64/D3D12, Linux/Vulkan); install a GPU driver (a "
                      "software rasterizer such as lavapipe suffices) and, on a headless runner, set "
                      "SDL_VIDEODRIVER=offscreen so SDL video init succeeds.";
        }
        publishFrameTiming(FrameTiming{});
    }
    void TearDown() override { publishFrameTiming(FrameTiming{}); }
};

// A windowless renderer's canvas: the picture's own rect.
constexpr IntRect kPictureCanvas{0, 0, 160, 144};

// The tick's input: `kind` the active device and `touches` the fingers on the screen.
InputState tick(DeviceKind kind, std::initializer_list<Touch> touches = {}) {
    InputSample sample;
    sample.players[0].device = ActiveDevice{.kind = kind};
    for (const Touch& t : touches) {
        sample.players[0].analog.touches[static_cast<std::size_t>(sample.players[0].analog.touchCount++)] = t;
    }
    InputState in;
    in.sampleTick(sample, std::array<ActionSet, kMaxPlayers>{});
    return in;
}

const Sprite* spriteKeyed(const FrameDrawState& frame, const std::string& key) {
    for (const DrawLayer& layer : frame.layers) {
        const auto* sprites = std::get_if<SpriteContent>(&layer.content);
        if (sprites == nullptr) continue;
        for (const Sprite& s : sprites->sprites) {
            if (s.key.value == key) return &s;
        }
    }
    return nullptr;
}

Vec2i spriteCenter(const Sprite& s) { return Vec2i{s.x + s.size.width / 2, s.y + s.size.height / 2}; }

TEST_F(VirtualControlsDraw, TheLayerCarriesEachControlAtItsPlacedCenter) {
    Renderer r{device_, nullptr};
    r.canvas(Canvas::Output);
    VirtualControls pad = gameBoyPad().layout;
    pad.update(tick(DeviceKind::Touch), r);
    ASSERT_TRUE(pad.shown());
    FrameDrawState frame;
    pad.draw(frame, r);
    ASSERT_EQ(frame.layers.size(), 1u);
    const DrawLayer& layer = frame.layers[0];
    EXPECT_EQ(layer.key.value, "virtual-controls");
    EXPECT_EQ(layer.z, pad.z);
    EXPECT_FLOAT_EQ(layer.alpha, pad.look.alpha);
    const auto& sprites = std::get<SpriteContent>(layer.content).sprites;
    ASSERT_FALSE(sprites.empty());
    for (const Sprite& s : sprites) EXPECT_EQ(s.key.value.rfind("virtual-controls/", 0), 0u) << s.key.value;
    for (const char* key : {"a", "b", "select", "start"}) {
        const Sprite* body = spriteKeyed(frame, std::string("virtual-controls/") + key);
        ASSERT_NE(body, nullptr) << key;
        EXPECT_EQ(spriteCenter(*body), centerOf(pad, key, kPictureCanvas)) << key;
    }
    const Sprite* disc = spriteKeyed(frame, "virtual-controls/dpad/disc");
    ASSERT_NE(disc, nullptr);
    EXPECT_EQ(spriteCenter(*disc), centerOf(pad, "dpad", kPictureCanvas));
    for (const char* arm : {"up", "down", "left", "right"}) {
        EXPECT_NE(spriteKeyed(frame, std::string("virtual-controls/dpad/") + arm), nullptr) << arm;
    }
    EXPECT_NE(spriteKeyed(frame, "virtual-controls/a/label/0"), nullptr);
}

TEST_F(VirtualControlsDraw, AHeldControlTakesTheHeldPalette) {
    Renderer r{device_, nullptr};
    r.canvas(Canvas::Output);
    VirtualControls pad = gameBoyPad().layout;
    const Vec2i     a   = centerOf(pad, "a", kPictureCanvas);
    const Vec2i     up  = plus(centerOf(pad, "dpad", kPictureCanvas), 0, -10);
    pad.update(tick(DeviceKind::Touch, {Touch{.id = 1, .pos = a, .began = true},
                                        Touch{.id = 2, .pos = up, .began = true}}),
               r);
    FrameDrawState frame;
    pad.draw(frame, r);
    const Sprite* bodyA = spriteKeyed(frame, "virtual-controls/a");
    const Sprite* bodyB = spriteKeyed(frame, "virtual-controls/b");
    const Sprite* armUp = spriteKeyed(frame, "virtual-controls/dpad/up");
    const Sprite* armDn = spriteKeyed(frame, "virtual-controls/dpad/down");
    ASSERT_TRUE(bodyA && bodyB && armUp && armDn);
    EXPECT_NE(bodyA->palette, bodyB->palette);
    EXPECT_EQ(bodyA->palette, armUp->palette) << "both held";
    EXPECT_EQ(bodyB->palette, armDn->palette) << "both at rest";
}

TEST_F(VirtualControlsDraw, UnderWhileTouchWithAKeyboardDeviceNothingIsDrawn) {
    Renderer r{device_, nullptr};
    VirtualControls pad = gameBoyPad().layout;
    pad.update(tick(DeviceKind::KeyboardMouse), r);
    EXPECT_FALSE(pad.shown());
    FrameDrawState frame;
    pad.draw(frame, r);
    EXPECT_TRUE(frame.layers.empty());
}

TEST_F(VirtualControlsDraw, ADevelopersArtReplacesTheEnginesDrawing) {
    Renderer r{device_, nullptr};
    std::array<std::uint8_t, 16 * 16> idx{};
    idx.fill(1);
    const AtlasId              sheet = r.uploadAtlas(idx.data(), 16, 16).atlasId;
    const std::array<Rgba8, 2> colors{{{0, 0, 0, 255}, {200, 60, 60, 255}}};
    const PaletteId            pal   = r.uploadPalette(std::span<const Rgba8>(colors));
    VirtualControls pad = gameBoyPad().layout;
    std::get<VirtualButton>(*pad.find("a")).art =
        ControlArt{.atlas = sheet, .tile = 0, .size = AssetDimensions{16, 16}, .palette = pal, .heldPalette = pal};
    pad.update(tick(DeviceKind::Touch), r);
    FrameDrawState frame;
    pad.draw(frame, r);
    const Sprite* body = spriteKeyed(frame, "virtual-controls/a");
    ASSERT_NE(body, nullptr);
    EXPECT_EQ(body->atlas, sheet);
    EXPECT_EQ(body->tile, 0u);
    EXPECT_EQ(body->size, (AssetDimensions{16, 16}));
    EXPECT_EQ(spriteCenter(*body), centerOf(pad, "a", kPictureCanvas));
    const Sprite* other = spriteKeyed(frame, "virtual-controls/b");
    ASSERT_NE(other, nullptr);
    EXPECT_NE(other->atlas, sheet) << "B keeps the engine's drawing";
    std::size_t bodies = 0;
    for (const Sprite& s : std::get<SpriteContent>(frame.layers[0].content).sprites) {
        if (s.key.value == "virtual-controls/a") ++bodies;
    }
    EXPECT_EQ(bodies, 1u) << "one sprite for A's body";
    EXPECT_NE(spriteKeyed(frame, "virtual-controls/a/label/0"), nullptr) << "the label still draws";
}

TEST_F(VirtualControlsDraw, TheDrawnPixelAtAButtonsCenterIsTheBaseColor) {
    Renderer r{device_, nullptr};
    r.canvas(Canvas::Output);
    // The field under the controls: one solid tile over the picture.
    std::array<std::uint8_t, 64> idx{};
    idx.fill(1);
    const AtlasId              sheet = r.uploadAtlas(idx.data(), 8, 8).atlasId;
    constexpr Rgba8            kField{30, 40, 120, 255};
    const std::array<Rgba8, 2> colors{{{0, 0, 0, 255}, kField}};
    const PaletteId            pal = r.uploadPalette(std::span<const Rgba8>(colors));
    std::vector<TileCell>      cells(20 * 18, TileCell{.atlas = sheet, .tile = 0, .palette = pal});

    VirtualControls pad = gameBoyPad().layout;
    const auto capture  = [&](const InputState& in) {
        pad.update(in, r);
        FrameDrawState frame;
        frame.layers.push_back(DrawLayer{.key     = "field",
                                         .z       = 0,
                                         .size    = kGbc,
                                         .content = TileContent{.widthInTiles = 20, .heightInTiles = 18,
                                                                .cells = std::span<const TileCell>(cells)}});
        pad.draw(frame, r);
        return r.captureOutput(frame, PixelSize{320, 616});
    };
    // The output is the emulator's portrait size; the picture is drawn at 2× at its top, so canvas pixel (x, y) is the
    // output block at (2x, 2y). A's body is read left of its label.
    const auto blockAt = [](const std::vector<Rgba8>& px, Vec2i canvas) {
        return px[static_cast<std::size_t>(2 * canvas.y + 1) * 320 + static_cast<std::size_t>(2 * canvas.x + 1)];
    };
    const auto blend = [&](Rgba8 over) {
        const float a   = pad.look.alpha;
        const auto  mix = [&](std::uint8_t top, std::uint8_t under) {
            return static_cast<int>(std::lround(static_cast<float>(top) * a + static_cast<float>(under) * (1.0f - a)));
        };
        return std::array<int, 3>{mix(over.r, kField.r), mix(over.g, kField.g), mix(over.b, kField.b)};
    };
    const auto near = [](Rgba8 got, std::array<int, 3> want) {
        return std::abs(got.r - want[0]) <= 2 && std::abs(got.g - want[1]) <= 2 && std::abs(got.b - want[2]) <= 2;
    };
    const Vec2i a     = centerOf(pad, "a", kPictureCanvas);
    const Vec2i aBody = plus(a, -8, 0);
    const Vec2i bBody = plus(centerOf(pad, "b", kPictureCanvas), -8, 0);

    const std::vector<Rgba8> rest = capture(tick(DeviceKind::Touch));
    const Rgba8 restA = blockAt(rest, aBody);
    const Rgba8 restB = blockAt(rest, bBody);
    EXPECT_TRUE(near(restA, blend(pad.look.base))) << "A at rest: " << +restA.r << "," << +restA.g << "," << +restA.b;
    EXPECT_TRUE(near(restB, blend(pad.look.base))) << "B at rest: " << +restB.r << "," << +restB.g << "," << +restB.b;

    const std::vector<Rgba8> pressed = capture(tick(DeviceKind::Touch, {Touch{.id = 1, .pos = a, .began = true}}));
    const Rgba8 heldA = blockAt(pressed, aBody);
    EXPECT_TRUE(near(heldA, blend(pad.look.held))) << "A held: " << +heldA.r << "," << +heldA.g << "," << +heldA.b;
    EXPECT_TRUE(near(blockAt(pressed, bBody), blend(pad.look.base))) << "B still at rest";
}

// ── VirtualControlsAndroid ──────────────────────────────────────────────────────────────────────────────────

[[maybe_unused]] constexpr const char* kNotTheScreen =
    "On the desktop the window is not the screen: it has a size, a position and a frame of its own.";

TEST(VirtualControlsAndroid, ThePresetFollowsTheScreensShape) {
#if !defined(__ANDROID__)
    GTEST_SKIP() << kNotTheScreen;
#endif
    const EngineConfig config{.window = {.orientations = Orientations::Any}, .viewport = ViewportResolution::GameBoyColor};
    auto     platform = std::make_unique<SdlPlatform>(config);
    auto     renderer = std::make_unique<Renderer>(platform->device(), platform->sdlWindow(), config.viewport);
    renderer->canvas(Canvas::Output);
    const VirtualControls pad = gameBoyPad().layout;
    platform->virtualControls(pad);
    // Pumps every 10 ms, drawing a frame each time, for 2 s or until `done` holds.
    const auto pumpUntil = [&](auto done) {
        const auto until = std::chrono::steady_clock::now() + 2s;
        while (std::chrono::steady_clock::now() < until) {
            platform->pumpEvents();
            renderer->renderFrame(FrameDrawState{});
            if (done()) return true;
            std::this_thread::sleep_for(10ms);
        }
        return false;
    };
    const auto tall = [&] {
        const PixelSize size = platform->windowSize();
        return size.height > size.width;
    };
    const auto wide = [&] {
        const PixelSize size = platform->windowSize();
        return size.width > size.height;
    };
    ASSERT_TRUE(pumpUntil(tall)) << "the screen started wide";
    pumpUntil([] { return false; });
    const IntRect portrait = renderer->canvasBounds();
    EXPECT_GT(centerOf(pad, "dpad", portrait).y, kGbc.height) << "on " << portrait.x << "," << portrait.y << " "
                                                              << portrait.width << "x" << portrait.height;

    platform->window().orientations(Orientations::Landscape);
    EXPECT_TRUE(pumpUntil(wide)) << "the screen did not turn";
    pumpUntil([] { return false; });
    const IntRect landscape = renderer->canvasBounds();
    EXPECT_LT(centerOf(pad, "dpad", landscape).x, 0) << "on " << landscape.x << "," << landscape.y << " "
                                                     << landscape.width << "x" << landscape.height;
    platform->window().orientations(Orientations::Any);
    renderer.reset();
}

}  // namespace
}  // namespace retropp
