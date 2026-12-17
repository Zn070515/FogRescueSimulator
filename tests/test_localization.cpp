// Independent off-board localization chain: historical-pose causality, delay,
// noise/bias/OU drift determinism, dropout, reset and runtime ObservationBundle wiring.
#include <cmath>
#include <cstdint>
#include <limits>
#include <memory>
#include <stdexcept>
#include <vector>

#include "check.hpp"
#include "fogrescue/core/localization.hpp"
#include "fogrescue/core/observation.hpp"
#include "fogrescue/core/random.hpp"
#include "fogrescue/core/runtime.hpp"

using fogrescue::core::BurstFaultConfig;
using fogrescue::core::Frame;
using fogrescue::core::FrameSubmissionResult;
using fogrescue::core::LocalizationConfig;
using fogrescue::core::LocalizationPipeline;
using fogrescue::core::LocalizationSample;
using fogrescue::core::ObservationBundle;
using fogrescue::core::ObservationSource;
using fogrescue::core::PixelFormat;
using fogrescue::core::Pose2D;
using fogrescue::core::RngRegistry;
using fogrescue::core::RuntimeConfig;
using fogrescue::core::SceneDefinition;
using fogrescue::core::SimulationRuntime;
using fogrescue::core::TimeNs;

namespace {

auto make_config() -> LocalizationConfig
{
    LocalizationConfig config;
    config.enabled = true;
    config.period_ns = 10'000'000;
    config.latency_ns = 30'000'000;
    return config;
}

Frame make_frame(std::uint64_t frame_id = 1, std::uint64_t generation = 1)
{
    return Frame(1, frame_id, generation, 0, 0, ObservationSource::kVirtualCamera, 2, 2,
                 PixelFormat::kGray8, std::vector<std::uint8_t>{1, 2, 3, 4});
}

auto pose_at_s(double seconds) -> Pose2D
{
    return Pose2D{0.1 + seconds, 1.2 + 2.0 * seconds, 0.5 * seconds};
}

}  // namespace

int main()
{
    // Ideal model: measurement at t uses the true pose from t - latency.
    {
        RngRegistry rng(7);
        LocalizationPipeline pipeline(make_config(), rng);
        pipeline.reset(0, pose_at_s(0.0));
        const auto sample0 = pipeline.update(0);
        FOGRE_CHECK(sample0.has_value());
        if (sample0.has_value()) {
            FOGRE_CHECK(sample0->valid);
            FOGRE_CHECK(sample0->sample_time_ns == 0);
            FOGRE_CHECK(sample0->source_time_ns == 0);
            FOGRE_CHECK_NEAR(sample0->x_m, 0.1, 1e-12);
            FOGRE_CHECK_NEAR(sample0->y_m, 1.2, 1e-12);
            FOGRE_CHECK_NEAR(sample0->yaw_rad, 0.0, 1e-12);
        }
        FOGRE_CHECK(!pipeline.update(0).has_value());
        for (int i = 1; i <= 10; ++i) {
            const TimeNs now = static_cast<TimeNs>(i) * 10'000'000;
            const double seconds = static_cast<double>(now) / 1.0e9;
            pipeline.observe(now, pose_at_s(seconds));
            const auto sample = pipeline.update(now);
            FOGRE_CHECK(sample.has_value());
            if (sample.has_value()) {
                FOGRE_CHECK(sample->valid);
                FOGRE_CHECK(sample->sample_time_ns == now);
                const TimeNs expected_source =
                    now >= 30'000'000 ? now - 30'000'000 : static_cast<TimeNs>(0);
                FOGRE_CHECK(sample->source_time_ns == expected_source);
                const auto expected = pose_at_s(static_cast<double>(expected_source) / 1.0e9);
                FOGRE_CHECK_NEAR(sample->x_m, expected.x_m, 1e-9);
                FOGRE_CHECK_NEAR(sample->y_m, expected.y_m, 1e-9);
                FOGRE_CHECK_NEAR(sample->yaw_rad, expected.yaw_rad, 1e-9);
            }
        }
        // Latest true pose at t=100ms is x=0.2; measurement must reflect t=70ms (x=0.17).
        const auto latest = pipeline.update(100'000'000);
        FOGRE_CHECK(!latest.has_value());
        pipeline.observe(110'000'000, pose_at_s(0.11));
        const auto delayed = pipeline.update(110'000'000);
        FOGRE_CHECK(delayed.has_value());
        if (delayed.has_value()) {
            FOGRE_CHECK(delayed->source_time_ns == 80'000'000);
            FOGRE_CHECK_NEAR(delayed->x_m, 0.18, 1e-9);
            FOGRE_CHECK(std::fabs(delayed->x_m - 0.21) > 0.02);
        }
    }

    // Linear interpolation between recorded historical poses.
    {
        LocalizationConfig config = make_config();
        config.period_ns = 50'000'000;
        config.latency_ns = 40'000'000;
        RngRegistry rng(11);
        LocalizationPipeline pipeline(config, rng);
        pipeline.reset(0, Pose2D{0.0, 0.0, 0.0});
        pipeline.observe(100'000'000, Pose2D{1.0, 2.0, 0.1});
        pipeline.observe(140'000'000, Pose2D{1.4, 2.4, 0.5});
        const auto sample = pipeline.update(150'000'000);
        FOGRE_CHECK(sample.has_value());
        if (sample.has_value()) {
            FOGRE_CHECK(sample->valid);
            FOGRE_CHECK(sample->source_time_ns == 110'000'000);
            FOGRE_CHECK_NEAR(sample->x_m, 1.1, 1e-9);
            FOGRE_CHECK_NEAR(sample->y_m, 2.1, 1e-9);
            FOGRE_CHECK_NEAR(sample->yaw_rad, 0.2, 1e-9);
        }
        // Yaw interpolation crosses the +/-pi seam via the shortest angular difference.
        pipeline.reset(0, Pose2D{0.0, 0.0, 0.0});
        pipeline.observe(100'000'000, Pose2D{1.0, 2.0, 3.0});
        pipeline.observe(140'000'000, Pose2D{1.4, 2.4, -3.0});
        const auto wrapped = pipeline.update(150'000'000);
        FOGRE_CHECK(wrapped.has_value());
        if (wrapped.has_value()) {
            const double expected = 3.0 + (2.0 * 3.14159265358979323846 - 6.0) * 0.25;
            FOGRE_CHECK_NEAR(wrapped->yaw_rad, expected, 1e-9);
        }
    }

    // Fixed bias with zero noise: exact delayed truth plus bias.
    {
        LocalizationConfig config = make_config();
        config.position_bias_x_m = 0.05;
        config.position_bias_y_m = -0.02;
        config.yaw_bias_rad = 0.01;
        RngRegistry rng(21);
        LocalizationPipeline pipeline(config, rng);
        pipeline.reset(0, pose_at_s(0.0));
        for (int i = 1; i <= 10; ++i) {
            const TimeNs now = static_cast<TimeNs>(i) * 10'000'000;
            pipeline.observe(now, pose_at_s(static_cast<double>(now) / 1.0e9));
            const auto sample = pipeline.update(now);
            if (i == 10) {
                FOGRE_CHECK(sample.has_value());
                if (sample.has_value()) {
                    const auto truth = pose_at_s(0.07);
                    FOGRE_CHECK_NEAR(sample->x_m, truth.x_m + 0.05, 1e-9);
                    FOGRE_CHECK_NEAR(sample->y_m, truth.y_m - 0.02, 1e-9);
                    FOGRE_CHECK_NEAR(sample->yaw_rad, truth.yaw_rad + 0.01, 1e-9);
                }
            }
        }
    }

    // White noise + OU drift are deterministic per seed and actually perturb output.
    {
        LocalizationConfig noisy = make_config();
        noisy.latency_ns = 20'000'000;
        noisy.position_noise_sigma_m = 0.01;
        noisy.yaw_noise_sigma_rad = 0.005;
        noisy.position_drift_ou_sigma_m = 0.02;
        noisy.yaw_drift_ou_sigma_rad = 0.01;
        noisy.drift_ou_tau_s = 0.5;

        RngRegistry rng_a(999);
        RngRegistry rng_b(999);
        LocalizationPipeline a(noisy, rng_a);
        LocalizationPipeline b(noisy, rng_b);
        a.reset(0, pose_at_s(0.0));
        b.reset(0, pose_at_s(0.0));
        bool perturbed = false;
        for (int i = 1; i <= 12; ++i) {
            const TimeNs now = static_cast<TimeNs>(i) * 10'000'000;
            const Pose2D pose = pose_at_s(static_cast<double>(now) / 1.0e9);
            a.observe(now, pose);
            b.observe(now, pose);
            const auto sa = a.update(now);
            const auto sb = b.update(now);
            FOGRE_CHECK(sa.has_value() && sb.has_value());
            if (sa.has_value() && sb.has_value()) {
                FOGRE_CHECK(sa->valid && sb->valid);
                FOGRE_CHECK(sa->x_m == sb->x_m);
                FOGRE_CHECK(sa->y_m == sb->y_m);
                FOGRE_CHECK(sa->yaw_rad == sb->yaw_rad);
                FOGRE_CHECK(sa->source_time_ns == sb->source_time_ns);
                const auto expected = pose_at_s(static_cast<double>(sa->source_time_ns) / 1.0e9);
                if (std::fabs(sa->x_m - expected.x_m) > 1e-12) {
                    perturbed = true;
                }
            }
        }
        FOGRE_CHECK(perturbed);
    }

    // Full dropout yields an invalid sample but keeps sample cadence/timestamps.
    {
        LocalizationConfig config = make_config();
        config.dropout_probability = 1.0;
        RngRegistry rng(42);
        LocalizationPipeline pipeline(config, rng);
        pipeline.reset(0, pose_at_s(0.0));
        const auto sample = pipeline.update(0);
        FOGRE_CHECK(sample.has_value());
        if (sample.has_value()) {
            FOGRE_CHECK(!sample->valid);
            FOGRE_CHECK(sample->sample_time_ns == 0);
            FOGRE_CHECK(sample->source_time_ns == 0);
        }
    }

    // Near-maximum timestamps saturate the sample schedule without signed overflow.
    {
        RngRegistry rng(31);
        LocalizationPipeline pipeline(make_config(), rng);
        const fogrescue::core::TimeNs max_time =
            std::numeric_limits<fogrescue::core::TimeNs>::max();
        pipeline.reset(max_time - 5'000'000, Pose2D{1.0, 2.0, 0.0});
        const auto first = pipeline.update(max_time);
        FOGRE_CHECK(first.has_value());
        if (first.has_value()) {
            FOGRE_CHECK(first->valid);
            FOGRE_CHECK(first->sample_time_ns == max_time);
            FOGRE_CHECK_NEAR(first->x_m, 1.0, 1e-12);
        }
        const auto second = pipeline.update(max_time);
        FOGRE_CHECK(second.has_value());
    }

    // Config validation and reset clears history/drift state.
    {
        auto rejects = [](LocalizationConfig config) -> bool {
            RngRegistry rng(1);
            try {
                LocalizationPipeline pipeline(config, rng);
                (void)pipeline;
                return false;
            } catch (std::invalid_argument const&) {
                return true;
            }
        };
        LocalizationConfig bad_period = make_config();
        bad_period.period_ns = 0;
        FOGRE_CHECK(rejects(bad_period));
        LocalizationConfig bad_latency = make_config();
        bad_latency.latency_ns = -1;
        FOGRE_CHECK(rejects(bad_latency));
        LocalizationConfig bad_sigma = make_config();
        bad_sigma.position_noise_sigma_m = -0.1;
        FOGRE_CHECK(rejects(bad_sigma));
        LocalizationConfig bad_dropout = make_config();
        bad_dropout.dropout_probability = 1.5;
        FOGRE_CHECK(rejects(bad_dropout));
        LocalizationConfig bad_tau = make_config();
        bad_tau.drift_ou_tau_s = 0.0;
        FOGRE_CHECK(rejects(bad_tau));

        RngRegistry rng(5);
        LocalizationPipeline pipeline(make_config(), rng);
        pipeline.reset(0, pose_at_s(0.0));
        pipeline.observe(100'000'000, Pose2D{9.0, 9.0, 9.0});
        pipeline.reset(0, Pose2D{5.0, 6.0, 0.25});
        const auto sample = pipeline.update(0);
        FOGRE_CHECK(sample.has_value());
        if (sample.has_value()) {
            FOGRE_CHECK(sample->valid);
            FOGRE_CHECK_NEAR(sample->x_m, 5.0, 1e-12);
            FOGRE_CHECK_NEAR(sample->y_m, 6.0, 1e-12);
            FOGRE_CHECK_NEAR(sample->yaw_rad, 0.25, 1e-12);
        }
        // Disabled pipeline produces no samples.
        LocalizationConfig disabled = make_config();
        disabled.enabled = false;
        LocalizationPipeline off(disabled, rng);
        off.reset(0, Pose2D{});
        FOGRE_CHECK(!off.update(0).has_value());
    }

    // Runtime attaches delayed measurement to ObservationBundle without touching truth pose.
    {
        struct CaptureAlgorithm : fogrescue::core::IAlgorithm
        {
            std::uint64_t calls = 0;
            bool saw_localization = false;
            LocalizationSample last{};

            auto on_init() -> fogrescue::core::AlgorithmStatus override
            {
                return fogrescue::core::AlgorithmStatus::kOk;
            }
            auto on_step(ObservationBundle const& observation, TimeNs)
                -> fogrescue::core::AlgorithmResult override
            {
                ++calls;
                if (observation.localization.has_value()) {
                    saw_localization = true;
                    last = *observation.localization;
                }
                fogrescue::core::AlgorithmResult result;
                if (observation.frame) {
                    result.debug = fogrescue::core::make_debug_output(*observation.frame);
                }
                return result;
            }
            auto on_reset() -> void override
            {
                calls = 0;
                saw_localization = false;
                last = LocalizationSample{};
            }
            auto on_shutdown() -> void override {}
        } algorithm;

        auto scene = std::make_shared<SceneDefinition>();
        scene->schema_version = 1;
        scene->id = "localization_test";
        scene->status = "experimental";
        scene->arena_width_m = 4.0;
        scene->arena_height_m = 2.4;

        RuntimeConfig runtime_config;
        runtime_config.session.scene = scene;
        runtime_config.session.physics_step_ns = 10'000'000;
        LocalizationConfig config = make_config();
        config.position_bias_x_m = 10.0;  // clearly separates measurement from truth
        runtime_config.localization = config;
        SimulationRuntime runtime(runtime_config, algorithm);
        FOGRE_CHECK(runtime.latest_localization() == nullptr);
        FOGRE_CHECK(runtime.submit_frame(make_frame()) == FrameSubmissionResult::kAccepted);
        FOGRE_CHECK(runtime.step_physics());
        FOGRE_CHECK(algorithm.calls == 1);
        // Off-board localization is not exposed to on-board algorithms by default.
        FOGRE_CHECK(!algorithm.saw_localization);
        FOGRE_CHECK(runtime.latest_localization() != nullptr);
        if (runtime.latest_localization() != nullptr) {
            FOGRE_CHECK(runtime.latest_localization()->valid);
            FOGRE_CHECK_NEAR(runtime.latest_localization()->x_m, 10.0, 1e-9);
        }
        FOGRE_CHECK_NEAR(runtime.current_snapshot()->physical.vehicle_pose.x_m, 0.0, 1e-12);
        runtime.reset(0);
        FOGRE_CHECK(runtime.latest_localization() == nullptr);
        FOGRE_CHECK(runtime.submit_frame(make_frame(2, runtime.generation())) ==
                    FrameSubmissionResult::kAccepted);
        FOGRE_CHECK(runtime.step_physics());
        FOGRE_CHECK(!algorithm.saw_localization);
        FOGRE_CHECK(runtime.latest_localization() != nullptr);

        // Explicit experimental opt-in exposes the measurement (never truth) to algorithms.
        runtime_config.expose_localization_to_algorithm = true;
        SimulationRuntime exposed_runtime(runtime_config, algorithm);
        FOGRE_CHECK(exposed_runtime.submit_frame(make_frame(3, exposed_runtime.generation())) ==
                    FrameSubmissionResult::kAccepted);
        FOGRE_CHECK(exposed_runtime.step_physics());
        FOGRE_CHECK(algorithm.saw_localization);
        FOGRE_CHECK(algorithm.last.valid);
        FOGRE_CHECK_NEAR(algorithm.last.x_m, 10.0, 1e-9);
        FOGRE_CHECK_NEAR(exposed_runtime.current_snapshot()->physical.vehicle_pose.x_m, 0.0, 1e-12);
    }

    // Periodic error, random-walk drift and burst fault state machine (docs/04).
    {
        auto rejects = [](LocalizationConfig const& config) {
            try {
                RngRegistry rng(1);
                LocalizationPipeline pipeline(config, rng);
                (void)pipeline;
                return false;
            } catch (std::invalid_argument const&) {
                return true;
            }
        };

        // Deterministic periodic error: amplitude * sin(2*pi*elapsed/period + phase).
        {
            LocalizationConfig config = make_config();
            config.period_ns = 100'000'000;
            config.latency_ns = 0;
            config.periodic_error.x_amplitude_m = 0.5;
            config.periodic_error.y_amplitude_m = 0.25;
            config.periodic_error.yaw_amplitude_rad = 0.2;
            config.periodic_error.period_s = 0.4;
            config.periodic_error.phase_rad = 0.0;
            RngRegistry rng(101);
            LocalizationPipeline pipeline(config, rng);
            pipeline.reset(0, Pose2D{0.0, 0.0, 0.0});
            const auto at0 = pipeline.update(0);
            FOGRE_CHECK(at0.has_value() && at0->valid);
            if (at0.has_value()) {
                FOGRE_CHECK_NEAR(at0->x_m, 0.0, 1e-12);
                FOGRE_CHECK_NEAR(at0->y_m, 0.0, 1e-12);
                FOGRE_CHECK_NEAR(at0->yaw_rad, 0.0, 1e-12);
            }
            // t=100 ms is a quarter of the 400 ms period -> sin(pi/2)=1.
            const auto at100 = pipeline.update(100'000'000);
            FOGRE_CHECK(at100.has_value() && at100->valid);
            if (at100.has_value()) {
                FOGRE_CHECK_NEAR(at100->x_m, 0.5, 1e-9);
                FOGRE_CHECK_NEAR(at100->y_m, 0.25, 1e-9);
                FOGRE_CHECK_NEAR(at100->yaw_rad, 0.2, 1e-9);
            }
            // t=200 ms is half a period -> sin(pi)=0.
            const auto at200 = pipeline.update(200'000'000);
            FOGRE_CHECK(at200.has_value() && at200->valid);
            if (at200.has_value()) {
                FOGRE_CHECK_NEAR(at200->x_m, 0.0, 1e-9);
                FOGRE_CHECK_NEAR(at200->y_m, 0.0, 1e-9);
                FOGRE_CHECK_NEAR(at200->yaw_rad, 0.0, 1e-9);
            }
            // Reset restarts the periodic phase at t=start_ns.
            pipeline.reset(5'000'000'000, Pose2D{0.0, 0.0, 0.0});
            const auto after_reset = pipeline.update(5'000'000'000);
            FOGRE_CHECK(after_reset.has_value() && after_reset->valid);
            if (after_reset.has_value()) {
                FOGRE_CHECK_NEAR(after_reset->x_m, 0.0, 1e-9);
            }
        }

        // Random walk: deterministic increments per seed, reset clears state,
        // zero q is an identity.
        {
            LocalizationConfig config = make_config();
            config.period_ns = 100'000'000;
            config.latency_ns = 0;
            config.position_random_walk_q_m_per_sqrt_s = 1.0;
            config.yaw_random_walk_q_rad_per_sqrt_s = 0.5;
            RngRegistry rng_a(202);
            RngRegistry rng_b(202);
            LocalizationPipeline a(config, rng_a);
            LocalizationPipeline b(config, rng_b);
            a.reset(0, Pose2D{0.0, 0.0, 0.0});
            b.reset(0, Pose2D{0.0, 0.0, 0.0});
            const auto a0 = a.update(0);
            const auto b0 = b.update(0);
            FOGRE_CHECK(a0.has_value() && a0->valid);
            FOGRE_CHECK(b0.has_value() && b0->valid);
            if (a0.has_value() && b0.has_value()) {
                FOGRE_CHECK_NEAR(a0->x_m, 0.0, 1e-12);
                FOGRE_CHECK(a0->x_m == b0->x_m);
            }
            bool moved = false;
            for (int i = 1; i <= 4; ++i) {
                const TimeNs now = static_cast<TimeNs>(i) * 100'000'000;
                const auto sa = a.update(now);
                const auto sb = b.update(now);
                FOGRE_CHECK(sa.has_value() && sb.has_value());
                if (sa.has_value() && sb.has_value()) {
                    FOGRE_CHECK(sa->x_m == sb->x_m);
                    FOGRE_CHECK(sa->y_m == sb->y_m);
                    FOGRE_CHECK(sa->yaw_rad == sb->yaw_rad);
                    if (std::fabs(sa->x_m) > 1e-6) {
                        moved = true;
                    }
                }
            }
            FOGRE_CHECK(moved);
            a.reset(0, Pose2D{0.0, 0.0, 0.0});
            const auto reset_sample = a.update(0);
            FOGRE_CHECK(reset_sample.has_value());
            if (reset_sample.has_value()) {
                FOGRE_CHECK_NEAR(reset_sample->x_m, 0.0, 1e-12);
                FOGRE_CHECK_NEAR(reset_sample->y_m, 0.0, 1e-12);
                FOGRE_CHECK_NEAR(reset_sample->yaw_rad, 0.0, 1e-12);
            }
            LocalizationConfig zero_walk = config;
            zero_walk.position_random_walk_q_m_per_sqrt_s = 0.0;
            zero_walk.yaw_random_walk_q_rad_per_sqrt_s = 0.0;
            RngRegistry rng_c(203);
            LocalizationPipeline c(zero_walk, rng_c);
            c.reset(0, Pose2D{0.0, 0.0, 0.0});
            for (int i = 1; i <= 3; ++i) {
                const auto sc = c.update(static_cast<TimeNs>(i) * 100'000'000);
                FOGRE_CHECK(sc.has_value() && sc->valid);
                if (sc.has_value()) {
                    FOGRE_CHECK_NEAR(sc->x_m, 0.0, 1e-12);
                    FOGRE_CHECK_NEAR(sc->yaw_rad, 0.0, 1e-12);
                }
            }
        }

        // Burst fault: same Healthy -> Fault -> Recovering -> Healthy timing as sensors.
        {
            LocalizationConfig config = make_config();
            config.period_ns = 10'000'000;
            config.latency_ns = 10'000'000;
            config.burst_fault = BurstFaultConfig{1.0, 20'000'000, 30'000'000};
            RngRegistry rng(303);
            LocalizationPipeline pipeline(config, rng);
            pipeline.reset(0, Pose2D{0.0, 0.0, 0.0});
            bool valid[6] = {};
            for (int i = 0; i < 6; ++i) {
                const TimeNs now = static_cast<TimeNs>(i) * 10'000'000;
                pipeline.observe(now, Pose2D{0.0, 0.0, 0.0});
                const auto sample = pipeline.update(now);
                FOGRE_CHECK(sample.has_value());
                if (sample.has_value()) {
                    valid[i] = sample->valid;
                }
            }
            FOGRE_CHECK(!valid[0]);
            FOGRE_CHECK(!valid[1]);
            FOGRE_CHECK(valid[2]);
            FOGRE_CHECK(valid[3]);
            FOGRE_CHECK(valid[4]);
            FOGRE_CHECK(!valid[5]);
            pipeline.reset(0, Pose2D{0.0, 0.0, 0.0});
            const auto first = pipeline.update(0);
            FOGRE_CHECK(first.has_value() && !first->valid);
        }

        // Validation of new fields.
        {
            LocalizationConfig bad = make_config();
            bad.position_random_walk_q_m_per_sqrt_s = -1.0;
            FOGRE_CHECK(rejects(bad));
            bad = make_config();
            bad.yaw_random_walk_q_rad_per_sqrt_s = -0.1;
            FOGRE_CHECK(rejects(bad));
            bad = make_config();
            bad.periodic_error.x_amplitude_m = -0.1;
            FOGRE_CHECK(rejects(bad));
            bad = make_config();
            bad.periodic_error.yaw_amplitude_rad = -0.1;
            FOGRE_CHECK(rejects(bad));
            bad = make_config();
            bad.periodic_error.period_s = 0.0;
            FOGRE_CHECK(rejects(bad));
            bad = make_config();
            bad.burst_fault.enter_probability = 1.5;
            FOGRE_CHECK(rejects(bad));
            bad = make_config();
            bad.burst_fault.fault_duration_ns = -1;
            FOGRE_CHECK(rejects(bad));
        }
    }

    return fogrescue::test::summary("test_localization");
}
