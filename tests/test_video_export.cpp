// Video export building blocks: stored-DEFLATE PNG encoder and Base64 data URI helper.
#include <algorithm>
#include <cstdint>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

#include "check.hpp"
#include "fogrescue/core/frame_store.hpp"
#include "png_writer.hpp"

using fogrescue::video_export::base64_encode;
using fogrescue::video_export::encode_rgb8_png;
using fogrescue::video_export::PngError;

namespace {

auto read_u32_be(std::vector<std::uint8_t> const& data, std::size_t offset) -> std::uint32_t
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

// Minimal parser for PNGs emitted by encode_rgb8_png (stored deflate, filter 0).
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
    std::vector<std::uint8_t> chunks;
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
    FOGRE_CHECK(zlib.size() >= 8U);
    FOGRE_CHECK(zlib[0] == 0x78U && zlib[1] == 0x01U);
    std::vector<std::uint8_t> filtered;
    std::size_t zpos = 2U;
    bool final_seen = false;
    while (!final_seen) {
        FOGRE_CHECK(zpos + 5U <= zlib.size() - 4U);
        const std::uint8_t header = zlib[zpos++];
        FOGRE_CHECK((header & 0x06U) == 0U);  // stored blocks only
        final_seen = (header & 0x01U) != 0U;
        const std::uint16_t len = static_cast<std::uint16_t>(
            zlib[zpos] | (static_cast<std::uint16_t>(zlib[zpos + 1U]) << 8U));
        const std::uint16_t nlen = static_cast<std::uint16_t>(
            zlib[zpos + 2U] | (static_cast<std::uint16_t>(zlib[zpos + 3U]) << 8U));
        FOGRE_CHECK(static_cast<std::uint16_t>(len ^ nlen) == 0xFFFFU);
        zpos += 4U;
        FOGRE_CHECK(zpos + len <= zlib.size() - 4U);
        filtered.insert(filtered.end(), zlib.begin() + static_cast<std::ptrdiff_t>(zpos),
                        zlib.begin() + static_cast<std::ptrdiff_t>(zpos + len));
        zpos += len;
    }
    FOGRE_CHECK(zpos + 4U == zlib.size());
    const std::uint32_t expected_adler = read_u32_be(zlib, zpos);
    FOGRE_CHECK(adler32(filtered) == expected_adler);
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
    return fogrescue::test::summary("test_video_export");
}
