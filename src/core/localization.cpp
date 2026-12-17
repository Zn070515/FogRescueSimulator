#include "fogrescue/core/localization.hpp"

#include <cmath>
#include <limits>
#include <stdexcept>
#include <utility>

namespace fogrescue::core {
namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr std::size_t kMaxHistoryEntries = 65536U;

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

void validate_config(LocalizationConfig const& config)
{
    if (config.period_ns <= 0) {
        throw std::invalid_argument("localization period must be positive");
    }
    if (config.latency_ns < 0) {
        throw std::invalid_argument("localization latency must be non-negative");
    }
    if (!finite(config.position_noise_sigma_m) || config.position_noise_sigma_m < 0.0 ||
        !finite(config.yaw_noise_sigma_rad) || config.yaw_noise_sigma_rad < 0.0) {
        throw std::invalid_argument("localization noise sigmas must be finite and non-negative");
    }
    if (!finite(config.position_bias_x_m) || !finite(config.position_bias_y_m) ||
        !finite(config.yaw_bias_rad)) {
        throw std::invalid_argument("localization biases must be finite");
    }
    if (!finite(config.position_drift_ou_sigma_m) || config.position_drift_ou_sigma_m < 0.0 ||
        !finite(config.yaw_drift_ou_sigma_rad) || config.yaw_drift_ou_sigma_rad < 0.0) {
        throw std::invalid_argument("localization drift sigmas must be finite and non-negative");
    }
    if (!finite(config.drift_ou_tau_s) || config.drift_ou_tau_s <= 0.0) {
        throw std::invalid_argument("localization drift OU tau must be finite and positive");
    }
    if (!finite(config.dropout_probability) || config.dropout_probability < 0.0 ||
        config.dropout_probability > 1.0) {
        throw std::invalid_argument("localization dropout probability must be in [0, 1]");
    }
    if (!finite(config.position_random_walk_q_m_per_sqrt_s) ||
        config.position_random_walk_q_m_per_sqrt_s < 0.0 ||
        !finite(config.yaw_random_walk_q_rad_per_sqrt_s) ||
        config.yaw_random_walk_q_rad_per_sqrt_s < 0.0) {
        throw std::invalid_argument("localization random walk q must be finite and non-negative");
    }
    const auto& periodic = config.periodic_error;
    if (!finite(periodic.x_amplitude_m) || periodic.x_amplitude_m < 0.0 ||
        !finite(periodic.y_amplitude_m) || periodic.y_amplitude_m < 0.0 ||
        !finite(periodic.yaw_amplitude_rad) || periodic.yaw_amplitude_rad < 0.0 ||
        !finite(periodic.period_s) || periodic.period_s <= 0.0 || !finite(periodic.phase_rad)) {
        throw std::invalid_argument("localization periodic error configuration is invalid");
    }
    if (!finite(config.burst_fault.enter_probability) ||
        config.burst_fault.enter_probability < 0.0 || config.burst_fault.enter_probability > 1.0 ||
        config.burst_fault.fault_duration_ns < 0 || config.burst_fault.recovery_delay_ns < 0) {
        throw std::invalid_argument("localization burst fault configuration is invalid");
    }
}

}  // namespace

LocalizationPipeline::LocalizationPipeline(LocalizationConfig config, RngRegistry& rng)
    : config_(config)
{
    validate_config(config_);
    noise_x_stream_ = &rng.random_stream("localization_noise_x");
    noise_y_stream_ = &rng.random_stream("localization_noise_y");
    noise_yaw_stream_ = &rng.random_stream("localization_noise_yaw");
    dropout_stream_ = &rng.random_stream("localization_dropout");
    OuNoiseConfig ou_position;
    ou_position.sigma = config_.position_drift_ou_sigma_m;
    ou_position.tau_s = config_.drift_ou_tau_s;
    OuNoiseConfig ou_yaw;
    ou_yaw.sigma = config_.yaw_drift_ou_sigma_rad;
    ou_yaw.tau_s = config_.drift_ou_tau_s;
    drift_x_.emplace(ou_position, rng.random_stream("localization_drift_x"));
    drift_y_.emplace(ou_position, rng.random_stream("localization_drift_y"));
    drift_yaw_.emplace(ou_yaw, rng.random_stream("localization_drift_yaw"));
    if (config_.position_random_walk_q_m_per_sqrt_s > 0.0) {
        RandomWalkConfig rw_config;
        rw_config.q = config_.position_random_walk_q_m_per_sqrt_s;
        rw_x_.emplace(rw_config, rng.random_stream("localization_rw_x"));
        rw_y_.emplace(rw_config, rng.random_stream("localization_rw_y"));
    }
    if (config_.yaw_random_walk_q_rad_per_sqrt_s > 0.0) {
        RandomWalkConfig rw_config;
        rw_config.q = config_.yaw_random_walk_q_rad_per_sqrt_s;
        rw_yaw_.emplace(rw_config, rng.random_stream("localization_rw_yaw"));
    }
    const auto& periodic = config_.periodic_error;
    const double frequency_hz = 1.0 / periodic.period_s;
    if (periodic.x_amplitude_m > 0.0) {
        periodic_x_.emplace(
            PeriodicTermConfig{periodic.x_amplitude_m, frequency_hz, periodic.phase_rad});
    }
    if (periodic.y_amplitude_m > 0.0) {
        periodic_y_.emplace(
            PeriodicTermConfig{periodic.y_amplitude_m, frequency_hz, periodic.phase_rad});
    }
    if (periodic.yaw_amplitude_rad > 0.0) {
        periodic_yaw_.emplace(
            PeriodicTermConfig{periodic.yaw_amplitude_rad, frequency_hz, periodic.phase_rad});
    }
    if (config_.burst_fault.enter_probability > 0.0) {
        burst_fault_.emplace(config_.burst_fault, rng.random_stream("localization_fault"));
    }
    reset(0, Pose2D{});
}

void LocalizationPipeline::reset(TimeNs start_ns, Pose2D const& initial_pose)
{
    history_.clear();
    history_.push_back(HistoryEntry{start_ns, initial_pose});
    next_sample_ns_ = start_ns;
    reset_time_ns_ = start_ns;
    last_sample_time_ns_ = start_ns;
    has_last_sample_ = false;
    if (drift_x_.has_value()) {
        drift_x_->reset(0.0);
    }
    if (drift_y_.has_value()) {
        drift_y_->reset(0.0);
    }
    if (drift_yaw_.has_value()) {
        drift_yaw_->reset(0.0);
    }
    if (rw_x_.has_value()) {
        rw_x_->reset(0.0);
    }
    if (rw_y_.has_value()) {
        rw_y_->reset(0.0);
    }
    if (rw_yaw_.has_value()) {
        rw_yaw_->reset(0.0);
    }
    if (burst_fault_.has_value()) {
        burst_fault_->reset(start_ns);
    }
}

void LocalizationPipeline::observe(TimeNs time_ns, Pose2D const& pose)
{
    if (!history_.empty() && time_ns <= history_.back().time_ns) {
        if (time_ns == history_.back().time_ns) {
            history_.back().pose = pose;
        }
        return;
    }
    history_.push_back(HistoryEntry{time_ns, pose});
    while (history_.size() > kMaxHistoryEntries) {
        history_.pop_front();
    }
}

auto LocalizationPipeline::sample_pose_at(TimeNs target_ns) const -> std::pair<Pose2D, TimeNs>
{
    if (history_.empty()) {
        return {Pose2D{}, target_ns};
    }
    if (target_ns <= history_.front().time_ns) {
        return {history_.front().pose, history_.front().time_ns};
    }
    if (target_ns >= history_.back().time_ns) {
        return {history_.back().pose, history_.back().time_ns};
    }
    auto upper = history_.begin();
    while (upper != history_.end() && upper->time_ns < target_ns) {
        ++upper;
    }
    if (upper == history_.end()) {
        return {history_.back().pose, history_.back().time_ns};
    }
    if (upper == history_.begin()) {
        return {upper->pose, upper->time_ns};
    }
    const auto lower = upper - 1;
    const double span_ns = static_cast<double>(upper->time_ns - lower->time_ns);
    const double elapsed_ns = static_cast<double>(target_ns - lower->time_ns);
    const double fraction = span_ns > 0.0 ? elapsed_ns / span_ns : 0.0;
    Pose2D pose;
    pose.x_m = lower->pose.x_m + (upper->pose.x_m - lower->pose.x_m) * fraction;
    pose.y_m = lower->pose.y_m + (upper->pose.y_m - lower->pose.y_m) * fraction;
    pose.yaw_rad =
        normalize_angle(lower->pose.yaw_rad +
                        angle_difference(upper->pose.yaw_rad, lower->pose.yaw_rad) * fraction);
    return {pose, target_ns};
}

auto LocalizationPipeline::sample_gaussian(RandomStream* stream, double sigma) -> double
{
    if (!(sigma > 0.0) || stream == nullptr) {
        return 0.0;
    }
    return stream->next_standard_normal() * sigma;
}

auto LocalizationPipeline::update(TimeNs now_ns) -> std::optional<LocalizationSample>
{
    if (!config_.enabled || now_ns < next_sample_ns_) {
        return std::nullopt;
    }
    advance_periodic_schedule(next_sample_ns_, config_.period_ns, now_ns);
    const TimeNs target_ns = now_ns >= config_.latency_ns ? now_ns - config_.latency_ns
                                                          : std::numeric_limits<TimeNs>::min();
    const auto [truth_pose, source_time_ns] = sample_pose_at(target_ns);
    const DurationNs drift_dt_ns = has_last_sample_ ? now_ns - last_sample_time_ns_ : 0;
    last_sample_time_ns_ = now_ns;
    has_last_sample_ = true;
    const double drift_x = drift_x_.has_value() ? drift_x_->sample(drift_dt_ns) : 0.0;
    const double drift_y = drift_y_.has_value() ? drift_y_->sample(drift_dt_ns) : 0.0;
    const double drift_yaw = drift_yaw_.has_value() ? drift_yaw_->sample(drift_dt_ns) : 0.0;
    const double walk_x = rw_x_.has_value() ? rw_x_->sample(drift_dt_ns) : 0.0;
    const double walk_y = rw_y_.has_value() ? rw_y_->sample(drift_dt_ns) : 0.0;
    const double walk_yaw = rw_yaw_.has_value() ? rw_yaw_->sample(drift_dt_ns) : 0.0;
    const TimeNs elapsed_ns = now_ns >= reset_time_ns_ ? now_ns - reset_time_ns_ : 0;
    const double periodic_x = periodic_x_.has_value() ? periodic_x_->value_at(elapsed_ns) : 0.0;
    const double periodic_y = periodic_y_.has_value() ? periodic_y_->value_at(elapsed_ns) : 0.0;
    const double periodic_yaw =
        periodic_yaw_.has_value() ? periodic_yaw_->value_at(elapsed_ns) : 0.0;

    LocalizationSample sample;
    sample.sample_time_ns = now_ns;
    sample.source_time_ns = source_time_ns;
    const bool burst_lost = burst_fault_.has_value() && burst_fault_->on_sample(now_ns);
    if (burst_lost || (config_.dropout_probability > 0.0 && dropout_stream_ != nullptr &&
                       dropout_stream_->next_uniform01() < config_.dropout_probability)) {
        sample.valid = false;
        return sample;
    }
    sample.valid = true;
    sample.x_m = truth_pose.x_m + config_.position_bias_x_m + drift_x + walk_x + periodic_x +
                 sample_gaussian(noise_x_stream_, config_.position_noise_sigma_m);
    sample.y_m = truth_pose.y_m + config_.position_bias_y_m + drift_y + walk_y + periodic_y +
                 sample_gaussian(noise_y_stream_, config_.position_noise_sigma_m);
    sample.yaw_rad = normalize_angle(
        truth_pose.yaw_rad + config_.yaw_bias_rad + drift_yaw + walk_yaw + periodic_yaw +
        sample_gaussian(noise_yaw_stream_, config_.yaw_noise_sigma_rad));
    return sample;
}

auto LocalizationPipeline::config() const noexcept -> LocalizationConfig const&
{
    return config_;
}

}  // namespace fogrescue::core
