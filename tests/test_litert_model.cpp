// W5/A08 TFLite/LiteRT slice: arbitrary legal model import, multi-IO and dynamic
// shape support, plus real complex int8 5-class YOLOv3-MobileNetV2 model checks.
// Skips (exit 77) when the LiteRT runtime library is unavailable.
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "check.hpp"
#include "fogrescue/core/litert_model.hpp"
#include "test_env.hpp"

using fogrescue::core::LiteRtTensorInfo;
using fogrescue::core::TensorDataType;
using fogrescue::core::TensorQuantizationKind;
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

std::vector<std::uint8_t> floats_to_bytes(std::vector<float> const& values)
{
    std::vector<std::uint8_t> bytes(values.size() * sizeof(float));
    if (!values.empty()) {
        std::memcpy(bytes.data(), values.data(), bytes.size());
    }
    return bytes;
}

std::vector<float> bytes_to_floats(std::vector<std::uint8_t> const& bytes)
{
    std::vector<float> values(bytes.size() / sizeof(float));
    if (!values.empty()) {
        std::memcpy(values.data(), bytes.data(), values.size() * sizeof(float));
    }
    return values;
}

bool shape_equals(std::vector<std::int64_t> const& shape,
                  std::initializer_list<std::int64_t> expected)
{
    if (shape.size() != expected.size()) {
        return false;
    }
    std::size_t index = 0;
    for (std::int64_t value : expected) {
        if (shape[index] != value) {
            return false;
        }
        ++index;
    }
    return true;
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

void test_dynamic_multi_io_model(std::filesystem::path const& runtime)
{
    const std::filesystem::path tiny_model = std::filesystem::path(FOGRE_SOURCE_DIR) / "tests" /
                                             "models" / "tiny_dynamic_multi_io.tflite";
    FOGRE_CHECK(std::filesystem::exists(tiny_model));
    TfliteModel model(runtime, tiny_model);
    FOGRE_CHECK(model.input_count() == 2);
    FOGRE_CHECK(model.output_count() == 2);
    FOGRE_CHECK(model.inputs().size() == 2);
    FOGRE_CHECK(model.outputs().size() == 2);
    FOGRE_CHECK(model.input_info(0).dtype == TensorDataType::kFloat32);
    FOGRE_CHECK(model.input_info(1).dtype == TensorDataType::kFloat32);
    FOGRE_CHECK(model.output_info(0).dtype == TensorDataType::kFloat32);
    FOGRE_CHECK(model.output_info(1).dtype == TensorDataType::kFloat32);
    FOGRE_CHECK(model.input_info(0).quantization.kind == TensorQuantizationKind::kNone);
    FOGRE_CHECK(shape_equals(model.input_info(0).shape, {1, 3}));
    FOGRE_CHECK(shape_equals(model.output_info(0).shape, {1, 3}));
    FOGRE_CHECK(model.ready());

    // Resize both dynamic-batch inputs to arbitrary concrete shapes.
    model.resize_input(0, {2, 3});
    model.resize_input(1, {2, 3});
    FOGRE_CHECK(model.ready());
    FOGRE_CHECK(shape_equals(model.input_info(0).shape, {2, 3}));
    FOGRE_CHECK(shape_equals(model.input_info(1).shape, {2, 3}));
    FOGRE_CHECK(shape_equals(model.output_info(0).shape, {2, 3}));
    FOGRE_CHECK(shape_equals(model.output_info(1).shape, {2, 3}));
    FOGRE_CHECK(model.input_info(0).byte_size() == 2U * 3U * sizeof(float));

    const std::vector<std::uint8_t> a = floats_to_bytes({1.0F, 2.0F, 3.0F, 4.0F, 5.0F, 6.0F});
    const std::vector<std::uint8_t> b = floats_to_bytes({10.0F, 20.0F, 30.0F, 40.0F, 50.0F, 60.0F});
    const auto outputs = model.run_raw({a, b});
    FOGRE_CHECK(outputs.size() == 2);
    const std::vector<float> expected_diff = {-9.0F, -18.0F, -27.0F, -36.0F, -45.0F, -54.0F};
    const std::vector<float> expected_sum = {11.0F, 22.0F, 33.0F, 44.0F, 55.0F, 66.0F};
    const std::vector<float> out0 = bytes_to_floats(outputs[0]);
    const std::vector<float> out1 = bytes_to_floats(outputs[1]);
    FOGRE_CHECK(out0.size() == expected_diff.size());
    FOGRE_CHECK(out1.size() == expected_sum.size());
    if (out0.size() == expected_diff.size() && out1.size() == expected_sum.size()) {
        for (std::size_t i = 0; i < expected_diff.size(); ++i) {
            FOGRE_CHECK_NEAR(out0[i], expected_diff[i], 1e-5);
            FOGRE_CHECK_NEAR(out1[i], expected_sum[i], 1e-5);
        }
    }

    // Invalid resize/run requests are rejected explicitly.
    FOGRE_CHECK(throws_litert_error([&] { model.resize_input(0, {2}); }));
    FOGRE_CHECK(throws_litert_error([&] { model.resize_input(0, {2, -1}); }));
    FOGRE_CHECK(throws_litert_error([&] { model.resize_input(2, {2, 3}); }));
    FOGRE_CHECK(throws_litert_error([&] { (void)model.run_raw({a}); }));
    FOGRE_CHECK(
        throws_litert_error([&] { (void)model.run_raw({a, std::vector<std::uint8_t>(1, 0)}); }));
    FOGRE_CHECK(throws_litert_error([&] { (void)model.input_info(2); }));
    FOGRE_CHECK(throws_litert_error([&] { (void)model.output_info(2); }));
}

void test_complex_model(std::filesystem::path const& runtime,
                        std::filesystem::path const& model_path)
{
    // Import the team's int8 5-class TFLite detection model and inspect metadata.
    TfliteModel model(runtime, model_path);
    FOGRE_CHECK(model.input_count() == 1);
    FOGRE_CHECK(model.output_count() == 1);
    FOGRE_CHECK(model.ready());

    const LiteRtTensorInfo& input = model.input_info(0);
    FOGRE_CHECK(input.dtype == TensorDataType::kInt8);
    FOGRE_CHECK(shape_equals(input.shape, {1, 160, 160, 3}));
    FOGRE_CHECK(input.quantization.kind == TensorQuantizationKind::kPerTensor);
    FOGRE_CHECK_NEAR(input.quantization.scale, 0.0384887755, 1e-6);
    FOGRE_CHECK(input.quantization.zero_point == 0);
    FOGRE_CHECK(input.byte_size() == 160U * 160U * 3U);

    const LiteRtTensorInfo& output = model.output_info(0);
    FOGRE_CHECK(output.dtype == TensorDataType::kInt8);
    FOGRE_CHECK(shape_equals(output.shape, {1, 20, 20, 30}));
    FOGRE_CHECK(output.quantization.kind == TensorQuantizationKind::kPerTensor);
    FOGRE_CHECK_NEAR(output.quantization.scale, 0.113638125, 1e-6);
    FOGRE_CHECK(output.quantization.zero_point == 46);
    FOGRE_CHECK(output.byte_size() == 20U * 20U * 30U);

    // Output matches Python TensorFlow Lite 2.11 reference on two deterministic inputs.
    std::vector<std::uint8_t> zeros(input.byte_size(), 0);
    const auto zeros_outputs = model.run_raw({zeros});
    FOGRE_CHECK(zeros_outputs.size() == 1);
    const auto& zeros_out = zeros_outputs[0];
    FOGRE_CHECK(zeros_out.size() == output.byte_size());
    FOGRE_CHECK(fnv1a(zeros_out) == 0x31d2795f301fccd1ULL);
    if (zeros_out.size() >= 12) {
        FOGRE_CHECK(static_cast<std::int8_t>(zeros_out[0]) == 62);
        FOGRE_CHECK(static_cast<std::int8_t>(zeros_out[1]) == 43);
        FOGRE_CHECK(static_cast<std::int8_t>(zeros_out[4]) == -39);
    }

    const std::vector<std::uint8_t> synthetic = synthetic_int8_input();
    const auto synth_outputs = model.run_raw({synthetic});
    FOGRE_CHECK(synth_outputs.size() == 1);
    const auto& synth_out = synth_outputs[0];
    FOGRE_CHECK(synth_out.size() == output.byte_size());
    FOGRE_CHECK(fnv1a(synth_out) == 0xf65e42f01659ee95ULL);
    if (synth_out.size() >= 12) {
        FOGRE_CHECK(static_cast<std::int8_t>(synth_out[0]) == 54);
        FOGRE_CHECK(static_cast<std::int8_t>(synth_out[1]) == 50);
        FOGRE_CHECK(static_cast<std::int8_t>(synth_out[4]) == -91);
    }

    // Wrong input byte size/count is rejected.
    FOGRE_CHECK(
        throws_litert_error([&] { (void)model.run_raw({std::vector<std::uint8_t>(10, 0)}); }));
    FOGRE_CHECK(throws_litert_error([&] { (void)model.run_raw({}); }));

    // The model's dynamic batch dimension can be resized to a new arbitrary batch.
    model.resize_input(0, {2, 160, 160, 3});
    FOGRE_CHECK(model.ready());
    FOGRE_CHECK(shape_equals(model.input_info(0).shape, {2, 160, 160, 3}));
    FOGRE_CHECK(shape_equals(model.output_info(0).shape, {2, 20, 20, 30}));
    FOGRE_CHECK(model.output_info(0).byte_size() == 2U * 20U * 20U * 30U);
    std::vector<std::uint8_t> zeros_batch2(2U * 160U * 160U * 3U, 0);
    const auto batch2_outputs = model.run_raw({zeros_batch2});
    FOGRE_CHECK(batch2_outputs.size() == 1);
    FOGRE_CHECK(batch2_outputs[0].size() == 2U * 20U * 20U * 30U);
    if (batch2_outputs[0].size() == 2U * 20U * 20U * 30U) {
        std::vector<std::uint8_t> first_batch(batch2_outputs[0].begin(),
                                              batch2_outputs[0].begin() + 12000);
        FOGRE_CHECK(fnv1a(first_batch) == 0x31d2795f301fccd1ULL);
    }

    // Move keeps the imported model usable; moved-from accessors are safe.
    TfliteModel moved(std::move(model));
    FOGRE_CHECK(moved.ready());
    const auto moved_outputs = moved.run_raw({zeros_batch2});
    FOGRE_CHECK(moved_outputs.size() == 1);
    FOGRE_CHECK(moved_outputs[0].size() == moved.output_info(0).byte_size());
    FOGRE_CHECK(model.inputs().empty());
    FOGRE_CHECK(model.outputs().empty());
    FOGRE_CHECK(model.input_count() == 0);
    FOGRE_CHECK(model.output_count() == 0);
    FOGRE_CHECK(!model.ready());
    FOGRE_CHECK(throws_litert_error([&] { (void)model.input_info(0); }));
}

}  // namespace

int run_tests()
{
    const std::filesystem::path runtime = find_litert_library();
    if (runtime.empty()) {
        std::printf("SKIP: LiteRT runtime not configured (set FOGRE_LITERT_LIBRARY)\n");
        return 77;
    }

    // Invalid runtime / model files are rejected.
    FOGRE_CHECK(throws_litert_error([&] {
        TfliteModel bad(std::filesystem::path("nonexistent_litert_library"),
                        std::filesystem::path("nonexistent_model.tflite"));
    }));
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

    // Repository fixture: two inputs, two outputs, dynamic batch shapes.
    test_dynamic_multi_io_model(runtime);

    // Optional local complex model from the team's model repository.
    const std::filesystem::path model_path = find_tflite_model();
    if (!model_path.empty()) {
        test_complex_model(runtime, model_path);
    }

    // Optional valid model using custom ops that standard LiteRT cannot compile:
    // must still import with metadata intact, reporting not-ready instead of throwing.
    const std::filesystem::path custom_op_model =
        fogrescue::test::env_path("FOGRE_TFLITE_CUSTOM_OP_MODEL");
    if (!custom_op_model.empty()) {
        TfliteModel custom(runtime, custom_op_model);
        FOGRE_CHECK(custom.input_count() >= 1);
        FOGRE_CHECK(custom.output_count() >= 1);
        FOGRE_CHECK(!custom.input_info(0).shape.empty());
        if (custom.ready()) {
            FOGRE_CHECK(custom.readiness_error().empty());
            std::vector<std::vector<std::uint8_t>> zeros;
            zeros.reserve(custom.input_count());
            for (std::size_t i = 0; i < custom.input_count(); ++i) {
                zeros.push_back(std::vector<std::uint8_t>(custom.input_info(i).byte_size(), 0U));
            }
            try {
                const auto outputs = custom.run_raw(zeros);
                FOGRE_CHECK(outputs.size() == custom.output_count());
                for (std::size_t i = 0; i < outputs.size(); ++i) {
                    FOGRE_CHECK(outputs[i].size() == custom.output_info(i).byte_size());
                }
            } catch (TfliteModelError const&) {
                // Import/metadata must succeed even if a custom op cannot execute.
            }
        } else {
            FOGRE_CHECK(!custom.readiness_error().empty());
            FOGRE_CHECK(throws_litert_error([&] { (void)custom.run_raw({}); }));
        }
    }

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
