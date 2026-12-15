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
using fogrescue::core::load_mission_from_file;
using fogrescue::core::load_resimulation_plan;
using fogrescue::core::load_scene_from_file;
using fogrescue::core::LocalizationConfig;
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
    const MissionDefinition mission = load_mission_from_file(mission_path.string(), &scene);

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
        sensors.encoder.enabled = true;
        sensors.encoder.period_ns = 5'000'000;
        sensors.encoder.ticks_per_meter = 1000.0;
        sensors.encoder.speed_noise_sigma_mps = 0.01;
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
        sensors.range_sensors.push_back(tof);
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
        config.runtime.localization = localization;

        CollisionConfig collisions;
        collisions.enabled = true;
        collisions.vehicle_radius_m = 0.15;
        config.runtime.collisions = collisions;

        TargetTimingConfig target_timing;
        target_timing.enabled = true;
        target_timing.service_time_ns = 5'000'000;
        target_timing.realtime = false;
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
    FOGRE_CHECK(plan.workbench_config.runtime.localization.has_value());
    FOGRE_CHECK(plan.workbench_config.runtime.collisions.has_value() &&
                plan.workbench_config.runtime.collisions->enabled);
    FOGRE_CHECK(plan.workbench_config.runtime.mission.has_value());
    FOGRE_CHECK(plan.workbench_config.runtime.entity_dynamics.has_value());
    FOGRE_CHECK(plan.workbench_config.runtime.multirate.has_value());
    FOGRE_CHECK(plan.workbench_config.runtime.target_timing.has_value() &&
                plan.workbench_config.runtime.target_timing->enabled);
    FOGRE_CHECK(plan.workbench_config.runtime.observation.base_delay_ns == 10'000'000);
    FOGRE_CHECK(plan.workbench_config.runtime.command.base_delay_ns == 5'000'000);
    FOGRE_CHECK(plan.workbench_config.runtime.session.master_seed == 424242ULL);
    FOGRE_CHECK(plan.workbench_config.runtime.session.physics_step_ns == 5'000'000);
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
        controller.reset(1'000'000);
        {
            fogrescue::core::WorkbenchMetadata gen2_metadata = controller.metadata();
            gen2_metadata.algorithm_id = "Gen2Algorithm";
            controller.update_metadata(std::move(gen2_metadata));
        }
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
            FOGRE_CHECK(behaviors.size() == 1U);
            if (behaviors.size() == 1U) {
                FOGRE_CHECK(behaviors[0].entity_id == "pedestrian_1");
                FOGRE_CHECK(behaviors[0].behavior == EntityBehaviorMode::kYieldToVehicle);
                FOGRE_CHECK_NEAR(behaviors[0].yield_distance_m, 0.5, 1e-12);
                FOGRE_CHECK_NEAR(behaviors[0].resume_delay_s, 0.1, 1e-12);
                FOGRE_CHECK(behaviors[0].waypoints.size() == 2U);
            }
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
