// retropp-iconscale <in.png> <size> <out.png>
//
// Scales the picture in <in.png> to <size> × <size> pixels and writes it to <out.png> as an 8-bit RGBA PNG. Each
// output pixel is the exact area average of the source rectangle it covers, a source pixel the rectangle's edge cuts
// weighted by the part of it inside, taken in premultiplied alpha so a transparent pixel's color never bleeds into
// its neighbors; the result is unpremultiplied, and a pixel whose average alpha is 0 is written 0 0 0 0. Exits 1 with
// one line on standard error when the arguments are wrong or the picture cannot be read, decoded or written.

#include <lodepng.h>

#include <charconv>
#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace {

// The part of each source pixel that one output pixel covers, along one axis, in units where a source pixel is
// `outLength` long and an output pixel `inLength` long: output pixel `o` spans [o·inLength, (o+1)·inLength) and source
// pixel `i` spans [i·outLength, (i+1)·outLength). Every weight is a whole number and they sum to `inLength`.
struct Span {
    std::uint32_t              first = 0;  // the first source pixel covered
    std::vector<std::uint64_t> weights;    // the covered part of each, from `first` on
};

std::vector<Span> coverage(std::uint32_t inLength, std::uint32_t outLength) {
    std::vector<Span> spans(outLength);
    for (std::uint32_t o = 0; o < outLength; ++o) {
        const std::uint64_t begin = static_cast<std::uint64_t>(o) * inLength;
        const std::uint64_t end   = begin + inLength;
        Span& span  = spans[o];
        span.first  = static_cast<std::uint32_t>(begin / outLength);
        for (std::uint64_t i = span.first; i * outLength < end; ++i) {
            const std::uint64_t pixelBegin = i * outLength;
            const std::uint64_t pixelEnd   = pixelBegin + outLength;
            const std::uint64_t from       = pixelBegin > begin ? pixelBegin : begin;
            const std::uint64_t to         = pixelEnd < end ? pixelEnd : end;
            span.weights.push_back(to - from);
        }
    }
    return spans;
}

// The nearest whole number to numerator / denominator.
std::uint8_t rounded(std::uint64_t numerator, std::uint64_t denominator) {
    return static_cast<std::uint8_t>((numerator + denominator / 2) / denominator);
}

std::vector<unsigned char> scale(const std::vector<unsigned char>& rgba, std::uint32_t width, std::uint32_t height,
                                 std::uint32_t size) {
    const std::vector<Span> columns = coverage(width, size);
    const std::vector<Span> rows    = coverage(height, size);
    const std::uint64_t     area    = static_cast<std::uint64_t>(width) * height;

    std::vector<unsigned char> out(static_cast<std::size_t>(size) * size * 4);
    for (std::uint32_t oy = 0; oy < size; ++oy) {
        const Span& row = rows[oy];
        for (std::uint32_t ox = 0; ox < size; ++ox) {
            const Span&   column = columns[ox];
            std::uint64_t alpha = 0;
            std::uint64_t red = 0, green = 0, blue = 0;  // premultiplied by alpha
            for (std::size_t dy = 0; dy < row.weights.size(); ++dy) {
                const std::size_t y = row.first + dy;
                for (std::size_t dx = 0; dx < column.weights.size(); ++dx) {
                    const std::size_t          x      = column.first + dx;
                    const unsigned char* const pixel  = rgba.data() + (y * width + x) * 4;
                    const std::uint64_t        weight = row.weights[dy] * column.weights[dx] * pixel[3];
                    red += weight * pixel[0];
                    green += weight * pixel[1];
                    blue += weight * pixel[2];
                    alpha += weight;
                }
            }
            unsigned char* const target = out.data() + (static_cast<std::size_t>(oy) * size + ox) * 4;
            const std::uint8_t   a      = rounded(alpha, area);
            if (a == 0) continue;  // a transparent pixel is 0 0 0 0
            target[0] = rounded(red, alpha);
            target[1] = rounded(green, alpha);
            target[2] = rounded(blue, alpha);
            target[3] = a;
        }
    }
    return out;
}

int fail(const std::string& message) {
    std::fprintf(stderr, "retropp-iconscale: %s\n", message.c_str());
    return 1;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc != 4) return fail("usage: retropp-iconscale <in.png> <size> <out.png>");
    const std::string      in  = argv[1];
    const std::string_view sizeText = argv[2];
    const std::string      outPath = argv[3];

    std::uint32_t size = 0;
    const auto [end, error] = std::from_chars(sizeText.data(), sizeText.data() + sizeText.size(), size);
    if (error != std::errc{} || end != sizeText.data() + sizeText.size() || size == 0) {
        return fail("the size '" + std::string(sizeText) + "' is not a positive whole number");
    }

    std::vector<unsigned char> rgba;
    unsigned                   width = 0, height = 0;
    if (const unsigned code = lodepng::decode(rgba, width, height, in, LCT_RGBA, 8)) {
        return fail(in + ": " + lodepng_error_text(code));
    }

    const std::vector<unsigned char> scaled = scale(rgba, width, height, size);

    // Written as 8-bit RGBA whatever the picture holds: with automatic conversion lodepng picks the smallest color
    // type, a palette for a picture of few colors.
    lodepng::State state;
    state.info_raw.colortype       = LCT_RGBA;
    state.info_raw.bitdepth        = 8;
    state.info_png.color.colortype = LCT_RGBA;
    state.info_png.color.bitdepth  = 8;
    state.encoder.auto_convert     = 0;
    std::vector<unsigned char> png;
    if (const unsigned code = lodepng::encode(png, scaled, size, size, state)) {
        return fail(outPath + ": " + lodepng_error_text(code));
    }
    if (const unsigned code = lodepng::save_file(png, outPath)) {
        return fail(outPath + ": " + lodepng_error_text(code));
    }
    return 0;
}
