// What the window shows under each fill, read back from the GPU and held against the blit stated on the CPU.
//
// Renderer::captureOutput draws a frame into a target of a given size as the window would show it — the scale
// mode, the pixel aspect and the sampling all applied, the bars opaque black. detail::blitToOutput (output_blit.h)
// states, pixel for pixel, what that blit makes of the composed viewport, so each case composes a picture, captures
// it at a size, and compares the two: exactly where the blit copies a texel, within one 8-bit step where it blends
// two. The CPU blit centers the picture, so a case whose window is not wider than tall places it at the center,
// where PicturePlacement::Auto would put it at the top. Under ScaleMode::Integer the output is the viewport's nearest upscale; under ScaleMode::Fractional at a
// whole multiple it is the same image; at other sizes every texel is a solid block with one blended pixel on each
// block edge; the pixel aspect stretches the picture by its ratio; Bilinear softens the fractional picture and
// leaves a one-to-one blit alone; a window smaller than the viewport shows it shrunk.
//
// The first two cases run with no device: they pin the config fields and the renderer's defaults. The rest are
// device-backed (a GPU device, no display — the harness the image-layer and golden-readback tests use, so they run
// on a software rasterizer in CI). The picture is a truecolor image whose every texel differs from its neighbors
// and from the texels a cell away, so a block drawn one texel off, or a blend weighted wrong, shows.

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include <SDL3/SDL.h>

#include "retropp/draw_state.h"
#include "retropp/engine_config.h"
#include "retropp/geometry.h"
#include "retropp/output.h"
#include "retropp/output_blit.h"
#include "retropp/palette.h"
#include "retropp/raster_content.h"
#include "retropp/renderer.h"
#include "retropp/viewport.h"

namespace {

using namespace retropp;

// ── The config and the renderer's defaults ─────────────────────────────────────────────────────

// A default config fills the window at whole multiples with square pixels — on Android at the largest scale that
// fits — and so does a renderer that no setActive() has seeded.
TEST(FractionalScalingConfig, TheConfigDefaultsAreIntegerAndSquare) {
#if defined(__ANDROID__)
    constexpr ScaleMode kPlatformFill = ScaleMode::Fractional;
#else
    constexpr ScaleMode kPlatformFill = ScaleMode::Integer;
#endif
    EXPECT_EQ(EnhancementToggles{}.scale, kPlatformFill);
    EXPECT_EQ(EnhancementToggles{}.pixelAspect, PixelAspect::Square);
    EXPECT_EQ(Renderer::defaultScaleMode, kPlatformFill);
    EXPECT_EQ(Renderer::defaultPixelAspect, PixelAspect::Square);
}

// setActive() hands the config's fill and pixel aspect to the renderer's defaults, so a bare renderer starts with
// them. The defaults are process-wide, so the case puts the baseline back before it ends.
TEST(FractionalScalingConfig, SetActiveSeedsTheScaleModeAndThePixelAspect) {
    const ScaleMode   savedScale  = Renderer::defaultScaleMode;
    const PixelAspect savedAspect = Renderer::defaultPixelAspect;

    EngineConfig config{};
    config.identity                 = {.organization = "Retro++", .application = "FractionalScalingTest"};
    config.enhancements.scale       = ScaleMode::Fractional;
    config.enhancements.pixelAspect = PixelAspect::Genesis;
    EngineConfig::setActive(config);
    EXPECT_EQ(Renderer::defaultScaleMode, ScaleMode::Fractional);
    EXPECT_EQ(Renderer::defaultPixelAspect, PixelAspect::Genesis);

    EngineConfig baseline{};
    baseline.identity = config.identity;
    EngineConfig::setActive(baseline);
    Renderer::defaultScaleMode   = savedScale;
    Renderer::defaultPixelAspect = savedAspect;
}

// ── Device-backed ───────────────────────────────────────────────────────────────────────────────

constexpr int       kW = 64;
constexpr int       kH = 64;
constexpr PixelSize kViewport{kW, kH};
constexpr Rgba8     kBar{.r = 0, .g = 0, .b = 0, .a = 255};

#if defined(_WIN32) && (defined(_M_ARM64) || defined(__aarch64__))
inline constexpr bool kDeviceOptional = true;
#else
inline constexpr bool kDeviceOptional = false;
#endif

// A 64×64 opaque picture whose channels step by a different prime along each axis and again at each 8-pixel cell,
// so no texel matches its neighbor or the texel a cell over. Blue is never zero, so no texel is the bars' black.
std::vector<Rgba8> picture() {
    std::vector<Rgba8> pixels(static_cast<std::size_t>(kW) * static_cast<std::size_t>(kH));
    for (int y = 0; y < kH; ++y) {
        for (int x = 0; x < kW; ++x) {
            const int cx = x / 8;
            const int cy = y / 8;
            pixels[static_cast<std::size_t>(y) * kW + static_cast<std::size_t>(x)] = Rgba8{
                .r = static_cast<std::uint8_t>((37 * x + 59 * y + 11 * cx + 13 * cy) % 251),
                .g = static_cast<std::uint8_t>((43 * x + 71 * y + 17 * cx + 23 * cy + 101) % 239),
                .b = static_cast<std::uint8_t>(1 + (47 * x + 79 * y + 29 * cx + 31 * cy) % 233),
                .a = 255};
        }
    }
    return pixels;
}

enum class Tol { Exact, OneStep };

// Every pixel of `got` equals `want` exactly, or within one 8-bit step on each channel; the first pixel that does
// not is named.
void expectImage(const std::vector<Rgba8>& got, const std::vector<Rgba8>& want, PixelSize size, Tol tol,
                 const char* what) {
    ASSERT_EQ(got.size(), static_cast<std::size_t>(size.width) * static_cast<std::size_t>(size.height)) << what;
    ASSERT_EQ(want.size(), got.size()) << what;
    const int limit = tol == Tol::Exact ? 0 : 1;
    const auto off  = [limit](std::uint8_t a, std::uint8_t b) {
        return (a > b ? a - b : b - a) > limit;
    };
    for (std::size_t i = 0; i < got.size(); ++i) {
        const Rgba8& g = got[i];
        const Rgba8& w = want[i];
        if (off(g.r, w.r) || off(g.g, w.g) || off(g.b, w.b) || off(g.a, w.a)) {
            ADD_FAILURE() << what << ": pixel (" << i % static_cast<std::size_t>(size.width) << ", "
                          << i / static_cast<std::size_t>(size.width) << ") is (" << int{g.r} << ", " << int{g.g}
                          << ", " << int{g.b} << ", " << int{g.a} << "), want (" << int{w.r} << ", " << int{w.g}
                          << ", " << int{w.b} << ", " << int{w.a} << ")"
                          << (tol == Tol::Exact ? " exactly" : " within one step");
            return;
        }
    }
}

// The smallest rect holding every pixel that is not the bars' black.
IntRect pictureBounds(const std::vector<Rgba8>& image, PixelSize size) {
    int x0 = size.width, y0 = size.height, x1 = -1, y1 = -1;
    for (int y = 0; y < size.height; ++y) {
        for (int x = 0; x < size.width; ++x) {
            const Rgba8& p = image[static_cast<std::size_t>(y) * static_cast<std::size_t>(size.width) +
                                   static_cast<std::size_t>(x)];
            if (p == kBar) continue;
            x0 = std::min(x0, x);
            y0 = std::min(y0, y);
            x1 = std::max(x1, x);
            y1 = std::max(y1, y);
        }
    }
    if (x1 < 0) return IntRect{};
    return IntRect{.x = x0, .y = y0, .width = x1 - x0 + 1, .height = y1 - y0 + 1};
}

class FractionalScalingDeviceTest : public ::testing::Test {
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
    }

    // A windowless renderer on the 64×64 viewport, interpolation off, showing the picture on one image layer.
    struct Scene {
        Renderer       renderer;
        FrameDrawState frame;
    };
    static void show(Scene& scene) {
        scene.renderer.automaticInterpolation(false);
        const std::vector<Rgba8> pixels = picture();
        const ImageId image = scene.renderer.uploadImage(std::span<const Rgba8>(pixels), kW, kH);
        DrawLayer layer{.key = ObjectKey{"picture"}};
        layer.z       = 0;
        layer.size    = kViewport;
        layer.content = RasterContent{.image = image};
        scene.frame.layers = {layer};
    }
};

// Under the Integer fill the output is the viewport's nearest upscale by the largest whole multiple that fits,
// centered, and every pixel beside it is the bars' opaque black: 197×201 holds 192×192 at (2, 4).
TEST_F(FractionalScalingDeviceTest, IntegerModeOutputIsTheViewportNearestUpscaledAndTheBarsAreBlack) {
    Scene scene{.renderer = Renderer{device_, /*window=*/nullptr, ViewportResolution{kW, kH}}};
    show(scene);
    scene.renderer.scaleMode(ScaleMode::Integer);
    scene.renderer.picturePlacement(PicturePlacement::Center);  // 197×201 is taller than wide
    const std::vector<Rgba8> src = scene.renderer.captureViewport(scene.frame);

    constexpr PixelSize      out{197, 201};
    const std::vector<Rgba8> got = scene.renderer.captureOutput(scene.frame, out);
    expectImage(got, detail::blitToOutput(src, kViewport, kViewport, out, ScaleMode::Integer, PixelAspect::Square,
                                          SamplingMode::Nearest),
                out, Tol::Exact, "Integer at 197x201");

    // The same thing said directly: the block is the upscale by 3, the rest is black.
    ASSERT_EQ(got.size(), static_cast<std::size_t>(out.width) * static_cast<std::size_t>(out.height));
    for (int y = 0; y < out.height; ++y) {
        for (int x = 0; x < out.width; ++x) {
            const bool  inBlock = x >= 2 && x < 194 && y >= 4 && y < 196;
            const Rgba8 want    = inBlock ? src[static_cast<std::size_t>((y - 4) / 3) * kW +
                                                static_cast<std::size_t>((x - 2) / 3)]
                                          : kBar;
            const Rgba8& p = got[static_cast<std::size_t>(y) * static_cast<std::size_t>(out.width) +
                                 static_cast<std::size_t>(x)];
            if (!(p == want)) {
                ADD_FAILURE() << "pixel (" << x << ", " << y << ") is not "
                              << (inBlock ? "the nearest upscale's texel" : "the bars' black");
                return;
            }
        }
    }
}

// At a window that is a whole multiple of the viewport the fractional fill draws exactly what the integer fill
// draws, under either sampling.
TEST_F(FractionalScalingDeviceTest, FractionalModeAtAWholeMultipleEqualsIntegerMode) {
    Scene scene{.renderer = Renderer{device_, /*window=*/nullptr, ViewportResolution{kW, kH}}};
    show(scene);
    constexpr PixelSize out{192, 192};
    for (const SamplingMode sampling : {SamplingMode::Nearest, SamplingMode::Bilinear}) {
        scene.renderer.samplingMode(sampling);
        scene.renderer.scaleMode(ScaleMode::Integer);
        const std::vector<Rgba8> integer = scene.renderer.captureOutput(scene.frame, out);
        scene.renderer.scaleMode(ScaleMode::Fractional);
        const std::vector<Rgba8> fractional = scene.renderer.captureOutput(scene.frame, out);
        expectImage(fractional, integer, out, Tol::Exact,
                    sampling == SamplingMode::Nearest ? "Fractional vs Integer, Nearest, 192x192"
                                                      : "Fractional vs Integer, Bilinear, 192x192");
    }
}

// At sizes no whole multiple fits, the crisp fractional blit matches the blit stated on the CPU: within one step
// everywhere, and exactly at every pixel whose footprint lies inside one texel. With interpolation on, the frame
// composes at the smaller axis's whole scale of the fit, and the blit upscales that grid the same way.
TEST_F(FractionalScalingDeviceTest, FractionalModeMatchesTheMirrorAtNonWholeSizes) {
    Scene scene{.renderer = Renderer{device_, /*window=*/nullptr, ViewportResolution{kW, kH}}};
    show(scene);
    scene.renderer.scaleMode(ScaleMode::Fractional);
    scene.renderer.picturePlacement(PicturePlacement::Center);  // 97×213 is taller than wide

    // Every output pixel whose fetch lands on a texel's center on both axes, by the mirror's own arithmetic.
    const auto singleTexel = [](PixelSize composed, PixelSize out, int x, int y) {
        const IntRect dest = fractionalScaleToFitRect(out, kViewport, PixelAspect::Square);
        if (x < dest.x || x >= dest.x + dest.width || y < dest.y || y >= dest.y + dest.height) return false;
        const float rx = static_cast<float>(dest.width) / static_cast<float>(composed.width);
        const float ry = static_cast<float>(dest.height) / static_cast<float>(composed.height);
        const float tx = (static_cast<float>(x) + 0.5f - static_cast<float>(dest.x)) * (1.0f / rx);
        const float ty = (static_cast<float>(y) + 0.5f - static_cast<float>(dest.y)) * (1.0f / ry);
        const float fx = detail::fractionalBlitTexel(tx, rx);
        const float fy = detail::fractionalBlitTexel(ty, ry);
        return fx - std::floor(fx) == 0.5f && fy - std::floor(fy) == 0.5f;
    };
    const auto check = [&](const std::vector<Rgba8>& src, PixelSize composed, PixelSize out, const char* what) {
        const std::vector<Rgba8> got  = scene.renderer.captureOutput(scene.frame, out);
        const std::vector<Rgba8> want = detail::blitToOutput(src, composed, kViewport, out, ScaleMode::Fractional,
                                                             PixelAspect::Square, SamplingMode::Nearest);
        expectImage(got, want, out, Tol::OneStep, what);
        ASSERT_EQ(got.size(), want.size());
        int singles = 0;
        for (int y = 0; y < out.height; ++y) {
            for (int x = 0; x < out.width; ++x) {
                if (!singleTexel(composed, out, x, y)) continue;
                ++singles;
                const std::size_t i = static_cast<std::size_t>(y) * static_cast<std::size_t>(out.width) +
                                      static_cast<std::size_t>(x);
                if (!(got[i] == want[i])) {
                    ADD_FAILURE() << what << ": pixel (" << x << ", " << y
                                  << ") lies inside one texel and is not that texel exactly";
                    return;
                }
            }
        }
        EXPECT_GT(singles, 0) << what;
    };

    const std::vector<Rgba8> src = scene.renderer.captureViewport(scene.frame);
    check(src, kViewport, PixelSize{150, 150}, "Fractional at 150x150");
    check(src, kViewport, PixelSize{300, 170}, "Fractional at 300x170");
    check(src, kViewport, PixelSize{97, 213}, "Fractional at 97x213");

    // 150×150 fills at 150×150, whose smaller whole scale is 2: the frame composes at 128×128.
    scene.renderer.automaticInterpolation(true);
    ASSERT_EQ(composeScaleForRect(fractionalScaleToFitRect({150, 150}, kViewport, PixelAspect::Square), kViewport,
                                  16),
              2);
    const std::vector<Rgba8> src2 = scene.renderer.captureViewport(scene.frame, 2);
    check(src2, PixelSize{128, 128}, PixelSize{150, 150}, "Fractional at 150x150 over a 2x compose");
}

// A pixel aspect stretches the picture by its ratio: an 8:7 pixel draws the 64×64 viewport 229 wide by 200 tall in
// a 400×200 window, centered, and the picture matches the CPU blit.
TEST_F(FractionalScalingDeviceTest, APixelAspectStretchesThePictureByTheRatio) {
    Scene scene{.renderer = Renderer{device_, /*window=*/nullptr, ViewportResolution{kW, kH}}};
    show(scene);
    scene.renderer.scaleMode(ScaleMode::Fractional);
    scene.renderer.pixelAspect(PixelAspect::Snes);
    const std::vector<Rgba8> src = scene.renderer.captureViewport(scene.frame);

    constexpr PixelSize      out{400, 200};
    const std::vector<Rgba8> got = scene.renderer.captureOutput(scene.frame, out);
    EXPECT_EQ(pictureBounds(got, out), fractionalScaleToFitRect(out, kViewport, PixelAspect::Snes));
    EXPECT_EQ(pictureBounds(got, out), (IntRect{.x = 85, .y = 0, .width = 229, .height = 200}));
    expectImage(got, detail::blitToOutput(src, kViewport, kViewport, out, ScaleMode::Fractional, PixelAspect::Snes,
                                          SamplingMode::Nearest),
                out, Tol::OneStep, "Fractional, 8:7, at 400x200");
}

// Under the fractional fill, Bilinear is a softer picture than Nearest and matches the CPU's plain bilinear blit.
// Where the blit is one-to-one — the default path at a whole multiple, which composes at the window's own scale —
// the two samplings draw the same image.
TEST_F(FractionalScalingDeviceTest, BilinearSamplingSoftensUnderFractionalAndNotAtAWholeMultiple) {
    Scene scene{.renderer = Renderer{device_, /*window=*/nullptr, ViewportResolution{kW, kH}}};
    show(scene);
    scene.renderer.scaleMode(ScaleMode::Fractional);
    const std::vector<Rgba8> src = scene.renderer.captureViewport(scene.frame);

    constexpr PixelSize out{150, 150};
    scene.renderer.samplingMode(SamplingMode::Nearest);
    const std::vector<Rgba8> nearest = scene.renderer.captureOutput(scene.frame, out);
    scene.renderer.samplingMode(SamplingMode::Bilinear);
    const std::vector<Rgba8> bilinear = scene.renderer.captureOutput(scene.frame, out);
    int differing = 0;
    for (std::size_t i = 0; i < nearest.size() && i < bilinear.size(); ++i) {
        if (!(nearest[i] == bilinear[i])) ++differing;
    }
    EXPECT_GE(differing, 1) << "Bilinear drew the same image as Nearest at 150x150";
    expectImage(bilinear, detail::blitToOutput(src, kViewport, kViewport, out, ScaleMode::Fractional,
                                               PixelAspect::Square, SamplingMode::Bilinear),
                out, Tol::OneStep, "Fractional, Bilinear, at 150x150");

    // 192×192 with interpolation on composes at 3× (192×192), so the blit copies one texel to one pixel.
    scene.renderer.automaticInterpolation(true);
    constexpr PixelSize whole{192, 192};
    scene.renderer.samplingMode(SamplingMode::Nearest);
    const std::vector<Rgba8> wholeNearest = scene.renderer.captureOutput(scene.frame, whole);
    scene.renderer.samplingMode(SamplingMode::Bilinear);
    const std::vector<Rgba8> wholeBilinear = scene.renderer.captureOutput(scene.frame, whole);
    expectImage(wholeBilinear, wholeNearest, whole, Tol::Exact, "Bilinear vs Nearest at 192x192, one-to-one");
}

// A window smaller than the viewport shows the picture shrunk to fit it: 40×50 holds the 64×64 viewport at 40×40,
// five rows down, and the picture matches the CPU blit.
TEST_F(FractionalScalingDeviceTest, ASmallerDrawableShrinksThePicture) {
    Scene scene{.renderer = Renderer{device_, /*window=*/nullptr, ViewportResolution{kW, kH}}};
    show(scene);
    scene.renderer.scaleMode(ScaleMode::Fractional);
    scene.renderer.picturePlacement(PicturePlacement::Center);  // 40×50 is taller than wide
    const std::vector<Rgba8> src = scene.renderer.captureViewport(scene.frame);

    constexpr PixelSize      out{40, 50};
    const std::vector<Rgba8> got = scene.renderer.captureOutput(scene.frame, out);
    EXPECT_EQ(pictureBounds(got, out), fractionalScaleToFitRect(out, kViewport, PixelAspect::Square));
    EXPECT_EQ(pictureBounds(got, out), (IntRect{.x = 0, .y = 5, .width = 40, .height = 40}));
    expectImage(got, detail::blitToOutput(src, kViewport, kViewport, out, ScaleMode::Fractional,
                                          PixelAspect::Square, SamplingMode::Nearest),
                out, Tol::OneStep, "Fractional at 40x50");
}

}  // namespace
