#include "fogrescue/core/ou_noise.hpp"

#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <utility>

namespace fogrescue::core {

OuProcess::OuProcess(OuNoiseConfig config, RandomStream& stream) : config_(config), stream_(&stream)
{
    if (!std::isfinite(config_.sigma) || config_.sigma < 0.0) {
        throw std::invalid_argument("OU sigma must be finite and non-negative");
    }
    if (!std::isfinite(config_.tau_s) || config_.tau_s <= 0.0) {
        throw std::invalid_argument("OU correlation time must be finite and positive");
    }
}

auto OuProcess::config() const noexcept -> OuNoiseConfig
{
    return config_;
}

auto OuProcess::value() const noexcept -> double
{
    return value_;
}

void OuProcess::reset(double value) noexcept
{
    value_ = value;
}

auto OuProcess::sample(DurationNs dt_ns) -> double
{
    if (dt_ns < 0) {
        throw std::invalid_argument("OU step dt must be non-negative");
    }
    if (dt_ns == 0) {
        return value_;
    }
    const double dt_s = static_cast<double>(dt_ns) / static_cast<double>(kNsPerSecond);
    const double a = std::exp(-dt_s / config_.tau_s);
    if (config_.sigma == 0.0) {
        value_ = a * value_;
        return value_;
    }
    const double innovation_scale = config_.sigma * std::sqrt(std::max(0.0, 1.0 - a * a));
    value_ = a * value_ + innovation_scale * stream_->next_standard_normal();
    return value_;
}

CorrelatedGaussianSource::CorrelatedGaussianSource(std::vector<std::vector<double>> covariance,
                                                   RandomStream& stream)
    : stream_(&stream)
{
    if (covariance.empty()) {
        throw std::invalid_argument("covariance matrix must not be empty");
    }
    const std::size_t n = covariance.size();
    for (auto const& row : covariance) {
        if (row.size() != n) {
            throw std::invalid_argument("covariance matrix must be square");
        }
    }

    double max_abs = 0.0;
    for (std::size_t i = 0; i < n; ++i) {
        for (std::size_t j = 0; j < n; ++j) {
            if (!std::isfinite(covariance[i][j])) {
                throw std::invalid_argument("covariance entries must be finite");
            }
            max_abs = std::max(max_abs, std::fabs(covariance[i][j]));
        }
    }
    const double tol = 1e-12 * std::max(1.0, max_abs);
    for (std::size_t i = 0; i < n; ++i) {
        for (std::size_t j = i + 1; j < n; ++j) {
            if (std::fabs(covariance[i][j] - covariance[j][i]) > tol) {
                throw std::invalid_argument("covariance matrix must be symmetric");
            }
        }
    }

    std::vector<std::vector<double>> lower(n, std::vector<double>(n, 0.0));
    for (std::size_t i = 0; i < n; ++i) {
        for (std::size_t j = 0; j <= i; ++j) {
            double sum = covariance[i][j];
            for (std::size_t k = 0; k < j; ++k) {
                sum -= lower[i][k] * lower[j][k];
            }
            if (i == j) {
                if (sum < -tol) {
                    throw std::invalid_argument("covariance matrix must be positive semi-definite");
                }
                lower[i][j] = sum > 0.0 ? std::sqrt(sum) : 0.0;
            } else if (lower[j][j] > tol) {
                lower[i][j] = sum / lower[j][j];
            } else {
                if (std::fabs(sum) > tol) {
                    throw std::invalid_argument("covariance matrix must be positive semi-definite");
                }
                lower[i][j] = 0.0;
            }
        }
    }

    dimension_ = n;
    cholesky_ = std::move(lower);
}

auto CorrelatedGaussianSource::dimension() const noexcept -> std::size_t
{
    return dimension_;
}

auto CorrelatedGaussianSource::sample() -> std::vector<double>
{
    std::vector<double> z(dimension_, 0.0);
    for (std::size_t i = 0; i < dimension_; ++i) {
        z[i] = stream_->next_standard_normal();
    }
    std::vector<double> out(dimension_, 0.0);
    for (std::size_t i = 0; i < dimension_; ++i) {
        double sum = 0.0;
        for (std::size_t k = 0; k <= i; ++k) {
            sum += cholesky_[i][k] * z[k];
        }
        out[i] = sum;
    }
    return out;
}

}  // namespace fogrescue::core
