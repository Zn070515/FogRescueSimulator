// Acceptance A05: exact OU discretization and shared-source covariance sampling.
#include <cmath>
#include <limits>
#include <stdexcept>
#include <vector>

#include "check.hpp"
#include "fogrescue/core/ou_noise.hpp"

using fogrescue::core::BurstFaultConfig;
using fogrescue::core::BurstFaultModel;
using fogrescue::core::BurstFaultState;
using fogrescue::core::CorrelatedGaussianSource;
using fogrescue::core::DurationNs;
using fogrescue::core::OuNoiseConfig;
using fogrescue::core::OuProcess;
using fogrescue::core::PeriodicTerm;
using fogrescue::core::PeriodicTermConfig;
using fogrescue::core::RandomStream;
using fogrescue::core::RandomWalkConfig;
using fogrescue::core::RandomWalkProcess;
using fogrescue::core::TimeNs;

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

    // Periodic disturbance: deterministic sine with validation and zero-amplitude identity.
    {
        constexpr double kPi = 3.14159265358979323846;
        PeriodicTerm term(PeriodicTermConfig{2.0, 0.5, 0.25});
        FOGRE_CHECK(term.config().amplitude == 2.0);
        FOGRE_CHECK_NEAR(term.value_at(0), 2.0 * std::sin(0.25), 1e-12);
        // 0.5 Hz period = 2 s -> quarter period (0.5 s) advances phase by pi/2.
        FOGRE_CHECK_NEAR(term.value_at(500'000'000), 2.0 * std::sin(0.25 + kPi / 2.0), 1e-12);
        FOGRE_CHECK_NEAR(term.value_at(2'000'000'000), 2.0 * std::sin(0.25), 1e-12);
        PeriodicTerm zero(PeriodicTermConfig{});
        FOGRE_CHECK(zero.value_at(123'456'789) == 0.0);
        FOGRE_CHECK(
            throws_invalid_argument([] { PeriodicTerm bad(PeriodicTermConfig{-1.0, 1.0, 0.0}); }));
        FOGRE_CHECK(
            throws_invalid_argument([] { PeriodicTerm bad(PeriodicTermConfig{1.0, -1.0, 0.0}); }));
        FOGRE_CHECK(throws_invalid_argument([] {
            PeriodicTerm bad(
                PeriodicTermConfig{1.0, 1.0, std::numeric_limits<double>::quiet_NaN()});
        }));
    }

    // Random walk: increment = q * sqrt(dt) * xi, zero q identity without RNG.
    {
        FOGRE_CHECK(throws_invalid_argument([] {
            RandomStream stream(1);
            RandomWalkProcess bad(RandomWalkConfig{-1.0}, stream);
        }));
        FOGRE_CHECK(throws_invalid_argument([] {
            RandomStream stream(1);
            RandomWalkProcess bad(RandomWalkConfig{std::numeric_limits<double>::infinity()},
                                  stream);
        }));
        RandomStream zero_stream(555);
        RandomStream fresh(555);
        RandomWalkProcess zero(RandomWalkConfig{0.0}, zero_stream);
        for (int i = 0; i < 50; ++i) {
            FOGRE_CHECK(zero.sample(10'000'000) == 0.0);
        }
        FOGRE_CHECK(zero_stream.next_u64() == fresh.next_u64());

        RandomStream stream_a(77);
        RandomStream stream_b(77);
        RandomWalkProcess walk_a(RandomWalkConfig{0.5}, stream_a);
        RandomWalkProcess walk_b(RandomWalkConfig{0.5}, stream_b);
        FOGRE_CHECK(walk_a.value() == 0.0);
        FOGRE_CHECK(walk_a.sample(0) == 0.0);
        bool negative_dt = false;
        try {
            (void)walk_a.sample(-1);
        } catch (std::invalid_argument const&) {
            negative_dt = true;
        }
        FOGRE_CHECK(negative_dt);
        for (int i = 0; i < 64; ++i) {
            FOGRE_CHECK(walk_a.sample(10'000'000) == walk_b.sample(10'000'000));
        }
        // Variance after T seconds with N steps of dt: q^2 * T. Estimate from
        // independent 10-step paths (each trial resets the walk value to 0).
        constexpr int kTrials = 20000;
        constexpr int kStepsPerTrial = 10;
        constexpr double kTotalSeconds = 10.0;
        RandomStream stat_stream(2026);
        RandomWalkProcess walk(RandomWalkConfig{0.25}, stat_stream);
        const fogrescue::core::DurationNs kDt =
            static_cast<fogrescue::core::DurationNs>(kTotalSeconds * 1.0e9 / kStepsPerTrial);
        double sum_sq = 0.0;
        for (int trial = 0; trial < kTrials; ++trial) {
            walk.reset(0.0);
            double value = 0.0;
            for (int step = 0; step < kStepsPerTrial; ++step) {
                value = walk.sample(kDt);
            }
            sum_sq += value * value;
        }
        FOGRE_CHECK_NEAR(sum_sq / kTrials, 0.25 * 0.25 * kTotalSeconds, 0.03);
        walk.reset(1.5);
        FOGRE_CHECK(walk.value() == 1.5);
        FOGRE_CHECK(walk.sample(0) == 1.5);
    }

    // Burst fault state machine: probability, duration, recovery cooldown and reset.
    {
        FOGRE_CHECK(throws_invalid_argument([] {
            RandomStream stream(1);
            BurstFaultModel bad(BurstFaultConfig{1.5, 0, 0}, stream);
        }));
        FOGRE_CHECK(throws_invalid_argument([] {
            RandomStream stream(1);
            BurstFaultModel bad(BurstFaultConfig{-0.1, 0, 0}, stream);
        }));
        FOGRE_CHECK(throws_invalid_argument([] {
            RandomStream stream(1);
            BurstFaultModel bad(BurstFaultConfig{0.5, -1, 0}, stream);
        }));
        FOGRE_CHECK(throws_invalid_argument([] {
            RandomStream stream(1);
            BurstFaultModel bad(BurstFaultConfig{0.5, 0, -1}, stream);
        }));

        // Zero probability never faults and never consumes RNG.
        RandomStream idle_stream(321);
        RandomStream fresh(321);
        BurstFaultModel idle(BurstFaultConfig{0.0, 10'000'000, 5'000'000}, idle_stream);
        for (int i = 0; i < 32; ++i) {
            FOGRE_CHECK(!idle.on_sample(static_cast<fogrescue::core::TimeNs>(i) * 1'000'000));
        }
        FOGRE_CHECK(idle_stream.next_u64() == fresh.next_u64());

        // Deterministic machine with probability 1: fault at t=0 for 20 ms, sample
        // at 10 ms still lost, sample at 20 ms valid while recovering, recovery
        // ends at 50 ms and the next healthy sample faults again.
        RandomStream stream(42);
        BurstFaultModel model(BurstFaultConfig{1.0, 20'000'000, 30'000'000}, stream);
        FOGRE_CHECK(model.state() == BurstFaultState::kHealthy);
        FOGRE_CHECK(model.on_sample(0));  // enters Fault at 0, lost
        FOGRE_CHECK(model.state() == BurstFaultState::kFault);
        FOGRE_CHECK(model.on_sample(10'000'000));   // still Fault, lost
        FOGRE_CHECK(!model.on_sample(20'000'000));  // fault ended -> Recovering, valid
        FOGRE_CHECK(model.state() == BurstFaultState::kRecovering);
        FOGRE_CHECK(!model.on_sample(30'000'000));  // Recovering, valid, no re-entry
        FOGRE_CHECK(model.state() == BurstFaultState::kRecovering);
        FOGRE_CHECK(!model.on_sample(40'000'000));
        FOGRE_CHECK(model.on_sample(50'000'000));  // Healthy again -> fault re-enters
        FOGRE_CHECK(model.state() == BurstFaultState::kFault);
        model.reset(0);
        FOGRE_CHECK(model.state() == BurstFaultState::kHealthy);
        FOGRE_CHECK(model.on_sample(0));
        FOGRE_CHECK(model.config().fault_duration_ns == 20'000'000);

        // Zero durations: one-sample fault, immediate return to Healthy (no cooldown).
        RandomStream zero_duration_stream(43);
        BurstFaultModel pulse(BurstFaultConfig{1.0, 0, 0}, zero_duration_stream);
        FOGRE_CHECK(pulse.on_sample(1'000'000));
        FOGRE_CHECK(!pulse.on_sample(1'000'000));
        FOGRE_CHECK(pulse.state() == BurstFaultState::kHealthy);

        // Saturation at max timestamp does not overflow.
        RandomStream sat_stream(44);
        BurstFaultModel sat(BurstFaultConfig{1.0, std::numeric_limits<DurationNs>::max(), 0},
                            sat_stream);
        FOGRE_CHECK(sat.on_sample(std::numeric_limits<TimeNs>::max() - 10));
        FOGRE_CHECK(!sat.on_sample(std::numeric_limits<TimeNs>::max()));
    }

    return fogrescue::test::summary("test_ou_noise");
}
