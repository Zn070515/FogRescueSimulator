// Deterministic offline re-simulation: reconstruct Manifest runtime config,
// replay recorded frames from FGFS sidecar (or inline legacy pixels), compare
// normalized deterministic events for the same algorithm, and run a branch with
// a replacement C ABI plugin. Also verifies explicit rejection of unsupported
// or incomplete experiment inputs.
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>
#include <stdexcept>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

#include "check.hpp"
#include "fogrescue/algorithms/demo_vision.hpp"
#include "fogrescue/core/dynamic_algorithm.hpp"
#include "fogrescue/core/mission.hpp"
#include "fogrescue/core/resimulation.hpp"
#include "fogrescue/core/scene.hpp"
#include "fogrescue/core/vehicle.hpp"
#include "fogrescue/core/workbench.hpp"

using fogrescue::algorithms::DemoVisionAlgorithm;
using fogrescue::algorithms::DemoVisionConfig;
using fogrescue::core::AlgorithmCommandIntent;
using fogrescue::core::AlgorithmResult;
using fogrescue::core::AlgorithmStatus;
using fogrescue::core::BurstFaultConfig;
using fogrescue::core::CollisionConfig;
using fogrescue::core::DynamicAlgorithm;
using fogrescue::core::EntityBehaviorMode;
using fogrescue::core::EntityBehaviorSpec;
using fogrescue::core::EntityDynamicsConfig;
using fogrescue::core::EntityMotionSpec;
using fogrescue::core::EntityPathMode;
using fogrescue::core::EntityPathSpec;
using fogrescue::core::ExperimentalKinematicVehicleConfig;
using fogrescue::core::ExperimentalKinematicVehicleModel;
using fogrescue::core::Frame;
using fogrescue::core::FrameSubmissionResult;
using fogrescue::core::IAlgorithm;
using fogrescue::core::kDefaultPhysicsStepNs;
using fogrescue::core::load_experiment_log_from_file;
using fogrescue::core::load_mission_from_file;
using fogrescue::core::load_resimulation_plan;
using fogrescue::core::load_scene_from_file;
using fogrescue::core::LocalizationConfig;
using fogrescue::core::LocalizationFusionConfig;
using fogrescue::core::MissionDefinition;
using fogrescue::core::MissionRule;
using fogrescue::core::MissionRuleType;
using fogrescue::core::MultiRateScheduleConfig;
using fogrescue::core::ObservationBundle;
using fogrescue::core::ObservationSource;
using fogrescue::core::OverflowPolicy;
using fogrescue::core::PixelFormat;
using fogrescue::core::Pose2D;
using fogrescue::core::ResimulationError;
using fogrescue::core::ResimulationObservationInputs;
using fogrescue::core::ResimulationOptions;
using fogrescue::core::ResimulationPlan;
using fogrescue::core::ResimulationResult;
using fogrescue::core::run_resimulation;
using fogrescue::core::SensorSuiteConfig;
using fogrescue::core::SteeringKind;
using fogrescue::core::TargetTimingConfig;
using fogrescue::core::TestVehicleStub;
using fogrescue::core::TestVehicleStubConfig;
using fogrescue::core::TimeNs;
using fogrescue::core::Vec3;
using fogrescue::core::WorkbenchConfig;
using fogrescue::core::WorkbenchController;
using fogrescue::core::WorldSnapshot;

namespace {

const std::filesystem::path kSourceDir = FOGRE_SOURCE_DIR;
const std::filesystem::path kPluginV2Path = FOGRE_PLUGIN_V2_PATH;

using Json = nlohmann::json;

class ConstantSteerAlgorithm : public IAlgorithm
{
   public:
    double speed_mps = 1.0;
    double steering_rad = 0.4;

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
        result.debug.texts.push_back("constant_steer");
        AlgorithmCommandIntent intent;
        intent.speed_mps = speed_mps;
        intent.steering_kind = SteeringKind::kFrontWheelRad;
        intent.steering_value = steering_rad;
        result.command = intent;
        return result;
    }
    auto on_reset() -> void override {}
    auto on_shutdown() -> void override {}
};

auto read_text(std::filesystem::path const& path) -> std::string
{
    std::ifstream in(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

void write_text(std::filesystem::path const& path, std::string const& text)
{
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out << text;
}

auto make_frame(std::uint64_t frame_id, std::uint64_t generation, TimeNs capture_time_ns,
                TimeNs delivery_time_ns) -> Frame
{
    constexpr int kWidth = 24;
    constexpr int kHeight = 16;
    std::vector<std::uint8_t> pixels(static_cast<std::size_t>(kWidth * kHeight * 3), 0U);
    for (int y = 0; y < kHeight; ++y) {
        for (int x = 0; x < kWidth; ++x) {
            const std::size_t offset =
                (static_cast<std::size_t>(y) * static_cast<std::size_t>(kWidth) +
                 static_cast<std::size_t>(x)) *
                3U;
            pixels[offset] = 20U;
            pixels[offset + 1U] = 40U;
            pixels[offset + 2U] = 160U;
            if (y >= 12 && x >= 6 && x < 18) {
                pixels[offset] = 245U;
                pixels[offset + 1U] = 245U;
                pixels[offset + 2U] = 245U;
            }
            if (x >= 3 && x <= 5 && y >= 4 && y <= 6) {
                pixels[offset] = 230U;
                pixels[offset + 1U] = 20U;
                pixels[offset + 2U] = 20U;
            }
        }
    }
    return Frame(1, frame_id, generation, capture_time_ns, delivery_time_ns,
                 ObservationSource::kScreenCapture, kWidth, kHeight, PixelFormat::kRgb8,
                 std::move(pixels));
}

auto advance_to(WorkbenchController& controller, TimeNs target_ns) -> bool
{
    const TimeNs step_ns = controller.config().runtime.session.physics_step_ns;
    while (controller.runtime().now_ns() < target_ns) {
        const TimeNs now = controller.runtime().now_ns();
        if (now + step_ns > target_ns || !controller.run_step()) {
            return false;
        }
    }
    return controller.runtime().now_ns() == target_ns;
}

auto has_event_kind(ResimulationPlan const& plan, std::string const& kind) -> bool
{
    for (auto const& event : plan.original_events) {
        if (event.kind == kind) {
            return true;
        }
    }
    return false;
}

template <typename Fn>
bool throws_resimulation_error(Fn&& fn)
{
    try {
        fn();
        return false;
    } catch (ResimulationError const&) {
        return true;
    } catch (...) {
        return false;
    }
}

}  // namespace

int main()
{
    const auto temp_dir = std::filesystem::temp_directory_path() / "fogrescue_resimulation_test";
    std::error_code ignored;
    std::filesystem::remove_all(temp_dir, ignored);
    std::filesystem::create_directories(temp_dir);

    const auto scene_path = kSourceDir / "config" / "scenes" / "demo_fog_rescue.json";
    const auto mission_path =
        kSourceDir / "config" / "missions" / "demo_fog_rescue_experimental.json";
    const std::string scene_json = read_text(scene_path);
    const fogrescue::core::SceneDefinition scene = load_scene_from_file(scene_path.string());
    MissionDefinition mission = load_mission_from_file(mission_path.string(), &scene);
    MissionRule cross_line;
    cross_line.id = "cross_line_test";
    cross_line.type = MissionRuleType::kCrossLine;
    cross_line.line_start_x_m = 10.0;
    cross_line.line_start_y_m = -5.0;
    cross_line.line_end_x_m = 12.0;
    cross_line.line_end_y_m = -5.0;
    cross_line.event_label = "crossed_test_line";
    cross_line.repeat = true;
    mission.rules.push_back(cross_line);

    DemoVisionConfig demo_config;
    demo_config.cruise_speed_mps = 0.6;
    demo_config.slowed_speed_mps = 0.3;
    demo_config.steering_gain_rad = 0.4;
    demo_config.red_area_threshold = 0.001;
    demo_config.min_road_brightness = 200.0;
    demo_config.stop_when_road_lost = false;

    const auto log_path = temp_dir / "experiment.json";
    const auto sidecar_path = temp_dir / "experiment.frames.bin";

    // Produce a deterministic reference experiment with sidecar frames, sensors,
    // localization, mission, collisions, entity dynamics, multirate config and
    // target execution-service timing.
    {
        TestVehicleStub stub(TestVehicleStubConfig{1.0}, Pose2D{1.4, 1.2, 0.0});
        WorkbenchConfig config;
        config.runtime.session.scene = std::make_shared<fogrescue::core::SceneDefinition>(scene);
        config.runtime.session.master_seed = 424242ULL;
        config.runtime.session.physics_step_ns = 5'000'000;
        config.runtime.observation.base_delay_ns = 10'000'000;
        config.runtime.observation.max_jitter_ns = 3'000'000;
        config.runtime.observation.capacity = 16;
        config.runtime.observation.overflow = OverflowPolicy::kDropOldest;
        config.runtime.command.base_delay_ns = 5'000'000;
        config.runtime.command.max_jitter_ns = 2'000'000;
        config.runtime.command.capacity = 16;
        config.runtime.command.noise = fogrescue::core::CommandNoiseConfig{0.02, 0.002};
        config.runtime.vehicle = &stub;
        config.runtime.algorithm_mode =
            fogrescue::core::AlgorithmExecutionMode::kDeterministicSynchronous;

        SensorSuiteConfig sensors;
        sensors.imu.enabled = true;
        sensors.imu.period_ns = 10'000'000;
        sensors.imu.accel_noise_sigma_mps2 = 0.02;
        sensors.imu.gyro_noise_sigma_radps = 0.001;
        sensors.imu.gyro_bias_radps = 0.005;
        sensors.imu.gyro_bias_ou_sigma_radps = 0.003;
        sensors.imu.gyro_bias_ou_tau_s = 2.0;
        sensors.imu.accel_scale_error = 0.07;
        sensors.imu.gyro_scale_error = -0.03;
        sensors.imu.accel_bias_forward_mps2 = 0.15;
        sensors.imu.accel_bias_left_mps2 = -0.02;
        sensors.imu.accel_bias_up_mps2 = 0.25;
        sensors.imu.burst_fault = BurstFaultConfig{0.5, 10'000'000, 20'000'000};
        sensors.encoder.enabled = true;
        sensors.encoder.period_ns = 5'000'000;
        sensors.encoder.ticks_per_meter = 1000.0;
        sensors.encoder.speed_noise_sigma_mps = 0.01;
        sensors.encoder.burst_fault = BurstFaultConfig{0.25, 5'000'000, 10'000'000};
        fogrescue::core::RangeSensorConfig tof;
        tof.enabled = true;
        tof.id = "tof_front";
        tof.kind = fogrescue::core::RangeSensorKind::kTof;
        tof.mount_forward_m = 0.15;
        tof.mount_height_m = 0.2;
        tof.max_range_m = 4.0;
        tof.period_ns = 20'000'000;
        tof.range_noise_sigma_m = 0.01;
        tof.bearing_noise_sigma_rad = 0.005;
        tof.dropout_probability = 0.02;
        tof.burst_fault = BurstFaultConfig{0.3, 15'000'000, 0};
        sensors.range_sensors.push_back(tof);
        sensors.shared_disturbance.enabled = true;
        sensors.shared_disturbance.period_ns = 10'000'000;
        sensors.shared_disturbance.covariance.assign(
            fogrescue::core::kSensorSharedDisturbanceChannelCount,
            std::vector<double>(fogrescue::core::kSensorSharedDisturbanceChannelCount, 0.0));
        sensors.shared_disturbance.covariance[0][0] = 0.0001;
        sensors.shared_disturbance.covariance[4][4] = 0.0001;
        sensors.shared_disturbance.covariance[5][5] = 0.0001;
        sensors.shared_disturbance.covariance[4][5] = 0.00005;
        sensors.shared_disturbance.covariance[5][4] = 0.00005;
        sensors.atmospheric_fog.enabled = true;
        sensors.atmospheric_fog.extinction_per_m = 0.1;
        sensors.max_sample_age_ns = 100'000'000;
        config.runtime.sensors = sensors;

        LocalizationConfig localization;
        localization.enabled = true;
        localization.period_ns = 20'000'000;
        localization.latency_ns = 30'000'000;
        localization.position_noise_sigma_m = 0.005;
        localization.yaw_noise_sigma_rad = 0.002;
        localization.position_bias_x_m = 0.01;
        localization.position_bias_y_m = -0.005;
        localization.yaw_bias_rad = 0.003;
        localization.position_drift_ou_sigma_m = 0.004;
        localization.yaw_drift_ou_sigma_rad = 0.001;
        localization.drift_ou_tau_s = 3.0;
        localization.dropout_probability = 0.1;
        localization.position_random_walk_q_m_per_sqrt_s = 0.001;
        localization.yaw_random_walk_q_rad_per_sqrt_s = 0.0005;
        localization.periodic_error.x_amplitude_m = 0.002;
        localization.periodic_error.y_amplitude_m = 0.001;
        localization.periodic_error.yaw_amplitude_rad = 0.0005;
        localization.periodic_error.period_s = 1.0;
        localization.periodic_error.phase_rad = 0.1;
        localization.burst_fault = BurstFaultConfig{0.2, 20'000'000, 30'000'000};
        config.runtime.localization = localization;
        LocalizationFusionConfig fusion;
        fusion.enabled = true;
        fusion.position_gain = 0.25;
        fusion.yaw_gain = 0.4;
        fusion.max_extrapolation_ns = 150'000'000;
        fusion.history_capacity = 64U;
        config.runtime.localization_fusion = fusion;

        CollisionConfig collisions;
        collisions.enabled = true;
        collisions.vehicle_radius_m = 0.15;
        config.runtime.collisions = collisions;

        TargetTimingConfig target_timing;
        target_timing.enabled = true;
        target_timing.service_time_ns = 5'000'000;
        target_timing.realtime = false;
        target_timing.target_chip = "loongson_2k0301";
        target_timing.reference_frequency_hz = 1'000'000'000ULL;
        target_timing.effective_frequency_hz = 500'000'000ULL;
        config.runtime.target_timing = target_timing;

        MultiRateScheduleConfig multirate;
        multirate.enabled = true;
        multirate.decision_enabled = true;
        multirate.decision_period_ns = 20'000'000;
        multirate.control_enabled = true;
        multirate.control_period_ns = 5'000'000;
        config.runtime.multirate = multirate;

        EntityDynamicsConfig dynamics;
        EntityMotionSpec motion;
        motion.entity_id = "obstacle_barrel_1";
        motion.velocity_mps = Vec3{0.0, 0.0, 0.0};
        dynamics.motions.push_back(motion);
        EntityPathSpec path;
        path.entity_id = "pedestrian_1";
        path.speed_mps = 0.2;
        path.mode = EntityPathMode::kPingPong;
        path.waypoints = {Vec3{1.35, 0.85, 0.0}, Vec3{1.35, 1.15, 0.0}};
        dynamics.paths.push_back(path);
        config.runtime.entity_dynamics = dynamics;
        config.runtime.mission = mission;

        config.log.max_events = 4096;
        config.log.overflow = fogrescue::core::ExperimentLogOverflow::kDropNew;
        config.record_frame_pixels = false;
        config.frame_store.enabled = true;
        config.frame_store.path = sidecar_path;
        config.frame_store.max_bytes = 4ULL * 1024ULL * 1024ULL;
        config.frame_store.overflow = fogrescue::core::FrameStoreOverflow::kDropOldest;
        config.frame_store.frame_stride = 1U;

        config.metadata.scenario_id = scene.id;
        config.metadata.scenario_json = scene_json;
        config.metadata.algorithm_id = "DemoVisionAlgorithm";
        config.metadata.algorithm_version = "test";
        config.metadata.model_id = "none";
        config.metadata.renderer_config_json =
            Json{{"initial_virtual_vehicle_pose", {{"x_m", 1.4}, {"y_m", 1.2}, {"yaw_rad", 0.0}}},
                 {"vertical_fov_deg", 60.0}}
                .dump();
        config.metadata.algorithm_config_json = Json{
            {"demo_vision",
             {{"cruise_speed_mps", demo_config.cruise_speed_mps},
              {"slowed_speed_mps", demo_config.slowed_speed_mps},
              {"steering_gain_rad", demo_config.steering_gain_rad},
              {"red_area_threshold", demo_config.red_area_threshold},
              {"min_road_brightness", demo_config.min_road_brightness},
              {"stop_when_road_lost",
               demo_config.stop_when_road_lost}}}}.dump();

        DemoVisionAlgorithm original_algorithm(demo_config);
        WorkbenchController controller(config, original_algorithm);

        const Frame frame1 = make_frame(1, controller.runtime().generation(), 0, 2'000'000);
        FOGRE_CHECK(controller.submit_frame(frame1) == FrameSubmissionResult::kAccepted);
        FOGRE_CHECK(advance_to(controller, 20'000'000));
        const Frame frame2 =
            make_frame(2, controller.runtime().generation(), 20'000'000, 22'000'000);
        FOGRE_CHECK(controller.submit_frame(frame2) == FrameSubmissionResult::kAccepted);
        FOGRE_CHECK(advance_to(controller, 1'000'000'000));
        // Trailing pending frame: accepted at the final step, never observed
        // before the recording stops (no pixels stored in sidecar).
        const Frame frame3 =
            make_frame(3, controller.runtime().generation(), 1'000'000'000, 1'002'000'000);
        FOGRE_CHECK(controller.submit_frame(frame3) == FrameSubmissionResult::kAccepted);
        controller.save_experiment_json(log_path);
        FOGRE_CHECK(std::filesystem::exists(sidecar_path));
        FOGRE_CHECK(std::filesystem::file_size(sidecar_path) > 16U);
    }

    ResimulationOptions options;
    options.experiment_path = log_path;
    const ResimulationPlan plan = load_resimulation_plan(options);
    FOGRE_CHECK(plan.original_generation == 1U);
    FOGRE_CHECK(plan.start_time_ns == 0);
    FOGRE_CHECK(plan.end_time_ns == 1'000'000'000);
    FOGRE_CHECK(plan.vehicle_model_id == "TestVehicleStub");
    FOGRE_CHECK(plan.vehicle_initial_pose.has_value());
    if (plan.vehicle_initial_pose.has_value()) {
        FOGRE_CHECK_NEAR(plan.vehicle_initial_pose->x_m, 1.4, 1e-9);
        FOGRE_CHECK_NEAR(plan.vehicle_initial_pose->y_m, 1.2, 1e-9);
        FOGRE_CHECK_NEAR(plan.vehicle_initial_pose->yaw_rad, 0.0, 1e-9);
    }
    FOGRE_CHECK(plan.frames.size() == 2U);
    FOGRE_CHECK(plan.skipped_pending_frame_ids.size() == 1U);
    if (!plan.skipped_pending_frame_ids.empty()) {
        FOGRE_CHECK(plan.skipped_pending_frame_ids[0] == 3U);
    }
    FOGRE_CHECK(plan.warnings.size() == 1U);
    FOGRE_CHECK(plan.frame_store != nullptr);
    FOGRE_CHECK(plan.frame_store_error.empty());
    FOGRE_CHECK(plan.workbench_config.runtime.sensors.has_value());
    if (plan.workbench_config.runtime.sensors.has_value()) {
        const auto& suite = *plan.workbench_config.runtime.sensors;
        FOGRE_CHECK_NEAR(suite.imu.burst_fault.enter_probability, 0.5, 1e-12);
        FOGRE_CHECK(suite.imu.burst_fault.fault_duration_ns == 10'000'000);
        FOGRE_CHECK(suite.imu.burst_fault.recovery_delay_ns == 20'000'000);
        FOGRE_CHECK_NEAR(suite.imu.accel_scale_error, 0.07, 1e-12);
        FOGRE_CHECK_NEAR(suite.imu.gyro_scale_error, -0.03, 1e-12);
        FOGRE_CHECK_NEAR(suite.imu.accel_bias_forward_mps2, 0.15, 1e-12);
        FOGRE_CHECK_NEAR(suite.imu.accel_bias_left_mps2, -0.02, 1e-12);
        FOGRE_CHECK_NEAR(suite.imu.accel_bias_up_mps2, 0.25, 1e-12);
        FOGRE_CHECK_NEAR(suite.encoder.burst_fault.enter_probability, 0.25, 1e-12);
        FOGRE_CHECK(suite.range_sensors.size() == 1U);
        if (!suite.range_sensors.empty()) {
            FOGRE_CHECK_NEAR(suite.range_sensors[0].burst_fault.enter_probability, 0.3, 1e-12);
            FOGRE_CHECK(suite.range_sensors[0].burst_fault.fault_duration_ns == 15'000'000);
        }
        FOGRE_CHECK(suite.shared_disturbance.enabled);
        FOGRE_CHECK(suite.shared_disturbance.period_ns == 10'000'000);
        FOGRE_CHECK(suite.shared_disturbance.covariance.size() ==
                    fogrescue::core::kSensorSharedDisturbanceChannelCount);
        if (suite.shared_disturbance.covariance.size() ==
            fogrescue::core::kSensorSharedDisturbanceChannelCount) {
            FOGRE_CHECK_NEAR(suite.shared_disturbance.covariance[0][0], 0.0001, 1e-12);
            FOGRE_CHECK_NEAR(suite.shared_disturbance.covariance[4][5], 0.00005, 1e-12);
        }
    }
    FOGRE_CHECK(plan.workbench_config.runtime.localization.has_value());
    if (plan.workbench_config.runtime.localization.has_value()) {
        const auto& loc = *plan.workbench_config.runtime.localization;
        FOGRE_CHECK_NEAR(loc.position_random_walk_q_m_per_sqrt_s, 0.001, 1e-12);
        FOGRE_CHECK_NEAR(loc.yaw_random_walk_q_rad_per_sqrt_s, 0.0005, 1e-12);
        FOGRE_CHECK_NEAR(loc.periodic_error.x_amplitude_m, 0.002, 1e-12);
        FOGRE_CHECK_NEAR(loc.periodic_error.yaw_amplitude_rad, 0.0005, 1e-12);
        FOGRE_CHECK_NEAR(loc.periodic_error.period_s, 1.0, 1e-12);
        FOGRE_CHECK_NEAR(loc.periodic_error.phase_rad, 0.1, 1e-12);
        FOGRE_CHECK_NEAR(loc.burst_fault.enter_probability, 0.2, 1e-12);
        FOGRE_CHECK(loc.burst_fault.fault_duration_ns == 20'000'000);
        FOGRE_CHECK(loc.burst_fault.recovery_delay_ns == 30'000'000);
    }
    FOGRE_CHECK(plan.workbench_config.runtime.localization_fusion.has_value());
    if (plan.workbench_config.runtime.localization_fusion.has_value()) {
        const auto& fusion = *plan.workbench_config.runtime.localization_fusion;
        FOGRE_CHECK(fusion.enabled);
        FOGRE_CHECK_NEAR(fusion.position_gain, 0.25, 1e-12);
        FOGRE_CHECK_NEAR(fusion.yaw_gain, 0.4, 1e-12);
        FOGRE_CHECK(fusion.max_extrapolation_ns == 150'000'000);
        FOGRE_CHECK(fusion.history_capacity == 64U);
    }
    FOGRE_CHECK(plan.workbench_config.runtime.collisions.has_value() &&
                plan.workbench_config.runtime.collisions->enabled);
    FOGRE_CHECK(plan.workbench_config.runtime.mission.has_value());
    if (plan.workbench_config.runtime.mission.has_value()) {
        bool found_cross_line = false;
        for (const auto& rule : plan.workbench_config.runtime.mission->rules) {
            if (rule.id != "cross_line_test") {
                continue;
            }
            found_cross_line = true;
            FOGRE_CHECK(rule.type == MissionRuleType::kCrossLine);
            FOGRE_CHECK_NEAR(rule.line_start_x_m, 10.0, 1e-12);
            FOGRE_CHECK_NEAR(rule.line_start_y_m, -5.0, 1e-12);
            FOGRE_CHECK_NEAR(rule.line_end_x_m, 12.0, 1e-12);
            FOGRE_CHECK_NEAR(rule.line_end_y_m, -5.0, 1e-12);
            FOGRE_CHECK(rule.event_label == "crossed_test_line");
            FOGRE_CHECK(rule.repeat);
        }
        FOGRE_CHECK(found_cross_line);
    }
    FOGRE_CHECK(plan.workbench_config.runtime.entity_dynamics.has_value());
    FOGRE_CHECK(plan.workbench_config.runtime.multirate.has_value());
    FOGRE_CHECK(plan.workbench_config.runtime.target_timing.has_value() &&
                plan.workbench_config.runtime.target_timing->enabled);
    if (plan.workbench_config.runtime.target_timing.has_value()) {
        const auto& timing = *plan.workbench_config.runtime.target_timing;
        FOGRE_CHECK(timing.target_chip == "loongson_2k0301");
        FOGRE_CHECK(timing.reference_frequency_hz == 1'000'000'000ULL);
        FOGRE_CHECK(timing.effective_frequency_hz == 500'000'000ULL);
    }
    FOGRE_CHECK(plan.workbench_config.runtime.observation.base_delay_ns == 10'000'000);
    FOGRE_CHECK(plan.workbench_config.runtime.command.base_delay_ns == 5'000'000);
    FOGRE_CHECK(plan.workbench_config.runtime.session.master_seed == 424242ULL);
    FOGRE_CHECK(plan.workbench_config.runtime.session.physics_step_ns == 5'000'000);
    // FRS-54: independent Observation Tape records every device delivery at true
    // rate, not downsampled to visual observation events.
    {
        FOGRE_CHECK(!plan.observation_tape.empty());
        std::size_t imu_events = 0U;
        std::size_t encoder_events = 0U;
        std::size_t range_events = 0U;
        std::size_t localization_events = 0U;
        std::unordered_set<std::uint64_t> tape_ids;
        for (const auto& event : plan.observation_tape) {
            FOGRE_CHECK(event.sample_id != 0U);
            tape_ids.insert(event.sample_id);
            switch (event.kind) {
                case fogrescue::core::MeasurementKind::kImu:
                    ++imu_events;
                    FOGRE_CHECK(event.imu.has_value());
                    break;
                case fogrescue::core::MeasurementKind::kEncoder:
                    ++encoder_events;
                    FOGRE_CHECK(event.encoder.has_value());
                    break;
                case fogrescue::core::MeasurementKind::kRangeSensor:
                    ++range_events;
                    FOGRE_CHECK(event.range_sensor.has_value());
                    break;
                case fogrescue::core::MeasurementKind::kLocalization:
                    ++localization_events;
                    FOGRE_CHECK(event.localization.has_value());
                    break;
            }
        }
        FOGRE_CHECK(imu_events > plan.frames.size());
        FOGRE_CHECK(encoder_events > plan.frames.size());
        FOGRE_CHECK(range_events > 0U);
        FOGRE_CHECK(localization_events > 0U);
        FOGRE_CHECK(tape_ids.size() == plan.observation_tape.size());
        bool saw_timing_sample_ids = false;
        const auto original_log = load_experiment_log_from_file(log_path);
        for (const auto& event : original_log.events) {
            if (event.kind != "algorithm_timing") {
                continue;
            }
            const Json payload = Json::parse(event.payload_json);
            if (payload.value("imu_sample_id", 0) != 0U) {
                saw_timing_sample_ids = true;
                FOGRE_CHECK(tape_ids.contains(payload.at("imu_sample_id").get<std::uint64_t>()));
            }
        }
        FOGRE_CHECK(saw_timing_sample_ids);
    }
    FOGRE_CHECK(plan.original_events.size() > 10U);
    FOGRE_CHECK(has_event_kind(plan, "observation"));
    FOGRE_CHECK(has_event_kind(plan, "debug_output"));
    FOGRE_CHECK(has_event_kind(plan, "effective_command"));
    FOGRE_CHECK(has_event_kind(plan, "mission_event"));
    FOGRE_CHECK(has_event_kind(plan, "collision"));
    FOGRE_CHECK(has_event_kind(plan, "algorithm_timing"));

    // Same algorithm re-execution must reproduce deterministic normalized events.
    {
        DemoVisionAlgorithm algorithm(demo_config);
        std::vector<TimeNs> observed_times;
        std::vector<WorldSnapshot> observed_snapshots;
        const ResimulationResult result =
            run_resimulation(plan, algorithm, "DemoVisionAlgorithm",
                             [&](TimeNs time_ns, WorldSnapshot const& snapshot) {
                                 observed_times.push_back(time_ns);
                                 observed_snapshots.push_back(snapshot);
                             });
        FOGRE_CHECK(observed_times.size() > 10U);
        FOGRE_CHECK(observed_times.front() == 0);
        FOGRE_CHECK(observed_times.back() == 1'000'000'000);
        for (std::size_t i = 1; i < observed_times.size(); ++i) {
            FOGRE_CHECK(observed_times[i] >= observed_times[i - 1U]);
        }
        FOGRE_CHECK(!observed_snapshots.empty() && observed_snapshots.back() != nullptr);
        if (!observed_snapshots.empty() && observed_snapshots.back() != nullptr) {
            FOGRE_CHECK(observed_snapshots.back()->scene != nullptr);
            FOGRE_CHECK(observed_snapshots.back()->simulation_time_ns == observed_times.back());
        }
        FOGRE_CHECK(result.ok);
        if (!result.ok) {
            FOGRE_CHECK(result.error.empty());
        }
        FOGRE_CHECK(result.matches_original);
        FOGRE_CHECK(result.mismatched_events == 0U);
        FOGRE_CHECK(result.matched_events > 10U);
        FOGRE_CHECK(result.frames_submitted == 2U);
        FOGRE_CHECK(result.frames_skipped_pending == 1U);
        FOGRE_CHECK(result.first_mismatches.empty());
        FOGRE_CHECK(result.warnings.size() == 1U);
        FOGRE_CHECK(!result.generated_experiment_json.empty());
        const Json generated = Json::parse(result.generated_experiment_json);
        FOGRE_CHECK(generated.at("metadata").at("scenario_id") == "demo_fog_rescue");
        FOGRE_CHECK(generated.at("metadata").at("manifest_version") == 4);
        FOGRE_CHECK(generated.at("metadata").at("algorithm_id") == "DemoVisionAlgorithm");
        const Json report = Json::parse(result.comparison_json);
        FOGRE_CHECK(report.at("status") == "ok");
        FOGRE_CHECK(report.at("matches_original").get<bool>());
        FOGRE_CHECK(report.at("frames_submitted") == 2U);
        FOGRE_CHECK(report.at("mismatched_events") == 0U);
    }

    // Replacement C ABI v2 plugin branch: same experiment/inputs, different
    // algorithm commands; execution succeeds and mismatches are explicitly listed.
    {
        DynamicAlgorithm plugin(kPluginV2Path);
        const ResimulationResult result =
            run_resimulation(plan, plugin, "plugin:" + kPluginV2Path.filename().string());
        FOGRE_CHECK(result.ok);
        if (!result.ok) {
            FOGRE_CHECK(result.error.empty());
        }
        FOGRE_CHECK(!result.matches_original);
        FOGRE_CHECK(result.mismatched_events > 0U);
        FOGRE_CHECK(!result.first_mismatches.empty());
        FOGRE_CHECK(result.frames_submitted == 2U);
        const Json generated = Json::parse(result.generated_experiment_json);
        bool found_plugin_command = false;
        for (const auto& event : generated.at("events")) {
            if (event.at("kind") != "effective_command") {
                continue;
            }
            const Json& payload = event.at("payload");
            if (std::fabs(payload.value("original_speed_mps", 0.0) - 0.6) < 1e-9 &&
                std::fabs(payload.value("original_steering_value", 0.0) - 0.05) < 1e-9) {
                found_plugin_command = true;
                break;
            }
        }
        FOGRE_CHECK(found_plugin_command);
        const Json report = Json::parse(result.comparison_json);
        FOGRE_CHECK(report.at("matches_original").get<bool>() == false);
        FOGRE_CHECK(report.at("first_mismatches").is_array());
        FOGRE_CHECK(!report.at("first_mismatches").empty());
    }

    // FRS-39: fixed-input replay injects the recorded sensor snapshots instead
    // of values synthesized from the diverging new trajectory.
    {
        FOGRE_CHECK(!plan.observation_inputs.empty());
        struct SensorCaptureAlgorithm : IAlgorithm
        {
            struct Record
            {
                std::uint64_t frame_id = 0;
                std::optional<fogrescue::core::ImuSample> imu;
                std::optional<fogrescue::core::EncoderSample> encoder;
                std::vector<fogrescue::core::RangeSensorSample> ranges;
            };
            std::vector<Record> records;
            auto on_init() -> AlgorithmStatus override
            {
                return AlgorithmStatus::kOk;
            }
            auto on_step(ObservationBundle const& observation, TimeNs) -> AlgorithmResult override
            {
                if (observation.frame) {
                    Record record;
                    record.frame_id = observation.frame->frame_id();
                    record.imu = observation.imu;
                    record.encoder = observation.encoder;
                    record.ranges = observation.range_sensors;
                    records.push_back(std::move(record));
                }
                AlgorithmResult result;
                AlgorithmCommandIntent intent;
                intent.speed_mps = 0.85;
                intent.steering_kind = SteeringKind::kFrontWheelRad;
                intent.steering_value = 0.55;
                result.command = intent;
                return result;
            }
            auto on_reset() -> void override {}
            auto on_shutdown() -> void override {}
        };
        SensorCaptureAlgorithm capture_algorithm;
        const ResimulationResult capture_result =
            run_resimulation(plan, capture_algorithm, "SensorCaptureAlgorithm");
        FOGRE_CHECK(capture_result.ok);
        FOGRE_CHECK(!capture_algorithm.records.empty());
        std::size_t matched_records = 0U;
        for (const auto& record : capture_algorithm.records) {
            const auto it = plan.observation_inputs.find(record.frame_id);
            if (it == plan.observation_inputs.end() || !it->second.sensor_output.has_value()) {
                continue;
            }
            const auto& expected = *it->second.sensor_output;
            if (expected.imu.has_value()) {
                FOGRE_CHECK(record.imu.has_value());
                if (record.imu.has_value()) {
                    FOGRE_CHECK(record.imu->sample_time_ns == expected.imu->sample_time_ns);
                    FOGRE_CHECK(record.imu->valid == expected.imu->valid);
                    FOGRE_CHECK_NEAR(record.imu->accel_forward_mps2,
                                     expected.imu->accel_forward_mps2, 1e-12);
                    FOGRE_CHECK_NEAR(record.imu->gyro_yaw_radps, expected.imu->gyro_yaw_radps,
                                     1e-12);
                }
            }
            if (expected.encoder.has_value()) {
                FOGRE_CHECK(record.encoder.has_value());
                if (record.encoder.has_value()) {
                    FOGRE_CHECK(record.encoder->sample_time_ns == expected.encoder->sample_time_ns);
                    FOGRE_CHECK(record.encoder->left_ticks == expected.encoder->left_ticks);
                    FOGRE_CHECK_NEAR(record.encoder->left_distance_m,
                                     expected.encoder->left_distance_m, 1e-12);
                }
            }
            FOGRE_CHECK(record.ranges.size() == expected.range_sensors.size());
            if (!expected.range_sensors.empty() && !record.ranges.empty()) {
                FOGRE_CHECK(record.ranges[0].sample_time_ns ==
                            expected.range_sensors[0].sample_time_ns);
            }
            ++matched_records;
        }
        FOGRE_CHECK(matched_records >= 1U);
    }

    // FRS-54: fixed-input replay feeds recorded tape samples to task kinds the
    // original algorithm never opted into (e.g. Decision/Control) at their true
    // delivery times, never from future samples.
    {
        struct MultirateTapeAlgorithm : IAlgorithm
        {
            struct Record
            {
                fogrescue::core::AlgorithmTaskKind kind;
                TimeNs sim_time_ns;
                bool has_imu;
                bool has_encoder;
                TimeNs imu_sample_time_ns;
                std::size_t range_count;
            };
            std::vector<Record> records;
            auto on_init() -> AlgorithmStatus override
            {
                return AlgorithmStatus::kOk;
            }
            auto on_step(ObservationBundle const& observation, TimeNs sim_time_ns)
                -> AlgorithmResult override
            {
                Record record;
                record.kind = observation.task_kind;
                record.sim_time_ns = sim_time_ns;
                record.has_imu = observation.imu.has_value();
                record.has_encoder = observation.encoder.has_value();
                if (observation.imu.has_value()) {
                    record.imu_sample_time_ns = observation.imu->sample_time_ns;
                }
                record.range_count = observation.range_sensors.size();
                records.push_back(record);
                return {};
            }
            auto on_reset() -> void override {}
            auto on_shutdown() -> void override {}
            auto accepts_task_kind(fogrescue::core::AlgorithmTaskKind) const noexcept
                -> bool override
            {
                return true;
            }
        };
        MultirateTapeAlgorithm tape_algorithm;
        const ResimulationResult tape_result =
            run_resimulation(plan, tape_algorithm, "MultirateTapeAlgorithm");
        FOGRE_CHECK(tape_result.ok);
        std::size_t decision_records = 0U;
        std::size_t control_records = 0U;
        for (const auto& record : tape_algorithm.records) {
            FOGRE_CHECK(record.has_imu);
            FOGRE_CHECK(record.has_encoder);
            FOGRE_CHECK(record.imu_sample_time_ns <= record.sim_time_ns);
            if (record.kind == fogrescue::core::AlgorithmTaskKind::kDecision) {
                ++decision_records;
            } else if (record.kind == fogrescue::core::AlgorithmTaskKind::kControl) {
                ++control_records;
            }
        }
        FOGRE_CHECK(decision_records > 0U);
        FOGRE_CHECK(control_records > 10U);
    }

    // Zero sample IDs in observation-tape entries must not make held samples
    // appear fresh on every physics step, and range sensors must keep their
    // first-seen/configured order (not lexicographic map order).
    {
        auto count_tape_events = [](ResimulationResult const& res) -> std::size_t {
            const Json log_json = Json::parse(res.generated_experiment_json);
            std::size_t count = 0U;
            for (const auto& event : log_json.at("events")) {
                if (event.at("kind") == "observation_tape") {
                    ++count;
                }
            }
            return count;
        };
        ConstantSteerAlgorithm baseline_algorithm;
        const ResimulationResult baseline_result =
            run_resimulation(plan, baseline_algorithm, "TapeBaselineAlgorithm");
        FOGRE_CHECK(baseline_result.ok);
        if (!baseline_result.ok) {
            std::fprintf(stderr, "baseline resim error: %s\n", baseline_result.error.c_str());
        }
        const std::size_t baseline_tape_events =
            baseline_result.ok ? count_tape_events(baseline_result) : 0U;
        FOGRE_CHECK(baseline_tape_events > 0U);

        ResimulationPlan zero_tape_plan = plan;
        for (auto& event : zero_tape_plan.observation_tape) {
            event.sample_id = 0U;
            if (event.imu.has_value()) {
                event.imu->sample_id = 0U;
            }
            if (event.encoder.has_value()) {
                event.encoder->sample_id = 0U;
            }
            if (event.range_sensor.has_value()) {
                event.range_sensor->sample_id = 0U;
            }
            if (event.localization.has_value()) {
                event.localization->sample_id = 0U;
            }
        }
        ConstantSteerAlgorithm zero_algorithm;
        const ResimulationResult zero_result =
            run_resimulation(zero_tape_plan, zero_algorithm, "ZeroTapeIdAlgorithm");
        FOGRE_CHECK(zero_result.ok);
        if (!zero_result.ok) {
            std::fprintf(stderr, "zero tape resim error: %s\n", zero_result.error.c_str());
        }
        FOGRE_CHECK(zero_result.ok && count_tape_events(zero_result) == baseline_tape_events);

        // Range sensor delivery order: append synthetic z_tof then a_tof at the
        // first real range delivery time; first-seen order must be preserved.
        ResimulationPlan order_plan = plan;
        TimeNs first_range_time = 0;
        bool have_range_time = false;
        std::vector<std::string> expected_order;
        for (const auto& event : order_plan.observation_tape) {
            if (!event.range_sensor.has_value()) {
                continue;
            }
            if (!have_range_time) {
                first_range_time = event.time_ns;
                have_range_time = true;
            }
            if (event.time_ns == first_range_time) {
                expected_order.push_back(event.range_sensor->sensor_id);
            }
        }
        FOGRE_CHECK(have_range_time);
        auto make_range_event = [&](std::string const& sensor_id, std::uint64_t sample_id) {
            fogrescue::core::MeasurementDeliveryEvent event;
            event.time_ns = first_range_time;
            event.generation = plan.original_generation;
            event.kind = fogrescue::core::MeasurementKind::kRangeSensor;
            event.device_id = sensor_id;
            event.sample_id = sample_id;
            fogrescue::core::RangeSensorSample sample;
            sample.sensor_id = sensor_id;
            sample.sample_id = sample_id;
            sample.kind = fogrescue::core::RangeSensorKind::kTof;
            sample.sample_time_ns = first_range_time;
            sample.delivery_time_ns = first_range_time;
            sample.valid = true;
            event.range_sensor = sample;
            return event;
        };
        order_plan.observation_tape.push_back(make_range_event("z_tof", 900'001U));
        order_plan.observation_tape.push_back(make_range_event("a_tof", 900'002U));
        std::stable_sort(order_plan.observation_tape.begin(), order_plan.observation_tape.end(),
                         [](fogrescue::core::MeasurementDeliveryEvent const& left,
                            fogrescue::core::MeasurementDeliveryEvent const& right) {
                             return left.time_ns < right.time_ns;
                         });
        expected_order.push_back("z_tof");
        expected_order.push_back("a_tof");
        struct RangeOrderAlgorithm : IAlgorithm
        {
            std::vector<std::string> ids;
            auto on_init() -> AlgorithmStatus override
            {
                return AlgorithmStatus::kOk;
            }
            auto on_step(ObservationBundle const& observation, TimeNs) -> AlgorithmResult override
            {
                if (ids.empty() && !observation.range_sensors.empty()) {
                    for (const auto& sample : observation.range_sensors) {
                        ids.push_back(sample.sensor_id);
                    }
                }
                return {};
            }
            auto on_reset() -> void override {}
            auto on_shutdown() -> void override {}
            auto accepts_task_kind(fogrescue::core::AlgorithmTaskKind) const noexcept
                -> bool override
            {
                return true;
            }
        };
        RangeOrderAlgorithm order_algorithm;
        const ResimulationResult order_result =
            run_resimulation(order_plan, order_algorithm, "RangeOrderAlgorithm");
        FOGRE_CHECK(order_result.ok);
        if (!order_result.ok) {
            std::fprintf(stderr, "range order resim error: %s\n", order_result.error.c_str());
        }
        FOGRE_CHECK(order_algorithm.ids == expected_order);
    }

    // FRS-53: legacy fixed-input replay must not backfill a future first sensor
    // snapshot when no recorded measurement exists at/before the task time.
    {
        ResimulationPlan legacy_plan = plan;
        legacy_plan.observation_tape.clear();
        legacy_plan.observation_inputs.clear();
        legacy_plan.observation_input_timeline.clear();
        ResimulationObservationInputs future_snapshot;
        future_snapshot.time_ns = 10'000'000'000;  // far beyond plan end
        fogrescue::core::SensorSuiteOutput future_sensors;
        fogrescue::core::ImuSample future_imu;
        future_imu.sample_id = 777U;
        future_imu.sample_time_ns = future_snapshot.time_ns;
        future_imu.valid = true;
        future_imu.accel_forward_mps2 = 99.0;
        future_sensors.imu = future_imu;
        future_snapshot.sensor_output = future_sensors;
        legacy_plan.observation_input_timeline.push_back(future_snapshot);
        struct NoFutureSensorAlgorithm : IAlgorithm
        {
            int calls = 0;
            bool saw_any_sensor = false;
            auto on_init() -> AlgorithmStatus override
            {
                return AlgorithmStatus::kOk;
            }
            auto on_step(ObservationBundle const& observation, TimeNs) -> AlgorithmResult override
            {
                ++calls;
                if (observation.imu.has_value() || observation.encoder.has_value() ||
                    !observation.range_sensors.empty()) {
                    saw_any_sensor = true;
                }
                return {};
            }
            auto on_reset() -> void override {}
            auto on_shutdown() -> void override {}
            auto accepts_task_kind(fogrescue::core::AlgorithmTaskKind) const noexcept
                -> bool override
            {
                return true;
            }
        };
        NoFutureSensorAlgorithm no_future_algorithm;
        const ResimulationResult legacy_result =
            run_resimulation(legacy_plan, no_future_algorithm, "NoFutureSensorAlgorithm");
        FOGRE_CHECK(legacy_result.ok);
        FOGRE_CHECK(no_future_algorithm.calls > 0);
        FOGRE_CHECK(!no_future_algorithm.saw_any_sensor);
    }

    // FRS-40 residual: explicit algorithm identity replaces old asset hashes,
    // model identity and records parent experiment lineage.
    {
        ResimulationPlan asset_plan = plan;
        asset_plan.workbench_config.metadata.assets.clear();
        fogrescue::core::WorkbenchAssetFingerprint old_asset;
        old_asset.role = "algorithm_plugin";
        old_asset.file = "old_algorithm.dll";
        old_asset.size_bytes = 10U;
        old_asset.sha256 = "old-sha";
        asset_plan.workbench_config.metadata.assets.push_back(old_asset);
        fogrescue::core::ResimulationAlgorithmIdentity identity;
        identity.algorithm_id = "plugin:new_algorithm.dll";
        identity.algorithm_version = "test-identity";
        identity.model_id = "none";
        identity.algorithm_config_json = "{}";
        fogrescue::core::WorkbenchAssetFingerprint new_asset;
        new_asset.role = "algorithm_plugin";
        new_asset.file = "new_algorithm.dll";
        new_asset.size_bytes = 42U;
        new_asset.sha256 = "new-sha";
        identity.assets.push_back(new_asset);
        ConstantSteerAlgorithm algo;
        const ResimulationResult identity_result = run_resimulation(asset_plan, algo, identity);
        FOGRE_CHECK(identity_result.ok);
        const Json generated = Json::parse(identity_result.generated_experiment_json);
        const Json generated_meta = generated.at("metadata");
        FOGRE_CHECK(generated_meta.at("algorithm_id") == "plugin:new_algorithm.dll");
        FOGRE_CHECK(generated_meta.at("model_id") == "none");
        FOGRE_CHECK(generated_meta.at("parent_experiment").at("generation") == 1);
        bool saw_new_asset = false;
        bool saw_old_asset = false;
        for (const auto& asset : generated_meta.at("assets")) {
            if (asset.at("sha256") == "new-sha") {
                saw_new_asset = true;
            }
            if (asset.at("sha256") == "old-sha") {
                saw_old_asset = true;
            }
        }
        FOGRE_CHECK(saw_new_asset);
        FOGRE_CHECK(!saw_old_asset);
    }

    // Legacy convenience overload (no asset descriptor) preserves the recorded
    // model_id and asset fingerprints instead of erasing them.
    {
        ResimulationPlan legacy_identity_plan = plan;
        legacy_identity_plan.workbench_config.metadata.model_id = "tiny_yolo_detection_onnx";
        legacy_identity_plan.workbench_config.metadata.assets.clear();
        fogrescue::core::WorkbenchAssetFingerprint model_asset;
        model_asset.role = "model_profile";
        model_asset.file = "profile.json";
        model_asset.size_bytes = 12U;
        model_asset.sha256 = "model-sha";
        legacy_identity_plan.workbench_config.metadata.assets.push_back(model_asset);
        ConstantSteerAlgorithm algo;
        const ResimulationResult legacy_identity_result =
            run_resimulation(legacy_identity_plan, algo, "ConstantSteerAlgorithm");
        FOGRE_CHECK(legacy_identity_result.ok);
        if (!legacy_identity_result.ok) {
            std::fprintf(stderr, "legacy identity error: %s\n",
                         legacy_identity_result.error.c_str());
        }
        const Json legacy_meta =
            legacy_identity_result.ok
                ? Json::parse(legacy_identity_result.generated_experiment_json).at("metadata")
                : Json::object();
        FOGRE_CHECK(legacy_meta.at("algorithm_id") == "ConstantSteerAlgorithm");
        FOGRE_CHECK(legacy_meta.at("model_id") == "tiny_yolo_detection_onnx");
        bool saw_model_asset = false;
        for (const auto& asset : legacy_meta.at("assets")) {
            if (asset.value("sha256", "") == "model-sha") {
                saw_model_asset = true;
            }
        }
        FOGRE_CHECK(saw_model_asset);
        ConstantSteerAlgorithm model_algo;
        const ResimulationResult legacy_model_result =
            run_resimulation(legacy_identity_plan, model_algo, "model:new_model_id");
        FOGRE_CHECK(legacy_model_result.ok);
        if (!legacy_model_result.ok) {
            std::fprintf(stderr, "legacy model error: %s\n", legacy_model_result.error.c_str());
        }
        const Json legacy_model_meta =
            legacy_model_result.ok
                ? Json::parse(legacy_model_result.generated_experiment_json).at("metadata")
                : Json::object();
        FOGRE_CHECK(legacy_model_meta.at("model_id") == "new_model_id");
        bool saw_kept_asset = false;
        for (const auto& asset : legacy_model_meta.at("assets")) {
            if (asset.value("sha256", "") == "model-sha") {
                saw_kept_asset = true;
            }
        }
        FOGRE_CHECK(saw_kept_asset);
    }

    // FRS-39: closed-loop mode regenerates visual observations from the new
    // trajectory through an explicit provider instead of replaying old pixels.
    {
        ResimulationOptions closed_options;
        closed_options.experiment_path = log_path;
        closed_options.mode = fogrescue::core::ResimulationMode::kClosedLoop;
        const ResimulationPlan closed_plan = load_resimulation_plan(closed_options);
        FOGRE_CHECK(closed_plan.mode == fogrescue::core::ResimulationMode::kClosedLoop);
        FOGRE_CHECK(closed_plan.frames.empty());
        FOGRE_CHECK(!closed_plan.closed_loop_capture_times_ns.empty());
        ConstantSteerAlgorithm algorithm;
        algorithm.speed_mps = 0.7;
        algorithm.steering_rad = 0.15;
        const ResimulationResult missing_provider =
            run_resimulation(closed_plan, algorithm, "ConstantSteerAlgorithm");
        FOGRE_CHECK(!missing_provider.ok);
        FOGRE_CHECK(!missing_provider.error.empty());
        std::size_t provider_calls = 0U;
        const ResimulationResult closed_result = run_resimulation(
            closed_plan, algorithm, "ConstantSteerAlgorithm", {},
            [&](TimeNs now_ns, WorldSnapshot const& snapshot, std::uint64_t frame_id,
                std::uint64_t generation, ObservationSource source) -> std::optional<Frame> {
                ++provider_calls;
                FOGRE_CHECK(snapshot != nullptr);
                FOGRE_CHECK(generation >= 1U);
                std::vector<std::uint8_t> pixels(8U * 6U, 0x55U);
                const auto vehicle_x = snapshot->physical.vehicle_pose.x_m;
                pixels[0] = static_cast<std::uint8_t>(
                    (static_cast<int>(vehicle_x * 100.0) + static_cast<int>(now_ns / 1'000'000)) &
                    0xFF);
                return Frame(1U, frame_id, generation, now_ns, now_ns, source, 8, 6,
                             PixelFormat::kGray8, std::move(pixels));
            });
        FOGRE_CHECK(closed_result.ok);
        FOGRE_CHECK(closed_result.mode == fogrescue::core::ResimulationMode::kClosedLoop);
        FOGRE_CHECK(provider_calls >= 1U);
        FOGRE_CHECK(closed_result.frames_submitted == provider_calls);
        FOGRE_CHECK(closed_result.generated_event_count > 0U);
        FOGRE_CHECK(!closed_result.matches_original);
        const Json closed_report = Json::parse(closed_result.comparison_json);
        FOGRE_CHECK(closed_report.at("mode") == "closed_loop");
        FOGRE_CHECK(closed_report.at("status") == "ok");

        // FRS-55: provider snapshot timestamp must never be in the future of the
        // capture timestamp it is asked to render.
        std::vector<std::pair<TimeNs, TimeNs>> provider_times;
        ConstantSteerAlgorithm causal_algorithm;
        const ResimulationResult causal_result = run_resimulation(
            closed_plan, causal_algorithm, "ConstantSteerAlgorithm", {},
            [&](TimeNs capture_time_ns, WorldSnapshot const& snapshot, std::uint64_t frame_id,
                std::uint64_t generation, ObservationSource source) -> std::optional<Frame> {
                provider_times.emplace_back(capture_time_ns, snapshot->simulation_time_ns);
                std::vector<std::uint8_t> pixels(8U * 6U, 0x33U);
                return Frame(1U, frame_id, generation, capture_time_ns, capture_time_ns, source, 8,
                             6, PixelFormat::kGray8, std::move(pixels));
            });
        FOGRE_CHECK(causal_result.ok);
        FOGRE_CHECK(!provider_times.empty());
        for (const auto& [capture_time, snapshot_time] : provider_times) {
            FOGRE_CHECK(snapshot_time <= capture_time);
        }

        // FRS-56 core hook: push-style step provider receives snapshots and can
        // drive a complete external observation source.
        std::size_t step_provider_calls = 0U;
        ConstantSteerAlgorithm step_algorithm;
        const ResimulationResult step_result = run_resimulation(
            closed_plan, step_algorithm, "ConstantSteerAlgorithm", {}, {},
            [&](TimeNs now_ns, WorldSnapshot const& snapshot, std::uint64_t generation) {
                ++step_provider_calls;
                std::vector<Frame> frames;
                if (step_provider_calls == 1U) {
                    std::vector<std::uint8_t> pixels(8U * 6U, 0x44U);
                    frames.push_back(Frame(1U, 1U, generation, now_ns, now_ns,
                                           ObservationSource::kScreenCapture, 8, 6,
                                           PixelFormat::kGray8, std::move(pixels)));
                }
                FOGRE_CHECK(snapshot != nullptr);
                return frames;
            });
        FOGRE_CHECK(step_result.ok);
        FOGRE_CHECK(step_provider_calls > 1U);
        FOGRE_CHECK(step_result.frames_submitted == 1U);
    }

    // FRS-55/4.3: closed-loop capture schedule is derived from the manifest
    // device/observation schedule, independent of old delivered observation events.
    {
        const auto schedule_dir = temp_dir / "closed_loop_schedule";
        std::filesystem::create_directories(schedule_dir);
        const auto schedule_log = schedule_dir / "experiment.json";
        const auto schedule_sidecar = schedule_dir / "experiment.frames.bin";
        WorkbenchConfig config;
        config.runtime.session.scene = std::make_shared<fogrescue::core::SceneDefinition>(scene);
        config.runtime.session.master_seed = 123ULL;
        config.runtime.session.physics_step_ns = 10'000'000;
        config.runtime.observation.base_delay_ns = 0;
        config.runtime.observation.max_jitter_ns = 0;
        config.runtime.command.base_delay_ns = 0;
        config.runtime.command.max_jitter_ns = 0;
        config.log.max_events = 512;
        config.frame_store.enabled = true;
        config.frame_store.path = schedule_sidecar;
        config.frame_store.max_bytes = 1024U * 1024U;
        config.frame_store.frame_stride = 1U;
        config.metadata.scenario_id = scene.id;
        config.metadata.scenario_json = scene_json;
        config.metadata.algorithm_id = "DemoVisionAlgorithm";
        config.metadata.renderer_config_json = Json{
            {"initial_virtual_vehicle_pose", {{"x_m", 1.4}, {"y_m", 1.2}, {"yaw_rad", 0.0}}},
            {"observation_source",
             {{"mode", "screen_capture"},
              {"capture_period_ns", 20'000'000},
              {"capture_phase_ns", 0},
              {"start_time_ns", 0}}}}.dump();
        DemoVisionAlgorithm schedule_algorithm(demo_config);
        WorkbenchController controller(config, schedule_algorithm);
        const Frame frame = make_frame(1, controller.runtime().generation(), 0, 0);
        FOGRE_CHECK(controller.submit_frame(frame) == FrameSubmissionResult::kAccepted);
        FOGRE_CHECK(advance_to(controller, 80'000'000));
        const TimeNs later = controller.runtime().now_ns();
        const Frame frame2 = make_frame(2, controller.runtime().generation(), later, later);
        FOGRE_CHECK(controller.submit_frame(frame2) == FrameSubmissionResult::kAccepted);
        FOGRE_CHECK(advance_to(controller, 100'000'000));
        controller.save_experiment_json(schedule_log);
        ResimulationOptions schedule_options;
        schedule_options.experiment_path = schedule_log;
        schedule_options.mode = fogrescue::core::ResimulationMode::kClosedLoop;
        const ResimulationPlan schedule_plan = load_resimulation_plan(schedule_options);
        const std::size_t expected_captures =
            static_cast<std::size_t>(schedule_plan.end_time_ns / 20'000'000) + 1U;
        FOGRE_CHECK(expected_captures > 2U);
        FOGRE_CHECK(schedule_plan.closed_loop_capture_times_ns.size() == expected_captures);
        for (std::size_t i = 0; i < schedule_plan.closed_loop_capture_times_ns.size(); ++i) {
            FOGRE_CHECK(schedule_plan.closed_loop_capture_times_ns[i] ==
                        static_cast<TimeNs>(i) * 20'000'000);
        }
        for (const auto& warning : schedule_plan.warnings) {
            FOGRE_CHECK(warning.find("legacy fallback") == std::string::npos);
        }
    }

    // Unsupported/incomplete experiment inputs are rejected explicitly.
    {
        const Json base_log = Json::parse(read_text(log_path));

        // Asynchronous algorithm mode is wall-clock dependent and not resimulated.
        const auto async_dir = temp_dir / "async";
        std::filesystem::create_directories(async_dir);
        Json async_log = base_log;
        async_log["metadata"]["run_config"]["algorithm_mode"] = "asynchronous_worker";
        write_text(async_dir / "experiment.json", async_log.dump());
        FOGRE_CHECK(throws_resimulation_error([&] {
            ResimulationOptions bad;
            bad.experiment_path = async_dir / "experiment.json";
            (void)load_resimulation_plan(bad);
        }));

        // Mid-run parameter changes cannot be reconstructed generically.
        const auto param_dir = temp_dir / "param_change";
        std::filesystem::create_directories(param_dir);
        Json param_log = base_log;
        param_log["events"].push_back(
            Json{{"sequence", 99999},
                 {"sim_time_ns", 50'000'000},
                 {"session_generation", 1},
                 {"kind", "parameter_change"},
                 {"payload",
                  {{"name", "demo_vision.cruise_speed_mps"}, {"value", 0.8}, {"applied", true}}}});
        write_text(param_dir / "experiment.json", param_log.dump());
        FOGRE_CHECK(throws_resimulation_error([&] {
            ResimulationOptions bad;
            bad.experiment_path = param_dir / "experiment.json";
            (void)load_resimulation_plan(bad);
        }));

        // Mid-run algorithm switching is unsupported.
        const auto switch_dir = temp_dir / "switch";
        std::filesystem::create_directories(switch_dir);
        Json switch_log = base_log;
        switch_log["events"].push_back(
            Json{{"sequence", 99999},
                 {"sim_time_ns", 50'000'000},
                 {"session_generation", 1},
                 {"kind", "active_algorithm"},
                 {"payload",
                  {{"event", "switched"}, {"algorithm_id", "plugin:x.dll"}, {"generation", 1}}}});
        write_text(switch_dir / "experiment.json", switch_log.dump());
        FOGRE_CHECK(throws_resimulation_error([&] {
            ResimulationOptions bad;
            bad.experiment_path = switch_dir / "experiment.json";
            (void)load_resimulation_plan(bad);
        }));

        // Mid-generation manifest identity epochs cannot be reconstructed generically.
        const auto epoch_dir = temp_dir / "manifest_epoch";
        std::filesystem::create_directories(epoch_dir);
        Json epoch_log = base_log;
        epoch_log["events"].push_back(Json{
            {"sequence", 99999},
            {"sim_time_ns", 50'000'000},
            {"session_generation", 1},
            {"kind", "manifest_epoch"},
            {"payload", {{"generation", 1}, {"epoch", 1}, {"metadata", base_log.at("metadata")}}}});
        write_text(epoch_dir / "experiment.json", epoch_log.dump());
        FOGRE_CHECK(throws_resimulation_error([&] {
            ResimulationOptions bad;
            bad.experiment_path = epoch_dir / "experiment.json";
            (void)load_resimulation_plan(bad);
        }));

        // An epoch at or before the generation start (e.g. metadata updated
        // before the first step) is the active manifest for the generation and
        // must be used instead of the immutable initial generation snapshot.
        const auto epoch_start_dir = temp_dir / "manifest_epoch_start";
        std::filesystem::create_directories(epoch_start_dir);
        Json epoch_start_log = base_log;
        Json epoch_start_metadata = base_log.at("metadata");
        epoch_start_metadata["algorithm_id"] = "EpochStartAlgorithm";
        epoch_start_log["metadata"] = epoch_start_metadata;
        epoch_start_log["events"].push_back(Json{
            {"sequence", 99998},
            {"sim_time_ns", 0},
            {"session_generation", 1},
            {"kind", "manifest_epoch"},
            {"payload", {{"generation", 1}, {"epoch", 1}, {"metadata", epoch_start_metadata}}}});
        write_text(epoch_start_dir / "experiment.json", epoch_start_log.dump());
        std::filesystem::copy_file(log_path.parent_path() / "experiment.frames.bin",
                                   epoch_start_dir / "experiment.frames.bin",
                                   std::filesystem::copy_options::overwrite_existing);
        ResimulationOptions epoch_start_options;
        epoch_start_options.experiment_path = epoch_start_dir / "experiment.json";
        bool epoch_start_loaded = false;
        std::string epoch_start_algorithm;
        try {
            const ResimulationPlan epoch_start_plan = load_resimulation_plan(epoch_start_options);
            epoch_start_loaded = true;
            epoch_start_algorithm = epoch_start_plan.workbench_config.metadata.algorithm_id;
        } catch (std::exception const& error) {
            std::fprintf(stderr, "epoch start load error: %s\n", error.what());
        }
        FOGRE_CHECK(epoch_start_loaded);
        FOGRE_CHECK(epoch_start_algorithm == "EpochStartAlgorithm");

        // Logs with dropped events are incomplete and cannot be reconstructed.
        const auto dropped_dir = temp_dir / "dropped";
        std::filesystem::create_directories(dropped_dir);
        Json dropped_log = base_log;
        dropped_log["dropped_events"] = 1;
        write_text(dropped_dir / "experiment.json", dropped_log.dump());
        FOGRE_CHECK(throws_resimulation_error([&] {
            ResimulationOptions bad;
            bad.experiment_path = dropped_dir / "experiment.json";
            (void)load_resimulation_plan(bad);
        }));

        // Missing sidecar: delivered observation references pixels that cannot
        // be read, and no synthetic pixels are fabricated.
        const auto missing_dir = temp_dir / "missing_sidecar";
        std::filesystem::create_directories(missing_dir);
        write_text(missing_dir / "experiment.json", base_log.dump());
        FOGRE_CHECK(throws_resimulation_error([&] {
            ResimulationOptions bad;
            bad.experiment_path = missing_dir / "experiment.json";
            (void)load_resimulation_plan(bad);
        }));

        // Wrong-typed entity_dynamics arrays are rejected rather than silently
        // reconstructed as empty behavior/path lists.
        const auto bad_dynamics_dir = temp_dir / "bad_dynamics";
        std::filesystem::create_directories(bad_dynamics_dir);
        Json bad_dynamics_log = base_log;
        bad_dynamics_log["metadata"]["run_config"]["entity_dynamics"]["behaviors"] = "bad";
        write_text(bad_dynamics_dir / "experiment.json", bad_dynamics_log.dump());
        FOGRE_CHECK(throws_resimulation_error([&] {
            ResimulationOptions bad;
            bad.experiment_path = bad_dynamics_dir / "experiment.json";
            (void)load_resimulation_plan(bad);
        }));

        // Unknown generation is rejected.
        FOGRE_CHECK(throws_resimulation_error([&] {
            ResimulationOptions bad;
            bad.experiment_path = log_path;
            bad.generation = 99;
            (void)load_resimulation_plan(bad);
        }));
    }

    // Generation selection: a resimulated post-reset generation starts at the
    // recorded reset start time and only injects frames from that generation.
    {
        const auto gen_dir = temp_dir / "generation_reset";
        std::filesystem::create_directories(gen_dir);
        const auto gen_log = gen_dir / "experiment.json";
        const auto gen_sidecar = gen_dir / "experiment.frames.bin";
        WorkbenchConfig config;
        config.runtime.session.scene = std::make_shared<fogrescue::core::SceneDefinition>(scene);
        config.runtime.session.master_seed = 99ULL;
        config.runtime.session.physics_step_ns = 5'000'000;
        config.runtime.observation.base_delay_ns = 0;
        config.runtime.observation.max_jitter_ns = 0;
        config.runtime.command.base_delay_ns = 0;
        config.runtime.command.max_jitter_ns = 0;
        config.log.max_events = 512;
        config.frame_store.enabled = true;
        config.frame_store.path = gen_sidecar;
        config.frame_store.max_bytes = 1024U * 1024U;
        config.frame_store.frame_stride = 1U;
        config.metadata.scenario_id = scene.id;
        config.metadata.scenario_json = scene_json;
        config.metadata.algorithm_id = "DemoVisionAlgorithm";
        config.metadata.algorithm_config_json = "{}";
        DemoVisionAlgorithm algorithm(demo_config);
        WorkbenchController controller(config, algorithm);
        const Frame first = make_frame(1, controller.runtime().generation(), 0, 0);
        FOGRE_CHECK(controller.submit_frame(first) == FrameSubmissionResult::kAccepted);
        FOGRE_CHECK(advance_to(controller, 10'000'000));
        {
            fogrescue::core::WorkbenchMetadata gen2_metadata = controller.metadata();
            gen2_metadata.algorithm_id = "Gen2Algorithm";
            controller.update_metadata(std::move(gen2_metadata));
        }
        controller.reset(1'000'000);
        const Frame second = make_frame(2, controller.runtime().generation(), 1'000'000, 1'000'000);
        FOGRE_CHECK(controller.submit_frame(second) == FrameSubmissionResult::kAccepted);
        FOGRE_CHECK(advance_to(controller, 21'000'000));
        controller.save_experiment_json(gen_log);

        ResimulationOptions gen_options;
        gen_options.experiment_path = gen_log;
        const ResimulationPlan gen_plan = load_resimulation_plan(gen_options);
        FOGRE_CHECK(gen_plan.original_generation == 2U);
        FOGRE_CHECK(gen_plan.workbench_config.metadata.algorithm_id == "Gen2Algorithm");
        FOGRE_CHECK(gen_plan.start_time_ns == 1'000'000);
        FOGRE_CHECK(gen_plan.frames.size() == 1U);
        if (!gen_plan.frames.empty()) {
            FOGRE_CHECK(gen_plan.frames[0].frame_id == 2U);
        }
        FOGRE_CHECK(!gen_plan.vehicle_initial_pose.has_value());
        DemoVisionAlgorithm gen_algorithm(demo_config);
        const ResimulationResult gen_result =
            run_resimulation(gen_plan, gen_algorithm, "DemoVisionAlgorithm");
        FOGRE_CHECK(gen_result.ok);
        if (!gen_result.ok) {
            FOGRE_CHECK(gen_result.error.empty());
        }
        FOGRE_CHECK(gen_result.generated_generation == 2U);
        FOGRE_CHECK(gen_result.matches_original);
        FOGRE_CHECK(gen_result.mismatched_events == 0U);
        FOGRE_CHECK(gen_result.frames_submitted == 1U);
        FOGRE_CHECK(gen_result.matched_events > 0U);
    }

    // Experimental kinematic vehicle reconstruction: the steering-driven arc
    // enters a mission zone that the straight-line TestVehicleStub would miss,
    // so a successful normalized match proves the model/parameters were rebuilt.
    {
        const auto kin_dir = temp_dir / "kinematic_vehicle";
        std::filesystem::create_directories(kin_dir);
        const auto kin_log = kin_dir / "experiment.json";
        const auto kin_sidecar = kin_dir / "experiment.frames.bin";
        constexpr char const* kKinematicSceneJson = R"({
          "schema_version": 1,
          "id": "kinematic_resim_scene",
          "status": "experimental_not_official",
          "arena": {"width_m": 3.0, "height_m": 2.0},
          "entities": [
            {"id": "fog_zone_1", "layer": "virtual", "kind": "fog_zone",
             "shape": "zone", "position_m": [1.0, 0.95, 0.0], "yaw_rad": 0.0,
             "extent_m": [0.8, 0.5, 0.5], "collidable": false,
             "virtual_collidable": false, "visible": true,
             "observation_visible": true, "sensor_visible": false,
             "label": "fog"}
          ]
        })";
        const auto kin_scene = fogrescue::core::load_scene_from_json(kKinematicSceneJson);
        ExperimentalKinematicVehicleConfig kinematic_config;
        kinematic_config.wheelbase_m = 0.4;
        kinematic_config.max_front_wheel_rad = 0.6;
        kinematic_config.max_speed_mps = 1.0;
        ExperimentalKinematicVehicleModel model(kinematic_config, Pose2D{0.5, 0.5, 0.0});

        WorkbenchConfig config;
        config.runtime.session.scene =
            std::make_shared<fogrescue::core::SceneDefinition>(kin_scene);
        config.runtime.session.master_seed = 7ULL;
        config.runtime.session.physics_step_ns = 10'000'000;
        config.runtime.observation.base_delay_ns = 0;
        config.runtime.observation.max_jitter_ns = 0;
        config.runtime.command.base_delay_ns = 0;
        config.runtime.command.max_jitter_ns = 0;
        config.runtime.vehicle = &model;
        fogrescue::core::MissionDefinition kinematic_mission;
        kinematic_mission.schema_version = 1;
        kinematic_mission.id = "kinematic_zone_mission";
        kinematic_mission.status = "experimental_not_official";
        MissionRule rule;
        rule.id = "enter_fog";
        rule.type = MissionRuleType::kEnterZone;
        rule.zone_entity_id = "fog_zone_1";
        rule.event_label = "entered_fog_zone";
        kinematic_mission.rules.push_back(rule);
        config.runtime.mission = kinematic_mission;
        config.log.max_events = 1024;
        config.frame_store.enabled = true;
        config.frame_store.path = kin_sidecar;
        config.frame_store.max_bytes = 1024U * 1024U;
        config.frame_store.frame_stride = 1U;
        config.metadata.scenario_id = kin_scene.id;
        config.metadata.scenario_json = kKinematicSceneJson;
        config.metadata.algorithm_id = "ConstantSteerAlgorithm";
        config.metadata.renderer_config_json =
            Json{{"initial_virtual_vehicle_pose", {{"x_m", 0.5}, {"y_m", 0.5}, {"yaw_rad", 0.0}}}}
                .dump();
        ConstantSteerAlgorithm original_algorithm;
        WorkbenchController controller(config, original_algorithm);
        const Frame frame = make_frame(1, controller.runtime().generation(), 0, 0);
        FOGRE_CHECK(controller.submit_frame(frame) == FrameSubmissionResult::kAccepted);
        FOGRE_CHECK(advance_to(controller, 800'000'000));
        controller.save_experiment_json(kin_log);

        ResimulationOptions kin_options;
        kin_options.experiment_path = kin_log;
        const ResimulationPlan kin_plan = load_resimulation_plan(kin_options);
        FOGRE_CHECK(kin_plan.vehicle_model_id == "ExperimentalKinematicVehicleModel");
        FOGRE_CHECK(kin_plan.kinematic_vehicle_config.has_value());
        if (kin_plan.kinematic_vehicle_config.has_value()) {
            FOGRE_CHECK_NEAR(kin_plan.kinematic_vehicle_config->wheelbase_m, 0.4, 1e-12);
            FOGRE_CHECK_NEAR(kin_plan.kinematic_vehicle_config->max_front_wheel_rad, 0.6, 1e-12);
            FOGRE_CHECK_NEAR(kin_plan.kinematic_vehicle_config->max_speed_mps, 1.0, 1e-12);
            FOGRE_CHECK(
                !kin_plan.kinematic_vehicle_config->servo_shaft_to_front_wheel_rad.has_value());
        }
        FOGRE_CHECK(has_event_kind(kin_plan, "mission_event"));
        ConstantSteerAlgorithm resim_algorithm;
        const ResimulationResult result =
            run_resimulation(kin_plan, resim_algorithm, "ConstantSteerAlgorithm");
        FOGRE_CHECK(result.ok);
        if (!result.ok) {
            FOGRE_CHECK(result.error.empty());
        }
        FOGRE_CHECK(result.matches_original);
        FOGRE_CHECK(result.mismatched_events == 0U);
        FOGRE_CHECK(result.frames_submitted == 1U);

        // Corrupted/missing kinematic parameters are rejected explicitly.
        Json bad_vehicle_log = Json::parse(read_text(kin_log));
        bad_vehicle_log["metadata"]["vehicle"]["parameters"]["wheelbase_m"] = 0.0;
        const auto bad_kin_log = kin_dir / "bad_parameters.json";
        write_text(bad_kin_log, bad_vehicle_log.dump());
        FOGRE_CHECK(throws_resimulation_error([&] {
            ResimulationOptions bad;
            bad.experiment_path = bad_kin_log;
            (void)load_resimulation_plan(bad);
        }));
    }

    // Experimental actor behavior reconstruction: a yielding pedestrian pauses
    // while the vehicle approaches and collides; replaying with the rebuilt
    // behavior reproduces the collision and normalized event stream.
    {
        const auto behavior_dir = temp_dir / "behavior_resim";
        std::filesystem::create_directories(behavior_dir);
        const auto behavior_log = behavior_dir / "experiment.json";
        const auto behavior_sidecar = behavior_dir / "experiment.frames.bin";
        constexpr char const* kBehaviorSceneJson = R"({
          "schema_version": 1,
          "id": "behavior_resim_scene",
          "status": "experimental_not_official",
          "arena": {"width_m": 3.0, "height_m": 2.0},
          "entities": [
            {"id": "pedestrian_1", "layer": "virtual", "kind": "virtual_entity",
             "shape": "box", "position_m": [0.3, 0.0, 0.0], "yaw_rad": 0.0,
             "extent_m": [0.2, 0.2, 0.5], "collidable": false,
             "virtual_collidable": true, "visible": true,
             "observation_visible": true, "sensor_visible": false,
             "label": "pedestrian"},
            {"id": "pedestrian_2", "layer": "virtual", "kind": "virtual_entity",
             "shape": "box", "position_m": [2.5, 1.7, 0.0], "yaw_rad": 0.0,
             "extent_m": [0.2, 0.2, 0.5], "collidable": false,
             "virtual_collidable": true, "visible": true,
             "observation_visible": true, "sensor_visible": false,
             "label": "pedestrian"}
          ]
        })";
        const auto behavior_scene = fogrescue::core::load_scene_from_json(kBehaviorSceneJson);
        EntityDynamicsConfig dynamics;
        EntityBehaviorSpec behavior;
        behavior.entity_id = "pedestrian_1";
        behavior.behavior = EntityBehaviorMode::kYieldToVehicle;
        behavior.path_mode = EntityPathMode::kLoop;
        behavior.speed_mps = 0.4;
        behavior.waypoints = {Vec3{0.3, 0.0, 0.0}, Vec3{0.3, 1.0, 0.0}};
        behavior.yield_distance_m = 0.5;
        behavior.resume_delay_s = 0.1;
        dynamics.behaviors.push_back(behavior);
        EntityBehaviorSpec avoider;
        avoider.entity_id = "pedestrian_2";
        avoider.behavior = EntityBehaviorMode::kAvoidEntities;
        avoider.path_mode = EntityPathMode::kPingPong;
        avoider.speed_mps = 0.2;
        avoider.waypoints = {Vec3{2.5, 1.6, 0.0}, Vec3{2.5, 1.9, 0.0}};
        avoider.avoid_distance_m = 0.4;
        avoider.avoid_entity_ids = {"pedestrian_1"};
        avoider.resume_delay_s = 0.1;
        dynamics.behaviors.push_back(avoider);

        TestVehicleStub stub(TestVehicleStubConfig{1.0}, Pose2D{0.0, 0.0, 0.0});
        WorkbenchConfig config;
        config.runtime.session.scene =
            std::make_shared<fogrescue::core::SceneDefinition>(behavior_scene);
        config.runtime.session.master_seed = 5ULL;
        config.runtime.session.physics_step_ns = 10'000'000;
        config.runtime.observation.base_delay_ns = 0;
        config.runtime.observation.max_jitter_ns = 0;
        config.runtime.command.base_delay_ns = 0;
        config.runtime.command.max_jitter_ns = 0;
        config.runtime.vehicle = &stub;
        config.runtime.entity_dynamics = dynamics;
        CollisionConfig collisions;
        collisions.enabled = true;
        collisions.vehicle_radius_m = 0.15;
        collisions.detect_entity_pairs = true;
        config.runtime.collisions = collisions;
        config.log.max_events = 1024;
        config.frame_store.enabled = true;
        config.frame_store.path = behavior_sidecar;
        config.frame_store.max_bytes = 1024U * 1024U;
        config.frame_store.frame_stride = 1U;
        config.metadata.scenario_id = behavior_scene.id;
        config.metadata.scenario_json = kBehaviorSceneJson;
        config.metadata.algorithm_id = "ConstantSteerAlgorithm";
        config.metadata.renderer_config_json =
            Json{{"initial_virtual_vehicle_pose", {{"x_m", 0.0}, {"y_m", 0.0}, {"yaw_rad", 0.0}}}}
                .dump();
        ConstantSteerAlgorithm original_algorithm;
        original_algorithm.steering_rad = 0.0;
        original_algorithm.speed_mps = 1.0;
        {
            WorkbenchController controller(config, original_algorithm);
            const Frame frame = make_frame(1, controller.runtime().generation(), 0, 0);
            FOGRE_CHECK(controller.submit_frame(frame) == FrameSubmissionResult::kAccepted);
            FOGRE_CHECK(advance_to(controller, 500'000'000));
            controller.save_experiment_json(behavior_log);
        }
        ResimulationOptions behavior_options;
        behavior_options.experiment_path = behavior_log;
        const ResimulationPlan behavior_plan = load_resimulation_plan(behavior_options);
        FOGRE_CHECK(behavior_plan.workbench_config.runtime.entity_dynamics.has_value());
        if (behavior_plan.workbench_config.runtime.entity_dynamics.has_value()) {
            const auto& behaviors =
                behavior_plan.workbench_config.runtime.entity_dynamics->behaviors;
            FOGRE_CHECK(behaviors.size() == 2U);
            if (behaviors.size() == 2U) {
                FOGRE_CHECK(behaviors[0].entity_id == "pedestrian_1");
                FOGRE_CHECK(behaviors[0].behavior == EntityBehaviorMode::kYieldToVehicle);
                FOGRE_CHECK_NEAR(behaviors[0].yield_distance_m, 0.5, 1e-12);
                FOGRE_CHECK_NEAR(behaviors[0].resume_delay_s, 0.1, 1e-12);
                FOGRE_CHECK(behaviors[0].waypoints.size() == 2U);
                FOGRE_CHECK(behaviors[1].entity_id == "pedestrian_2");
                FOGRE_CHECK(behaviors[1].behavior == EntityBehaviorMode::kAvoidEntities);
                FOGRE_CHECK_NEAR(behaviors[1].avoid_distance_m, 0.4, 1e-12);
                FOGRE_CHECK(behaviors[1].avoid_entity_ids.size() == 1U);
                if (behaviors[1].avoid_entity_ids.size() == 1U) {
                    FOGRE_CHECK(behaviors[1].avoid_entity_ids[0] == "pedestrian_1");
                }
                FOGRE_CHECK_NEAR(behaviors[1].resume_delay_s, 0.1, 1e-12);
            }
        }
        FOGRE_CHECK(behavior_plan.workbench_config.runtime.collisions.has_value());
        if (behavior_plan.workbench_config.runtime.collisions.has_value()) {
            FOGRE_CHECK(behavior_plan.workbench_config.runtime.collisions->detect_entity_pairs);
        }
        FOGRE_CHECK(has_event_kind(behavior_plan, "collision"));
        ConstantSteerAlgorithm resim_algorithm;
        resim_algorithm.steering_rad = 0.0;
        resim_algorithm.speed_mps = 1.0;
        const ResimulationResult result =
            run_resimulation(behavior_plan, resim_algorithm, "ConstantSteerAlgorithm");
        FOGRE_CHECK(result.ok);
        if (!result.ok) {
            FOGRE_CHECK(result.error.empty());
        }
        FOGRE_CHECK(result.matches_original);
        FOGRE_CHECK(result.mismatched_events == 0U);
        FOGRE_CHECK(result.frames_submitted == 1U);
    }

    std::filesystem::remove_all(temp_dir, ignored);
    return fogrescue::test::summary("test_resimulation");
}
