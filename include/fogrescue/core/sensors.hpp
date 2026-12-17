#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "fogrescue/core/ou_noise.hpp"
#include "fogrescue/core/random.hpp"
#include "fogrescue/core/scene.hpp"
#include "fogrescue/core/time.hpp"
#include "fogrescue/core/world.hpp"

namespace fogrescue::core {

/// Experimental IMU sample in vehicle body axes (x forward, y left, z up).
struct ImuSample
{
    /// Runtime-assigned measurement ID for Observation Tape traceability.
    std::uint64_t sample_id = 0;
    TimeNs sample_time_ns = 0;
    TimeNs delivery_time_ns = 0;
    bool valid = false;
    double accel_forward_mps2 = 0.0;
    double accel_left_mps2 = 0.0;
    double accel_up_mps2 = 0.0;
    double gyro_yaw_radps = 0.0;
};

/// Experimental wheel encoder sample. Quantization uses ticks_per_meter.
struct EncoderSample
{
    std::uint64_t sample_id = 0;
    TimeNs sample_time_ns = 0;
    TimeNs delivery_time_ns = 0;
    bool valid = false;
    double left_distance_m = 0.0;
    double right_distance_m = 0.0;
    double left_speed_mps = 0.0;
    double right_speed_mps = 0.0;
    int64_t left_ticks = 0;
    int64_t right_ticks = 0;
};

enum class RangeSensorKind : std::uint8_t {
    kRadar = 1,
    kTof = 2,
};

struct RangeDetection
{
    double range_m = 0.0;
    double bearing_rad = 0.0;  // relative to the range sensor center axis
};

struct RangeSensorSample
{
    std::string sensor_id;
    std::uint64_t sample_id = 0;
    RangeSensorKind kind = RangeSensorKind::kTof;
    TimeNs sample_time_ns = 0;
    TimeNs delivery_time_ns = 0;
    bool valid = false;
    std::vector<RangeDetection> detections;
};

/// Experimental/UNCALIBRATED sensor noise and timing parameters. Defaults are
/// engineering assumptions and must not be treated as calibrated device data.
struct ImuSensorConfig
{
    bool enabled = false;
    DurationNs period_ns = 10'000'000;
    double accel_noise_sigma_mps2 = 0.0;
    double gyro_noise_sigma_radps = 0.0;
    double gyro_bias_radps = 0.0;
    double gyro_bias_ou_sigma_radps = 0.0;
    double gyro_bias_ou_tau_s = 5.0;
    /// Dimensionless multiplicative scale error (docs/04: 比例误差):
    /// measured = ideal * (1 + scale_error) + bias + disturbance + noise.
    /// Must be finite and > -1 (preserves measurement sign); 0 disables.
    double accel_scale_error = 0.0;
    double gyro_scale_error = 0.0;
    /// Fixed accelerometer bias in body axes (m/s^2), added after scaling.
    double accel_bias_forward_mps2 = 0.0;
    double accel_bias_left_mps2 = 0.0;
    double accel_bias_up_mps2 = 0.0;
    double gravity_mps2 = 9.80665;
    /// Experimental anomaly/burst/loss state machine (default disabled).
    BurstFaultConfig burst_fault{};
};

struct EncoderSensorConfig
{
    bool enabled = false;
    DurationNs period_ns = 5'000'000;
    double ticks_per_meter = 1000.0;
    double track_width_m = 0.0;
    double speed_noise_sigma_mps = 0.0;
    /// Experimental anomaly/burst/loss state machine (default disabled).
    BurstFaultConfig burst_fault{};
};

struct RangeSensorConfig
{
    bool enabled = false;
    std::string id = "range_0";
    RangeSensorKind kind = RangeSensorKind::kTof;
    double mount_forward_m = 0.1;
    double mount_left_m = 0.0;
    double mount_height_m = 0.25;
    double beam_angle_rad = 0.0;  // center axis relative to vehicle forward
    double fov_rad = 0.0;
    int beam_count = 1;
    double max_range_m = 5.0;
    DurationNs period_ns = 20'000'000;
    double range_noise_sigma_m = 0.0;
    double bearing_noise_sigma_rad = 0.0;
    double dropout_probability = 0.0;
    /// Experimental anomaly/burst/loss state machine (default disabled).
    BurstFaultConfig burst_fault{};
};

/// Explicit shared physical-device disturbance channels (docs/04: correlated
/// multi-axis/multi-device physical disturbance via a common source and PSD
/// covariance). Channel units differ per index; the covariance matrix is
/// expressed in those channel units and sampled once per disturbance period,
/// then held across all sensor devices (sample-and-hold independent of physics
/// step). UNCALIBRATED engineering model.
inline constexpr std::size_t kSensorSharedDisturbanceChannelCount = 8U;

enum class SensorDisturbanceChannel : std::uint8_t {
    kImuAccelForward = 0,        // m/s^2
    kImuAccelLeft = 1,           // m/s^2
    kImuAccelUp = 2,             // m/s^2
    kImuGyroYaw = 3,             // rad/s
    kEncoderLeftSpeed = 4,       // m/s
    kEncoderRightSpeed = 5,      // m/s
    kRangeOffsetM = 6,           // m (added to each range detection)
    kRangeBearingOffsetRad = 7,  // rad (added to each range bearing)
};

struct SensorSharedDisturbanceConfig
{
    bool enabled = false;
    DurationNs period_ns = 10'000'000;
    /// 8x8 symmetric PSD covariance ordered by SensorDisturbanceChannel.
    std::vector<std::vector<double>> covariance;
};

/// Experimental PHYSICAL atmospheric propagation attenuation for range sensors.
/// Each detected ray's return probability is exp(-extinction_per_m * path_m).
/// Virtual scene fog zones (`EntityKind::kFogZone`) are visual/competition
/// semantics and intentionally do NOT feed this physical model.
struct AtmosphericFogConfig
{
    bool enabled = false;
    double extinction_per_m = 0.0;
};

/// Backwards-compatible type alias; `atmospheric_fog` is the canonical field.
using RangeFogConfig = AtmosphericFogConfig;

struct SensorSuiteConfig
{
    ImuSensorConfig imu{};
    EncoderSensorConfig encoder{};
    std::vector<RangeSensorConfig> range_sensors;
    AtmosphericFogConfig atmospheric_fog{};
    /// Optional shared-source correlated device disturbance across sensors.
    SensorSharedDisturbanceConfig shared_disturbance{};
    /// When > 0, cached samples older than this relative to the update time are
    /// marked invalid instead of being offered as current measurements.
    DurationNs max_sample_age_ns = 0;
};

struct SensorSuiteOutput
{
    std::optional<ImuSample> imu;
    std::optional<EncoderSample> encoder;
    std::vector<RangeSensorSample> range_sensors;
    /// True when a new sample for that device group was produced by this update.
    bool imu_fresh = false;
    bool encoder_fresh = false;
    bool range_fresh = false;
};

/// Experimental sensor simulation suite. Derives ideal measurements from the
/// authoritative pose trajectory/snapshot (no ground truth labels are exposed)
/// and applies configured white/Gaussian noise, fixed/OU bias, encoder
/// quantization and range sensing over `sensor_visible` entities using the
/// shared entity geometry query service.
///
/// Latest valid samples are cached per device; update() always returns the
/// latest cached sample (with its original sample/delivery timestamps) so
/// physical steps between sensor sampling instants do not clear device state.
class SensorSuite
{
   public:
    SensorSuite(SensorSuiteConfig config, SceneDefinition const& scene, RngRegistry& rng);

    void reset(TimeNs start_ns = 0, std::optional<Pose2D> initial_pose = std::nullopt);

    /// Advances internal physics-step integration, produces any samples due at
    /// the snapshot simulation time and returns the latest cached samples.
    auto update(WorldSnapshot const& snapshot) -> SensorSuiteOutput;

    auto config() const noexcept -> SensorSuiteConfig const&;

   private:
    struct RangeRuntimeState
    {
        RangeSensorConfig config;
        TimeNs next_sample_ns = 0;
        RandomStream* stream = nullptr;
        std::optional<RangeSensorSample> cached;
        std::optional<BurstFaultModel> fault;
    };

    auto sample_gaussian(RandomStream* stream, double sigma) -> double;

    SensorSuiteConfig config_;
    SceneDefinition const* scene_ = nullptr;
    RngRegistry* rng_ = nullptr;
    RandomStream* imu_accel_stream_ = nullptr;
    RandomStream* imu_gyro_stream_ = nullptr;
    RandomStream* encoder_stream_ = nullptr;
    std::optional<OuProcess> gyro_ou_;
    bool use_gyro_ou_ = false;
    std::optional<BurstFaultModel> imu_fault_;
    std::optional<BurstFaultModel> encoder_fault_;
    std::vector<RangeRuntimeState> range_states_;
    std::unique_ptr<CorrelatedGaussianSource> shared_disturbance_source_;
    std::vector<double> shared_disturbance_values_;
    TimeNs next_shared_disturbance_ns_ = 0;
    DurationNs shared_disturbance_period_ns_ = 0;

    TimeNs reset_time_ns_ = 0;
    TimeNs next_imu_ns_ = 0;
    TimeNs next_encoder_ns_ = 0;
    std::optional<Pose2D> previous_pose_;
    TimeNs previous_time_ns_ = 0;
    double previous_speed_mps_ = 0.0;
    double last_dt_s_ = 0.0;
    TimeNs last_imu_time_ns_ = 0;
    bool has_imu_sample_ = false;
    TimeNs last_encoder_time_ns_ = 0;
    bool has_encoder_sample_ = false;
    double left_distance_total_m_ = 0.0;
    double right_distance_total_m_ = 0.0;
    double last_sampled_left_distance_m_ = 0.0;
    double last_sampled_right_distance_m_ = 0.0;
    std::int64_t left_ticks_ = 0;
    std::int64_t right_ticks_ = 0;
    std::optional<ImuSample> cached_imu_;
    std::optional<EncoderSample> cached_encoder_;
};

}  // namespace fogrescue::core
