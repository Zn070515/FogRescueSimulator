// Video export building blocks: stored-DEFLATE PNG encoder and Base64 data URI helper.
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

#include "check.hpp"
#include "fogrescue/core/frame_store.hpp"
#include "h264_pipe.hpp"
#include "png_writer.hpp"

using fogrescue::video_export::base64_encode;
using fogrescue::video_export::encode_rgb8_png;
using fogrescue::video_export::PngError;

namespace {

auto read_u32_be(std::span<const std::uint8_t> data, std::size_t offset) -> std::uint32_t
{
    return (static_cast<std::uint32_t>(data[offset]) << 24U) |
           (static_cast<std::uint32_t>(data[offset + 1U]) << 16U) |
           (static_cast<std::uint32_t>(data[offset + 2U]) << 8U) |
           static_cast<std::uint32_t>(data[offset + 3U]);
}

auto adler32(std::span<const std::uint8_t> bytes) -> std::uint32_t
{
    std::uint32_t a = 1U;
    std::uint32_t b = 0U;
    for (std::uint8_t byte : bytes) {
        a = (a + byte) % 65521U;
        b = (b + a) % 65521U;
    }
    return (b << 16U) | a;
}

struct BitReader
{
    std::vector<std::uint8_t> const& data;
    std::size_t byte_pos = 0U;
    int bit_pos = 0;

    auto read_bit() -> std::uint32_t
    {
        FOGRE_CHECK(byte_pos < data.size());
        const std::uint32_t bit = (data[byte_pos] >> bit_pos) & 1U;
        ++bit_pos;
        if (bit_pos == 8) {
            bit_pos = 0;
            ++byte_pos;
        }
        return bit;
    }

    auto read_bits_lsb(int count) -> std::uint32_t
    {
        std::uint32_t value = 0U;
        for (int i = 0; i < count; ++i) {
            value |= read_bit() << i;
        }
        return value;
    }

    auto read_bits_msb(int count) -> std::uint32_t
    {
        std::uint32_t value = 0U;
        for (int i = 0; i < count; ++i) {
            value = (value << 1U) | read_bit();
        }
        return value;
    }

    void align_byte()
    {
        if (bit_pos != 0) {
            bit_pos = 0;
            ++byte_pos;
        }
    }
};

constexpr int kLengthBase[29] = {3,  4,  5,  6,  7,  8,  9,  10, 11,  13,  15,  17,  19,  23, 27,
                                 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
constexpr int kLengthExtra[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2,
                                  2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
constexpr int kDistanceBase[30] = {1,    2,    3,    4,    5,    7,    9,    13,    17,    25,
                                   33,   49,   65,   97,   129,  193,  257,  385,   513,   769,
                                   1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
constexpr int kDistanceExtra[30] = {0, 0, 0, 0, 1, 1, 2, 2,  3,  3,  4,  4,  5,  5,  6,
                                    6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};

auto decode_fixed_symbol(BitReader& reader) -> int
{
    std::uint32_t code = 0U;
    for (int i = 0; i < 7; ++i) {
        code = (code << 1U) | reader.read_bit();
    }
    if (code <= 0x17U) {
        return static_cast<int>(256U + code);
    }
    code = (code << 1U) | reader.read_bit();
    if (code >= 0x30U && code <= 0xBFU) {
        return static_cast<int>(code - 0x30U);
    }
    if (code >= 0xC0U && code <= 0xC7U) {
        return static_cast<int>(280U + (code - 0xC0U));
    }
    code = (code << 1U) | reader.read_bit();
    FOGRE_CHECK(code >= 0x190U && code <= 0x1FFU);
    return static_cast<int>(144U + (code - 0x190U));
}

auto inflate_zlib(std::span<const std::uint8_t> zlib) -> std::vector<std::uint8_t>
{
    FOGRE_CHECK(zlib.size() >= 6U);
    FOGRE_CHECK(zlib[0] == 0x78U && zlib[1] == 0x01U);
    const std::vector<std::uint8_t> body(zlib.begin() + 2, zlib.end() - 4U);
    BitReader reader{body};
    std::vector<std::uint8_t> out;
    bool final_block = false;
    while (!final_block) {
        final_block = reader.read_bit() != 0U;
        const std::uint32_t type = reader.read_bits_lsb(2);
        if (type == 0U) {
            reader.align_byte();
            FOGRE_CHECK(reader.byte_pos + 4U <= body.size());
            const std::uint32_t len =
                static_cast<std::uint32_t>(body[reader.byte_pos]) |
                (static_cast<std::uint32_t>(body[reader.byte_pos + 1U]) << 8U);
            const std::uint32_t nlen =
                static_cast<std::uint32_t>(body[reader.byte_pos + 2U]) |
                (static_cast<std::uint32_t>(body[reader.byte_pos + 3U]) << 8U);
            FOGRE_CHECK((len ^ nlen) == 0xFFFFU);
            reader.byte_pos += 4U;
            FOGRE_CHECK(reader.byte_pos + len <= body.size());
            out.insert(out.end(), body.begin() + static_cast<std::ptrdiff_t>(reader.byte_pos),
                       body.begin() + static_cast<std::ptrdiff_t>(reader.byte_pos + len));
            reader.byte_pos += len;
        } else if (type == 1U) {
            while (true) {
                const int symbol = decode_fixed_symbol(reader);
                if (symbol == 256) {
                    break;
                }
                if (symbol < 256) {
                    out.push_back(static_cast<std::uint8_t>(symbol));
                    continue;
                }
                FOGRE_CHECK(symbol >= 257 && symbol <= 285);
                const int length_index = symbol - 257;
                const int length =
                    kLengthBase[length_index] +
                    static_cast<int>(reader.read_bits_lsb(kLengthExtra[length_index]));
                const std::uint32_t distance_code = reader.read_bits_msb(5);
                FOGRE_CHECK(distance_code <= 29U);
                const int distance =
                    kDistanceBase[distance_code] +
                    static_cast<int>(reader.read_bits_lsb(kDistanceExtra[distance_code]));
                FOGRE_CHECK(distance > 0 && static_cast<std::size_t>(distance) <= out.size());
                for (int i = 0; i < length; ++i) {
                    out.push_back(out[out.size() - static_cast<std::size_t>(distance)]);
                }
            }
        } else {
            FOGRE_CHECK(type == 2U);  // encoder emits stored or fixed blocks
        }
    }
    reader.align_byte();
    FOGRE_CHECK(reader.byte_pos == body.size());
    const std::uint32_t expected_adler = read_u32_be(zlib, zlib.size() - 4U);
    FOGRE_CHECK(adler32(out) == expected_adler);
    return out;
}

// Minimal parser for PNGs emitted by encode_rgb8_png (stored/fixed deflate, filter 0).
auto decode_stored_png(std::vector<std::uint8_t> const& png, int& width, int& height)
    -> std::vector<std::uint8_t>
{
    const std::vector<std::uint8_t> signature{0x89U, 0x50U, 0x4EU, 0x47U,
                                              0x0DU, 0x0AU, 0x1AU, 0x0AU};
    FOGRE_CHECK(png.size() > signature.size());
    FOGRE_CHECK(std::equal(signature.begin(), signature.end(), png.begin()));
    std::size_t pos = signature.size();
    bool saw_ihdr = false;
    bool saw_iend = false;
    std::vector<std::uint8_t> zlib;
    while (pos + 12U <= png.size()) {
        const std::uint32_t length = read_u32_be(png, pos);
        FOGRE_CHECK(pos + 12U + length <= png.size());
        const std::string type(reinterpret_cast<char const*>(png.data() + pos + 4U), 4U);
        const auto crc_actual = fogrescue::core::frame_store_crc32(
            std::span<const std::uint8_t>(png.data() + pos + 4U, 4U + length));
        FOGRE_CHECK(crc_actual == read_u32_be(png, pos + 8U + length));
        const std::span<const std::uint8_t> payload(png.data() + pos + 8U, length);
        if (type == "IHDR") {
            saw_ihdr = true;
            FOGRE_CHECK(length == 13U);
            width = static_cast<int>(read_u32_be(png, pos + 8U));
            height = static_cast<int>(read_u32_be(png, pos + 12U));
            FOGRE_CHECK(png[pos + 16U] == 8U);  // bit depth
            FOGRE_CHECK(png[pos + 17U] == 2U);  // RGB
            FOGRE_CHECK(png[pos + 18U] == 0U);  // compression
            FOGRE_CHECK(png[pos + 19U] == 0U);  // filter method
            FOGRE_CHECK(png[pos + 20U] == 0U);  // interlace
        } else if (type == "IDAT") {
            zlib.insert(zlib.end(), payload.begin(), payload.end());
        } else if (type == "IEND") {
            FOGRE_CHECK(length == 0U);
            saw_iend = true;
        } else {
            FOGRE_CHECK(type == "IHDR" || type == "IDAT" || type == "IEND");
        }
        pos += 12U + length;
    }
    FOGRE_CHECK(pos == png.size());
    FOGRE_CHECK(saw_ihdr && saw_iend);
    const std::vector<std::uint8_t> filtered = inflate_zlib(zlib);
    std::vector<std::uint8_t> rgb;
    const std::size_t row_bytes = static_cast<std::size_t>(width) * 3U;
    const std::size_t expected_filtered = static_cast<std::size_t>(height) * (1U + row_bytes);
    FOGRE_CHECK(filtered.size() == expected_filtered);
    if (filtered.size() != expected_filtered) {
        return {};
    }
    rgb.reserve(static_cast<std::size_t>(height) * row_bytes);
    for (int y = 0; y < height; ++y) {
        const std::size_t row_start = static_cast<std::size_t>(y) * (1U + row_bytes);
        FOGRE_CHECK(filtered[row_start] == 0U);
        rgb.insert(rgb.end(), filtered.begin() + static_cast<std::ptrdiff_t>(row_start + 1U),
                   filtered.begin() + static_cast<std::ptrdiff_t>(row_start + 1U + row_bytes));
    }
    return rgb;
}

template <typename Fn>
bool throws_png_error(Fn&& fn)
{
    try {
        fn();
        return false;
    } catch (PngError const&) {
        return true;
    } catch (...) {
        return false;
    }
}

#ifndef FOGRE_SKIP_SUBPROCESS_TESTS
void set_fake_ffmpeg_mode(char const* mode)
{
#ifdef _WIN32
    (void)_putenv_s("FOGRE_FAKE_FFMPEG_MODE", mode);
#else
    (void)setenv("FOGRE_FAKE_FFMPEG_MODE", mode, 1);
#endif
}
#endif

}  // namespace

int main()
{
    // Small exact roundtrip.
    {
        const std::vector<std::uint8_t> rgb{255U, 0U, 0U,   0U,  255U, 0U,
                                            0U,   0U, 255U, 10U, 20U,  30U};
        const auto png = encode_rgb8_png(2, 2, rgb);
        int width = 0;
        int height = 0;
        const auto decoded = decode_stored_png(png, width, height);
        FOGRE_CHECK(width == 2 && height == 2);
        FOGRE_CHECK(decoded == rgb);
    }
    // Larger image spanning multiple 65535-byte stored deflate blocks.
    {
        constexpr int width = 256;
        constexpr int height = 300;
        std::vector<std::uint8_t> rgb(static_cast<std::size_t>(width) * height * 3U);
        for (std::size_t i = 0; i < rgb.size(); ++i) {
            rgb[i] = static_cast<std::uint8_t>((i * 31U + (i >> 8U) * 17U) & 0xFFU);
        }
        const auto png = encode_rgb8_png(width, height, rgb);
        int decoded_width = 0;
        int decoded_height = 0;
        const auto decoded = decode_stored_png(png, decoded_width, decoded_height);
        FOGRE_CHECK(decoded_width == width && decoded_height == height);
        FOGRE_CHECK(decoded == rgb);
        FOGRE_CHECK(png.size() < rgb.size());
    }
    // Highly compressible synthetic frame shrinks dramatically (FRS-50).
    {
        constexpr int width = 64;
        constexpr int height = 48;
        std::vector<std::uint8_t> rgb(static_cast<std::size_t>(width) * height * 3U);
        for (int y = 0; y < height; ++y) {
            for (int x = 0; x < width; ++x) {
                const std::size_t offset =
                    (static_cast<std::size_t>(y) * static_cast<std::size_t>(width) +
                     static_cast<std::size_t>(x)) *
                    3U;
                rgb[offset] = static_cast<std::uint8_t>(40 + x / 4);
                rgb[offset + 1U] = static_cast<std::uint8_t>(50 + y / 4);
                rgb[offset + 2U] = static_cast<std::uint8_t>(60 + (x + y) / 8);
            }
        }
        const auto png = encode_rgb8_png(width, height, rgb);
        int decoded_width = 0;
        int decoded_height = 0;
        const auto decoded = decode_stored_png(png, decoded_width, decoded_height);
        FOGRE_CHECK(decoded_width == width && decoded_height == height);
        FOGRE_CHECK(decoded == rgb);
        FOGRE_CHECK(png.size() < rgb.size() / 4U);
    }
    // Incompressible noise falls back to stored deflate (bounded overhead).
    {
        constexpr int width = 64;
        constexpr int height = 48;
        std::vector<std::uint8_t> rgb(static_cast<std::size_t>(width) * height * 3U);
        std::uint32_t state = 0x12345678U;
        for (auto& byte : rgb) {
            state = state * 1664525U + 1013904223U;
            byte = static_cast<std::uint8_t>((state >> 16U) & 0xFFU);
        }
        const auto png = encode_rgb8_png(width, height, rgb);
        int decoded_width = 0;
        int decoded_height = 0;
        const auto decoded = decode_stored_png(png, decoded_width, decoded_height);
        FOGRE_CHECK(decoded_width == width && decoded_height == height);
        FOGRE_CHECK(decoded == rgb);
        FOGRE_CHECK(png.size() > rgb.size());
        FOGRE_CHECK(png.size() < rgb.size() + 1000U);
    }
    // Validation errors.
    {
        const std::vector<std::uint8_t> rgb(12U, 0U);
        FOGRE_CHECK(throws_png_error([&] { (void)encode_rgb8_png(0, 2, rgb); }));
        FOGRE_CHECK(throws_png_error([&] { (void)encode_rgb8_png(2, -1, rgb); }));
        FOGRE_CHECK(
            throws_png_error([&] { (void)encode_rgb8_png(2, 2, std::vector<std::uint8_t>(11U)); }));
    }
    // Base64 encoding vectors (RFC 4648).
    {
        auto encode_string = [](std::string const& text) {
            return base64_encode(std::span<const std::uint8_t>(
                reinterpret_cast<const std::uint8_t*>(text.data()), text.size()));
        };
        FOGRE_CHECK(encode_string("").empty());
        FOGRE_CHECK(encode_string("f") == "Zg==");
        FOGRE_CHECK(encode_string("fo") == "Zm8=");
        FOGRE_CHECK(encode_string("foo") == "Zm9v");
        FOGRE_CHECK(encode_string("foobar") == "Zm9vYmFy");
        const std::vector<std::uint8_t> binary{0x00U, 0xFFU, 0x80U, 0x7FU, 0x01U};
        FOGRE_CHECK(base64_encode(binary) == "AP+AfwE=");
    }
#ifndef FOGRE_SKIP_SUBPROCESS_TESTS
    // H264Pipe failure paths: broken pipe, hung child timeout, successful exit (FRS-52).
    {
        const std::filesystem::path fake_ffmpeg = FOGRE_FAKE_FFMPEG_PATH;
        const auto temp_dir = std::filesystem::temp_directory_path() / "fogrescue_h264_pipe_test";
        std::error_code ignored;
        std::filesystem::remove_all(temp_dir, ignored);
        std::filesystem::create_directories(temp_dir);

        set_fake_ffmpeg_mode("ok");
        {
            const auto output = temp_dir / "ok.mp4";
            auto pipe =
                fogrescue::video_export::H264Pipe::start(fake_ffmpeg, 4, 4, 10.0, 18, output);
            const std::vector<std::uint8_t> bytes(64U, 0x11U);
            FOGRE_CHECK(pipe.write(bytes));
            FOGRE_CHECK(pipe.finish(std::chrono::milliseconds(3000)) == 0);
            std::error_code size_error;
            FOGRE_CHECK(std::filesystem::file_size(output, size_error) > 0U);
        }

        set_fake_ffmpeg_mode("exit-early");
        {
            const auto output = temp_dir / "early.mp4";
            auto pipe =
                fogrescue::video_export::H264Pipe::start(fake_ffmpeg, 4, 4, 10.0, 18, output);
            bool write_ok = true;
            const std::vector<std::uint8_t> chunk(1U << 16U, 0x22U);
            for (int i = 0; i < 64 && write_ok; ++i) {
                write_ok = pipe.write(chunk);
            }
            const int status = pipe.finish(std::chrono::milliseconds(3000));
            FOGRE_CHECK(!write_ok || status != 0);
            FOGRE_CHECK(status != 0);
        }

        set_fake_ffmpeg_mode("hang");
        {
            const auto output = temp_dir / "hang.mp4";
            auto pipe =
                fogrescue::video_export::H264Pipe::start(fake_ffmpeg, 4, 4, 10.0, 18, output);
            const int status = pipe.finish(std::chrono::milliseconds(150));
            FOGRE_CHECK(status == 124);
        }

        set_fake_ffmpeg_mode("ok");
        std::filesystem::remove_all(temp_dir, ignored);
    }
#endif
    return fogrescue::test::summary("test_video_export");
}
