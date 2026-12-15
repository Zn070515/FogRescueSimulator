#pragma once

#include <cstdint>

#include "fogrescue/core/runtime.hpp"

namespace fogrescue::algorithms {

struct DemoVisionConfig
{
    double cruise_speed_mps = 1.0;
    double slowed_speed_mps = 0.5;
    /// steering_value = steering_gain_rad * normalized road-center error
    /// (positive when the road center appears to the right of image center).
    double steering_gain_rad = 0.4;
    /// Fraction of frame pixels above which a red blob counts as an entity.
    double red_area_threshold = 0.001;
    /// Minimum RGB channel value for road pixels.
    double min_road_brightness = 200.0;
    /// When true, a delivered frame without detectable road emits an explicit
    /// zero-speed/straight command instead of leaving the runtime to hold the
    /// previous command. Default false preserves "no command on lost road".
    bool stop_when_road_lost = false;
};

/// Deterministic demonstration algorithm that processes only Frame pixels:
/// detects near-white road pixels in the lower image band and red virtual-entity
/// pixels anywhere in the frame, then emits a speed/steering command and DebugOutput.
/// It uses no ground-truth world state. Default gains are experimental, not calibrated.
class DemoVisionAlgorithm : public fogrescue::core::IAlgorithm
{
   public:
    explicit DemoVisionAlgorithm(DemoVisionConfig config = {});

    auto on_init() -> fogrescue::core::AlgorithmStatus override;
    auto on_step(fogrescue::core::ObservationBundle const& observation,
                 fogrescue::core::TimeNs sim_time_ns) -> fogrescue::core::AlgorithmResult override;
    auto on_reset() -> void override;
    auto on_shutdown() -> void override;

    auto frames_processed() const noexcept -> std::uint64_t;
    auto config() const noexcept -> DemoVisionConfig const&;

    /// Validates and replaces the algorithm configuration. Throws
    /// std::invalid_argument on invalid values; existing config is preserved on failure.
    void set_config(DemoVisionConfig config);

   private:
    DemoVisionConfig config_;
    std::uint64_t frames_processed_ = 0;
};

}  // namespace fogrescue::algorithms
