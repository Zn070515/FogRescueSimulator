#pragma once

#include <cstddef>
#include <cstdint>
#include <random>
#include <string>
#include <string_view>
#include <unordered_map>

namespace fogrescue::core {

/// Deterministic pseudo-random stream backed by std::mt19937_64.
/// Uniform and normal values are derived with explicit portable formulas
/// (53-bit uniform, Box-Muller) rather than library distribution classes.
class RandomStream
{
   public:
    explicit RandomStream(std::uint64_t seed = 0);

    auto seed() const noexcept -> std::uint64_t;
    auto next_u64() noexcept -> std::uint64_t;
    /// Uniform double in [0, 1) with 53-bit resolution.
    auto next_uniform01() noexcept -> double;
    /// Standard normal N(0, 1) via Box-Muller (caches the paired sample).
    auto next_standard_normal() noexcept -> double;

    /// Rewinds the stream to its initial seed and clears cached normal state.
    void reset() noexcept;

   private:
    std::uint64_t seed_ = 0;
    std::mt19937_64 engine_;
    bool has_spare_ = false;
    double spare_ = 0.0;
};

/// Registry of independent named random streams derived deterministically from
/// (master_seed, algorithm_version, stream_name).
class RngRegistry
{
   public:
    explicit RngRegistry(std::uint64_t master_seed, std::uint64_t algorithm_version = 1);

    /// Returns the named stream, creating it deterministically if needed.
    auto random_stream(std::string_view name) -> RandomStream&;

    /// Clears all stream state; future calls recreate streams from the same seeds.
    /// Invalidates previously returned RandomStream references.
    void reset();

    auto master_seed() const noexcept -> std::uint64_t;
    auto algorithm_version() const noexcept -> std::uint64_t;
    auto stream_count() const noexcept -> std::size_t;

   private:
    auto derive_seed(std::string_view name) const noexcept -> std::uint64_t;

    std::uint64_t master_seed_ = 0;
    std::uint64_t algorithm_version_ = 1;
    std::unordered_map<std::string, RandomStream> streams_;
};

/// Zero-mean Gaussian noise channel. A zero sigma is an exact identity and
/// does not consume numbers from the underlying stream.
class GaussianChannel
{
   public:
    GaussianChannel(double sigma, RandomStream& stream);

    auto sigma() const noexcept -> double;
    auto sample() -> double;

   private:
    double sigma_ = 0.0;
    RandomStream* stream_ = nullptr;
};

/// Steering command semantics must be explicit; no implicit conversion between kinds.
enum class SteeringKind : std::uint8_t {
    kFrontWheelRad = 1,
    kYawRateRadPerS = 2,
    kServoShafRad = 3,
};

/// Configurable command-channel noise (docs/04_TIME_AND_FIDELITY.md).
/// Values are sampled once per command update and held until the next update.
/// Steering noise sigma is configured per steering semantic so units never mix
/// (rad for angles, rad/s for yaw rate); zero sigma is an exact identity.
struct CommandNoiseConfig
{
    double speed_sigma_mps = 0.0;
    double steering_sigma_rad = 0.0;  // FRONT_WHEEL_RAD
    double steering_sigma_yaw_rate_rad_per_s = 0.0;
    double steering_sigma_servo_shaft_rad = 0.0;
};

struct PerturbedCommand
{
    double speed_mps = 0.0;
    double steering = 0.0;
};

class CommandNoiseModel
{
   public:
    CommandNoiseModel(CommandNoiseConfig config, RandomStream& speed_stream,
                      RandomStream& steering_stream);

    auto config() const noexcept -> CommandNoiseConfig;

    /// Applies fresh noise to a command update using the steering semantic's
    /// unit-specific sigma. Kept for existing callers (front-wheel angle).
    auto on_command_update(double speed_cmd_mps, double steering_cmd) -> PerturbedCommand;

    /// Applies fresh noise to a command update; steering sigma is selected by kind.
    auto on_command_update(double speed_cmd_mps, SteeringKind steering_kind, double steering_cmd)
        -> PerturbedCommand;

   private:
    auto steering_sigma_for(SteeringKind kind) const noexcept -> double;

    CommandNoiseConfig config_;
    GaussianChannel speed_channel_;
    RandomStream* steering_stream_ = nullptr;
};

}  // namespace fogrescue::core
