#include "fogrescue/core/random.hpp"

#include <cmath>
#include <stdexcept>
#include <string>

namespace fogrescue::core {
namespace {

constexpr double kInv2Pow53 = 1.0 / 9007199254740992.0;  // 1 / 2^53
constexpr double kPi = 3.14159265358979323846;

auto splitmix64(std::uint64_t x) noexcept -> std::uint64_t
{
    x += 0x9e3779b97f4a7c15ULL;
    x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ULL;
    x = (x ^ (x >> 27)) * 0x94d049bb133111ebULL;
    return x ^ (x >> 31);
}

auto fnv1a_64(std::string_view text) noexcept -> std::uint64_t
{
    std::uint64_t hash = 14695981039346656037ULL;
    for (unsigned char const byte : text) {
        hash ^= static_cast<std::uint64_t>(byte);
        hash *= 1099511628211ULL;
    }
    return hash;
}

}  // namespace

RandomStream::RandomStream(std::uint64_t seed) : seed_(seed), engine_(seed) {}

auto RandomStream::seed() const noexcept -> std::uint64_t
{
    return seed_;
}

auto RandomStream::next_u64() noexcept -> std::uint64_t
{
    return engine_();
}

auto RandomStream::next_uniform01() noexcept -> double
{
    return static_cast<double>(next_u64() >> 11) * kInv2Pow53;
}

auto RandomStream::next_standard_normal() noexcept -> double
{
    if (has_spare_) {
        has_spare_ = false;
        return spare_;
    }
    // u1 is in (0, 1] so log(u1) is always finite.
    const double u1 = 1.0 - next_uniform01();
    const double u2 = next_uniform01();
    const double radius = std::sqrt(-2.0 * std::log(u1));
    const double theta = 2.0 * kPi * u2;
    spare_ = radius * std::sin(theta);
    has_spare_ = true;
    return radius * std::cos(theta);
}

void RandomStream::reset() noexcept
{
    engine_.seed(seed_);
    has_spare_ = false;
    spare_ = 0.0;
}

RngRegistry::RngRegistry(std::uint64_t master_seed, std::uint64_t algorithm_version)
    : master_seed_(master_seed), algorithm_version_(algorithm_version)
{
}

auto RngRegistry::derive_seed(std::string_view name) const noexcept -> std::uint64_t
{
    const std::uint64_t name_hash = fnv1a_64(name);
    const std::uint64_t base = splitmix64(master_seed_ ^ splitmix64(algorithm_version_));
    return splitmix64(name_hash ^ base);
}

auto RngRegistry::random_stream(std::string_view name) -> RandomStream&
{
    std::string key(name);
    auto found = streams_.find(key);
    if (found != streams_.end()) {
        return found->second;
    }
    auto inserted = streams_.emplace(key, RandomStream(derive_seed(name)));
    return inserted.first->second;
}

void RngRegistry::reset()
{
    streams_.clear();
}

auto RngRegistry::master_seed() const noexcept -> std::uint64_t
{
    return master_seed_;
}

auto RngRegistry::algorithm_version() const noexcept -> std::uint64_t
{
    return algorithm_version_;
}

auto RngRegistry::stream_count() const noexcept -> std::size_t
{
    return streams_.size();
}

GaussianChannel::GaussianChannel(double sigma, RandomStream& stream)
    : sigma_(sigma), stream_(&stream)
{
    if (!std::isfinite(sigma_) || sigma_ < 0.0) {
        throw std::invalid_argument("Gaussian sigma must be finite and non-negative");
    }
}

auto GaussianChannel::sigma() const noexcept -> double
{
    return sigma_;
}

auto GaussianChannel::sample() -> double
{
    if (sigma_ == 0.0) {
        return 0.0;
    }
    return sigma_ * stream_->next_standard_normal();
}

CommandNoiseModel::CommandNoiseModel(CommandNoiseConfig config, RandomStream& speed_stream,
                                     RandomStream& steering_stream)
    : config_(config),
      speed_channel_(config.speed_sigma_mps, speed_stream),
      steering_stream_(&steering_stream)
{
    auto validate_sigma = [](double sigma, char const* label) {
        if (!std::isfinite(sigma) || sigma < 0.0) {
            throw std::invalid_argument(std::string(label) + " must be finite and non-negative");
        }
    };
    validate_sigma(config_.steering_sigma_rad, "steering_sigma_rad");
    validate_sigma(config_.steering_sigma_yaw_rate_rad_per_s, "steering_sigma_yaw_rate_rad_per_s");
    validate_sigma(config_.steering_sigma_servo_shaft_rad, "steering_sigma_servo_shaft_rad");
}

auto CommandNoiseModel::config() const noexcept -> CommandNoiseConfig
{
    return config_;
}

auto CommandNoiseModel::steering_sigma_for(SteeringKind kind) const noexcept -> double
{
    switch (kind) {
        case SteeringKind::kFrontWheelRad:
            return config_.steering_sigma_rad;
        case SteeringKind::kYawRateRadPerS:
            return config_.steering_sigma_yaw_rate_rad_per_s;
        case SteeringKind::kServoShafRad:
            return config_.steering_sigma_servo_shaft_rad;
    }
    return 0.0;
}

auto CommandNoiseModel::on_command_update(double speed_cmd_mps, double steering_cmd)
    -> PerturbedCommand
{
    return on_command_update(speed_cmd_mps, SteeringKind::kFrontWheelRad, steering_cmd);
}

auto CommandNoiseModel::on_command_update(double speed_cmd_mps, SteeringKind steering_kind,
                                          double steering_cmd) -> PerturbedCommand
{
    PerturbedCommand out;
    out.speed_mps = speed_cmd_mps;
    out.steering = steering_cmd;
    if (config_.speed_sigma_mps > 0.0) {
        out.speed_mps += speed_channel_.sample();
    }
    const double steering_sigma = steering_sigma_for(steering_kind);
    if (steering_sigma > 0.0) {
        out.steering += steering_sigma * steering_stream_->next_standard_normal();
    }
    return out;
}

}  // namespace fogrescue::core
