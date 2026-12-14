#pragma once

#include <cstddef>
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
