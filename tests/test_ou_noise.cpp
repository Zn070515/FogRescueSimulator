// Acceptance A05: exact OU discretization and shared-source covariance sampling.
#include <cmath>
#include <stdexcept>
#include <vector>

#include "check.hpp"
#include "fogrescue/core/ou_noise.hpp"

using fogrescue::core::CorrelatedGaussianSource;
using fogrescue::core::OuNoiseConfig;
using fogrescue::core::OuProcess;
using fogrescue::core::RandomStream;

namespace {

template <typename Fn>
bool throws_invalid_argument(Fn&& fn)
{
    try {
        fn();
        return false;
    } catch (std::invalid_argument const&) {
        return true;
    } catch (...) {
        return false;
    }
}

}  // namespace

int main()
{
    FOGRE_CHECK(throws_invalid_argument([] {
        RandomStream stream(1);
        OuProcess bad(OuNoiseConfig{-0.1, 1.0}, stream);
    }));
    FOGRE_CHECK(throws_invalid_argument([] {
        RandomStream stream(1);
        OuProcess bad(OuNoiseConfig{1.0, 0.0}, stream);
    }));
    FOGRE_CHECK(throws_invalid_argument([] {
        RandomStream stream(1);
        OuProcess bad(OuNoiseConfig{1.0, -0.5}, stream);
    }));

    // Deterministic decay with zero noise: x_next = exp(-dt/tau) * x.
    {
        RandomStream stream(1234);
        OuProcess process(OuNoiseConfig{0.0, 1.0}, stream);
        FOGRE_CHECK(process.value() == 0.0);
        process.reset(1.0);
        FOGRE_CHECK(process.value() == 1.0);
        const double first = process.sample(500'000'000);
        FOGRE_CHECK_NEAR(first, std::exp(-0.5), 1e-12);
        FOGRE_CHECK(process.sample(0) == first);
        bool negative_dt = false;
        try {
            (void)process.sample(-1);
        } catch (std::invalid_argument const&) {
            negative_dt = true;
        }
        FOGRE_CHECK(negative_dt);
        const double second = process.sample(500'000'000);
        FOGRE_CHECK_NEAR(second, std::exp(-1.0), 1e-12);

        // Exact semigroup: two 0.5 s steps equal one 1.0 s step.
        process.reset(1.0);
        (void)process.sample(500'000'000);
        const double two_steps = process.sample(500'000'000);
        process.reset(1.0);
        const double one_step = process.sample(1'000'000'000);
        FOGRE_CHECK_NEAR(two_steps, one_step, 1e-12);
    }

    // Zero sigma with zero state is identity and does not consume RNG.
    {
        RandomStream stream(777);
        RandomStream fresh(777);
        OuProcess process(OuNoiseConfig{0.0, 0.5}, stream);
        for (int i = 0; i < 100; ++i) {
            FOGRE_CHECK(process.sample(10'000'000) == 0.0);
        }
        FOGRE_CHECK(stream.next_u64() == fresh.next_u64());
    }

    // Steady-state variance and lag-1 autocorrelation of the OU process.
    {
        constexpr double kSigma = 2.0;
        constexpr double kTau = 0.5;
        constexpr auto kDt = 10'000'000;
        constexpr int kSamples = 200'000;
        RandomStream stream(20261214);
        const double initial = kSigma * stream.next_standard_normal();
        OuProcess process(OuNoiseConfig{kSigma, kTau}, stream);
        process.reset(initial);

        std::vector<double> xs;
        xs.reserve(kSamples);
        double sum = 0.0;
        double sum_sq = 0.0;
        double sum_lag = 0.0;
        double previous = process.value();
        for (int i = 0; i < kSamples; ++i) {
            const double x = process.sample(kDt);
            xs.push_back(x);
            sum += x;
            sum_sq += x * x;
            sum_lag += previous * x;
            previous = x;
        }
        const double mean = sum / kSamples;
        const double var = sum_sq / kSamples - mean * mean;
        const double mean_lag = sum_lag / kSamples - mean * mean;
        const double rho = mean_lag / var;
        const double expected_a = std::exp(-0.01 / kTau);

        FOGRE_CHECK_NEAR(mean, 0.0, 0.1 * kSigma);
        FOGRE_CHECK_NEAR(var, kSigma * kSigma, 0.06 * kSigma * kSigma);
        FOGRE_CHECK_NEAR(rho, expected_a, 0.02);

        // Fixed seed reproduces the sequence; reset restores the stored state.
        RandomStream stream_a(55);
        RandomStream stream_b(55);
        OuProcess proc_a(OuNoiseConfig{0.5, 0.25}, stream_a);
        OuProcess proc_b(OuNoiseConfig{0.5, 0.25}, stream_b);
        proc_a.reset(0.3);
        proc_b.reset(0.3);
        for (int i = 0; i < 64; ++i) {
            FOGRE_CHECK(proc_a.sample(kDt) == proc_b.sample(kDt));
        }
        proc_a.reset(0.3);
        proc_b.reset(0.3);
        for (int i = 0; i < 64; ++i) {
            FOGRE_CHECK(proc_a.sample(kDt) == proc_b.sample(kDt));
        }
        RandomStream stream_c(56);
        OuProcess proc_c(OuNoiseConfig{0.5, 0.25}, stream_c);
        proc_c.reset(0.3);
        proc_a.reset(0.3);
        FOGRE_CHECK(proc_a.sample(kDt) != proc_c.sample(kDt));
        FOGRE_CHECK(proc_a.config().tau_s == 0.25);
    }

    // Correlated Gaussian source: validation of covariance matrix.
    FOGRE_CHECK(throws_invalid_argument([] {
        RandomStream stream(1);
        CorrelatedGaussianSource bad({{1.0, 2.0}, {2.0, 1.0}}, stream);  // not PSD
    }));
    FOGRE_CHECK(throws_invalid_argument([] {
        RandomStream stream(1);
        CorrelatedGaussianSource bad({{1.0, 0.5}, {0.0, 1.0}}, stream);  // asymmetric
    }));
    FOGRE_CHECK(throws_invalid_argument([] {
        RandomStream stream(1);
        CorrelatedGaussianSource bad({{1.0, 0.0}}, stream);  // non-square
    }));
    FOGRE_CHECK(throws_invalid_argument([] {
        RandomStream stream(1);
        CorrelatedGaussianSource bad(std::vector<std::vector<double>>{}, stream);  // empty
    }));

    // Covariance sampling: mean ~0, sample covariance matches input matrix.
    {
        const std::vector<std::vector<double>> covariance{{4.0, 2.0}, {2.0, 3.0}};
        RandomStream stream(2468);
        CorrelatedGaussianSource source(covariance, stream);
        FOGRE_CHECK(source.dimension() == 2);
        constexpr int kN = 200'000;
        double s0 = 0.0;
        double s1 = 0.0;
        double s00 = 0.0;
        double s11 = 0.0;
        double s01 = 0.0;
        for (int i = 0; i < kN; ++i) {
            const auto sample = source.sample();
            FOGRE_CHECK(sample.size() == 2);
            if (sample.size() != 2) {
                break;
            }
            s0 += sample[0];
            s1 += sample[1];
            s00 += sample[0] * sample[0];
            s11 += sample[1] * sample[1];
            s01 += sample[0] * sample[1];
        }
        const double m0 = s0 / kN;
        const double m1 = s1 / kN;
        const double v0 = s00 / kN - m0 * m0;
        const double v1 = s11 / kN - m1 * m1;
        const double c01 = s01 / kN - m0 * m1;
        FOGRE_CHECK_NEAR(m0, 0.0, 0.05);
        FOGRE_CHECK_NEAR(m1, 0.0, 0.05);
        FOGRE_CHECK_NEAR(v0, 4.0, 0.12);
        FOGRE_CHECK_NEAR(v1, 3.0, 0.10);
        FOGRE_CHECK_NEAR(c01, 2.0, 0.08);

        // Same seed reproduces the sequence.
        RandomStream stream_a(2468);
        CorrelatedGaussianSource source_a(covariance, stream_a);
        RandomStream stream_b(2468);
        CorrelatedGaussianSource source_b(covariance, stream_b);
        for (int i = 0; i < 32; ++i) {
            const auto a = source_a.sample();
            const auto b = source_b.sample();
            FOGRE_CHECK(a.size() == 2 && b.size() == 2);
            if (a.size() == 2 && b.size() == 2) {
                FOGRE_CHECK(a[0] == b[0]);
                FOGRE_CHECK(a[1] == b[1]);
            }
        }
    }

    // A positive semi-definite singular matrix is accepted and yields zero variance on the null
    // direction.
    {
        RandomStream stream(99);
        CorrelatedGaussianSource perfect({{1.0, 1.0}, {1.0, 1.0}}, stream);
        for (int i = 0; i < 100; ++i) {
            const auto sample = perfect.sample();
            FOGRE_CHECK(sample.size() == 2);
            if (sample.size() == 2) {
                FOGRE_CHECK_NEAR(sample[0], sample[1], 1e-12);
            }
        }
    }

    return fogrescue::test::summary("test_ou_noise");
}
