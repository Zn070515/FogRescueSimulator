#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <nlohmann/json.hpp>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "check.hpp"
#include "fogrescue/core/camera.hpp"
#include "fogrescue/core/observation.hpp"
#include "fogrescue/core/runtime.hpp"
#include "fogrescue/core/scene.hpp"
#include "fogrescue/core/vehicle.hpp"
#include "fogrescue/core/vehicle_camera.hpp"
#include "fogrescue/core/workbench.hpp"

using fogrescue::core::AlgorithmResult;
using fogrescue::core::AlgorithmStatus;
using fogrescue::core::AppliedCommand;
using fogrescue::core::camera_pose_from_vehicle_pose;
using fogrescue::core::CameraIntrinsics;
using fogrescue::core::CameraPose;
using fogrescue::core::ExperimentalKinematicVehicleConfig;
using fogrescue::core::ExperimentalKinematicVehicleModel;
using fogrescue::core::Frame;
using fogrescue::core::FrameSubmissionResult;
using fogrescue::core::IAlgorithm;
using fogrescue::core::load_scene_from_file;
using fogrescue::core::ObservationBundle;
using fogrescue::core::ObservationSource;
using fogrescue::core::PinholeCamera;
using fogrescue::core::PixelFormat;
using fogrescue::core::Pose2D;
using fogrescue::core::RuntimeConfig;
using fogrescue::core::SceneDefinition;
using fogrescue::core::SimulationRuntime;
using fogrescue::core::SteeringKind;
using fogrescue::core::TestPoseProvider;
using fogrescue::core::TestVehicleStub;
using fogrescue::core::TestVehicleStubConfig;
using fogrescue::core::TimeNs;
using fogrescue::core::Vec3;
using fogrescue::core::VehicleCameraMount;
using fogrescue::core::WorkbenchConfig;
using fogrescue::core::WorkbenchController;

namespace {

class CommandingAlgorithm : public IAlgorithm
{
   public:
    double speed_mps = 1.0;

    auto on_init() -> AlgorithmStatus override
    {
        return AlgorithmStatus::kOk;
    }
    auto on_step(ObservationBundle const& observation, TimeNs) -> AlgorithmResult override
    {
        AlgorithmResult result;
        if (!observation.frame) {
            result.debug.texts.push_back("no_frame");
            return result;
        }
        result.debug = fogrescue::core::make_debug_output(*observation.frame);
        fogrescue::core::AlgorithmCommandIntent intent;
        intent.speed_mps = speed_mps;
        intent.steering_kind = SteeringKind::kFrontWheelRad;
        intent.steering_value = 0.25;
        result.command = intent;
        return result;
    }
    auto on_reset() -> void override {}
    auto on_shutdown() -> void override {}
};

class SequenceAlgorithm : public IAlgorithm
{
   public:
    explicit SequenceAlgorithm(std::vector<double> speeds) : speeds_(std::move(speeds)) {}

    auto on_init() -> AlgorithmStatus override
    {
        return AlgorithmStatus::kOk;
    }
    auto on_step(ObservationBundle const& observation, TimeNs) -> AlgorithmResult override
    {
        AlgorithmResult result;
        if (!observation.frame) {
            result.debug.texts.push_back("no_frame");
            return result;
        }
        result.debug = fogrescue::core::make_debug_output(*observation.frame);
        const double speed =
            speeds_.empty() ? 0.0 : speeds_[std::min(call_index_, speeds_.size() - 1U)];
        ++call_index_;
        fogrescue::core::AlgorithmCommandIntent intent;
        intent.speed_mps = speed;
        intent.steering_kind = SteeringKind::kFrontWheelRad;
        intent.steering_value = 0.0;
        result.command = intent;
        return result;
    }
    auto on_reset() -> void override
    {
        call_index_ = 0;
    }
    auto on_shutdown() -> void override {}

   private:
    std::vector<double> speeds_;
    std::size_t call_index_ = 0;
};

auto make_frame(std::uint64_t generation, TimeNs capture_time_ns, std::uint64_t frame_id = 1)
    -> Frame
{
    std::vector<std::uint8_t> pixels(4U * 3U * 3U, 128U);
    return Frame(1, frame_id, generation, capture_time_ns, capture_time_ns,
                 ObservationSource::kVirtualCamera, 4, 3, PixelFormat::kRgb8, std::move(pixels));
}

auto make_command(std::uint64_t sequence, double speed, double steering,
                  std::uint64_t generation = 1) -> AppliedCommand
{
    AppliedCommand command;
    command.steering_kind = SteeringKind::kFrontWheelRad;
    command.command_sequence = sequence;
    command.session_generation = generation;
    command.issued_time_ns = 0;
    command.target_effective_time_ns = 0;
    command.actual_effective_time_ns = 0;
    command.original_speed_mps = speed;
    command.original_steering_value = steering;
    command.effective_speed_mps = speed;
    command.effective_steering_value = steering;
    return command;
}

auto close_to(double a, double b, double eps = 1e-9) -> bool
{
    return std::fabs(a - b) <= eps;
}

void test_pose_provider()
{
    TestPoseProvider provider(Pose2D{1.0, 2.0, 0.5});
    FOGRE_CHECK(provider.model_id() == "TestPoseProvider");
    FOGRE_CHECK(provider.calibration_status() == "UNCALIBRATED_TEST_POSE_PROVIDER");
    FOGRE_CHECK(!provider.is_calibrated());
    FOGRE_CHECK(provider.waypoints().empty());
    FOGRE_CHECK(close_to(provider.pose_at(0).x_m, 1.0));

    // Out-of-order insertions are sorted by time; equal times keep insertion order.
    provider.add_waypoint(2'000'000'000, Pose2D{5.0, 2.0, 0.0});
    provider.add_waypoint(0, Pose2D{1.0, 2.0, 0.1});
    provider.add_waypoint(1'000'000'000, Pose2D{3.0, 4.0, 0.2});
    provider.add_waypoint(2'000'000'000, Pose2D{6.0, 2.0, 0.0});
    FOGRE_CHECK(provider.waypoints().size() == 4);
    FOGRE_CHECK(provider.waypoints()[2].time_ns == 2'000'000'000);
    FOGRE_CHECK(close_to(provider.pose_at(500'000'000).x_m, 1.0));
    FOGRE_CHECK(close_to(provider.pose_at(1'500'000'000).x_m, 3.0));
    FOGRE_CHECK(close_to(provider.pose_at(2'000'000'000).x_m, 6.0));
    FOGRE_CHECK(close_to(provider.pose_at(9'000'000'000).x_m, 6.0));

    bool threw = false;
    try {
        provider.add_waypoint(-1, Pose2D{});
    } catch (std::invalid_argument const&) {
        threw = true;
    }
    FOGRE_CHECK(threw);

    Pose2D pose{9.0, 9.0, 0.0};
    provider.on_reset(pose);
    FOGRE_CHECK(close_to(pose.x_m, 1.0));
    FOGRE_CHECK(close_to(pose.y_m, 2.0));
    FOGRE_CHECK(close_to(pose.yaw_rad, 0.5));
    provider.step(1'500'000'000, 100'000'000, std::nullopt, pose);
    FOGRE_CHECK(close_to(pose.x_m, 3.0));
    FOGRE_CHECK(close_to(pose.y_m, 4.0));
}

void test_vehicle_stub()
{
    TestVehicleStubConfig stub_config;
    stub_config.test_speed_scale = 1.0;
    TestVehicleStub stub(stub_config, Pose2D{1.0, 2.0, 0.1});
    FOGRE_CHECK(stub.model_id() == "TestVehicleStub");
    FOGRE_CHECK(stub.calibration_status() == "UNCALIBRATED_NON_PHYSICAL_TEST_STUB");
    FOGRE_CHECK(!stub.is_calibrated());
    FOGRE_CHECK(!stub.last_command().has_value());

    bool bad_config_threw = false;
    try {
        TestVehicleStubConfig bad;
        bad.test_speed_scale = std::numeric_limits<double>::quiet_NaN();
        TestVehicleStub invalid(bad);
    } catch (std::invalid_argument const&) {
        bad_config_threw = true;
    }
    FOGRE_CHECK(bad_config_threw);

    Pose2D pose{0.0, 0.0, 0.0};
    stub.step(0, 100'000'000, std::nullopt, pose);
    FOGRE_CHECK(close_to(pose.x_m, 0.0));

    const AppliedCommand command = make_command(1, 2.0, 0.3);
    stub.step(100'000'000, 500'000'000, command, pose);
    FOGRE_CHECK(close_to(pose.x_m, 1.0));
    FOGRE_CHECK(close_to(pose.y_m, 0.0));
    FOGRE_CHECK(stub.last_command().has_value());
    FOGRE_CHECK(stub.last_command()->command_sequence == 1);

    // Sample-and-hold command persists when no new command arrives.
    stub.step(600'000'000, 250'000'000, std::nullopt, pose);
    FOGRE_CHECK(close_to(pose.x_m, 1.5));

    // Heading is used; steering value is explicitly ignored by this test stub.
    Pose2D turned{0.0, 0.0, std::acos(-1.0) / 2.0};
    TestVehicleStub stub_a(stub_config);
    TestVehicleStub stub_b(stub_config);
    stub_a.step(0, 1'000'000'000, make_command(1, 1.0, 0.0), turned);
    FOGRE_CHECK(close_to(turned.x_m, 0.0, 1e-9));
    FOGRE_CHECK(close_to(turned.y_m, 1.0, 1e-9));
    Pose2D other_steer{0.0, 0.0, std::acos(-1.0) / 2.0};
    stub_b.step(0, 1'000'000'000, make_command(1, 1.0, 5.0), other_steer);
    FOGRE_CHECK(close_to(other_steer.y_m, 1.0, 1e-9));

    // Scale is explicit test-only.
    TestVehicleStubConfig double_config;
    double_config.test_speed_scale = 2.0;
    TestVehicleStub doubled(double_config);
    Pose2D doubled_pose{};
    doubled.step(0, 1'000'000'000, make_command(1, 1.0, 0.0), doubled_pose);
    FOGRE_CHECK(close_to(doubled_pose.x_m, 2.0));

    stub.on_reset(pose);
    FOGRE_CHECK(close_to(pose.x_m, 1.0));
    FOGRE_CHECK(close_to(pose.y_m, 2.0));
    FOGRE_CHECK(close_to(pose.yaw_rad, 0.1));
    FOGRE_CHECK(!stub.last_command().has_value());
}

void test_runtime_vehicle_integration(SceneDefinition const& scene)
{
    TestVehicleStubConfig stub_config;
    stub_config.test_speed_scale = 1.0;
    TestVehicleStub stub(stub_config, Pose2D{0.0, 0.0, 0.0});
    CommandingAlgorithm algorithm;
    algorithm.speed_mps = 1.0;

    RuntimeConfig config;
    config.session.scene = std::make_shared<SceneDefinition>(scene);
    config.session.physics_step_ns = 100'000'000;  // 0.1 s
    config.observation.base_delay_ns = 0;
    config.command.base_delay_ns = 0;
    config.vehicle = &stub;

    SimulationRuntime runtime(config, algorithm);
    FOGRE_CHECK(runtime.vehicle_model() == &stub);
    FOGRE_CHECK(!runtime.vehicle_calibrated());
    FOGRE_CHECK(close_to(runtime.current_snapshot()->physical.vehicle_pose.x_m, 0.0));

    FOGRE_CHECK(runtime.submit_frame(make_frame(runtime.generation(), 0)) ==
                FrameSubmissionResult::kAccepted);
    FOGRE_CHECK(runtime.step_physics());
    FOGRE_CHECK(runtime.effective_commands().size() == 1);
    FOGRE_CHECK(runtime.active_vehicle_command().has_value());
    FOGRE_CHECK(runtime.active_vehicle_command()->command_sequence == 1);
    // The command becomes effective at t=0.1 s AFTER [0, 0.1) was integrated:
    // it must not move the vehicle into the past.
    FOGRE_CHECK(close_to(runtime.current_snapshot()->physical.vehicle_pose.x_m, 0.0, 1e-9));

    // Active effective command is used for the next interval [0.1, 0.2).
    FOGRE_CHECK(runtime.step_physics());
    FOGRE_CHECK(close_to(runtime.current_snapshot()->physical.vehicle_pose.x_m, 0.1, 1e-6));
    FOGRE_CHECK(runtime.step_physics());
    FOGRE_CHECK(close_to(runtime.current_snapshot()->physical.vehicle_pose.x_m, 0.2, 1e-6));

    // Reset restores initial pose and clears active commands for the new generation.
    runtime.reset(0);
    FOGRE_CHECK(runtime.generation() == 2);
    FOGRE_CHECK(!runtime.active_vehicle_command().has_value());
    FOGRE_CHECK(close_to(runtime.current_snapshot()->physical.vehicle_pose.x_m, 0.0));
    FOGRE_CHECK(runtime.step_physics());
    FOGRE_CHECK(close_to(runtime.current_snapshot()->physical.vehicle_pose.x_m, 0.0));

    // TestPoseProvider scripted poses drive the snapshot without physics claims.
    TestPoseProvider provider;
    provider.add_waypoint(1'000'000'000, Pose2D{2.0, 3.0, 1.0});
    RuntimeConfig provider_config;
    provider_config.session.scene = std::make_shared<SceneDefinition>(scene);
    provider_config.session.physics_step_ns = 500'000'000;
    provider_config.vehicle = &provider;
    CommandingAlgorithm idle_algorithm;
    SimulationRuntime provider_runtime(provider_config, idle_algorithm);
    FOGRE_CHECK(provider_runtime.vehicle_model() == &provider);
    FOGRE_CHECK(!provider_runtime.vehicle_calibrated());
    FOGRE_CHECK(provider_runtime.step_physics());
    FOGRE_CHECK(close_to(provider_runtime.current_snapshot()->physical.vehicle_pose.x_m, 0.0));
    FOGRE_CHECK(provider_runtime.step_physics());
    const auto snapshot = provider_runtime.current_snapshot();
    FOGRE_CHECK(close_to(snapshot->physical.vehicle_pose.x_m, 2.0));
    FOGRE_CHECK(close_to(snapshot->physical.vehicle_pose.y_m, 3.0));
    FOGRE_CHECK(close_to(snapshot->physical.vehicle_pose.yaw_rad, 1.0));
    provider_runtime.reset(0);
    FOGRE_CHECK(close_to(provider_runtime.current_snapshot()->physical.vehicle_pose.x_m, 0.0));
}

void test_command_timing_boundaries(SceneDefinition const& scene)
{
    auto base_config = [&](TimeNs step_ns, fogrescue::core::DurationNs command_delay_ns,
                           TestVehicleStub* vehicle) {
        RuntimeConfig config;
        config.session.scene = std::make_shared<SceneDefinition>(scene);
        config.session.physics_step_ns = step_ns;
        config.observation.base_delay_ns = 0;
        config.command.base_delay_ns = command_delay_ns;
        config.vehicle = vehicle;
        return config;
    };
    constexpr TimeNs kStep = 10'000'000;

    // Zero-delay command effective at t=10 ms applies only to [10, 20) ms.
    {
        TestVehicleStub stub(TestVehicleStubConfig{}, Pose2D{});
        SequenceAlgorithm algorithm({2.0});
        RuntimeConfig config = base_config(kStep, 0, &stub);
        SimulationRuntime runtime(config, algorithm);
        FOGRE_CHECK(runtime.submit_frame(make_frame(runtime.generation(), 0)) ==
                    FrameSubmissionResult::kAccepted);
        FOGRE_CHECK(runtime.step_physics());
        FOGRE_CHECK(close_to(runtime.current_snapshot()->physical.vehicle_pose.x_m, 0.0));
        FOGRE_CHECK(runtime.effective_commands().size() == 1);
        FOGRE_CHECK(runtime.effective_commands()[0].actual_effective_time_ns == 10'000'000);
        FOGRE_CHECK(runtime.step_physics());
        FOGRE_CHECK(close_to(runtime.current_snapshot()->physical.vehicle_pose.x_m, 0.02, 1e-6));
    }

    // Non-zero command delay: issued at 10 ms, effective 40 ms, moves only [40, 50).
    {
        TestVehicleStub stub(TestVehicleStubConfig{}, Pose2D{});
        SequenceAlgorithm algorithm({2.0});
        RuntimeConfig config = base_config(kStep, 30'000'000, &stub);
        SimulationRuntime runtime(config, algorithm);
        FOGRE_CHECK(runtime.submit_frame(make_frame(runtime.generation(), 0)) ==
                    FrameSubmissionResult::kAccepted);
        FOGRE_CHECK(runtime.step_physics());  // t=10 ms: frame delivered, command issued
        FOGRE_CHECK(runtime.effective_commands().empty());
        FOGRE_CHECK(runtime.step_physics());  // t=20 ms
        FOGRE_CHECK(runtime.step_physics());  // t=30 ms
        FOGRE_CHECK(close_to(runtime.current_snapshot()->physical.vehicle_pose.x_m, 0.0));
        FOGRE_CHECK(runtime.effective_commands().empty());
        FOGRE_CHECK(runtime.step_physics());  // t=40 ms: command effective at end of step
        FOGRE_CHECK(runtime.effective_commands().size() == 1);
        FOGRE_CHECK(runtime.effective_commands()[0].issued_time_ns == 10'000'000);
        FOGRE_CHECK(runtime.effective_commands()[0].target_effective_time_ns == 40'000'000);
        FOGRE_CHECK(runtime.effective_commands()[0].actual_effective_time_ns == 40'000'000);
        FOGRE_CHECK(close_to(runtime.current_snapshot()->physical.vehicle_pose.x_m, 0.0));
        FOGRE_CHECK(runtime.step_physics());  // t=50 ms: integrates [40, 50)
        FOGRE_CHECK(close_to(runtime.current_snapshot()->physical.vehicle_pose.x_m, 0.02, 1e-6));
    }

    // Same-timestamp multiple commands (last wins), stop command, reverse boundary.
    {
        TestVehicleStub stub(TestVehicleStubConfig{}, Pose2D{});
        SequenceAlgorithm algorithm({2.0, 0.0, -1.0});
        RuntimeConfig config = base_config(kStep, 0, &stub);
        SimulationRuntime runtime(config, algorithm);
        FOGRE_CHECK(runtime.submit_frame(make_frame(runtime.generation(), 0, 1)) ==
                    FrameSubmissionResult::kAccepted);
        FOGRE_CHECK(runtime.submit_frame(make_frame(runtime.generation(), 0, 2)) ==
                    FrameSubmissionResult::kAccepted);
        FOGRE_CHECK(runtime.step_physics());  // t=10 ms: two commands due at same time
        FOGRE_CHECK(runtime.effective_commands().size() == 2);
        FOGRE_CHECK(runtime.effective_commands()[0].command_sequence == 1);
        FOGRE_CHECK(runtime.effective_commands()[1].command_sequence == 2);
        FOGRE_CHECK(runtime.active_vehicle_command().has_value());
        FOGRE_CHECK(runtime.active_vehicle_command()->command_sequence == 2);
        FOGRE_CHECK(close_to(runtime.active_vehicle_command()->effective_speed_mps, 0.0));
        FOGRE_CHECK(close_to(runtime.current_snapshot()->physical.vehicle_pose.x_m, 0.0));
        FOGRE_CHECK(runtime.step_physics());  // t=20 ms: stop command -> no motion
        FOGRE_CHECK(close_to(runtime.current_snapshot()->physical.vehicle_pose.x_m, 0.0));
        FOGRE_CHECK(runtime.submit_frame(make_frame(runtime.generation(), 20'000'000, 3)) ==
                    FrameSubmissionResult::kAccepted);
        FOGRE_CHECK(runtime.step_physics());  // t=30 ms: frame delivered, reverse issued
        FOGRE_CHECK(runtime.effective_commands().size() == 3);
        FOGRE_CHECK(close_to(runtime.active_vehicle_command()->effective_speed_mps, -1.0));
        FOGRE_CHECK(close_to(runtime.current_snapshot()->physical.vehicle_pose.x_m, 0.0));
        FOGRE_CHECK(runtime.step_physics());  // t=40 ms: integrate reverse [30, 40)
        FOGRE_CHECK(close_to(runtime.current_snapshot()->physical.vehicle_pose.x_m, -0.01, 1e-6));
    }

    // NaN command is rejected and does not poison vehicle pose; next valid command works.
    {
        TestVehicleStub stub(TestVehicleStubConfig{}, Pose2D{});
        SequenceAlgorithm algorithm({std::numeric_limits<double>::quiet_NaN(), 1.0});
        RuntimeConfig config = base_config(kStep, 0, &stub);
        SimulationRuntime runtime(config, algorithm);
        FOGRE_CHECK(runtime.submit_frame(make_frame(runtime.generation(), 0)) ==
                    FrameSubmissionResult::kAccepted);
        FOGRE_CHECK(runtime.step_physics());  // t=10 ms: invalid command rejected
        FOGRE_CHECK(runtime.effective_commands().empty());
        FOGRE_CHECK(!runtime.active_vehicle_command().has_value());
        FOGRE_CHECK(runtime.command_invalid_rejected_count() == 1);
        FOGRE_CHECK(runtime.error_count() == 1);
        FOGRE_CHECK(close_to(runtime.current_snapshot()->physical.vehicle_pose.x_m, 0.0));
        FOGRE_CHECK(runtime.submit_frame(make_frame(runtime.generation(), 10'000'000, 2)) ==
                    FrameSubmissionResult::kAccepted);
        FOGRE_CHECK(runtime.step_physics());  // t=20 ms: valid command issued/collected
        FOGRE_CHECK(runtime.effective_commands().size() == 1);
        FOGRE_CHECK(close_to(runtime.current_snapshot()->physical.vehicle_pose.x_m, 0.0));
        FOGRE_CHECK(runtime.step_physics());  // t=30 ms: valid command moves
        FOGRE_CHECK(close_to(runtime.current_snapshot()->physical.vehicle_pose.x_m, 0.01, 1e-6));
    }
}

void test_vehicle_camera_mapping()
{
    const CameraIntrinsics intrinsics = CameraIntrinsics::from_fov(320, 240, 60.0);
    const VehicleCameraMount mount;
    const CameraPose camera_pose = camera_pose_from_vehicle_pose(Pose2D{0.15, 1.2, 0.0}, mount);
    FOGRE_CHECK(close_to(camera_pose.position_m.x, 0.15));
    FOGRE_CHECK(close_to(camera_pose.position_m.y, 1.2));
    FOGRE_CHECK(close_to(camera_pose.position_m.z, 0.85));
    PinholeCamera camera(intrinsics, camera_pose);
    const auto center = camera.project(Vec3{2.0, 1.2, 0.42});
    FOGRE_CHECK(center.in_front && center.in_bounds);
    FOGRE_CHECK(close_to(center.u_px, 160.0, 1e-6));
    FOGRE_CHECK(close_to(center.v_px, 120.0, 1e-6));
    FOGRE_CHECK(close_to(center.depth_m, std::sqrt(1.85 * 1.85 + 0.43 * 0.43), 1e-6));

    // Rotating the vehicle pose rotates the mounted camera view.
    const Pose2D rotated{1.0, 2.0, std::acos(-1.0) / 2.0};
    const CameraPose rotated_pose = camera_pose_from_vehicle_pose(rotated, mount);
    PinholeCamera rotated_camera(intrinsics, rotated_pose);
    const auto rotated_center = rotated_camera.project(Vec3{1.0, 2.0 + 1.85, 0.42});
    FOGRE_CHECK(rotated_center.in_front && rotated_center.in_bounds);
    FOGRE_CHECK(close_to(rotated_center.u_px, 160.0, 1e-6));
    FOGRE_CHECK(close_to(rotated_center.v_px, 120.0, 1e-6));

    bool bad_mount_threw = false;
    try {
        VehicleCameraMount bad;
        bad.look_ahead_m = 0.0;
        (void)camera_pose_from_vehicle_pose(Pose2D{}, bad);
    } catch (std::invalid_argument const&) {
        bad_mount_threw = true;
    }
    FOGRE_CHECK(bad_mount_threw);
    bool nonfinite_threw = false;
    try {
        (void)camera_pose_from_vehicle_pose(
            Pose2D{std::numeric_limits<double>::quiet_NaN(), 0.0, 0.0});
    } catch (std::invalid_argument const&) {
        nonfinite_threw = true;
    }
    FOGRE_CHECK(nonfinite_threw);
}

void test_experimental_kinematic_model(SceneDefinition const& scene)
{
    auto expect_invalid = [](ExperimentalKinematicVehicleConfig config) {
        bool threw = false;
        try {
            ExperimentalKinematicVehicleModel model(config);
        } catch (std::invalid_argument const&) {
            threw = true;
        }
        return threw;
    };
    FOGRE_CHECK(expect_invalid(ExperimentalKinematicVehicleConfig{}));
    ExperimentalKinematicVehicleConfig valid;
    valid.wheelbase_m = 0.5;
    valid.max_front_wheel_rad = 1.0;
    valid.max_speed_mps = 2.0;
    FOGRE_CHECK(!expect_invalid(valid));
    {
        auto bad = valid;
        bad.wheelbase_m = 0.0;
        FOGRE_CHECK(expect_invalid(bad));
        bad = valid;
        bad.max_front_wheel_rad = std::acos(-1.0) * 0.5;
        FOGRE_CHECK(expect_invalid(bad));
        bad = valid;
        bad.max_speed_mps = -1.0;
        FOGRE_CHECK(expect_invalid(bad));
        bad = valid;
        bad.servo_shaft_to_front_wheel_rad = 0.0;
        FOGRE_CHECK(expect_invalid(bad));
        bool bad_pose_threw = false;
        try {
            ExperimentalKinematicVehicleModel model(
                valid, Pose2D{std::numeric_limits<double>::quiet_NaN(), 0.0, 0.0});
        } catch (std::invalid_argument const&) {
            bad_pose_threw = true;
        }
        FOGRE_CHECK(bad_pose_threw);
    }

    ExperimentalKinematicVehicleModel model(valid, Pose2D{1.0, 2.0, 0.3});
    FOGRE_CHECK(model.model_id() == "ExperimentalKinematicVehicleModel");
    FOGRE_CHECK(model.calibration_status() == "UNCALIBRATED_EXPERIMENTAL_KINEMATIC_TEST_MODEL");
    FOGRE_CHECK(!model.is_calibrated());
    const nlohmann::json parameters = nlohmann::json::parse(model.parameters_json());
    FOGRE_CHECK(parameters.at("kind") == "experimental_kinematic_bicycle");
    FOGRE_CHECK(parameters.at("uncalibrated").get<bool>());
    FOGRE_CHECK(close_to(parameters.at("wheelbase_m").get<double>(), 0.5));
    FOGRE_CHECK(close_to(parameters.at("max_front_wheel_rad").get<double>(), 1.0));
    FOGRE_CHECK(close_to(parameters.at("max_speed_mps").get<double>(), 2.0));
    FOGRE_CHECK(parameters.at("servo_shaft_to_front_wheel_rad").is_null());

    // Straight motion at fixed heading; steering 0 -> zero yaw rate.
    Pose2D straight_pose{1.0, 2.0, 0.3};
    model.step(0, 500'000'000, make_command(1, 1.0, 0.0), straight_pose);
    FOGRE_CHECK(close_to(straight_pose.x_m, 1.0 + std::cos(0.3) * 0.5, 1e-9));
    FOGRE_CHECK(close_to(straight_pose.y_m, 2.0 + std::sin(0.3) * 0.5, 1e-9));
    FOGRE_CHECK(close_to(straight_pose.yaw_rad, 0.3, 1e-12));
    FOGRE_CHECK(close_to(model.applied_yaw_rate_radps(), 0.0, 1e-12));

    // Exact circular arc: delta=atan(1), L=0.5, v=1 -> yaw_rate=2 rad/s.
    Pose2D arc_pose{0.0, 0.0, 0.0};
    const double delta = std::atan(0.5 / 0.5);
    model.step(0, 500'000'000, make_command(2, 1.0, delta), arc_pose);
    FOGRE_CHECK(close_to(model.applied_front_wheel_rad(), delta, 1e-12));
    FOGRE_CHECK(close_to(model.applied_yaw_rate_radps(), 2.0, 1e-9));
    FOGRE_CHECK(close_to(arc_pose.yaw_rad, 1.0, 1e-9));
    FOGRE_CHECK(close_to(arc_pose.x_m, 0.5 * std::sin(1.0), 1e-9));
    FOGRE_CHECK(close_to(arc_pose.y_m, 0.5 * (1.0 - std::cos(1.0)), 1e-9));
    // Sample-and-hold effective command persists without a new command.
    model.step(500'000'000, 500'000'000, std::nullopt, arc_pose);
    FOGRE_CHECK(close_to(arc_pose.yaw_rad, 2.0, 1e-9));
    FOGRE_CHECK(close_to(arc_pose.x_m, 0.5 * std::sin(2.0), 1e-9));
    FOGRE_CHECK(close_to(arc_pose.y_m, 0.5 * (1.0 - std::cos(2.0)), 1e-9));

    // Steering/speed limits clamp; non-finite commands are ignored safely.
    Pose2D clamped_pose{0.0, 0.0, 0.0};
    model.step(1'000'000'000, 100'000'000, make_command(3, 50.0, 50.0), clamped_pose);
    FOGRE_CHECK(close_to(model.applied_speed_mps(), valid.max_speed_mps, 1e-12));
    FOGRE_CHECK(close_to(model.applied_front_wheel_rad(), valid.max_front_wheel_rad, 1e-12));
    const Pose2D before_invalid = clamped_pose;
    AppliedCommand invalid = make_command(4, 1.0, 0.0);
    invalid.effective_speed_mps = std::numeric_limits<double>::quiet_NaN();
    model.step(1'100'000'000, 100'000'000, invalid, clamped_pose);
    FOGRE_CHECK(close_to(clamped_pose.x_m, before_invalid.x_m));
    FOGRE_CHECK(close_to(clamped_pose.y_m, before_invalid.y_m));
    FOGRE_CHECK(close_to(clamped_pose.yaw_rad, before_invalid.yaw_rad));

    // Reverse geometry: negative speed reverses yaw/position direction.
    Pose2D reverse_pose{0.0, 0.0, 0.0};
    model.step(1'200'000'000, 500'000'000, make_command(5, -1.0, delta), reverse_pose);
    FOGRE_CHECK(close_to(reverse_pose.yaw_rad, -1.0, 1e-9));
    FOGRE_CHECK(close_to(reverse_pose.x_m, -0.5 * std::sin(1.0), 1e-9));
    FOGRE_CHECK(close_to(reverse_pose.y_m, 0.5 * (1.0 - std::cos(1.0)), 1e-9));

    // Yaw-rate command converts through bicycle geometry and follows request.
    AppliedCommand yaw_command = make_command(6, 1.0, 0.5);
    yaw_command.steering_kind = SteeringKind::kYawRateRadPerS;
    Pose2D yaw_pose{0.0, 0.0, 0.0};
    model.step(1'700'000'000, 1'000'000'000, yaw_command, yaw_pose);
    FOGRE_CHECK(close_to(model.applied_yaw_rate_radps(), 0.5, 1e-9));
    FOGRE_CHECK(close_to(yaw_pose.yaw_rad, 0.5, 1e-9));
    FOGRE_CHECK(close_to(yaw_pose.x_m, 2.0 * std::sin(0.5), 1e-9));
    FOGRE_CHECK(close_to(yaw_pose.y_m, 2.0 * (1.0 - std::cos(0.5)), 1e-9));
    // Yaw-rate request at zero speed produces no rotation.
    AppliedCommand zero_speed_yaw = make_command(7, 0.0, 0.5);
    zero_speed_yaw.steering_kind = SteeringKind::kYawRateRadPerS;
    Pose2D stationary_pose{0.25, 0.5, 0.2};
    model.step(2'700'000'000, 500'000'000, zero_speed_yaw, stationary_pose);
    FOGRE_CHECK(close_to(stationary_pose.x_m, 0.25));
    FOGRE_CHECK(close_to(stationary_pose.y_m, 0.5));
    FOGRE_CHECK(close_to(stationary_pose.yaw_rad, 0.2));

    // Servo mapping is explicit opt-in; without mapping servo commands steer 0.
    ExperimentalKinematicVehicleConfig servo_config = valid;
    servo_config.servo_shaft_to_front_wheel_rad = 0.5;
    ExperimentalKinematicVehicleModel servo_model(servo_config);
    AppliedCommand servo_command = make_command(8, 1.0, 0.6);
    servo_command.steering_kind = SteeringKind::kServoShafRad;
    Pose2D servo_pose{};
    servo_model.step(0, 500'000'000, servo_command, servo_pose);
    ExperimentalKinematicVehicleModel front_model(valid);
    Pose2D front_pose{};
    front_model.step(0, 500'000'000, make_command(8, 1.0, 0.3), front_pose);
    FOGRE_CHECK(close_to(servo_pose.x_m, front_pose.x_m, 1e-9));
    FOGRE_CHECK(close_to(servo_pose.y_m, front_pose.y_m, 1e-9));
    FOGRE_CHECK(close_to(servo_pose.yaw_rad, front_pose.yaw_rad, 1e-9));
    ExperimentalKinematicVehicleModel no_servo_map(valid);
    Pose2D unmapped_pose{};
    no_servo_map.step(0, 500'000'000, servo_command, unmapped_pose);
    FOGRE_CHECK(close_to(unmapped_pose.x_m, 0.5, 1e-9));
    FOGRE_CHECK(close_to(unmapped_pose.y_m, 0.0, 1e-9));
    FOGRE_CHECK(close_to(unmapped_pose.yaw_rad, 0.0, 1e-12));

    // Reset clears command state and restores the initial pose.
    model.on_reset(arc_pose);
    FOGRE_CHECK(close_to(arc_pose.x_m, 1.0));
    FOGRE_CHECK(close_to(arc_pose.y_m, 2.0));
    FOGRE_CHECK(close_to(arc_pose.yaw_rad, 0.3));
    FOGRE_CHECK(!model.last_command().has_value());
    model.step(3'000'000'000, 100'000'000, std::nullopt, arc_pose);
    FOGRE_CHECK(close_to(arc_pose.x_m, 1.0));
    FOGRE_CHECK(close_to(arc_pose.y_m, 2.0));

    // Workbench manifest records the uncalibrated model identity and explicit
    // test parameters so offline re-simulation can reconstruct it.
    CommandingAlgorithm algorithm;
    WorkbenchConfig config;
    config.runtime.session.scene = std::make_shared<SceneDefinition>(scene);
    config.runtime.vehicle = &model;
    config.metadata.scenario_id = scene.id;
    config.metadata.algorithm_id = "CommandingAlgorithm";
    WorkbenchController controller(std::move(config), algorithm);
    FOGRE_CHECK(controller.telemetry().vehicle_model_id == "ExperimentalKinematicVehicleModel");
    FOGRE_CHECK(!controller.telemetry().vehicle_calibrated);
    const nlohmann::json manifest = nlohmann::json::parse(controller.export_json());
    const nlohmann::json& vehicle = manifest.at("metadata").at("vehicle");
    FOGRE_CHECK(vehicle.at("model_id") == "ExperimentalKinematicVehicleModel");
    FOGRE_CHECK(vehicle.at("calibration_status") ==
                "UNCALIBRATED_EXPERIMENTAL_KINEMATIC_TEST_MODEL");
    FOGRE_CHECK(!vehicle.at("calibrated").get<bool>());
    FOGRE_CHECK(close_to(vehicle.at("parameters").at("wheelbase_m").get<double>(), 0.5));
    FOGRE_CHECK(close_to(vehicle.at("parameters").at("max_front_wheel_rad").get<double>(), 1.0));
    FOGRE_CHECK(close_to(vehicle.at("parameters").at("max_speed_mps").get<double>(), 2.0));
}

void test_workbench_vehicle_markers(SceneDefinition const& scene)
{
    TestPoseProvider provider(Pose2D{1.5, 2.5, 0.2});
    CommandingAlgorithm algorithm;
    WorkbenchConfig config;
    config.runtime.session.scene = std::make_shared<SceneDefinition>(scene);
    config.runtime.vehicle = &provider;
    config.metadata.scenario_id = scene.id;
    config.metadata.algorithm_id = "CommandingAlgorithm";
    WorkbenchController controller(std::move(config), algorithm);

    const auto telemetry = controller.telemetry();
    FOGRE_CHECK(telemetry.vehicle_model_id == "TestPoseProvider");
    FOGRE_CHECK(telemetry.vehicle_calibration_status == "UNCALIBRATED_TEST_POSE_PROVIDER");
    FOGRE_CHECK(!telemetry.vehicle_calibrated);
    FOGRE_CHECK(close_to(controller.runtime().current_snapshot()->physical.vehicle_pose.x_m, 1.5));

    const nlohmann::json root = nlohmann::json::parse(controller.export_json());
    const nlohmann::json& vehicle = root.at("metadata").at("vehicle");
    FOGRE_CHECK(vehicle.at("model_id") == "TestPoseProvider");
    FOGRE_CHECK(vehicle.at("calibration_status") == "UNCALIBRATED_TEST_POSE_PROVIDER");
    FOGRE_CHECK(!vehicle.at("calibrated").get<bool>());
}

}  // namespace

int main()
{
    const SceneDefinition scene =
        load_scene_from_file(std::string(FOGRE_SOURCE_DIR) + "/config/scenes/demo_fog_rescue.json");
    test_pose_provider();
    test_vehicle_stub();
    test_runtime_vehicle_integration(scene);
    test_command_timing_boundaries(scene);
    test_vehicle_camera_mapping();
    test_experimental_kinematic_model(scene);
    test_workbench_vehicle_markers(scene);
    return fogrescue::test::summary("test_vehicle");
}
