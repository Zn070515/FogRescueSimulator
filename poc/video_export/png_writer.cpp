#include "png_writer.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <limits>
#include <string>
#include <vector>

#include "fogrescue/core/frame_store.hpp"

namespace fogrescue::video_export {
namespace {

constexpr std::size_t kPngSignatureSize = 8U;
constexpr std::array<std::uint8_t, kPngSignatureSize> kPngSignature{0x89U, 0x50U, 0x4EU, 0x47U,
                                                                    0x0DU, 0x0AU, 0x1AU, 0x0AU};

void append_u32_be(std::vector<std::uint8_t>& out, std::uint32_t value)
{
    out.push_back(static_cast<std::uint8_t>((value >> 24U) & 0xFFU));
    out.push_back(static_cast<std::uint8_t>((value >> 16U) & 0xFFU));
    out.push_back(static_cast<std::uint8_t>((value >> 8U) & 0xFFU));
    out.push_back(static_cast<std::uint8_t>(value & 0xFFU));
}

void append_chunk(std::vector<std::uint8_t>& out, char const (&type)[5],
                  std::span<const std::uint8_t> data)
{
    append_u32_be(out, static_cast<std::uint32_t>(data.size()));
    const std::size_t crc_start = out.size();
    out.insert(out.end(), type, type + 4);
    out.insert(out.end(), data.begin(), data.end());
    const auto crc = fogrescue::core::frame_store_crc32(
        std::span<const std::uint8_t>(out.data() + crc_start, 4U + data.size()));
    append_u32_be(out, crc);
}

auto adler32(std::span<const std::uint8_t> bytes) noexcept -> std::uint32_t
{
    constexpr std::uint32_t kModAdler = 65521U;
    std::uint32_t a = 1U;
    std::uint32_t b = 0U;
    for (std::uint8_t byte : bytes) {
        a = (a + byte) % kModAdler;
        b = (b + a) % kModAdler;
    }
    return (b << 16U) | a;
}

auto encode_zlib_stored(std::span<const std::uint8_t> raw) -> std::vector<std::uint8_t>
{
    std::vector<std::uint8_t> zlib;
    zlib.reserve(raw.size() + (raw.size() / 65535U + 1U) * 5U + 6U);
    zlib.push_back(0x78U);
    zlib.push_back(0x01U);
    std::size_t offset = 0U;
    do {
        const std::size_t remaining = raw.size() - offset;
        const std::size_t chunk = std::min<std::size_t>(remaining, 65535U);
        const bool final_block = offset + chunk >= raw.size();
        zlib.push_back(final_block ? 0x01U : 0x00U);
        const auto len = static_cast<std::uint16_t>(chunk);
        const auto nlen = static_cast<std::uint16_t>(~len);
        zlib.push_back(static_cast<std::uint8_t>(len & 0xFFU));
        zlib.push_back(static_cast<std::uint8_t>((len >> 8U) & 0xFFU));
        zlib.push_back(static_cast<std::uint8_t>(nlen & 0xFFU));
        zlib.push_back(static_cast<std::uint8_t>((nlen >> 8U) & 0xFFU));
        if (chunk > 0U) {
            zlib.insert(zlib.end(), raw.begin() + static_cast<std::ptrdiff_t>(offset),
                        raw.begin() + static_cast<std::ptrdiff_t>(offset + chunk));
        }
        offset += chunk;
    } while (offset < raw.size());
    append_u32_be(zlib, adler32(raw));
    return zlib;
}

}  // namespace

auto encode_rgb8_png(int width, int height, std::span<const std::uint8_t> rgb)
    -> std::vector<std::uint8_t>
{
    if (width <= 0 || height <= 0) {
        throw PngError("PNG dimensions must be positive");
    }
    const std::size_t w = static_cast<std::size_t>(width);
    const std::size_t h = static_cast<std::size_t>(height);
    if (w > std::numeric_limits<std::size_t>::max() / h / 3U) {
        throw PngError("PNG image size overflows");
    }
    if (rgb.size() != w * h * 3U) {
        throw PngError("PNG RGB buffer size does not match dimensions");
    }
    const std::size_t row_bytes = w * 3U;
    std::vector<std::uint8_t> filtered;
    filtered.reserve(h * (1U + row_bytes));
    for (std::size_t y = 0; y < h; ++y) {
        filtered.push_back(0U);
        const std::size_t row_start = y * row_bytes;
        filtered.insert(filtered.end(), rgb.begin() + static_cast<std::ptrdiff_t>(row_start),
                        rgb.begin() + static_cast<std::ptrdiff_t>(row_start + row_bytes));
    }
    const std::vector<std::uint8_t> zlib = encode_zlib_stored(filtered);
    std::vector<std::uint8_t> ihdr;
    ihdr.reserve(13U);
    append_u32_be(ihdr, static_cast<std::uint32_t>(width));
    append_u32_be(ihdr, static_cast<std::uint32_t>(height));
    ihdr.push_back(8U);  // bit depth
    ihdr.push_back(2U);  // color type: truecolor RGB
    ihdr.push_back(0U);  // compression
    ihdr.push_back(0U);  // filter
    ihdr.push_back(0U);  // interlace

    std::vector<std::uint8_t> png;
    png.reserve(kPngSignatureSize + 25U + 5U + 12U + zlib.size() + 12U + 12U);
    png.insert(png.end(), kPngSignature.begin(), kPngSignature.end());
    append_chunk(png, "IHDR", ihdr);
    append_chunk(png, "IDAT", zlib);
    append_chunk(png, "IEND", {});
    return png;
}

auto base64_encode(std::span<const std::uint8_t> bytes) -> std::string
{
    constexpr char kAlphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve(((bytes.size() + 2U) / 3U) * 4U);
    std::size_t i = 0U;
    while (i + 3U <= bytes.size()) {
        const std::uint32_t value = (static_cast<std::uint32_t>(bytes[i]) << 16U) |
                                    (static_cast<std::uint32_t>(bytes[i + 1U]) << 8U) |
                                    static_cast<std::uint32_t>(bytes[i + 2U]);
        out.push_back(kAlphabet[(value >> 18U) & 0x3FU]);
        out.push_back(kAlphabet[(value >> 12U) & 0x3FU]);
        out.push_back(kAlphabet[(value >> 6U) & 0x3FU]);
        out.push_back(kAlphabet[value & 0x3FU]);
        i += 3U;
    }
    if (i < bytes.size()) {
        const std::size_t remaining = bytes.size() - i;
        std::uint32_t value = static_cast<std::uint32_t>(bytes[i]) << 16U;
        if (remaining == 2U) {
            value |= static_cast<std::uint32_t>(bytes[i + 1U]) << 8U;
        }
        out.push_back(kAlphabet[(value >> 18U) & 0x3FU]);
        out.push_back(kAlphabet[(value >> 12U) & 0x3FU]);
        out.push_back(remaining == 2U ? kAlphabet[(value >> 6U) & 0x3FU] : '=');
        out.push_back('=');
    }
    return out;
}

}  // namespace fogrescue::video_export
