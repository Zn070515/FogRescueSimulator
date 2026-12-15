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

    // FRS-27: virtual task/collision uses the VirtualFrame pose contract while
    // physical collisions keep Physical Ground Truth; virtual observed pose is
    // mapped from localization measurements.
    {
        struct NoCommandAlgorithm : IAlgorithm
        {
            auto on_init() -> AlgorithmStatus override
            {
                return AlgorithmStatus::kOk;
            }
            auto on_step(ObservationBundle const&, TimeNs) -> AlgorithmResult override
            {
                return {};
            }
            auto on_reset() -> void override {}
            auto on_shutdown() -> void override {}
        };
        auto make_contract_scene = []() -> std::shared_ptr<SceneDefinition> {
            auto scene = std::make_shared<SceneDefinition>();
            scene->schema_version = 1;
            scene->id = "pose_contract";
            scene->status = "experimental";
            scene->arena_width_m = 4.0;
            scene->arena_height_m = 3.0;
            fogrescue::core::EntityDefinition physical;
            physical.id = "phys_obstacle";
            physical.layer = fogrescue::core::WorldLayer::kPhysical;
            physical.kind = fogrescue::core::EntityKind::kRealObstacle;
            physical.shape = fogrescue::core::EntityShape::kBox;
            physical.placement.position_m = fogrescue::core::Vec3{0.4, 0.4, 0.0};
            physical.extent_x_m = 0.2;
            physical.extent_y_m = 0.2;
            physical.extent_z_m = 0.5;
            physical.collidable = true;
            scene->entities.push_back(physical);
            fogrescue::core::EntityDefinition virt;
            virt.id = "virt_obstacle";
            virt.layer = fogrescue::core::WorldLayer::kVirtual;
            virt.kind = fogrescue::core::EntityKind::kVirtualEntity;
            virt.shape = fogrescue::core::EntityShape::kBox;
            virt.placement.position_m = fogrescue::core::Vec3{0.8, 0.8, 0.0};
            virt.extent_x_m = 0.2;
            virt.extent_y_m = 0.2;
            virt.extent_z_m = 0.5;
            virt.virtual_collidable = true;
            scene->entities.push_back(virt);
            fogrescue::core::EntityDefinition zone;
            zone.id = "zone";
            zone.layer = fogrescue::core::WorldLayer::kVirtual;
            zone.kind = fogrescue::core::EntityKind::kFogZone;
            zone.shape = fogrescue::core::EntityShape::kZone;
            zone.placement.position_m = fogrescue::core::Vec3{0.8, 0.8, 0.0};
            zone.extent_x_m = 0.4;
            zone.extent_y_m = 0.4;
            zone.extent_z_m = 1.0;
            scene->entities.push_back(zone);
            return scene;
        };
        auto make_enter_mission = []() {
            fogrescue::core::MissionDefinition mission;
            mission.schema_version = 1;
            mission.id = "pose_contract_mission";
            mission.status = "experimental";
            fogrescue::core::MissionRule rule;
            rule.id = "enter_zone";
            rule.type = fogrescue::core::MissionRuleType::kEnterZone;
            rule.zone_entity_id = "zone";
            rule.event_label = "entered";
            mission.rules.push_back(rule);
            return mission;
        };
        // Scale 2 mapping: physical (0.4,0.4) -> virtual (0.8,0.8).
        {
            auto scene = make_contract_scene();
            TestVehicleStub vehicle(TestVehicleStubConfig{1.0}, Pose2D{0.4, 0.4, 0.0});
            RuntimeConfig config;
            config.session.scene = scene;
            config.session.physics_step_ns = 10'000'000;
            config.vehicle = &vehicle;
            config.mission = make_enter_mission();
            fogrescue::core::CollisionConfig collisions;
            collisions.enabled = true;
            collisions.vehicle_radius_m = 0.15;
            config.collisions = collisions;
            config.virtual_frame_transform.scale = 2.0;
            config.virtual_task_pose_source =
                fogrescue::core::VirtualTaskPoseSource::kVirtualGroundTruth;
            NoCommandAlgorithm algorithm;
            SimulationRuntime runtime(config, algorithm);
            FOGRE_CHECK(runtime.step_physics());
            const auto snapshot = runtime.current_snapshot();
            FOGRE_CHECK_NEAR(snapshot->physical.vehicle_pose.x_m, 0.4, 1e-12);
            FOGRE_CHECK_NEAR(snapshot->virtual_world.vehicle_pose.ground_truth_pose.x_m, 0.8,
                             1e-12);
            FOGRE_CHECK_NEAR(snapshot->virtual_world.vehicle_pose.ground_truth_pose.y_m, 0.8,
                             1e-12);
            FOGRE_CHECK(!snapshot->virtual_world.vehicle_pose.has_observed_pose);
            FOGRE_CHECK(snapshot->virtual_world.mission_events_recorded >= 1U);
            bool saw_physical = false;
            bool saw_virtual = false;
            for (auto const& event : runtime.collision_events()) {
                if (event.entity_id == "phys_obstacle") {
                    saw_physical = true;
                    FOGRE_CHECK_NEAR(event.vehicle_position_m.x, 0.4, 1e-12);
                } else if (event.entity_id == "virt_obstacle") {
                    saw_virtual = true;
                    FOGRE_CHECK_NEAR(event.vehicle_position_m.x, 0.8, 1e-12);
                    FOGRE_CHECK_NEAR(event.vehicle_position_m.y, 0.8, 1e-12);
                }
            }
            FOGRE_CHECK(saw_physical);
            FOGRE_CHECK(saw_virtual);
        }
        // Virtual observed pose: localization bias shifts task pose into the zone.
        {
            auto scene = make_contract_scene();
            // Move zone to x=1.4 so observed pose (0.4 + bias 1.0) enters it while
            // physical / virtual ground truth (0.4) stays outside.
            scene->entities[2].placement.position_m = fogrescue::core::Vec3{1.4, 0.4, 0.0};
            scene->entities[2].extent_x_m = 0.4;
            scene->entities[2].extent_y_m = 0.4;
            TestVehicleStub vehicle(TestVehicleStubConfig{1.0}, Pose2D{0.4, 0.4, 0.0});
            fogrescue::core::LocalizationConfig localization;
            localization.enabled = true;
            localization.period_ns = 10'000'000;
            localization.latency_ns = 0;
            localization.position_bias_x_m = 1.0;
            RuntimeConfig config;
            config.session.scene = scene;
            config.session.physics_step_ns = 10'000'000;
            config.vehicle = &vehicle;
            config.mission = make_enter_mission();
            config.localization = localization;
            config.virtual_task_pose_source =
                fogrescue::core::VirtualTaskPoseSource::kVirtualObservedPose;
            NoCommandAlgorithm algorithm;
            SimulationRuntime runtime(config, algorithm);
            FOGRE_CHECK(runtime.step_physics());
            const auto snapshot = runtime.current_snapshot();
            const auto& vpose = snapshot->virtual_world.vehicle_pose;
            FOGRE_CHECK_NEAR(vpose.ground_truth_pose.x_m, 0.4, 1e-12);
            FOGRE_CHECK(vpose.has_observed_pose);
            FOGRE_CHECK(vpose.observed_valid);
            FOGRE_CHECK_NEAR(vpose.observed_pose.x_m, 1.4, 1e-9);
            FOGRE_CHECK(vpose.observed_sample_time_ns == 10'000'000);
            FOGRE_CHECK(vpose.observed_source_time_ns == 10'000'000);
            FOGRE_CHECK(snapshot->virtual_world.mission_events_recorded == 1U);

            // Same localization but task source ground truth does not enter zone.
            RuntimeConfig gt_config = config;
            gt_config.virtual_task_pose_source =
                fogrescue::core::VirtualTaskPoseSource::kVirtualGroundTruth;
            TestVehicleStub vehicle2(TestVehicleStubConfig{1.0}, Pose2D{0.4, 0.4, 0.0});
            gt_config.vehicle = &vehicle2;
            SimulationRuntime gt_runtime(gt_config, algorithm);
            FOGRE_CHECK(gt_runtime.step_physics());
            FOGRE_CHECK(gt_runtime.current_snapshot()->virtual_world.mission_events_recorded == 0U);
        }
        // FRS-38: before any valid localization sample, VirtualObservedPose task
        // judgement must follow the configured fallback policy instead of
        // silently using virtual ground truth.
        auto startup_mission_events = [&](fogrescue::core::LocalizationPosePolicy policy) {
            auto scene = make_contract_scene();
            // Move zone to x~2.0 so truth reaches it while initial pose (0,0) is outside.
            scene->entities[2].placement.position_m = fogrescue::core::Vec3{2.0, 0.8, 0.0};
            fogrescue::core::TestPoseProvider vehicle(Pose2D{0.0, 0.0, 0.0});
            vehicle.add_waypoint(10'000'000, Pose2D{2.0, 0.8, 0.0});
            fogrescue::core::LocalizationConfig localization;
            localization.enabled = false;  // configured but no sample yet
            localization.period_ns = 10'000'000;
            RuntimeConfig config;
            config.session.scene = scene;
            config.session.physics_step_ns = 10'000'000;
            config.vehicle = &vehicle;
            config.mission = make_enter_mission();
            config.localization = localization;
            config.virtual_task_pose_source =
                fogrescue::core::VirtualTaskPoseSource::kVirtualObservedPose;
            config.localization_pose_policy = policy;
            NoCommandAlgorithm algo;
            SimulationRuntime runtime(config, algo);
            FOGRE_CHECK(runtime.step_physics());
            const auto snapshot = runtime.current_snapshot();
            FOGRE_CHECK_NEAR(snapshot->physical.vehicle_pose.x_m, 2.0, 1e-12);
            FOGRE_CHECK(!snapshot->virtual_world.vehicle_pose.has_observed_pose);
            return snapshot->virtual_world.mission_events_recorded;
        };
        FOGRE_CHECK(startup_mission_events(fogrescue::core::LocalizationPosePolicy::kHoldLast) ==
                    0U);
        FOGRE_CHECK(startup_mission_events(fogrescue::core::LocalizationPosePolicy::kInitialPose) ==
                    0U);
        FOGRE_CHECK(
            startup_mission_events(fogrescue::core::LocalizationPosePolicy::kInvalidDisplay) == 0U);
        FOGRE_CHECK(startup_mission_events(
                        fogrescue::core::LocalizationPosePolicy::kGroundTruthFallback) >= 1U);
    }

    // FRS-28: fixed-period decision/control tasks and emergency tasks are
    // delivered independently of cameras, but only to algorithms opting in.
    {
        struct TaskRecord
        {
            fogrescue::core::AlgorithmTaskKind kind =
                fogrescue::core::AlgorithmTaskKind::kObservation;
            TimeNs sim_time_ns = 0;
            bool has_imu = false;
        };
        struct TaskAlgorithm : IAlgorithm
        {
            std::vector<TaskRecord> records;
            auto on_init() -> AlgorithmStatus override
            {
                return AlgorithmStatus::kOk;
            }
            auto on_step(ObservationBundle const& observation, TimeNs sim_time_ns)
                -> AlgorithmResult override
            {
                records.push_back(
                    TaskRecord{observation.task_kind, sim_time_ns, observation.imu.has_value()});
                return {};
            }
            auto on_reset() -> void override {}
            auto on_shutdown() -> void override {}
            auto accepts_task_kind(fogrescue::core::AlgorithmTaskKind kind) const noexcept
                -> bool override
            {
                return kind == fogrescue::core::AlgorithmTaskKind::kObservation ||
                       kind == fogrescue::core::AlgorithmTaskKind::kDecision ||
                       kind == fogrescue::core::AlgorithmTaskKind::kControl ||
                       kind == fogrescue::core::AlgorithmTaskKind::kEmergency;
            }
        };
        RuntimeConfig config;
        config.session.scene = make_scene();
        config.session.physics_step_ns = 2'500'000;
        config.sensors = make_imu_config(10'000'000);
        fogrescue::core::MultiRateScheduleConfig schedule;
        schedule.enabled = true;
        schedule.decision_enabled = true;
        schedule.decision_period_ns = 20'000'000;
        schedule.control_enabled = true;
        schedule.control_period_ns = 2'500'000;
        config.multirate = schedule;
        TaskAlgorithm task_algorithm;
        SimulationRuntime runtime(config, task_algorithm);
        FOGRE_CHECK(runtime.decision_task_steps() == 0U);
        FOGRE_CHECK(runtime.control_task_steps() == 0U);
        for (int i = 0; i < 4; ++i) {
            FOGRE_CHECK(runtime.step_physics());
        }
        FOGRE_CHECK(runtime.control_task_steps() == 4U);
        FOGRE_CHECK(runtime.decision_task_steps() == 0U);
        runtime.request_emergency_task();
        FOGRE_CHECK(runtime.step_physics());  // 12.5ms: emergency + control
        FOGRE_CHECK(runtime.emergency_task_steps() == 1U);
        FOGRE_CHECK(runtime.control_task_steps() == 5U);
        for (int i = 0; i < 3; ++i) {
            FOGRE_CHECK(runtime.step_physics());  // up to 20ms
        }
        FOGRE_CHECK(runtime.control_task_steps() == 8U);
        FOGRE_CHECK(runtime.decision_task_steps() == 1U);
        FOGRE_CHECK(runtime.emergency_task_steps() == 1U);
        int decision_calls = 0;
        int control_calls = 0;
        int emergency_calls = 0;
        for (auto const& record : task_algorithm.records) {
            FOGRE_CHECK(record.has_imu);
            if (record.kind == fogrescue::core::AlgorithmTaskKind::kDecision) {
                ++decision_calls;
                FOGRE_CHECK(record.sim_time_ns == 20'000'000);
            } else if (record.kind == fogrescue::core::AlgorithmTaskKind::kControl) {
                ++control_calls;
            } else if (record.kind == fogrescue::core::AlgorithmTaskKind::kEmergency) {
                ++emergency_calls;
                FOGRE_CHECK(record.sim_time_ns == 12'500'000);
            }
        }
        FOGRE_CHECK(decision_calls == 1);
        FOGRE_CHECK(control_calls == 8);
        FOGRE_CHECK(emergency_calls == 1);
        runtime.reset(0);
        task_algorithm.records.clear();
        FOGRE_CHECK(runtime.decision_task_steps() == 0U);
        FOGRE_CHECK(runtime.control_task_steps() == 0U);
        FOGRE_CHECK(runtime.emergency_task_steps() == 0U);

        // Legacy algorithm without opt-in receives no decision/control task calls.
        CaptureAlgorithm legacy;
        RuntimeConfig legacy_config = config;
        SimulationRuntime legacy_runtime(legacy_config, legacy);
        for (int i = 0; i < 8; ++i) {
            FOGRE_CHECK(legacy_runtime.step_physics());
        }
        FOGRE_CHECK(legacy.calls.empty());
        FOGRE_CHECK(legacy_runtime.decision_task_steps() == 0U);
        FOGRE_CHECK(legacy_runtime.control_task_steps() == 0U);
    }

    // FRS-47: Invalid Display no longer suppresses all mission updates; timeout
    // rules still fire while virtual zone observations are unavailable.
    {
        CaptureAlgorithm algorithm;
        RuntimeConfig config;
        config.session.scene = make_scene();
        config.session.physics_step_ns = 5'000'000;
        config.virtual_task_pose_source =
            fogrescue::core::VirtualTaskPoseSource::kVirtualObservedPose;
        config.localization_pose_policy = fogrescue::core::LocalizationPosePolicy::kInvalidDisplay;
        fogrescue::core::LocalizationConfig localization;
        localization.enabled = true;
        localization.period_ns = 20'000'000;
        localization.latency_ns = 0;
        localization.dropout_probability = 1.0;
        config.localization = localization;
        fogrescue::core::MissionDefinition mission;
        mission.schema_version = 1;
        mission.id = "invalid_display_timeout";
        mission.status = "experimental";
        fogrescue::core::MissionRule timeout;
        timeout.id = "timeout";
        timeout.type = fogrescue::core::MissionRuleType::kTimeout;
        timeout.duration_ns = 100'000'000;
        mission.rules.push_back(timeout);
        config.mission = mission;
        SimulationRuntime runtime(config, algorithm);
        for (int i = 0; i < 25; ++i) {
            FOGRE_CHECK(runtime.step_physics());
        }
        FOGRE_CHECK(runtime.mission_events_recorded() >= 1U);
        FOGRE_CHECK(runtime.mission_engine() != nullptr);
        if (runtime.mission_engine() != nullptr) {
            FOGRE_CHECK(runtime.mission_engine()->total_events() >= 1U);
        }
    }

    return fogrescue::test::summary("test_runtime_control");
}
