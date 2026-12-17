#include "fogrescue/core/localization_fusion.hpp"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace fogrescue::core {
namespace {

constexpr double kPi = 3.14159265358979323846;

auto finite(double value) noexcept -> bool
{
    return std::isfinite(value);
}

auto normalize_angle(double angle) noexcept -> double
{
    double wrapped = std::fmod(angle + kPi, 2.0 * kPi);
    if (wrapped < 0.0) {
        wrapped += 2.0 * kPi;
    }
    return wrapped - kPi;
}

auto angle_difference(double target, double reference) noexcept -> double
{
    return normalize_angle(target - reference);
}

}  // namespace

LocalizationFusion::LocalizationFusion(LocalizationFusionConfig config) : config_(config)
{
    if (!finite(config_.position_gain) || !(config_.position_gain > 0.0) ||
        config_.position_gain > 1.0) {
        throw std::invalid_argument("localization fusion position_gain must be in (0, 1]");
    }
    if (!finite(config_.yaw_gain) || !(config_.yaw_gain > 0.0) || config_.yaw_gain > 1.0) {
        throw std::invalid_argument("localization fusion yaw_gain must be in (0, 1]");
    }
    if (config_.max_extrapolation_ns < 0) {
        throw std::invalid_argument("localization fusion max_extrapolation_ns must be >= 0");
    }
    if (config_.history_capacity == 0U) {
        throw std::invalid_argument("localization fusion history_capacity must be positive");
    }
    reset(0);
}

void LocalizationFusion::reset(TimeNs start_ns, std::optional<Pose2D> initial_pose)
{
    initialized_ = false;
    pose_ = Pose2D{};
    last_update_ns_ = start_ns;
    last_valid_localization_ns_ = start_ns;
    history_.clear();
    latest_ = FusedLocalizationSample{};
    latest_.time_ns = start_ns;
    if (config_.enabled && initial_pose.has_value() && finite(initial_pose->x_m) &&
        finite(initial_pose->y_m) && finite(initial_pose->yaw_rad)) {
        initialized_ = true;
        pose_ = *initial_pose;
        pose_.yaw_rad = normalize_angle(pose_.yaw_rad);
        last_valid_localization_ns_ = start_ns;
        push_history(start_ns, pose_);
        latest_.valid = true;
        latest_.x_m = pose_.x_m;
        latest_.y_m = pose_.y_m;
        latest_.yaw_rad = pose_.yaw_rad;
    }
}

auto LocalizationFusion::config() const noexcept -> LocalizationFusionConfig const&
{
    return config_;
}

auto LocalizationFusion::latest() const noexcept -> FusedLocalizationSample const&
{
    return latest_;
}

void LocalizationFusion::push_history(TimeNs time_ns, Pose2D const& pose)
{
    if (history_.empty() || time_ns > history_.back().time_ns) {
        history_.push_back(HistoryEntry{time_ns, pose});
    } else {
        history_.back() = HistoryEntry{time_ns, pose};
    }
    while (history_.size() > config_.history_capacity) {
        history_.erase(history_.begin());
    }
}

auto LocalizationFusion::history_pose_at(TimeNs time_ns) const -> Pose2D
{
    if (history_.empty()) {
        return pose_;
    }
    if (time_ns <= history_.front().time_ns) {
        return history_.front().pose;
    }
    if (time_ns >= history_.back().time_ns) {
        return history_.back().pose;
    }
    const auto upper = std::lower_bound(
        history_.begin(), history_.end(), time_ns,
        [](HistoryEntry const& entry, TimeNs target) { return entry.time_ns < target; });
    if (upper == history_.end()) {
        return history_.back().pose;
    }
    if (upper->time_ns == time_ns || upper == history_.begin()) {
        return upper->pose;
    }
    const auto lower = upper - 1;
    const double span_ns = static_cast<double>(upper->time_ns - lower->time_ns);
    const double elapsed_ns = static_cast<double>(time_ns - lower->time_ns);
    const double fraction = span_ns > 0.0 ? std::clamp(elapsed_ns / span_ns, 0.0, 1.0) : 0.0;
    Pose2D result;
    result.x_m = lower->pose.x_m + (upper->pose.x_m - lower->pose.x_m) * fraction;
    result.y_m = lower->pose.y_m + (upper->pose.y_m - lower->pose.y_m) * fraction;
    result.yaw_rad =
        normalize_angle(lower->pose.yaw_rad +
                        angle_difference(upper->pose.yaw_rad, lower->pose.yaw_rad) * fraction);
    return result;
}

auto LocalizationFusion::update(TimeNs now_ns,
                                std::optional<LocalizationSample> const& localization,
                                std::optional<EncoderSample> const& encoder,
                                std::optional<ImuSample> const& imu) -> FusedLocalizationSample
{
    if (now_ns < last_update_ns_) {
        throw std::invalid_argument("localization fusion update time must be monotonic");
    }
    if (!config_.enabled) {
        // Disabled estimator is an explicit no-op: never seeds, dead-reckons or
        // applies localization; it only reports an invalid sample at now_ns.
        last_update_ns_ = now_ns;
        FusedLocalizationSample sample;
        sample.time_ns = now_ns;
        latest_ = sample;
        return sample;
    }
    const DurationNs dt_ns = now_ns - last_update_ns_;
    const double dt_s = static_cast<double>(dt_ns) / static_cast<double>(kNsPerSecond);

    double speed_mps = 0.0;
    double yaw_rate_radps = 0.0;
    if (encoder.has_value() && encoder->valid && finite(encoder->left_speed_mps) &&
        finite(encoder->right_speed_mps)) {
        speed_mps = 0.5 * (encoder->left_speed_mps + encoder->right_speed_mps);
    }
    if (imu.has_value() && imu->valid && finite(imu->gyro_yaw_radps)) {
        yaw_rate_radps = imu->gyro_yaw_radps;
    }

    if (initialized_ && dt_s > 0.0) {
        if (std::fabs(yaw_rate_radps) > 1e-12) {
            const double mid_yaw = pose_.yaw_rad + 0.5 * yaw_rate_radps * dt_s;
            pose_.x_m += speed_mps * dt_s * std::cos(mid_yaw);
            pose_.y_m += speed_mps * dt_s * std::sin(mid_yaw);
            pose_.yaw_rad = normalize_angle(pose_.yaw_rad + yaw_rate_radps * dt_s);
        } else {
            pose_.x_m += speed_mps * dt_s * std::cos(pose_.yaw_rad);
            pose_.y_m += speed_mps * dt_s * std::sin(pose_.yaw_rad);
        }
        push_history(now_ns, pose_);
    }

    bool localization_applied = false;
    double correction_x = 0.0;
    double correction_y = 0.0;
    double correction_yaw = 0.0;
    if (localization.has_value() && localization->valid) {
        if (initialized_) {
            const TimeNs source_time = std::min(localization->source_time_ns, now_ns);
            const Pose2D reference = history_pose_at(source_time);
            const double innovation_x = localization->x_m - reference.x_m;
            const double innovation_y = localization->y_m - reference.y_m;
            const double innovation_yaw =
                angle_difference(localization->yaw_rad, reference.yaw_rad);
            if (finite(innovation_x) && finite(innovation_y) && finite(innovation_yaw)) {
                correction_x = config_.position_gain * innovation_x;
                correction_y = config_.position_gain * innovation_y;
                correction_yaw = config_.yaw_gain * innovation_yaw;
                pose_.x_m += correction_x;
                pose_.y_m += correction_y;
                pose_.yaw_rad = normalize_angle(pose_.yaw_rad + correction_yaw);
                if (!history_.empty()) {
                    history_.back().pose = pose_;
                }
                localization_applied = true;
                last_valid_localization_ns_ = now_ns;
            }
        } else {
            pose_.x_m = localization->x_m;
            pose_.y_m = localization->y_m;
            pose_.yaw_rad = normalize_angle(localization->yaw_rad);
            initialized_ = true;
            last_valid_localization_ns_ = now_ns;
            push_history(now_ns, pose_);
            localization_applied = true;
        }
    }

    last_update_ns_ = now_ns;
    FusedLocalizationSample sample;
    sample.time_ns = now_ns;
    sample.valid =
        initialized_ && (config_.max_extrapolation_ns == 0 ||
                         now_ns - last_valid_localization_ns_ <= config_.max_extrapolation_ns);
    sample.x_m = pose_.x_m;
    sample.y_m = pose_.y_m;
    sample.yaw_rad = pose_.yaw_rad;
    sample.dead_reckoning_only = initialized_ && !localization_applied;
    sample.localization_applied = localization_applied;
    sample.correction_x_m = correction_x;
    sample.correction_y_m = correction_y;
    sample.correction_yaw_rad = correction_yaw;
    sample.speed_mps = speed_mps;
    sample.yaw_rate_radps = yaw_rate_radps;
    latest_ = sample;
    return sample;
}

}  // namespace fogrescue::core
