// Acceptance A04: deterministic named RNG streams and Gaussian command noise.
#include <cmath>
#include <stdexcept>
#include <vector>

#include "check.hpp"
#include "fogrescue/core/random.hpp"
#include "fogrescue/core/time.hpp"

using fogrescue::core::CommandNoiseConfig;
using fogrescue::core::CommandNoiseModel;
using fogrescue::core::GaussianChannel;
using fogrescue::core::RandomStream;
using fogrescue::core::RngRegistry;
using fogrescue::core::SimClock;

int main()
{
    // Fixed seed reproduces the same raw sequence; reset() rewinds it.
    RandomStream a(42);
    RandomStream b(42);
    std::vector<std::uint64_t> raw_a;
    for (int i = 0; i < 16; ++i) {
        raw_a.push_back(a.next_u64());
        FOGRE_CHECK(raw_a.back() == b.next_u64());
    }
    a.reset();
    for (int i = 0; i < 16; ++i) {
        FOGRE_CHECK(a.next_u64() == raw_a[static_cast<std::size_t>(i)]);
    }

    RandomStream different(43);
    FOGRE_CHECK(different.next_u64() != raw_a[0]);

    // Uniform values stay in [0, 1) and have the expected mean.
    RandomStream uniform_stream(12345);
    constexpr int kUniformN = 100'000;
    double uniform_sum = 0.0;
    bool uniform_in_range = true;
    for (int i = 0; i < kUniformN; ++i) {
        const double value = uniform_stream.next_uniform01();
        if (!(value >= 0.0 && value < 1.0)) {
            uniform_in_range = false;
        }
        uniform_sum += value;
    }
    FOGRE_CHECK(uniform_in_range);
    FOGRE_CHECK_NEAR(uniform_sum / kUniformN, 0.5, 0.005);

    // Standard normal: deterministic, mean ~0, std ~1.
    RandomStream normal_stream(20261214);
    constexpr int kNormalN = 200'000;
    double z_sum = 0.0;
    double z_sq_sum = 0.0;
    for (int i = 0; i < kNormalN; ++i) {
        const double z = normal_stream.next_standard_normal();
        z_sum += z;
        z_sq_sum += z * z;
    }
    const double z_mean = z_sum / kNormalN;
    const double z_var = z_sq_sum / kNormalN - z_mean * z_mean;
    FOGRE_CHECK_NEAR(z_mean, 0.0, 0.02);
    FOGRE_CHECK_NEAR(z_var, 1.0, 0.03);

    RandomStream normal_repeat(20261214);
    RandomStream normal_fresh(20261214);
    for (int i = 0; i < 20; ++i) {
        FOGRE_CHECK(normal_repeat.next_standard_normal() == normal_fresh.next_standard_normal());
    }
    normal_repeat.reset();
    normal_fresh.reset();
    for (int i = 0; i < 20; ++i) {
        FOGRE_CHECK(normal_repeat.next_standard_normal() == normal_fresh.next_standard_normal());
    }

    // Named streams: independent of draw order, reproducible across registries.
    RngRegistry registry_a(42, 1);
    RngRegistry registry_b(42, 1);
    auto& speed_a = registry_a.random_stream("speed_noise");
    auto& steer_a = registry_a.random_stream("steering_noise");
    auto& speed_b = registry_b.random_stream("speed_noise");
    auto& steer_b = registry_b.random_stream("steering_noise");
    std::vector<std::uint64_t> speed_seq_b;
    for (int i = 0; i < 8; ++i) {
        speed_seq_b.push_back(speed_b.next_u64());
    }
    std::vector<std::uint64_t> steer_seq_b;
    for (int i = 0; i < 8; ++i) {
        steer_seq_b.push_back(steer_b.next_u64());
    }
    for (int i = 0; i < 8; ++i) {
        FOGRE_CHECK(speed_a.next_u64() == speed_seq_b[static_cast<std::size_t>(i)]);
    }
    for (int i = 0; i < 8; ++i) {
        FOGRE_CHECK(steer_a.next_u64() == steer_seq_b[static_cast<std::size_t>(i)]);
    }
    FOGRE_CHECK(speed_seq_b[0] != steer_seq_b[0]);

    // Reset clears stream state; recreating the same name restarts the sequence.
    registry_a.reset();
    FOGRE_CHECK(registry_a.stream_count() == 0);
    auto& speed_reset = registry_a.random_stream("speed_noise");
    FOGRE_CHECK(speed_reset.next_u64() == speed_seq_b[0]);

    RngRegistry other_seed(43, 1);
    FOGRE_CHECK(other_seed.random_stream("speed_noise").next_u64() != speed_seq_b[0]);
    RngRegistry other_version(42, 2);
    FOGRE_CHECK(other_version.random_stream("speed_noise").next_u64() != speed_seq_b[0]);

    // GaussianChannel: negative sigma rejected; zero sigma returns 0 without consuming RNG.
    bool negative_sigma = false;
    try {
        RandomStream reject_stream(1);
        GaussianChannel bad(-0.1, reject_stream);
    } catch (std::invalid_argument const&) {
        negative_sigma = true;
    }
    FOGRE_CHECK(negative_sigma);

    RandomStream zero_stream(999);
    RandomStream untouched_stream(999);
    GaussianChannel zero_channel(0.0, zero_stream);
    for (int i = 0; i < 100; ++i) {
        FOGRE_CHECK(zero_channel.sample() == 0.0);
    }
    FOGRE_CHECK(zero_stream.next_u64() == untouched_stream.next_u64());

    // CommandNoiseModel: zero noise is exact identity.
    {
        RandomStream speed_zero(7);
        RandomStream steer_zero(8);
        CommandNoiseModel identity_model(CommandNoiseConfig{0.0, 0.0}, speed_zero, steer_zero);
        for (int i = 0; i < 20; ++i) {
            const auto out = identity_model.on_command_update(1.25, -0.3);
            FOGRE_CHECK(out.speed_mps == 1.25);
            FOGRE_CHECK(out.steering == -0.3);
        }
        RandomStream speed_fresh(7);
        RandomStream steer_fresh(8);
        FOGRE_CHECK(speed_zero.next_u64() == speed_fresh.next_u64());
        FOGRE_CHECK(steer_zero.next_u64() == steer_fresh.next_u64());
    }

    // CommandNoiseModel: fixed seed reproducibility and statistical moments.
    const CommandNoiseConfig noise_config{0.05, 0.008726646};
    RandomStream speed_stream(1001);
    RandomStream steer_stream(2002);
    CommandNoiseModel noise_model(noise_config, speed_stream, steer_stream);

    RandomStream speed_repeat(1001);
    RandomStream steer_repeat(2002);
    CommandNoiseModel noise_repeat(noise_config, speed_repeat, steer_repeat);
    for (int i = 0; i < 32; ++i) {
        const auto first = noise_model.on_command_update(0.5, 0.1);
        const auto second = noise_repeat.on_command_update(0.5, 0.1);
        FOGRE_CHECK(first.speed_mps == second.speed_mps);
        FOGRE_CHECK(first.steering == second.steering);
    }

    RandomStream speed_stat_stream(3003);
    RandomStream steer_stat_stream(4004);
    CommandNoiseModel stat_model(noise_config, speed_stat_stream, steer_stat_stream);
    constexpr int kNoiseN = 200'000;
    double speed_sum = 0.0;
    double speed_sq_sum = 0.0;
    double steer_sum = 0.0;
    double steer_sq_sum = 0.0;
    for (int i = 0; i < kNoiseN; ++i) {
        const auto out = stat_model.on_command_update(0.0, 0.0);
        speed_sum += out.speed_mps;
        speed_sq_sum += out.speed_mps * out.speed_mps;
        steer_sum += out.steering;
        steer_sq_sum += out.steering * out.steering;
    }
    const double speed_mean = speed_sum / kNoiseN;
    const double speed_var = speed_sq_sum / kNoiseN - speed_mean * speed_mean;
    const double steer_mean = steer_sum / kNoiseN;
    const double steer_var = steer_sq_sum / kNoiseN - steer_mean * steer_mean;
    FOGRE_CHECK_NEAR(speed_mean, 0.0, 0.02 * noise_config.speed_sigma_mps);
    FOGRE_CHECK_NEAR(speed_var, noise_config.speed_sigma_mps * noise_config.speed_sigma_mps,
                     0.03 * noise_config.speed_sigma_mps * noise_config.speed_sigma_mps);
    FOGRE_CHECK_NEAR(steer_mean, 0.0, 0.02 * noise_config.steering_sigma_rad);
    FOGRE_CHECK_NEAR(steer_var, noise_config.steering_sigma_rad * noise_config.steering_sigma_rad,
                     0.03 * noise_config.steering_sigma_rad * noise_config.steering_sigma_rad);

    // Noise is sampled on command updates only: a coarser physics step yields the same
    // command sequence when updates occur on the same 20 ms schedule.
    RandomStream speed_fast(5005);
    RandomStream steer_fast(6006);
    CommandNoiseModel fast_model(noise_config, speed_fast, steer_fast);
    RandomStream speed_slow(5005);
    RandomStream steer_slow(6006);
    CommandNoiseModel slow_model(noise_config, speed_slow, steer_slow);

    SimClock fast_clock(2'500'000);  // 2.5 ms; 8 steps = 20 ms
    std::vector<double> fast_outputs;
    for (int i = 0; i < 400; ++i) {
        fast_clock.step();
        if (fast_clock.step_count() % 8 == 0) {
            fast_outputs.push_back(fast_model.on_command_update(1.0, 0.2).speed_mps);
        }
    }
    SimClock slow_clock(5'000'000);  // 5 ms; 4 steps = 20 ms
    std::vector<double> slow_outputs;
    for (int i = 0; i < 200; ++i) {
        slow_clock.step();
        if (slow_clock.step_count() % 4 == 0) {
            slow_outputs.push_back(slow_model.on_command_update(1.0, 0.2).speed_mps);
        }
    }
    FOGRE_CHECK(fast_outputs.size() == 50);
    FOGRE_CHECK(slow_outputs.size() == 50);
    if (fast_outputs.size() == slow_outputs.size()) {
        for (std::size_t i = 0; i < fast_outputs.size(); ++i) {
            FOGRE_CHECK(fast_outputs[i] == slow_outputs[i]);
        }
    }

    return fogrescue::test::summary("test_random");
}
