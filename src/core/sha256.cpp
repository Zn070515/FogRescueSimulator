#include "fogrescue/core/sha256.hpp"

#include <array>
#include <fstream>
#include <vector>

namespace fogrescue::core {
namespace {

constexpr std::array<std::uint32_t, 64> kRoundConstants = {
    0x428a2f98U, 0x71374491U, 0xb5c0fbcfU, 0xe9b5dba5U, 0x3956c25bU, 0x59f111f1U, 0x923f82a4U,
    0xab1c5ed5U, 0xd807aa98U, 0x12835b01U, 0x243185beU, 0x550c7dc3U, 0x72be5d74U, 0x80deb1feU,
    0x9bdc06a7U, 0xc19bf174U, 0xe49b69c1U, 0xefbe4786U, 0x0fc19dc6U, 0x240ca1ccU, 0x2de92c6fU,
    0x4a7484aaU, 0x5cb0a9dcU, 0x76f988daU, 0x983e5152U, 0xa831c66dU, 0xb00327c8U, 0xbf597fc7U,
    0xc6e00bf3U, 0xd5a79147U, 0x06ca6351U, 0x14292967U, 0x27b70a85U, 0x2e1b2138U, 0x4d2c6dfcU,
    0x53380d13U, 0x650a7354U, 0x766a0abbU, 0x81c2c92eU, 0x92722c85U, 0xa2bfe8a1U, 0xa81a664bU,
    0xc24b8b70U, 0xc76c51a3U, 0xd192e819U, 0xd6990624U, 0xf40e3585U, 0x106aa070U, 0x19a4c116U,
    0x1e376c08U, 0x2748774cU, 0x34b0bcb5U, 0x391c0cb3U, 0x4ed8aa4aU, 0x5b9cca4fU, 0x682e6ff3U,
    0x748f82eeU, 0x78a5636fU, 0x84c87814U, 0x8cc70208U, 0x90befffaU, 0xa4506cebU, 0xbef9a3f7U,
    0xc67178f2U};

auto rotr(std::uint32_t value, unsigned int bits) noexcept -> std::uint32_t
{
    return (value >> bits) | (value << (32U - bits));
}

void process_block(std::array<std::uint32_t, 8>& state, std::uint8_t const* block) noexcept
{
    std::array<std::uint32_t, 64> words{};
    for (std::size_t i = 0; i < 16U; ++i) {
        words[i] = (static_cast<std::uint32_t>(block[i * 4U]) << 24U) |
                   (static_cast<std::uint32_t>(block[i * 4U + 1U]) << 16U) |
                   (static_cast<std::uint32_t>(block[i * 4U + 2U]) << 8U) |
                   static_cast<std::uint32_t>(block[i * 4U + 3U]);
    }
    for (std::size_t i = 16U; i < 64U; ++i) {
        const std::uint32_t s0 =
            rotr(words[i - 15U], 7U) ^ rotr(words[i - 15U], 18U) ^ (words[i - 15U] >> 3U);
        const std::uint32_t s1 =
            rotr(words[i - 2U], 17U) ^ rotr(words[i - 2U], 19U) ^ (words[i - 2U] >> 10U);
        words[i] = words[i - 16U] + s0 + words[i - 7U] + s1;
    }
    std::uint32_t a = state[0];
    std::uint32_t b = state[1];
    std::uint32_t c = state[2];
    std::uint32_t d = state[3];
    std::uint32_t e = state[4];
    std::uint32_t f = state[5];
    std::uint32_t g = state[6];
    std::uint32_t h = state[7];
    for (std::size_t i = 0; i < 64U; ++i) {
        const std::uint32_t sigma1 = rotr(e, 6U) ^ rotr(e, 11U) ^ rotr(e, 25U);
        const std::uint32_t choose = (e & f) ^ ((~e) & g);
        const std::uint32_t temp1 = h + sigma1 + choose + kRoundConstants[i] + words[i];
        const std::uint32_t sigma0 = rotr(a, 2U) ^ rotr(a, 13U) ^ rotr(a, 22U);
        const std::uint32_t majority = (a & b) ^ (a & c) ^ (b & c);
        const std::uint32_t temp2 = sigma0 + majority;
        h = g;
        g = f;
        f = e;
        e = d + temp1;
        d = c;
        c = b;
        b = a;
        a = temp1 + temp2;
    }
    state[0] += a;
    state[1] += b;
    state[2] += c;
    state[3] += d;
    state[4] += e;
    state[5] += f;
    state[6] += g;
    state[7] += h;
}

auto to_hex(std::array<std::uint32_t, 8> const& state) -> std::string
{
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out;
    out.reserve(64U);
    for (std::uint32_t word : state) {
        for (int shift = 28; shift >= 0; shift -= 4) {
            out.push_back(kHex[(word >> shift) & 0x0FU]);
        }
    }
    return out;
}

}  // namespace

auto sha256_hex(std::span<const std::uint8_t> bytes) -> std::string
{
    std::array<std::uint32_t, 8> state = {0x6a09e667U, 0xbb67ae85U, 0x3c6ef372U, 0xa54ff53aU,
                                          0x510e527fU, 0x9b05688cU, 0x1f83d9abU, 0x5be0cd19U};
    std::size_t offset = 0;
    while (bytes.size() - offset >= 64U) {
        process_block(state, bytes.data() + offset);
        offset += 64U;
    }
    std::array<std::uint8_t, 128> padding{};
    const std::size_t remaining = bytes.size() - offset;
    for (std::size_t i = 0; i < remaining; ++i) {
        padding[i] = bytes[offset + i];
    }
    padding[remaining] = 0x80U;
    const std::size_t padded_length = remaining + 1U + 8U <= 64U ? 64U : 128U;
    const std::uint64_t bit_length = static_cast<std::uint64_t>(bytes.size()) * 8U;
    for (std::size_t i = 0; i < 8U; ++i) {
        padding[padded_length - 1U - i] =
            static_cast<std::uint8_t>((bit_length >> (8U * i)) & 0xFFU);
    }
    process_block(state, padding.data());
    if (padded_length == 128U) {
        process_block(state, padding.data() + 64U);
    }
    return to_hex(state);
}

auto sha256_hex(std::string_view text) -> std::string
{
    return sha256_hex(std::span<const std::uint8_t>(
        reinterpret_cast<std::uint8_t const*>(text.data()), text.size()));
}

auto sha256_file_hex(std::filesystem::path const& path) -> std::optional<std::string>
{
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        return std::nullopt;
    }
    constexpr std::array<std::uint32_t, 8> kInitialState = {0x6a09e667U, 0xbb67ae85U, 0x3c6ef372U,
                                                            0xa54ff53aU, 0x510e527fU, 0x9b05688cU,
                                                            0x1f83d9abU, 0x5be0cd19U};
    std::array<std::uint32_t, 8> state = kInitialState;
    std::array<std::uint8_t, 64> block{};
    std::uint64_t total_bytes = 0;
    while (input) {
        input.read(reinterpret_cast<char*>(block.data()),
                   static_cast<std::streamsize>(block.size()));
        const std::streamsize read_bytes = input.gcount();
        if (read_bytes <= 0) {
            break;
        }
        total_bytes += static_cast<std::uint64_t>(read_bytes);
        if (read_bytes == static_cast<std::streamsize>(block.size())) {
            process_block(state, block.data());
            continue;
        }
        // Final partial block: append padding and length, then finish.
        const std::size_t remaining = static_cast<std::size_t>(read_bytes);
        block[remaining] = 0x80U;
        if (remaining + 1U + 8U <= 64U) {
            for (std::size_t i = remaining + 1U; i < 64U; ++i) {
                block[i] = 0U;
            }
        } else {
            for (std::size_t i = remaining + 1U; i < 64U; ++i) {
                block[i] = 0U;
            }
            process_block(state, block.data());
            block.fill(0U);
        }
        const std::uint64_t bit_length = total_bytes * 8U;
        for (std::size_t i = 0; i < 8U; ++i) {
            block[63U - i] = static_cast<std::uint8_t>((bit_length >> (8U * i)) & 0xFFU);
        }
        process_block(state, block.data());
        return to_hex(state);
    }
    // Empty or exact-multiple-of-64 file: append the standard padding block.
    std::array<std::uint8_t, 64> padding{};
    padding[0] = 0x80U;
    const std::uint64_t bit_length = total_bytes * 8U;
    for (std::size_t i = 0; i < 8U; ++i) {
        padding[63U - i] = static_cast<std::uint8_t>((bit_length >> (8U * i)) & 0xFFU);
    }
    process_block(state, padding.data());
    return to_hex(state);
}

}  // namespace fogrescue::core
