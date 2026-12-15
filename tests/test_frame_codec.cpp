// FRSQ lossless frame codec: roundtrip for RGB8/BGR8/GRAY8 synthetic frames,
// compression behavior, never-expand guarantee and malformed-stream rejection.
#include <cstdint>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

#include "check.hpp"
#include "fogrescue/core/frame_codec.hpp"

using fogrescue::core::FrameCodecError;
using fogrescue::core::frsq_compress;
using fogrescue::core::frsq_compress_inter;
using fogrescue::core::frsq_decompress;
using fogrescue::core::frsq_decompress_inter;
using fogrescue::core::PixelFormat;

namespace {

auto channels_of(PixelFormat format) -> std::size_t
{
    return format == PixelFormat::kGray8 ? 1U : 3U;
}

auto make_flat(int width, int height, PixelFormat format, std::uint8_t r, std::uint8_t g,
               std::uint8_t b) -> std::vector<std::uint8_t>
{
    const std::size_t channels = channels_of(format);
    std::vector<std::uint8_t> pixels(static_cast<std::size_t>(width) *
                                     static_cast<std::size_t>(height) * channels);
    for (std::size_t i = 0; i < pixels.size(); i += channels) {
        if (channels == 1U) {
            pixels[i] = r;
        } else {
            pixels[i] = r;
            pixels[i + 1U] = g;
            pixels[i + 2U] = b;
        }
    }
    return pixels;
}

auto roundtrip(std::vector<std::uint8_t> const& raw, int width, int height, PixelFormat format)
    -> std::optional<std::size_t>
{
    const auto encoded = frsq_compress(raw, width, height, format);
    if (encoded.has_value()) {
        FOGRE_CHECK(encoded->size() < raw.size());
        const auto decoded = frsq_decompress(*encoded, raw.size(), width, height, format);
        FOGRE_CHECK(decoded == raw);
        return encoded->size();
    }
    return std::nullopt;
}

template <typename Fn>
bool throws_codec_error(Fn&& fn)
{
    try {
        fn();
        return false;
    } catch (FrameCodecError const&) {
        return true;
    } catch (...) {
        return false;
    }
}

template <typename Fn>
bool throws_invalid_argument(Fn&& fn)
{
    try {
        fn();
        return false;
    } catch (std::invalid_argument const&) {
        return true;
    } catch (...) {
        return false;
    }
}

}  // namespace

int main()
{
    // Flat color regions compress to a tiny long run.
    {
        const std::vector<std::uint8_t> flat_rgb =
            make_flat(64, 64, PixelFormat::kRgb8, 10, 20, 30);
        const auto rgb_size = roundtrip(flat_rgb, 64, 64, PixelFormat::kRgb8);
        FOGRE_CHECK(rgb_size.has_value());
        if (rgb_size.has_value()) {
            FOGRE_CHECK(*rgb_size <= 16U);
        }
        const std::vector<std::uint8_t> flat_bgr =
            make_flat(48, 32, PixelFormat::kBgr8, 30, 20, 10);
        FOGRE_CHECK(roundtrip(flat_bgr, 48, 32, PixelFormat::kBgr8).has_value());
        const std::vector<std::uint8_t> flat_gray =
            make_flat(100, 50, PixelFormat::kGray8, 0x7F, 0, 0);
        const auto gray_size = roundtrip(flat_gray, 100, 50, PixelFormat::kGray8);
        FOGRE_CHECK(gray_size.has_value());
        if (gray_size.has_value()) {
            FOGRE_CHECK(*gray_size <= 16U);
        }
        // Black frame exercises initial zero index/previous state.
        const std::vector<std::uint8_t> black_rgb = make_flat(16, 16, PixelFormat::kRgb8, 0, 0, 0);
        FOGRE_CHECK(roundtrip(black_rgb, 16, 16, PixelFormat::kRgb8).has_value());
        const std::vector<std::uint8_t> black_gray =
            make_flat(16, 16, PixelFormat::kGray8, 0, 0, 0);
        FOGRE_CHECK(roundtrip(black_gray, 16, 16, PixelFormat::kGray8).has_value());
    }

    // Run-length boundary sizes around inline (<=62), chunked and long (>=311).
    for (int run : {1, 2, 3, 61, 62, 63, 64, 124, 125, 310, 311, 312, 1000, 4096}) {
        const std::vector<std::uint8_t> raw(static_cast<std::size_t>(run) * 3U, 0x5AU);
        const auto size = roundtrip(raw, run, 1, PixelFormat::kRgb8);
        if (run >= 2) {
            FOGRE_CHECK(size.has_value());
        }
        const std::vector<std::uint8_t> gray(static_cast<std::size_t>(run), 0x5AU);
        const auto gray_size = roundtrip(gray, run, 1, PixelFormat::kGray8);
        if (run >= 4) {
            FOGRE_CHECK(gray_size.has_value());
        }
        if (run >= 311 && size.has_value() && gray_size.has_value()) {
            FOGRE_CHECK(*size <= 16U);
            FOGRE_CHECK(*gray_size <= 16U);
        }
    }

    // Smooth fog-like gradient and synthetic scene (flat sky, gradient, high-entropy block).
    {
        constexpr int kWidth = 96;
        constexpr int kHeight = 64;
        std::vector<std::uint8_t> smooth(static_cast<std::size_t>(kWidth * kHeight * 3));
        for (int y = 0; y < kHeight; ++y) {
            for (int x = 0; x < kWidth; ++x) {
                const std::size_t i = static_cast<std::size_t>((y * kWidth + x) * 3);
                const int fog = (x + y) / 8;
                smooth[i] = static_cast<std::uint8_t>(120 + x / 8);
                smooth[i + 1U] = static_cast<std::uint8_t>(130 + y / 8);
                smooth[i + 2U] = static_cast<std::uint8_t>(140 + fog / 4);
            }
        }
        const auto smooth_size = roundtrip(smooth, kWidth, kHeight, PixelFormat::kRgb8);
        FOGRE_CHECK(smooth_size.has_value());
        if (smooth_size.has_value()) {
            FOGRE_CHECK(*smooth_size * 2U < smooth.size());
        }
        std::vector<std::uint8_t> scene = smooth;
        for (int y = 8; y < 40; ++y) {
            for (int x = 60; x < 90; ++x) {
                const std::size_t i = static_cast<std::size_t>((y * kWidth + x) * 3);
                const bool bit = ((x * 7 + y * 13) % 5) < 2;
                scene[i] = bit ? 240U : 15U;
                scene[i + 1U] = bit ? 235U : 25U;
                scene[i + 2U] = static_cast<std::uint8_t>((x * 31 + y * 17) & 0xFF);
            }
        }
        const auto scene_size = roundtrip(scene, kWidth, kHeight, PixelFormat::kRgb8);
        FOGRE_CHECK(scene_size.has_value());
    }

    // Small-delta DIFF and LUMA paths plus wrap-around transitions.
    {
        std::vector<std::uint8_t> rgb;
        std::uint8_t r = 250;
        std::uint8_t g = 250;
        std::uint8_t b = 250;
        for (int i = 0; i < 256; ++i) {
            rgb.push_back(r);
            rgb.push_back(g);
            rgb.push_back(b);
            r = static_cast<std::uint8_t>(r + 1);
            g = static_cast<std::uint8_t>(g + 2);
            b = static_cast<std::uint8_t>(b + 3);
        }
        FOGRE_CHECK(roundtrip(rgb, 256, 1, PixelFormat::kRgb8).has_value());
        std::vector<std::uint8_t> gray;
        std::uint8_t v = 250;
        for (int i = 0; i < 256; ++i) {
            gray.push_back(v);
            v = static_cast<std::uint8_t>(v + 1);
        }
        (void)roundtrip(gray, 256, 1, PixelFormat::kGray8);
    }

    // High-entropy data never expands: encoder returns nullopt instead of writing
    // a stream >= raw size. Any emitted stream must still roundtrip exactly.
    {
        std::uint32_t state = 0xC0FFEEU;
        auto next_random = [&state]() {
            state = state * 1664525U + 1013904223U;
            return static_cast<std::uint8_t>((state >> 16U) & 0xFFU);
        };
        std::size_t fallback_count = 0;
        for (int trial = 0; trial < 64; ++trial) {
            const int width = 1 + static_cast<int>(state % 17U);
            const int height = 1 + static_cast<int>((state / 17U) % 13U);
            const PixelFormat format = trial % 3 == 0   ? PixelFormat::kGray8
                                       : trial % 3 == 1 ? PixelFormat::kRgb8
                                                        : PixelFormat::kBgr8;
            std::vector<std::uint8_t> raw(static_cast<std::size_t>(width) *
                                          static_cast<std::size_t>(height) * channels_of(format));
            for (auto& byte : raw) {
                byte = next_random();
            }
            const auto result = roundtrip(raw, width, height, format);
            if (!result.has_value()) {
                ++fallback_count;
            }
        }
        FOGRE_CHECK(fallback_count > 0U);

        const std::vector<std::uint8_t> noise = [&] {
            std::vector<std::uint8_t> bytes(32U * 32U * 3U);
            for (auto& byte : bytes) {
                byte = next_random();
            }
            return bytes;
        }();
        const auto encoded = frsq_compress(noise, 32, 32, PixelFormat::kRgb8);
        FOGRE_CHECK(!encoded.has_value() || encoded->size() < noise.size());
    }

    // Argument validation.
    {
        const std::vector<std::uint8_t> raw(12U, 0U);
        FOGRE_CHECK(
            throws_invalid_argument([&] { (void)frsq_compress(raw, 0, 2, PixelFormat::kRgb8); }));
        FOGRE_CHECK(
            throws_invalid_argument([&] { (void)frsq_compress(raw, 2, 0, PixelFormat::kRgb8); }));
        FOGRE_CHECK(
            throws_invalid_argument([&] { (void)frsq_compress(raw, 2, 2, PixelFormat::kGray8); }));
        FOGRE_CHECK(throws_invalid_argument(
            [&] { (void)frsq_compress(raw, 2, 2, static_cast<PixelFormat>(99)); }));
        const std::vector<std::uint8_t> encoded{0x00U};
        FOGRE_CHECK(throws_invalid_argument(
            [&] { (void)frsq_decompress(encoded, 11U, 2, 2, PixelFormat::kRgb8); }));
        FOGRE_CHECK(throws_invalid_argument(
            [&] { (void)frsq_decompress(encoded, 12U, 2, 2, static_cast<PixelFormat>(99)); }));
    }

    // Malformed streams are rejected unless they happen to decode to the exact
    // expected output size (never silently accept trailing/truncated data).
    {
        const std::vector<std::uint8_t> raw_rgb = make_flat(4, 1, PixelFormat::kRgb8, 1, 2, 3);
        const auto encoded_rgb = frsq_compress(raw_rgb, 4, 1, PixelFormat::kRgb8);
        FOGRE_CHECK(encoded_rgb.has_value());
        const std::vector<std::uint8_t> raw_gray = make_flat(4, 1, PixelFormat::kGray8, 9, 0, 0);
        const auto encoded_gray = frsq_compress(raw_gray, 4, 1, PixelFormat::kGray8);
        FOGRE_CHECK(encoded_gray.has_value());

        // Empty stream, truncated stream, trailing byte.
        FOGRE_CHECK(throws_codec_error(
            [&] { (void)frsq_decompress({}, raw_rgb.size(), 4, 1, PixelFormat::kRgb8); }));
        if (encoded_rgb.has_value() && !encoded_rgb->empty()) {
            const std::vector<std::uint8_t> truncated(encoded_rgb->begin(), encoded_rgb->end() - 1);
            FOGRE_CHECK(throws_codec_error([&] {
                (void)frsq_decompress(truncated, raw_rgb.size(), 4, 1, PixelFormat::kRgb8);
            }));
            std::vector<std::uint8_t> trailing = *encoded_rgb;
            trailing.push_back(0x00U);
            FOGRE_CHECK(throws_codec_error([&] {
                (void)frsq_decompress(trailing, raw_rgb.size(), 4, 1, PixelFormat::kRgb8);
            }));
        }
        // Long run with zero length; long run overflowing output; truncated RGB op;
        // truncated LUMA op; reserved GRAY LUMA opcode.
        FOGRE_CHECK(throws_codec_error([&] {
            const std::vector<std::uint8_t> bad{0xFFU, 0U, 0U, 0U, 0U};
            (void)frsq_decompress(bad, 12U, 4, 1, PixelFormat::kRgb8);
        }));
        FOGRE_CHECK(throws_codec_error([&] {
            const std::vector<std::uint8_t> bad{0xFFU, 0x10U, 0U, 0U, 0U};
            (void)frsq_decompress(bad, 12U, 4, 1, PixelFormat::kRgb8);
        }));
        FOGRE_CHECK(throws_codec_error([&] {
            const std::vector<std::uint8_t> bad{0xFEU, 1U, 2U};
            (void)frsq_decompress(bad, 12U, 4, 1, PixelFormat::kRgb8);
        }));
        FOGRE_CHECK(throws_codec_error([&] {
            const std::vector<std::uint8_t> bad{0x80U};
            (void)frsq_decompress(bad, 12U, 4, 1, PixelFormat::kRgb8);
        }));
        FOGRE_CHECK(throws_codec_error([&] {
            const std::vector<std::uint8_t> bad{0x80U};
            (void)frsq_decompress(bad, 4U, 4, 1, PixelFormat::kGray8);
        }));
        if (encoded_gray.has_value() && !encoded_gray->empty()) {
            std::vector<std::uint8_t> trailing = *encoded_gray;
            trailing.push_back(0x00U);
            FOGRE_CHECK(throws_codec_error([&] {
                (void)frsq_decompress(trailing, raw_gray.size(), 4, 1, PixelFormat::kGray8);
            }));
        }
    }

    // Mutation robustness: every truncation and single-byte flip of a valid stream
    // either throws FrameCodecError or produces exactly the expected frame size.
    {
        std::vector<std::uint8_t> scene(24U * 16U * 3U);
        for (std::size_t i = 0; i < scene.size(); ++i) {
            scene[i] = static_cast<std::uint8_t>((i / 9U + (i % 7U) * 3U) & 0xFFU);
        }
        const auto encoded = frsq_compress(scene, 24, 16, PixelFormat::kRgb8);
        FOGRE_CHECK(encoded.has_value());
        if (encoded.has_value()) {
            auto exercise = [&](std::vector<std::uint8_t> const& data) {
                try {
                    const auto decoded =
                        frsq_decompress(data, scene.size(), 24, 16, PixelFormat::kRgb8);
                    FOGRE_CHECK(decoded.size() == scene.size());
                } catch (FrameCodecError const&) {
                }
            };
            for (std::size_t cut = 0; cut < encoded->size(); ++cut) {
                exercise(std::vector<std::uint8_t>(
                    encoded->begin(), encoded->begin() + static_cast<std::ptrdiff_t>(cut)));
            }
            for (std::size_t i = 0; i < encoded->size(); ++i) {
                std::vector<std::uint8_t> mutated = *encoded;
                mutated[i] ^= 0xA5U;
                exercise(mutated);
            }
            std::vector<std::uint8_t> huge(encoded->begin(), encoded->end());
            huge.insert(huge.begin(), 0xFEU);
            huge.insert(huge.begin() + 1, 0xFFU);
            exercise(huge);
        }
    }

    // Inter-frame prediction: identical frames collapse to a skip command.
    {
        const std::vector<std::uint8_t> frame = [] {
            std::vector<std::uint8_t> bytes(64U * 48U * 3U);
            for (int y = 0; y < 48; ++y) {
                for (int x = 0; x < 64; ++x) {
                    const std::size_t i = static_cast<std::size_t>((y * 64 + x) * 3);
                    bytes[i] = static_cast<std::uint8_t>(20 + x);
                    bytes[i + 1U] = static_cast<std::uint8_t>(30 + y);
                    bytes[i + 2U] = static_cast<std::uint8_t>(40 + (x + y) / 2);
                }
            }
            return bytes;
        }();
        const auto inter = frsq_compress_inter(frame, frame, 64, 48, PixelFormat::kRgb8);
        FOGRE_CHECK(inter.has_value());
        if (inter.has_value()) {
            FOGRE_CHECK(inter->size() <= 4U);
            FOGRE_CHECK(frsq_decompress_inter(*inter, frame, frame.size(), 64, 48,
                                              PixelFormat::kRgb8) == frame);
        }
        const std::vector<std::uint8_t> black_rgb = make_flat(1, 1, PixelFormat::kRgb8, 0, 0, 0);
        const auto tiny = frsq_compress_inter(black_rgb, black_rgb, 1, 1, PixelFormat::kRgb8);
        FOGRE_CHECK(tiny.has_value());
        if (tiny.has_value()) {
            FOGRE_CHECK(frsq_decompress_inter(*tiny, black_rgb, black_rgb.size(), 1, 1,
                                              PixelFormat::kRgb8) == black_rgb);
        }
        const std::vector<std::uint8_t> tiny_gray = make_flat(1, 1, PixelFormat::kGray8, 9, 0, 0);
        const auto tiny_gray_encoded =
            frsq_compress_inter(tiny_gray, tiny_gray, 1, 1, PixelFormat::kGray8);
        FOGRE_CHECK(!tiny_gray_encoded.has_value());
    }

    // Motion compensation + residual coding across RGB8/BGR8/GRAY8, partial blocks,
    // shifted regions, small diffs/luma/index hits/raw pixels and an intra fallback.
    {
        auto roundtrip_inter = [](std::vector<std::uint8_t> const& raw,
                                  std::vector<std::uint8_t> const& reference, int width, int height,
                                  PixelFormat format) -> std::optional<std::size_t> {
            const auto encoded = frsq_compress_inter(raw, reference, width, height, format);
            if (encoded.has_value()) {
                FOGRE_CHECK(encoded->size() < raw.size());
                const auto decoded =
                    frsq_decompress_inter(*encoded, reference, raw.size(), width, height, format);
                FOGRE_CHECK(decoded == raw);
                const auto again = frsq_compress_inter(raw, reference, width, height, format);
                FOGRE_CHECK(again.has_value() && *again == *encoded);
                return encoded->size();
            }
            return std::nullopt;
        };

        for (PixelFormat format : {PixelFormat::kRgb8, PixelFormat::kBgr8, PixelFormat::kGray8}) {
            constexpr int width = 39;
            constexpr int height = 35;
            const std::size_t channels = channels_of(format);
            std::vector<std::uint8_t> reference(static_cast<std::size_t>(width * height) *
                                                channels);
            for (int y = 0; y < height; ++y) {
                for (int x = 0; x < width; ++x) {
                    const std::size_t i = static_cast<std::size_t>((y * width + x) * channels);
                    if (channels == 1U) {
                        reference[i] = static_cast<std::uint8_t>((x * 3 + y * 5) & 0xFF);
                    } else {
                        reference[i] = static_cast<std::uint8_t>((x * 4 + y) & 0xFF);
                        reference[i + 1U] = static_cast<std::uint8_t>((y * 3 + 10) & 0xFF);
                        reference[i + 2U] = static_cast<std::uint8_t>(((x + y) * 2) & 0xFF);
                    }
                }
            }
            std::vector<std::uint8_t> current = reference;
            // Small DIFF changes (near collision/edges).
            for (int x = 4; x < 20; ++x) {
                const std::size_t i = static_cast<std::size_t>(((6 * width + x) * channels));
                for (std::size_t c = 0; c < channels; ++c) {
                    current[i + c] = static_cast<std::uint8_t>(current[i + c] + 1U);
                }
            }
            // Small LUMA/diff changes and wrap-around transitions.
            for (int x = 1; x < 14; ++x) {
                const std::size_t i = static_cast<std::size_t>(((18 * width + x) * channels));
                if (channels == 1U) {
                    current[i] = static_cast<std::uint8_t>(current[i] - 5U);
                } else {
                    current[i] = static_cast<std::uint8_t>(current[i] - 3U);
                    current[i + 1U] = static_cast<std::uint8_t>(current[i + 1U] + 1U);
                    current[i + 2U] = static_cast<std::uint8_t>(current[i + 2U] + 2U);
                }
            }
            // Shifted patch (motion vector with exact copy).
            for (int y = 20; y < 30; ++y) {
                for (int x = 20; x < 30; ++x) {
                    const std::size_t dst = static_cast<std::size_t>((y * width + x) * channels);
                    const std::size_t src =
                        static_cast<std::size_t>((((y - 3) * width) + (x + 4)) * channels);
                    for (std::size_t c = 0; c < channels; ++c) {
                        current[dst + c] = reference[src + c];
                    }
                }
            }
            // High-entropy changed block forcing residual/intra raw paths; repeated
            // colors exercise the 64-entry running index.
            std::uint32_t state = 0x51A7U;
            for (int y = 0; y < 12; ++y) {
                for (int x = 26; x < width; ++x) {
                    const std::size_t i = static_cast<std::size_t>((y * width + x) * channels);
                    if ((x + y) % 3 == 0) {
                        for (std::size_t c = 0; c < channels; ++c) {
                            current[i + c] = 0x5AU;
                        }
                    } else {
                        for (std::size_t c = 0; c < channels; ++c) {
                            state = state * 1664525U + 1013904223U;
                            current[i + c] = static_cast<std::uint8_t>((state >> 16U) & 0xFFU);
                        }
                    }
                }
            }
            const auto size = roundtrip_inter(current, reference, width, height, format);
            FOGRE_CHECK(size.has_value());
            const auto intra = frsq_compress(current, width, height, format);
            if (size.has_value() && intra.has_value()) {
                FOGRE_CHECK(*size < intra->size());
            }
        }
    }

    // Inter codec never expands high-entropy unrelated frames and rejects bad args.
    {
        std::uint32_t state = 0xBADF00DU;
        auto next = [&state] {
            state = state * 1664525U + 1013904223U;
            return static_cast<std::uint8_t>((state >> 16U) & 0xFFU);
        };
        std::vector<std::uint8_t> reference(32U * 32U * 3U);
        std::vector<std::uint8_t> current(32U * 32U * 3U);
        for (auto& byte : reference) {
            byte = next();
        }
        for (auto& byte : current) {
            byte = next();
        }
        const auto result = frsq_compress_inter(current, reference, 32, 32, PixelFormat::kRgb8);
        FOGRE_CHECK(!result.has_value() || result->size() < current.size());
        if (result.has_value()) {
            FOGRE_CHECK(frsq_decompress_inter(*result, reference, current.size(), 32, 32,
                                              PixelFormat::kRgb8) == current);
        }
        const std::vector<std::uint8_t> small(12U, 0U);
        FOGRE_CHECK(throws_invalid_argument(
            [&] { (void)frsq_compress_inter(current, reference, 2, 2, PixelFormat::kRgb8); }));
        FOGRE_CHECK(throws_invalid_argument(
            [&] { (void)frsq_compress_inter(small, reference, 2, 2, PixelFormat::kRgb8); }));
        FOGRE_CHECK(throws_invalid_argument(
            [&] { (void)frsq_compress_inter(current, small, 32, 32, PixelFormat::kRgb8); }));
        FOGRE_CHECK(throws_invalid_argument(
            [&] { (void)frsq_decompress_inter({}, reference, 31U, 32, 32, PixelFormat::kRgb8); }));
        FOGRE_CHECK(throws_invalid_argument([&] {
            (void)frsq_decompress_inter({}, small, 32U * 32U * 3U, 32, 32, PixelFormat::kRgb8);
        }));
    }

    // Malformed inter streams: truncation, invalid commands, runs/MVs out of range,
    // reserved opcodes, gray reserved LUMA and trailing bytes.
    {
        const std::vector<std::uint8_t> reference =
            make_flat(16, 16, PixelFormat::kRgb8, 10, 20, 30);
        const std::size_t raw_bytes = reference.size();
        auto decode_ref = [&](std::vector<std::uint8_t> const& encoded) {
            (void)frsq_decompress_inter(encoded, reference, raw_bytes, 16, 16, PixelFormat::kRgb8);
        };
        FOGRE_CHECK(throws_codec_error([&] { decode_ref({}); }));
        FOGRE_CHECK(throws_codec_error([&] { decode_ref({0x84U}); }));
        FOGRE_CHECK(throws_codec_error([&] { decode_ref({0x7FU}); }));
        FOGRE_CHECK(throws_codec_error([&] { decode_ref({0x80U}); }));
        FOGRE_CHECK(throws_codec_error([&] { decode_ref({0x80U, 0x3FU}); }));
        FOGRE_CHECK(throws_codec_error([&] { decode_ref({0x80U, 0xFFU}); }));
        FOGRE_CHECK(throws_codec_error([&] { decode_ref({0x80U, 0x3EU, 0x2CU, 0x01U}); }));
        FOGRE_CHECK(throws_codec_error([&] { decode_ref({0x80U, 0x3EU, 0x00U, 0x00U}); }));
        FOGRE_CHECK(throws_codec_error([&] { decode_ref({0x82U, 0xFFU, 0x00U}); }));
        FOGRE_CHECK(throws_codec_error([&] { decode_ref({0x81U}); }));
        FOGRE_CHECK(throws_codec_error([&] { decode_ref({0x83U, 1U, 2U}); }));
        FOGRE_CHECK(throws_codec_error([&] { decode_ref({0x00U, 0x00U}); }));
        FOGRE_CHECK(throws_codec_error([&] { decode_ref({0x80U, 0xFEU, 1U, 2U}); }));
        // Valid single-block skip stream plus trailing byte.
        const auto valid = frsq_decompress_inter(std::vector<std::uint8_t>{0x00U}, reference,
                                                 raw_bytes, 16, 16, PixelFormat::kRgb8);
        FOGRE_CHECK(valid == reference);
        FOGRE_CHECK(throws_codec_error([&] { decode_ref({0x00U, 0x00U}); }));

        const std::vector<std::uint8_t> gray_ref =
            make_flat(16, 16, PixelFormat::kGray8, 0x22U, 0, 0);
        FOGRE_CHECK(throws_codec_error([&] {
            const std::vector<std::uint8_t> bad{0x80U, 0xC0U};
            (void)frsq_decompress_inter(bad, gray_ref, gray_ref.size(), 16, 16,
                                        PixelFormat::kGray8);
        }));
        FOGRE_CHECK(throws_codec_error([&] {
            const std::vector<std::uint8_t> bad{0x80U, 0xFEU};
            (void)frsq_decompress_inter(bad, gray_ref, gray_ref.size(), 16, 16,
                                        PixelFormat::kGray8);
        }));
        // Gray valid skip frame.
        const std::vector<std::uint8_t> gray_skip{0x00U};
        const auto gray_ok = frsq_decompress_inter(gray_skip, gray_ref, gray_ref.size(), 16, 16,
                                                   PixelFormat::kGray8);
        FOGRE_CHECK(gray_ok == gray_ref);
    }

    // Inter mutation robustness on a non-trivial stream.
    {
        constexpr int width = 31;
        constexpr int height = 22;
        std::vector<std::uint8_t> reference(static_cast<std::size_t>(width * height * 3));
        for (std::size_t i = 0; i < reference.size(); ++i) {
            reference[i] = static_cast<std::uint8_t>((i * 7U) & 0xFFU);
        }
        std::vector<std::uint8_t> current = reference;
        for (int y = 3; y < 15; ++y) {
            for (int x = 4; x < 20; ++x) {
                const std::size_t i = static_cast<std::size_t>((y * width + x) * 3);
                current[i] = static_cast<std::uint8_t>(current[i] + 7U);
                current[i + 1U] = static_cast<std::uint8_t>(current[i + 1U] ^ 0x55U);
            }
        }
        const auto encoded =
            frsq_compress_inter(current, reference, width, height, PixelFormat::kRgb8);
        FOGRE_CHECK(encoded.has_value());
        if (encoded.has_value()) {
            auto exercise = [&](std::vector<std::uint8_t> const& data) {
                try {
                    const auto decoded = frsq_decompress_inter(data, reference, current.size(),
                                                               width, height, PixelFormat::kRgb8);
                    FOGRE_CHECK(decoded.size() == current.size());
                } catch (FrameCodecError const&) {
                }
            };
            for (std::size_t cut = 0; cut < encoded->size(); ++cut) {
                exercise(std::vector<std::uint8_t>(
                    encoded->begin(), encoded->begin() + static_cast<std::ptrdiff_t>(cut)));
            }
            for (std::size_t i = 0; i < encoded->size(); ++i) {
                std::vector<std::uint8_t> mutated = *encoded;
                mutated[i] ^= 0xA5U;
                exercise(mutated);
            }
        }
    }

    return fogrescue::test::summary("test_frame_codec");
}
