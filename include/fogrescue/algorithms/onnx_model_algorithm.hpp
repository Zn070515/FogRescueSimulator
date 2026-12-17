#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include "fogrescue/core/model_profile.hpp"
#include "fogrescue/core/onnx_model.hpp"
#include "fogrescue/core/runtime.hpp"

namespace fogrescue::algorithms {

struct ClassificationOutput
{
    std::string label;
    double confidence = 0.0;
    std::vector<double> probabilities;
};

/// Numerically stable softmax over logits (subtracts max before exp).
/// Throws std::invalid_argument when logits is empty.
auto softmax_stable(std::vector<float> const& logits) -> std::vector<double>;

/// Wraps an ONNX model + ModelProfile as an IAlgorithm. Supports classification
/// (schema v1/v2, output [1, num_labels]) and single-head yolo_grid detection
/// (schema v2, output [1, grid_h, grid_w, anchors * (5 + labels)]) with the
/// same preprocessing and decode semantics as TfliteModelAlgorithm. The
/// algorithm receives only ObservationBundle frames, applies profile-driven
/// preprocessing, executes real ONNX Runtime inference and emits frame-bound
/// DebugOutput. It never reads world ground truth.
class OnnxModelAlgorithm : public fogrescue::core::IAlgorithm
{
   public:
    OnnxModelAlgorithm(fogrescue::core::ModelProfile profile,
                       std::filesystem::path const& runtime_library_path,
                       std::filesystem::path const& model_path);

    auto on_init() -> fogrescue::core::AlgorithmStatus override;
    auto on_step(fogrescue::core::ObservationBundle const& observation,
                 fogrescue::core::TimeNs sim_time_ns) -> fogrescue::core::AlgorithmResult override;
    auto on_reset() -> void override;
    auto on_shutdown() -> void override;

    auto frames_processed() const noexcept -> std::uint64_t;
    auto profile() const noexcept -> fogrescue::core::ModelProfile const&;
    auto output_shape() const noexcept -> std::vector<std::int64_t> const&;
    auto runtime_version() const -> std::string;

    /// Details of the most recent successful classification step (label,
    /// confidence and real softmax probabilities). Cleared on reset, empty
    /// frame or error; never populated from fabricated data. Always empty for
    /// detection profiles (use DebugOutput detections instead).
    auto last_classification() const noexcept -> std::optional<ClassificationOutput> const&;

   private:
    auto run_classification(std::vector<float> const& logits, fogrescue::core::Frame const& frame,
                            fogrescue::core::DebugOutput& debug) -> void;
    auto run_detection(std::vector<float> const& output_values, fogrescue::core::Frame const& frame,
                       fogrescue::core::DebugOutput& debug) -> void;

    fogrescue::core::ModelProfile profile_;
    fogrescue::core::OnnxModel model_;
    std::vector<std::int64_t> output_shape_;
    int grid_height_ = 0;
    int grid_width_ = 0;
    std::uint64_t frames_processed_ = 0;
    std::optional<ClassificationOutput> last_classification_;
};

}  // namespace fogrescue::algorithms
