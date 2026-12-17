// Experimental off-board localization fusion: delayed-innovation correction,
// encoder/IMU dead reckoning, extrapolation validity, reset/validation and
// Runtime integration (measurement-state only, never writes back to WorldState).
#include <cmath>
#include <cstdint>
#include <limits>
#include <memory>
#include <stdexcept>

#include "check.hpp"
#include "fogrescue/core/localization_fusion.hpp"
#include "fogrescue/core/runtime.hpp"

using fogrescue::core::EncoderSample;
using fogrescue::core::FusedLocalizationSample;
using fogrescue::core::ImuSample;
using fogrescue::core::LocalizationFusion;
using fogrescue::core::LocalizationFusionConfig;
using fogrescue::core::LocalizationSample;
using fogrescue::core::Pose2D;
using fogrescue::core::RuntimeConfig;
using fogrescue::core::SceneDefinition;
using fogrescue::core::SimulationRuntime;
using fogrescue::core::TimeNs;

namespace {

constexpr double kPi = 3.14159265358979323846;

auto normalize(double angle) -> double
{
    double wrapped = std::fmod(angle + kPi, 2.0 * kPi);
    if (wrapped < 0.0) {
        wrapped += 2.0 * kPi;
    }
    return wrapped - kPi;
}

auto make_encoder(double left_speed, double right_speed, bool valid = true) -> EncoderSample
{
    EncoderSample sample;
    sample.valid = valid;
    sample.left_speed_mps = left_speed;
    sample.right_speed_mps = right_speed;
    return sample;
}

auto make_imu(double yaw_rate, bool valid = true) -> ImuSample
{
    ImuSample sample;
    sample.valid = valid;
    sample.gyro_yaw_radps = yaw_rate;
    return sample;
}

auto make_localization(TimeNs sample_time, TimeNs source_time, double x, double y, double yaw,
                       bool valid = true) -> LocalizationSample
{
    LocalizationSample sample;
    sample.sample_time_ns = sample_time;
    sample.source_time_ns = source_time;
    sample.valid = valid;
    sample.x_m = x;
    sample.y_m = y;
    sample.yaw_rad = yaw;
    return sample;
}

auto make_fusion_config() -> LocalizationFusionConfig
{
    LocalizationFusionConfig config;
    config.enabled = true;
    config.position_gain = 0.5;
    config.yaw_gain = 0.5;
    return config;
}

template <typename Fn>
bool throws_invalid(Fn&& fn)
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
    // Configuration validation.
    {
        FOGRE_CHECK(throws_invalid([] {
            LocalizationFusionConfig bad;
            bad.position_gain = 0.0;
            LocalizationFusion fusion(bad);
        }));
        FOGRE_CHECK(throws_invalid([] {
            LocalizationFusionConfig bad;
            bad.position_gain = 1.5;
            LocalizationFusion fusion(bad);
        }));
        FOGRE_CHECK(throws_invalid([] {
            LocalizationFusionConfig bad;
            bad.yaw_gain = -0.1;
            LocalizationFusion fusion(bad);
        }));
        FOGRE_CHECK(throws_invalid([] {
            LocalizationFusionConfig bad;
            bad.yaw_gain = std::numeric_limits<double>::quiet_NaN();
            LocalizationFusion fusion(bad);
        }));
        FOGRE_CHECK(throws_invalid([] {
            LocalizationFusionConfig bad;
            bad.max_extrapolation_ns = -1;
            LocalizationFusion fusion(bad);
        }));
        FOGRE_CHECK(throws_invalid([] {
            LocalizationFusionConfig bad;
            bad.history_capacity = 0;
            LocalizationFusion fusion(bad);
        }));
    }

    // Disabled configuration is an explicit no-op (no seeding/dead reckoning).
    {
        LocalizationFusion disabled{LocalizationFusionConfig{}};
        disabled.reset(0);
        FusedLocalizationSample sample =
            disabled.update(10'000'000, make_localization(10'000'000, 0, 1.0, 2.0, 0.5),
                            make_encoder(1.0, 1.0), make_imu(0.2));
        FOGRE_CHECK(!sample.valid);
        FOGRE_CHECK(!sample.localization_applied);
        FOGRE_CHECK(!sample.dead_reckoning_only);
        FOGRE_CHECK_NEAR(sample.correction_x_m, 0.0, 1e-12);
        FOGRE_CHECK_NEAR(sample.correction_y_m, 0.0, 1e-12);
        FOGRE_CHECK_NEAR(sample.correction_yaw_rad, 0.0, 1e-12);
        FOGRE_CHECK(sample.time_ns == 10'000'000);
        disabled.reset(0, Pose2D{1.0, 2.0, 0.0});
        FOGRE_CHECK(!disabled.latest().valid);
        sample = disabled.update(20'000'000, std::nullopt, make_encoder(1.0, 1.0), make_imu(0.1));
        FOGRE_CHECK(!sample.valid);
        FOGRE_CHECK(sample.time_ns == 20'000'000);
        FOGRE_CHECK(throws_invalid(
            [&] { (void)disabled.update(15'000'000, std::nullopt, std::nullopt, std::nullopt); }));
    }

    // Uninitialized until first valid localization; invalid/missing samples do not seed.
    {
        LocalizationFusion fusion(make_fusion_config());
        fusion.reset(0);
        FOGRE_CHECK(fusion.latest().valid == false);
        FusedLocalizationSample sample =
            fusion.update(10'000'000, std::nullopt, make_encoder(1.0, 1.0), make_imu(0.0));
        FOGRE_CHECK(!sample.valid);
        FOGRE_CHECK(!sample.localization_applied);
        FOGRE_CHECK(!sample.dead_reckoning_only);
        const auto invalid_loc = make_localization(10'000'000, 10'000'000, 9.0, 9.0, 1.0, false);
        sample = fusion.update(20'000'000, invalid_loc, make_encoder(1.0, 1.0), make_imu(0.0));
        FOGRE_CHECK(!sample.valid);
        sample = fusion.update(30'000'000, make_localization(30'000'000, 30'000'000, 1.0, 2.0, 0.5),
                               std::nullopt, std::nullopt);
        FOGRE_CHECK(sample.valid);
        FOGRE_CHECK(sample.localization_applied);
        FOGRE_CHECK(!sample.dead_reckoning_only);
        FOGRE_CHECK_NEAR(sample.x_m, 1.0, 1e-12);
        FOGRE_CHECK_NEAR(sample.y_m, 2.0, 1e-12);
        FOGRE_CHECK_NEAR(sample.yaw_rad, 0.5, 1e-12);
        FOGRE_CHECK_NEAR(sample.correction_x_m, 0.0, 1e-12);
        FOGRE_CHECK(fusion.latest().valid);

        // Monotonic time enforcement.
        FOGRE_CHECK(throws_invalid(
            [&] { (void)fusion.update(20'000'000, std::nullopt, std::nullopt, std::nullopt); }));
    }

    // Exact unicycle dead reckoning from encoder mean speed and IMU yaw rate.
    {
        LocalizationFusion fusion(make_fusion_config());
        fusion.reset(0, Pose2D{1.0, 2.0, 0.5});
        FOGRE_CHECK(fusion.latest().valid);
        const auto sample =
            fusion.update(1'000'000'000, std::nullopt, make_encoder(1.5, 2.5), make_imu(0.2));
        FOGRE_CHECK(sample.valid);
        FOGRE_CHECK(sample.dead_reckoning_only);
        FOGRE_CHECK(!sample.localization_applied);
        FOGRE_CHECK_NEAR(sample.speed_mps, 2.0, 1e-12);
        FOGRE_CHECK_NEAR(sample.yaw_rate_radps, 0.2, 1e-12);
        const double expected_x = 1.0 + 2.0 * std::cos(0.5 + 0.1);
        const double expected_y = 2.0 + 2.0 * std::sin(0.5 + 0.1);
        FOGRE_CHECK_NEAR(sample.x_m, expected_x, 1e-9);
        FOGRE_CHECK_NEAR(sample.y_m, expected_y, 1e-9);
        FOGRE_CHECK_NEAR(sample.yaw_rad, 0.7, 1e-9);

        // Straight-line with zero yaw rate and invalid IMU/encoder fallbacks.
        LocalizationFusion straight(make_fusion_config());
        straight.reset(0, Pose2D{0.0, 0.0, 0.0});
        auto s = straight.update(1'000'000'000, std::nullopt, make_encoder(1.0, 1.0, false),
                                 make_imu(0.5, false));
        FOGRE_CHECK_NEAR(s.speed_mps, 0.0, 1e-12);
        FOGRE_CHECK_NEAR(s.yaw_rate_radps, 0.0, 1e-12);
        FOGRE_CHECK_NEAR(s.x_m, 0.0, 1e-12);
        FOGRE_CHECK_NEAR(s.yaw_rad, 0.0, 1e-12);
    }

    // Latency-aware delayed innovation: measurement at source_time=0.5 s compares
    // against fused history at 0.5 s (x=0.5), not against current x=1.0.
    {
        LocalizationFusion fusion(make_fusion_config());  // gain 0.5
        fusion.reset(0, Pose2D{0.0, 0.0, 0.0});
        (void)fusion.update(100'000'000, std::nullopt, make_encoder(1.0, 1.0), make_imu(0.0));
        const auto at_one_s =
            fusion.update(1'000'000'000, std::nullopt, make_encoder(1.0, 1.0), make_imu(0.0));
        FOGRE_CHECK_NEAR(at_one_s.x_m, 1.0, 1e-9);
        const auto corrected = fusion.update(
            1'000'000'000, make_localization(1'000'000'000, 500'000'000, 0.7, 0.0, 0.0),
            make_encoder(1.0, 1.0), make_imu(0.0));
        // History at 0.5s is interpolated between 0.1s (x=0.1) and 1.0s (x=1.0) -> 0.5.
        // Innovation 0.2 * gain 0.5 = 0.1 -> current x = 1.1.
        FOGRE_CHECK(corrected.valid);
        FOGRE_CHECK(corrected.localization_applied);
        FOGRE_CHECK(!corrected.dead_reckoning_only);
        FOGRE_CHECK_NEAR(corrected.correction_x_m, 0.1, 1e-9);
        FOGRE_CHECK_NEAR(corrected.correction_y_m, 0.0, 1e-9);
        FOGRE_CHECK_NEAR(corrected.x_m, 1.1, 1e-9);
        FOGRE_CHECK_NEAR(corrected.correction_yaw_rad, 0.0, 1e-12);

        // Invalid localization does not correct or refresh last-valid time.
        const auto ignored = fusion.update(
            1'100'000'000, make_localization(1'100'000'000, 100'000'000, 100.0, 100.0, 1.0, false),
            make_encoder(1.0, 1.0), make_imu(0.0));
        FOGRE_CHECK(ignored.dead_reckoning_only);
        FOGRE_CHECK(!ignored.localization_applied);
        FOGRE_CHECK_NEAR(ignored.correction_x_m, 0.0, 1e-12);
        FOGRE_CHECK_NEAR(ignored.x_m, 1.2, 1e-9);  // propagated 0.1 m
    }

    // Yaw innovation is wrapped to the shortest angle and gain-scaled.
    {
        LocalizationFusion fusion(make_fusion_config());  // yaw gain 0.5
        fusion.reset(0, Pose2D{0.0, 0.0, 3.1});
        const double expected_correction = 0.5 * normalize(-3.1 - 3.1);
        const auto sample =
            fusion.update(0, make_localization(0, 0, 0.0, 0.0, -3.1), std::nullopt, std::nullopt);
        FOGRE_CHECK(sample.localization_applied);
        FOGRE_CHECK_NEAR(sample.correction_yaw_rad, expected_correction, 1e-9);
        FOGRE_CHECK_NEAR(sample.yaw_rad, normalize(3.1 + expected_correction), 1e-9);
        FOGRE_CHECK(std::fabs(sample.yaw_rad) <= kPi + 1e-12);
    }

    // Extrapolation limit marks the fused measurement invalid until refreshed.
    {
        LocalizationFusionConfig config = make_fusion_config();
        config.max_extrapolation_ns = 500'000'000;
        LocalizationFusion fusion(config);
        fusion.reset(0, Pose2D{0.0, 0.0, 0.0});
        auto sample = fusion.update(0, std::nullopt, make_encoder(1.0, 1.0), make_imu(0.0));
        FOGRE_CHECK(sample.valid);
        sample = fusion.update(400'000'000, std::nullopt, make_encoder(1.0, 1.0), make_imu(0.0));
        FOGRE_CHECK(sample.valid);
        sample = fusion.update(600'000'000, std::nullopt, make_encoder(1.0, 1.0), make_imu(0.0));
        FOGRE_CHECK(!sample.valid);
        FOGRE_CHECK(sample.dead_reckoning_only);
        // A fresh valid localization refreshes validity (source time = 600 ms).
        sample =
            fusion.update(600'000'000, make_localization(600'000'000, 600'000'000, 0.6, 0.0, 0.0),
                          std::nullopt, std::nullopt);
        FOGRE_CHECK(sample.valid);
        FOGRE_CHECK(sample.localization_applied);
        // Apply gains: fused at 0.6 (from 0.4->0.6 propagation x=0.6), innovation ~0.
        FOGRE_CHECK_NEAR(sample.x_m, 0.6, 1e-9);
        sample = fusion.update(1'000'000'000, std::nullopt, make_encoder(1.0, 1.0), make_imu(0.0));
        FOGRE_CHECK(sample.valid);
        sample = fusion.update(1'200'000'000, std::nullopt, make_encoder(1.0, 1.0), make_imu(0.0));
        FOGRE_CHECK(!sample.valid);
    }

    // History capacity stays bounded and reset clears all state.
    {
        LocalizationFusionConfig config = make_fusion_config();
        config.history_capacity = 4;
        LocalizationFusion fusion(config);
        fusion.reset(0, Pose2D{0.0, 0.0, 0.0});
        for (int i = 1; i <= 20; ++i) {
            (void)fusion.update(static_cast<TimeNs>(i) * 100'000'000, std::nullopt,
                                make_encoder(1.0, 1.0), make_imu(0.0));
        }
        const auto latest = fusion.latest();
        FOGRE_CHECK_NEAR(latest.x_m, 2.0, 1e-9);
        fusion.reset(5'000'000'000);
        FOGRE_CHECK(!fusion.latest().valid);
        const auto after_reset =
            fusion.update(5'000'000'000, std::nullopt, make_encoder(1.0, 1.0), make_imu(0.0));
        FOGRE_CHECK(!after_reset.valid);
    }

    // Runtime integration: fusion consumes real localization/sensor outputs,
    // exposes a fused measurement-state sample and clears on reset.
    {
        struct NullAlgorithm : fogrescue::core::IAlgorithm
        {
            auto on_init() -> fogrescue::core::AlgorithmStatus override
            {
                return fogrescue::core::AlgorithmStatus::kOk;
            }
            auto on_step(fogrescue::core::ObservationBundle const&, TimeNs)
                -> fogrescue::core::AlgorithmResult override
            {
                return {};
            }
            auto on_reset() -> void override {}
            auto on_shutdown() -> void override {}
        } algorithm;

        auto scene = std::make_shared<SceneDefinition>();
        scene->schema_version = 1;
        scene->id = "localization_fusion_runtime";
        scene->status = "experimental";
        scene->arena_width_m = 4.0;
        scene->arena_height_m = 2.4;

        RuntimeConfig config;
        config.session.scene = scene;
        config.session.physics_step_ns = 10'000'000;
        fogrescue::core::LocalizationConfig localization;
        localization.enabled = true;
        localization.period_ns = 10'000'000;
        localization.latency_ns = 0;
        config.localization = localization;
        LocalizationFusionConfig fusion = make_fusion_config();
        fusion.max_extrapolation_ns = 200'000'000;
        config.localization_fusion = fusion;
        SimulationRuntime runtime(config, algorithm);
        const double initial_x = runtime.current_snapshot()->physical.vehicle_pose.x_m;
        FOGRE_CHECK(runtime.latest_fused_localization() == nullptr);
        FOGRE_CHECK(runtime.step_physics());
        const auto* raw = runtime.latest_localization();
        const auto* fused = runtime.latest_fused_localization();
        FOGRE_CHECK(raw != nullptr);
        FOGRE_CHECK(fused != nullptr);
        if (raw != nullptr && fused != nullptr) {
            FOGRE_CHECK(fused->valid);
            FOGRE_CHECK(fused->localization_applied);
            FOGRE_CHECK(fused->time_ns == runtime.now_ns());
            FOGRE_CHECK_NEAR(fused->x_m, raw->x_m, 1e-9);
            FOGRE_CHECK_NEAR(fused->y_m, raw->y_m, 1e-9);
            FOGRE_CHECK_NEAR(fused->yaw_rad, raw->yaw_rad, 1e-9);
        }
        FOGRE_CHECK(runtime.step_physics());
        FOGRE_CHECK(runtime.latest_fused_localization() != nullptr);
        FOGRE_CHECK(runtime.latest_fused_localization()->valid);
        // World pose is not modified by fusion (no write-back channel).
        FOGRE_CHECK_NEAR(runtime.current_snapshot()->physical.vehicle_pose.x_m, initial_x, 1e-12);
        runtime.reset(0);
        FOGRE_CHECK(runtime.latest_fused_localization() == nullptr);
        FOGRE_CHECK(runtime.step_physics());
        FOGRE_CHECK(runtime.latest_fused_localization() != nullptr);
    }

    // Fusion without any localization input stays uninitialized/invalid.
    {
        struct NullAlgorithm : fogrescue::core::IAlgorithm
        {
            auto on_init() -> fogrescue::core::AlgorithmStatus override
            {
                return fogrescue::core::AlgorithmStatus::kOk;
            }
            auto on_step(fogrescue::core::ObservationBundle const&, TimeNs)
                -> fogrescue::core::AlgorithmResult override
            {
                return {};
            }
            auto on_reset() -> void override {}
            auto on_shutdown() -> void override {}
        } algorithm;
        auto scene = std::make_shared<SceneDefinition>();
        scene->schema_version = 1;
        scene->id = "fusion_no_localization";
        scene->status = "experimental";
        scene->arena_width_m = 2.0;
        scene->arena_height_m = 2.0;
        RuntimeConfig config;
        config.session.scene = scene;
        config.session.physics_step_ns = 10'000'000;
        config.localization_fusion = make_fusion_config();
        SimulationRuntime runtime(config, algorithm);
        FOGRE_CHECK(runtime.step_physics());
        FOGRE_CHECK(runtime.latest_fused_localization() != nullptr);
        if (runtime.latest_fused_localization() != nullptr) {
            FOGRE_CHECK(!runtime.latest_fused_localization()->valid);
        }
    }

    return fogrescue::test::summary("test_localization_fusion");
}
