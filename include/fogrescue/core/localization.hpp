#pragma once

#include <cstdint>
#include <deque>
#include <optional>
#include <utility>

#include "fogrescue/core/ou_noise.hpp"
#include "fogrescue/core/random.hpp"
#include "fogrescue/core/time.hpp"
#include "fogrescue/core/world.hpp"

namespace fogrescue::core {

/// Experimental off-board localization measurement (docs/03_WORLD.md: uses
/// historical true pose to generate measured pose; measurement state and truth
/// state do not share a write channel). UNCALIBRATED engineering model.
struct LocalizationSample
{
    /// Runtime-assigned measurement ID for Observation Tape traceability.
    std::uint64_t sample_id = 0;
    /// Simulation time at which this measurement is produced.
    TimeNs sample_time_ns = 0;
    /// Historical truth timestamp whose pose was measured (t - latency, clamped
    /// to the earliest recorded pose).
    TimeNs source_time_ns = 0;
    bool valid = false;
    double x_m = 0.0;
    double y_m = 0.0;
    double yaw_rad = 0.0;
};

/// Experimental deterministic periodic localization error (docs/04): each axis
/// adds amplitude * sin(2*pi*(elapsed/period_s) + phase_rad). Uncalibrated.
struct LocalizationPeriodicErrorConfig
{
    double x_amplitude_m = 0.0;
    double y_amplitude_m = 0.0;
    double yaw_amplitude_rad = 0.0;
    double period_s = 1.0;
    double phase_rad = 0.0;
};

struct LocalizationConfig
{
    bool enabled = false;
    DurationNs period_ns = 20'000'000;
    /// Measurement uses the true pose from `now - latency_ns` (never future/current
    /// pose when latency is positive).
    DurationNs latency_ns = 40'000'000;
    double position_noise_sigma_m = 0.0;
    double yaw_noise_sigma_rad = 0.0;
    double position_bias_x_m = 0.0;
    double position_bias_y_m = 0.0;
    double yaw_bias_rad = 0.0;
    /// Time-correlated drift (OU process per axis); zero disables drift.
    double position_drift_ou_sigma_m = 0.0;
    double yaw_drift_ou_sigma_rad = 0.0;
    double drift_ou_tau_s = 10.0;
    double dropout_probability = 0.0;
    /// Random-walk drift (docs/04: increment = q * sqrt(dt) * xi); zero disables.
    double position_random_walk_q_m_per_sqrt_s = 0.0;
    double yaw_random_walk_q_rad_per_sqrt_s = 0.0;
    /// Deterministic periodic error term (zero amplitudes disable it).
    LocalizationPeriodicErrorConfig periodic_error{};
    /// Experimental anomaly/burst/loss state machine (default disabled).
    BurstFaultConfig burst_fault{};
};

/// Independent off-board localization chain. Records a bounded history of
/// authoritative vehicle poses via observe() and produces delayed, noisy pose
/// measurements via update(); outputs are never written back to WorldState.
class LocalizationPipeline
{
   public:
    LocalizationPipeline(LocalizationConfig config, RngRegistry& rng);

    /// Clears pose history and resets drift/noise timing at `start_ns`.
    void reset(TimeNs start_ns, Pose2D const& initial_pose);

    /// Appends one historical true pose observation (monotonic, deterministic).
    void observe(TimeNs time_ns, Pose2D const& pose);

    /// Returns a measurement when a sample is due at `now_ns`; samples whose
    /// historical source is not yet covered are clamped to the earliest pose.
    auto update(TimeNs now_ns) -> std::optional<LocalizationSample>;

    auto config() const noexcept -> LocalizationConfig const&;

   private:
    struct HistoryEntry
    {
        TimeNs time_ns = 0;
        Pose2D pose{};
    };

    auto sample_pose_at(TimeNs target_ns) const -> std::pair<Pose2D, TimeNs>;
    auto sample_gaussian(RandomStream* stream, double sigma) -> double;

    LocalizationConfig config_;
    RandomStream* noise_x_stream_ = nullptr;
    RandomStream* noise_y_stream_ = nullptr;
    RandomStream* noise_yaw_stream_ = nullptr;
    RandomStream* dropout_stream_ = nullptr;
    std::optional<OuProcess> drift_x_;
    std::optional<OuProcess> drift_y_;
    std::optional<OuProcess> drift_yaw_;
    std::optional<RandomWalkProcess> rw_x_;
    std::optional<RandomWalkProcess> rw_y_;
    std::optional<RandomWalkProcess> rw_yaw_;
    std::optional<PeriodicTerm> periodic_x_;
    std::optional<PeriodicTerm> periodic_y_;
    std::optional<PeriodicTerm> periodic_yaw_;
    std::optional<BurstFaultModel> burst_fault_;
    std::deque<HistoryEntry> history_;
    TimeNs next_sample_ns_ = 0;
    TimeNs reset_time_ns_ = 0;
    TimeNs last_sample_time_ns_ = 0;
    bool has_last_sample_ = false;
};

}  // namespace fogrescue::core
