#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include "fogrescue/core/random.hpp"
#include "fogrescue/core/time.hpp"

namespace fogrescue::core {

/// First-order Gauss-Markov (Ornstein-Uhlenbeck) noise parameters.
/// sigma is the steady-state standard deviation; tau_s is the correlation time in seconds.
struct OuNoiseConfig
{
    double sigma = 0.0;
    double tau_s = 1.0;
};

/// First-order OU process with exact discretization:
///   a = exp(-dt / tau)
///   n_next = a * n + sigma * sqrt(1 - a^2) * xi,  xi ~ N(0, 1)
class OuProcess
{
   public:
    OuProcess(OuNoiseConfig config, RandomStream& stream);

    auto config() const noexcept -> OuNoiseConfig;
    auto value() const noexcept -> double;

    /// Sets the current state without consuming RNG.
    void reset(double value = 0.0) noexcept;

    /// Advances the process by dt_ns >= 0 and returns the new state.
    /// dt_ns == 0 returns the current state without drawing; negative dt throws
    /// std::invalid_argument.
    auto sample(DurationNs dt_ns) -> double;

   private:
    OuNoiseConfig config_;
    RandomStream* stream_ = nullptr;
    double value_ = 0.0;
};

/// Reusable deterministic periodic disturbance (docs/04_TIME_AND_FIDELITY.md):
///   value(t) = amplitude * sin(2*pi*frequency_hz*t_s + phase_rad)
/// Units follow the perturbed signal. Zero amplitude is an exact identity.
/// Amplitude/frequency/phase are uncalibrated engineering assumptions until
/// measured against real hardware.
struct PeriodicTermConfig
{
    double amplitude = 0.0;
    double frequency_hz = 0.0;
    double phase_rad = 0.0;
};

class PeriodicTerm
{
   public:
    explicit PeriodicTerm(PeriodicTermConfig config);

    auto config() const noexcept -> PeriodicTermConfig;
    /// Evaluates the term at an elapsed time (negative times are accepted for
    /// deterministic phase math but normally callers pass t >= 0).
    auto value_at(TimeNs elapsed_ns) const noexcept -> double;

   private:
    PeriodicTermConfig config_;
};

/// Random-walk drift process (docs/04_TIME_AND_FIDELITY.md):
///   increment = q * sqrt(dt_s) * xi,  xi ~ N(0, 1)
/// q is in signal units per sqrt(second). Zero q is an exact identity and does
/// not consume numbers from the underlying stream.
struct RandomWalkConfig
{
    double q = 0.0;
};

class RandomWalkProcess
{
   public:
    RandomWalkProcess(RandomWalkConfig config, RandomStream& stream);

    auto config() const noexcept -> RandomWalkConfig;
    auto value() const noexcept -> double;

    void reset(double value = 0.0) noexcept;

    /// Advances by dt_ns >= 0 and returns the new state. dt_ns == 0 returns the
    /// current state without drawing; negative dt throws std::invalid_argument.
    auto sample(DurationNs dt_ns) -> double;

   private:
    RandomWalkConfig config_;
    RandomStream* stream_ = nullptr;
    double value_ = 0.0;
};

/// Experimental anomaly / burst / loss state machine (docs/04):
///   Healthy --(per-sample enter_probability)--> Fault (samples lost until
///   now >= fault_end) --> Recovering (samples valid, no new fault until
///   recovery_end) --> Healthy.
/// Probabilities/durations are uncalibrated engineering assumptions.
enum class BurstFaultState : std::uint8_t {
    kHealthy = 1,
    kFault = 2,
    kRecovering = 3,
};

struct BurstFaultConfig
{
    /// Probability in [0, 1] to enter a fault on a healthy sample instant.
    double enter_probability = 0.0;
    /// How long sample deliveries remain lost once a fault enters.
    DurationNs fault_duration_ns = 0;
    /// Post-fault cooldown during which samples are valid but no new fault can
    /// enter. Zero skips the Recovering state.
    DurationNs recovery_delay_ns = 0;
};

class BurstFaultModel
{
   public:
    BurstFaultModel(BurstFaultConfig config, RandomStream& stream);

    void reset(TimeNs start_ns = 0);
    auto config() const noexcept -> BurstFaultConfig;
    auto state() const noexcept -> BurstFaultState;

    /// Advances the state machine at a sample instant; returns true when the
    /// sample is lost (device in Fault). enter_probability == 0 never consumes
    /// RNG. A sample that observes a completed fault duration is valid.
    auto on_sample(TimeNs now_ns) -> bool;

   private:
    BurstFaultConfig config_;
    RandomStream* stream_ = nullptr;
    BurstFaultState state_ = BurstFaultState::kHealthy;
    TimeNs fault_end_ns_ = 0;
    TimeNs recovery_end_ns_ = 0;
};

/// Shared-source correlated Gaussian noise generated from an explicit covariance matrix.
/// The matrix must be symmetric positive semi-definite (singular PSD matrices are accepted).
class CorrelatedGaussianSource
{
   public:
    CorrelatedGaussianSource(std::vector<std::vector<double>> covariance, RandomStream& stream);

    auto dimension() const noexcept -> std::size_t;

    /// Returns L * z where L is a lower-triangular Cholesky factor of the covariance
    /// and z is a vector of independent standard normals drawn from the stream.
    auto sample() -> std::vector<double>;

   private:
    std::size_t dimension_ = 0;
    std::vector<std::vector<double>> cholesky_;
    RandomStream* stream_ = nullptr;
};

}  // namespace fogrescue::core
