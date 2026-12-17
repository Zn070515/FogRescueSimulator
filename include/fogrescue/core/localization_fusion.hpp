#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

#include "fogrescue/core/localization.hpp"
#include "fogrescue/core/sensors.hpp"
#include "fogrescue/core/time.hpp"
#include "fogrescue/core/world.hpp"

namespace fogrescue::core {

/// Experimental/UNCALIBRATED off-board localization fusion model. Combines
/// delayed off-board localization measurements with on-board dead reckoning
/// (encoder mean speed + IMU yaw rate) using a complementary-gain delayed
/// innovation correction:
///   - propagate the fused measurement-state pose with unicycle kinematics;
///   - when a valid localization sample arrives, compare it with the fused
///     pose interpolated at the sample's source_time_ns (latency-aware) and
///     apply position_gain / yaw_gain of the innovation to the current pose.
/// This operates only on measurement inputs (never world ground truth) and does
/// not write back to WorldState. All gains/limits are engineering assumptions
/// until calibrated against real data.
struct LocalizationFusionConfig
{
    /// When false, LocalizationFusion is an explicit no-op: update() returns an
    /// invalid sample and reset() never seeds a pose (disabled by default).
    bool enabled = false;
    /// Complementary correction gains in (0, 1].
    double position_gain = 0.3;
    double yaw_gain = 0.3;
    /// Maximum time since the last valid localization before the fused output
    /// is marked invalid (0 = unlimited dead-reckoning extrapolation).
    DurationNs max_extrapolation_ns = 0;
    /// Bounded fused-pose history used for latency-aware innovation lookup.
    std::size_t history_capacity = 2048U;
};

struct FusedLocalizationSample
{
    TimeNs time_ns = 0;
    /// False before initialization or after max_extrapolation_ns elapsed
    /// without a valid localization measurement.
    bool valid = false;
    double x_m = 0.0;
    double y_m = 0.0;
    double yaw_rad = 0.0;
    /// True when this update propagated without applying a valid localization.
    bool dead_reckoning_only = false;
    /// True when a valid localization measurement was applied/used to seed.
    bool localization_applied = false;
    /// Last applied delayed-innovation correction (current sample).
    double correction_x_m = 0.0;
    double correction_y_m = 0.0;
    double correction_yaw_rad = 0.0;
    /// Dead-reckoning inputs used for this update.
    double speed_mps = 0.0;
    double yaw_rate_radps = 0.0;
};

class LocalizationFusion
{
   public:
    explicit LocalizationFusion(LocalizationFusionConfig config);

    /// Clears history/state. With an explicit initial pose the estimator starts
    /// initialized at start_ns (no truth is read internally); otherwise it waits
    /// for the first valid localization measurement to seed the pose.
    void reset(TimeNs start_ns, std::optional<Pose2D> initial_pose = std::nullopt);

    /// Advances the estimator to now_ns (must be monotonic). `localization`
    /// should be supplied only when a new sample was delivered in this step
    /// (invalid samples are ignored except for counting as no update); encoder
    /// and IMU samples are optional and only used when valid.
    auto update(TimeNs now_ns, std::optional<LocalizationSample> const& localization,
                std::optional<EncoderSample> const& encoder, std::optional<ImuSample> const& imu)
        -> FusedLocalizationSample;

    auto config() const noexcept -> LocalizationFusionConfig const&;
    auto latest() const noexcept -> FusedLocalizationSample const&;

   private:
    struct HistoryEntry
    {
        TimeNs time_ns = 0;
        Pose2D pose{};
    };

    auto history_pose_at(TimeNs time_ns) const -> Pose2D;
    void push_history(TimeNs time_ns, Pose2D const& pose);

    LocalizationFusionConfig config_;
    bool initialized_ = false;
    Pose2D pose_{};
    TimeNs last_update_ns_ = 0;
    TimeNs last_valid_localization_ns_ = 0;
    std::vector<HistoryEntry> history_;
    FusedLocalizationSample latest_{};
};

}  // namespace fogrescue::core
