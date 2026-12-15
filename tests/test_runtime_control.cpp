// Sprint III runtime invariants: multi-rate sensor-triggered algorithm steps,
// cached sensor delivery across non-sampling steps, controller epoch isolation
// and explicit control handoff behavior.
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "check.hpp"
#include "fogrescue/core/runtime.hpp"
#include "fogrescue/core/vehicle.hpp"

using fogrescue::core::AlgorithmCommandIntent;
using fogrescue::core::AlgorithmResult;
using fogrescue::core::AlgorithmStatus;
using fogrescue::core::Frame;
using fogrescue::core::FrameSubmissionResult;
using fogrescue::core::IAlgorithm;
using fogrescue::core::ObservationBundle;
using fogrescue::core::ObservationSource;
using fogrescue::core::PixelFormat;
using fogrescue::core::Pose2D;
using fogrescue::core::RuntimeConfig;
using fogrescue::core::SceneDefinition;
using fogrescue::core::SensorSuiteConfig;
using fogrescue::core::SimulationRuntime;
using fogrescue::core::SteeringKind;
using fogrescue::core::TestVehicleStub;
using fogrescue::core::TestVehicleStubConfig;
using fogrescue::core::TimeNs;

namespace {

Frame make_frame(std::uint64_t id, std::uint64_t generation, TimeNs time_ns)
{
    return Frame(1, id, generation, time_ns, time_ns, ObservationSource::kVirtualCamera, 2, 2,
                 PixelFormat::kGray8, std::vector<std::uint8_t>{1, 2, 3, 4});
}

struct CaptureAlgorithm : IAlgorithm
{
    struct Call
    {
        bool has_frame = false;
        bool has_imu = false;
        TimeNs imu_sample_time_ns = 0;
    };
    std::vector<Call> calls;
    double command_speed = 0.0;

    auto on_init() -> AlgorithmStatus override
    {
        return AlgorithmStatus::kOk;
    }
    auto on_step(ObservationBundle const& observation, TimeNs) -> AlgorithmResult override
    {
        Call call;
        call.has_frame = observation.frame.has_value();
        call.has_imu = observation.imu.has_value();
        if (observation.imu) {
            call.imu_sample_time_ns = observation.imu->sample_time_ns;
        }
        calls.push_back(call);
        AlgorithmResult result;
        if (observation.frame) {
            result.debug = fogrescue::core::make_debug_output(*observation.frame);
        }
        AlgorithmCommandIntent command;
        command.speed_mps = command_speed;
        command.steering_kind = SteeringKind::kFrontWheelRad;
        command.steering_value = 0.0;
        result.command = command;
        return result;
    }
    auto on_reset() -> void override {}
    auto on_shutdown() -> void override {}
};

auto make_scene() -> std::shared_ptr<SceneDefinition>
{
    auto scene = std::make_shared<SceneDefinition>();
    scene->schema_version = 1;
    scene->id = "runtime_control";
    scene->status = "experimental";
    scene->arena_width_m = 4.0;
    scene->arena_height_m = 2.4;
    return scene;
}

auto make_imu_config(TimeNs period_ns) -> SensorSuiteConfig
{
    SensorSuiteConfig config;
    config.imu.enabled = true;
    config.imu.period_ns = period_ns;
    return config;
}

}  // namespace

int main()
{
    // Sensor-triggered algorithm scheduling without any camera frames.
    {
        CaptureAlgorithm algorithm;
        RuntimeConfig config;
        config.session.scene = make_scene();
        config.session.physics_step_ns = 2'500'000;
        config.sensors = make_imu_config(10'000'000);
        config.sensor_triggered_algorithm = true;
        SimulationRuntime runtime(config, algorithm);
        for (int i = 0; i < 8; ++i) {
            FOGRE_CHECK(runtime.step_physics());
        }
        FOGRE_CHECK(!algorithm.calls.empty());
        FOGRE_CHECK(runtime.sensor_triggered_algorithm_steps() == algorithm.calls.size());
        for (auto const& call : algorithm.calls) {
            FOGRE_CHECK(!call.has_frame);
            FOGRE_CHECK(call.has_imu);
        }
        FOGRE_CHECK(!runtime.debug_outputs().empty());
        if (!runtime.debug_outputs().empty()) {
            FOGRE_CHECK(runtime.debug_outputs().back().session_generation == runtime.generation());
        }
        // Samples due at 2.5ms (initial), 10ms and 20ms.
        FOGRE_CHECK(algorithm.calls.size() == 3U);
        if (algorithm.calls.size() == 3U) {
            FOGRE_CHECK(algorithm.calls[0].imu_sample_time_ns == 2'500'000);
            FOGRE_CHECK(algorithm.calls[1].imu_sample_time_ns == 10'000'000);
            FOGRE_CHECK(algorithm.calls[2].imu_sample_time_ns == 20'000'000);
        }
    }

    // Without the multi-rate flag, no frame means no algorithm invocation.
    {
        CaptureAlgorithm algorithm;
        RuntimeConfig config;
        config.session.scene = make_scene();
        config.session.physics_step_ns = 2'500'000;
        config.sensors = make_imu_config(10'000'000);
        SimulationRuntime runtime(config, algorithm);
        for (int i = 0; i < 8; ++i) {
            FOGRE_CHECK(runtime.step_physics());
        }
        FOGRE_CHECK(algorithm.calls.empty());
        FOGRE_CHECK(runtime.sensor_triggered_algorithm_steps() == 0U);
    }

    // Latest sensor cache survives non-sampling physics steps: a frame delivered
    // at 5ms still carries the IMU sample produced at 2.5ms (period 20ms).
    {
        CaptureAlgorithm algorithm;
        RuntimeConfig config;
        config.session.scene = make_scene();
        config.session.physics_step_ns = 2'500'000;
        config.sensors = make_imu_config(20'000'000);
        SimulationRuntime runtime(config, algorithm);
        FOGRE_CHECK(runtime.step_physics());  // 2.5ms: initial IMU sample produced
        FOGRE_CHECK(runtime.latest_sensor_output() != nullptr);
        const TimeNs sample_time =
            runtime.latest_sensor_output() != nullptr && runtime.latest_sensor_output()->imu
                ? runtime.latest_sensor_output()->imu->sample_time_ns
                : -1;
        FOGRE_CHECK(sample_time == 2'500'000);
        FOGRE_CHECK(runtime.submit_frame(make_frame(1, runtime.generation(), 5'000'000)) ==
                    FrameSubmissionResult::kAccepted);
        FOGRE_CHECK(runtime.step_physics());  // 5ms: no new IMU sample due
        FOGRE_CHECK(runtime.latest_sensor_output() != nullptr);
        if (runtime.latest_sensor_output() != nullptr && runtime.latest_sensor_output()->imu) {
            FOGRE_CHECK(runtime.latest_sensor_output()->imu->sample_time_ns == 2'500'000);
            FOGRE_CHECK(!runtime.latest_sensor_output()->imu_fresh);
        }
        FOGRE_CHECK(algorithm.calls.size() == 1U);
        if (algorithm.calls.size() == 1U) {
            FOGRE_CHECK(algorithm.calls[0].has_frame);
            FOGRE_CHECK(algorithm.calls[0].has_imu);
            FOGRE_CHECK(algorithm.calls[0].imu_sample_time_ns == 2'500'000);
        }
    }

    // Controller epoch change discards queued old commands and applies explicit
    // stop (default) instead of inheriting the previous controller output.
    {
        CaptureAlgorithm algorithm;
        algorithm.command_speed = 1.0;
        TestVehicleStub vehicle(TestVehicleStubConfig{1.0}, Pose2D{0.0, 0.0, 0.0});
        std::uint64_t epoch = 0;
        RuntimeConfig config;
        config.session.scene = make_scene();
        config.session.physics_step_ns = 10'000'000;
        config.vehicle = &vehicle;
        config.command.base_delay_ns = 20'000'000;
        config.algorithm_epoch_provider = [&]() { return epoch; };
        config.control_handoff = fogrescue::core::ControlHandoffBehavior::kStop;
        SimulationRuntime runtime(config, algorithm);
        FOGRE_CHECK(runtime.submit_frame(make_frame(1, 1, 0)) == FrameSubmissionResult::kAccepted);
        FOGRE_CHECK(runtime.step_physics());  // algorithm result queued for 30ms
        FOGRE_CHECK(runtime.command_pending_count() == 1U);
        FOGRE_CHECK(!runtime.active_vehicle_command().has_value());
        epoch = 1;
        FOGRE_CHECK(runtime.step_physics());  // 20ms: epoch sync drops pending command
        FOGRE_CHECK(runtime.control_handoffs() == 1U);
        FOGRE_CHECK(runtime.algorithm_epoch() == 1U);
        FOGRE_CHECK(runtime.command_pending_count() == 0U);
        FOGRE_CHECK(runtime.active_vehicle_command().has_value());
        if (runtime.active_vehicle_command().has_value()) {
            FOGRE_CHECK(runtime.active_vehicle_command()->effective_speed_mps == 0.0);
            FOGRE_CHECK(runtime.active_vehicle_command()->effective_steering_value == 0.0);
        }
        for (int i = 0; i < 4; ++i) {
            FOGRE_CHECK(runtime.step_physics());
        }
        FOGRE_CHECK(runtime.effective_commands().empty());
        FOGRE_CHECK_NEAR(runtime.current_snapshot()->physical.vehicle_pose.x_m, 0.0, 1e-12);
    }

    // Explicit kHold keeps the currently active command after epoch change.
    {
        CaptureAlgorithm algorithm;
        algorithm.command_speed = 1.0;
        TestVehicleStub vehicle(TestVehicleStubConfig{1.0}, Pose2D{0.0, 0.0, 0.0});
        std::uint64_t epoch = 0;
        RuntimeConfig config;
        config.session.scene = make_scene();
        config.session.physics_step_ns = 10'000'000;
        config.vehicle = &vehicle;
        config.command.base_delay_ns = 0;
        config.algorithm_epoch_provider = [&]() { return epoch; };
        config.control_handoff = fogrescue::core::ControlHandoffBehavior::kHold;
        SimulationRuntime runtime(config, algorithm);
        FOGRE_CHECK(runtime.submit_frame(make_frame(1, 1, 0)) == FrameSubmissionResult::kAccepted);
        FOGRE_CHECK(runtime.step_physics());
        FOGRE_CHECK(runtime.active_vehicle_command().has_value());
        if (runtime.active_vehicle_command().has_value()) {
            FOGRE_CHECK_NEAR(runtime.active_vehicle_command()->effective_speed_mps, 1.0, 1e-12);
        }
        epoch = 1;
        FOGRE_CHECK(runtime.step_physics());
        FOGRE_CHECK(runtime.control_handoffs() == 1U);
        FOGRE_CHECK(runtime.active_vehicle_command().has_value());
        if (runtime.active_vehicle_command().has_value()) {
            FOGRE_CHECK_NEAR(runtime.active_vehicle_command()->effective_speed_mps, 1.0, 1e-12);
        }
    }

    // Epoch change clears pending target-timing results before they can apply.
    {
        CaptureAlgorithm algorithm;
        algorithm.command_speed = 1.0;
        std::uint64_t epoch = 0;
        RuntimeConfig config;
        config.session.scene = make_scene();
        config.session.physics_step_ns = 10'000'000;
        config.command.base_delay_ns = 0;
        fogrescue::core::TargetTimingConfig timing;
        timing.enabled = true;
        timing.service_time_ns = 20'000'000;
        timing.realtime = false;
        config.target_timing = timing;
        config.algorithm_epoch_provider = [&]() { return epoch; };
        SimulationRuntime runtime(config, algorithm);
        FOGRE_CHECK(runtime.submit_frame(make_frame(1, 1, 0)) == FrameSubmissionResult::kAccepted);
        FOGRE_CHECK(runtime.step_physics());  // result pending in target timing model
        FOGRE_CHECK(runtime.effective_commands().empty());
        epoch = 1;
        for (int i = 0; i < 5; ++i) {
            FOGRE_CHECK(runtime.step_physics());
        }
        FOGRE_CHECK(runtime.control_handoffs() == 1U);
        FOGRE_CHECK(runtime.effective_commands().empty());
    }

    return fogrescue::test::summary("test_runtime_control");
}
