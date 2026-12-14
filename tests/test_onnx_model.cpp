// W5/A08 model import and real inference slice using ONNX Runtime C API.
// Skips (exit 77) when no ONNX Runtime shared library is available.
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "check.hpp"
#include "fogrescue/core/onnx_model.hpp"

using fogrescue::core::OnnxModel;
using fogrescue::core::OnnxModelError;

namespace {

template <typename Fn>
bool throws_onnx_error(Fn&& fn)
{
    try {
        fn();
        return false;
    } catch (OnnxModelError const&) {
        return true;
    } catch (...) {
        return false;
    }
}

std::filesystem::path find_runtime_library()
{
#ifdef FOGRE_ORT_LIBRARY_PATH
    std::filesystem::path configured = FOGRE_ORT_LIBRARY_PATH;
    if (!configured.empty() && std::filesystem::exists(configured)) {
        return configured;
    }
#endif
#ifdef _MSC_VER
    char* env_value = nullptr;
    size_t env_length = 0;
    if (_dupenv_s(&env_value, &env_length, "FOGRE_ORT_LIBRARY") == 0 && env_value != nullptr) {
        std::filesystem::path from_env = env_value;
        std::free(env_value);
        if (!from_env.empty() && std::filesystem::exists(from_env)) {
            return from_env;
        }
    }
#else
    const char* env = std::getenv("FOGRE_ORT_LIBRARY");
    if (env != nullptr) {
        std::filesystem::path from_env = env;
        if (!from_env.empty() && std::filesystem::exists(from_env)) {
            return from_env;
        }
    }
#endif
    return {};
}

bool near_float(float actual, float expected)
{
    return std::fabs(actual - expected) <= 1e-5f;
}

}  // namespace

int main()
{
    const std::filesystem::path runtime = find_runtime_library();
    if (runtime.empty()) {
        std::printf(
            "SKIP: ONNX Runtime shared library not configured (set FOGRE_ORT_LIBRARY "
            "or configure -DFOGRE_ORT_LIBRARY=...)\n");
        return 77;
    }

    const std::filesystem::path model_path =
        std::filesystem::path(FOGRE_SOURCE_DIR) / "tests" / "models" / "tiny_add.onnx";

    // Missing runtime library and invalid model files are rejected.
    FOGRE_CHECK(throws_onnx_error([&] {
        OnnxModel bad(std::filesystem::path("nonexistent_onnxruntime_library"), model_path);
    }));
    FOGRE_CHECK(throws_onnx_error(
        [&] { OnnxModel bad(runtime, std::filesystem::path("nonexistent_model.onnx")); }));
    const std::filesystem::path bad_model =
        std::filesystem::temp_directory_path() / "fogrescue_bad_model.onnx";
    {
        std::ofstream out(bad_model, std::ios::binary);
        const char garbage[] = {'n', 'o', 't', ' ', 'o', 'n', 'n', 'x'};
        out.write(garbage, sizeof(garbage));
    }
    FOGRE_CHECK(throws_onnx_error([&] { OnnxModel bad(runtime, bad_model); }));
    std::error_code ignored;
    std::filesystem::remove(bad_model, ignored);

    // Real model import and inference.
    OnnxModel model(runtime, model_path);
    FOGRE_CHECK(!model.runtime_version().empty());
    FOGRE_CHECK(model.input_info().name == "X");
    FOGRE_CHECK(model.output_info().name == "Y");
    FOGRE_CHECK(model.input_info().shape.size() == 2);
    FOGRE_CHECK(model.output_info().shape.size() == 2);
    if (model.input_info().shape.size() == 2) {
        FOGRE_CHECK(model.input_info().shape[0] == 1);
        FOGRE_CHECK(model.input_info().shape[1] == 4);
    }
    if (model.output_info().shape.size() == 2) {
        FOGRE_CHECK(model.output_info().shape[0] == 1);
        FOGRE_CHECK(model.output_info().shape[1] == 4);
    }

    const std::vector<float> input_a{1.0f, 2.0f, 3.0f, 4.0f};
    const auto output_a = model.run(input_a);
    FOGRE_CHECK(output_a.size() == 4);
    if (output_a.size() == 4) {
        FOGRE_CHECK(near_float(output_a[0], 11.0f));
        FOGRE_CHECK(near_float(output_a[1], 22.0f));
        FOGRE_CHECK(near_float(output_a[2], 33.0f));
        FOGRE_CHECK(near_float(output_a[3], 44.0f));
    }

    const std::vector<float> input_b{0.0f, -1.0f, 2.5f, 100.0f};
    const auto output_b = model.run(input_b);
    FOGRE_CHECK(output_b.size() == 4);
    if (output_b.size() == 4) {
        FOGRE_CHECK(near_float(output_b[0], 10.0f));
        FOGRE_CHECK(near_float(output_b[1], 19.0f));
        FOGRE_CHECK(near_float(output_b[2], 32.5f));
        FOGRE_CHECK(near_float(output_b[3], 140.0f));
    }

    // Wrong input tensor size is rejected.
    FOGRE_CHECK(throws_onnx_error([&] { (void)model.run(std::vector<float>{1.0f, 2.0f, 3.0f}); }));

    // Move keeps the imported model usable.
    OnnxModel moved(std::move(model));
    const auto output_moved = moved.run(input_a);
    FOGRE_CHECK(output_moved.size() == 4);
    if (output_moved.size() == 4) {
        FOGRE_CHECK(near_float(output_moved[0], 11.0f));
    }
    // Moved-from object accessors are safe and expose empty metadata.
    FOGRE_CHECK(model.runtime_version().empty());
    FOGRE_CHECK(model.input_info().shape.empty());
    FOGRE_CHECK(model.output_info().shape.empty());

    return fogrescue::test::summary("test_onnx_model");
}
