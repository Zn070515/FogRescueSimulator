// W5/A08 TFLite/LiteRT slice: real complex model import & raw inference using the
// team's int8 5-class YOLOv3-MobileNetV2 TFLite model (external to this repo).
// Skips (exit 77) when the LiteRT runtime library or TFLite model is unavailable.
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "check.hpp"
#include "fogrescue/core/litert_model.hpp"
#include "test_env.hpp"

using fogrescue::core::TensorDataType;
using fogrescue::core::TfliteModel;
using fogrescue::core::TfliteModelError;

namespace {

template <typename Fn>
bool throws_litert_error(Fn&& fn)
{
    try {
        fn();
        return false;
    } catch (TfliteModelError const&) {
        return true;
    } catch (...) {
        return false;
    }
}

std::uint64_t fnv1a(const std::vector<std::uint8_t>& bytes)
{
    std::uint64_t hash = 14695981039346656037ULL;
    for (std::uint8_t byte : bytes) {
        hash ^= static_cast<std::uint64_t>(byte);
        hash *= 1099511628211ULL;
    }
    return hash;
}

std::filesystem::path find_litert_library()
{
#ifdef FOGRE_LITERT_LIBRARY_PATH
    std::filesystem::path configured = FOGRE_LITERT_LIBRARY_PATH;
    if (!configured.empty() && std::filesystem::exists(configured)) {
        return configured;
    }
#endif
    return fogrescue::test::env_path("FOGRE_LITERT_LIBRARY");
}

std::filesystem::path find_tflite_model()
{
#ifdef FOGRE_TFLITE_MODEL_PATH
    std::filesystem::path configured = FOGRE_TFLITE_MODEL_PATH;
    if (!configured.empty() && std::filesystem::exists(configured)) {
        return configured;
    }
#endif
    return fogrescue::test::env_path("FOGRE_TFLITE_MODEL");
}

std::vector<std::uint8_t> synthetic_int8_input()
{
    constexpr int kH = 160;
    constexpr int kW = 160;
    constexpr int kC = 3;
    std::vector<std::uint8_t> data(static_cast<std::size_t>(kH) * kW * kC);
    for (int y = 0; y < kH; ++y) {
        for (int x = 0; x < kW; ++x) {
            const int r = ((x * 3 + y * 5) % 256) - 128;
            const int g = (((x / 4 + y / 4) % 2) * 120) - 60;
            const int b = (((x + y) % 16) * 8) - 64;
            const std::size_t base =
                (static_cast<std::size_t>(y) * kW + static_cast<std::size_t>(x)) * kC;
            data[base] = static_cast<std::uint8_t>(static_cast<std::int8_t>(r));
            data[base + 1] = static_cast<std::uint8_t>(static_cast<std::int8_t>(g));
            data[base + 2] = static_cast<std::uint8_t>(static_cast<std::int8_t>(b));
        }
    }
    return data;
}

}  // namespace

int run_tests()
{
    const std::filesystem::path runtime = find_litert_library();
    const std::filesystem::path model_path = find_tflite_model();
    if (runtime.empty() || model_path.empty()) {
        std::printf(
            "SKIP: LiteRT runtime or TFLite model not configured "
            "(set FOGRE_LITERT_LIBRARY and FOGRE_TFLITE_MODEL)\n");
        return 77;
    }

    // Invalid runtime / model files are rejected.
    FOGRE_CHECK(throws_litert_error(
        [&] { TfliteModel bad(std::filesystem::path("nonexistent_litert_library"), model_path); }));
    FOGRE_CHECK(throws_litert_error(
        [&] { TfliteModel bad(runtime, std::filesystem::path("nonexistent_model.tflite")); }));
    const std::filesystem::path bad_model =
        std::filesystem::temp_directory_path() / "fogrescue_bad_model.tflite";
    {
        std::ofstream out(bad_model, std::ios::binary);
        const char garbage[] = {'n', 'o', 't', ' ', 't', 'f', 'l', 'i', 't', 'e'};
        out.write(garbage, sizeof(garbage));
    }
    FOGRE_CHECK(throws_litert_error([&] { TfliteModel bad(runtime, bad_model); }));
    std::error_code ignored;
    std::filesystem::remove(bad_model, ignored);

    // Import the team's int8 5-class TFLite detection model and inspect metadata.
    TfliteModel model(runtime, model_path);
    const auto input = model.input_info();
    FOGRE_CHECK(input.dtype == TensorDataType::kInt8);
    FOGRE_CHECK(input.shape.size() == 4);
    if (input.shape.size() == 4) {
        FOGRE_CHECK(input.shape[0] == 1);
        FOGRE_CHECK(input.shape[1] == 160);
        FOGRE_CHECK(input.shape[2] == 160);
        FOGRE_CHECK(input.shape[3] == 3);
    }
    FOGRE_CHECK(input.quantization.present);
    FOGRE_CHECK_NEAR(input.quantization.scale, 0.0384887755, 1e-6);
    FOGRE_CHECK(input.quantization.zero_point == 0);
    FOGRE_CHECK(model.input_byte_size() == 160U * 160U * 3U);

    const auto output = model.output_info();
    FOGRE_CHECK(output.dtype == TensorDataType::kInt8);
    FOGRE_CHECK(output.shape.size() == 4);
    if (output.shape.size() == 4) {
        FOGRE_CHECK(output.shape[0] == 1);
        FOGRE_CHECK(output.shape[1] == 20);
        FOGRE_CHECK(output.shape[2] == 20);
        FOGRE_CHECK(output.shape[3] == 30);
    }
    FOGRE_CHECK(output.quantization.present);
    FOGRE_CHECK_NEAR(output.quantization.scale, 0.113638125, 1e-6);
    FOGRE_CHECK(output.quantization.zero_point == 46);
    FOGRE_CHECK(model.output_byte_size() == 20U * 20U * 30U);

    // Output matches Python TensorFlow Lite 2.11 reference on two deterministic inputs.
    std::vector<std::uint8_t> zeros(model.input_byte_size(), 0);
    const auto zeros_out = model.run_raw(zeros);
    FOGRE_CHECK(zeros_out.size() == model.output_byte_size());
    FOGRE_CHECK(fnv1a(zeros_out) == 0x31d2795f301fccd1ULL);
    if (zeros_out.size() >= 12) {
        FOGRE_CHECK(static_cast<std::int8_t>(zeros_out[0]) == 62);
        FOGRE_CHECK(static_cast<std::int8_t>(zeros_out[1]) == 43);
        FOGRE_CHECK(static_cast<std::int8_t>(zeros_out[4]) == -39);
    }

    const std::vector<std::uint8_t> synthetic = synthetic_int8_input();
    const auto synth_out = model.run_raw(synthetic);
    FOGRE_CHECK(synth_out.size() == model.output_byte_size());
    FOGRE_CHECK(fnv1a(synth_out) == 0xf65e42f01659ee95ULL);
    if (synth_out.size() >= 12) {
        FOGRE_CHECK(static_cast<std::int8_t>(synth_out[0]) == 54);
        FOGRE_CHECK(static_cast<std::int8_t>(synth_out[1]) == 50);
        FOGRE_CHECK(static_cast<std::int8_t>(synth_out[4]) == -91);
    }

    // Wrong input byte size is rejected.
    FOGRE_CHECK(
        throws_litert_error([&] { (void)model.run_raw(std::vector<std::uint8_t>(10, 0)); }));

    // Move keeps the imported model usable; moved-from accessors are safe.
    TfliteModel moved(std::move(model));
    const auto moved_out = moved.run_raw(zeros);
    FOGRE_CHECK(moved_out.size() == moved.output_byte_size());
    FOGRE_CHECK(model.input_info().shape.empty());
    FOGRE_CHECK(model.input_byte_size() == 0);

    return fogrescue::test::summary("test_litert_model");
}

int main()
{
    try {
        return run_tests();
    } catch (std::exception const& error) {
        std::fprintf(stderr, "UNCAUGHT EXCEPTION: %s\n", error.what());
        return 2;
    } catch (...) {
        std::fprintf(stderr, "UNCAUGHT UNKNOWN EXCEPTION\n");
        return 2;
    }
}
