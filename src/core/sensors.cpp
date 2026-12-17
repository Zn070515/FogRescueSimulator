#include "fogrescue/core/sensors.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <utility>

#include "fogrescue/core/geometry.hpp"

namespace fogrescue::core {
namespace {

constexpr double kPi = 3.14159265358979323846;

auto finite(double value) noexcept -> bool
{
    return std::isfinite(value);
}

void advance_periodic_schedule(TimeNs& next_ns, DurationNs period_ns, TimeNs now_ns) noexcept
{
    while (next_ns <= now_ns) {
        if (next_ns > std::numeric_limits<TimeNs>::max() - period_ns) {
            next_ns = std::numeric_limits<TimeNs>::max();
            return;
        }
        next_ns += period_ns;
    }
}

auto angle_difference(double target, double reference) noexcept -> double
{
    double diff = std::fmod(target - reference + kPi, 2.0 * kPi);
    if (diff < 0.0) {
        diff += 2.0 * kPi;
    }
    return diff - kPi;
}

void validate_burst_fault(BurstFaultConfig const& fault, char const* device)
{
    if (!finite(fault.enter_probability) || fault.enter_probability < 0.0 ||
        fault.enter_probability > 1.0) {
        throw std::invalid_argument(std::string("invalid ") + device +
                                    " burst fault enter_probability (must be in [0, 1])");
    }
    if (fault.fault_duration_ns < 0 || fault.recovery_delay_ns < 0) {
        throw std::invalid_argument(std::string("invalid ") + device +
                                    " burst fault durations (must be non-negative)");
    }
}

auto burst_fault_active(BurstFaultConfig const& fault) noexcept -> bool
{
    return fault.enter_probability > 0.0;
}

void validate_shared_disturbance(SensorSharedDisturbanceConfig const& disturbance)
{
    if (!disturbance.enabled) {
        return;
    }
    if (disturbance.period_ns <= 0) {
        throw std::invalid_argument("shared sensor disturbance period must be positive");
    }
    if (disturbance.covariance.size() != kSensorSharedDisturbanceChannelCount) {
        throw std::invalid_argument(
            "shared sensor disturbance covariance must be 8x8 ordered by "
            "SensorDisturbanceChannel");
    }
    for (auto const& row : disturbance.covariance) {
        if (row.size() != kSensorSharedDisturbanceChannelCount) {
            throw std::invalid_argument(
                "shared sensor disturbance covariance must be 8x8 ordered by "
                "SensorDisturbanceChannel");
        }
    }
}

void validate_config(SensorSuiteConfig const& config)
{
    validate_shared_disturbance(config.shared_disturbance);
    validate_burst_fault(config.imu.burst_fault, "IMU");
    validate_burst_fault(config.encoder.burst_fault, "encoder");
    if (!finite(config.imu.accel_noise_sigma_mps2) || config.imu.accel_noise_sigma_mps2 < 0.0 ||
        !finite(config.imu.gyro_noise_sigma_radps) || config.imu.gyro_noise_sigma_radps < 0.0 ||
        !finite(config.imu.gyro_bias_radps) || !finite(config.imu.gyro_bias_ou_sigma_radps) ||
        config.imu.gyro_bias_ou_sigma_radps < 0.0 || !finite(config.imu.gyro_bias_ou_tau_s) ||
        config.imu.gyro_bias_ou_tau_s <= 0.0 || !finite(config.imu.gravity_mps2) ||
        !finite(config.imu.accel_scale_error) || config.imu.accel_scale_error <= -1.0 ||
        !finite(config.imu.gyro_scale_error) || config.imu.gyro_scale_error <= -1.0 ||
        !finite(config.imu.accel_bias_forward_mps2) || !finite(config.imu.accel_bias_left_mps2) ||
        !finite(config.imu.accel_bias_up_mps2)) {
        throw std::invalid_argument("invalid IMU sensor configuration");
    }
    if (config.imu.period_ns <= 0 || config.encoder.period_ns <= 0) {
        throw std::invalid_argument("sensor sample periods must be positive");
    }
    if (config.max_sample_age_ns < 0) {
        throw std::invalid_argument("sensor max_sample_age_ns must be non-negative");
    }
    if (!finite(config.atmospheric_fog.extinction_per_m) ||
        config.atmospheric_fog.extinction_per_m < 0.0) {
        throw std::invalid_argument("invalid atmospheric fog extinction configuration");
    }
    if (!finite(config.encoder.ticks_per_meter) || config.encoder.ticks_per_meter <= 0.0 ||
        !finite(config.encoder.track_width_m) || config.encoder.track_width_m < 0.0 ||
        !finite(config.encoder.speed_noise_sigma_mps) ||
        config.encoder.speed_noise_sigma_mps < 0.0) {
        throw std::invalid_argument("invalid encoder sensor configuration");
    }
    for (auto const& range : config.range_sensors) {
        validate_burst_fault(range.burst_fault, "range sensor");
        if (range.id.empty() || range.period_ns <= 0 || range.beam_count <= 0 ||
            !finite(range.mount_forward_m) || !finite(range.mount_left_m) ||
            !finite(range.mount_height_m) || !finite(range.beam_angle_rad) ||
            !finite(range.fov_rad) || !finite(range.max_range_m) || range.max_range_m <= 0.0 ||
            !finite(range.range_noise_sigma_m) || range.range_noise_sigma_m < 0.0 ||
            !finite(range.bearing_noise_sigma_rad) || range.bearing_noise_sigma_rad < 0.0 ||
            !finite(range.dropout_probability) || range.dropout_probability < 0.0 ||
            range.dropout_probability > 1.0) {
            throw std::invalid_argument("invalid range sensor configuration");
        }
    }
}

struct EntityWorldPose
{
    Vec3 position_m{};
    double yaw_rad = 0.0;
    bool active = true;
};

auto entity_world_pose(WorldSnapshot const& snapshot, EntityDefinition const& entity)
    -> EntityWorldPose
{
    EntityWorldPose pose;
    pose.position_m = entity.placement.position_m;
    pose.yaw_rad = entity.placement.yaw_rad;
    for (auto const& state : snapshot->physical.entity_states) {
        if (state.entity_id == entity.id) {
            pose.position_m = state.position_m;
            pose.yaw_rad = state.yaw_rad;
            pose.active = state.active;
            return pose;
        }
    }
    for (auto const& state : snapshot->virtual_world.entity_states) {
        if (state.entity_id == entity.id) {
            pose.position_m = state.position_m;
            pose.yaw_rad = state.yaw_rad;
            pose.active = state.active;
            return pose;
        }
    }
    return pose;
}

}  // namespace

SensorSuite::SensorSuite(SensorSuiteConfig config, SceneDefinition const& scene, RngRegistry& rng)
    : config_(std::move(config)), scene_(&scene), rng_(&rng)
{
    validate_config(config_);
    for (const auto& entity : scene.entities) {
        if (!finite(entity.range_reflectivity) || entity.range_reflectivity < 0.0 ||
            entity.range_reflectivity > 1.0) {
            throw std::invalid_argument("scene entity range_reflectivity must be in [0, 1]");
        }
    }
    imu_accel_stream_ = &rng_->random_stream("sensor_imu_accel");
    imu_gyro_stream_ = &rng_->random_stream("sensor_imu_gyro");
    encoder_stream_ = &rng_->random_stream("sensor_encoder");
    if (config_.imu.enabled && config_.imu.gyro_bias_ou_sigma_radps > 0.0) {
        OuNoiseConfig ou_config;
        ou_config.sigma = config_.imu.gyro_bias_ou_sigma_radps;
        ou_config.tau_s = config_.imu.gyro_bias_ou_tau_s;
        gyro_ou_.emplace(ou_config, rng_->random_stream("sensor_imu_gyro_ou"));
        use_gyro_ou_ = true;
    }
    if (config_.imu.enabled && burst_fault_active(config_.imu.burst_fault)) {
        imu_fault_.emplace(config_.imu.burst_fault, rng_->random_stream("sensor_imu_fault"));
    }
    if (config_.encoder.enabled && burst_fault_active(config_.encoder.burst_fault)) {
        encoder_fault_.emplace(config_.encoder.burst_fault,
                               rng_->random_stream("sensor_encoder_fault"));
    }
    for (auto const& range : config_.range_sensors) {
        RangeRuntimeState state;
        state.config = range;
        state.stream = &rng_->random_stream("sensor_range_" + range.id);
        if (range.enabled && burst_fault_active(range.burst_fault)) {
            state.fault.emplace(range.burst_fault,
                                rng_->random_stream("sensor_range_fault_" + range.id));
        }
        range_states_.push_back(std::move(state));
    }
    if (config_.shared_disturbance.enabled) {
        shared_disturbance_source_ = std::make_unique<CorrelatedGaussianSource>(
            config_.shared_disturbance.covariance,
            rng_->random_stream("sensor_shared_disturbance"));
        shared_disturbance_values_.assign(kSensorSharedDisturbanceChannelCount, 0.0);
        shared_disturbance_period_ns_ = config_.shared_disturbance.period_ns;
    }
    reset(0);
}

void SensorSuite::reset(TimeNs start_ns, std::optional<Pose2D> initial_pose)
{
    reset_time_ns_ = start_ns;
    next_imu_ns_ = start_ns;
    next_encoder_ns_ = start_ns;
    if (imu_fault_.has_value()) {
        imu_fault_->reset(start_ns);
    }
    if (encoder_fault_.has_value()) {
        encoder_fault_->reset(start_ns);
    }
    for (auto& state : range_states_) {
        state.next_sample_ns = start_ns;
        state.cached.reset();
        if (state.fault.has_value()) {
            state.fault->reset(start_ns);
        }
    }
    if (shared_disturbance_source_ != nullptr) {
        std::fill(shared_disturbance_values_.begin(), shared_disturbance_values_.end(), 0.0);
    }
    next_shared_disturbance_ns_ = start_ns;
    previous_pose_ = initial_pose;
    previous_time_ns_ = start_ns;
    previous_speed_mps_ = 0.0;
    last_dt_s_ = 0.0;
    has_imu_sample_ = false;
    last_imu_time_ns_ = start_ns;
    has_encoder_sample_ = false;
    last_encoder_time_ns_ = start_ns;
    left_distance_total_m_ = 0.0;
    right_distance_total_m_ = 0.0;
    last_sampled_left_distance_m_ = 0.0;
    last_sampled_right_distance_m_ = 0.0;
    left_ticks_ = 0;
    right_ticks_ = 0;
    cached_imu_.reset();
    cached_encoder_.reset();
    if (gyro_ou_.has_value()) {
        gyro_ou_->reset(0.0);
    }
}

auto SensorSuite::sample_gaussian(RandomStream* stream, double sigma) -> double
{
    if (!(sigma > 0.0) || stream == nullptr) {
        return 0.0;
    }
    return stream->next_standard_normal() * sigma;
}

auto SensorSuite::update(WorldSnapshot const& snapshot) -> SensorSuiteOutput
{
    SensorSuiteOutput output;
    if (!snapshot || snapshot->scene == nullptr) {
        return output;
    }
    const TimeNs now = snapshot->simulation_time_ns;
    const Pose2D pose = snapshot->physical.vehicle_pose;

    // Shared-source correlated device disturbance: sampled on a fixed period
    // grid independent of the physics step and held between periods.
    if (shared_disturbance_source_ != nullptr &&
        next_shared_disturbance_ns_ != std::numeric_limits<TimeNs>::max()) {
        while (next_shared_disturbance_ns_ <= now) {
            shared_disturbance_values_ = shared_disturbance_source_->sample();
            if (next_shared_disturbance_ns_ >
                std::numeric_limits<TimeNs>::max() - shared_disturbance_period_ns_) {
                next_shared_disturbance_ns_ = std::numeric_limits<TimeNs>::max();
                break;
            }
            next_shared_disturbance_ns_ += shared_disturbance_period_ns_;
        }
    }
    const auto disturbance = [&](SensorDisturbanceChannel channel) noexcept -> double {
        const auto index = static_cast<std::size_t>(channel);
        return index < shared_disturbance_values_.size() ? shared_disturbance_values_[index] : 0.0;
    };

    double speed_mps = 0.0;
    double yaw_rate_radps = 0.0;
    if (previous_pose_.has_value() && now > previous_time_ns_) {
        const double dt_s = static_cast<double>(now - previous_time_ns_) / 1.0e9;
        const double mid_yaw =
            previous_pose_->yaw_rad + 0.5 * angle_difference(pose.yaw_rad, previous_pose_->yaw_rad);
        const double dx = pose.x_m - previous_pose_->x_m;
        const double dy = pose.y_m - previous_pose_->y_m;
        const double forward_m = dx * std::cos(mid_yaw) + dy * std::sin(mid_yaw);
        const double delta_yaw = angle_difference(pose.yaw_rad, previous_pose_->yaw_rad);
        speed_mps = forward_m / dt_s;
        yaw_rate_radps = delta_yaw / dt_s;
        last_dt_s_ = dt_s;
        // Integrate actual per-physics-step wheel travel. Encoder sampling
        // frequency affects delivery/quantization cadence, not travelled distance.
        const double half_track_delta = 0.5 * config_.encoder.track_width_m * delta_yaw;
        left_distance_total_m_ += forward_m - half_track_delta;
        right_distance_total_m_ += forward_m + half_track_delta;
    } else {
        last_dt_s_ = 0.0;
    }
    const double accel_forward_mps2 =
        last_dt_s_ > 0.0 ? (speed_mps - previous_speed_mps_) / last_dt_s_ : 0.0;

    if (config_.imu.enabled && now >= next_imu_ns_) {
        advance_periodic_schedule(next_imu_ns_, config_.imu.period_ns, now);
        const TimeNs sample_dt_ns =
            has_imu_sample_ ? now - last_imu_time_ns_ : config_.imu.period_ns;
        last_imu_time_ns_ = now;
        has_imu_sample_ = true;
        const double ou_bias =
            use_gyro_ou_ && gyro_ou_.has_value() ? gyro_ou_->sample(sample_dt_ns) : 0.0;
        const bool lost = imu_fault_.has_value() && imu_fault_->on_sample(now);
        ImuSample sample;
        sample.sample_time_ns = now;
        sample.delivery_time_ns = now;
        sample.valid = !lost;
        const double accel_gain = 1.0 + config_.imu.accel_scale_error;
        const double gyro_gain = 1.0 + config_.imu.gyro_scale_error;
        sample.accel_forward_mps2 =
            accel_forward_mps2 * accel_gain + config_.imu.accel_bias_forward_mps2 +
            disturbance(SensorDisturbanceChannel::kImuAccelForward) +
            sample_gaussian(imu_accel_stream_, config_.imu.accel_noise_sigma_mps2);
        sample.accel_left_mps2 =
            speed_mps * yaw_rate_radps * accel_gain + config_.imu.accel_bias_left_mps2 +
            disturbance(SensorDisturbanceChannel::kImuAccelLeft) +
            sample_gaussian(imu_accel_stream_, config_.imu.accel_noise_sigma_mps2);
        sample.accel_up_mps2 =
            config_.imu.gravity_mps2 * accel_gain + config_.imu.accel_bias_up_mps2 +
            disturbance(SensorDisturbanceChannel::kImuAccelUp) +
            sample_gaussian(imu_accel_stream_, config_.imu.accel_noise_sigma_mps2);
        sample.gyro_yaw_radps =
            yaw_rate_radps * gyro_gain + config_.imu.gyro_bias_radps + ou_bias +
            disturbance(SensorDisturbanceChannel::kImuGyroYaw) +
            sample_gaussian(imu_gyro_stream_, config_.imu.gyro_noise_sigma_radps);
        cached_imu_ = sample;
        output.imu_fresh = true;
    }

    if (config_.encoder.enabled && now >= next_encoder_ns_) {
        advance_periodic_schedule(next_encoder_ns_, config_.encoder.period_ns, now);
        const double dt_s = has_encoder_sample_
                                ? static_cast<double>(now - last_encoder_time_ns_) / 1.0e9
                                : static_cast<double>(now - reset_time_ns_) / 1.0e9;
        last_encoder_time_ns_ = now;
        has_encoder_sample_ = true;
        left_ticks_ = static_cast<std::int64_t>(
            std::llround(left_distance_total_m_ * config_.encoder.ticks_per_meter));
        right_ticks_ = static_cast<std::int64_t>(
            std::llround(right_distance_total_m_ * config_.encoder.ticks_per_meter));
        const double left_speed_ideal =
            dt_s > 0.0 ? (left_distance_total_m_ - last_sampled_left_distance_m_) / dt_s : 0.0;
        const double right_speed_ideal =
            dt_s > 0.0 ? (right_distance_total_m_ - last_sampled_right_distance_m_) / dt_s : 0.0;
        last_sampled_left_distance_m_ = left_distance_total_m_;
        last_sampled_right_distance_m_ = right_distance_total_m_;
        const bool lost = encoder_fault_.has_value() && encoder_fault_->on_sample(now);
        EncoderSample sample;
        sample.sample_time_ns = now;
        sample.delivery_time_ns = now;
        sample.valid = !lost;
        sample.left_ticks = left_ticks_;
        sample.right_ticks = right_ticks_;
        sample.left_distance_m = static_cast<double>(left_ticks_) / config_.encoder.ticks_per_meter;
        sample.right_distance_m =
            static_cast<double>(right_ticks_) / config_.encoder.ticks_per_meter;
        sample.left_speed_mps =
            left_speed_ideal + disturbance(SensorDisturbanceChannel::kEncoderLeftSpeed) +
            sample_gaussian(encoder_stream_, config_.encoder.speed_noise_sigma_mps);
        sample.right_speed_mps =
            right_speed_ideal + disturbance(SensorDisturbanceChannel::kEncoderRightSpeed) +
            sample_gaussian(encoder_stream_, config_.encoder.speed_noise_sigma_mps);
        cached_encoder_ = sample;
        output.encoder_fresh = true;
    }

    for (auto& state : range_states_) {
        if (!state.config.enabled || now < state.next_sample_ns) {
            continue;
        }
        advance_periodic_schedule(state.next_sample_ns, state.config.period_ns, now);
        RangeSensorSample sample;
        sample.sensor_id = state.config.id;
        sample.kind = state.config.kind;
        sample.sample_time_ns = now;
        sample.delivery_time_ns = now;
        sample.valid = true;
        if (state.fault.has_value() && state.fault->on_sample(now)) {
            sample.valid = false;
            state.cached = std::move(sample);
            output.range_fresh = true;
            continue;
        }

        const double cos_yaw = std::cos(pose.yaw_rad);
        const double sin_yaw = std::sin(pose.yaw_rad);
        const double origin_x =
            pose.x_m + cos_yaw * state.config.mount_forward_m - sin_yaw * state.config.mount_left_m;
        const double origin_y =
            pose.y_m + sin_yaw * state.config.mount_forward_m + cos_yaw * state.config.mount_left_m;
        const double origin_z = state.config.mount_height_m;
        const double center_angle = pose.yaw_rad + state.config.beam_angle_rad;

        const int beam_count = state.config.beam_count;
        for (int beam = 0; beam < beam_count; ++beam) {
            double offset = 0.0;
            if (beam_count > 1) {
                offset = -state.config.fov_rad * 0.5 + state.config.fov_rad *
                                                           static_cast<double>(beam) /
                                                           static_cast<double>(beam_count - 1);
            }
            const double angle = center_angle + offset;
            const double dir_x = std::cos(angle);
            const double dir_y = std::sin(angle);
            double best_range = std::numeric_limits<double>::infinity();
            double best_reflectivity = 0.0;
            for (auto const& entity : scene_->entities) {
                if (!entity.distance_sensor_visible()) {
                    continue;
                }
                const EntityWorldPose entity_pose = entity_world_pose(snapshot, entity);
                if (!entity_pose.active) {
                    continue;
                }
                const auto hit = ray_entity_hit_distance(
                    entity, entity_pose.position_m, entity_pose.yaw_rad, origin_x, origin_y,
                    origin_z, dir_x, dir_y, state.config.max_range_m);
                if (hit.has_value() && *hit < best_range) {
                    best_range = *hit;
                    best_reflectivity = entity.range_reflectivity;
                }
            }
            if (!std::isfinite(best_range)) {
                continue;
            }
            double return_probability = best_reflectivity;
            if (config_.atmospheric_fog.enabled && config_.atmospheric_fog.extinction_per_m > 0.0) {
                return_probability *=
                    std::exp(-config_.atmospheric_fog.extinction_per_m * best_range);
            }
            if (return_probability <= 0.0) {
                continue;
            }
            if (return_probability < 1.0 && state.stream->next_uniform01() >= return_probability) {
                continue;
            }
            if (state.config.dropout_probability > 0.0 &&
                state.stream->next_uniform01() < state.config.dropout_probability) {
                continue;
            }
            RangeDetection detection;
            detection.range_m = best_range + disturbance(SensorDisturbanceChannel::kRangeOffsetM) +
                                sample_gaussian(state.stream, state.config.range_noise_sigma_m);
            detection.bearing_rad =
                offset + disturbance(SensorDisturbanceChannel::kRangeBearingOffsetRad) +
                sample_gaussian(state.stream, state.config.bearing_noise_sigma_rad);
            sample.detections.push_back(detection);
        }
        state.cached = sample;
        output.range_fresh = true;
    }

    const auto stale = [&](TimeNs sample_time_ns) noexcept {
        return config_.max_sample_age_ns > 0 && now - sample_time_ns > config_.max_sample_age_ns;
    };
    if (cached_imu_.has_value()) {
        output.imu = *cached_imu_;
        if (stale(output.imu->sample_time_ns)) {
            output.imu->valid = false;
        }
    }
    if (cached_encoder_.has_value()) {
        output.encoder = *cached_encoder_;
        if (stale(output.encoder->sample_time_ns)) {
            output.encoder->valid = false;
        }
    }
    output.range_sensors.reserve(range_states_.size());
    for (auto const& state : range_states_) {
        if (!state.cached.has_value()) {
            continue;
        }
        RangeSensorSample sample = *state.cached;
        if (stale(sample.sample_time_ns)) {
            sample.valid = false;
        }
        output.range_sensors.push_back(std::move(sample));
    }

    previous_pose_ = pose;
    previous_time_ns_ = now;
    previous_speed_mps_ = speed_mps;
    return output;
}

auto SensorSuite::config() const noexcept -> SensorSuiteConfig const&
{
    return config_;
}

}  // namespace fogrescue::core
