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

void write_bits_lsb(std::vector<std::uint8_t>& out, std::uint32_t& bit_buffer, int& bit_count,
                    std::uint32_t value, int bits)
{
    for (int i = 0; i < bits; ++i) {
        bit_buffer |= (((value >> i) & 1U) << bit_count);
        ++bit_count;
        if (bit_count == 8) {
            out.push_back(static_cast<std::uint8_t>(bit_buffer & 0xFFU));
            bit_buffer = 0U;
            bit_count = 0;
        }
    }
}

void write_huffman_code(std::vector<std::uint8_t>& out, std::uint32_t& bit_buffer, int& bit_count,
                        std::uint32_t code, int bits)
{
    for (int i = bits - 1; i >= 0; --i) {
        write_bits_lsb(out, bit_buffer, bit_count, (code >> i) & 1U, 1);
    }
}

void emit_fixed_literal(std::vector<std::uint8_t>& out, std::uint32_t& bit_buffer, int& bit_count,
                        int symbol)
{
    if (symbol <= 143) {
        write_huffman_code(out, bit_buffer, bit_count, 0x30U + static_cast<std::uint32_t>(symbol),
                           8);
    } else if (symbol <= 255) {
        write_huffman_code(out, bit_buffer, bit_count,
                           0x190U + static_cast<std::uint32_t>(symbol - 144), 9);
    } else if (symbol <= 279) {
        write_huffman_code(out, bit_buffer, bit_count, static_cast<std::uint32_t>(symbol - 256), 7);
    } else {
        write_huffman_code(out, bit_buffer, bit_count,
                           0xC0U + static_cast<std::uint32_t>(symbol - 280), 8);
    }
}

constexpr std::uint16_t kLengthBase[29] = {3,  4,  5,  6,   7,   8,   9,   10,  11, 13,
                                           15, 17, 19, 23,  27,  31,  35,  43,  51, 59,
                                           67, 83, 99, 115, 131, 163, 195, 227, 258};
constexpr std::uint8_t kLengthExtra[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2,
                                           2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
constexpr std::uint16_t kDistanceBase[30] = {
    1,   2,   3,   4,   5,   7,    9,    13,   17,   25,   33,   49,   65,    97,    129,
    193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
constexpr std::uint8_t kDistanceExtra[30] = {0, 0, 0, 0, 1, 1, 2, 2,  3,  3,  4,  4,  5,  5,  6,
                                             6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};

auto encode_zlib_fixed_huffman(std::span<const std::uint8_t> raw) -> std::vector<std::uint8_t>
{
    constexpr std::size_t kWindow = 32768U;
    constexpr int kMinMatch = 3;
    constexpr int kMaxMatch = 258;
    constexpr std::size_t kHashSize = 1U << 15U;
    constexpr int kMaxChain = 32;

    std::vector<int> head(kHashSize, -1);
    std::vector<int> previous(raw.size(), -1);
    auto insert = [&](std::size_t position) {
        if (position + 2U >= raw.size()) {
            return;
        }
        const std::uint32_t hash = ((static_cast<std::uint32_t>(raw[position]) << 10U) ^
                                    (static_cast<std::uint32_t>(raw[position + 1U]) << 5U) ^
                                    static_cast<std::uint32_t>(raw[position + 2U])) &
                                   (kHashSize - 1U);
        previous[position] = head[hash];
        head[hash] = static_cast<int>(position);
    };

    std::vector<std::uint8_t> block;
    std::uint32_t bit_buffer = 0U;
    int bit_count = 0;
    write_bits_lsb(block, bit_buffer, bit_count, 1U, 1);  // BFINAL=1
    write_bits_lsb(block, bit_buffer, bit_count, 1U, 2);  // BTYPE=01 fixed Huffman

    std::size_t pos = 0U;
    while (pos < raw.size()) {
        int best_len = 0;
        int best_dist = 0;
        if (pos + 2U < raw.size()) {
            const std::uint32_t hash = ((static_cast<std::uint32_t>(raw[pos]) << 10U) ^
                                        (static_cast<std::uint32_t>(raw[pos + 1U]) << 5U) ^
                                        static_cast<std::uint32_t>(raw[pos + 2U])) &
                                       (kHashSize - 1U);
            int candidate = head[hash];
            int chain = kMaxChain;
            const int max_length =
                static_cast<int>(std::min<std::size_t>(kMaxMatch, raw.size() - pos));
            while (candidate >= 0 && chain-- > 0) {
                const std::size_t candidate_pos = static_cast<std::size_t>(candidate);
                if (candidate_pos >= pos || pos - candidate_pos > kWindow) {
                    break;
                }
                if (best_len == 0 || raw[candidate_pos + static_cast<std::size_t>(best_len)] ==
                                         raw[pos + static_cast<std::size_t>(best_len)]) {
                    int length = 0;
                    while (length < max_length &&
                           raw[candidate_pos + static_cast<std::size_t>(length)] ==
                               raw[pos + static_cast<std::size_t>(length)]) {
                        ++length;
                    }
                    if (length > best_len) {
                        best_len = length;
                        best_dist = static_cast<int>(pos - candidate_pos);
                        if (best_len == max_length) {
                            break;
                        }
                    }
                }
                candidate = previous[candidate_pos];
            }
        }
        if (best_len >= kMinMatch) {
            int length_index = 28;
            while (length_index > 0 && kLengthBase[length_index] > best_len) {
                --length_index;
            }
            emit_fixed_literal(block, bit_buffer, bit_count, 257 + length_index);
            const int length_extra = kLengthExtra[length_index];
            if (length_extra > 0) {
                write_bits_lsb(block, bit_buffer, bit_count,
                               static_cast<std::uint32_t>(best_len - kLengthBase[length_index]),
                               length_extra);
            }
            int distance_index = 29;
            while (distance_index > 0 && kDistanceBase[distance_index] > best_dist) {
                --distance_index;
            }
            write_huffman_code(block, bit_buffer, bit_count,
                               static_cast<std::uint32_t>(distance_index), 5);
            const int distance_extra = kDistanceExtra[distance_index];
            if (distance_extra > 0) {
                write_bits_lsb(
                    block, bit_buffer, bit_count,
                    static_cast<std::uint32_t>(best_dist - kDistanceBase[distance_index]),
                    distance_extra);
            }
            const std::size_t end = pos + static_cast<std::size_t>(best_len);
            for (std::size_t p = pos; p < end; ++p) {
                insert(p);
            }
            pos = end;
        } else {
            emit_fixed_literal(block, bit_buffer, bit_count, raw[pos]);
            insert(pos);
            ++pos;
        }
    }
    emit_fixed_literal(block, bit_buffer, bit_count, 256);  // end-of-block
    if (bit_count > 0) {
        block.push_back(static_cast<std::uint8_t>(bit_buffer & 0xFFU));
        bit_buffer = 0U;
        bit_count = 0;
    }

    std::vector<std::uint8_t> zlib;
    zlib.reserve(block.size() + 6U);
    zlib.push_back(0x78U);
    zlib.push_back(0x01U);
    zlib.insert(zlib.end(), block.begin(), block.end());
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
    std::vector<std::uint8_t> zlib = encode_zlib_stored(filtered);
    std::vector<std::uint8_t> compressed = encode_zlib_fixed_huffman(filtered);
    if (compressed.size() < zlib.size()) {
        zlib = std::move(compressed);
    }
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
