#pragma once

#include <cstdint>
#include <filesystem>
#include <vector>

#include "fogrescue/core/litert_model.hpp"
#include "fogrescue/core/model_profile.hpp"
#include "fogrescue/core/runtime.hpp"

namespace fogrescue::algorithms {

/// Wraps a LiteRT/TFLite model + ModelProfile (classification v1/v2 or yolo_grid
/// detection v2) as an IAlgorithm. Receives only ObservationBundle frames,
/// preprocesses with layout/color/resize/letterbox/normalization, converts to
/// float32/int8/uint8 model input using LiteRT per-tensor quantization, runs real
/// LiteRT inference and emits frame-bound DebugOutput. Never reads world truth.
class TfliteModelAlgorithm : public fogrescue::core::IAlgorithm
{
   public:
    TfliteModelAlgorithm(fogrescue::core::ModelProfile profile,
                         std::filesystem::path const& runtime_library_path,
                         std::filesystem::path const& model_path);

    auto on_init() -> fogrescue::core::AlgorithmStatus override;
    auto on_step(fogrescue::core::ObservationBundle const& observation,
                 fogrescue::core::TimeNs sim_time_ns) -> fogrescue::core::AlgorithmResult override;
    auto on_reset() -> void override;
    auto on_shutdown() -> void override;

    auto frames_processed() const noexcept -> std::uint64_t;
    auto profile() const noexcept -> fogrescue::core::ModelProfile const&;
    auto model() const noexcept -> fogrescue::core::TfliteModel const&;

   private:
    auto input_tensor_to_bytes(std::vector<float> const& tensor) const -> std::vector<std::uint8_t>;
    auto output_bytes_to_floats(std::vector<std::uint8_t> const& bytes) const -> std::vector<float>;
    auto run_classification(fogrescue::core::Frame const& frame,
                            fogrescue::core::DebugOutput& debug) -> void;
    auto run_detection(fogrescue::core::Frame const& frame, fogrescue::core::DebugOutput& debug)
        -> void;

    fogrescue::core::ModelProfile profile_;
    fogrescue::core::TfliteModel model_;
    fogrescue::core::LiteRtTensorInfo input_info_;
    fogrescue::core::LiteRtTensorInfo output_info_;
    int grid_height_ = 0;
    int grid_width_ = 0;
    std::uint64_t frames_processed_ = 0;
};

}  // namespace fogrescue::algorithms
