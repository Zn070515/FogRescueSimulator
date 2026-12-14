#pragma once

#include <cstdint>
#include <filesystem>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace fogrescue::core {

/// Error raised for ONNX Runtime loading, model import or inference failures.
class OnnxModelError : public std::runtime_error
{
   public:
    using std::runtime_error::runtime_error;
};

struct OnnxTensorInfo
{
    std::string name;
    std::vector<std::int64_t> shape;
};

/// Minimal ONNX Runtime C API backend for real model inference.
/// Supports single float32 input -> single float32 output models with fixed
/// positive shapes in this first slice. The runtime shared library is loaded
/// dynamically at construction (no link-time dependency on ONNX Runtime).
class OnnxModel
{
   public:
    /// Loads ONNX Runtime from runtime_library_path (onnxruntime.dll / libonnxruntime.so)
    /// and imports model_path. Throws OnnxModelError on any load/validation error.
    OnnxModel(std::filesystem::path const& runtime_library_path,
              std::filesystem::path const& model_path);
    ~OnnxModel();

    OnnxModel(OnnxModel const&) = delete;
    auto operator=(OnnxModel const&) -> OnnxModel& = delete;
    OnnxModel(OnnxModel&& other) noexcept;
    auto operator=(OnnxModel&& other) noexcept -> OnnxModel&;

    auto runtime_version() const -> std::string;
    auto input_info() const noexcept -> OnnxTensorInfo const&;
    auto output_info() const noexcept -> OnnxTensorInfo const&;

    /// Runs real inference on one float32 input tensor (flat row-major).
    /// Throws OnnxModelError when input size does not match the model input shape
    /// or when the runtime reports an error.
    auto run(std::vector<float> const& input) -> std::vector<float>;

   private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace fogrescue::core
