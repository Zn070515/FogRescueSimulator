#include "fogrescue/core/workbench.hpp"

#include <algorithm>
#include <cstdint>
#include <map>
#include <nlohmann/json.hpp>
#include <span>
#include <stdexcept>
#include <string>
#include <utility>

#include "fogrescue/core/target_chip.hpp"
#include "fogrescue/core/version.hpp"

namespace fogrescue::core {
namespace {

using Json = nlohmann::json;

auto overflow_policy_name(OverflowPolicy policy) -> char const*
{
    return policy == OverflowPolicy::kDropOldest ? "drop_oldest" : "reject_new";
}

auto algorithm_mode_name(AlgorithmExecutionMode mode) -> char const*
{
    return mode == AlgorithmExecutionMode::kAsynchronousWorker ? "asynchronous_worker"
                                                               : "deterministic_synchronous";
}

auto collision_layer_name(WorldLayer layer) -> char const*
{
    switch (layer) {
        case WorldLayer::kPhysical:
            return "physical";
        case WorldLayer::kVirtual:
            return "virtual";
        case WorldLayer::kCompetition:
            return "competition";
    }
    return "unknown";
}

auto interaction_name(InteractionKind interaction) -> char const*
{
    return interaction == InteractionKind::kPhysical ? "physical" : "virtual_task";
}

auto mission_rule_type_name(MissionRuleType type) -> char const*
{
    switch (type) {
        case MissionRuleType::kEnterZone:
            return "enter_zone";
        case MissionRuleType::kExitZone:
            return "exit_zone";
        case MissionRuleType::kStayInZone:
            return "stay_in_zone";
        case MissionRuleType::kTimeout:
            return "timeout";
        case MissionRuleType::kCollision:
            return "collision";
        case MissionRuleType::kCrossLine:
            return "cross_line";
    }
    return "unknown";
}

auto experiment_overflow_name(ExperimentLogOverflow overflow) -> char const*
{
    return overflow == ExperimentLogOverflow::kDropOldest ? "drop_oldest" : "drop_new";
}

auto frame_store_overflow_name(FrameStoreOverflow overflow) -> char const*
{
    return overflow == FrameStoreOverflow::kDropOldest ? "drop_oldest" : "drop_new";
}

auto handoff_name(ControlHandoffBehavior handoff) -> char const*
{
    return handoff == ControlHandoffBehavior::kHold ? "hold" : "stop";
}

auto localization_pose_policy_name(LocalizationPosePolicy policy) -> char const*
{
    switch (policy) {
        case LocalizationPosePolicy::kHoldLast:
            return "hold_last";
        case LocalizationPosePolicy::kInitialPose:
            return "initial_pose";
        case LocalizationPosePolicy::kInvalidDisplay:
            return "invalid_display";
        case LocalizationPosePolicy::kGroundTruthFallback:
            return "ground_truth_fallback";
    }
    return "hold_last";
}

auto task_kind_name(AlgorithmTaskKind kind) -> char const*
{
    switch (kind) {
        case AlgorithmTaskKind::kObservation:
            return "observation";
        case AlgorithmTaskKind::kDecision:
            return "decision";
        case AlgorithmTaskKind::kControl:
            return "control";
        case AlgorithmTaskKind::kEmergency:
            return "emergency";
    }
    return "observation";
}

auto range_sensor_kind_name(RangeSensorKind kind) -> char const*
{
    return kind == RangeSensorKind::kRadar ? "radar" : "tof";
}

auto parse_embedded_json(std::string const& text) -> Json
{
    try {
        Json parsed = Json::parse(text);
        if (parsed.is_object()) {
            return parsed;
        }
    } catch (Json::exception const&) {
    }
    return Json::object();
}

auto sensor_output_to_json(SensorSuiteOutput const& output) -> Json
{
    Json sensors = Json::object();
    if (output.imu.has_value()) {
        const ImuSample& imu = *output.imu;
        sensors["imu"] = Json{{"sample_id", imu.sample_id},
                              {"sample_time_ns", imu.sample_time_ns},
                              {"delivery_time_ns", imu.delivery_time_ns},
                              {"valid", imu.valid},
                              {"accel_forward_mps2", imu.accel_forward_mps2},
                              {"accel_left_mps2", imu.accel_left_mps2},
                              {"accel_up_mps2", imu.accel_up_mps2},
                              {"gyro_yaw_radps", imu.gyro_yaw_radps}};
    } else {
        sensors["imu"] = nullptr;
    }
    if (output.encoder.has_value()) {
        const EncoderSample& encoder = *output.encoder;
        sensors["encoder"] = Json{{"sample_id", encoder.sample_id},
                                  {"sample_time_ns", encoder.sample_time_ns},
                                  {"delivery_time_ns", encoder.delivery_time_ns},
                                  {"valid", encoder.valid},
                                  {"left_distance_m", encoder.left_distance_m},
                                  {"right_distance_m", encoder.right_distance_m},
                                  {"left_speed_mps", encoder.left_speed_mps},
                                  {"right_speed_mps", encoder.right_speed_mps},
                                  {"left_ticks", encoder.left_ticks},
                                  {"right_ticks", encoder.right_ticks}};
    } else {
        sensors["encoder"] = nullptr;
    }
    Json ranges = Json::array();
    for (auto const& sample : output.range_sensors) {
        Json detections = Json::array();
        for (auto const& detection : sample.detections) {
            detections.push_back(
                Json{{"range_m", detection.range_m}, {"bearing_rad", detection.bearing_rad}});
        }
        ranges.push_back(Json{{"sensor_id", sample.sensor_id},
                              {"sample_id", sample.sample_id},
                              {"kind", sample.kind == RangeSensorKind::kRadar ? "radar" : "tof"},
                              {"sample_time_ns", sample.sample_time_ns},
                              {"delivery_time_ns", sample.delivery_time_ns},
                              {"valid", sample.valid},
                              {"detections", std::move(detections)}});
    }
    sensors["range_sensors"] = std::move(ranges);
    return sensors;
}

auto localization_sample_to_json(LocalizationSample const& sample) -> Json
{
    return Json{{"sample_id", sample.sample_id},
                {"sample_time_ns", sample.sample_time_ns},
                {"source_time_ns", sample.source_time_ns},
                {"valid", sample.valid},
                {"x_m", sample.x_m},
                {"y_m", sample.y_m},
                {"yaw_rad", sample.yaw_rad}};
}

auto entity_kind_name(EntityKind kind) -> char const*
{
    switch (kind) {
        case EntityKind::kRoad:
            return "road";
        case EntityKind::kBoundary:
            return "boundary";
        case EntityKind::kRealObstacle:
            return "real_obstacle";
        case EntityKind::kVirtualEntity:
            return "virtual_entity";
        case EntityKind::kQrMarker:
            return "qr_marker";
        case EntityKind::kSign:
            return "sign";
        case EntityKind::kFogZone:
            return "fog_zone";
    }
    return "unknown";
}

auto steering_kind_name(SteeringKind kind) -> char const*
{
    switch (kind) {
        case SteeringKind::kFrontWheelRad:
            return "front_wheel_rad";
        case SteeringKind::kYawRateRadPerS:
            return "yaw_rate_rad_s";
        case SteeringKind::kServoShafRad:
            return "servo_shaft_rad";
    }
    return "unknown";
}

auto pixel_format_name(PixelFormat format) -> char const*
{
    switch (format) {
        case PixelFormat::kRgb8:
            return "rgb8";
        case PixelFormat::kBgr8:
            return "bgr8";
        case PixelFormat::kGray8:
            return "gray8";
    }
    return "unknown";
}

auto observation_source_name(ObservationSource source) -> char const*
{
    switch (source) {
        case ObservationSource::kVirtualCamera:
            return "virtual_camera";
        case ObservationSource::kScreenCapture:
            return "screen_capture";
    }
    return "unknown";
}

auto submission_result_name(FrameSubmissionResult result) -> char const*
{
    switch (result) {
        case FrameSubmissionResult::kAccepted:
            return "accepted";
        case FrameSubmissionResult::kRejectedFull:
            return "rejected_full";
        case FrameSubmissionResult::kStaleGeneration:
            return "stale_generation";
    }
    return "unknown";
}

auto build_metadata_json(WorkbenchConfig const& config) -> std::string
{
    Json metadata = Json::object();
    metadata["manifest_version"] = 4;
    metadata["scenario_id"] = config.metadata.scenario_id;
    metadata["scenario_json"] = config.metadata.scenario_json;
    metadata["algorithm_id"] = config.metadata.algorithm_id;
    metadata["algorithm_version"] = config.metadata.algorithm_version;
    metadata["model_id"] = config.metadata.model_id;
    metadata["build_version"] = std::string(version());

    Json run = Json::object();
    run["physics_step_ns"] = config.runtime.session.physics_step_ns;
    run["master_seed"] = config.runtime.session.master_seed;
    run["scene_id"] = config.runtime.session.scene ? config.runtime.session.scene->id : "";
    run["scene_status"] = config.runtime.session.scene ? config.runtime.session.scene->status : "";
    run["algorithm_mode"] = algorithm_mode_name(config.runtime.algorithm_mode);

    Json observation = Json::object();
    observation["base_delay_ns"] = config.runtime.observation.base_delay_ns;
    observation["max_jitter_ns"] = config.runtime.observation.max_jitter_ns;
    observation["capacity"] = config.runtime.observation.capacity;
    observation["overflow"] = overflow_policy_name(config.runtime.observation.overflow);
    observation["order_policy"] =
        config.runtime.observation.order_policy == ObservationOrderPolicy::kAllowOutOfOrder
            ? "allow_out_of_order"
            : "drop_stale_frame_id";
    run["observation"] = std::move(observation);

    Json command = Json::object();
    command["base_delay_ns"] = config.runtime.command.base_delay_ns;
    command["max_jitter_ns"] = config.runtime.command.max_jitter_ns;
    command["capacity"] = config.runtime.command.capacity;
    command["overflow"] = overflow_policy_name(config.runtime.command.overflow);
    command["speed_sigma_mps"] = config.runtime.command.noise.speed_sigma_mps;
    command["steering_sigma_rad"] = config.runtime.command.noise.steering_sigma_rad;
    run["command"] = std::move(command);
    Json collisions = Json::object();
    collisions["enabled"] =
        config.runtime.collisions.has_value() && config.runtime.collisions->enabled;
    collisions["vehicle_radius_m"] =
        config.runtime.collisions.has_value() ? config.runtime.collisions->vehicle_radius_m : 0.0;
    collisions["entity_pairs_enabled"] =
        config.runtime.collisions.has_value() && config.runtime.collisions->detect_entity_pairs;
    collisions["calibrated"] = false;
    run["collisions"] = std::move(collisions);

    Json sensors = Json::object();
    sensors["configured"] = config.runtime.sensors.has_value();
    if (config.runtime.sensors.has_value()) {
        const SensorSuiteConfig& suite = *config.runtime.sensors;
        Json imu = Json::object();
        imu["enabled"] = suite.imu.enabled;
        imu["period_ns"] = suite.imu.period_ns;
        imu["accel_noise_sigma_mps2"] = suite.imu.accel_noise_sigma_mps2;
        imu["gyro_noise_sigma_radps"] = suite.imu.gyro_noise_sigma_radps;
        imu["gyro_bias_radps"] = suite.imu.gyro_bias_radps;
        imu["gyro_bias_ou_sigma_radps"] = suite.imu.gyro_bias_ou_sigma_radps;
        imu["gyro_bias_ou_tau_s"] = suite.imu.gyro_bias_ou_tau_s;
        imu["accel_scale_error"] = suite.imu.accel_scale_error;
        imu["gyro_scale_error"] = suite.imu.gyro_scale_error;
        imu["accel_bias_forward_mps2"] = suite.imu.accel_bias_forward_mps2;
        imu["accel_bias_left_mps2"] = suite.imu.accel_bias_left_mps2;
        imu["accel_bias_up_mps2"] = suite.imu.accel_bias_up_mps2;
        imu["gravity_mps2"] = suite.imu.gravity_mps2;
        auto burst_fault_json = [](BurstFaultConfig const& fault) {
            return Json{{"enter_probability", fault.enter_probability},
                        {"fault_duration_ns", fault.fault_duration_ns},
                        {"recovery_delay_ns", fault.recovery_delay_ns}};
        };
        imu["burst_fault"] = burst_fault_json(suite.imu.burst_fault);
        sensors["imu"] = std::move(imu);
        Json encoder = Json::object();
        encoder["enabled"] = suite.encoder.enabled;
        encoder["period_ns"] = suite.encoder.period_ns;
        encoder["ticks_per_meter"] = suite.encoder.ticks_per_meter;
        encoder["track_width_m"] = suite.encoder.track_width_m;
        encoder["speed_noise_sigma_mps"] = suite.encoder.speed_noise_sigma_mps;
        encoder["burst_fault"] = burst_fault_json(suite.encoder.burst_fault);
        sensors["encoder"] = std::move(encoder);
        Json ranges = Json::array();
        for (auto const& range : suite.range_sensors) {
            Json item = Json::object();
            item["id"] = range.id;
            item["kind"] = range_sensor_kind_name(range.kind);
            item["enabled"] = range.enabled;
            item["period_ns"] = range.period_ns;
            item["mount_forward_m"] = range.mount_forward_m;
            item["mount_left_m"] = range.mount_left_m;
            item["mount_height_m"] = range.mount_height_m;
            item["beam_angle_rad"] = range.beam_angle_rad;
            item["fov_rad"] = range.fov_rad;
            item["beam_count"] = range.beam_count;
            item["max_range_m"] = range.max_range_m;
            item["range_noise_sigma_m"] = range.range_noise_sigma_m;
            item["bearing_noise_sigma_rad"] = range.bearing_noise_sigma_rad;
            item["dropout_probability"] = range.dropout_probability;
            item["burst_fault"] = burst_fault_json(range.burst_fault);
            ranges.push_back(std::move(item));
        }
        sensors["range_sensors"] = std::move(ranges);
        Json fog = Json::object();
        fog["enabled"] = suite.atmospheric_fog.enabled;
        fog["extinction_per_m"] = suite.atmospheric_fog.extinction_per_m;
        sensors["atmospheric_fog"] = std::move(fog);
        Json shared = Json::object();
        shared["enabled"] = suite.shared_disturbance.enabled;
        shared["period_ns"] = suite.shared_disturbance.period_ns;
        Json covariance = Json::array();
        for (auto const& row : suite.shared_disturbance.covariance) {
            covariance.push_back(row);
        }
        shared["covariance"] = std::move(covariance);
        sensors["shared_disturbance"] = std::move(shared);
        sensors["max_sample_age_ns"] = suite.max_sample_age_ns;
        sensors["calibrated"] = false;
    }
    run["sensors"] = std::move(sensors);

    Json localization = Json::object();
    localization["configured"] = config.runtime.localization.has_value();
    localization["exposed_to_algorithm"] = config.runtime.expose_localization_to_algorithm;
    if (config.runtime.localization.has_value()) {
        const LocalizationConfig& loc = *config.runtime.localization;
        localization["enabled"] = loc.enabled;
        localization["period_ns"] = loc.period_ns;
        localization["latency_ns"] = loc.latency_ns;
        localization["position_noise_sigma_m"] = loc.position_noise_sigma_m;
        localization["yaw_noise_sigma_rad"] = loc.yaw_noise_sigma_rad;
        localization["position_bias_x_m"] = loc.position_bias_x_m;
        localization["position_bias_y_m"] = loc.position_bias_y_m;
        localization["yaw_bias_rad"] = loc.yaw_bias_rad;
        localization["position_drift_ou_sigma_m"] = loc.position_drift_ou_sigma_m;
        localization["yaw_drift_ou_sigma_rad"] = loc.yaw_drift_ou_sigma_rad;
        localization["drift_ou_tau_s"] = loc.drift_ou_tau_s;
        localization["dropout_probability"] = loc.dropout_probability;
        localization["position_random_walk_q_m_per_sqrt_s"] =
            loc.position_random_walk_q_m_per_sqrt_s;
        localization["yaw_random_walk_q_rad_per_sqrt_s"] = loc.yaw_random_walk_q_rad_per_sqrt_s;
        localization["periodic_error"] =
            Json{{"x_amplitude_m", loc.periodic_error.x_amplitude_m},
                 {"y_amplitude_m", loc.periodic_error.y_amplitude_m},
                 {"yaw_amplitude_rad", loc.periodic_error.yaw_amplitude_rad},
                 {"period_s", loc.periodic_error.period_s},
                 {"phase_rad", loc.periodic_error.phase_rad}};
        localization["burst_fault"] =
            Json{{"enter_probability", loc.burst_fault.enter_probability},
                 {"fault_duration_ns", loc.burst_fault.fault_duration_ns},
                 {"recovery_delay_ns", loc.burst_fault.recovery_delay_ns}};
        localization["calibrated"] = false;
    }
    if (config.runtime.localization_fusion.has_value()) {
        const LocalizationFusionConfig& fusion = *config.runtime.localization_fusion;
        localization["fusion"] = Json{{"enabled", fusion.enabled},
                                      {"position_gain", fusion.position_gain},
                                      {"yaw_gain", fusion.yaw_gain},
                                      {"max_extrapolation_ns", fusion.max_extrapolation_ns},
                                      {"history_capacity", fusion.history_capacity},
                                      {"calibrated", false}};
    }
    run["localization"] = std::move(localization);

    Json target_timing = Json::object();
    target_timing["configured"] = config.runtime.target_timing.has_value();
    if (config.runtime.target_timing.has_value()) {
        const TargetTimingConfig& timing = *config.runtime.target_timing;
        target_timing["enabled"] = timing.enabled;
        target_timing["service_time_ns"] = timing.service_time_ns;
        target_timing["observation_service_time_ns"] = timing.observation_service_time_ns;
        target_timing["decision_service_time_ns"] = timing.decision_service_time_ns;
        target_timing["control_service_time_ns"] = timing.control_service_time_ns;
        target_timing["emergency_service_time_ns"] = timing.emergency_service_time_ns;
        target_timing["realtime"] = timing.realtime;
        target_timing["mode"] = timing.mode == TargetTimingMode::kResultLatency
                                    ? "result_latency"
                                    : "execution_service";
        target_timing["late_result_policy"] =
            timing.late_result_policy == TargetLateResultPolicy::kDrop ? "drop" : "apply";
        target_timing["target_chip"] = timing.target_chip;
        target_timing["effective_frequency_hz"] = timing.effective_frequency_hz;
        target_timing["reference_frequency_hz"] = timing.reference_frequency_hz;
        if (!timing.target_chip.empty()) {
            const auto profile = find_target_chip_profile(timing.target_chip);
            if (profile.has_value()) {
                Json chip = Json::object();
                chip["id"] = profile->id;
                chip["display_name"] = profile->display_name;
                chip["vendor"] = profile->vendor;
                chip["isa"] = profile->isa;
                chip["cpu_core"] = profile->cpu_core;
                chip["core_count"] = profile->core_count;
                chip["max_frequency_hz"] = profile->max_frequency_hz;
                chip["l1i_bytes"] = profile->l1i_bytes;
                chip["l1d_bytes"] = profile->l1d_bytes;
                chip["l2_bytes"] = profile->l2_bytes;
                chip["memory_description"] = profile->memory_description;
                chip["integrated_ram_bytes"] = profile->integrated_ram_bytes;
                chip["peripherals"] = Json{{"pwm_channels", profile->pwm_channels},
                                           {"timer_groups", profile->timer_groups},
                                           {"adc_channels", profile->adc_channels},
                                           {"adc_resolution_bits", profile->adc_resolution_bits},
                                           {"usb2_ports", profile->usb2_ports},
                                           {"lcd_interfaces", profile->lcd_interfaces},
                                           {"gmac_interfaces", profile->gmac_interfaces},
                                           {"can_fd_interfaces", profile->can_fd_interfaces},
                                           {"spi_interfaces", profile->spi_interfaces},
                                           {"i2c_interfaces", profile->i2c_interfaces},
                                           {"uart_interfaces", profile->uart_interfaces},
                                           {"gpio_count", profile->gpio_count}};
                chip["has_npu"] = profile->has_npu;
                chip["has_gpu"] = profile->has_gpu;
                chip["has_mipi_csi"] = profile->has_mipi_csi;
                chip["evidence_status"] = profile->evidence_status;
                chip["source_document"] = profile->source_document;
                chip["source_url"] = profile->source_url;
                chip["data_verified_date"] = profile->data_verified_date;
                chip["not_cycle_accurate"] = true;
                target_timing["chip_profile"] = std::move(chip);
            }
        }
    }
    run["target_timing"] = std::move(target_timing);

    Json dynamics = Json::object();
    dynamics["configured"] = config.runtime.entity_dynamics.has_value();
    if (config.runtime.entity_dynamics.has_value()) {
        Json motions = Json::array();
        for (auto const& motion : config.runtime.entity_dynamics->motions) {
            Json item = Json::object();
            item["entity_id"] = motion.entity_id;
            item["vx_mps"] = motion.velocity_mps.x;
            item["vy_mps"] = motion.velocity_mps.y;
            item["vz_mps"] = motion.velocity_mps.z;
            motions.push_back(std::move(item));
        }
        dynamics["motions"] = std::move(motions);
        Json paths = Json::array();
        for (auto const& path : config.runtime.entity_dynamics->paths) {
            Json item = Json::object();
            item["entity_id"] = path.entity_id;
            item["speed_mps"] = path.speed_mps;
            item["mode"] = path.mode == EntityPathMode::kPingPong ? "pingpong" : "loop";
            Json points = Json::array();
            for (auto const& point : path.waypoints) {
                points.push_back(Json{{"x_m", point.x}, {"y_m", point.y}, {"z_m", point.z}});
            }
            item["waypoints"] = std::move(points);
            paths.push_back(std::move(item));
        }
        dynamics["paths"] = std::move(paths);
        Json behaviors = Json::array();
        for (auto const& behavior : config.runtime.entity_dynamics->behaviors) {
            Json item = Json::object();
            item["entity_id"] = behavior.entity_id;
            item["behavior"] = [&]() -> char const* {
                switch (behavior.behavior) {
                    case EntityBehaviorMode::kYieldToVehicle:
                        return "yield_to_vehicle";
                    case EntityBehaviorMode::kAvoidEntities:
                        return "avoid_entities";
                    case EntityBehaviorMode::kDwellPatrol:
                        return "dwell_patrol";
                }
                return "dwell_patrol";
            }();
            item["path_mode"] =
                behavior.path_mode == EntityPathMode::kPingPong ? "pingpong" : "loop";
            item["speed_mps"] = behavior.speed_mps;
            item["start_delay_s"] = behavior.start_delay_s;
            item["yield_distance_m"] = behavior.yield_distance_m;
            item["resume_delay_s"] = behavior.resume_delay_s;
            item["avoid_distance_m"] = behavior.avoid_distance_m;
            item["avoid_entity_ids"] = behavior.avoid_entity_ids;
            item["dwell_times_s"] = behavior.dwell_times_s;
            Json points = Json::array();
            for (auto const& point : behavior.waypoints) {
                points.push_back(Json{{"x_m", point.x}, {"y_m", point.y}, {"z_m", point.z}});
            }
            item["waypoints"] = std::move(points);
            behaviors.push_back(std::move(item));
        }
        dynamics["behaviors"] = std::move(behaviors);
    }
    run["entity_dynamics"] = std::move(dynamics);
    run["sensor_triggered_algorithm"] = config.runtime.sensor_triggered_algorithm;
    run["control_handoff"] = handoff_name(config.runtime.control_handoff);
    run["virtual_frame_transform"] = {
        {"scale", config.runtime.virtual_frame_transform.scale},
        {"yaw_rad", config.runtime.virtual_frame_transform.yaw_rad},
        {"offset_x_m", config.runtime.virtual_frame_transform.offset_x_m},
        {"offset_y_m", config.runtime.virtual_frame_transform.offset_y_m}};
    run["virtual_task_pose_source"] =
        config.runtime.virtual_task_pose_source == VirtualTaskPoseSource::kVirtualObservedPose
            ? "virtual_observed_pose"
            : "virtual_ground_truth";
    run["localization_pose_policy"] =
        localization_pose_policy_name(config.runtime.localization_pose_policy);
    Json multirate = Json::object();
    multirate["configured"] = config.runtime.multirate.has_value();
    if (config.runtime.multirate.has_value()) {
        const MultiRateScheduleConfig& schedule = *config.runtime.multirate;
        multirate["enabled"] = schedule.enabled;
        multirate["decision_enabled"] = schedule.decision_enabled;
        multirate["decision_period_ns"] = schedule.decision_period_ns;
        multirate["control_enabled"] = schedule.control_enabled;
        multirate["control_period_ns"] = schedule.control_period_ns;
    }
    run["multirate"] = std::move(multirate);
    run["renderer"] = parse_embedded_json(config.metadata.renderer_config_json);
    run["algorithm_config"] = parse_embedded_json(config.metadata.algorithm_config_json);
    if (!config.metadata.parent_experiment.empty()) {
        metadata["parent_experiment"] = {{"experiment", config.metadata.parent_experiment},
                                         {"generation", config.metadata.parent_generation}};
    }
    metadata["run_config"] = std::move(run);

    Json recording = Json::object();
    recording["record_frame_pixels"] = config.record_frame_pixels;
    recording["max_recorded_frame_bytes"] = config.max_recorded_frame_bytes;
    recording["max_events"] = config.log.max_events;
    recording["overflow"] = experiment_overflow_name(config.log.overflow);
    const bool frame_store_active = config.frame_store.enabled && !config.frame_store.path.empty();
    const char* compression_name = "auto_frsq_inter";
    if (config.frame_store.compression == FrameStoreCompression::kRawOnly) {
        compression_name = "raw";
    } else if (config.frame_store.compression == FrameStoreCompression::kAutoFrsq) {
        compression_name = "auto_frsq";
    }
    recording["frame_store"] = {
        {"enabled", frame_store_active},
        {"format", "FGFS"},
        {"format_version", kFrameStoreFormatVersion},
        {"file", frame_store_active ? config.frame_store.path.filename().string() : ""},
        {"max_bytes", config.frame_store.max_bytes},
        {"overflow", frame_store_overflow_name(config.frame_store.overflow)},
        {"compression", compression_name},
        {"max_inter_frames", config.frame_store.max_inter_frames},
        {"frame_stride", config.frame_store.frame_stride},
        {"async_writes", config.frame_store.async_writes},
        {"queue_capacity", config.frame_store.queue_capacity},
        {"max_queued_bytes", config.frame_store.max_queued_bytes}};
    metadata["recording"] = std::move(recording);
    metadata["determinism"] =
        "fixed-seed synchronous simulation is deterministic in simulation time; "
        "wall-clock durations and asynchronous worker scheduling are non-deterministic";
    Json vehicle = Json::object();
    if (config.runtime.vehicle != nullptr) {
        vehicle["model_id"] = std::string(config.runtime.vehicle->model_id());
        vehicle["calibration_status"] = std::string(config.runtime.vehicle->calibration_status());
        vehicle["calibrated"] = config.runtime.vehicle->is_calibrated();
        vehicle["parameters"] = parse_embedded_json(config.runtime.vehicle->parameters_json());
    } else {
        vehicle["model_id"] = "";
        vehicle["calibration_status"] = "NO_VEHICLE_MODEL";
        vehicle["calibrated"] = true;
    }
    metadata["vehicle"] = std::move(vehicle);
    Json mission = Json::object();
    if (config.runtime.mission.has_value()) {
        mission["id"] = config.runtime.mission->id;
        mission["status"] = config.runtime.mission->status;
        mission["schema_version"] = config.runtime.mission->schema_version;
        mission["rule_count"] = config.runtime.mission->rules.size();
        Json rules = Json::array();
        for (auto const& rule : config.runtime.mission->rules) {
            Json item = Json::object();
            item["id"] = rule.id;
            item["type"] = mission_rule_type_name(rule.type);
            item["zone_entity_id"] = rule.zone_entity_id;
            item["target_entity_id"] = rule.target_entity_id;
            if (rule.type == MissionRuleType::kCrossLine) {
                item["line_start_m"] = Json::array({rule.line_start_x_m, rule.line_start_y_m});
                item["line_end_m"] = Json::array({rule.line_end_x_m, rule.line_end_y_m});
            }
            item["duration_ns"] = rule.duration_ns;
            item["event_label"] = rule.event_label;
            item["repeat"] = rule.repeat;
            item["on_recovery"] =
                rule.recovery_policy == MissionRecoveryPolicy::kTrigger ? "trigger" : "suppress";
            rules.push_back(std::move(item));
        }
        mission["rules"] = std::move(rules);
    } else {
        mission["id"] = "";
        mission["status"] = "NONE";
        mission["schema_version"] = 0;
        mission["rule_count"] = 0;
        mission["rules"] = Json::array();
    }
    metadata["mission"] = std::move(mission);
    Json assets = Json::array();
    for (auto const& asset : config.metadata.assets) {
        assets.push_back(Json{{"role", asset.role},
                              {"file", asset.file},
                              {"size_bytes", asset.size_bytes},
                              {"sha256", asset.sha256}});
    }
    metadata["assets"] = std::move(assets);
    return metadata.dump();
}

}  // namespace

WorkbenchController::WorkbenchController(WorkbenchConfig config, IAlgorithm& algorithm)
    : config_(std::move(config)),
      recorder_(config_.log, build_metadata_json(config_)),
      runtime_(config_.runtime, algorithm)
{
    if (config_.frame_store.frame_stride == 0U) {
        throw std::invalid_argument("workbench frame_store.frame_stride must be positive");
    }
    if (config_.frame_store.enabled && !config_.frame_store.path.empty()) {
        FrameStoreConfig store_config;
        store_config.path = config_.frame_store.path;
        store_config.max_bytes = config_.frame_store.max_bytes;
        store_config.overflow = config_.frame_store.overflow;
        store_config.compression = config_.frame_store.compression;
        store_config.max_inter_frames = config_.frame_store.max_inter_frames;
        store_config.async_writes = config_.frame_store.async_writes;
        store_config.queue_capacity = config_.frame_store.queue_capacity;
        store_config.max_queued_bytes = config_.frame_store.max_queued_bytes;
        frame_store_ = std::make_unique<ExperimentFrameStore>(store_config);
    }
    runtime_.set_event_callbacks(RuntimeEventCallbacks{
        [this](DeliveredObservation const& observation) {
            record_observation(runtime_.now_ns(), observation);
        },
        [this](DebugOutput const& debug) { record_debug_output(runtime_.now_ns(), debug); },
        [this](AlgorithmTimingRecord const& timing) { record_timing(runtime_.now_ns(), timing); },
        [this](AppliedCommand const& command) { record_command(runtime_.now_ns(), command); },
        [this](std::string const& message) { record_error_event(runtime_.now_ns(), message); },
        [this](MissionEvent const& event) { record_mission_event(event.time_ns, event); },
        [this](EntityCollisionEvent const& event) { record_collision_event(event.time_ns, event); },
        [this](EntityPairCollisionEvent const& event) {
            record_entity_pair_collision_event(event.time_ns, event);
        },
        [this](AlgorithmTaskEvent const& event) { record_task_event(event.time_ns, event); },
        [this](MeasurementDeliveryEvent const& event) {
            record_measurement_delivery(event.time_ns, event);
        },
    });
    Json payload = Json::object();
    payload["generation"] = runtime_.generation();
    payload["start_ns"] = runtime_.now_ns();
    recorder_.set_generation_manifest(runtime_.generation(), recorder_.metadata_json());
    recorder_.record(runtime_.now_ns(), "session_start", payload.dump(), runtime_.generation());
    if (runtime_.error_count() > 0U) {
        record_error_event(runtime_.now_ns(), runtime_.last_error());
    }
}

WorkbenchController::~WorkbenchController() = default;

auto WorkbenchController::runtime() noexcept -> SimulationRuntime&
{
    return runtime_;
}

auto WorkbenchController::runtime() const noexcept -> SimulationRuntime const&
{
    return runtime_;
}

auto WorkbenchController::config() const noexcept -> WorkbenchConfig const&
{
    return config_;
}

void WorkbenchController::pause() noexcept
{
    runtime_.pause();
}

void WorkbenchController::resume() noexcept
{
    runtime_.resume();
}

auto WorkbenchController::is_paused() const noexcept -> bool
{
    return runtime_.is_paused();
}

auto WorkbenchController::run_step() -> bool
{
    return runtime_.step_physics();
}

auto WorkbenchController::step_once() -> bool
{
    const bool was_paused = runtime_.is_paused();
    if (!was_paused) {
        return run_step();
    }
    runtime_.resume();
    const bool stepped = runtime_.step_physics();
    runtime_.pause();
    return stepped;
}

auto WorkbenchController::advance_to(TimeNs target_ns) -> std::int64_t
{
    if (runtime_.is_paused() || target_ns <= runtime_.now_ns()) {
        return 0;
    }
    const DurationNs step_ns = config_.runtime.session.physics_step_ns;
    std::int64_t steps = 0;
    while (target_ns - runtime_.now_ns() >= step_ns) {
        if (!runtime_.step_physics()) {
            break;
        }
        ++steps;
    }
    return steps;
}

void WorkbenchController::reset(TimeNs start_ns)
{
    const std::uint64_t old_generation = runtime_.generation();
    runtime_.reset(start_ns);
    identity_epoch_ = 0;

    Json payload = Json::object();
    payload["old_generation"] = old_generation;
    payload["new_generation"] = runtime_.generation();
    payload["start_ns"] = start_ns;
    recorder_.set_generation_manifest(runtime_.generation(), recorder_.metadata_json());
    recorder_.record(start_ns, "session_reset", payload.dump(), runtime_.generation());
}

auto WorkbenchController::submit_frame(Frame const& frame) -> FrameSubmissionResult
{
    const FrameSubmissionResult result = runtime_.submit_frame(frame);
    Json payload = Json::object();
    payload["result"] = submission_result_name(result);
    payload["frame_id"] = frame.frame_id();
    payload["session_generation"] = frame.session_generation();
    payload["capture_time_ns"] = frame.capture_time_ns();
    payload["delivery_time_ns"] = frame.delivery_time_ns();
    payload["width"] = frame.width();
    payload["height"] = frame.height();
    payload["pixel_format"] = pixel_format_name(frame.pixel_format());
    payload["channels"] = frame.channels();
    payload["byte_size"] = frame.byte_size();
    recorder_.record(runtime_.now_ns(), "frame_submit", payload.dump(), runtime_.generation());
    return result;
}

void WorkbenchController::apply_parameter_change(std::string const& name,
                                                 std::string const& value_json,
                                                 std::function<void()> apply)
{
    if (name.empty()) {
        throw ExperimentLogError("parameter name must not be empty");
    }
    Json value;
    try {
        value = Json::parse(value_json);
    } catch (Json::exception const& error) {
        throw ExperimentLogError(std::string("invalid parameter value JSON: ") + error.what());
    }
    const bool applied = apply != nullptr;
    if (apply) {
        apply();
    }
    Json payload = Json::object();
    payload["name"] = name;
    payload["value"] = std::move(value);
    payload["applied"] = applied;
    recorder_.record(runtime_.now_ns(), "parameter_change", payload.dump(), runtime_.generation());
}

auto WorkbenchController::telemetry() const -> WorkbenchTelemetry
{
    WorkbenchTelemetry telemetry;
    telemetry.sim_time_ns = runtime_.now_ns();
    telemetry.generation = runtime_.generation();
    telemetry.identity_epoch = identity_epoch_;
    telemetry.paused = runtime_.is_paused();
    telemetry.healthy = runtime_.is_healthy();

    telemetry.observation_pending = runtime_.observation_pending_count();
    telemetry.observation_rejected_full = runtime_.observation_rejected_full_count();
    telemetry.observation_dropped = runtime_.observation_dropped_count();
    telemetry.observation_stale_rejected = runtime_.observation_stale_rejected_count();
    telemetry.observation_stale_discarded = runtime_.observation_stale_discarded_count();
    telemetry.observation_out_of_order_dropped = runtime_.observation_out_of_order_dropped_count();

    telemetry.command_pending = runtime_.command_pending_count();
    telemetry.command_rejected_full = runtime_.command_rejected_full_count();
    telemetry.command_dropped = runtime_.command_dropped_count();
    telemetry.command_stale_rejected = runtime_.command_stale_rejected_count();
    telemetry.command_out_of_order_rejected = runtime_.command_out_of_order_rejected_count();
    telemetry.command_invalid_rejected = runtime_.command_invalid_rejected_count();
    telemetry.history_dropped = runtime_.history_dropped_count();

    telemetry.submitted_commands = runtime_.submitted_command_count();
    telemetry.delivered_observations = runtime_.delivered_observation_count();
    telemetry.effective_commands = runtime_.effective_command_count();
    telemetry.algorithm_errors = runtime_.error_count();
    telemetry.dropped_algorithm_jobs = runtime_.dropped_algorithm_jobs();
    telemetry.stale_algorithm_results = runtime_.stale_algorithm_results();

    telemetry.recorded_events = recorder_.events().size();
    telemetry.dropped_events = recorder_.dropped_events();
    telemetry.frame_pixels_truncated = frame_pixels_truncated_;

    const auto& observations = runtime_.delivered_observations();
    if (!observations.empty()) {
        const DeliveredObservation& latest = observations.back();
        const TimeNs age = runtime_.now_ns() - latest.frame.capture_time_ns();
        if (age >= 0) {
            telemetry.latest_frame_age_ns = age;
        }
        const DurationNs latency = latest.actual_delivery_time_ns - latest.frame.capture_time_ns();
        if (latency >= 0) {
            telemetry.latest_observation_latency_ns = latency;
        }
        const DurationNs lag = latest.actual_delivery_time_ns - latest.target_delivery_time_ns;
        telemetry.latest_observation_lag_ns = lag;
    }
    const auto& timings = runtime_.algorithm_timings();
    if (!timings.empty()) {
        telemetry.last_algorithm_wall_duration_ns = timings.back().wall_duration_ns;
        telemetry.last_algorithm_application_time_ns = timings.back().application_time_ns;
    }
    if (auto const* vehicle = runtime_.vehicle_model(); vehicle != nullptr) {
        telemetry.vehicle_model_id = std::string(vehicle->model_id());
        telemetry.vehicle_calibration_status = std::string(vehicle->calibration_status());
        telemetry.vehicle_calibrated = vehicle->is_calibrated();
    }
    if (auto const* mission = runtime_.mission_engine(); mission != nullptr) {
        telemetry.mission_id = mission->definition().id;
        telemetry.mission_status = mission->definition().status;
    }
    telemetry.mission_events_recorded = runtime_.mission_events_recorded();
    telemetry.collision_events_recorded = runtime_.collision_event_count();
    telemetry.entity_pair_collision_events_recorded = runtime_.entity_pair_collision_event_count();
    telemetry.target_timing_enabled =
        config_.runtime.target_timing.has_value() && config_.runtime.target_timing->enabled;
    if (config_.runtime.target_timing.has_value() &&
        !config_.runtime.target_timing->target_chip.empty()) {
        if (const auto profile =
                find_target_chip_profile(config_.runtime.target_timing->target_chip);
            profile.has_value()) {
            const auto& timing = *config_.runtime.target_timing;
            telemetry.target_chip_id = profile->id;
            telemetry.target_chip_max_frequency_hz = profile->max_frequency_hz;
            telemetry.target_effective_frequency_hz = timing.effective_frequency_hz == 0U
                                                          ? profile->max_frequency_hz
                                                          : timing.effective_frequency_hz;
            telemetry.target_reference_frequency_hz = timing.reference_frequency_hz == 0U
                                                          ? telemetry.target_effective_frequency_hz
                                                          : timing.reference_frequency_hz;
        }
    }
    telemetry.target_timing_dropped_jobs = runtime_.target_timing_dropped_jobs();
    if (!timings.empty()) {
        const AlgorithmTimingRecord& last = timings.back();
        telemetry.last_target_service_time_ns = last.target_service_time_ns;
        telemetry.last_target_completion_time_ns = last.target_completion_time_ns;
        telemetry.last_target_deadline_missed = last.target_deadline_missed;
    }
    telemetry.sensor_triggered_algorithm_steps = runtime_.sensor_triggered_algorithm_steps();
    telemetry.decision_task_steps = runtime_.decision_task_steps();
    telemetry.control_task_steps = runtime_.control_task_steps();
    telemetry.emergency_task_steps = runtime_.emergency_task_steps();
    telemetry.observation_task_stats =
        runtime_.algorithm_task_stats(AlgorithmTaskKind::kObservation);
    telemetry.decision_task_stats = runtime_.algorithm_task_stats(AlgorithmTaskKind::kDecision);
    telemetry.control_task_stats = runtime_.algorithm_task_stats(AlgorithmTaskKind::kControl);
    telemetry.emergency_task_stats = runtime_.algorithm_task_stats(AlgorithmTaskKind::kEmergency);
    telemetry.control_handoffs = runtime_.control_handoffs();
    telemetry.epoch_discarded_results = runtime_.epoch_discarded_results();
    telemetry.frame_store_flush_ok = frame_store_flush_ok_;
    telemetry.frame_store_committed_frames = frame_store_committed_frames_;
    telemetry.frame_store_failed_frames = frame_store_failed_frames_;
    telemetry.frame_store_evicted_frames = frame_store_evicted_frames_;
    telemetry.resimulation_capable = resimulation_capable_;
    return telemetry;
}

auto WorkbenchController::frame_store_stats() const -> FrameStoreStats
{
    if (frame_store_) {
        return frame_store_->stats();
    }
    FrameStoreStats stats;
    stats.enabled = false;
    stats.healthy = true;
    stats.max_bytes = config_.frame_store.max_bytes;
    stats.file = config_.frame_store.path.filename().string();
    return stats;
}

auto WorkbenchController::recorder() noexcept -> ExperimentRecorder&
{
    return recorder_;
}

auto WorkbenchController::recorder() const noexcept -> ExperimentRecorder const&
{
    return recorder_;
}

void WorkbenchController::update_metadata(WorkbenchMetadata metadata)
{
    config_.metadata = std::move(metadata);
    const std::string json = build_metadata_json(config_);
    if (json == recorder_.metadata_json()) {
        return;
    }
    recorder_.update_metadata(json, runtime_.generation());
    ++identity_epoch_;
    Json payload = Json::object();
    payload["generation"] = runtime_.generation();
    payload["epoch"] = identity_epoch_;
    try {
        payload["metadata"] = Json::parse(json);
    } catch (Json::exception const&) {
        payload["metadata"] = Json::object();
    }
    recorder_.record(runtime_.now_ns(), "manifest_epoch", payload.dump(), runtime_.generation());
}

auto WorkbenchController::metadata() const noexcept -> WorkbenchMetadata const&
{
    return config_.metadata;
}

void WorkbenchController::refresh_frame_store_integrity() const
{
    sync_frame_store_receipts();
}

void WorkbenchController::sync_frame_store_receipts() const
{
    bool flush_ok = true;
    std::map<std::uint64_t, FrameStoreReceipt> receipts;
    if (frame_store_) {
        flush_ok = frame_store_->flush();
        for (const auto& receipt : frame_store_->receipts()) {
            receipts.emplace(receipt.record_index, receipt);
        }
    }
    std::uint64_t committed = 0U;
    std::uint64_t failed = frame_store_immediate_failures_;
    std::uint64_t evicted = 0U;
    Json missing_indices = Json::array();
    Json evicted_indices = Json::array();
    Json failed_indices = Json::array();
    for (const auto& [sequence, record_index] : frame_store_refs_) {
        auto receipt_it = receipts.find(record_index);
        FrameStoreRecordState state = FrameStoreRecordState::kDroppedIo;
        const FrameStoreReceipt* receipt = nullptr;
        if (receipt_it != receipts.end()) {
            receipt = &receipt_it->second;
            state = receipt->state;
        }
        const auto state_name = [&]() -> char const* {
            switch (state) {
                case FrameStoreRecordState::kQueued:
                    return "queued";
                case FrameStoreRecordState::kCommitted:
                    return "committed";
                case FrameStoreRecordState::kDroppedBudget:
                    return "dropped_budget";
                case FrameStoreRecordState::kDroppedIo:
                    return "dropped_io";
                case FrameStoreRecordState::kEvicted:
                    return "evicted";
                case FrameStoreRecordState::kDroppedQueue:
                    return "dropped_queue";
            }
            return "unknown";
        }();
        const char* omitted_reason = "frame_store_io";
        switch (state) {
            case FrameStoreRecordState::kQueued:
                omitted_reason = "frame_store_queued";
                break;
            case FrameStoreRecordState::kCommitted:
                break;
            case FrameStoreRecordState::kDroppedBudget:
                omitted_reason = "frame_store_budget";
                break;
            case FrameStoreRecordState::kDroppedIo:
                omitted_reason = "frame_store_io";
                break;
            case FrameStoreRecordState::kEvicted:
                omitted_reason = "frame_store_evicted";
                break;
            case FrameStoreRecordState::kDroppedQueue:
                omitted_reason = "frame_store_queue";
                break;
        }
        if (state == FrameStoreRecordState::kCommitted) {
            ++committed;
        } else if (state == FrameStoreRecordState::kEvicted) {
            ++evicted;
            evicted_indices.push_back(record_index);
            missing_indices.push_back(record_index);
        } else {
            ++failed;
            failed_indices.push_back(record_index);
            missing_indices.push_back(record_index);
        }
        const auto& events = recorder_.events();
        const auto event_it =
            std::find_if(events.begin(), events.end(),
                         [&](ExperimentEvent const& event) { return event.sequence == sequence; });
        if (event_it == events.end()) {
            continue;
        }
        Json payload = Json::object();
        try {
            Json parsed = Json::parse(event_it->payload_json);
            if (parsed.is_object()) {
                payload = std::move(parsed);
            }
        } catch (Json::exception const&) {
            continue;
        }
        payload["frame_store_state"] = state_name;
        payload["frame_pixels_recorded"] = state == FrameStoreRecordState::kCommitted;
        if (state == FrameStoreRecordState::kCommitted) {
            payload.erase("frame_pixels_omitted_reason");
            if (receipt != nullptr) {
                Json ref = payload.value("frame_store", Json::object());
                if (!ref.is_object()) {
                    ref = Json::object();
                }
                ref["file"] = receipt->ref.file;
                ref["record_index"] = receipt->ref.record_index;
                ref["payload_bytes"] = receipt->ref.payload_bytes;
                ref["stored_bytes"] = receipt->ref.stored_bytes;
                ref["crc32"] = receipt->ref.crc32;
                payload["frame_store"] = std::move(ref);
            }
        } else {
            payload["frame_pixels_omitted_reason"] = omitted_reason;
        }
        (void)recorder_.update_event_payload(sequence, payload.dump());
    }
    bool resimulation_capable = flush_ok && recorder_.dropped_events() == 0U;
    if (resimulation_capable) {
        for (const auto& event : recorder_.events()) {
            if (event.kind != "observation" && event.kind != "frame_submit") {
                continue;
            }
            try {
                const Json payload = Json::parse(event.payload_json);
                if (event.kind == "observation") {
                    if (!payload.value("frame_pixels_recorded", false)) {
                        resimulation_capable = false;
                        break;
                    }
                } else if (payload.value("result", "") != "accepted") {
                    resimulation_capable = false;
                    break;
                }
            } catch (Json::exception const&) {
                resimulation_capable = false;
                break;
            }
        }
    }
    Json integrity = Json::object();
    integrity["flush_ok"] = flush_ok;
    integrity["frame_store_enabled"] = frame_store_ != nullptr && frame_store_->enabled();
    integrity["committed_frames"] = committed;
    integrity["failed_frames"] = failed;
    integrity["evicted_frames"] = evicted;
    integrity["missing_record_indices"] = std::move(missing_indices);
    integrity["evicted_record_indices"] = std::move(evicted_indices);
    integrity["failed_record_indices"] = std::move(failed_indices);
    integrity["dropped_events"] = recorder_.dropped_events();
    integrity["resimulation_capable"] = resimulation_capable;
    recorder_.set_integrity(integrity.dump());
    frame_store_flush_ok_ = flush_ok;
    frame_store_committed_frames_ = committed;
    frame_store_failed_frames_ = failed;
    frame_store_evicted_frames_ = evicted;
    resimulation_capable_ = resimulation_capable;
}

auto WorkbenchController::export_json(int indent) const -> std::string
{
    sync_frame_store_receipts();
    return recorder_.export_json(indent);
}

auto WorkbenchController::export_csv() const -> std::string
{
    sync_frame_store_receipts();
    return recorder_.export_csv();
}

void WorkbenchController::save_experiment_json(std::filesystem::path const& path, int indent) const
{
    sync_frame_store_receipts();
    recorder_.save_json(path, indent);
}

void WorkbenchController::save_experiment_csv(std::filesystem::path const& path) const
{
    sync_frame_store_receipts();
    recorder_.save_csv(path);
}

void WorkbenchController::record_error_event(TimeNs event_time_ns, std::string const& message)
{
    Json payload = Json::object();
    payload["message"] = message;
    payload["total_errors"] = runtime_.error_count();
    recorder_.record(event_time_ns, "error", payload.dump(), runtime_.generation());
}

void WorkbenchController::record_mission_event(TimeNs event_time_ns, MissionEvent const& event)
{
    Json payload = Json::object();
    payload["rule_id"] = event.rule_id;
    payload["type"] = [&]() -> char const* {
        switch (event.type) {
            case MissionRuleType::kEnterZone:
                return "enter_zone";
            case MissionRuleType::kExitZone:
                return "exit_zone";
            case MissionRuleType::kStayInZone:
                return "stay_in_zone";
            case MissionRuleType::kTimeout:
                return "timeout";
            case MissionRuleType::kCollision:
                return "collision";
            case MissionRuleType::kCrossLine:
                return "cross_line";
        }
        return "unknown";
    }();
    payload["event_label"] = event.event_label;
    payload["zone_entity_id"] = event.zone_entity_id;
    payload["target_entity_id"] = event.target_entity_id;
    recorder_.record(event_time_ns, "mission_event", payload.dump(), runtime_.generation());
}

void WorkbenchController::record_task_event(TimeNs event_time_ns, AlgorithmTaskEvent const& event)
{
    const char* outcome = nullptr;
    switch (event.outcome) {
        case AlgorithmTaskOutcome::kDropped:
            outcome = "dropped";
            break;
        case AlgorithmTaskOutcome::kCancelled:
            outcome = "cancelled";
            break;
        case AlgorithmTaskOutcome::kResultDropped:
            outcome = "result_dropped";
            break;
        case AlgorithmTaskOutcome::kDelivered:
            outcome = "delivered";
            break;
        default:
            outcome = "unknown";
            break;
    }
    Json payload = Json::object();
    payload["task_id"] = event.task_id;
    payload["task_kind"] = task_kind_name(event.task_kind);
    payload["outcome"] = outcome;
    payload["release_time_ns"] = event.release_time_ns;
    payload["generation"] = event.generation;
    recorder_.record(event_time_ns, "task_event", payload.dump(), runtime_.generation());
}

void WorkbenchController::record_measurement_delivery(TimeNs event_time_ns,
                                                      MeasurementDeliveryEvent const& event)
{
    const auto kind_name = [&]() -> char const* {
        switch (event.kind) {
            case MeasurementKind::kImu:
                return "imu";
            case MeasurementKind::kEncoder:
                return "encoder";
            case MeasurementKind::kRangeSensor:
                return "range_sensor";
            case MeasurementKind::kLocalization:
                return "localization";
        }
        return "unknown";
    }();
    Json payload = Json::object();
    payload["sample_id"] = event.sample_id;
    payload["kind"] = kind_name;
    payload["device_id"] = event.device_id;
    payload["time_ns"] = event.time_ns;
    payload["session_generation"] = event.generation;
    if (event.imu.has_value() || event.encoder.has_value() || event.range_sensor.has_value()) {
        SensorSuiteOutput output;
        output.imu = event.imu;
        output.encoder = event.encoder;
        if (event.range_sensor.has_value()) {
            output.range_sensors.push_back(*event.range_sensor);
        }
        const Json serialized = sensor_output_to_json(output);
        if (serialized.contains("imu") && serialized.at("imu").is_object()) {
            payload["imu"] = serialized.at("imu");
        }
        if (serialized.contains("encoder") && serialized.at("encoder").is_object()) {
            payload["encoder"] = serialized.at("encoder");
        }
        if (serialized.contains("range_sensors") && serialized.at("range_sensors").is_array() &&
            !serialized.at("range_sensors").empty()) {
            payload["range_sensor"] = serialized.at("range_sensors").front();
        }
    }
    if (event.localization.has_value()) {
        payload["localization"] = localization_sample_to_json(*event.localization);
    }
    recorder_.record(event_time_ns, "observation_tape", payload.dump(), runtime_.generation());
}

void WorkbenchController::record_collision_event(TimeNs event_time_ns,
                                                 EntityCollisionEvent const& event)
{
    Json payload = Json::object();
    payload["entity_id"] = event.entity_id;
    payload["layer"] = collision_layer_name(event.layer);
    payload["kind"] = entity_kind_name(event.kind);
    payload["interaction"] = interaction_name(event.interaction);
    payload["penetration_m"] = event.penetration_m;
    payload["vehicle_x_m"] = event.vehicle_position_m.x;
    payload["vehicle_y_m"] = event.vehicle_position_m.y;
    payload["entity_x_m"] = event.entity_position_m.x;
    payload["entity_y_m"] = event.entity_position_m.y;
    payload["uncalibrated"] = true;
    recorder_.record(event_time_ns, "collision", payload.dump(), runtime_.generation());
}

void WorkbenchController::record_entity_pair_collision_event(TimeNs event_time_ns,
                                                             EntityPairCollisionEvent const& event)
{
    Json payload = Json::object();
    payload["entity_a_id"] = event.entity_a_id;
    payload["entity_b_id"] = event.entity_b_id;
    payload["entity_a_kind"] = entity_kind_name(event.kind_a);
    payload["entity_b_kind"] = entity_kind_name(event.kind_b);
    payload["layer"] = collision_layer_name(event.layer);
    payload["interaction"] = interaction_name(event.interaction);
    payload["penetration_m"] = event.penetration_m;
    payload["entity_a_x_m"] = event.entity_a_position_m.x;
    payload["entity_a_y_m"] = event.entity_a_position_m.y;
    payload["entity_a_z_m"] = event.entity_a_position_m.z;
    payload["entity_b_x_m"] = event.entity_b_position_m.x;
    payload["entity_b_y_m"] = event.entity_b_position_m.y;
    payload["entity_b_z_m"] = event.entity_b_position_m.z;
    payload["uncalibrated"] = true;
    recorder_.record(event_time_ns, "entity_pair_collision", payload.dump(), runtime_.generation());
}

void WorkbenchController::record_observation(TimeNs event_time_ns,
                                             DeliveredObservation const& observation)
{
    // Reclaim pixel budget for observations evicted by the event ring buffer.
    while (!recorded_frame_usage_.empty() && !recorder_.events().empty() &&
           recorded_frame_usage_.front().first < recorder_.events().front().sequence) {
        recorded_frame_bytes_ -= recorded_frame_usage_.front().second;
        recorded_frame_usage_.pop_front();
    }
    Json payload = Json::object();
    payload["frame_id"] = observation.frame_id;
    payload["session_generation"] = observation.session_generation;
    payload["capture_time_ns"] = observation.capture_time_ns;
    payload["target_delivery_time_ns"] = observation.target_delivery_time_ns;
    payload["actual_delivery_time_ns"] = observation.actual_delivery_time_ns;
    payload["source"] = observation_source_name(observation.frame.source());
    payload["width"] = observation.frame.width();
    payload["height"] = observation.frame.height();
    payload["pixel_format"] = pixel_format_name(observation.frame.pixel_format());
    payload["channels"] = observation.frame.channels();
    payload["stride"] = observation.frame.stride();
    payload["byte_size"] = observation.frame.byte_size();
    if (config_.runtime.observation_input_synthesizer) {
        ObservationBundle preview;
        preview.session_generation = observation.session_generation;
        preview.task_kind = AlgorithmTaskKind::kObservation;
        preview.frame = observation.frame;
        config_.runtime.observation_input_synthesizer(preview, observation.actual_delivery_time_ns);
        SensorSuiteOutput synthesized;
        synthesized.imu = preview.imu;
        synthesized.encoder = preview.encoder;
        synthesized.range_sensors = preview.range_sensors;
        if (synthesized.imu.has_value() || synthesized.encoder.has_value() ||
            !synthesized.range_sensors.empty()) {
            payload["sensor_inputs"] = sensor_output_to_json(synthesized);
        }
        if (preview.localization.has_value()) {
            payload["localization_input"] = localization_sample_to_json(*preview.localization);
        }
    } else {
        if (const SensorSuiteOutput* sensor_output = runtime_.latest_sensor_output();
            sensor_output != nullptr) {
            payload["sensor_inputs"] = sensor_output_to_json(*sensor_output);
        }
        if (const LocalizationSample* localization = runtime_.latest_localization();
            localization != nullptr) {
            payload["localization_input"] = localization_sample_to_json(*localization);
        }
    }

    bool recorded_pixels = false;
    std::size_t recorded_pixel_bytes = 0;
    std::uint64_t stored_frame_record_index = 0U;
    bool stored_frame_tracked = false;
    const bool frame_store_active = frame_store_ && frame_store_->enabled();
    if (frame_store_active) {
        const std::uint32_t stride = std::max(1U, config_.frame_store.frame_stride);
        const bool due = (frame_store_offer_index_ % stride) == 0U;
        ++frame_store_offer_index_;
        const FrameStoreStoreResult stored =
            due ? frame_store_->store(observation.frame)
                : FrameStoreStoreResult{FrameStoreStoreStatus::kDisabled, {}};
        if (stored.status == FrameStoreStoreStatus::kStored) {
            Json ref = {{"file", stored.ref.file},
                        {"record_index", stored.ref.record_index},
                        {"payload_bytes", stored.ref.payload_bytes},
                        {"stored_bytes", stored.ref.stored_bytes}};
            if (stored.ref.crc32 != 0U) {
                ref["crc32"] = stored.ref.crc32;
            }
            payload["frame_store"] = std::move(ref);
            payload["frame_store_state"] = "committed";
            payload["frame_pixels_recorded"] = true;
            stored_frame_record_index = stored.ref.record_index;
            stored_frame_tracked = true;
        } else if (stored.status == FrameStoreStoreStatus::kQueued) {
            payload["frame_store"] = {{"file", stored.ref.file},
                                      {"record_index", stored.ref.record_index},
                                      {"payload_bytes", stored.ref.payload_bytes},
                                      {"stored_bytes", 0}};
            payload["frame_store_state"] = "queued";
            payload["frame_pixels_recorded"] = false;
            payload["frame_pixels_omitted_reason"] = "frame_store_queued";
            stored_frame_record_index = stored.ref.record_index;
            stored_frame_tracked = true;
        } else if (!due) {
            payload["frame_pixels_recorded"] = false;
            payload["frame_pixels_omitted_reason"] = "frame_store_stride";
        } else if (stored.status == FrameStoreStoreStatus::kDroppedBudget) {
            ++frame_store_immediate_failures_;
            payload["frame_pixels_recorded"] = false;
            payload["frame_store_state"] = "dropped_budget";
            payload["frame_pixels_omitted_reason"] = "frame_store_budget";
            frame_pixels_truncated_ = true;
        } else if (stored.status == FrameStoreStoreStatus::kDroppedQueue) {
            ++frame_store_immediate_failures_;
            payload["frame_pixels_recorded"] = false;
            payload["frame_store_state"] = "dropped_queue";
            payload["frame_pixels_omitted_reason"] = "frame_store_queue";
            frame_pixels_truncated_ = true;
        } else {
            ++frame_store_immediate_failures_;
            payload["frame_pixels_recorded"] = false;
            payload["frame_store_state"] = "dropped_io";
            payload["frame_pixels_omitted_reason"] = "frame_store_io";
            frame_pixels_truncated_ = true;
        }
    } else if (config_.record_frame_pixels) {
        const std::size_t bytes = observation.frame.byte_size();
        const std::size_t available = recorded_frame_bytes_ <= config_.max_recorded_frame_bytes
                                          ? config_.max_recorded_frame_bytes - recorded_frame_bytes_
                                          : 0U;
        if (bytes <= available) {
            const std::span<const std::uint8_t> pixels =
                bytes == 0U ? std::span<const std::uint8_t>{}
                            : std::span<const std::uint8_t>(observation.frame.data(), bytes);
            payload["frame_pixels_base64"] = base64_encode(pixels);
            payload["frame_pixels_recorded"] = true;
            recorded_frame_bytes_ += bytes;
            recorded_pixel_bytes = bytes;
            recorded_pixels = true;
        }
        if (!recorded_pixels) {
            payload["frame_pixels_recorded"] = false;
            payload["frame_pixels_omitted_reason"] = "byte_budget";
            frame_pixels_truncated_ = true;
        }
    } else {
        payload["frame_pixels_recorded"] = false;
        payload["frame_pixels_omitted_reason"] = "disabled";
    }
    const std::uint64_t sequence =
        recorder_.record(event_time_ns, "observation", payload.dump(), runtime_.generation());
    if (stored_frame_tracked && sequence != 0U) {
        frame_store_refs_.emplace_back(sequence, stored_frame_record_index);
    }
    if (recorded_pixels && sequence != 0U) {
        recorded_frame_usage_.emplace_back(sequence, recorded_pixel_bytes);
    } else if (recorded_pixels && sequence == 0U) {
        recorded_frame_bytes_ -= recorded_pixel_bytes;
    }
}

void WorkbenchController::record_debug_output(TimeNs event_time_ns, DebugOutput const& debug)
{
    Json payload = Json::object();
    payload["source_frame_id"] = debug.source_frame_id;
    payload["session_generation"] = debug.session_generation;
    Json texts = Json::array();
    for (auto const& text : debug.texts) {
        texts.push_back(text);
    }
    payload["texts"] = std::move(texts);
    Json detections = Json::array();
    for (auto const& detection : debug.detections) {
        Json item = Json::object();
        item["label"] = detection.label;
        item["confidence"] = detection.confidence;
        item["x_px"] = detection.x_px;
        item["y_px"] = detection.y_px;
        item["width_px"] = detection.width_px;
        item["height_px"] = detection.height_px;
        detections.push_back(std::move(item));
    }
    payload["detections"] = std::move(detections);
    recorder_.record(event_time_ns, "debug_output", payload.dump(), runtime_.generation());
}

void WorkbenchController::record_timing(TimeNs event_time_ns, AlgorithmTimingRecord const& timing)
{
    Json payload = Json::object();
    payload["task_id"] = timing.task_id;
    payload["frame_id"] = timing.frame_id;
    payload["session_generation"] = timing.generation;
    payload["observation_time_ns"] = timing.observation_time_ns;
    payload["task_kind"] = task_kind_name(timing.task_kind);
    payload["release_time_ns"] = timing.release_time_ns;
    payload["enqueue_time_ns"] = timing.enqueue_time_ns;
    payload["start_time_ns"] = timing.start_time_ns;
    if (timing.host_execution_start_ns.has_value()) {
        payload["host_execution_start_ns"] = *timing.host_execution_start_ns;
    }
    if (timing.host_execution_end_ns.has_value()) {
        payload["host_execution_end_ns"] = *timing.host_execution_end_ns;
    }
    payload["imu_sample_id"] = timing.imu_sample_id;
    payload["encoder_sample_id"] = timing.encoder_sample_id;
    payload["localization_sample_id"] = timing.localization_sample_id;
    payload["range_sample_ids"] = timing.range_sample_ids;
    payload["application_time_ns"] = timing.application_time_ns;
    payload["wall_duration_ns"] = timing.wall_duration_ns;
    payload["applied"] = timing.applied;
    if (timing.target_start_time_ns.has_value()) {
        payload["target_start_time_ns"] = *timing.target_start_time_ns;
    }
    if (timing.target_completion_time_ns.has_value()) {
        payload["target_completion_time_ns"] = *timing.target_completion_time_ns;
    }
    if (timing.target_service_time_ns.has_value()) {
        payload["target_service_time_ns"] = *timing.target_service_time_ns;
    }
    payload["target_deadline_missed"] = timing.target_deadline_missed;
    payload["delivery_deadline_missed"] = timing.delivery_deadline_missed;
    recorder_.record(event_time_ns, "algorithm_timing", payload.dump(), runtime_.generation());
}

void WorkbenchController::record_command(TimeNs event_time_ns, AppliedCommand const& command)
{
    Json payload = Json::object();
    payload["steering_kind"] = steering_kind_name(command.steering_kind);
    payload["command_sequence"] = command.command_sequence;
    payload["session_generation"] = command.session_generation;
    payload["issued_time_ns"] = command.issued_time_ns;
    payload["target_effective_time_ns"] = command.target_effective_time_ns;
    payload["actual_effective_time_ns"] = command.actual_effective_time_ns;
    payload["original_speed_mps"] = command.original_speed_mps;
    payload["original_steering_value"] = command.original_steering_value;
    payload["speed_noise_delta_mps"] = command.speed_noise_delta_mps;
    payload["steering_noise_delta"] = command.steering_noise_delta;
    payload["effective_speed_mps"] = command.effective_speed_mps;
    payload["effective_steering_value"] = command.effective_steering_value;
    recorder_.record(event_time_ns, "effective_command", payload.dump(), runtime_.generation());
}

}  // namespace fogrescue::core
