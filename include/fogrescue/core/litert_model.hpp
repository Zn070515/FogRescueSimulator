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

/// Mirrors LiteRT element type identifiers so any model tensor type can be represented.
enum class TensorDataType : std::uint8_t {
    kNone = 0,
    kFloat32 = 1,
    kInt32 = 2,
    kUInt8 = 3,
    kInt64 = 4,
    kString = 5,
    kBool = 6,
    kInt16 = 7,
    kComplex64 = 8,
    kInt8 = 9,
    kFloat16 = 10,
    kFloat64 = 11,
    kComplex128 = 12,
    kUInt64 = 13,
    kResource = 14,
    kVariant = 15,
    kUInt32 = 16,
    kUInt16 = 17,
    kInt4 = 18,
    kBFloat16 = 19,
    kInt2 = 20,
    kUInt4 = 21,
    kFloat8E4M3FN = 22,
    kFloat8E5M2 = 23,
    kUnknown = 255,
};

enum class TensorQuantizationKind : std::uint8_t {
    kNone = 0,
    kPerTensor = 1,
    kPerChannel = 2,
    kBlockWise = 3,
    kUnsupported = 255,
};

struct TensorQuantization
{
    TensorQuantizationKind kind = TensorQuantizationKind::kNone;
    /// Per-tensor convenience fields (valid when kind == kPerTensor).
    double scale = 1.0;
    std::int64_t zero_point = 0;
    /// Per-channel metadata (valid when kind == kPerChannel).
    std::int32_t quantized_dimension = 0;
    std::vector<double> scales;
    std::vector<std::int64_t> zero_points;
};

struct LiteRtTensorInfo
{
    std::string name;
    /// Tensor shape; negative dimensions indicate dynamic dimensions reported by LiteRT.
    std::vector<std::int64_t> shape;
    TensorDataType dtype = TensorDataType::kUnknown;
    TensorQuantization quantization{};

    auto has_dynamic_dimensions() const noexcept -> bool;
    auto element_count() const noexcept -> std::size_t;
    auto byte_size() const noexcept -> std::size_t;
};

/// Generic LiteRT (TFLite) C API backend for arbitrary valid .tflite model files.
///
/// The runtime shared library (libLiteRt / LiteRt DLL) is loaded dynamically at
/// construction, so building and default tests do not link it. The model file is
/// accepted whenever LiteRT itself can load and compile it: input/output counts,
/// shapes (including dynamic dimensions), element types and quantization kinds are
/// inspected rather than validated against fixed constraints. Tensor types that
/// cannot be copied as raw bytes (e.g. strings/resources) or unresolved dynamic
/// shapes are reported through ready()/readiness_error() instead of rejecting the
/// model; callers can resize inputs before inference. Not thread-safe per instance.
class TfliteModel
{
   public:
    /// Loads the LiteRT runtime from runtime_library_path and the .tflite model
    /// from model_path. Throws TfliteModelError only when the runtime cannot be
    /// loaded or LiteRT rejects the model file.
    TfliteModel(std::filesystem::path const& runtime_library_path,
                std::filesystem::path const& model_path);
    ~TfliteModel();

    TfliteModel(TfliteModel const&) = delete;
    auto operator=(TfliteModel const&) -> TfliteModel& = delete;
    TfliteModel(TfliteModel&& other) noexcept;
    auto operator=(TfliteModel&& other) noexcept -> TfliteModel&;

    auto input_count() const noexcept -> std::size_t;
    auto output_count() const noexcept -> std::size_t;
    auto inputs() const noexcept -> std::vector<LiteRtTensorInfo> const&;
    auto outputs() const noexcept -> std::vector<LiteRtTensorInfo> const&;
    auto input_info(std::size_t index) const -> LiteRtTensorInfo const&;
    auto output_info(std::size_t index) const -> LiteRtTensorInfo const&;

    /// True when all input/output shapes and tensor types are representable as raw
    /// host byte buffers and buffers are allocated for inference.
    auto ready() const noexcept -> bool;
    auto readiness_error() const noexcept -> std::string const&;

    /// Resizes one input tensor to concrete positive dimensions, refreshes output
    /// shapes and reallocates buffers. Throws TfliteModelError on invalid index,
    /// rank mismatch or LiteRT resize failure.
    void resize_input(std::size_t input_index, std::vector<std::int64_t> const& shape);

    /// Runs synchronous inference with one packed input byte buffer per input and
    /// returns one packed output byte buffer per output. Byte sizes must match
    /// input_info(i).byte_size().
    auto run_raw(std::vector<std::vector<std::uint8_t>> const& inputs)
        -> std::vector<std::vector<std::uint8_t>>;

   private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace fogrescue::core
