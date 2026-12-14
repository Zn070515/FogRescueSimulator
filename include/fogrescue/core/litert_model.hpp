#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace fogrescue::core {

/// Error raised for LiteRT runtime loading, TFLite model import or inference failures.
class TfliteModelError : public std::runtime_error
{
   public:
    using std::runtime_error::runtime_error;
};

enum class TensorDataType : std::uint8_t {
    kFloat32 = 1,
    kInt8 = 2,
    kUInt8 = 3,
    kOther = 255,
};

struct TensorQuantization
{
    bool present = false;
    double scale = 1.0;
    std::int64_t zero_point = 0;
};

struct LiteRtTensorInfo
{
    std::vector<std::int64_t> shape;
    TensorDataType dtype = TensorDataType::kOther;
    TensorQuantization quantization{};

    auto element_count() const noexcept -> std::size_t;
    auto byte_size() const noexcept -> std::size_t;
};

/// Minimal LiteRT (TFLite) C API backend for real .tflite model inference.
/// The runtime shared library (libLiteRt / LiteRt DLL) is loaded dynamically at
/// construction, so building and default tests do not link it. Supports a single
/// fixed-shape input and single fixed-shape output of float32/int8/uint8 in the
/// first slice. Not thread-safe per instance.
class TfliteModel
{
   public:
    /// Loads the LiteRT runtime from runtime_library_path and the .tflite model
    /// from model_path. Throws TfliteModelError on any load/validation error.
    TfliteModel(std::filesystem::path const& runtime_library_path,
                std::filesystem::path const& model_path);
    ~TfliteModel();

    TfliteModel(TfliteModel const&) = delete;
    auto operator=(TfliteModel const&) -> TfliteModel& = delete;
    TfliteModel(TfliteModel&& other) noexcept;
    auto operator=(TfliteModel&& other) noexcept -> TfliteModel&;

    auto input_info() const noexcept -> LiteRtTensorInfo const&;
    auto output_info() const noexcept -> LiteRtTensorInfo const&;
    auto input_byte_size() const noexcept -> std::size_t;
    auto output_byte_size() const noexcept -> std::size_t;

    /// Runs synchronous inference on packed input bytes (must match input_byte_size()).
    /// Returns packed output bytes (output_byte_size()).
    auto run_raw(std::vector<std::uint8_t> const& input_bytes) -> std::vector<std::uint8_t>;

   private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace fogrescue::core
