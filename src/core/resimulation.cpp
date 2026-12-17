#include "fogrescue/core/resimulation.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <nlohmann/json.hpp>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "fogrescue/core/mission.hpp"
#include "fogrescue/core/scene.hpp"
#include "fogrescue/core/vehicle.hpp"

namespace fogrescue::core {
namespace {

using Json = nlohmann::json;

constexpr std::uint64_t kMaxResimulationSteps = 5'000'000ULL;

[[noreturn]] void fail(std::string const& message)
{
    throw ResimulationError(message);
}

auto finite(double value) noexcept -> bool
{
    return std::isfinite(value);
}

auto object_or(Json const& object, char const* key) -> Json
{
    if (!object.is_object()) {
        return Json::object();
    }
    const auto it = object.find(key);
    if (it == object.end() || !it->is_object()) {
        return Json::object();
    }
    return *it;
}

auto array_or(Json const& object, char const* key) -> Json
{
    if (!object.is_object()) {
        return Json::array();
    }
    const auto it = object.find(key);
    if (it == object.end() || !it->is_array()) {
        return Json::array();
    }
    return *it;
}

auto string_or(Json const& object, char const* key, std::string const& fallback = "") -> std::string
{
    if (!object.is_object()) {
        return fallback;
    }
    const auto it = object.find(key);
    if (it == object.end() || !it->is_string()) {
        return fallback;
    }
    return it->get<std::string>();
}

auto bool_or(Json const& object, char const* key, bool fallback = false) -> bool
{
    if (!object.is_object()) {
        return fallback;
    }
    const auto it = object.find(key);
    if (it == object.end() || !it->is_boolean()) {
        return fallback;
    }
    return it->get<bool>();
}

auto number_or(Json const& object, char const* key, double fallback = 0.0) -> double
{
    if (!object.is_object()) {
        return fallback;
    }
    const auto it = object.find(key);
    if (it == object.end() || !it->is_number()) {
        return fallback;
    }
    const double value = it->get<double>();
    return finite(value) ? value : fallback;
}

auto i64_or(Json const& object, char const* key, std::int64_t fallback = 0) -> std::int64_t
{
    if (!object.is_object()) {
        return fallback;
    }
    const auto it = object.find(key);
    if (it == object.end() || !it->is_number()) {
        return fallback;
    }
    if (it->is_number_unsigned()) {
        const auto value = it->get<std::uint64_t>();
        if (value > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())) {
            return fallback;
        }
        return static_cast<std::int64_t>(value);
    }
    if (it->is_number_integer()) {
        return it->get<std::int64_t>();
    }
    if (it->is_number_float()) {
        const double value = it->get<double>();
        if (!finite(value) ||
            value < static_cast<double>(std::numeric_limits<std::int64_t>::min()) ||
            value > static_cast<double>(std::numeric_limits<std::int64_t>::max())) {
            return fallback;
        }
        return static_cast<std::int64_t>(value);
    }
    return fallback;
}

auto u64_or(Json const& object, char const* key, std::uint64_t fallback = 0) -> std::uint64_t
{
    if (!object.is_object()) {
        return fallback;
    }
    const auto it = object.find(key);
    if (it == object.end() || !it->is_number()) {
        return fallback;
    }
    if (it->is_number_unsigned()) {
        return it->get<std::uint64_t>();
    }
    if (it->is_number_integer()) {
        const auto value = it->get<std::int64_t>();
        return value >= 0 ? static_cast<std::uint64_t>(value) : fallback;
    }
    if (it->is_number_float()) {
        const double value = it->get<double>();
        if (!finite(value) || value < 0.0 ||
            value > static_cast<double>(std::numeric_limits<std::uint64_t>::max())) {
            return fallback;
        }
        return static_cast<std::uint64_t>(value);
    }
    return fallback;
}

auto parse_json_object(std::string const& text, std::string const& context) -> Json
{
    try {
        Json parsed = Json::parse(text);
        if (!parsed.is_object()) {
            fail(context + ": expected JSON object");
        }
        return parsed;
    } catch (ResimulationError const&) {
        throw;
    } catch (Json::exception const& error) {
        fail(context + ": invalid JSON: " + error.what());
    }
}

auto parse_pixel_format(std::string const& name) -> PixelFormat
{
    if (name == "rgb8") {
        return PixelFormat::kRgb8;
    }
    if (name == "bgr8") {
        return PixelFormat::kBgr8;
    }
    if (name == "gray8") {
        return PixelFormat::kGray8;
    }
    fail("unsupported pixel_format '" + name + "'");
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

auto parse_source(std::string const& name) -> ObservationSource
{
    if (name == "virtual_camera") {
        return ObservationSource::kVirtualCamera;
    }
    if (name == "screen_capture") {
        return ObservationSource::kScreenCapture;
    }
    return ObservationSource::kScreenCapture;
}

auto parse_rule_type(std::string const& name) -> MissionRuleType
{
    if (name == "enter_zone") {
        return MissionRuleType::kEnterZone;
    }
    if (name == "exit_zone") {
        return MissionRuleType::kExitZone;
    }
    if (name == "stay_in_zone") {
        return MissionRuleType::kStayInZone;
    }
    if (name == "timeout") {
        return MissionRuleType::kTimeout;
    }
    if (name == "collision") {
        return MissionRuleType::kCollision;
    }
    if (name == "cross_line") {
        return MissionRuleType::kCrossLine;
    }
    fail("unsupported mission rule type '" + name + "'");
}

auto valid_sidecar_filename(std::string const& file) -> bool
{
    if (file.empty() || file == "." || file == "..") {
        return false;
    }
    if (file.find('/') != std::string::npos || file.find('\\') != std::string::npos ||
        file.find(':') != std::string::npos) {
        return false;
    }
    return std::filesystem::path(file).filename().string() == file;
}

auto parse_mission(Json const& metadata, std::string const& context)
    -> std::optional<MissionDefinition>
{
    const Json mission = object_or(metadata, "mission");
    const Json rules = array_or(mission, "rules");
    if (rules.empty()) {
        return std::nullopt;
    }
    MissionDefinition definition;
    definition.schema_version = 1;
    definition.id = string_or(mission, "id", "resimulated_mission");
    definition.status = string_or(mission, "status", "experimental_not_official");
    for (std::size_t i = 0; i < rules.size(); ++i) {
        if (!rules[i].is_object()) {
            fail(context + ": mission.rules[" + std::to_string(i) + "] must be an object");
        }
        const Json& item = rules[i];
        MissionRule rule;
        rule.id = string_or(item, "id", "");
        if (rule.id.empty()) {
            fail(context + ": mission rule id must not be empty");
        }
        rule.type = parse_rule_type(string_or(item, "type", ""));
        rule.zone_entity_id = string_or(item, "zone_entity_id", "");
        rule.target_entity_id = string_or(item, "target_entity_id", "");
        if (item.contains("line_start_m") || item.contains("line_end_m")) {
            if (!item.contains("line_start_m") || !item.contains("line_end_m") ||
                !item.at("line_start_m").is_array() || item.at("line_start_m").size() != 2U ||
                !item.at("line_end_m").is_array() || item.at("line_end_m").size() != 2U) {
                fail(context + ": mission.rules[" + std::to_string(i) +
                     "].line_start_m/line_end_m must be 2-element arrays");
            }
            auto parse_axis = [&](Json const& point, std::size_t axis) -> double {
                if (!point[axis].is_number() || !finite(point[axis].get<double>())) {
                    fail(context + ": mission.rules[" + std::to_string(i) +
                         "] line endpoints must be finite numbers");
                }
                return point[axis].get<double>();
            };
            rule.line_start_x_m = parse_axis(item.at("line_start_m"), 0U);
            rule.line_start_y_m = parse_axis(item.at("line_start_m"), 1U);
            rule.line_end_x_m = parse_axis(item.at("line_end_m"), 0U);
            rule.line_end_y_m = parse_axis(item.at("line_end_m"), 1U);
        }
        rule.duration_ns = static_cast<DurationNs>(i64_or(item, "duration_ns", 0));
        rule.event_label = string_or(item, "event_label", "");
        rule.repeat = bool_or(item, "repeat", false);
        if (string_or(item, "on_recovery", "suppress") == "trigger") {
            rule.recovery_policy = MissionRecoveryPolicy::kTrigger;
        } else {
            rule.recovery_policy = MissionRecoveryPolicy::kSuppress;
        }
        definition.rules.push_back(std::move(rule));
    }
    return definition;
}

auto parse_burst_fault(Json const& object) -> BurstFaultConfig
{
    BurstFaultConfig fault;
    fault.enter_probability = number_or(object, "enter_probability", 0.0);
    fault.fault_duration_ns = static_cast<DurationNs>(i64_or(object, "fault_duration_ns", 0));
    fault.recovery_delay_ns = static_cast<DurationNs>(i64_or(object, "recovery_delay_ns", 0));
    return fault;
}

auto parse_sensors(Json const& run, std::string const& context) -> std::optional<SensorSuiteConfig>
{
    const Json sensors = object_or(run, "sensors");
    if (!bool_or(sensors, "configured", false)) {
        return std::nullopt;
    }
    SensorSuiteConfig suite;
    const Json imu = object_or(sensors, "imu");
    suite.imu.enabled = bool_or(imu, "enabled", false);
    suite.imu.period_ns = static_cast<DurationNs>(i64_or(imu, "period_ns", 10'000'000));
    suite.imu.accel_noise_sigma_mps2 = number_or(imu, "accel_noise_sigma_mps2", 0.0);
    suite.imu.gyro_noise_sigma_radps = number_or(imu, "gyro_noise_sigma_radps", 0.0);
    suite.imu.gyro_bias_radps = number_or(imu, "gyro_bias_radps", 0.0);
    suite.imu.gyro_bias_ou_sigma_radps = number_or(imu, "gyro_bias_ou_sigma_radps", 0.0);
    suite.imu.gyro_bias_ou_tau_s = number_or(imu, "gyro_bias_ou_tau_s", 5.0);
    suite.imu.accel_scale_error = number_or(imu, "accel_scale_error", 0.0);
    suite.imu.gyro_scale_error = number_or(imu, "gyro_scale_error", 0.0);
    suite.imu.accel_bias_forward_mps2 = number_or(imu, "accel_bias_forward_mps2", 0.0);
    suite.imu.accel_bias_left_mps2 = number_or(imu, "accel_bias_left_mps2", 0.0);
    suite.imu.accel_bias_up_mps2 = number_or(imu, "accel_bias_up_mps2", 0.0);
    suite.imu.gravity_mps2 = number_or(imu, "gravity_mps2", 9.80665);
    suite.imu.burst_fault = parse_burst_fault(object_or(imu, "burst_fault"));

    const Json encoder = object_or(sensors, "encoder");
    suite.encoder.enabled = bool_or(encoder, "enabled", false);
    suite.encoder.period_ns = static_cast<DurationNs>(i64_or(encoder, "period_ns", 5'000'000));
    suite.encoder.ticks_per_meter = number_or(encoder, "ticks_per_meter", 1000.0);
    suite.encoder.track_width_m = number_or(encoder, "track_width_m", 0.0);
    suite.encoder.speed_noise_sigma_mps = number_or(encoder, "speed_noise_sigma_mps", 0.0);
    suite.encoder.burst_fault = parse_burst_fault(object_or(encoder, "burst_fault"));

    for (const Json& item : array_or(sensors, "range_sensors")) {
        if (!item.is_object()) {
            fail(context + ": sensors.range_sensors entries must be objects");
        }
        RangeSensorConfig range;
        range.id = string_or(item, "id", "range_0");
        const std::string kind = string_or(item, "kind", "tof");
        range.kind = kind == "radar" ? RangeSensorKind::kRadar : RangeSensorKind::kTof;
        range.enabled = bool_or(item, "enabled", false);
        range.period_ns = static_cast<DurationNs>(i64_or(item, "period_ns", 20'000'000));
        range.mount_forward_m = number_or(item, "mount_forward_m", 0.1);
        range.mount_left_m = number_or(item, "mount_left_m", 0.0);
        range.mount_height_m = number_or(item, "mount_height_m", 0.25);
        range.beam_angle_rad = number_or(item, "beam_angle_rad", 0.0);
        range.fov_rad = number_or(item, "fov_rad", 0.0);
        range.beam_count = static_cast<int>(i64_or(item, "beam_count", 1));
        range.max_range_m = number_or(item, "max_range_m", 5.0);
        range.range_noise_sigma_m = number_or(item, "range_noise_sigma_m", 0.0);
        range.bearing_noise_sigma_rad = number_or(item, "bearing_noise_sigma_rad", 0.0);
        range.dropout_probability = number_or(item, "dropout_probability", 0.0);
        range.burst_fault = parse_burst_fault(object_or(item, "burst_fault"));
        suite.range_sensors.push_back(std::move(range));
    }
    const Json fog = object_or(sensors, "atmospheric_fog");
    suite.atmospheric_fog.enabled = bool_or(fog, "enabled", false);
    suite.atmospheric_fog.extinction_per_m = number_or(fog, "extinction_per_m", 0.0);
    const Json shared = object_or(sensors, "shared_disturbance");
    suite.shared_disturbance.enabled = bool_or(shared, "enabled", false);
    suite.shared_disturbance.period_ns =
        static_cast<DurationNs>(i64_or(shared, "period_ns", 10'000'000));
    for (const Json& row : array_or(shared, "covariance")) {
        if (!row.is_array()) {
            fail(context + ": sensors.shared_disturbance.covariance rows must be arrays");
        }
        std::vector<double> values;
        for (const Json& value : row) {
            if (!value.is_number()) {
                fail(context + ": sensors.shared_disturbance.covariance entries must be numbers");
            }
            values.push_back(value.get<double>());
        }
        suite.shared_disturbance.covariance.push_back(std::move(values));
    }
    suite.max_sample_age_ns = static_cast<DurationNs>(i64_or(sensors, "max_sample_age_ns", 0));
    return suite;
}

auto parse_localization(Json const& run, std::string const& context)
    -> std::optional<LocalizationConfig>
{
    const Json loc = object_or(run, "localization");
    if (!bool_or(loc, "configured", false)) {
        return std::nullopt;
    }
    LocalizationConfig config;
    config.enabled = bool_or(loc, "enabled", false);
    config.period_ns = static_cast<DurationNs>(i64_or(loc, "period_ns", 20'000'000));
    config.latency_ns = static_cast<DurationNs>(i64_or(loc, "latency_ns", 40'000'000));
    config.position_noise_sigma_m = number_or(loc, "position_noise_sigma_m", 0.0);
    config.yaw_noise_sigma_rad = number_or(loc, "yaw_noise_sigma_rad", 0.0);
    config.position_bias_x_m = number_or(loc, "position_bias_x_m", 0.0);
    config.position_bias_y_m = number_or(loc, "position_bias_y_m", 0.0);
    config.yaw_bias_rad = number_or(loc, "yaw_bias_rad", 0.0);
    config.position_drift_ou_sigma_m = number_or(loc, "position_drift_ou_sigma_m", 0.0);
    config.yaw_drift_ou_sigma_rad = number_or(loc, "yaw_drift_ou_sigma_rad", 0.0);
    config.drift_ou_tau_s = number_or(loc, "drift_ou_tau_s", 10.0);
    config.dropout_probability = number_or(loc, "dropout_probability", 0.0);
    config.position_random_walk_q_m_per_sqrt_s =
        number_or(loc, "position_random_walk_q_m_per_sqrt_s", 0.0);
    config.yaw_random_walk_q_rad_per_sqrt_s =
        number_or(loc, "yaw_random_walk_q_rad_per_sqrt_s", 0.0);
    const Json periodic = object_or(loc, "periodic_error");
    config.periodic_error.x_amplitude_m = number_or(periodic, "x_amplitude_m", 0.0);
    config.periodic_error.y_amplitude_m = number_or(periodic, "y_amplitude_m", 0.0);
    config.periodic_error.yaw_amplitude_rad = number_or(periodic, "yaw_amplitude_rad", 0.0);
    config.periodic_error.period_s = number_or(periodic, "period_s", 1.0);
    config.periodic_error.phase_rad = number_or(periodic, "phase_rad", 0.0);
    config.burst_fault = parse_burst_fault(object_or(loc, "burst_fault"));
    (void)context;
    return config;
}

auto parse_localization_fusion(Json const& run) -> std::optional<LocalizationFusionConfig>
{
    const Json loc = object_or(run, "localization");
    if (!loc.contains("fusion") || !loc.at("fusion").is_object()) {
        return std::nullopt;
    }
    const Json& fusion = loc.at("fusion");
    LocalizationFusionConfig config;
    config.enabled = bool_or(fusion, "enabled", false);
    config.position_gain = number_or(fusion, "position_gain", 0.3);
    config.yaw_gain = number_or(fusion, "yaw_gain", 0.3);
    config.max_extrapolation_ns =
        static_cast<DurationNs>(i64_or(fusion, "max_extrapolation_ns", 0));
    config.history_capacity = static_cast<std::size_t>(
        std::max<std::int64_t>(1, i64_or(fusion, "history_capacity", 2048)));
    return config;
}

auto parse_entity_dynamics(Json const& run, std::string const& context)
    -> std::optional<EntityDynamicsConfig>
{
    const Json dynamics = object_or(run, "entity_dynamics");
    if (!bool_or(dynamics, "configured", false)) {
        return std::nullopt;
    }
    EntityDynamicsConfig config;
    for (char const* key : {"motions", "paths", "behaviors"}) {
        if (dynamics.contains(key) && !dynamics.at(key).is_array()) {
            fail(context + ": entity_dynamics." + key + " must be an array");
        }
    }
    for (const Json& item : array_or(dynamics, "motions")) {
        if (!item.is_object()) {
            fail(context + ": entity_dynamics.motions entries must be objects");
        }
        EntityMotionSpec spec;
        spec.entity_id = string_or(item, "entity_id", "");
        spec.velocity_mps = Vec3{number_or(item, "vx_mps", 0.0), number_or(item, "vy_mps", 0.0),
                                 number_or(item, "vz_mps", 0.0)};
        config.motions.push_back(std::move(spec));
    }
    for (const Json& item : array_or(dynamics, "paths")) {
        if (!item.is_object()) {
            fail(context + ": entity_dynamics.paths entries must be objects");
        }
        EntityPathSpec path;
        path.entity_id = string_or(item, "entity_id", "");
        path.speed_mps = number_or(item, "speed_mps", 0.0);
        path.mode = string_or(item, "mode", "loop") == "pingpong" ? EntityPathMode::kPingPong
                                                                  : EntityPathMode::kLoop;
        for (const Json& point : array_or(item, "waypoints")) {
            if (!point.is_object()) {
                fail(context + ": entity_dynamics waypoints must be objects");
            }
            path.waypoints.push_back(Vec3{number_or(point, "x_m", 0.0),
                                          number_or(point, "y_m", 0.0),
                                          number_or(point, "z_m", 0.0)});
        }
        config.paths.push_back(std::move(path));
    }
    for (const Json& item : array_or(dynamics, "behaviors")) {
        if (!item.is_object()) {
            fail(context + ": entity_dynamics.behaviors entries must be objects");
        }
        EntityBehaviorSpec behavior;
        behavior.entity_id = string_or(item, "entity_id", "");
        const std::string behavior_kind = string_or(item, "behavior", "dwell_patrol");
        if (behavior_kind == "yield_to_vehicle") {
            behavior.behavior = EntityBehaviorMode::kYieldToVehicle;
        } else if (behavior_kind == "dwell_patrol") {
            behavior.behavior = EntityBehaviorMode::kDwellPatrol;
        } else if (behavior_kind == "avoid_entities") {
            behavior.behavior = EntityBehaviorMode::kAvoidEntities;
        } else {
            std::string message(context);
            message += ": unsupported entity behavior '";
            message += behavior_kind;
            message += "'";
            fail(message);
        }
        const std::string behavior_path_mode = string_or(item, "path_mode", "loop");
        if (behavior_path_mode == "pingpong") {
            behavior.path_mode = EntityPathMode::kPingPong;
        } else if (behavior_path_mode == "loop") {
            behavior.path_mode = EntityPathMode::kLoop;
        } else {
            std::string message(context);
            message += ": unsupported entity behavior path_mode '";
            message += behavior_path_mode;
            message += "'";
            fail(message);
        }
        behavior.speed_mps = number_or(item, "speed_mps", 0.0);
        behavior.start_delay_s = number_or(item, "start_delay_s", 0.0);
        behavior.yield_distance_m = number_or(item, "yield_distance_m", 0.0);
        behavior.resume_delay_s = number_or(item, "resume_delay_s", 0.0);
        behavior.avoid_distance_m = number_or(item, "avoid_distance_m", 0.0);
        for (const Json& target : array_or(item, "avoid_entity_ids")) {
            if (!target.is_string() || target.get<std::string>().empty()) {
                fail(context +
                     ": entity_dynamics.behaviors avoid_entity_ids entries must be non-empty "
                     "strings");
            }
            behavior.avoid_entity_ids.push_back(target.get<std::string>());
        }
        for (const Json& dwell : array_or(item, "dwell_times_s")) {
            if (!dwell.is_number()) {
                fail(context + ": entity_dynamics.behaviors dwell_times_s must be numbers");
            }
            const double value = dwell.get<double>();
            if (!finite(value) || value < 0.0) {
                fail(context + ": entity_dynamics.behaviors dwell_times_s must be >= 0");
            }
            behavior.dwell_times_s.push_back(value);
        }
        for (const Json& point : array_or(item, "waypoints")) {
            if (!point.is_object()) {
                fail(context + ": entity_dynamics.behaviors waypoints must be objects");
            }
            behavior.waypoints.push_back(Vec3{number_or(point, "x_m", 0.0),
                                              number_or(point, "y_m", 0.0),
                                              number_or(point, "z_m", 0.0)});
        }
        config.behaviors.push_back(std::move(behavior));
    }
    return config;
}

auto parse_multirate(Json const& run, std::string const& context)
    -> std::optional<MultiRateScheduleConfig>
{
    const Json multirate = object_or(run, "multirate");
    if (!bool_or(multirate, "configured", false)) {
        return std::nullopt;
    }
    MultiRateScheduleConfig config;
    config.enabled = bool_or(multirate, "enabled", false);
    config.decision_enabled = bool_or(multirate, "decision_enabled", false);
    config.decision_period_ns =
        static_cast<DurationNs>(i64_or(multirate, "decision_period_ns", 20'000'000));
    config.control_enabled = bool_or(multirate, "control_enabled", false);
    config.control_period_ns =
        static_cast<DurationNs>(i64_or(multirate, "control_period_ns", 2'500'000));
    (void)context;
    return config;
}

auto parse_target_timing(Json const& run) -> std::optional<TargetTimingConfig>
{
    const Json timing = object_or(run, "target_timing");
    if (!bool_or(timing, "configured", false)) {
        return std::nullopt;
    }
    TargetTimingConfig config;
    config.enabled = bool_or(timing, "enabled", false);
    config.service_time_ns = static_cast<DurationNs>(i64_or(timing, "service_time_ns", 0));
    config.observation_service_time_ns =
        static_cast<DurationNs>(i64_or(timing, "observation_service_time_ns", 0));
    config.decision_service_time_ns =
        static_cast<DurationNs>(i64_or(timing, "decision_service_time_ns", 0));
    config.control_service_time_ns =
        static_cast<DurationNs>(i64_or(timing, "control_service_time_ns", 0));
    config.emergency_service_time_ns =
        static_cast<DurationNs>(i64_or(timing, "emergency_service_time_ns", 0));
    config.realtime = bool_or(timing, "realtime", false);
    const std::string mode = string_or(timing, "mode", "execution_service");
    config.mode = mode == "result_latency" ? TargetTimingMode::kResultLatency
                                           : TargetTimingMode::kExecutionService;
    const std::string late_policy = string_or(timing, "late_result_policy", "apply");
    config.late_result_policy =
        late_policy == "drop" ? TargetLateResultPolicy::kDrop : TargetLateResultPolicy::kApply;
    config.target_chip = string_or(timing, "target_chip", "");
    config.effective_frequency_hz =
        u64_or(timing, "effective_frequency_hz", static_cast<std::uint64_t>(0));
    config.reference_frequency_hz =
        u64_or(timing, "reference_frequency_hz", static_cast<std::uint64_t>(0));
    return config;
}

auto parse_observation_inputs(Json const& payload, std::string const& context)
    -> ResimulationObservationInputs
{
    ResimulationObservationInputs inputs;
    if (payload.contains("sensor_inputs") && payload.at("sensor_inputs").is_object()) {
        const Json& sensors = payload.at("sensor_inputs");
        SensorSuiteOutput output;
        if (sensors.contains("imu") && sensors.at("imu").is_object()) {
            const Json& imu = sensors.at("imu");
            ImuSample sample;
            sample.sample_id = u64_or(imu, "sample_id", 0);
            sample.sample_time_ns = static_cast<TimeNs>(i64_or(imu, "sample_time_ns", 0));
            sample.delivery_time_ns = static_cast<TimeNs>(i64_or(imu, "delivery_time_ns", 0));
            sample.valid = bool_or(imu, "valid", false);
            sample.accel_forward_mps2 = number_or(imu, "accel_forward_mps2", 0.0);
            sample.accel_left_mps2 = number_or(imu, "accel_left_mps2", 0.0);
            sample.accel_up_mps2 = number_or(imu, "accel_up_mps2", 0.0);
            sample.gyro_yaw_radps = number_or(imu, "gyro_yaw_radps", 0.0);
            output.imu = sample;
        }
        if (sensors.contains("encoder") && sensors.at("encoder").is_object()) {
            const Json& encoder = sensors.at("encoder");
            EncoderSample sample;
            sample.sample_id = u64_or(encoder, "sample_id", 0);
            sample.sample_time_ns = static_cast<TimeNs>(i64_or(encoder, "sample_time_ns", 0));
            sample.delivery_time_ns = static_cast<TimeNs>(i64_or(encoder, "delivery_time_ns", 0));
            sample.valid = bool_or(encoder, "valid", false);
            sample.left_distance_m = number_or(encoder, "left_distance_m", 0.0);
            sample.right_distance_m = number_or(encoder, "right_distance_m", 0.0);
            sample.left_speed_mps = number_or(encoder, "left_speed_mps", 0.0);
            sample.right_speed_mps = number_or(encoder, "right_speed_mps", 0.0);
            sample.left_ticks = i64_or(encoder, "left_ticks", 0);
            sample.right_ticks = i64_or(encoder, "right_ticks", 0);
            output.encoder = sample;
        }
        for (const Json& item : array_or(sensors, "range_sensors")) {
            if (!item.is_object()) {
                fail(context + ": sensor_inputs.range_sensors entries must be objects");
            }
            RangeSensorSample sample;
            sample.sensor_id = string_or(item, "sensor_id", "");
            sample.sample_id = u64_or(item, "sample_id", 0);
            sample.kind = string_or(item, "kind", "tof") == "radar" ? RangeSensorKind::kRadar
                                                                    : RangeSensorKind::kTof;
            sample.sample_time_ns = static_cast<TimeNs>(i64_or(item, "sample_time_ns", 0));
            sample.delivery_time_ns = static_cast<TimeNs>(i64_or(item, "delivery_time_ns", 0));
            sample.valid = bool_or(item, "valid", false);
            for (const Json& detection : array_or(item, "detections")) {
                if (!detection.is_object()) {
                    continue;
                }
                RangeDetection parsed;
                parsed.range_m = number_or(detection, "range_m", 0.0);
                parsed.bearing_rad = number_or(detection, "bearing_rad", 0.0);
                sample.detections.push_back(parsed);
            }
            output.range_sensors.push_back(std::move(sample));
        }
        inputs.sensor_output = std::move(output);
    }
    if (payload.contains("localization_input") && payload.at("localization_input").is_object()) {
        const Json& loc = payload.at("localization_input");
        LocalizationSample sample;
        sample.sample_id = u64_or(loc, "sample_id", 0);
        sample.sample_time_ns = static_cast<TimeNs>(i64_or(loc, "sample_time_ns", 0));
        sample.source_time_ns = static_cast<TimeNs>(i64_or(loc, "source_time_ns", 0));
        sample.valid = bool_or(loc, "valid", false);
        sample.x_m = number_or(loc, "x_m", 0.0);
        sample.y_m = number_or(loc, "y_m", 0.0);
        sample.yaw_rad = number_or(loc, "yaw_rad", 0.0);
        inputs.localization = sample;
    }
    return inputs;
}

auto parse_observation_tape_event(Json const& payload, std::string const& context)
    -> MeasurementDeliveryEvent
{
    MeasurementDeliveryEvent event;
    event.sample_id = u64_or(payload, "sample_id", 0);
    event.time_ns = static_cast<TimeNs>(i64_or(payload, "time_ns", 0));
    if (event.time_ns < 0) {
        fail(context + ": observation_tape.time_ns must be non-negative");
    }
    event.generation = u64_or(payload, "session_generation", 0);
    event.device_id = string_or(payload, "device_id", "");
    const std::string kind = string_or(payload, "kind", "");
    if (kind == "imu" && payload.contains("imu") && payload.at("imu").is_object()) {
        event.kind = MeasurementKind::kImu;
        const Json& imu = payload.at("imu");
        ImuSample sample;
        sample.sample_id = u64_or(imu, "sample_id", event.sample_id);
        sample.sample_time_ns = static_cast<TimeNs>(i64_or(imu, "sample_time_ns", 0));
        sample.delivery_time_ns = static_cast<TimeNs>(i64_or(imu, "delivery_time_ns", 0));
        sample.valid = bool_or(imu, "valid", false);
        sample.accel_forward_mps2 = number_or(imu, "accel_forward_mps2", 0.0);
        sample.accel_left_mps2 = number_or(imu, "accel_left_mps2", 0.0);
        sample.accel_up_mps2 = number_or(imu, "accel_up_mps2", 0.0);
        sample.gyro_yaw_radps = number_or(imu, "gyro_yaw_radps", 0.0);
        event.imu = sample;
    } else if (kind == "encoder" && payload.contains("encoder") &&
               payload.at("encoder").is_object()) {
        event.kind = MeasurementKind::kEncoder;
        const Json& encoder = payload.at("encoder");
        EncoderSample sample;
        sample.sample_id = u64_or(encoder, "sample_id", event.sample_id);
        sample.sample_time_ns = static_cast<TimeNs>(i64_or(encoder, "sample_time_ns", 0));
        sample.delivery_time_ns = static_cast<TimeNs>(i64_or(encoder, "delivery_time_ns", 0));
        sample.valid = bool_or(encoder, "valid", false);
        sample.left_distance_m = number_or(encoder, "left_distance_m", 0.0);
        sample.right_distance_m = number_or(encoder, "right_distance_m", 0.0);
        sample.left_speed_mps = number_or(encoder, "left_speed_mps", 0.0);
        sample.right_speed_mps = number_or(encoder, "right_speed_mps", 0.0);
        sample.left_ticks = i64_or(encoder, "left_ticks", 0);
        sample.right_ticks = i64_or(encoder, "right_ticks", 0);
        event.encoder = sample;
    } else if (kind == "range_sensor" && payload.contains("range_sensor") &&
               payload.at("range_sensor").is_object()) {
        event.kind = MeasurementKind::kRangeSensor;
        const Json& item = payload.at("range_sensor");
        RangeSensorSample sample;
        sample.sensor_id = string_or(item, "sensor_id", event.device_id);
        sample.sample_id = u64_or(item, "sample_id", event.sample_id);
        sample.kind = string_or(item, "kind", "tof") == "radar" ? RangeSensorKind::kRadar
                                                                : RangeSensorKind::kTof;
        sample.sample_time_ns = static_cast<TimeNs>(i64_or(item, "sample_time_ns", 0));
        sample.delivery_time_ns = static_cast<TimeNs>(i64_or(item, "delivery_time_ns", 0));
        sample.valid = bool_or(item, "valid", false);
        for (const Json& detection : array_or(item, "detections")) {
            if (!detection.is_object()) {
                continue;
            }
            RangeDetection parsed;
            parsed.range_m = number_or(detection, "range_m", 0.0);
            parsed.bearing_rad = number_or(detection, "bearing_rad", 0.0);
            sample.detections.push_back(parsed);
        }
        event.range_sensor = sample;
    } else if (kind == "localization" && payload.contains("localization") &&
               payload.at("localization").is_object()) {
        event.kind = MeasurementKind::kLocalization;
        const Json& loc = payload.at("localization");
        LocalizationSample sample;
        sample.sample_id = u64_or(loc, "sample_id", event.sample_id);
        sample.sample_time_ns = static_cast<TimeNs>(i64_or(loc, "sample_time_ns", 0));
        sample.source_time_ns = static_cast<TimeNs>(i64_or(loc, "source_time_ns", 0));
        sample.valid = bool_or(loc, "valid", false);
        sample.x_m = number_or(loc, "x_m", 0.0);
        sample.y_m = number_or(loc, "y_m", 0.0);
        sample.yaw_rad = number_or(loc, "yaw_rad", 0.0);
        event.localization = sample;
    } else {
        fail(context + ": unsupported observation_tape event kind '" + kind + "'");
    }
    if (event.sample_id == 0U) {
        if (event.imu.has_value()) {
            event.sample_id = event.imu->sample_id;
        } else if (event.encoder.has_value()) {
            event.sample_id = event.encoder->sample_id;
        } else if (event.range_sensor.has_value()) {
            event.sample_id = event.range_sensor->sample_id;
        } else if (event.localization.has_value()) {
            event.sample_id = event.localization->sample_id;
        }
    }
    return event;
}

auto parse_assets(Json const& metadata) -> std::vector<WorkbenchAssetFingerprint>
{
    std::vector<WorkbenchAssetFingerprint> assets;
    for (const Json& item : array_or(metadata, "assets")) {
        if (!item.is_object()) {
            continue;
        }
        WorkbenchAssetFingerprint asset;
        asset.role = string_or(item, "role", "");
        asset.file = string_or(item, "file", "");
        asset.size_bytes = u64_or(item, "size_bytes", 0);
        asset.sha256 = string_or(item, "sha256", "");
        if (!asset.role.empty()) {
            assets.push_back(std::move(asset));
        }
    }
    return assets;
}

auto parse_inverse_initial_physical_pose(Json const& renderer, Json const& transform_object)
    -> std::optional<Pose2D>
{
    const Json ivp = object_or(renderer, "initial_virtual_vehicle_pose");
    if (!ivp.contains("x_m") || !ivp.contains("y_m") || !ivp.contains("yaw_rad")) {
        return std::nullopt;
    }
    const double vx = number_or(ivp, "x_m", 0.0);
    const double vy = number_or(ivp, "y_m", 0.0);
    const double vyaw = number_or(ivp, "yaw_rad", 0.0);
    const double scale = number_or(transform_object, "scale", 1.0);
    const double yaw = number_or(transform_object, "yaw_rad", 0.0);
    const double offx = number_or(transform_object, "offset_x_m", 0.0);
    const double offy = number_or(transform_object, "offset_y_m", 0.0);
    if (!finite(vx) || !finite(vy) || !finite(vyaw) || !finite(scale) || !(scale > 0.0) ||
        !finite(yaw) || !finite(offx) || !finite(offy)) {
        fail("manifest has invalid initial_virtual_vehicle_pose or virtual_frame_transform");
    }
    const double dx = (vx - offx) / scale;
    const double dy = (vy - offy) / scale;
    const double c = std::cos(yaw);
    const double s = std::sin(yaw);
    const double px = c * dx + s * dy;
    const double py = -s * dx + c * dy;
    const double pyaw = vyaw - yaw;
    if (!finite(px) || !finite(py) || !finite(pyaw)) {
        fail("inverse initial vehicle pose is not finite");
    }
    return Pose2D{px, py, pyaw};
}

struct ObservedFrameInfo
{
    bool present = false;
    bool has_pixels = false;
    ObservationSource source = ObservationSource::kScreenCapture;
    bool has_store_ref = false;
    std::uint64_t store_record_index = 0;
    bool has_ref_payload_bytes = false;
    std::uint64_t ref_payload_bytes = 0;
    bool has_ref_crc = false;
    std::uint32_t ref_crc = 0;
    bool has_inline = false;
    std::string inline_base64;
    int width = 0;
    int height = 0;
    std::string pixel_format;
    std::uint32_t channels = 0;
    std::uint32_t stride = 0;
    std::string omitted_reason;
};

struct PendingFrameSubmit
{
    ResimulationFrameInput input;
    bool missing_pending = false;
};

auto parse_observation_info(Json const& payload, std::string const& context) -> ObservedFrameInfo
{
    ObservedFrameInfo info;
    info.present = true;
    if (payload.contains("source")) {
        info.source = parse_source(string_or(payload, "source", "screen_capture"));
    }
    info.width = static_cast<int>(i64_or(payload, "width", 0));
    info.height = static_cast<int>(i64_or(payload, "height", 0));
    info.pixel_format = string_or(payload, "pixel_format", "rgb8");
    info.channels =
        static_cast<std::uint32_t>(std::max<std::int64_t>(0, i64_or(payload, "channels", 0)));
    info.stride =
        static_cast<std::uint32_t>(std::max<std::int64_t>(0, i64_or(payload, "stride", 0)));
    info.omitted_reason = string_or(payload, "frame_pixels_omitted_reason", "");
    if (payload.contains("frame_store") && payload.at("frame_store").is_object()) {
        const Json& ref = payload.at("frame_store");
        const std::int64_t index = i64_or(ref, "record_index", -1);
        if (index < 0) {
            fail(context + ": observation frame_store.record_index is invalid");
        }
        info.has_store_ref = true;
        info.store_record_index = static_cast<std::uint64_t>(index);
        if (ref.contains("payload_bytes") && ref.at("payload_bytes").is_number()) {
            info.has_ref_payload_bytes = true;
            info.ref_payload_bytes = u64_or(ref, "payload_bytes", 0);
        }
        if (ref.contains("crc32") && ref.at("crc32").is_number()) {
            info.has_ref_crc = true;
            info.ref_crc = static_cast<std::uint32_t>(u64_or(ref, "crc32", 0));
        }
    }
    if (payload.contains("frame_pixels_base64") && payload.at("frame_pixels_base64").is_string()) {
        info.has_inline = true;
        info.inline_base64 = payload.at("frame_pixels_base64").get<std::string>();
    }
    info.has_pixels =
        info.has_store_ref || info.has_inline || bool_or(payload, "frame_pixels_recorded", false);
    return info;
}

auto find_sidecar_file_from_log(ExperimentLog const& log, std::uint64_t generation,
                                std::string const& metadata_file) -> std::string
{
    if (!metadata_file.empty() && metadata_file != "-") {
        return metadata_file;
    }
    for (auto const& event : log.events) {
        if (event.session_generation != generation || event.kind != "observation" ||
            event.payload_json.find("\"frame_store\"") == std::string::npos) {
            continue;
        }
        const Json payload = parse_json_object(event.payload_json, "observation payload");
        if (!payload.contains("frame_store") || !payload.at("frame_store").is_object()) {
            continue;
        }
        const std::string file = string_or(payload.at("frame_store"), "file", "");
        if (!file.empty() && file != "-") {
            return file;
        }
    }
    return {};
}

void strip_key(Json& object, char const* key)
{
    if (object.is_object()) {
        object.erase(key);
    }
}

auto normalize_payload(std::string const& kind, std::string const& payload_json) -> Json
{
    Json payload;
    try {
        payload = Json::parse(payload_json);
    } catch (Json::exception const&) {
        return payload_json;
    }
    if (!payload.is_object()) {
        return payload;
    }
    strip_key(payload, "session_generation");
    if (kind == "frame_submit") {
        strip_key(payload, "delivery_time_ns");
    } else if (kind == "observation") {
        strip_key(payload, "frame_pixels_recorded");
        strip_key(payload, "frame_pixels_base64");
        strip_key(payload, "frame_store");
        strip_key(payload, "frame_store_state");
        strip_key(payload, "frame_pixels_omitted_reason");
        strip_key(payload, "sensor_inputs");
        strip_key(payload, "localization_input");
    } else if (kind == "algorithm_timing") {
        strip_key(payload, "task_id");
        strip_key(payload, "enqueue_time_ns");
        strip_key(payload, "host_execution_start_ns");
        strip_key(payload, "host_execution_end_ns");
        strip_key(payload, "imu_sample_id");
        strip_key(payload, "encoder_sample_id");
        strip_key(payload, "localization_sample_id");
        strip_key(payload, "range_sample_ids");
        strip_key(payload, "wall_duration_ns");
        strip_key(payload, "target_deadline_missed");
        strip_key(payload, "delivery_deadline_missed");
    }
    return payload;
}

auto normalize_event(ExperimentEvent const& event) -> Json
{
    return Json{{"sim_time_ns", event.sim_time_ns},
                {"kind", event.kind},
                {"payload", normalize_payload(event.kind, event.payload_json)}};
}

auto is_comparable_kind(std::string const& kind) -> bool
{
    return kind != "session_start" && kind != "session_reset" && kind != "active_algorithm" &&
           kind != "parameter_change" && kind != "task_event" && kind != "observation_tape" &&
           kind != "manifest_epoch";
}

auto event_sort_key(ExperimentEvent const& event)
{
    return std::pair<TimeNs, std::uint64_t>{event.sim_time_ns, event.sequence};
}

auto frame_id_from_event(ExperimentEvent const& event) -> std::uint64_t
{
    const Json payload = Json::parse(event.payload_json, nullptr, false);
    if (payload.is_discarded() || !payload.is_object()) {
        return 0;
    }
    return u64_or(payload, "frame_id", 0);
}

}  // namespace

auto load_resimulation_plan(ResimulationOptions const& options) -> ResimulationPlan
{
    if (options.experiment_path.empty()) {
        fail("resimulation requires an experiment JSON path");
    }
    ExperimentLog log;
    try {
        log = load_experiment_log_from_file(options.experiment_path);
    } catch (std::exception const& error) {
        fail(std::string("failed to load experiment log: ") + error.what());
    }
    if (log.dropped_events > 0U) {
        fail("experiment log dropped " + std::to_string(log.dropped_events) +
             " event(s); resimulation requires a complete log");
    }
    std::vector<std::uint64_t> generations;
    for (auto const& event : log.events) {
        if (std::find(generations.begin(), generations.end(), event.session_generation) ==
            generations.end()) {
            generations.push_back(event.session_generation);
        }
    }
    if (generations.empty()) {
        fail("experiment log contains no events");
    }
    std::sort(generations.begin(), generations.end());
    const std::uint64_t target_generation =
        options.generation == 0U ? generations.back() : options.generation;
    if (std::find(generations.begin(), generations.end(), target_generation) == generations.end()) {
        fail("requested generation " + std::to_string(target_generation) + " is not in the log");
    }

    ResimulationPlan plan;
    plan.log_path = options.experiment_path;
    plan.mode = options.mode;
    plan.original_generation = target_generation;
    for (auto const& event : log.events) {
        if (event.session_generation == target_generation) {
            plan.original_events.push_back(event);
        }
    }
    std::stable_sort(plan.original_events.begin(), plan.original_events.end(),
                     [](ExperimentEvent const& left, ExperimentEvent const& right) {
                         return event_sort_key(left) < event_sort_key(right);
                     });
    if (plan.original_events.empty()) {
        fail("selected generation has no events");
    }

    // Determine generation start time and reject inputs that would require
    // replaying mid-run UI mutations or algorithm switching.
    TimeNs start_time_ns = 0;
    bool have_start = false;
    for (auto const& event : plan.original_events) {
        if (event.kind == "session_start" || event.kind == "session_reset") {
            const Json payload = parse_json_object(event.payload_json, "session lifecycle payload");
            const TimeNs reported =
                static_cast<TimeNs>(i64_or(payload, "start_ns", event.sim_time_ns));
            start_time_ns = reported;
            have_start = true;
            break;
        }
    }
    if (!have_start) {
        start_time_ns = plan.original_events.front().sim_time_ns;
    }
    if (start_time_ns < 0) {
        fail("selected generation start time is negative");
    }
    plan.start_time_ns = start_time_ns;
    plan.end_time_ns = plan.original_events.back().sim_time_ns;
    if (plan.end_time_ns < plan.start_time_ns) {
        fail("selected generation end time precedes start time");
    }
    for (auto const& event : plan.original_events) {
        if (event.kind == "parameter_change") {
            fail(
                "resimulation does not support parameter_change events "
                "(mid-run algorithm parameter mutation cannot be reconstructed generically)");
        }
        if (event.kind == "active_algorithm" && event.sim_time_ns > plan.start_time_ns) {
            fail("resimulation does not support mid-run algorithm switching events");
        }
        if (event.kind == "manifest_epoch" && event.sim_time_ns > plan.start_time_ns) {
            fail("resimulation does not support mid-run identity/config epochs");
        }
    }

    std::string manifest_text = log.metadata_json;
    if (!log.generation_manifests.empty()) {
        const std::uint64_t latest_generation = generations.back();
        const auto latest_initial_it = log.generation_manifests.find(latest_generation);
        Json expected_final =
            latest_initial_it != log.generation_manifests.end()
                ? parse_json_object(latest_initial_it->second, "latest generation manifest")
                : parse_json_object(log.metadata_json, "experiment metadata");
        const ExperimentEvent* latest_epoch = nullptr;
        for (const auto& event : log.events) {
            if (event.session_generation != latest_generation || event.kind != "manifest_epoch") {
                continue;
            }
            if (latest_epoch != nullptr &&
                !(event_sort_key(*latest_epoch) < event_sort_key(event))) {
                continue;
            }
            const Json epoch_payload =
                parse_json_object(event.payload_json, "manifest_epoch payload");
            if (epoch_payload.contains("metadata") && epoch_payload.at("metadata").is_object()) {
                expected_final = epoch_payload.at("metadata");
                latest_epoch = &event;
            }
        }
        const Json global_metadata = parse_json_object(log.metadata_json, "experiment metadata");
        if (global_metadata != expected_final) {
            fail("experiment metadata does not match the latest generation manifest/epoch");
        }
        const auto manifest_it = log.generation_manifests.find(target_generation);
        if (manifest_it == log.generation_manifests.end()) {
            fail("generation " + std::to_string(target_generation) +
                 " has no manifest snapshot in this log");
        }
        manifest_text = manifest_it->second;
        // FRS-41 residual: the generation manifest snapshot is the immutable
        // initial manifest. An identity/config epoch recorded at or before the
        // generation start (e.g. algorithm metadata set before the first step)
        // is the active manifest for the whole generation and must be used.
        const ExperimentEvent* target_epoch = nullptr;
        for (const auto& event : plan.original_events) {
            if (event.kind != "manifest_epoch" || event.sim_time_ns > plan.start_time_ns) {
                continue;
            }
            if (target_epoch == nullptr || event_sort_key(*target_epoch) < event_sort_key(event)) {
                target_epoch = &event;
            }
        }
        if (target_epoch != nullptr) {
            const Json epoch_payload =
                parse_json_object(target_epoch->payload_json, "manifest_epoch payload");
            if (!epoch_payload.contains("metadata") || !epoch_payload.at("metadata").is_object()) {
                fail("manifest_epoch payload for the selected generation lacks metadata object");
            }
            manifest_text = epoch_payload.at("metadata").dump();
        }
    }
    const Json metadata = parse_json_object(manifest_text, "experiment metadata");

    const std::string scenario_json = string_or(metadata, "scenario_json", "");
    if (scenario_json.empty()) {
        fail("manifest metadata.scenario_json is missing; cannot reconstruct world scene");
    }
    SceneDefinition scene;
    try {
        scene = load_scene_from_json(scenario_json);
    } catch (std::exception const& error) {
        fail(std::string("failed to reconstruct scene from manifest: ") + error.what());
    }

    const Json run = object_or(metadata, "run_config");
    const std::string algorithm_mode = string_or(run, "algorithm_mode", "");
    if (algorithm_mode != "deterministic_synchronous") {
        fail(
            "resimulation supports deterministic_synchronous runs only (manifest algorithm_mode='" +
            algorithm_mode + "')");
    }

    // Reconstruct WorkbenchConfig / RuntimeConfig from the manifest.
    WorkbenchConfig workbench;
    workbench.runtime.session.scene = std::make_shared<SceneDefinition>(scene);
    workbench.runtime.session.master_seed = u64_or(run, "master_seed", 0);
    const DurationNs physics_step_ns = static_cast<DurationNs>(
        i64_or(run, "physics_step_ns", static_cast<std::int64_t>(kDefaultPhysicsStepNs)));
    if (physics_step_ns <= 0) {
        fail("manifest physics_step_ns must be positive");
    }
    workbench.runtime.session.physics_step_ns = physics_step_ns;

    const Json observation = object_or(run, "observation");
    workbench.runtime.observation.base_delay_ns =
        static_cast<DurationNs>(i64_or(observation, "base_delay_ns", 0));
    workbench.runtime.observation.max_jitter_ns =
        static_cast<DurationNs>(i64_or(observation, "max_jitter_ns", 0));
    workbench.runtime.observation.capacity =
        static_cast<std::size_t>(std::max<std::int64_t>(1, i64_or(observation, "capacity", 64)));
    workbench.runtime.observation.overflow =
        string_or(observation, "overflow", "reject_new") == "drop_oldest"
            ? OverflowPolicy::kDropOldest
            : OverflowPolicy::kRejectNew;
    workbench.runtime.observation.order_policy =
        string_or(observation, "order_policy", "drop_stale_frame_id") == "allow_out_of_order"
            ? ObservationOrderPolicy::kAllowOutOfOrder
            : ObservationOrderPolicy::kDropStaleFrameId;
    if (workbench.runtime.observation.base_delay_ns < 0 ||
        workbench.runtime.observation.max_jitter_ns < 0) {
        fail("manifest observation delays must be non-negative");
    }

    const Json command = object_or(run, "command");
    workbench.runtime.command.base_delay_ns =
        static_cast<DurationNs>(i64_or(command, "base_delay_ns", 0));
    workbench.runtime.command.max_jitter_ns =
        static_cast<DurationNs>(i64_or(command, "max_jitter_ns", 0));
    workbench.runtime.command.capacity =
        static_cast<std::size_t>(std::max<std::int64_t>(1, i64_or(command, "capacity", 256)));
    workbench.runtime.command.overflow =
        string_or(command, "overflow", "reject_new") == "drop_oldest" ? OverflowPolicy::kDropOldest
                                                                      : OverflowPolicy::kRejectNew;
    workbench.runtime.command.noise.speed_sigma_mps = number_or(command, "speed_sigma_mps", 0.0);
    workbench.runtime.command.noise.steering_sigma_rad =
        number_or(command, "steering_sigma_rad", 0.0);
    if (workbench.runtime.command.base_delay_ns < 0 ||
        workbench.runtime.command.max_jitter_ns < 0 ||
        workbench.runtime.command.noise.speed_sigma_mps < 0.0 ||
        workbench.runtime.command.noise.steering_sigma_rad < 0.0) {
        fail("manifest command perturbation configuration is invalid");
    }

    workbench.runtime.algorithm_mode = AlgorithmExecutionMode::kDeterministicSynchronous;
    workbench.runtime.sensor_triggered_algorithm =
        bool_or(run, "sensor_triggered_algorithm", false);
    workbench.runtime.control_handoff = string_or(run, "control_handoff", "stop") == "hold"
                                            ? ControlHandoffBehavior::kHold
                                            : ControlHandoffBehavior::kStop;

    const Json transform = object_or(run, "virtual_frame_transform");
    workbench.runtime.virtual_frame_transform.scale = number_or(transform, "scale", 1.0);
    workbench.runtime.virtual_frame_transform.yaw_rad = number_or(transform, "yaw_rad", 0.0);
    workbench.runtime.virtual_frame_transform.offset_x_m = number_or(transform, "offset_x_m", 0.0);
    workbench.runtime.virtual_frame_transform.offset_y_m = number_or(transform, "offset_y_m", 0.0);
    if (!finite(workbench.runtime.virtual_frame_transform.scale) ||
        !(workbench.runtime.virtual_frame_transform.scale > 0.0)) {
        fail("manifest virtual_frame_transform.scale must be positive");
    }
    workbench.runtime.virtual_task_pose_source =
        string_or(run, "virtual_task_pose_source", "virtual_ground_truth") ==
                "virtual_observed_pose"
            ? VirtualTaskPoseSource::kVirtualObservedPose
            : VirtualTaskPoseSource::kVirtualGroundTruth;
    {
        const std::string policy = string_or(run, "localization_pose_policy", "hold_last");
        if (policy == "initial_pose") {
            workbench.runtime.localization_pose_policy = LocalizationPosePolicy::kInitialPose;
        } else if (policy == "invalid_display") {
            workbench.runtime.localization_pose_policy = LocalizationPosePolicy::kInvalidDisplay;
        } else if (policy == "ground_truth_fallback") {
            workbench.runtime.localization_pose_policy =
                LocalizationPosePolicy::kGroundTruthFallback;
        } else {
            workbench.runtime.localization_pose_policy = LocalizationPosePolicy::kHoldLast;
        }
    }

    workbench.runtime.sensors = parse_sensors(run, "manifest");
    workbench.runtime.localization = parse_localization(run, "manifest");
    workbench.runtime.localization_fusion = parse_localization_fusion(run);
    workbench.runtime.expose_localization_to_algorithm =
        bool_or(object_or(run, "localization"), "exposed_to_algorithm", false);
    workbench.runtime.entity_dynamics = parse_entity_dynamics(run, "manifest");
    workbench.runtime.multirate = parse_multirate(run, "manifest");
    workbench.runtime.target_timing = parse_target_timing(run);
    workbench.runtime.mission = parse_mission(metadata, "manifest");

    const Json collisions = object_or(run, "collisions");
    const bool entity_pairs_enabled = bool_or(collisions, "entity_pairs_enabled", false);
    if (bool_or(collisions, "enabled", false) || entity_pairs_enabled) {
        CollisionConfig config;
        config.enabled = true;
        config.vehicle_radius_m = number_or(collisions, "vehicle_radius_m", 0.15);
        config.detect_entity_pairs = entity_pairs_enabled;
        if (!finite(config.vehicle_radius_m) || !(config.vehicle_radius_m > 0.0)) {
            fail("manifest collisions.vehicle_radius_m must be positive");
        }
        workbench.runtime.collisions = config;
    }

    const Json renderer = object_or(run, "renderer");
    workbench.metadata.scenario_id = string_or(metadata, "scenario_id", scene.id);
    workbench.metadata.scenario_json = scenario_json;
    workbench.metadata.algorithm_id = string_or(metadata, "algorithm_id", "resimulation");
    workbench.metadata.algorithm_version = string_or(metadata, "algorithm_version", "");
    workbench.metadata.model_id = string_or(metadata, "model_id", "none");
    workbench.metadata.renderer_config_json =
        renderer.is_object() ? renderer.dump() : std::string("{}");
    const Json algorithm_config = object_or(run, "algorithm_config");
    workbench.metadata.algorithm_config_json =
        algorithm_config.is_object() ? algorithm_config.dump() : std::string("{}");
    workbench.metadata.assets = parse_assets(metadata);
    workbench.log.max_events =
        std::max<std::size_t>(8192U, plan.original_events.size() * 4U + 1024U);
    workbench.log.overflow = ExperimentLogOverflow::kDropOldest;
    workbench.record_frame_pixels = false;
    workbench.max_recorded_frame_bytes = 0U;
    workbench.frame_store = WorkbenchFrameStoreConfig{};

    // Vehicle model reconstruction (explicitly uncalibrated test models only; no
    // calibrated vehicle dynamics are assumed or fabricated).
    const Json vehicle_meta = object_or(metadata, "vehicle");
    const Json vehicle_parameters = object_or(vehicle_meta, "parameters");
    plan.vehicle_model_id = string_or(vehicle_meta, "model_id", "");
    const bool stub_vehicle = plan.vehicle_model_id == "TestVehicleStub";
    const bool kinematic_vehicle = plan.vehicle_model_id == "ExperimentalKinematicVehicleModel";
    if (stub_vehicle || kinematic_vehicle) {
        plan.vehicle_initial_pose = parse_inverse_initial_physical_pose(renderer, transform);
        if (!plan.vehicle_initial_pose.has_value()) {
            fail(
                "manifest lacks renderer.initial_virtual_vehicle_pose needed to reconstruct "
                "vehicle initial pose");
        }
        if (stub_vehicle) {
            const double scale = number_or(vehicle_parameters, "test_speed_scale", 1.0);
            if (!finite(scale)) {
                fail("manifest vehicle.parameters.test_speed_scale must be finite");
            }
            plan.vehicle_test_speed_scale = scale;
        } else {
            ExperimentalKinematicVehicleConfig kinematic;
            kinematic.wheelbase_m = number_or(vehicle_parameters, "wheelbase_m", 0.0);
            kinematic.max_front_wheel_rad =
                number_or(vehicle_parameters, "max_front_wheel_rad", 0.0);
            kinematic.max_speed_mps = number_or(vehicle_parameters, "max_speed_mps", 0.0);
            if (!finite(kinematic.wheelbase_m) || !(kinematic.wheelbase_m > 0.0) ||
                !finite(kinematic.max_front_wheel_rad) || !(kinematic.max_front_wheel_rad > 0.0) ||
                kinematic.max_front_wheel_rad >= 1.5707963267948966 - 1e-3 ||
                !finite(kinematic.max_speed_mps) || !(kinematic.max_speed_mps > 0.0)) {
                fail(
                    "manifest vehicle.parameters for ExperimentalKinematicVehicleModel are "
                    "missing or invalid");
            }
            if (vehicle_parameters.contains("servo_shaft_to_front_wheel_rad") &&
                !vehicle_parameters.at("servo_shaft_to_front_wheel_rad").is_null()) {
                if (!vehicle_parameters.at("servo_shaft_to_front_wheel_rad").is_number()) {
                    fail(
                        "manifest kinematic servo_shaft_to_front_wheel_rad must be number or "
                        "null");
                }
                const double ratio =
                    number_or(vehicle_parameters, "servo_shaft_to_front_wheel_rad", 0.0);
                if (!finite(ratio) || !(ratio > 0.0)) {
                    fail("manifest kinematic servo_shaft_to_front_wheel_rad must be positive");
                }
                kinematic.servo_shaft_to_front_wheel_rad = ratio;
            }
            plan.kinematic_vehicle_config = kinematic;
        }
    } else if (!plan.vehicle_model_id.empty() && plan.vehicle_model_id != "NO_VEHICLE_MODEL") {
        fail(
            "resimulation supports TestVehicleStub/ExperimentalKinematicVehicleModel only "
            "(manifest vehicle model_id='" +
            plan.vehicle_model_id + "')");
    }

    if (plan.mode == ResimulationMode::kClosedLoop) {
        // Closed-loop mode regenerates observations from the new trajectory; no
        // recorded pixels/sidecar are required. Capture plan comes from the
        // independent manifest device/observation schedule, NOT from frames the
        // old experiment happened to deliver successfully (FRS-55/4.3).
        std::vector<TimeNs> captures;
        const Json observation_source = object_or(renderer, "observation_source");
        const DurationNs period_ns =
            static_cast<DurationNs>(i64_or(observation_source, "capture_period_ns", 0));
        const DurationNs phase_ns =
            static_cast<DurationNs>(i64_or(observation_source, "capture_phase_ns", 0));
        const TimeNs schedule_start_ns =
            static_cast<TimeNs>(i64_or(observation_source, "start_time_ns", plan.start_time_ns));
        if (period_ns > 0 && phase_ns >= 0 && phase_ns < period_ns) {
            TimeNs t = schedule_start_ns + phase_ns;
            if (t < plan.start_time_ns) {
                const DurationNs delta = plan.start_time_ns - t;
                const std::int64_t periods = (delta + period_ns - 1) / period_ns;
                if (periods > 0 && t <= std::numeric_limits<TimeNs>::max() - periods * period_ns) {
                    t += periods * period_ns;
                }
            }
            while (t >= plan.start_time_ns && t <= plan.end_time_ns) {
                captures.push_back(t);
                if (t > std::numeric_limits<TimeNs>::max() - period_ns) {
                    break;
                }
                t += period_ns;
            }
        }
        if (captures.empty()) {
            plan.warnings.emplace_back(
                "manifest observation_source schedule missing; closed-loop capture schedule "
                "derived from recorded observations is a legacy fallback");
            for (auto const& event : plan.original_events) {
                if (event.kind != "observation") {
                    continue;
                }
                const Json payload = parse_json_object(event.payload_json, "observation payload");
                const std::int64_t value = i64_or(payload, "capture_time_ns", 0);
                if (value >= plan.start_time_ns && value <= plan.end_time_ns) {
                    captures.push_back(static_cast<TimeNs>(value));
                }
            }
        }
        if (captures.empty()) {
            for (auto const& event : plan.original_events) {
                if (event.kind != "frame_submit") {
                    continue;
                }
                const Json payload = parse_json_object(event.payload_json, "frame_submit payload");
                const std::int64_t value = i64_or(payload, "capture_time_ns", 0);
                if (value >= plan.start_time_ns && value <= plan.end_time_ns) {
                    captures.push_back(static_cast<TimeNs>(value));
                }
            }
        }
        if (captures.empty()) {
            fail("closed-loop resimulation requires a reproducible capture schedule");
        }
        std::sort(captures.begin(), captures.end());
        captures.erase(std::unique(captures.begin(), captures.end()), captures.end());
        plan.closed_loop_capture_times_ns = std::move(captures);
        const std::uint64_t closed_loop_span_ns =
            static_cast<std::uint64_t>(plan.end_time_ns - plan.start_time_ns);
        const std::uint64_t step_ns = static_cast<std::uint64_t>(physics_step_ns);
        if (closed_loop_span_ns / step_ns > kMaxResimulationSteps) {
            fail("resimulation duration exceeds supported step limit (" +
                 std::to_string(kMaxResimulationSteps) + " steps)");
        }
        plan.workbench_config = std::move(workbench);
        return plan;
    }

    // Frame sidecar discovery/loading.
    const std::string metadata_sidecar_file =
        string_or(object_or(object_or(metadata, "recording"), "frame_store"), "file", "");
    const std::string sidecar_file =
        find_sidecar_file_from_log(log, target_generation, metadata_sidecar_file);
    if (!sidecar_file.empty()) {
        if (!valid_sidecar_filename(sidecar_file)) {
            fail("invalid frame store filename in manifest: " + sidecar_file);
        }
        plan.frame_store_path = options.experiment_path.parent_path() / sidecar_file;
        try {
            plan.frame_store = std::make_shared<FrameStoreReader>(plan.frame_store_path);
        } catch (std::exception const& error) {
            plan.frame_store_error = error.what();
            plan.frame_store.reset();
        }
    }

    std::unordered_map<std::uint64_t, FrameStoreRecordInfo> sidecar_by_frame;
    if (plan.frame_store) {
        for (auto const& record : plan.frame_store->records()) {
            if (record.session_generation == target_generation) {
                sidecar_by_frame.emplace(record.frame_id, record);
            }
        }
    }

    std::unordered_map<std::uint64_t, ObservedFrameInfo> observations;
    for (auto const& event : plan.original_events) {
        if (event.kind != "observation") {
            continue;
        }
        const Json payload = parse_json_object(event.payload_json, "observation payload");
        const std::uint64_t frame_id = u64_or(payload, "frame_id", 0);
        if (frame_id == 0) {
            fail("observation event is missing frame_id");
        }
        ObservedFrameInfo info =
            parse_observation_info(payload, "observation frame_id " + std::to_string(frame_id));
        ResimulationObservationInputs inputs =
            parse_observation_inputs(payload, "observation frame_id " + std::to_string(frame_id));
        inputs.time_ns = event.sim_time_ns;
        if (inputs.sensor_output.has_value() || inputs.localization.has_value()) {
            if (plan.observation_inputs.find(frame_id) == plan.observation_inputs.end()) {
                plan.observation_inputs.emplace(frame_id, inputs);
            }
            plan.observation_input_timeline.push_back(std::move(inputs));
        }
        auto existing = observations.find(frame_id);
        if (existing == observations.end() || (!existing->second.has_pixels && info.has_pixels)) {
            observations[frame_id] = std::move(info);
        }
    }
    std::stable_sort(
        plan.observation_input_timeline.begin(), plan.observation_input_timeline.end(),
        [](ResimulationObservationInputs const& left, ResimulationObservationInputs const& right) {
            return left.time_ns < right.time_ns;
        });
    for (auto const& event : plan.original_events) {
        if (event.kind != "observation_tape") {
            continue;
        }
        const Json payload = parse_json_object(event.payload_json, "observation_tape payload");
        plan.observation_tape.push_back(
            parse_observation_tape_event(payload, "observation_tape event"));
    }
    std::stable_sort(
        plan.observation_tape.begin(), plan.observation_tape.end(),
        [](MeasurementDeliveryEvent const& left, MeasurementDeliveryEvent const& right) {
            return left.time_ns < right.time_ns;
        });

    std::vector<PendingFrameSubmit> pending;
    for (auto const& event : plan.original_events) {
        if (event.kind != "frame_submit") {
            continue;
        }
        const Json payload = parse_json_object(event.payload_json, "frame_submit payload");
        const std::string result_name = string_or(payload, "result", "");
        const std::uint64_t frame_id = u64_or(payload, "frame_id", 0);
        if (result_name != "accepted") {
            fail("unsupported frame_submit result '" + result_name + "' for frame_id " +
                 std::to_string(frame_id) + "; resimulation requires accepted frames only");
        }
        if (frame_id == 0) {
            fail("frame_submit event is missing frame_id");
        }
        ResimulationFrameInput input;
        input.submit_time_ns = event.sim_time_ns;
        input.frame_id = frame_id;
        input.capture_time_ns = static_cast<TimeNs>(i64_or(payload, "capture_time_ns", 0));
        input.delivery_time_ns = static_cast<TimeNs>(i64_or(payload, "delivery_time_ns", 0));
        if (input.capture_time_ns < 0 || input.delivery_time_ns < input.capture_time_ns) {
            fail("frame_submit timing is invalid for frame_id " + std::to_string(frame_id));
        }
        const std::int64_t width_raw = i64_or(payload, "width", 0);
        const std::int64_t height_raw = i64_or(payload, "height", 0);
        if (width_raw <= 0 || height_raw <= 0 || width_raw > 65536 || height_raw > 65536) {
            fail("frame_submit dimensions are invalid for frame_id " + std::to_string(frame_id));
        }
        input.width = static_cast<int>(width_raw);
        input.height = static_cast<int>(height_raw);
        const std::string submit_format = string_or(payload, "pixel_format", "rgb8");
        const PixelFormat submit_pixel_format = parse_pixel_format(submit_format);
        const std::int64_t submit_channels = i64_or(payload, "channels", 0);
        if (submit_channels <= 0 || submit_channels > 4) {
            fail("frame_submit channels are invalid for frame_id " + std::to_string(frame_id));
        }

        auto obs_it = observations.find(frame_id);
        const bool has_obs = obs_it != observations.end();
        const ObservedFrameInfo* obs = has_obs ? &obs_it->second : nullptr;
        bool use_sidecar = false;
        std::uint64_t record_index = 0;
        if (obs != nullptr) {
            if (!obs->has_pixels) {
                fail("missing recorded pixels for delivered frame_id " + std::to_string(frame_id) +
                     " (observation omitted pixels: " +
                     (obs->omitted_reason.empty() ? std::string("disabled") : obs->omitted_reason) +
                     "); resimulation requires frame-store stride 1 or inline recording");
            }
            if (obs->has_store_ref) {
                use_sidecar = true;
                record_index = obs->store_record_index;
            } else if (obs->has_inline) {
                use_sidecar = false;
            } else if (plan.frame_store && sidecar_by_frame.contains(frame_id)) {
                use_sidecar = true;
                record_index = sidecar_by_frame.at(frame_id).record_index;
            } else {
                fail("missing recorded pixels for frame_id " + std::to_string(frame_id));
            }
        } else {
            // Accepted frame submission without any delivered observation: this is
            // normally a trailing pending frame at the end of the recording. Only a
            // suffix of such frames can be skipped safely (they never consumed later
            // frame inputs and never produced observations).
            if (plan.frame_store && sidecar_by_frame.contains(frame_id)) {
                fail("frame_id " + std::to_string(frame_id) +
                     " has sidecar pixels but no observation event; log is incomplete");
            }
            PendingFrameSubmit missing;
            missing.input = input;
            missing.input.source = ObservationSource::kScreenCapture;
            missing.missing_pending = true;
            pending.push_back(std::move(missing));
            continue;
        }

        input.source = obs != nullptr ? obs->source : ObservationSource::kScreenCapture;
        if (use_sidecar) {
            if (!plan.frame_store) {
                fail("frame store sidecar unavailable for frame_id " + std::to_string(frame_id) +
                     ": " +
                     (plan.frame_store_error.empty() ? "not configured" : plan.frame_store_error));
            }
            const FrameStoreRecordInfo* info = plan.frame_store->find_record(record_index);
            if (info == nullptr) {
                fail("frame store record " + std::to_string(record_index) +
                     " not found (evicted or missing) for frame_id " + std::to_string(frame_id));
            }
            if (info->frame_id != frame_id || info->session_generation != target_generation) {
                fail("frame store record metadata mismatch for frame_id " +
                     std::to_string(frame_id));
            }
            if (info->width != input.width || info->height != input.height ||
                pixel_format_name(info->pixel_format) != submit_format) {
                fail("frame store record dimensions/format mismatch for frame_id " +
                     std::to_string(frame_id));
            }
            if (obs != nullptr) {
                if ((obs->width > 0 &&
                     (obs->width != info->width || obs->height != info->height)) ||
                    (!obs->pixel_format.empty() && obs->pixel_format != submit_format)) {
                    fail("observation metadata mismatch with frame store record for frame_id " +
                         std::to_string(frame_id));
                }
                if (obs->has_ref_payload_bytes && obs->ref_payload_bytes != info->payload_bytes) {
                    fail("observation frame_store payload_bytes mismatch for frame_id " +
                         std::to_string(frame_id));
                }
                if (obs->has_ref_crc && obs->ref_crc != info->payload_crc32) {
                    fail("observation frame_store CRC mismatch for frame_id " +
                         std::to_string(frame_id));
                }
            }
            input.from_frame_store = true;
            input.store_record_index = record_index;
            input.width = info->width;
            input.height = info->height;
            input.pixel_format = info->pixel_format;
            input.channels = info->channels;
            input.stride = info->stride;
        } else {
            std::vector<std::uint8_t> pixels;
            try {
                pixels = base64_decode(obs->inline_base64);
            } catch (std::exception const& error) {
                fail("failed to decode inline pixels for frame_id " + std::to_string(frame_id) +
                     ": " + error.what());
            }
            if (obs->pixel_format != submit_format) {
                fail("observation pixel_format mismatch for frame_id " + std::to_string(frame_id));
            }
            if (obs->channels > 0 && obs->channels != static_cast<std::uint32_t>(submit_channels)) {
                fail("observation channels mismatch for frame_id " + std::to_string(frame_id));
            }
            const std::uint32_t channels = static_cast<std::uint32_t>(submit_channels);
            const std::uint32_t expected_stride =
                static_cast<std::uint32_t>(input.width) * channels;
            if (submit_pixel_format == PixelFormat::kGray8 && channels != 1U) {
                fail("gray8 frame must have 1 channel for frame_id " + std::to_string(frame_id));
            }
            if ((submit_pixel_format == PixelFormat::kRgb8 ||
                 submit_pixel_format == PixelFormat::kBgr8) &&
                channels != 3U) {
                fail("rgb8/bgr8 frame must have 3 channels for frame_id " +
                     std::to_string(frame_id));
            }
            if (obs->stride > 0 && obs->stride != expected_stride) {
                fail("observation stride mismatch for frame_id " + std::to_string(frame_id));
            }
            const std::uint64_t expected_bytes = static_cast<std::uint64_t>(expected_stride) *
                                                 static_cast<std::uint64_t>(input.height);
            if (pixels.size() != expected_bytes) {
                fail("inline pixel payload size mismatch for frame_id " + std::to_string(frame_id));
            }
            input.from_frame_store = false;
            input.pixel_format = submit_pixel_format;
            input.channels = channels;
            input.stride = expected_stride;
            input.inline_pixels = std::move(pixels);
        }
        if (has_obs && (obs->width > 0 && obs->width != input.width)) {
            fail("observation width mismatch for frame_id " + std::to_string(frame_id));
        }
        PendingFrameSubmit entry;
        entry.input = std::move(input);
        entry.missing_pending = false;
        pending.push_back(std::move(entry));
    }

    bool seen_missing = false;
    for (auto& entry : pending) {
        if (entry.missing_pending) {
            seen_missing = true;
            plan.skipped_pending_frame_ids.push_back(entry.input.frame_id);
            continue;
        }
        if (seen_missing) {
            fail("recorded pixels are missing for an earlier pending frame_id " +
                 std::to_string(plan.skipped_pending_frame_ids.front()) +
                 "; only trailing pending frames without observations can be skipped");
        }
        plan.frames.push_back(std::move(entry.input));
    }
    if (!plan.skipped_pending_frame_ids.empty()) {
        std::string warning = "skipped " + std::to_string(plan.skipped_pending_frame_ids.size()) +
                              " trailing pending frame submission(s) with no delivered observation/"
                              "pixels:";
        for (const std::uint64_t frame_id : plan.skipped_pending_frame_ids) {
            warning += " " + std::to_string(frame_id);
        }
        plan.warnings.push_back(std::move(warning));
    }

    const std::uint64_t span_ns = static_cast<std::uint64_t>(plan.end_time_ns - plan.start_time_ns);
    const std::uint64_t step_ns = static_cast<std::uint64_t>(physics_step_ns);
    if (span_ns / step_ns > kMaxResimulationSteps) {
        fail("resimulation duration exceeds supported step limit (" +
             std::to_string(kMaxResimulationSteps) + " steps)");
    }

    plan.workbench_config = std::move(workbench);
    return plan;
}

auto run_resimulation(ResimulationPlan const& plan, IAlgorithm& algorithm,
                      std::string const& algorithm_id, ResimulationStepObserver const& observer,
                      ClosedLoopFrameProvider const& closed_loop_provider,
                      ClosedLoopStepProvider const& closed_loop_step_provider) -> ResimulationResult
{
    ResimulationAlgorithmIdentity identity;
    if (!algorithm_id.empty()) {
        identity.algorithm_id = algorithm_id;
    } else if (!plan.workbench_config.metadata.algorithm_id.empty()) {
        identity.algorithm_id = plan.workbench_config.metadata.algorithm_id;
    } else {
        identity.algorithm_id = "resimulated";
    }
    identity.algorithm_version = plan.workbench_config.metadata.algorithm_version;
    identity.algorithm_config_json = plan.workbench_config.metadata.algorithm_config_json;
    identity.model_id = plan.workbench_config.metadata.model_id;
    if (identity.algorithm_id.rfind("model:", 0) == 0) {
        identity.model_id = identity.algorithm_id.substr(6);
    }
    // This convenience overload has no asset descriptor; keep the recorded
    // experiment's model_id and asset fingerprints rather than erasing them.
    identity.replace_assets = false;
    return run_resimulation(plan, algorithm, identity, observer, closed_loop_provider,
                            closed_loop_step_provider);
}

auto run_resimulation(ResimulationPlan const& plan, IAlgorithm& algorithm,
                      ResimulationAlgorithmIdentity const& identity,
                      ResimulationStepObserver const& observer,
                      ClosedLoopFrameProvider const& closed_loop_provider,
                      ClosedLoopStepProvider const& closed_loop_step_provider) -> ResimulationResult
{
    ResimulationResult result;
    result.mode = plan.mode;
    result.original_generation = plan.original_generation;
    result.original_event_count = plan.original_events.size();
    result.warnings = plan.warnings;
    result.frames_skipped_pending = plan.skipped_pending_frame_ids.size();

    try {
        WorkbenchConfig config = plan.workbench_config;
        // FRS-40 residual: replace algorithm/model identity and asset hashes with
        // the actual execution descriptor and record parent lineage.
        config.metadata.algorithm_id =
            identity.algorithm_id.empty() ? std::string("resimulated") : identity.algorithm_id;
        if (!identity.algorithm_version.empty()) {
            config.metadata.algorithm_version = identity.algorithm_version;
        }
        config.metadata.model_id = identity.model_id;
        config.metadata.algorithm_config_json = identity.algorithm_config_json;
        config.metadata.parent_experiment = plan.log_path.filename().string();
        config.metadata.parent_generation = plan.original_generation;
        if (identity.replace_assets) {
            config.metadata.assets.erase(
                std::remove_if(config.metadata.assets.begin(), config.metadata.assets.end(),
                               [](WorkbenchAssetFingerprint const& asset) {
                                   return asset.role == "algorithm_plugin" ||
                                          asset.role == "model_profile" || asset.role == "model" ||
                                          asset.role == "model_runtime";
                               }),
                config.metadata.assets.end());
            for (const auto& asset : identity.assets) {
                config.metadata.assets.push_back(asset);
            }
        }
        if (plan.mode == ResimulationMode::kClosedLoop) {
            if (!closed_loop_provider && !closed_loop_step_provider) {
                result.error = "closed-loop resimulation requires a visual observation generator";
                result.comparison_json = Json{{"status", "error"}, {"error", result.error}}.dump(2);
                return result;
            }
        } else {
            struct TapeCursor
            {
                std::vector<MeasurementDeliveryEvent> const* events = nullptr;
                std::size_t index = 0U;
                std::optional<ImuSample> imu;
                std::optional<EncoderSample> encoder;
                // Preserve first-seen delivery order across range sensors; the
                // live SensorSuite delivers sensors in configured order, which
                // must not become lexicographic map order during replay.
                std::vector<RangeSensorSample> ranges;
                std::map<std::string, std::size_t> range_indices;
                std::optional<LocalizationSample> localization;
                void advance(TimeNs now_ns)
                {
                    if (events == nullptr) {
                        return;
                    }
                    while (index < events->size() && (*events)[index].time_ns <= now_ns) {
                        const MeasurementDeliveryEvent& event = (*events)[index++];
                        if (event.imu.has_value()) {
                            imu = event.imu;
                        }
                        if (event.encoder.has_value()) {
                            encoder = event.encoder;
                        }
                        if (event.range_sensor.has_value()) {
                            const RangeSensorSample& sample = *event.range_sensor;
                            const auto it = range_indices.find(sample.sensor_id);
                            if (it == range_indices.end()) {
                                range_indices.emplace(sample.sensor_id, ranges.size());
                                ranges.push_back(sample);
                            } else {
                                ranges[it->second] = sample;
                            }
                        }
                        if (event.localization.has_value()) {
                            localization = event.localization;
                        }
                    }
                }
            };
            if (!plan.observation_tape.empty()) {
                auto sensor_cursor = std::make_shared<TapeCursor>();
                sensor_cursor->events = &plan.observation_tape;
                auto localization_cursor = std::make_shared<TapeCursor>();
                localization_cursor->events = &plan.observation_tape;
                const DurationNs max_sample_age_ns = config.runtime.sensors.has_value()
                                                         ? config.runtime.sensors->max_sample_age_ns
                                                         : 0;
                config.runtime.fixed_sensor_tape_provider = [sensor_cursor,
                                                             max_sample_age_ns](TimeNs now_ns) {
                    sensor_cursor->advance(now_ns);
                    SensorSuiteOutput output;
                    output.imu = sensor_cursor->imu;
                    output.encoder = sensor_cursor->encoder;
                    output.range_sensors.reserve(sensor_cursor->ranges.size());
                    for (const auto& sample : sensor_cursor->ranges) {
                        RangeSensorSample copy = sample;
                        if (max_sample_age_ns > 0 && now_ns > copy.sample_time_ns &&
                            now_ns - copy.sample_time_ns > max_sample_age_ns) {
                            copy.valid = false;
                        }
                        output.range_sensors.push_back(std::move(copy));
                    }
                    const auto apply_stale = [&](auto& sample) {
                        if (max_sample_age_ns > 0 && now_ns > sample.sample_time_ns &&
                            now_ns - sample.sample_time_ns > max_sample_age_ns) {
                            sample.valid = false;
                        }
                    };
                    if (output.imu.has_value()) {
                        apply_stale(*output.imu);
                    }
                    if (output.encoder.has_value()) {
                        apply_stale(*output.encoder);
                    }
                    return output;
                };
                config.runtime.fixed_localization_tape_provider =
                    [localization_cursor](TimeNs now_ns) -> std::optional<LocalizationSample> {
                    localization_cursor->advance(now_ns);
                    return localization_cursor->localization;
                };
                if (!config.runtime.sensors.has_value()) {
                    config.runtime.fixed_sensor_tape_provider = {};
                }
                if (!config.runtime.localization.has_value()) {
                    config.runtime.fixed_localization_tape_provider = {};
                }
            } else {
                // Legacy logs without a full observation tape: replay the recorded
                // per-observation snapshots but NEVER read a future snapshot (FRS-53).
                if (config.runtime.sensors.has_value()) {
                    config.runtime.fixed_sensor_tape_provider = [](TimeNs) {
                        return SensorSuiteOutput{};
                    };
                }
                if (config.runtime.localization.has_value()) {
                    config.runtime.fixed_localization_tape_provider =
                        [](TimeNs) -> std::optional<LocalizationSample> { return std::nullopt; };
                }
                const bool expose_localization = config.runtime.expose_localization_to_algorithm;
                config.runtime.observation_input_synthesizer = [&plan, expose_localization](
                                                                   ObservationBundle& bundle,
                                                                   TimeNs release_time_ns) {
                    ResimulationObservationInputs const* recorded = nullptr;
                    if (bundle.frame.has_value()) {
                        const auto it = plan.observation_inputs.find(bundle.frame->frame_id());
                        if (it != plan.observation_inputs.end()) {
                            recorded = &it->second;
                        }
                    }
                    if (recorded == nullptr && !plan.observation_input_timeline.empty()) {
                        for (auto const& candidate : plan.observation_input_timeline) {
                            if (candidate.time_ns <= release_time_ns) {
                                recorded = &candidate;
                            } else {
                                break;
                            }
                        }
                    }
                    bundle.imu.reset();
                    bundle.encoder.reset();
                    bundle.range_sensors.clear();
                    bundle.localization.reset();
                    if (recorded == nullptr) {
                        return;
                    }
                    if (recorded->sensor_output.has_value()) {
                        bundle.imu = recorded->sensor_output->imu;
                        bundle.encoder = recorded->sensor_output->encoder;
                        bundle.range_sensors = recorded->sensor_output->range_sensors;
                    }
                    if (expose_localization && recorded->localization.has_value()) {
                        bundle.localization = recorded->localization;
                    }
                };
            }
        }
        std::unique_ptr<IVehicleModel> vehicle;
        if (plan.vehicle_initial_pose.has_value()) {
            if (plan.kinematic_vehicle_config.has_value()) {
                vehicle = std::make_unique<ExperimentalKinematicVehicleModel>(
                    *plan.kinematic_vehicle_config, *plan.vehicle_initial_pose);
            } else {
                vehicle = std::make_unique<TestVehicleStub>(
                    TestVehicleStubConfig{plan.vehicle_test_speed_scale},
                    *plan.vehicle_initial_pose);
            }
            config.runtime.vehicle = vehicle.get();
        }

        WorkbenchController controller(std::move(config), algorithm);
        if (!controller.runtime().is_healthy()) {
            result.error =
                "resimulation runtime unhealthy after init: " + controller.runtime().last_error();
            result.comparison_json = Json{{"status", "error"}, {"error", result.error}}.dump(2);
            return result;
        }
        if (plan.original_generation != 1U || plan.start_time_ns != 0) {
            controller.reset(plan.start_time_ns);
            if (!controller.runtime().is_healthy()) {
                result.error = "resimulation runtime unhealthy after reset: " +
                               controller.runtime().last_error();
                result.comparison_json = Json{{"status", "error"}, {"error", result.error}}.dump(2);
                return result;
            }
        }
        controller.resume();
        result.generated_generation = controller.runtime().generation();
        if (observer) {
            observer(controller.runtime().now_ns(), controller.runtime().current_snapshot());
        }

        const DurationNs step_ns = plan.workbench_config.runtime.session.physics_step_ns;
        std::uint64_t steps_taken = 0;
        auto advance_to = [&](TimeNs target_ns) -> bool {
            if (target_ns < controller.runtime().now_ns()) {
                result.error = "resimulation target time precedes current simulation time";
                return false;
            }
            while (controller.runtime().now_ns() < target_ns) {
                if (steps_taken >= kMaxResimulationSteps) {
                    result.error = "resimulation exceeded maximum step limit";
                    return false;
                }
                const TimeNs now = controller.runtime().now_ns();
                if (now > std::numeric_limits<TimeNs>::max() - step_ns) {
                    result.error = "resimulation simulation time overflow";
                    return false;
                }
                if (now + step_ns > target_ns) {
                    result.error = "recorded event time is not aligned with the physics step grid";
                    return false;
                }
                if (!controller.run_step()) {
                    result.error = "resimulation runtime step failed";
                    return false;
                }
                ++steps_taken;
                if (observer) {
                    observer(controller.runtime().now_ns(),
                             controller.runtime().current_snapshot());
                }
            }
            return true;
        };

        if (plan.mode == ResimulationMode::kClosedLoop) {
            struct TimedSnapshot
            {
                TimeNs time_ns = 0;
                WorldSnapshot snapshot;
            };
            std::vector<TimedSnapshot> history;
            const auto record_history = [&]() {
                history.push_back(TimedSnapshot{controller.runtime().now_ns(),
                                                controller.runtime().current_snapshot()});
            };
            const auto snapshot_at_or_before = [&](TimeNs time_ns) -> WorldSnapshot {
                if (history.empty()) {
                    return nullptr;
                }
                const auto it = std::upper_bound(
                    history.begin(), history.end(), time_ns,
                    [](TimeNs value, TimedSnapshot const& entry) { return value < entry.time_ns; });
                if (it == history.begin()) {
                    return nullptr;
                }
                return std::prev(it)->snapshot;
            };
            const auto submit_generated = [&](std::vector<Frame> frames) -> bool {
                for (auto& frame : frames) {
                    const FrameSubmissionResult submitted = controller.submit_frame(frame);
                    if (submitted != FrameSubmissionResult::kAccepted) {
                        result.error =
                            "closed-loop frame submission was not accepted for frame_id " +
                            std::to_string(frame.frame_id());
                        return false;
                    }
                    ++result.frames_submitted;
                }
                return true;
            };
            if (closed_loop_step_provider) {
                if (!submit_generated(closed_loop_step_provider(
                        controller.runtime().now_ns(), controller.runtime().current_snapshot(),
                        controller.runtime().generation()))) {
                    result.comparison_json =
                        Json{{"status", "error"}, {"error", result.error}}.dump(2);
                    return result;
                }
                while (controller.runtime().now_ns() < plan.end_time_ns) {
                    if (steps_taken >= kMaxResimulationSteps) {
                        result.error = "resimulation exceeded maximum step limit";
                        break;
                    }
                    const TimeNs now = controller.runtime().now_ns();
                    if (now > std::numeric_limits<TimeNs>::max() - step_ns) {
                        result.error = "resimulation simulation time overflow";
                        break;
                    }
                    if (now + step_ns > plan.end_time_ns) {
                        result.error =
                            "recorded end time is not aligned with the physics step grid";
                        break;
                    }
                    if (!controller.run_step()) {
                        result.error = "resimulation runtime step failed";
                        break;
                    }
                    ++steps_taken;
                    if (observer) {
                        observer(controller.runtime().now_ns(),
                                 controller.runtime().current_snapshot());
                    }
                    if (!submit_generated(closed_loop_step_provider(
                            controller.runtime().now_ns(), controller.runtime().current_snapshot(),
                            controller.runtime().generation()))) {
                        break;
                    }
                }
            } else {
                record_history();
                std::size_t capture_index = 0U;
                std::uint64_t next_frame_id = 1U;
                const auto emit_due = [&](TimeNs now) -> bool {
                    const auto& capture_times = plan.closed_loop_capture_times_ns;
                    while (capture_index < capture_times.size() &&
                           capture_times[capture_index] <= now) {
                        const TimeNs capture_time = capture_times[capture_index++];
                        const std::uint64_t frame_id = next_frame_id++;
                        WorldSnapshot causal_snapshot = snapshot_at_or_before(capture_time);
                        if (causal_snapshot == nullptr) {
                            result.error =
                                "closed-loop capture has no causal world snapshot at or before "
                                "capture time (future snapshot rejected)";
                            return false;
                        }
                        std::optional<Frame> generated = closed_loop_provider(
                            capture_time, causal_snapshot, frame_id,
                            controller.runtime().generation(), ObservationSource::kScreenCapture);
                        if (!generated.has_value()) {
                            continue;
                        }
                        std::vector<Frame> frames;
                        frames.push_back(std::move(*generated));
                        if (!submit_generated(std::move(frames))) {
                            return false;
                        }
                    }
                    return true;
                };
                if (!emit_due(controller.runtime().now_ns())) {
                    result.comparison_json =
                        Json{{"status", "error"}, {"error", result.error}}.dump(2);
                    return result;
                }
                while (controller.runtime().now_ns() < plan.end_time_ns) {
                    if (steps_taken >= kMaxResimulationSteps) {
                        result.error = "resimulation exceeded maximum step limit";
                        break;
                    }
                    const TimeNs now = controller.runtime().now_ns();
                    if (now > std::numeric_limits<TimeNs>::max() - step_ns) {
                        result.error = "resimulation simulation time overflow";
                        break;
                    }
                    if (now + step_ns > plan.end_time_ns) {
                        result.error =
                            "recorded end time is not aligned with the physics step grid";
                        break;
                    }
                    if (!controller.run_step()) {
                        result.error = "resimulation runtime step failed";
                        break;
                    }
                    ++steps_taken;
                    record_history();
                    if (observer) {
                        observer(controller.runtime().now_ns(),
                                 controller.runtime().current_snapshot());
                    }
                    if (!emit_due(controller.runtime().now_ns())) {
                        break;
                    }
                }
            }
            if (!result.error.empty()) {
                result.comparison_json = Json{{"status", "error"}, {"error", result.error}}.dump(2);
                return result;
            }
            std::uint64_t generated_event_count = 0U;
            for (auto const& event : controller.recorder().events()) {
                if (event.session_generation == controller.runtime().generation() &&
                    is_comparable_kind(event.kind)) {
                    ++generated_event_count;
                }
            }
            result.generated_generation = controller.runtime().generation();
            result.generated_event_count = generated_event_count;
            result.mode = ResimulationMode::kClosedLoop;
            result.matches_original = false;
            result.matched_events = 0U;
            result.mismatched_events = 0U;
            Json report = Json::object();
            report["status"] = "ok";
            report["mode"] = "closed_loop";
            report["matches_original"] = false;
            report["comparison_available"] = false;
            report["note"] =
                "closed-loop observations were regenerated from the new trajectory; recorded "
                "events are not directly comparable";
            report["original_generation"] = result.original_generation;
            report["generated_generation"] = result.generated_generation;
            report["frames_submitted"] = result.frames_submitted;
            report["original_event_count"] = result.original_event_count;
            report["generated_event_count"] = result.generated_event_count;
            report["warnings"] = result.warnings;
            result.comparison_json = report.dump(2);
            result.generated_experiment_json = controller.export_json();
            result.telemetry = controller.telemetry();
            result.ok = true;
            return result;
        }

        for (auto const& input : plan.frames) {
            if (!advance_to(input.submit_time_ns)) {
                result.comparison_json = Json{{"status", "error"}, {"error", result.error}}.dump(2);
                return result;
            }
            Frame frame = [&]() -> Frame {
                if (input.from_frame_store) {
                    if (!plan.frame_store) {
                        fail("frame store sidecar not available for frame_id " +
                             std::to_string(input.frame_id));
                    }
                    const FrameStoreRecordInfo* info =
                        plan.frame_store->find_record(input.store_record_index);
                    if (info == nullptr) {
                        fail("frame store record " + std::to_string(input.store_record_index) +
                             " disappeared before read for frame_id " +
                             std::to_string(input.frame_id));
                    }
                    std::vector<std::uint8_t> pixels = plan.frame_store->read_payload(*info);
                    if (pixels.size() != info->payload_bytes) {
                        fail("frame store payload size mismatch while reading record " +
                             std::to_string(input.store_record_index));
                    }
                    return Frame(1U, input.frame_id, controller.runtime().generation(),
                                 input.capture_time_ns, input.delivery_time_ns, input.source,
                                 info->width, info->height, info->pixel_format, std::move(pixels));
                }
                return Frame(1U, input.frame_id, controller.runtime().generation(),
                             input.capture_time_ns, input.delivery_time_ns, input.source,
                             input.width, input.height, input.pixel_format, input.inline_pixels);
            }();
            const FrameSubmissionResult submitted = controller.submit_frame(frame);
            if (submitted != FrameSubmissionResult::kAccepted) {
                result.error = "resimulation frame submission was not accepted for frame_id " +
                               std::to_string(input.frame_id);
                result.comparison_json = Json{{"status", "error"}, {"error", result.error}}.dump(2);
                return result;
            }
            ++result.frames_submitted;
        }
        if (!advance_to(plan.end_time_ns)) {
            result.comparison_json = Json{{"status", "error"}, {"error", result.error}}.dump(2);
            return result;
        }

        std::unordered_set<std::uint64_t> skipped_ids(plan.skipped_pending_frame_ids.begin(),
                                                      plan.skipped_pending_frame_ids.end());
        std::vector<ExperimentEvent> original_filtered;
        for (auto const& event : plan.original_events) {
            if (!is_comparable_kind(event.kind)) {
                continue;
            }
            if (event.kind == "frame_submit" && skipped_ids.contains(frame_id_from_event(event))) {
                continue;
            }
            original_filtered.push_back(event);
        }
        std::vector<ExperimentEvent> generated_filtered;
        for (auto const& event : controller.recorder().events()) {
            if (event.session_generation != controller.runtime().generation()) {
                continue;
            }
            if (!is_comparable_kind(event.kind)) {
                continue;
            }
            generated_filtered.push_back(event);
        }
        std::stable_sort(original_filtered.begin(), original_filtered.end(),
                         [](ExperimentEvent const& left, ExperimentEvent const& right) {
                             return event_sort_key(left) < event_sort_key(right);
                         });
        std::stable_sort(generated_filtered.begin(), generated_filtered.end(),
                         [](ExperimentEvent const& left, ExperimentEvent const& right) {
                             return event_sort_key(left) < event_sort_key(right);
                         });

        std::vector<Json> original_norm;
        original_norm.reserve(original_filtered.size());
        for (auto const& event : original_filtered) {
            original_norm.push_back(normalize_event(event));
        }
        std::vector<Json> generated_norm;
        generated_norm.reserve(generated_filtered.size());
        for (auto const& event : generated_filtered) {
            generated_norm.push_back(normalize_event(event));
        }

        result.original_event_count = original_norm.size();
        result.generated_event_count = generated_norm.size();
        const std::size_t common = std::min(original_norm.size(), generated_norm.size());
        for (std::size_t i = 0; i < common; ++i) {
            if (original_norm[i] == generated_norm[i]) {
                ++result.matched_events;
                continue;
            }
            ++result.mismatched_events;
            if (result.first_mismatches.size() < 10U) {
                result.first_mismatches.push_back(
                    ResimulationDiffEntry{i, true, true, original_norm[i].dump(),
                                          generated_norm[i].dump(), "normalized event mismatch"});
            }
        }
        if (original_norm.size() > common) {
            result.mismatched_events += original_norm.size() - common;
            for (std::size_t i = common;
                 i < original_norm.size() && result.first_mismatches.size() < 10U; ++i) {
                result.first_mismatches.push_back(ResimulationDiffEntry{
                    i, true, false, original_norm[i].dump(), "", "missing in resimulation"});
            }
        }
        if (generated_norm.size() > common) {
            result.mismatched_events += generated_norm.size() - common;
            for (std::size_t i = common;
                 i < generated_norm.size() && result.first_mismatches.size() < 10U; ++i) {
                result.first_mismatches.push_back(ResimulationDiffEntry{
                    i, false, true, "", generated_norm[i].dump(), "extra in resimulation"});
            }
        }
        result.matches_original =
            result.mismatched_events == 0U && original_norm.size() == generated_norm.size();

        Json report = Json::object();
        report["status"] = "ok";
        report["mode"] = "fixed_input";
        report["matches_original"] = result.matches_original;
        report["original_generation"] = result.original_generation;
        report["generated_generation"] = result.generated_generation;
        report["frames_submitted"] = result.frames_submitted;
        report["frames_skipped_pending"] = result.frames_skipped_pending;
        report["original_event_count"] = result.original_event_count;
        report["generated_event_count"] = result.generated_event_count;
        report["matched_events"] = result.matched_events;
        report["mismatched_events"] = result.mismatched_events;
        report["warnings"] = result.warnings;
        Json mismatches = Json::array();
        for (auto const& entry : result.first_mismatches) {
            Json item = Json::object();
            item["index"] = entry.index;
            item["has_original"] = entry.has_original;
            item["has_generated"] = entry.has_generated;
            item["reason"] = entry.reason;
            item["original"] =
                entry.has_original ? Json::parse(entry.original_json) : Json(nullptr);
            item["generated"] =
                entry.has_generated ? Json::parse(entry.generated_json) : Json(nullptr);
            mismatches.push_back(std::move(item));
        }
        report["first_mismatches"] = std::move(mismatches);
        result.comparison_json = report.dump(2);
        result.generated_experiment_json = controller.export_json();
        result.telemetry = controller.telemetry();
        result.ok = true;
        return result;
    } catch (std::exception const& error) {
        result.ok = false;
        result.error = error.what();
        result.comparison_json = Json{{"status", "error"}, {"error", result.error}}.dump(2);
        return result;
    } catch (...) {
        result.ok = false;
        result.error = "resimulation failed with unknown exception";
        result.comparison_json = Json{{"status", "error"}, {"error", result.error}}.dump(2);
        return result;
    }
}

}  // namespace fogrescue::core
