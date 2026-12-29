#include "retropp/virtual_controls.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <span>
#include <string>
#include <utility>

#include "control_glyphs.h"
#include "control_sampling.h"
#include "retropp/input_actions.h"  // kStickDirThreshold, ActionMap, VirtualControl
#include "retropp/transform.h"

namespace retropp {

namespace detail {

namespace {

// A pixel's center relative to a control's center: the pixel at `at` is the unit square from `at` to `at` + 1.
[[nodiscard]] Vec2 pixelCenter(Vec2i center, Vec2i at) noexcept {
    return Vec2{static_cast<float>(at.x - center.x) + 0.5f, static_cast<float>(at.y - center.y) + 0.5f};
}

// The distance from `q` to a pill's core — the segment its semicircular ends are drawn about — and the radius of
// those ends, for a pill `width` × `height` centered on the origin. The pill is every point within the radius of its
// core.
struct PillReach {
    float distance = 0.0f;
    float radius   = 0.0f;
};
[[nodiscard]] PillReach pillReach(Vec2 q, int width, int height) noexcept {
    const float a = static_cast<float>(width) / 2.0f;
    const float b = static_cast<float>(height) / 2.0f;
    if (a >= b) {
        const float dx = std::max(std::abs(q.x) - (a - b), 0.0f);
        return PillReach{.distance = std::hypot(dx, q.y), .radius = b};
    }
    const float dy = std::max(std::abs(q.y) - (b - a), 0.0f);
    return PillReach{.distance = std::hypot(q.x, dy), .radius = a};
}

[[nodiscard]] float lengthOf(Vec2 v) noexcept { return std::hypot(v.x, v.y); }

[[nodiscard]] ControlPixels blank(int width, int height) {
    return ControlPixels{.width   = width,
                         .height  = height,
                         .indices = std::vector<std::uint8_t>(static_cast<std::size_t>(width) *
                                                              static_cast<std::size_t>(height), 0)};
}

void put(ControlPixels& px, int x, int y, std::uint8_t index) noexcept {
    px.indices[static_cast<std::size_t>(y) * static_cast<std::size_t>(px.width) + static_cast<std::size_t>(x)] = index;
}

[[nodiscard]] const ObjectKey& keyOf(const AnyVirtualControl& control) noexcept {
    return std::visit([](const auto& c) -> const ObjectKey& { return c.key; }, control);
}

}  // namespace

const ControlPlace& placeOf(const AnyVirtualControl& control, bool landscape) noexcept {
    return std::visit([&](const auto& c) -> const ControlPlace& { return landscape ? c.landscape : c.portrait; },
                      control);
}

Vec2i placeControl(const ControlPlace& place, IntRect canvas, PixelSize picture) noexcept {
    const IntRect r = place.to == AnchorTo::Canvas ? canvas : IntRect{0, 0, picture.width, picture.height};
    const int     left   = r.x;
    const int     middle = r.x + r.width / 2;
    const int     right  = r.x + r.width;
    const int     top    = r.y;
    const int     center = r.y + r.height / 2;
    const int     bottom = r.y + r.height;
    Vec2i         p{};
    switch (place.anchor) {
        case ControlAnchor::TopLeft: p = Vec2i{left, top}; break;
        case ControlAnchor::Top: p = Vec2i{middle, top}; break;
        case ControlAnchor::TopRight: p = Vec2i{right, top}; break;
        case ControlAnchor::Left: p = Vec2i{left, center}; break;
        case ControlAnchor::Center: p = Vec2i{middle, center}; break;
        case ControlAnchor::Right: p = Vec2i{right, center}; break;
        case ControlAnchor::BottomLeft: p = Vec2i{left, bottom}; break;
        case ControlAnchor::Bottom: p = Vec2i{middle, bottom}; break;
        case ControlAnchor::BottomRight: p = Vec2i{right, bottom}; break;
    }
    return Vec2i{p.x + place.offset.x, p.y + place.offset.y};
}

int scaledSize(int size, float scale) noexcept {
    if (size <= 0) return 0;
    return std::max(1, static_cast<int>(std::lround(static_cast<float>(size) * scale)));
}

Vec2i shapeHalf(const ControlShape& shape, float scale) noexcept {
    return std::visit(
        [&](const auto& s) -> Vec2i {
            using S = std::decay_t<decltype(s)>;
            if constexpr (std::is_same_v<S, Disc>) {
                const int r = scaledSize(s.radius, scale);
                return Vec2i{r, r};
            } else {
                return Vec2i{(scaledSize(s.width, scale) + 1) / 2, (scaledSize(s.height, scale) + 1) / 2};
            }
        },
        shape);
}

bool discContains(int radius, Vec2i center, Vec2i at) noexcept {
    const Vec2  q = pixelCenter(center, at);
    const float r = static_cast<float>(radius);
    return q.x * q.x + q.y * q.y <= r * r;
}

bool shapeContains(const ControlShape& shape, float scale, Vec2i center, Vec2i at) noexcept {
    const Vec2 q = pixelCenter(center, at);
    return std::visit(
        [&](const auto& s) -> bool {
            using S = std::decay_t<decltype(s)>;
            if constexpr (std::is_same_v<S, Disc>) {
                return discContains(scaledSize(s.radius, scale), center, at);
            } else if constexpr (std::is_same_v<S, Pill>) {
                const PillReach reach = pillReach(q, scaledSize(s.width, scale), scaledSize(s.height, scale));
                return reach.distance <= reach.radius;
            } else {
                return std::abs(q.x) <= static_cast<float>(scaledSize(s.width, scale)) / 2.0f &&
                       std::abs(q.y) <= static_cast<float>(scaledSize(s.height, scale)) / 2.0f;
            }
        },
        shape);
}

bool controlContains(const AnyVirtualControl& control, float scale, Vec2i center, Vec2i at) noexcept {
    return std::visit(
        [&](const auto& c) -> bool {
            using C = std::decay_t<decltype(c)>;
            if constexpr (std::is_same_v<C, VirtualButton>) {
                return shapeContains(c.shape, scale, center, at);
            } else {
                return discContains(scaledSize(c.radius, scale), center, at);
            }
        },
        control);
}

std::optional<std::size_t> controlAt(const VirtualControls& controls, IntRect canvas, PixelSize picture, Vec2i at) {
    const bool landscape = arrangementFor(canvas);
    for (std::size_t i = 0; i < controls.controls.size(); ++i) {
        const AnyVirtualControl& control = controls.controls[i];
        const ControlPlace&      place   = placeOf(control, landscape);
        if (controlContains(control, place.scale, placeControl(place, canvas, picture), at)) return i;
    }
    return std::nullopt;
}

DpadDirections dpadDirections(Vec2i offset, int radius) noexcept {
    const float dx   = static_cast<float>(offset.x);
    const float dy   = static_cast<float>(offset.y);
    const float dead = static_cast<float>(radius) / 4.0f;
    if (dx * dx + dy * dy < dead * dead) return DpadDirections{};
    // The sector: the angle in eighths of a turn, 0 along +x, counting toward +y (down); a cardinal sector spans
    // ±22.5° about its axis.
    constexpr float kEighth = 0.7853981633974483f;  // π / 4
    const long      sector  = ((std::lround(std::atan2(dy, dx) / kEighth) % 8) + 8) % 8;
    switch (sector) {
        case 0: return DpadDirections{.right = true};
        case 1: return DpadDirections{.down = true, .right = true};
        case 2: return DpadDirections{.down = true};
        case 3: return DpadDirections{.down = true, .left = true};
        case 4: return DpadDirections{.left = true};
        case 5: return DpadDirections{.up = true, .left = true};
        case 6: return DpadDirections{.up = true};
        default: return DpadDirections{.up = true, .right = true};
    }
}

ControlReadings sampleControls(const VirtualControls& controls, IntRect canvas, PixelSize picture,
                               std::span<const FingerAt> fingers, const StickResponse& stick) {
    ControlReadings readings(controls.controls.size());
    const bool      landscape = arrangementFor(canvas);
    for (std::size_t i = 0; i < controls.controls.size(); ++i) {
        const AnyVirtualControl& control = controls.controls[i];
        const ControlPlace&      place   = placeOf(control, landscape);
        const Vec2i              center  = placeControl(place, canvas, picture);
        ControlReading&          out     = readings[i];
        // The finger that came down on this control and is still down.
        const auto downFinger = [&]() -> const FingerAt* {
            for (const FingerAt& f : fingers) {
                if (f.down && f.control == i) return &f;
            }
            return nullptr;
        };
        std::visit(
            [&](const auto& c) {
                using C = std::decay_t<decltype(c)>;
                if constexpr (std::is_same_v<C, VirtualButton>) {
                    for (const FingerAt& f : fingers) {
                        if (f.down && shapeContains(c.shape, place.scale, center, f.pos)) out.held = true;
                    }
                } else if constexpr (std::is_same_v<C, VirtualDpad>) {
                    const int       radius = scaledSize(c.radius, place.scale);
                    const FingerAt* driver = downFinger();
                    if (driver == nullptr) {
                        for (const FingerAt& f : fingers) {
                            if (f.down && discContains(radius, center, f.pos)) {
                                driver = &f;
                                break;
                            }
                        }
                    }
                    if (driver == nullptr) return;
                    const DpadDirections d =
                        dpadDirections(Vec2i{driver->pos.x - center.x, driver->pos.y - center.y}, radius);
                    out.up        = d.up;
                    out.down      = d.down;
                    out.left      = d.left;
                    out.right     = d.right;
                    out.held      = d.up || d.down || d.left || d.right;
                    out.direction = Vec2{(d.right ? 1.0f : 0.0f) - (d.left ? 1.0f : 0.0f),
                                         (d.down ? 1.0f : 0.0f) - (d.up ? 1.0f : 0.0f)};
                } else {
                    const FingerAt* driver = downFinger();
                    if (driver == nullptr) return;
                    const float radius = static_cast<float>(scaledSize(c.radius, place.scale));
                    Vec2        raw{static_cast<float>(driver->pos.x - center.x) / radius,
                             static_cast<float>(driver->pos.y - center.y) / radius};
                    const float length = lengthOf(raw);
                    if (length > 1.0f) raw = Vec2{raw.x / length, raw.y / length};
                    out.held   = true;
                    out.raw    = raw;
                    out.vector = applyStickResponse(raw.x, raw.y, stick);
                    out.up     = -out.vector.y >= kStickDirThreshold;
                    out.down   = out.vector.y >= kStickDirThreshold;
                    out.left   = -out.vector.x >= kStickDirThreshold;
                    out.right  = out.vector.x >= kStickDirThreshold;
                }
            },
            control);
    }
    return readings;
}

PartReading readPart(const VirtualControls& controls, const ControlReadings& readings, std::string_view key,
                     ControlPart part) noexcept {
    const std::size_t count = std::min(controls.controls.size(), readings.size());
    for (std::size_t i = 0; i < count; ++i) {
        if (keyOf(controls.controls[i]).value != key) continue;
        const ControlReading& r = readings[i];
        return std::visit(
            [&](const auto& c) -> PartReading {
                using C = std::decay_t<decltype(c)>;
                if constexpr (std::is_same_v<C, VirtualButton>) {
                    if (part != ControlPart::Press) return PartReading{};
                    return PartReading{.held = r.held, .value = r.held ? Vec2{1.0f, 0.0f} : Vec2{}};
                } else {
                    // A D-pad's value is its unit direction, a stick's its deflection, for each of its parts.
                    const Vec2 value = std::is_same_v<C, VirtualDpad> ? r.direction : r.vector;
                    switch (part) {
                        case ControlPart::Press: return PartReading{};
                        case ControlPart::Up: return PartReading{.held = r.up, .value = value};
                        case ControlPart::Down: return PartReading{.held = r.down, .value = value};
                        case ControlPart::Left: return PartReading{.held = r.left, .value = value};
                        case ControlPart::Right: return PartReading{.held = r.right, .value = value};
                        case ControlPart::Vector: return PartReading{.held = r.held, .value = value};
                    }
                    return PartReading{};
                }
            },
            controls.controls[i]);
    }
    return PartReading{};
}

ControlPixels rasterDisc(int radius, float rimWidth) {
    ControlPixels px = blank(2 * radius, 2 * radius);
    const float   r  = static_cast<float>(radius);
    for (int y = 0; y < px.height; ++y) {
        for (int x = 0; x < px.width; ++x) {
            const float d = std::hypot(static_cast<float>(x - radius) + 0.5f, static_cast<float>(y - radius) + 0.5f);
            if (d <= r - rimWidth) {
                put(px, x, y, 1);
            } else if (d <= r) {
                put(px, x, y, 2);
            }
        }
    }
    return px;
}

ControlPixels rasterShape(const ControlShape& shape, float scale) {
    const Vec2i half = shapeHalf(shape, scale);
    return std::visit(
        [&](const auto& s) -> ControlPixels {
            using S = std::decay_t<decltype(s)>;
            if constexpr (std::is_same_v<S, Disc>) {
                return rasterDisc(scaledSize(s.radius, scale), 1.5f);
            } else {
                ControlPixels px = blank(2 * half.x, 2 * half.y);
                const int     w  = scaledSize(s.width, scale);
                const int     h  = scaledSize(s.height, scale);
                for (int y = 0; y < px.height; ++y) {
                    for (int x = 0; x < px.width; ++x) {
                        if constexpr (std::is_same_v<S, Pill>) {
                            const Vec2 q{static_cast<float>(x - half.x) + 0.5f, static_cast<float>(y - half.y) + 0.5f};
                            const PillReach reach = pillReach(q, w, h);
                            if (reach.distance <= reach.radius - 1.5f) {
                                put(px, x, y, 1);
                            } else if (reach.distance <= reach.radius) {
                                put(px, x, y, 2);
                            }
                        } else {
                            const bool rim = x == 0 || y == 0 || x == px.width - 1 || y == px.height - 1;
                            put(px, x, y, rim ? 2 : 1);
                        }
                    }
                }
                return px;
            }
        },
        shape);
}

ControlPixels rasterDpadDisc(int radius) {
    ControlPixels px   = rasterDisc(radius, 1.5f);
    const int     side = radius * 5 / 8;
    const int     from = radius - side / 2;
    for (int y = from; y < from + side; ++y) {
        for (int x = from; x < from + side; ++x) put(px, x, y, 2);
    }
    return px;
}

std::array<ControlPixels, 4> rasterDpadArms(int radius, float scale) {
    const int side = radius * 5 / 8;
    // The up arm: its end at row 0, the arrow's tip `tip` rows in, widening over `depth` rows to its base.
    const int   tip      = static_cast<int>(std::lround(4.0f * scale));
    const int   depth    = std::max(2, static_cast<int>(std::lround(6.0f * scale)));
    const float halfBase = 5.0f * scale;
    const float axis     = static_cast<float>(side) / 2.0f;
    ControlPixels up = blank(side, side);
    for (int v = 0; v < side; ++v) {
        for (int u = 0; u < side; ++u) {
            std::uint8_t index = 2;
            if (v >= tip && v < tip + depth) {
                const float allowed =
                    0.5f + static_cast<float>(v - tip) * (halfBase - 0.5f) / static_cast<float>(depth - 1);
                if (std::abs(static_cast<float>(u) + 0.5f - axis) <= allowed) index = 3;
            }
            put(up, u, v, index);
        }
    }
    ControlPixels down  = blank(side, side);
    ControlPixels left  = blank(side, side);
    ControlPixels right = blank(side, side);
    for (int y = 0; y < side; ++y) {
        for (int x = 0; x < side; ++x) {
            put(down, x, y, up.at(x, side - 1 - y));
            put(left, x, y, up.at(y, x));
            put(right, x, y, up.at(y, side - 1 - x));
        }
    }
    return {std::move(up), std::move(down), std::move(left), std::move(right)};
}

ControlPixels rasterGlyph(std::size_t glyphIndex) {
    ControlPixels px = blank(8, 8);
    if (glyphIndex >= kControlGlyphCount) return px;
    const ControlGlyph& glyph = controlGlyph(glyphIndex);
    for (int row = 0; row < 7; ++row) {
        for (int col = 0; col < 5; ++col) {
            if ((glyph[static_cast<std::size_t>(row)] >> (4 - col)) & 1) put(px, 1 + col, row, 3);
        }
    }
    return px;
}

ControlSampler::~ControlSampler() = default;

namespace {

// The sampler the platform holds: the handed value and its last readings.
class HeldControls final : public ControlSampler {
public:
    explicit HeldControls(const VirtualControls& controls) : controls_(controls) {}

    [[nodiscard]] const VirtualControls& controls() const noexcept override { return controls_; }
    [[nodiscard]] std::optional<std::size_t> controlAt(IntRect canvas, PixelSize picture, Vec2i at) const override {
        return detail::controlAt(controls_, canvas, picture, at);
    }
    void sample(IntRect canvas, PixelSize picture, std::span<const FingerAt> fingers,
                const StickResponse& stick) override {
        readings_ = sampleControls(controls_, canvas, picture, fingers, stick);
    }
    [[nodiscard]] PartReading reading(std::string_view key, ControlPart part) const noexcept override {
        return readPart(controls_, readings_, key, part);
    }

private:
    VirtualControls controls_;
    ControlReadings readings_;
};

}  // namespace

void setControlSampler(std::unique_ptr<ControlSampler>& slot, const VirtualControls& controls) {
    slot = std::make_unique<HeldControls>(controls);
}

const VirtualControls& controlsOf(const std::unique_ptr<ControlSampler>& slot) noexcept {
    static const VirtualControls kNone{};
    return slot ? slot->controls() : kNone;
}

}  // namespace detail

// ── VirtualControls ──────────────────────────────────────────────────────────────────────────────────────

namespace {

// The id the cursor takes among the fingers under ControlVisibility::Always: no finger's.
constexpr TouchId kCursorId = ~TouchId{0};

void appendInt(std::vector<std::uint8_t>& bytes, int value) {
    std::uint8_t raw[sizeof(int)];
    std::memcpy(raw, &value, sizeof(int));
    bytes.insert(bytes.end(), raw, raw + sizeof(int));
}

void appendColor(std::vector<std::uint8_t>& bytes, Rgba8 c) {
    bytes.insert(bytes.end(), {c.r, c.g, c.b, c.a});
}

// Each control's pieces, in the order they are drawn into the atlas and from it: a button's body; a D-pad's disc
// and its arms up, down, left, right; a stick's base and knob.
[[nodiscard]] std::vector<detail::ControlPixels> piecesOf(const AnyVirtualControl& control, float scale) {
    return std::visit(
        [&](const auto& c) {
            using C = std::decay_t<decltype(c)>;
            std::vector<detail::ControlPixels> pieces;
            if constexpr (std::is_same_v<C, VirtualButton>) {
                pieces.push_back(detail::rasterShape(c.shape, scale));
            } else if constexpr (std::is_same_v<C, VirtualDpad>) {
                const int radius = detail::scaledSize(c.radius, scale);
                pieces.push_back(detail::rasterDpadDisc(radius));
                for (detail::ControlPixels& arm : detail::rasterDpadArms(radius, scale)) pieces.push_back(std::move(arm));
            } else {
                pieces.push_back(detail::rasterDisc(detail::scaledSize(c.radius, scale), 2.0f));
                pieces.push_back(detail::rasterDisc(detail::scaledSize(c.knobRadius, scale), 1.5f));
            }
            return pieces;
        },
        control);
}

[[nodiscard]] constexpr int toCell(int pixels) noexcept { return (pixels + 7) / 8 * 8; }

}  // namespace

AnyVirtualControl* VirtualControls::find(std::string_view key) noexcept {
    for (AnyVirtualControl& control : controls) {
        if (detail::keyOf(control).value == key) return &control;
    }
    return nullptr;
}

const AnyVirtualControl* VirtualControls::find(std::string_view key) const noexcept {
    for (const AnyVirtualControl& control : controls) {
        if (detail::keyOf(control).value == key) return &control;
    }
    return nullptr;
}

void VirtualControls::update(const InputState& in, const Renderer& renderer) {
    state_.canvas            = renderer.canvasBounds();
    state_.picture           = renderer.viewport().size();
    const ActiveDevice device = in.activeDevice();
    state_.shown = visibility == ControlVisibility::Always ||
                   (visibility == ControlVisibility::WhileTouch && device.kind == DeviceKind::Touch);
    const bool live = visibility != ControlVisibility::Never;

    // Every finger, with the control it came down on: remembered from the tick it began, decided at its position
    // when it is new.
    std::vector<detail::FingerAt> fingers;
    std::vector<Remembered>       remembered;
    for (const Touch& t : in.touches()) {
        const bool down = !t.ended && !t.canceled;
        const auto known =
            std::find_if(state_.fingers.begin(), state_.fingers.end(), [&](const Remembered& r) { return r.id == t.id; });
        std::optional<std::size_t> control;
        if (known != state_.fingers.end() && !t.began) {
            control = known->control;
        } else if (live) {
            control = detail::controlAt(*this, state_.canvas, state_.picture, t.pos);
        }
        fingers.push_back(detail::FingerAt{.pos = t.pos, .id = t.id, .down = down, .control = control});
        if (down) remembered.push_back(Remembered{.id = t.id, .control = control});
    }
    state_.fingers = std::move(remembered);
    if (visibility == ControlVisibility::Always && in.mouseHeld(MouseButton::Left) &&
        device.kind != DeviceKind::Touch) {
        fingers.push_back(detail::FingerAt{.pos = in.cursor(), .id = kCursorId, .down = true});
    }

    state_.held.assign(controls.size(), Held{});
    if (!live) return;
    // The knob follows the raw offset, so the look reads no response of the platform's.
    const detail::ControlReadings readings =
        detail::sampleControls(*this, state_.canvas, state_.picture, fingers, StickResponse{});
    for (std::size_t i = 0; i < readings.size(); ++i) {
        const detail::ControlReading& r = readings[i];
        state_.held[i] = Held{.body = r.held, .up = r.up, .down = r.down, .left = r.left, .right = r.right,
                              .knob = r.raw};
    }
}

void VirtualControls::draw(FrameDrawState& frame, Renderer& renderer) {
    if (!state_.shown || controls.empty()) return;
    const bool landscape = detail::arrangementFor(state_.canvas);

    // What the atlas holds: the look's colors and every control's pieces at its scale.
    std::vector<std::uint8_t> signature;
    for (const Rgba8 c : {look.base, look.rim, look.held, look.label}) appendColor(signature, c);
    std::vector<detail::ControlPixels> pieces;
    for (const AnyVirtualControl& control : controls) {
        for (detail::ControlPixels& piece : piecesOf(control, detail::placeOf(control, landscape).scale)) {
            appendInt(signature, piece.width);
            appendInt(signature, piece.height);
            signature.insert(signature.end(), piece.indices.begin(), piece.indices.end());
            pieces.push_back(std::move(piece));
        }
    }

    if (raster_.renderer != &renderer || raster_.signature != signature) {
        if (raster_.renderer == &renderer) {
            renderer.releaseAtlas(raster_.atlas);
            renderer.releasePalette(raster_.rest);
            renderer.releasePalette(raster_.held);
            renderer.releasePalette(raster_.label);
        }
        // The glyphs take the first cells, one each, so glyph g is cell g; the pieces follow on shelves, each from a
        // cell's corner.
        int width = 256;
        for (const detail::ControlPixels& piece : pieces) width = std::max(width, toCell(piece.width));
        const int cellsWide = width / 8;
        const int glyphRows = (static_cast<int>(detail::kControlGlyphCount) + cellsWide - 1) / cellsWide;
        struct Spot {
            int x = 0;
            int y = 0;
        };
        std::vector<Spot> spots;
        int               cursorX = 0;
        int               cursorY = glyphRows * 8;
        int               shelf   = 0;
        for (const detail::ControlPixels& piece : pieces) {
            if (cursorX + toCell(piece.width) > width) {
                cursorX = 0;
                cursorY += shelf;
                shelf = 0;
            }
            spots.push_back(Spot{.x = cursorX, .y = cursorY});
            cursorX += toCell(piece.width);
            shelf = std::max(shelf, toCell(piece.height));
        }
        const int height = cursorY + shelf;
        std::vector<std::uint8_t> atlas(static_cast<std::size_t>(width) * static_cast<std::size_t>(height), 0);
        const auto blit = [&](const detail::ControlPixels& px, int atX, int atY) {
            for (int y = 0; y < px.height; ++y) {
                for (int x = 0; x < px.width; ++x) {
                    atlas[static_cast<std::size_t>(atY + y) * static_cast<std::size_t>(width) +
                          static_cast<std::size_t>(atX + x)] = px.at(x, y);
                }
            }
        };
        for (std::size_t g = 0; g < detail::kControlGlyphCount; ++g) {
            const int cell = static_cast<int>(g);
            blit(detail::rasterGlyph(g), cell % cellsWide * 8, cell / cellsWide * 8);
        }
        raster_.tiles.clear();
        for (std::size_t i = 0; i < pieces.size(); ++i) {
            blit(pieces[i], spots[i].x, spots[i].y);
            raster_.tiles.push_back(static_cast<std::uint16_t>(spots[i].y / 8 * cellsWide + spots[i].x / 8));
        }
        raster_.atlas = renderer.uploadAtlas(atlas.data(), width, height, TransparentIndices::GameBoy).atlasId;
        const std::array<Rgba8, 4> rest{{{0, 0, 0, 0}, look.base, look.rim, look.label}};
        const std::array<Rgba8, 4> held{{{0, 0, 0, 0}, look.held, look.held, look.label}};
        const std::array<Rgba8, 4> label{{{0, 0, 0, 0}, {0, 0, 0, 0}, {0, 0, 0, 0}, look.label}};
        raster_.rest      = renderer.uploadPalette(std::span<const Rgba8>(rest));
        raster_.held      = renderer.uploadPalette(std::span<const Rgba8>(held));
        raster_.label     = renderer.uploadPalette(std::span<const Rgba8>(label));
        raster_.signature = std::move(signature);
        raster_.renderer  = &renderer;
    }

    // Every control's sprites at its place in the canvas.
    raster_.sprites.clear();
    const std::string prefix = "virtual-controls/";
    std::size_t       piece  = 0;
    for (std::size_t i = 0; i < controls.size(); ++i) {
        const AnyVirtualControl& control = controls[i];
        const ControlPlace&      place   = detail::placeOf(control, landscape);
        const Vec2i              center  = detail::placeControl(place, state_.canvas, state_.picture);
        const float              scale   = place.scale;
        const Held               held    = i < state_.held.size() ? state_.held[i] : Held{};
        const std::string        key     = prefix + detail::keyOf(control).value;
        // One engine piece, its top-left `corner` from the center.
        const auto engine = [&](std::string spriteKey, std::size_t at, Vec2i corner, std::int32_t z, bool lit) {
            const detail::ControlPixels& px = pieces[at];
            raster_.sprites.push_back(Sprite{.key     = std::move(spriteKey),
                                             .x       = center.x + corner.x,
                                             .y       = center.y + corner.y,
                                             .z       = z,
                                             .size    = AssetDimensions{px.width, px.height},
                                             .atlas   = raster_.atlas,
                                             .tile    = raster_.tiles[at],
                                             .palette = lit ? raster_.held : raster_.rest});
        };
        // A developer's art, centered at `at` at the control's scale.
        const auto art = [&](std::string spriteKey, const ControlArt& a, Vec2i at, std::int32_t z, bool lit) {
            const float w = static_cast<float>(a.size.width);
            const float h = static_cast<float>(a.size.height);
            raster_.sprites.push_back(
                Sprite{.key       = std::move(spriteKey),
                       .x         = at.x - a.size.width / 2,
                       .y         = at.y - a.size.height / 2,
                       .z         = z,
                       .size      = a.size,
                       .atlas     = a.atlas,
                       .tile      = a.tile,
                       .palette   = lit ? a.heldPalette : a.palette,
                       .transform = Transform::scale(scale, scale, w / 2.0f, h / 2.0f)});
        };
        std::visit(
            [&](const auto& c) {
                using C = std::decay_t<decltype(c)>;
                if constexpr (std::is_same_v<C, VirtualButton>) {
                    const std::size_t body = piece++;
                    if (!c.drawn) return;
                    const Vec2i half = detail::shapeHalf(c.shape, scale);
                    if (c.art) {
                        art(key, *c.art, center, 0, held.body);
                    } else {
                        engine(key, body, Vec2i{-half.x, -half.y}, 0, held.body);
                    }
                    // The label: glyphs 6 pixels apart, the run centered on the control or under its shape.
                    const std::size_t n   = c.label.size();
                    const float       run = (6.0f * static_cast<float>(n) - 1.0f) * scale;
                    const float       left = static_cast<float>(center.x) - run / 2.0f;
                    const float top = c.labelBelow ? static_cast<float>(center.y + half.y) + 2.0f * scale
                                                   : static_cast<float>(center.y) - 3.5f * scale;
                    for (std::size_t g = 0; g < n; ++g) {
                        const std::size_t glyph = detail::controlGlyphIndex(c.label[g]);
                        if (glyph >= detail::kControlGlyphCount) continue;
                        const float x = left + (6.0f * static_cast<float>(g) - 1.0f) * scale;
                        raster_.sprites.push_back(
                            Sprite{.key       = key + "/label/" + std::to_string(g),
                                   .x         = static_cast<int>(std::lround(x)),
                                   .y         = static_cast<int>(std::lround(top)),
                                   .z         = 2,
                                   .atlas     = raster_.atlas,
                                   .tile      = static_cast<std::uint16_t>(glyph),
                                   .palette   = raster_.label,
                                   .transform = Transform::scale(scale, scale)});
                    }
                } else if constexpr (std::is_same_v<C, VirtualDpad>) {
                    const std::size_t disc   = piece;
                    piece += 5;
                    const bool        any    = held.up || held.down || held.left || held.right;
                    if (c.art) {
                        art(key + "/disc", *c.art, center, 0, any);
                        return;
                    }
                    const int radius = detail::scaledSize(c.radius, scale);
                    const int side   = radius * 5 / 8;
                    const int h      = side / 2;
                    engine(key + "/disc", disc, Vec2i{-radius, -radius}, 0, false);
                    engine(key + "/up", disc + 1, Vec2i{-h, -h - side}, 1, held.up);
                    engine(key + "/down", disc + 2, Vec2i{-h, -h + side}, 1, held.down);
                    engine(key + "/left", disc + 3, Vec2i{-h - side, -h}, 1, held.left);
                    engine(key + "/right", disc + 4, Vec2i{-h + side, -h}, 1, held.right);
                } else {
                    const std::size_t base = piece;
                    piece += 2;
                    const int   radius = detail::scaledSize(c.radius, scale);
                    const int   knobR  = detail::scaledSize(c.knobRadius, scale);
                    const Vec2i knob{center.x + static_cast<int>(std::lround(held.knob.x * static_cast<float>(radius))),
                                     center.y + static_cast<int>(std::lround(held.knob.y * static_cast<float>(radius)))};
                    if (c.art) {
                        art(key + "/base", *c.art, center, 0, held.body);
                    } else {
                        engine(key + "/base", base, Vec2i{-radius, -radius}, 0, false);
                    }
                    if (c.knobArt) {
                        art(key + "/knob", *c.knobArt, knob, 1, held.body);
                    } else {
                        raster_.sprites.push_back(Sprite{.key     = key + "/knob",
                                                         .x       = knob.x - knobR,
                                                         .y       = knob.y - knobR,
                                                         .z       = 1,
                                                         .size    = AssetDimensions{2 * knobR, 2 * knobR},
                                                         .atlas   = raster_.atlas,
                                                         .tile    = raster_.tiles[base + 1],
                                                         .palette = held.body ? raster_.held : raster_.rest});
                    }
                }
            },
            control);
    }

    frame.layers.push_back(DrawLayer{.key     = "virtual-controls",
                                     .z       = z,
                                     .size    = state_.picture,
                                     .alpha   = look.alpha,
                                     .content = SpriteContent{.sprites = std::span<const Sprite>(raster_.sprites)}});
    // The renderer is told which layer is the controls', so under Canvas::Output it composes this one over the canvas.
    renderer.controlsLayer_ = frame.layers.back().key.value;
}

// ── The presets ──────────────────────────────────────────────────────────────────────────────────────────

namespace presets {

namespace {

[[nodiscard]] constexpr ControlPlace at(ControlAnchor anchor, int x, int y, AnchorTo to = AnchorTo::Canvas) noexcept {
    return ControlPlace{.anchor = anchor, .to = to, .offset = Vec2i{x, y}};
}

// The row binding `action` to the part `part` of the control keyed `key`, when the caller named the action.
void bindNamed(ActionMap& bindings, ActionRef action, std::string key, ControlPart part = ControlPart::Press) {
    if (action.id >= kMaxActions) return;
    bindings.bindId(action.id, VirtualControl{.control = std::move(key), .part = part});
}

// The rows binding a D-pad keyed "dpad" to the caller's four directions.
void bindDpad(ActionMap& bindings, ActionRef up, ActionRef down, ActionRef left, ActionRef right) {
    bindNamed(bindings, up, "dpad", ControlPart::Up);
    bindNamed(bindings, down, "dpad", ControlPart::Down);
    bindNamed(bindings, left, "dpad", ControlPart::Left);
    bindNamed(bindings, right, "dpad", ControlPart::Right);
}

}  // namespace

VirtualControlPreset gameBoy(const GameBoyActions& actions) {
    VirtualControlPreset preset;
    preset.layout.controls = {
        VirtualDpad{.key       = "dpad",
                    .radius    = 26,
                    .landscape = at(ControlAnchor::Left, 42, 0),
                    .portrait  = at(ControlAnchor::BottomLeft, 42, -72)},
        VirtualButton{.key       = "a",
                      .shape     = Disc{13},
                      .label     = "A",
                      .landscape = at(ControlAnchor::Right, -29, -9),
                      .portrait  = at(ControlAnchor::BottomRight, -29, -81)},
        VirtualButton{.key       = "b",
                      .shape     = Disc{13},
                      .label     = "B",
                      .landscape = at(ControlAnchor::Right, -55, 9),
                      .portrait  = at(ControlAnchor::BottomRight, -55, -63)},
        VirtualButton{.key        = "select",
                      .shape      = Pill{20, 8},
                      .label      = "SELECT",
                      .labelBelow = true,
                      .landscape  = at(ControlAnchor::BottomLeft, 34, -16),
                      .portrait   = at(ControlAnchor::Bottom, -20, -14)},
        VirtualButton{.key        = "start",
                      .shape      = Pill{20, 8},
                      .label      = "START",
                      .labelBelow = true,
                      .landscape  = at(ControlAnchor::BottomRight, -34, -16),
                      .portrait   = at(ControlAnchor::Bottom, 20, -14)},
    };
    bindDpad(preset.bindings, actions.up, actions.down, actions.left, actions.right);
    bindNamed(preset.bindings, actions.a, "a");
    bindNamed(preset.bindings, actions.b, "b");
    bindNamed(preset.bindings, actions.select, "select");
    bindNamed(preset.bindings, actions.start, "start");
    return preset;
}

VirtualControlPreset snes(const SnesActions& actions) {
    // The face buttons sit in a diamond about one center: X above, Y left, A right, B below.
    const auto face = [](ObjectKey key, const char* label, int dx, int dy) {
        return VirtualButton{.key       = std::move(key),
                             .shape     = Disc{21},
                             .label     = label,
                             .landscape = at(ControlAnchor::Right, -79 + dx, dy),
                             .portrait  = at(ControlAnchor::BottomRight, -79 + dx, -96 + dy)};
    };
    VirtualControlPreset preset;
    preset.layout.controls = {
        VirtualDpad{.key       = "dpad",
                    .radius    = 42,
                    .landscape = at(ControlAnchor::Left, 68, 0),
                    .portrait  = at(ControlAnchor::BottomLeft, 68, -96)},
        face("x", "X", 0, -32),
        face("y", "Y", -32, 0),
        face("a", "A", 32, 0),
        face("b", "B", 0, 32),
        VirtualButton{.key       = "l",
                      .shape     = Pill{56, 12},
                      .label     = "L",
                      .landscape = at(ControlAnchor::TopLeft, 54, 14),
                      .portrait  = at(ControlAnchor::BottomLeft, 54, 14, AnchorTo::Picture)},
        VirtualButton{.key       = "r",
                      .shape     = Pill{56, 12},
                      .label     = "R",
                      .landscape = at(ControlAnchor::TopRight, -54, 14),
                      .portrait  = at(ControlAnchor::BottomRight, -54, 14, AnchorTo::Picture)},
        VirtualButton{.key        = "select",
                      .shape      = Pill{24, 10},
                      .label      = "SELECT",
                      .labelBelow = true,
                      .landscape  = at(ControlAnchor::BottomLeft, 44, -18),
                      .portrait   = at(ControlAnchor::Bottom, -22, -16)},
        VirtualButton{.key        = "start",
                      .shape      = Pill{24, 10},
                      .label      = "START",
                      .labelBelow = true,
                      .landscape  = at(ControlAnchor::BottomRight, -44, -18),
                      .portrait   = at(ControlAnchor::Bottom, 22, -16)},
    };
    bindDpad(preset.bindings, actions.up, actions.down, actions.left, actions.right);
    bindNamed(preset.bindings, actions.a, "a");
    bindNamed(preset.bindings, actions.b, "b");
    bindNamed(preset.bindings, actions.x, "x");
    bindNamed(preset.bindings, actions.y, "y");
    bindNamed(preset.bindings, actions.l, "l");
    bindNamed(preset.bindings, actions.r, "r");
    bindNamed(preset.bindings, actions.select, "select");
    bindNamed(preset.bindings, actions.start, "start");
    return preset;
}

VirtualControlPreset stick(const StickActions& actions) {
    VirtualControlPreset preset;
    preset.layout.controls = {
        VirtualStick{.key        = "stick",
                     .radius     = 28,
                     .knobRadius = 12,
                     .landscape  = at(ControlAnchor::BottomLeft, 44, -52),
                     .portrait   = at(ControlAnchor::BottomLeft, 44, -52)},
        VirtualButton{.key       = "a",
                      .shape     = Disc{13},
                      .label     = "A",
                      .landscape = at(ControlAnchor::BottomRight, -44 + 15, -52 - 9),
                      .portrait  = at(ControlAnchor::BottomRight, -44 + 15, -52 - 9)},
        VirtualButton{.key       = "b",
                      .shape     = Disc{13},
                      .label     = "B",
                      .landscape = at(ControlAnchor::BottomRight, -44 - 15, -52 + 9),
                      .portrait  = at(ControlAnchor::BottomRight, -44 - 15, -52 + 9)},
    };
    bindNamed(preset.bindings, actions.move, "stick", ControlPart::Vector);
    bindNamed(preset.bindings, actions.a, "a");
    bindNamed(preset.bindings, actions.b, "b");
    return preset;
}

}  // namespace presets

}  // namespace retropp
