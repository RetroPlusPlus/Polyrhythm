// A Ripple pushes each sample along the point's own pixel radius, by the same length in pixels in every
// direction, on a field of any aspect: a field `w` wide and `h` tall pushes a point 10 px right of the center
// exactly as far as a point 10 px below it. Two halves:
//
//   1. The CPU mirror (device-free). rippleSourceUv on a 128×80 field, on the smooth path and the crisp path,
//      measured in pixels; and the square field, where the corrected radius equals the plain one.
//
//   2. The three GPU sites (device-backed, via captureViewport), each compared pixel by pixel against the
//      mirror on a non-square field: the frame pass (ripple.frag) on a 128×80 viewport, a sprite's own-art
//      re-read (spriteRipple) on 16×8 art, and a Below-scope lens re-reading the scene (sceneRipple) on a
//      128×80 viewport.
//
// The construction: amplitude 2, center on a cell center, and a frequency that puts the checked radius on a
// crest — sin(2π · frequency · dist) = 1, so the push there is exactly the amplitude.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "retropp/draw_state.h"
#include "retropp/geometry.h"
#include "retropp/palette.h"
#include "retropp/postprocess.h"
#include "retropp/renderer.h"
#include "retropp/viewport.h"

namespace {
using namespace retropp;

// ── Part 1: the CPU mirror ────────────────────────────────────────────────────────────────────────

// The report's field: 128 × 80, the center on the cell center (64.5, 40.5) so the crisp path evaluates an
// on-axis point at itself. Frequency 80 / 40 = 2 puts a point 10 px out (dist = 10 / 80 = 0.125) on a crest.
constexpr PixelSize kWide{128, 80};
constexpr PixelSize kSquare{80, 80};

ScreenSpaceEffect crestRipple(PixelSize field) {
    return ScreenSpaceEffect{.kind = ScreenSpaceEffectKind::Ripple, .amplitude = 2.0f,
                             .frequency = static_cast<float>(field.height) / 40.0f, .phase = 0.0f,
                             .center = Point{static_cast<float>(field.width) / 2.0f + 0.5f,
                                             static_cast<float>(field.height) / 2.0f + 0.5f},
                             .decay = 0.0f};
}

struct PushPx { float x; float y; };

// The push, in field pixels, of the cell center `(px, py)` pixels from the ripple's center.
PushPx pushAt(PixelSize field, float px, float py, bool snap) {
    const ScreenSpaceEffect e = crestRipple(field);
    const float w = static_cast<float>(field.width);
    const float h = static_cast<float>(field.height);
    const Uv at{(e.center.x + px) / w, (e.center.y + py) / h};
    const Uv src = rippleSourceUv(at, e, field, snap);
    return PushPx{(src.u - at.u) * w, (src.v - at.v) * h};
}

float length(PushPx p) { return std::hypot(p.x, p.y); }

TEST(RippleAspect, EqualPixelDistancesArePushedEqually) {
    EXPECT_NEAR(length(pushAt(kWide, 10.0f, 0.0f, /*snap=*/false)), 2.0f, 1e-3f) << "10 px right";
    EXPECT_NEAR(length(pushAt(kWide, 0.0f, 10.0f, /*snap=*/false)), 2.0f, 1e-3f) << "10 px down";
}

// The crisp path pushes whole pixels; the tolerance absorbs only the UV round trip of the measurement.
TEST(RippleAspect, EqualPixelDistancesArePushedEquallyOnTheCrispPath) {
    EXPECT_NEAR(length(pushAt(kWide, 10.0f, 0.0f, /*snap=*/true)), 2.0f, 1e-3f) << "10 px right";
    EXPECT_NEAR(length(pushAt(kWide, 0.0f, 10.0f, /*snap=*/true)), 2.0f, 1e-3f) << "10 px down";
}

// 6 px right and 8 px down is a pixel radius of 10, on the crest: the push is 2 px along (0.6, 0.8).
TEST(RippleAspect, ADiagonalPointIsPushedAlongItsOwnPixelRadius) {
    const PushPx p = pushAt(kWide, 6.0f, 8.0f, /*snap=*/false);
    EXPECT_NEAR(p.x, 1.2f, 1e-3f);
    EXPECT_NEAR(p.y, 1.6f, 1e-3f);
}

// On a square field the corrected radius is the plain one, so the push is (dx, dy) / dist · offset in pixels.
TEST(RippleAspect, ASquareFieldIsUnchangedByTheCorrection) {
    const ScreenSpaceEffect e = crestRipple(kSquare);
    const float side = static_cast<float>(kSquare.width);
    const Uv at{(e.center.x + 6.0f) / side, (e.center.y + 8.0f) / side};
    const float dx = at.u - e.center.x / side;
    const float dy = at.v - e.center.y / side;
    const float dist = std::sqrt(dx * dx + dy * dy);
    constexpr float kTwoPi = 6.283185307179586f;
    const float offset = e.amplitude * std::sin(kTwoPi * e.frequency * dist);
    const PushPx p = pushAt(kSquare, 6.0f, 8.0f, /*snap=*/false);
    EXPECT_NEAR(p.x, dx / dist * offset, 1e-4f);
    EXPECT_NEAR(p.y, dy / dist * offset, 1e-4f);
    EXPECT_NEAR(length(pushAt(kSquare, 10.0f, 0.0f, /*snap=*/false)), 2.0f, 1e-3f) << "10 px right";
    EXPECT_NEAR(length(pushAt(kSquare, 0.0f, 10.0f, /*snap=*/false)), 2.0f, 1e-3f) << "10 px down";
}

// ── Part 2: the GPU sites ─────────────────────────────────────────────────────────────────────────

#if defined(_WIN32) && (defined(_M_ARM64) || defined(__aarch64__))
inline constexpr bool kDeviceOptional = true;
#else
inline constexpr bool kDeviceOptional = false;
#endif

bool exactEq(Rgba8 a, Rgba8 b) { return a.r == b.r && a.g == b.g && a.b == b.b && a.a == b.a; }
int chDelta(Rgba8 a, Rgba8 b) {
    return std::max({std::abs(int(a.r) - int(b.r)), std::abs(int(a.g) - int(b.g)),
                     std::abs(int(a.b) - int(b.b)), std::abs(int(a.a) - int(b.a))});
}

class RippleAspectDevice : public ::testing::Test {
protected:
    static inline SDL_GPUDevice* device_ = nullptr;
    static inline std::string    initError_;
    static void SetUpTestSuite() {
        if (!SDL_Init(SDL_INIT_VIDEO)) { initError_ = std::string("SDL_Init failed: ") + SDL_GetError(); return; }
        device_ = SDL_CreateGPUDevice(
            SDL_GPU_SHADERFORMAT_SPIRV | SDL_GPU_SHADERFORMAT_DXIL | SDL_GPU_SHADERFORMAT_METALLIB, false, nullptr);
        if (!device_) initError_ = std::string("SDL_CreateGPUDevice failed: ") + SDL_GetError();
    }
    static void TearDownTestSuite() {
        if (device_) { SDL_DestroyGPUDevice(device_); device_ = nullptr; }
        SDL_Quit();
    }
    void SetUp() override {
        if (!device_) {
            if (kDeviceOptional)
                GTEST_SKIP() << "Windows on ARM has no production-representative GPU backend in CI; the ripple's "
                                "push is pinned by the device-free rippleSourceUv cases, and the D3D12 path is "
                                "covered by Windows x64. (" << initError_ << ")";
            FAIL() << "no GPU device reachable — " << initError_
                   << ". This ripple harness requires a GPU device on every production-representative platform; a "
                      "software rasterizer suffices; on a headless runner set SDL_VIDEODRIVER=offscreen.";
        }
    }
};

struct Art { AtlasId atlas{}; PaletteId palette{}; };

// A background whose color changes every 4 px on both axes: a 16×16 sheet of four 8×8 tiles, art texel
// (x, y) → index ((x / 4) + (y / 4)) % 4.
Art uploadCellArt(Renderer& r) {
    std::array<std::uint8_t, 16 * 16> idx{};
    for (int y = 0; y < 16; ++y)
        for (int x = 0; x < 16; ++x)
            idx[static_cast<std::size_t>(y) * 16 + x] = static_cast<std::uint8_t>(((x / 4) + (y / 4)) % 4);
    const AtlasId atlas = r.uploadAtlas(idx.data(), 16, 16).atlasId;
    const std::array<Rgba8, 4> pal{{{20, 20, 30}, {200, 60, 60}, {60, 200, 90}, {230, 230, 240}}};
    return {atlas, r.uploadPalette(std::span<const Rgba8>(pal))};
}

// The cell art tiled over the whole field (8×8 tiles, tile (tx + ty) % 4).
DrawLayer cellLayer(const Art& art, PixelSize field, std::vector<TileCell>& keep) {
    const int tilesW = field.width / 8, tilesH = field.height / 8;
    keep.resize(static_cast<std::size_t>(tilesW) * tilesH);
    for (int ty = 0; ty < tilesH; ++ty)
        for (int tx = 0; tx < tilesW; ++tx)
            keep[static_cast<std::size_t>(ty) * tilesW + tx] =
                TileCell{.atlas = art.atlas, .tile = static_cast<std::uint16_t>((tx + ty) % 4), .palette = art.palette};
    DrawLayer l{.key = "bg"};
    l.z = 0; l.size = field;
    l.content = TileContent{.widthInTiles = tilesW, .heightInTiles = tilesH,
                            .cells = std::span<const TileCell>(keep)};
    return l;
}

// The expected pixel of a ripple that re-reads the scene at the crisp viewport grid: the scene `B` at the
// texel the mirror's source coordinate lands in. False when the read leaves the field or `(px, py)` is the
// center cell.
bool sceneExpectation(const ScreenSpaceEffect& e, PixelSize field, int px, int py,
                      const std::vector<Rgba8>& B, Rgba8& out) {
    const float w = static_cast<float>(field.width);
    const float h = static_cast<float>(field.height);
    if (static_cast<float>(px) + 0.5f == e.center.x && static_cast<float>(py) + 0.5f == e.center.y) return false;
    const Uv at{(static_cast<float>(px) + 0.5f) / w, (static_cast<float>(py) + 0.5f) / h};
    const Uv src = rippleSourceUv(at, e, field, /*snap=*/true);
    const int sx = static_cast<int>(std::floor(src.u * w));
    const int sy = static_cast<int>(std::floor(src.v * h));
    if (sx < 0 || sx >= field.width || sy < 0 || sy >= field.height) return false;
    out = B[static_cast<std::size_t>(sy) * field.width + sx];
    return true;
}

TEST_F(RippleAspectDevice, AFrameRippleOnANonSquareViewportMatchesTheMirror) {
    Renderer r{device_, nullptr, ViewportResolution{kWide.width, kWide.height}};
    const Art bg = uploadCellArt(r);
    const ScreenSpaceEffect e = crestRipple(kWide);

    std::vector<TileCell> cB, cG;
    FrameDrawState fB;
    fB.layers.push_back(cellLayer(bg, kWide, cB));
    const std::vector<Rgba8> B = r.captureViewport(fB);

    FrameDrawState fG;
    fG.layers.push_back(cellLayer(bg, kWide, cG));
    fG.postEffects = {e};
    const std::vector<Rgba8> G = r.captureViewport(fG);
    ASSERT_EQ(B.size(), static_cast<std::size_t>(kWide.width) * kWide.height);
    ASSERT_EQ(G.size(), B.size());

    int checked = 0, moved = 0;
    for (int py = 0; py < kWide.height; ++py) {
        for (int px = 0; px < kWide.width; ++px) {
            Rgba8 want{};
            if (!sceneExpectation(e, kWide, px, py, B, want)) continue;
            const std::size_t i = static_cast<std::size_t>(py) * kWide.width + px;
            EXPECT_LE(chDelta(G[i], want), 2) << "frame ripple at (" << px << "," << py << ")";
            ++checked;
            if (!exactEq(G[i], B[i])) ++moved;
        }
    }
    EXPECT_GT(checked, 0);
    EXPECT_GT(moved, 0) << "the ripple moved no pixel, so the match is inert";
}

// A 16×8 sprite of eight 2-px columns, each its own color, so a horizontal read shift is a column change.
constexpr int kArtW = 16, kArtH = 8;
constexpr int kSpriteX = 24, kSpriteY = 20;
constexpr PixelSize kSpriteField{64, 64};
const std::array<Rgba8, 8> kColumnPal = {{{16, 16, 255, 255},
                                          {46, 46, 255, 255},
                                          {76, 76, 255, 255},
                                          {106, 106, 255, 255},
                                          {136, 136, 255, 255},
                                          {166, 166, 255, 255},
                                          {196, 196, 255, 255},
                                          {226, 226, 255, 255}}};

Art uploadWideColumns(Renderer& r) {
    std::array<std::uint8_t, kArtW * kArtH> idx{};
    for (int y = 0; y < kArtH; ++y)
        for (int x = 0; x < kArtW; ++x)
            idx[static_cast<std::size_t>(y) * kArtW + x] = static_cast<std::uint8_t>(x / 2);
    const AtlasId atlas = r.uploadAtlas(idx.data(), kArtW, kArtH).atlasId;
    return {atlas, r.uploadPalette(std::span<const Rgba8>(kColumnPal))};
}

TEST_F(RippleAspectDevice, ASpriteRippleOnNonSquareArtMatchesTheOracle) {
    Renderer r{device_, nullptr, ViewportResolution{kSpriteField.width, kSpriteField.height}};
    const Art bg   = uploadCellArt(r);
    const Art cols = uploadWideColumns(r);

    std::vector<TileCell> cB, cG;
    FrameDrawState fB;
    fB.layers.push_back(cellLayer(bg, kSpriteField, cB));
    const std::vector<Rgba8> B = r.captureViewport(fB);

    // Center on the art's cell center (8.5, 4.5); frequency 0.5 puts a point 4 art px out (dist = 4 / 8) on a
    // crest, pushed the amplitude, 2 art px.
    Sprite s{.key = "pond", .x = kSpriteX, .y = kSpriteY,
             .size = AssetDimensions{.width = kArtW, .height = kArtH},
             .atlas = cols.atlas, .tile = 0, .palette = cols.palette};
    s.effects = {ScreenSpaceEffect{.kind = ScreenSpaceEffectKind::Ripple, .amplitude = 2.0f, .frequency = 0.5f,
                                   .phase = 0.0f, .center = Point{8.5f, 4.5f}, .decay = 0.0f}};
    const std::vector<Sprite> keep = {s};
    FrameDrawState fG;
    fG.layers.push_back(cellLayer(bg, kSpriteField, cG));
    DrawLayer sp{.key = "sprites"};
    sp.z = 10; sp.size = kSpriteField;
    sp.content = SpriteContent{.sprites = std::span<const Sprite>(keep)};
    fG.layers.push_back(sp);
    const std::vector<Rgba8> G = r.captureViewport(fG);
    ASSERT_EQ(G.size(), B.size());

    // Every pixel of the quad and its 2-px displacement margin, against spriteDisplacedRead; an off-art read
    // reveals the background under the Blank edge.
    int checked = 0, moved = 0;
    for (int py = kSpriteY - 2; py < kSpriteY + kArtH + 2; ++py) {
        for (int px = kSpriteX - 2; px < kSpriteX + kArtW + 2; ++px) {
            if (px == kSpriteX + 8 && py == kSpriteY + 4) continue;  // the center cell
            const std::size_t i = static_cast<std::size_t>(py) * kSpriteField.width + px;
            const Uv fx{(static_cast<float>(px) + 0.5f - kSpriteX) / kArtW,
                        (static_cast<float>(py) + 0.5f - kSpriteY) / kArtH};
            const SpriteDisplacedRead d = spriteDisplacedRead(fx, s);
            Rgba8 want{};
            if (spriteReadOffArt(d.src)) {
                want = B[i];
            } else {
                const int col = std::clamp(static_cast<int>(std::floor(d.src.u * kArtW)), 0, kArtW - 1) / 2;
                want = kColumnPal[static_cast<std::size_t>(col)];
                if (!spriteReadOffArt(fx) &&
                    col != static_cast<int>(std::floor(fx.u * kArtW)) / 2)
                    ++moved;
            }
            EXPECT_LE(chDelta(G[i], want), 2) << "sprite ripple at (" << px << "," << py << ")";
            ++checked;
        }
    }
    EXPECT_GT(checked, 0);
    EXPECT_GT(moved, 0) << "the ripple moved no column, so the match is inert";
}

TEST_F(RippleAspectDevice, ABelowRippleOnANonSquareViewportMatchesTheMirror) {
    Renderer r{device_, nullptr, ViewportResolution{kWide.width, kWide.height}};
    const Art bg = uploadCellArt(r);
    // The lens: a 32×32 opaque white mask at the viewport's center. White is no background color, so the plain
    // sprite's capture marks the silhouette.
    constexpr int kLensD = 32;
    std::array<std::uint8_t, kLensD * kLensD> maskIdx{};
    const AtlasId maskAtlas = r.uploadAtlas(maskIdx.data(), kLensD, kLensD).atlasId;
    const std::array<Rgba8, 1> maskPal{{Rgba8{255, 255, 255, 255}}};
    const PaletteId maskPalId = r.uploadPalette(std::span<const Rgba8>(maskPal));

    ScreenSpaceEffect e = crestRipple(kWide);  // center in viewport px on the Below path
    e.scope = ScreenSpaceEffectScope::Below;

    std::vector<TileCell> cB, cN, cG;
    FrameDrawState fB;
    fB.layers.push_back(cellLayer(bg, kWide, cB));
    const std::vector<Rgba8> B = r.captureViewport(fB);

    auto scene = [&](bool withBelow, std::vector<TileCell>& cells, std::vector<Sprite>& keepS) {
        FrameDrawState f;
        f.layers.push_back(cellLayer(bg, kWide, cells));
        Sprite lens{.key = "lens", .x = (kWide.width - kLensD) / 2, .y = (kWide.height - kLensD) / 2,
                    .size = AssetDimensions{.width = kLensD, .height = kLensD},
                    .atlas = maskAtlas, .tile = 0, .palette = maskPalId};
        if (withBelow) lens.effects = {e};
        keepS = {lens};
        DrawLayer sp{.key = "sprites"};
        sp.z = 10; sp.size = kWide;
        sp.content = SpriteContent{.sprites = std::span<const Sprite>(keepS)};
        f.layers.push_back(sp);
        return f;
    };
    std::vector<Sprite> sN, sG;
    const FrameDrawState fN = scene(false, cN, sN);
    const FrameDrawState fG = scene(true, cG, sG);
    const std::vector<Rgba8> N = r.captureViewport(fN);
    const std::vector<Rgba8> G = r.captureViewport(fG);
    ASSERT_EQ(N.size(), B.size());
    ASSERT_EQ(G.size(), B.size());

    int covered = 0, moved = 0;
    for (int py = 0; py < kWide.height; ++py) {
        for (int px = 0; px < kWide.width; ++px) {
            const std::size_t i = static_cast<std::size_t>(py) * kWide.width + px;
            if (exactEq(N[i], B[i])) {
                EXPECT_TRUE(exactEq(G[i], B[i])) << "off-silhouette pixel (" << px << "," << py << ") changed";
                continue;
            }
            ++covered;
            Rgba8 want{};
            if (!sceneExpectation(e, kWide, px, py, B, want)) continue;
            EXPECT_LE(chDelta(G[i], want), 2) << "Below ripple at (" << px << "," << py << ")";
            if (!exactEq(G[i], B[i])) ++moved;
        }
    }
    EXPECT_GT(covered, 0);
    EXPECT_GT(moved, 0) << "the lens moved no pixel of the scene, so the match is inert";
}

}  // namespace
