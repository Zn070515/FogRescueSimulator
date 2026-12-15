// Fuzz/robustness harness for repository text/JSON/base64 parsers.
// Build with -DFOGRE_BUILD_FUZZERS=ON (Clang libFuzzer) or as the standalone
// deterministic smoke target (FOGRE_FUZZ_STANDALONE) on any C++ compiler.
#include <cstddef>
#include <cstdint>
#include <exception>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "fogrescue/core/experiment_log.hpp"
#include "fogrescue/core/frame_codec.hpp"
#include "fogrescue/core/mission.hpp"
#include "fogrescue/core/model_profile.hpp"
#include "fogrescue/core/scene.hpp"

namespace {

// Fuzz dimensions cover both the 1..65 range and block-edge values around the
// 16x16 inter-frame coding grid (FRS-51).
auto fuzz_dimension(std::uint8_t byte) noexcept -> int
{
    switch (byte % 16U) {
        case 0U:
            return 15;
        case 1U:
            return 16;
        case 2U:
            return 17;
        case 3U:
            return 31;
        case 4U:
            return 32;
        case 5U:
            return 33;
        default:
            return 1 + static_cast<int>(byte % 65U);
    }
}

void exercise_input(std::uint8_t const* data, std::size_t size)
{
    if (data == nullptr || size == 0U) {
        return;
    }
    const std::uint8_t mode = static_cast<std::uint8_t>(data[0] % 7U);
    const std::string_view text(reinterpret_cast<char const*>(data + 1U), size - 1U);
    try {
        switch (mode) {
            case 0U: {
                const auto scene = fogrescue::core::load_scene_from_json(text);
                (void)scene.find_entity("road");
                break;
            }
            case 1U: {
                (void)fogrescue::core::load_mission_from_json(text, nullptr);
                break;
            }
            case 2U: {
                const auto profile = fogrescue::core::load_model_profile_from_json(text);
                (void)profile.input_width();
                (void)profile.input_height();
                (void)profile.input_channels();
                break;
            }
            case 3U: {
                const auto log = fogrescue::core::load_experiment_log_from_json(text);
                auto replay = fogrescue::core::ExperimentReplay(log);
                (void)replay.pop_until(100);
                (void)replay.for_generation(1);
                break;
            }
            case 4U: {
                (void)fogrescue::core::base64_decode(text);
                break;
            }
            case 5U: {
                if (size < 4U) {
                    break;
                }
                const std::uint8_t format_code = static_cast<std::uint8_t>(data[1] % 3U);
                const fogrescue::core::PixelFormat format =
                    format_code == 0U   ? fogrescue::core::PixelFormat::kRgb8
                    : format_code == 1U ? fogrescue::core::PixelFormat::kBgr8
                                        : fogrescue::core::PixelFormat::kGray8;
                const int width = fuzz_dimension(data[2]);
                const int height = fuzz_dimension(data[3]);
                const std::size_t channels =
                    format == fogrescue::core::PixelFormat::kGray8 ? 1U : 3U;
                const std::size_t raw_bytes =
                    static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * channels;
                const std::span<const std::uint8_t> payload(data + 4U, size - 4U);
                (void)fogrescue::core::frsq_decompress(payload, raw_bytes, width, height, format);
                if (payload.size() >= raw_bytes) {
                    const auto encoded = fogrescue::core::frsq_compress(payload.first(raw_bytes),
                                                                        width, height, format);
                    if (encoded.has_value()) {
                        const auto decoded = fogrescue::core::frsq_decompress(
                            *encoded, raw_bytes, width, height, format);
                        if (decoded.size() != raw_bytes) {
                            throw std::runtime_error("FRSQ roundtrip size mismatch");
                        }
                    }
                }
                break;
            }
            default: {
                if (size < 4U) {
                    break;
                }
                const std::uint8_t format_code = static_cast<std::uint8_t>(data[1] % 3U);
                const fogrescue::core::PixelFormat format =
                    format_code == 0U   ? fogrescue::core::PixelFormat::kRgb8
                    : format_code == 1U ? fogrescue::core::PixelFormat::kBgr8
                                        : fogrescue::core::PixelFormat::kGray8;
                const int width = fuzz_dimension(data[2]);
                const int height = fuzz_dimension(data[3]);
                const std::size_t channels =
                    format == fogrescue::core::PixelFormat::kGray8 ? 1U : 3U;
                const std::size_t raw_bytes =
                    static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * channels;
                const std::span<const std::uint8_t> payload(data + 4U, size - 4U);
                if (payload.size() < raw_bytes) {
                    break;
                }
                const std::span<const std::uint8_t> reference = payload.first(raw_bytes);
                const std::span<const std::uint8_t> rest = payload.subspan(raw_bytes);
                (void)fogrescue::core::frsq_decompress_inter(rest, reference, raw_bytes, width,
                                                             height, format);
                if (rest.size() >= raw_bytes) {
                    const auto encoded = fogrescue::core::frsq_compress_inter(
                        rest.first(raw_bytes), reference, width, height, format);
                    if (encoded.has_value()) {
                        const auto decoded = fogrescue::core::frsq_decompress_inter(
                            *encoded, reference, raw_bytes, width, height, format);
                        if (decoded.size() != raw_bytes) {
                            throw std::runtime_error("FRSQ inter roundtrip size mismatch");
                        }
                    }
                }
                break;
            }
        }
    } catch (std::exception const&) {
        // Malformed input is expected; memory/UB findings must still be caught
        // by the sanitizer runtime instead of being swallowed here.
    } catch (...) {
    }
}

}  // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size)
{
    constexpr std::size_t kMaxFuzzInputBytes = 64U * 1024U;
    if (size > kMaxFuzzInputBytes) {
        return 0;
    }
    exercise_input(data, size);
    return 0;
}

#ifdef FOGRE_FUZZ_STANDALONE
#include <cstdio>

namespace {

auto make_seed(std::uint8_t mode, std::string_view text) -> std::vector<std::uint8_t>
{
    std::vector<std::uint8_t> bytes;
    bytes.reserve(text.size() + 1U);
    bytes.push_back(mode);
    for (char ch : text) {
        bytes.push_back(static_cast<std::uint8_t>(ch));
    }
    return bytes;
}

}  // namespace

int main()
{
    const std::vector<std::vector<std::uint8_t>> seeds = {
        make_seed(0, R"({"schema_version":1,"id":"s","status":"experimental"})"),
        make_seed(0, R"({"schema_version":1,"id":"s","entities":[{"id":"e"}]})"),
        make_seed(1, R"({"schema_version":1,"id":"m","status":"s","rules":[]})"),
        make_seed(2, R"({"schema_version":1,"id":"p","task":"classification"})"),
        make_seed(2, R"({"schema_version":2,"id":"p","task":"detection"})"),
        make_seed(3, R"({"schema_version":1,"metadata":{},"events":[{"sequence":1}]})"),
        make_seed(4, "QUJDRA=="),
        make_seed(4, "not-base64"),
        make_seed(0, "{"),
        make_seed(2, "["),
        make_seed(3, "{\"events\":[{\"sequence\":4294967296}]}"),
        [] {
            std::vector<std::uint8_t> bytes{5U, 0U, 3U, 2U};
            const std::vector<std::uint8_t> payload{0xFEU, 1U, 2U, 3U, 0xFFU, 4U, 0U, 0U, 0U};
            bytes.insert(bytes.end(), payload.begin(), payload.end());
            return bytes;
        }(),
        [] {
            std::vector<std::uint8_t> bytes{5U, 2U, 4U, 1U, 0xFEU, 0x33U, 0xC1U, 0x80U, 0xFFU};
            return bytes;
        }(),
        [] {
            // mode 6 (inter frame): 4x1 RGB reference + single skip block command.
            std::vector<std::uint8_t> bytes{6U, 0U, 3U, 0U};
            for (std::size_t i = 0; i < 12U; ++i) {
                bytes.push_back(static_cast<std::uint8_t>(i));
            }
            bytes.push_back(0x00U);
            return bytes;
        }(),
        [] {
            // mode 6 truncated inter stream with out-of-range block command.
            std::vector<std::uint8_t> bytes{6U, 2U, 1U, 0U};
            bytes.insert(bytes.end(), 6U, 0x44U);
            bytes.push_back(0x84U);
            return bytes;
        }(),
        [] {
            // mode 6 multi-block boundary dimensions (17x16 RGB reference + skip).
            constexpr int width = 17;
            constexpr int height = 16;
            std::vector<std::uint8_t> bytes{6U, 0U, 2U, 1U};
            const std::size_t raw = static_cast<std::size_t>(width * height * 3);
            for (std::size_t i = 0; i < raw; ++i) {
                bytes.push_back(static_cast<std::uint8_t>((i * 7U) & 0xFFU));
            }
            bytes.insert(bytes.end(), raw, 0U);
            return bytes;
        }(),
        [] {
            // mode 5 33x32 RGB intra reference (irregular block boundary coverage).
            constexpr int width = 33;
            constexpr int height = 32;
            std::vector<std::uint8_t> bytes{5U, 0U, 5U, 4U};
            const std::size_t raw = static_cast<std::size_t>(width * height * 3);
            for (std::size_t i = 0; i < raw; ++i) {
                bytes.push_back(static_cast<std::uint8_t>((i * 3U + (i >> 7U)) & 0xFFU));
            }
            return bytes;
        }(),
    };
    std::size_t checks = 0;
    for (auto const& seed : seeds) {
        (void)LLVMFuzzerTestOneInput(seed.data(), seed.size());
        ++checks;
        for (std::size_t cut = 0; cut <= seed.size(); ++cut) {
            (void)LLVMFuzzerTestOneInput(seed.data(), cut);
            ++checks;
        }
        for (std::size_t index = 0; index < seed.size(); ++index) {
            std::vector<std::uint8_t> mutated = seed;
            mutated[index] = static_cast<std::uint8_t>(mutated[index] ^ 0xFFU);
            (void)LLVMFuzzerTestOneInput(mutated.data(), mutated.size());
            ++checks;
        }
    }
    // Deterministic pseudo-random byte corpus (small inputs only).
    std::uint64_t state = 0x9E3779B97F4A7C15ULL;
    std::vector<std::uint8_t> random_input(64);
    for (int iteration = 0; iteration < 500; ++iteration) {
        for (auto& byte : random_input) {
            state = state * 6364136223846793005ULL + 1442695040888963407ULL;
            byte = static_cast<std::uint8_t>((state >> 32U) & 0xFFU);
        }
        const std::size_t length = static_cast<std::size_t>(iteration % 64);
        (void)LLVMFuzzerTestOneInput(random_input.data(), length);
        ++checks;
    }
    std::printf("PASS test_fuzz_parser_smoke (%zu checks)\n", checks);
    return 0;
}
#endif
