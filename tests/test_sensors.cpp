// Experimental sensor suite: IMU/encoder/range contracts, white + OU bias noise,
// sensor_visible filtering, determinism and ObservationBundle runtime wiring.
#include <cmath>
#include <cstdint>
#include <limits>
#include <memory>
#include <stdexcept>
#include <vector>

#include "check.hpp"
#include "fogrescue/core/observation.hpp"
#include "fogrescue/core/random.hpp"
#include "fogrescue/core/runtime.hpp"
#include "fogrescue/core/sensors.hpp"

using fogrescue::core::AtmosphericFogConfig;
using fogrescue::core::EncoderSensorConfig;
using fogrescue::core::EntityDefinition;
using fogrescue::core::EntityKind;
using fogrescue::core::EntityShape;
using fogrescue::core::Frame;
using fogrescue::core::FrameSubmissionResult;
using fogrescue::core::ImuSensorConfig;
using fogrescue::core::ObservationBundle;
using fogrescue::core::ObservationSource;
using fogrescue::core::PixelFormat;
using fogrescue::core::RangeSensorConfig;
using fogrescue::core::RangeSensorKind;
using fogrescue::core::RangeSensorSample;
using fogrescue::core::RngRegistry;
using fogrescue::core::RuntimeConfig;
using fogrescue::core::SceneDefinition;
using fogrescue::core::SensorSuite;
using fogrescue::core::SensorSuiteConfig;
using fogrescue::core::SensorSuiteOutput;
using fogrescue::core::SimulationRuntime;
using fogrescue::core::SteeringKind;
using fogrescue::core::TimeNs;
using fogrescue::core::Vec3;
using fogrescue::core::WorldLayer;
using fogrescue::core::WorldSnapshot;
using fogrescue::core::WorldState;

namespace {

EntityDefinition make_entity(std::string id, WorldLayer layer, EntityKind kind, Vec3 position,
                             Vec3 extent, bool sensor_visible)
{
    EntityDefinition entity;
    entity.id = std::move(id);
    entity.layer = layer;
    entity.kind = kind;
    entity.shape = EntityShape::kBox;
    entity.placement.position_m = position;
    entity.extent_x_m = extent.x;
    entity.extent_y_m = extent.y;
    entity.extent_z_m = extent.z;
    entity.visible = true;
    entity.observation_visible = true;
    entity.sensor_visible = sensor_visible;
    entity.virtual_collidable = layer == WorldLayer::kVirtual;
    entity.collidable = layer == WorldLayer::kPhysical;
    return entity;
}

auto make_scene() -> std::shared_ptr<SceneDefinition>
{
    auto scene = std::make_shared<SceneDefinition>();
    scene->schema_version = 1;
    scene->id = "sensor_test";
    scene->status = "experimental";
    scene->arena_width_m = 4.0;
    scene->arena_height_m = 2.4;
    // Near virtual entity is hidden from distance sensors.
    scene->entities.push_back(make_entity("virtual_hidden", WorldLayer::kVirtual,
                                          EntityKind::kVirtualEntity, Vec3{0.8, 1.0, 0.0},
                                          Vec3{0.2, 0.2, 0.5}, false));
    // Physical obstacle visible to distance sensors.
    scene->entities.push_back(make_entity("barrel", WorldLayer::kPhysical,
                                          EntityKind::kRealObstacle, Vec3{2.0, 1.0, 0.0},
                                          Vec3{0.4, 0.4, 0.5}, true));
    return scene;
}

auto make_snapshot(std::shared_ptr<SceneDefinition> const& scene, TimeNs time_ns, double x_m,
                   double y_m, double yaw_rad) -> WorldSnapshot
{
    auto state = std::make_shared<WorldState>();
    state->simulation_time_ns = time_ns;
    state->revision = static_cast<std::uint64_t>(time_ns) + 1U;
    state->session_generation = 1;
    state->scene = scene;
    state->physical.vehicle_pose = fogrescue::core::Pose2D{x_m, y_m, yaw_rad};
    return state;
}

auto make_sensor_config() -> SensorSuiteConfig
{
    SensorSuiteConfig config;
    config.imu.enabled = true;
    config.imu.period_ns = 10'000'000;
    config.imu.gyro_bias_radps = 0.1;
    config.imu.gravity_mps2 = 9.80665;
    config.encoder.enabled = true;
    config.encoder.period_ns = 5'000'000;
    config.encoder.ticks_per_meter = 100.0;
    config.encoder.track_width_m = 0.0;
    RangeSensorConfig range;
    range.enabled = true;
    range.id = "tof_front";
    range.kind = RangeSensorKind::kTof;
    range.mount_forward_m = 0.1;
    range.mount_left_m = 0.0;
    range.beam_angle_rad = 0.0;
    range.beam_count = 1;
    range.max_range_m = 5.0;
    range.period_ns = 20'000'000;
    config.range_sensors.push_back(range);
    return config;
}

Frame make_frame()
{
    return Frame(1, 1, 1, 0, 0, ObservationSource::kVirtualCamera, 2, 2, PixelFormat::kGray8,
                 std::vector<std::uint8_t>{1, 2, 3, 4});
}

}  // namespace

int main()
{
    auto scene = make_scene();
    const WorldSnapshot snap0 = make_snapshot(scene, 0, 0.1, 1.0, 0.0);
    const WorldSnapshot snap1 = make_snapshot(scene, 1'000'000'000, 1.1, 1.0, 0.5);

    // Ideal sensors with fixed gyro bias and no noise.
    {
        RngRegistry rng(123);
        SensorSuite suite(make_sensor_config(), *scene, rng);
        const SensorSuiteOutput out0 = suite.update(snap0);
        FOGRE_CHECK(out0.imu.has_value());
        FOGRE_CHECK(out0.encoder.has_value());
        FOGRE_CHECK(out0.range_sensors.size() == 1);
        if (out0.imu.has_value()) {
            FOGRE_CHECK(out0.imu->valid);
            FOGRE_CHECK_NEAR(out0.imu->gyro_yaw_radps, 0.1, 1e-12);
            FOGRE_CHECK_NEAR(out0.imu->accel_up_mps2, 9.80665, 1e-12);
        }
        if (out0.encoder.has_value()) {
            FOGRE_CHECK(out0.encoder->valid);
            FOGRE_CHECK(out0.encoder->left_ticks == 0);
            FOGRE_CHECK(out0.encoder->right_ticks == 0);
        }
        if (out0.range_sensors.size() == 1) {
            const RangeSensorSample& sample = out0.range_sensors[0];
            FOGRE_CHECK(sample.valid);
            FOGRE_CHECK(sample.sensor_id == "tof_front");
            FOGRE_CHECK(sample.kind == RangeSensorKind::kTof);
            FOGRE_CHECK(sample.detections.size() == 1);
            if (sample.detections.size() == 1) {
                // Origin x = 0.1 + 0.1 = 0.2; barrel circle center 2.0 radius 0.2 -> 1.6m.
                // The nearer virtual entity is sensor_visible=false and must be ignored.
                FOGRE_CHECK_NEAR(sample.detections[0].range_m, 1.6, 1e-9);
                FOGRE_CHECK_NEAR(sample.detections[0].bearing_rad, 0.0, 1e-9);
            }
        }

        // After 1s moving +1m along X while yaw changes 0.5 rad.
        const SensorSuiteOutput out1 = suite.update(snap1);
        FOGRE_CHECK(out1.imu.has_value());
        if (out1.imu.has_value()) {
            const double mid_yaw = 0.25;
            const double expected_speed = (1.0 * std::cos(mid_yaw)) / 1.0;
            FOGRE_CHECK_NEAR(out1.imu->gyro_yaw_radps, 0.5 + 0.1, 1e-9);
            FOGRE_CHECK(out1.imu->accel_forward_mps2 > 0.9);
            FOGRE_CHECK_NEAR(out1.imu->accel_left_mps2, expected_speed * 0.5, 1e-9);
        }
        FOGRE_CHECK(out1.encoder.has_value());
        if (out1.encoder.has_value()) {
            FOGRE_CHECK(out1.encoder->left_ticks > 0);
            FOGRE_CHECK(out1.encoder->left_ticks == out1.encoder->right_ticks);
            FOGRE_CHECK_NEAR(out1.encoder->left_distance_m,
                             static_cast<double>(out1.encoder->left_ticks) / 100.0, 1e-12);
            FOGRE_CHECK(std::fabs(out1.encoder->left_speed_mps) > 0.5);
        }
        FOGRE_CHECK(out1.range_sensors.size() == 1);
        if (out1.range_sensors.size() == 1 && out1.range_sensors[0].detections.size() == 1) {
            FOGRE_CHECK_NEAR(out1.range_sensors[0].detections[0].range_m, 0.6, 1e-9);
        }
    }

    // Near-maximum timestamps saturate schedules instead of signed overflow UB.
    {
        RngRegistry rng(17);
        SensorSuite suite(make_sensor_config(), *scene, rng);
        const fogrescue::core::TimeNs max_time =
            std::numeric_limits<fogrescue::core::TimeNs>::max();
        const fogrescue::core::TimeNs start = max_time - 5'000'000;
        suite.reset(start);
        const WorldSnapshot near_max = make_snapshot(scene, max_time, 0.1, 1.0, 0.0);
        const SensorSuiteOutput out = suite.update(near_max);
        FOGRE_CHECK(out.imu.has_value());
        FOGRE_CHECK(out.encoder.has_value());
        FOGRE_CHECK(out.range_sensors.size() == 1);
        const SensorSuiteOutput again = suite.update(near_max);
        FOGRE_CHECK(again.imu.has_value());
    }

    // Virtual fog zones are competition/visual semantics and must not attenuate
    // physical range sensors by default; explicit physical atmospheric fog does.
    {
        auto fog_scene = make_scene();
        fog_scene->entities.push_back(make_entity("fog_zone_1", WorldLayer::kVirtual,
                                                  EntityKind::kFogZone, Vec3{1.0, 1.0, 0.0},
                                                  Vec3{0.4, 2.0, 1.5}, false));
        SensorSuiteConfig clear_config = make_sensor_config();
        clear_config.atmospheric_fog = AtmosphericFogConfig{false, 2.0};
        RngRegistry clear_rng(55);
        SensorSuite clear_suite(clear_config, *fog_scene, clear_rng);
        const SensorSuiteOutput clear_out = clear_suite.update(snap0);
        FOGRE_CHECK(clear_out.range_sensors.size() == 1);
        if (clear_out.range_sensors.size() == 1) {
            FOGRE_CHECK(clear_out.range_sensors[0].detections.size() == 1);
        }

        SensorSuiteConfig opaque_config = clear_config;
        opaque_config.atmospheric_fog = AtmosphericFogConfig{true, 1000.0};
        RngRegistry opaque_rng(55);
        SensorSuite opaque_suite(opaque_config, *fog_scene, opaque_rng);
        const SensorSuiteOutput opaque_out = opaque_suite.update(snap0);
        FOGRE_CHECK(opaque_out.range_sensors.size() == 1);
        if (opaque_out.range_sensors.size() == 1) {
            FOGRE_CHECK(opaque_out.range_sensors[0].detections.empty());
        }

        // Ray hits barrel at range 1.6m; choose extinction for 50% return.
        SensorSuiteConfig half_config = clear_config;
        const double half_extinction = std::log(2.0) / 1.6;
        half_config.atmospheric_fog = AtmosphericFogConfig{true, half_extinction};
        int detected = 0;
        constexpr int kTrials = 400;
        for (int i = 0; i < kTrials; ++i) {
            RngRegistry rng(static_cast<std::uint64_t>(1000 + i));
            SensorSuite suite(half_config, *fog_scene, rng);
            const SensorSuiteOutput out = suite.update(snap0);
            if (out.range_sensors.size() == 1 && !out.range_sensors[0].detections.empty()) {
                ++detected;
            }
        }
        const double ratio = static_cast<double>(detected) / static_cast<double>(kTrials);
        FOGRE_CHECK(ratio > 0.40 && ratio < 0.60);

        SensorSuiteConfig invalid_config = clear_config;
        invalid_config.atmospheric_fog = AtmosphericFogConfig{true, -1.0};
        bool threw = false;
        try {
            RngRegistry rng(1);
            SensorSuite suite(invalid_config, *fog_scene, rng);
            (void)suite;
        } catch (std::invalid_argument const&) {
            threw = true;
        }
        FOGRE_CHECK(threw);
    }

    // Deterministic noise + OU gyro bias: same seed produces identical sequences.
    {
        SensorSuiteConfig noisy = make_sensor_config();
        noisy.imu.accel_noise_sigma_mps2 = 0.05;
        noisy.imu.gyro_noise_sigma_radps = 0.01;
        noisy.imu.gyro_bias_ou_sigma_radps = 0.05;
        noisy.imu.gyro_bias_ou_tau_s = 0.5;
        noisy.encoder.speed_noise_sigma_mps = 0.02;
        noisy.range_sensors[0].range_noise_sigma_m = 0.01;
        noisy.range_sensors[0].bearing_noise_sigma_rad = 0.005;

        RngRegistry rng_a(999);
        RngRegistry rng_b(999);
        SensorSuite suite_a(noisy, *scene, rng_a);
        SensorSuite suite_b(noisy, *scene, rng_b);
        bool any_gyro_difference_from_bias = false;
        for (int i = 0; i < 8; ++i) {
            const TimeNs now = static_cast<TimeNs>(i) * 10'000'000;
            const WorldSnapshot snap =
                make_snapshot(scene, now, 0.1 + 0.01 * static_cast<double>(i), 1.0,
                              static_cast<double>(i) * 0.01);
            const SensorSuiteOutput a = suite_a.update(snap);
            const SensorSuiteOutput b = suite_b.update(snap);
            FOGRE_CHECK(a.imu.has_value() && b.imu.has_value());
            if (a.imu.has_value() && b.imu.has_value()) {
                FOGRE_CHECK(a.imu->gyro_yaw_radps == b.imu->gyro_yaw_radps);
                FOGRE_CHECK(a.imu->accel_forward_mps2 == b.imu->accel_forward_mps2);
                if (std::fabs(a.imu->gyro_yaw_radps - 0.1) > 1e-12) {
                    any_gyro_difference_from_bias = true;
                }
            }
            if (a.encoder.has_value() && b.encoder.has_value()) {
                FOGRE_CHECK(a.encoder->left_ticks == b.encoder->left_ticks);
                FOGRE_CHECK(a.encoder->left_speed_mps == b.encoder->left_speed_mps);
            }
            if (a.range_sensors.size() == 1 && b.range_sensors.size() == 1 &&
                !a.range_sensors[0].detections.empty() && !b.range_sensors[0].detections.empty()) {
                FOGRE_CHECK(a.range_sensors[0].detections[0].range_m ==
                            b.range_sensors[0].detections[0].range_m);
                FOGRE_CHECK(a.range_sensors[0].detections[0].bearing_rad ==
                            b.range_sensors[0].detections[0].bearing_rad);
            }
        }
        FOGRE_CHECK(any_gyro_difference_from_bias);
    }

    // Deterministic full dropout: no detections and no RNG consumption when zero noise.
    {
        SensorSuiteConfig config = make_sensor_config();
        config.range_sensors[0].dropout_probability = 1.0;
        RngRegistry rng(42);
        SensorSuite suite(config, *scene, rng);
        const SensorSuiteOutput out = suite.update(snap0);
        FOGRE_CHECK(out.range_sensors.size() == 1);
        if (out.range_sensors.size() == 1) {
            FOGRE_CHECK(out.range_sensors[0].detections.empty());
        }
    }

    // Encoder integrates true per-physics-step wheel travel: sampling frequency
    // affects delivery/quantization cadence, not accumulated distance.
    {
        auto encoder_config = [](fogrescue::core::DurationNs period_ns) {
            SensorSuiteConfig config;
            config.imu.enabled = false;
            config.encoder.enabled = true;
            config.encoder.period_ns = period_ns;
            config.encoder.ticks_per_meter = 10000.0;
            config.range_sensors.clear();
            return config;
        };
        // Intermittent motion: 2.5mm in the first step, then stationary for the
        // next step; an encoder sampled at 5ms must report 2.5mm rather than 0.
        {
            SensorSuiteConfig config = encoder_config(5'000'000);
            RngRegistry rng(7);
            SensorSuite suite(config, *scene, rng);
            FOGRE_CHECK(suite.update(make_snapshot(scene, 0, 0.0, 1.0, 0.0)).encoder_fresh);
            const auto mid = suite.update(make_snapshot(scene, 2'500'000, 0.0025, 1.0, 0.0));
            FOGRE_CHECK(!mid.encoder_fresh);
            FOGRE_CHECK(mid.encoder.has_value());
            const auto end = suite.update(make_snapshot(scene, 5'000'000, 0.0025, 1.0, 0.0));
            FOGRE_CHECK(end.encoder_fresh);
            FOGRE_CHECK(end.encoder.has_value());
            if (end.encoder.has_value()) {
                FOGRE_CHECK(end.encoder->left_ticks == 25);
                FOGRE_CHECK(end.encoder->right_ticks == 25);
                FOGRE_CHECK_NEAR(end.encoder->left_distance_m, 0.0025, 1e-12);
            }
        }
        // Same motion sampled at 5ms vs 10ms yields the same distance at t=10ms.
        {
            SensorSuiteConfig fast = encoder_config(5'000'000);
            SensorSuiteConfig slow = encoder_config(10'000'000);
            RngRegistry fast_rng(8);
            RngRegistry slow_rng(8);
            SensorSuite fast_suite(fast, *scene, fast_rng);
            SensorSuite slow_suite(slow, *scene, slow_rng);
            SensorSuiteOutput fast_out;
            SensorSuiteOutput slow_out;
            for (int i = 0; i <= 4; ++i) {
                const TimeNs now = static_cast<TimeNs>(i) * 2'500'000;
                const WorldSnapshot snap =
                    make_snapshot(scene, now, 0.001 * static_cast<double>(i), 1.0, 0.0);
                fast_out = fast_suite.update(snap);
                slow_out = slow_suite.update(snap);
            }
            FOGRE_CHECK(fast_out.encoder.has_value());
            FOGRE_CHECK(slow_out.encoder.has_value());
            if (fast_out.encoder.has_value() && slow_out.encoder.has_value()) {
                FOGRE_CHECK(fast_out.encoder->left_ticks == slow_out.encoder->left_ticks);
                FOGRE_CHECK_NEAR(fast_out.encoder->left_distance_m, 0.004, 1e-12);
                FOGRE_CHECK_NEAR(slow_out.encoder->left_distance_m, 0.004, 1e-12);
            }
        }
    }

    // Latest-sample cache persists between sampling instants and honours expiry.
    {
        SensorSuiteConfig config = make_sensor_config();
        config.imu.period_ns = 100'000'000;
        config.range_sensors[0].period_ns = 100'000'000;
        config.encoder.period_ns = 100'000'000;
        config.max_sample_age_ns = 15'000'000;
        RngRegistry rng(12);
        SensorSuite suite(config, *scene, rng);
        const auto first = suite.update(make_snapshot(scene, 0, 0.1, 1.0, 0.0));
        FOGRE_CHECK(first.imu_fresh && first.encoder_fresh && first.range_fresh);
        FOGRE_CHECK(first.imu.has_value() && first.encoder.has_value());
        FOGRE_CHECK(first.range_sensors.size() == 1);
        const auto between = suite.update(make_snapshot(scene, 2'500'000, 0.1, 1.0, 0.0));
        FOGRE_CHECK(!between.imu_fresh && !between.encoder_fresh && !between.range_fresh);
        FOGRE_CHECK(between.imu.has_value() && between.encoder.has_value());
        FOGRE_CHECK(between.range_sensors.size() == 1);
        if (between.imu.has_value()) {
            FOGRE_CHECK(between.imu->valid);
            FOGRE_CHECK(between.imu->sample_time_ns == 0);
        }
        const auto expired = suite.update(make_snapshot(scene, 20'000'000, 0.1, 1.0, 0.0));
        FOGRE_CHECK(!expired.imu_fresh && !expired.encoder_fresh && !expired.range_fresh);
        FOGRE_CHECK(expired.imu.has_value() && !expired.imu->valid);
        FOGRE_CHECK(expired.encoder.has_value() && !expired.encoder->valid);
        FOGRE_CHECK(expired.range_sensors.size() == 1 && !expired.range_sensors[0].valid);
    }

    // FRS-31: explicit initial pose establishes encoder integration baseline so
    // motion before the first update is not lost.
    {
        SensorSuiteConfig config;
        config.imu.enabled = false;
        config.encoder.enabled = true;
        config.encoder.period_ns = 5'000'000;
        config.encoder.ticks_per_meter = 10000.0;
        config.range_sensors.clear();
        RngRegistry rng(21);
        SensorSuite suite(config, *scene, rng);
        suite.reset(0, fogrescue::core::Pose2D{0.0, 0.0, 0.0});
        const SensorSuiteOutput out =
            suite.update(make_snapshot(scene, 5'000'000, 0.0025, 0.0, 0.0));
        FOGRE_CHECK(out.encoder_fresh);
        FOGRE_CHECK(out.encoder.has_value());
        if (out.encoder.has_value()) {
            FOGRE_CHECK(out.encoder->left_ticks == 25);
            FOGRE_CHECK(out.encoder->right_ticks == 25);
            FOGRE_CHECK_NEAR(out.encoder->left_distance_m, 0.0025, 1e-12);
            FOGRE_CHECK_NEAR(out.encoder->left_speed_mps, 0.5, 1e-9);
            FOGRE_CHECK_NEAR(out.encoder->right_speed_mps, 0.5, 1e-9);
        }
    }

    // Runtime attaches sensor readings to ObservationBundle and clears on reset.
    {
        struct CaptureAlgorithm : fogrescue::core::IAlgorithm
        {
            bool saw_bundle = false;
            bool has_imu = false;
            bool has_encoder = false;
            std::size_t range_count = 0;

            auto on_init() -> fogrescue::core::AlgorithmStatus override
            {
                return fogrescue::core::AlgorithmStatus::kOk;
            }
            auto on_step(ObservationBundle const& observation, TimeNs)
                -> fogrescue::core::AlgorithmResult override
            {
                saw_bundle = observation.frame.has_value();
                has_imu = observation.imu.has_value();
                has_encoder = observation.encoder.has_value();
                range_count = observation.range_sensors.size();
                fogrescue::core::AlgorithmResult result;
                if (observation.frame) {
                    result.debug = fogrescue::core::make_debug_output(*observation.frame);
                }
                fogrescue::core::AlgorithmCommandIntent command;
                command.speed_mps = 0.5;
                command.steering_kind = SteeringKind::kFrontWheelRad;
                command.steering_value = 0.0;
                result.command = command;
                return result;
            }
            auto on_reset() -> void override {}
            auto on_shutdown() -> void override {}
        } algorithm;

        RuntimeConfig runtime_config;
        runtime_config.session.scene = scene;
        runtime_config.session.physics_step_ns = 10'000'000;
        runtime_config.sensors = make_sensor_config();
        SimulationRuntime runtime(runtime_config, algorithm);
        FOGRE_CHECK(runtime.latest_sensor_output() == nullptr);
        FOGRE_CHECK(runtime.submit_frame(make_frame()) == FrameSubmissionResult::kAccepted);
        FOGRE_CHECK(runtime.step_physics());
        FOGRE_CHECK(algorithm.saw_bundle);
        FOGRE_CHECK(algorithm.has_imu);
        FOGRE_CHECK(algorithm.has_encoder);
        FOGRE_CHECK(algorithm.range_count == 1);
        FOGRE_CHECK(runtime.latest_sensor_output() != nullptr);
        runtime.reset(0);
        FOGRE_CHECK(runtime.latest_sensor_output() == nullptr);
    }

    return fogrescue::test::summary("test_sensors");
}
