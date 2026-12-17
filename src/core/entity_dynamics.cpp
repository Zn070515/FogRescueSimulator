#include "fogrescue/core/entity_dynamics.hpp"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <initializer_list>
#include <nlohmann/json.hpp>
#include <sstream>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace fogrescue::core {
namespace {

constexpr double kPi = 3.14159265358979323846;

using Json = nlohmann::json;

auto finite_vec(Vec3 value) noexcept -> bool
{
    return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
}

auto finite_non_negative(double value) noexcept -> bool
{
    return std::isfinite(value) && value >= 0.0;
}

auto finite_positive(double value) noexcept -> bool
{
    return std::isfinite(value) && value > 0.0;
}

auto segment_length(Vec3 const& a, Vec3 const& b) noexcept -> double
{
    const double dx = b.x - a.x;
    const double dy = b.y - a.y;
    return std::sqrt(dx * dx + dy * dy);
}

auto wrapped_distance(double distance_m, double length_m) noexcept -> double
{
    double wrapped = std::fmod(distance_m, length_m);
    if (wrapped < 0.0) {
        wrapped += length_m;
    }
    return wrapped;
}

auto path_total_length(EntityPathSpec const& path) -> double
{
    if (path.waypoints.size() < 2U) {
        throw std::invalid_argument("entity path requires at least two waypoints");
    }
    for (auto const& point : path.waypoints) {
        if (!finite_vec(point)) {
            throw std::invalid_argument("entity path waypoints must be finite");
        }
    }
    if (!std::isfinite(path.speed_mps) || path.speed_mps <= 0.0) {
        throw std::invalid_argument("entity path speed must be finite and positive");
    }
    double total = 0.0;
    for (std::size_t i = 1; i < path.waypoints.size(); ++i) {
        total += segment_length(path.waypoints[i - 1U], path.waypoints[i]);
    }
    if (path.mode == EntityPathMode::kLoop) {
        total += segment_length(path.waypoints.back(), path.waypoints.front());
    }
    if (!(total > 0.0)) {
        throw std::invalid_argument("entity path total length must be positive");
    }
    return total;
}

// Validates one experimental behavior and returns its one-way path length.
auto validate_behavior_spec(EntityBehaviorSpec const& spec) -> double
{
    if (spec.entity_id.empty()) {
        throw std::invalid_argument("entity behavior entity_id must not be empty");
    }
    if (spec.waypoints.size() < 2U) {
        throw std::invalid_argument("entity behavior requires at least two waypoints");
    }
    for (auto const& point : spec.waypoints) {
        if (!finite_vec(point)) {
            throw std::invalid_argument("entity behavior waypoints must be finite");
        }
    }
    if (!finite_positive(spec.speed_mps)) {
        throw std::invalid_argument("entity behavior speed must be finite and positive");
    }
    if (!spec.dwell_times_s.empty() && spec.dwell_times_s.size() != spec.waypoints.size()) {
        throw std::invalid_argument(
            "entity behavior dwell_times_s must be empty or have one entry per waypoint");
    }
    for (double dwell : spec.dwell_times_s) {
        if (!finite_non_negative(dwell)) {
            throw std::invalid_argument("entity behavior dwell times must be finite and >= 0");
        }
    }
    if (!finite_non_negative(spec.start_delay_s) || !finite_non_negative(spec.yield_distance_m) ||
        !finite_non_negative(spec.resume_delay_s)) {
        throw std::invalid_argument(
            "entity behavior delays/yield distance must be finite and non-negative");
    }
    if (spec.path_mode != EntityPathMode::kLoop && spec.path_mode != EntityPathMode::kPingPong) {
        throw std::invalid_argument("unknown entity behavior path_mode");
    }
    if (!finite_non_negative(spec.avoid_distance_m)) {
        throw std::invalid_argument("entity behavior avoid_distance_m must be finite and >= 0");
    }
    if (spec.behavior == EntityBehaviorMode::kYieldToVehicle) {
        if (!(spec.yield_distance_m > 0.0)) {
            throw std::invalid_argument("yield_to_vehicle behavior requires yield_distance_m > 0");
        }
        if (spec.avoid_distance_m != 0.0 || !spec.avoid_entity_ids.empty()) {
            throw std::invalid_argument(
                "yield_to_vehicle behavior does not accept avoid parameters");
        }
    } else if (spec.behavior == EntityBehaviorMode::kDwellPatrol) {
        if (spec.yield_distance_m != 0.0) {
            throw std::invalid_argument(
                "dwell_patrol behavior does not accept a non-zero yield_distance_m");
        }
        if (spec.avoid_distance_m != 0.0 || !spec.avoid_entity_ids.empty()) {
            throw std::invalid_argument("dwell_patrol behavior does not accept avoid parameters");
        }
    } else if (spec.behavior == EntityBehaviorMode::kAvoidEntities) {
        if (spec.yield_distance_m != 0.0) {
            throw std::invalid_argument(
                "avoid_entities behavior does not accept a non-zero yield_distance_m");
        }
        if (!(spec.avoid_distance_m > 0.0)) {
            throw std::invalid_argument("avoid_entities behavior requires avoid_distance_m > 0");
        }
        if (spec.avoid_entity_ids.empty()) {
            throw std::invalid_argument(
                "avoid_entities behavior requires at least one avoid_entity_ids target");
        }
        std::unordered_set<std::string> seen_targets;
        for (auto const& target : spec.avoid_entity_ids) {
            if (target.empty()) {
                throw std::invalid_argument(
                    "avoid_entities behavior avoid_entity_ids must be non-empty");
            }
            if (target == spec.entity_id) {
                throw std::invalid_argument(
                    "avoid_entities behavior cannot reference its own entity id");
            }
            if (!seen_targets.insert(target).second) {
                throw std::invalid_argument(
                    "avoid_entities behavior contains duplicate avoid_entity_ids target");
            }
        }
    } else {
        throw std::invalid_argument("unknown entity behavior mode");
    }
    double total = 0.0;
    for (std::size_t i = 1; i < spec.waypoints.size(); ++i) {
        const double length = segment_length(spec.waypoints[i - 1U], spec.waypoints[i]);
        if (!(length > 0.0)) {
            throw std::invalid_argument("entity behavior consecutive waypoints must differ");
        }
        total += length;
    }
    if (spec.path_mode == EntityPathMode::kLoop) {
        const double closing = segment_length(spec.waypoints.back(), spec.waypoints.front());
        if (!(closing > 0.0)) {
            throw std::invalid_argument("loop entity behavior closing segment must be positive");
        }
        total += closing;
    }
    if (!(total > 0.0)) {
        throw std::invalid_argument("entity behavior path length must be positive");
    }
    return total;
}

auto require_json_field(Json const& object, char const* key, std::string const& path) -> Json const&
{
    if (!object.is_object()) {
        throw std::invalid_argument(path + ": expected object");
    }
    const auto it = object.find(key);
    if (it == object.end()) {
        throw std::invalid_argument(path + ": missing field '" + key + "'");
    }
    return *it;
}

void require_allowed_json_keys(Json const& object, std::initializer_list<char const*> allowed,
                               std::string const& path)
{
    if (!object.is_object()) {
        throw std::invalid_argument(path + ": expected object");
    }
    for (auto const& item : object.items()) {
        bool ok = false;
        for (char const* key : allowed) {
            if (item.key() == key) {
                ok = true;
                break;
            }
        }
        if (!ok) {
            throw std::invalid_argument(path + ": unknown field '" + item.key() + "'");
        }
    }
}

auto json_number(Json const& value, std::string const& path) -> double
{
    if (!value.is_number()) {
        throw std::invalid_argument(path + ": expected number");
    }
    const double number = value.get<double>();
    if (!std::isfinite(number)) {
        throw std::invalid_argument(path + ": must be finite");
    }
    return number;
}

auto parse_behavior_json(Json const& value, std::string const& path) -> EntityBehaviorSpec
{
    require_allowed_json_keys(value,
                              {"entity_id", "waypoints", "speed_mps", "path_mode", "behavior",
                               "dwell_times_s", "start_delay_s", "yield_distance_m",
                               "resume_delay_s", "avoid_distance_m", "avoid_entity_ids"},
                              path);
    EntityBehaviorSpec spec;
    auto const& entity_id = require_json_field(value, "entity_id", path);
    if (!entity_id.is_string() || entity_id.get<std::string>().empty()) {
        throw std::invalid_argument(path + ".entity_id: expected non-empty string");
    }
    spec.entity_id = entity_id.get<std::string>();
    auto const& waypoints = require_json_field(value, "waypoints", path);
    if (!waypoints.is_array() || waypoints.size() < 2U) {
        throw std::invalid_argument(path + ".waypoints: expected array of at least two points");
    }
    for (std::size_t i = 0; i < waypoints.size(); ++i) {
        auto const& point = waypoints[i];
        const std::string point_path = path + ".waypoints[" + std::to_string(i) + "]";
        if (!point.is_array() || (point.size() != 2U && point.size() != 3U)) {
            throw std::invalid_argument(point_path + ": expected [x,y] or [x,y,z]");
        }
        Vec3 position;
        position.x = json_number(point[0], point_path + "[0]");
        position.y = json_number(point[1], point_path + "[1]");
        position.z = point.size() == 3U ? json_number(point[2], point_path + "[2]") : 0.0;
        spec.waypoints.push_back(position);
    }
    spec.speed_mps = json_number(require_json_field(value, "speed_mps", path), path + ".speed_mps");
    const std::string path_mode =
        require_json_field(value, "path_mode", path).is_string()
            ? require_json_field(value, "path_mode", path).get<std::string>()
            : "";
    if (path_mode == "loop") {
        spec.path_mode = EntityPathMode::kLoop;
    } else if (path_mode == "pingpong") {
        spec.path_mode = EntityPathMode::kPingPong;
    } else {
        throw std::invalid_argument(path + ".path_mode: expected loop or pingpong");
    }
    const std::string behavior =
        require_json_field(value, "behavior", path).is_string()
            ? require_json_field(value, "behavior", path).get<std::string>()
            : "";
    if (behavior == "dwell_patrol") {
        spec.behavior = EntityBehaviorMode::kDwellPatrol;
    } else if (behavior == "yield_to_vehicle") {
        spec.behavior = EntityBehaviorMode::kYieldToVehicle;
    } else if (behavior == "avoid_entities") {
        spec.behavior = EntityBehaviorMode::kAvoidEntities;
    } else {
        throw std::invalid_argument(
            path + ".behavior: expected dwell_patrol, yield_to_vehicle or avoid_entities");
    }
    if (value.contains("dwell_times_s")) {
        auto const& dwells = value.at("dwell_times_s");
        if (!dwells.is_array()) {
            throw std::invalid_argument(path + ".dwell_times_s: expected array");
        }
        for (std::size_t i = 0; i < dwells.size(); ++i) {
            spec.dwell_times_s.push_back(
                json_number(dwells[i], path + ".dwell_times_s[" + std::to_string(i) + "]"));
        }
    }
    if (value.contains("start_delay_s")) {
        spec.start_delay_s = json_number(value.at("start_delay_s"), path + ".start_delay_s");
    }
    if (value.contains("yield_distance_m")) {
        spec.yield_distance_m =
            json_number(value.at("yield_distance_m"), path + ".yield_distance_m");
    }
    if (value.contains("resume_delay_s")) {
        spec.resume_delay_s = json_number(value.at("resume_delay_s"), path + ".resume_delay_s");
    }
    if (value.contains("avoid_distance_m")) {
        spec.avoid_distance_m =
            json_number(value.at("avoid_distance_m"), path + ".avoid_distance_m");
    }
    if (value.contains("avoid_entity_ids")) {
        auto const& targets = value.at("avoid_entity_ids");
        if (!targets.is_array()) {
            throw std::invalid_argument(path + ".avoid_entity_ids: expected array of strings");
        }
        for (std::size_t i = 0; i < targets.size(); ++i) {
            if (!targets[i].is_string() || targets[i].get<std::string>().empty()) {
                throw std::invalid_argument(path + ".avoid_entity_ids[" + std::to_string(i) +
                                            "]: expected non-empty string");
            }
            spec.avoid_entity_ids.push_back(targets[i].get<std::string>());
        }
    }
    (void)validate_behavior_spec(spec);
    return spec;
}

}  // namespace

auto load_entity_behaviors_from_json(std::string_view json_text) -> std::vector<EntityBehaviorSpec>
{
    const std::string root_path = "$";
    Json root;
    try {
        root = Json::parse(json_text.begin(), json_text.end());
    } catch (Json::exception const& error) {
        throw std::invalid_argument(std::string("entity behavior JSON parse error: ") +
                                    error.what());
    }
    require_allowed_json_keys(root, {"schema_version", "status", "behaviors"}, root_path);
    auto const& schema = require_json_field(root, "schema_version", root_path);
    if (!schema.is_number_integer() ||
        (schema.is_number_unsigned() ? schema.get<std::uint64_t>() != 1U
                                     : schema.get<std::int64_t>() != 1)) {
        throw std::invalid_argument("$.schema_version: expected 1");
    }
    auto const& status = require_json_field(root, "status", root_path);
    if (!status.is_string() || status.get<std::string>().empty()) {
        throw std::invalid_argument("$.status: expected non-empty string");
    }
    auto const& behaviors = require_json_field(root, "behaviors", root_path);
    if (!behaviors.is_array() || behaviors.empty()) {
        throw std::invalid_argument("$.behaviors: expected non-empty array");
    }
    std::vector<EntityBehaviorSpec> result;
    std::unordered_set<std::string> seen;
    for (std::size_t i = 0; i < behaviors.size(); ++i) {
        const std::string path = "$.behaviors[" + std::to_string(i) + "]";
        EntityBehaviorSpec spec = parse_behavior_json(behaviors[i], path);
        if (!seen.insert(spec.entity_id).second) {
            throw std::invalid_argument(path + ".entity_id: duplicate behavior for entity '" +
                                        spec.entity_id + "'");
        }
        result.push_back(std::move(spec));
    }
    return result;
}

auto load_entity_behaviors_from_file(std::filesystem::path const& path)
    -> std::vector<EntityBehaviorSpec>
{
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        throw std::invalid_argument("entity behavior file not found: " + path.string());
    }
    std::ostringstream buffer;
    buffer << input.rdbuf();
    if (input.bad()) {
        throw std::invalid_argument("failed to read entity behavior file: " + path.string());
    }
    try {
        return load_entity_behaviors_from_json(buffer.str());
    } catch (std::invalid_argument const& error) {
        throw std::invalid_argument(path.string() + ": " + error.what());
    }
}

EntityDynamicsEngine::EntityDynamicsEngine(SceneDefinition const& scene,
                                           EntityDynamicsConfig const& config, TimeNs start_ns)
    : config_(config), start_ns_(start_ns)
{
    std::vector<double> path_lengths;
    path_lengths.reserve(config_.paths.size());
    std::unordered_set<std::string> path_ids;
    for (std::size_t i = 0; i < config_.paths.size(); ++i) {
        EntityPathSpec const& path = config_.paths[i];
        if (path.entity_id.empty()) {
            throw std::invalid_argument("entity path entity_id must not be empty");
        }
        if (!path_ids.insert(path.entity_id).second) {
            throw std::invalid_argument("duplicate entity path for '" + path.entity_id + "'");
        }
        path_lengths.push_back(path_total_length(path));
    }
    std::unordered_set<std::string> motion_ids;
    for (auto const& motion : config_.motions) {
        if (!finite_vec(motion.velocity_mps)) {
            throw std::invalid_argument("entity velocity must be finite");
        }
        motion_ids.insert(motion.entity_id);
    }

    struct PreparedBehavior
    {
        EntityBehaviorSpec spec;
        double path_length_m = 0.0;
        double cycle_length_m = 0.0;
        std::vector<BehaviorEvent> events;
        std::vector<std::size_t> avoid_target_indices;
    };
    std::unordered_map<std::string, std::size_t> scene_entity_indices;
    for (std::size_t i = 0; i < scene.entities.size(); ++i) {
        scene_entity_indices.emplace(scene.entities[i].id, i);
    }
    std::unordered_map<std::string, PreparedBehavior> prepared_behaviors;
    for (std::size_t i = 0; i < config_.behaviors.size(); ++i) {
        EntityBehaviorSpec const& spec = config_.behaviors[i];
        const double path_length = validate_behavior_spec(spec);
        if (prepared_behaviors.contains(spec.entity_id)) {
            throw std::invalid_argument("duplicate entity behavior for '" + spec.entity_id + "'");
        }
        if (path_ids.contains(spec.entity_id) || motion_ids.contains(spec.entity_id)) {
            throw std::invalid_argument("entity '" + spec.entity_id +
                                        "' cannot combine behavior with path/motion");
        }
        if (!scene_entity_indices.contains(spec.entity_id)) {
            throw std::invalid_argument("entity behavior references unknown entity '" +
                                        spec.entity_id + "'");
        }
        PreparedBehavior prepared;
        prepared.spec = spec;
        for (auto const& target_id : spec.avoid_entity_ids) {
            const auto it = scene_entity_indices.find(target_id);
            if (it == scene_entity_indices.end()) {
                throw std::invalid_argument("entity behavior references unknown avoid target '" +
                                            target_id + "'");
            }
            prepared.avoid_target_indices.push_back(it->second);
        }
        prepared.path_length_m = path_length;
        if (spec.path_mode == EntityPathMode::kLoop) {
            prepared.cycle_length_m = path_length;
            prepared.events.push_back(BehaviorEvent{0.0, 0U});
            double accumulated = 0.0;
            for (std::size_t point = 1; point < spec.waypoints.size(); ++point) {
                accumulated += segment_length(spec.waypoints[point - 1U], spec.waypoints[point]);
                prepared.events.push_back(BehaviorEvent{accumulated, point});
            }
            prepared.events.push_back(BehaviorEvent{path_length, 0U});
        } else {
            prepared.cycle_length_m = 2.0 * path_length;
            std::vector<double> cumulative(spec.waypoints.size(), 0.0);
            for (std::size_t point = 1; point < spec.waypoints.size(); ++point) {
                cumulative[point] =
                    cumulative[point - 1U] +
                    segment_length(spec.waypoints[point - 1U], spec.waypoints[point]);
            }
            prepared.events.push_back(BehaviorEvent{0.0, 0U});
            for (std::size_t point = 1; point < spec.waypoints.size(); ++point) {
                prepared.events.push_back(BehaviorEvent{cumulative[point], point});
            }
            for (std::size_t point = spec.waypoints.size() - 1U; point-- > 1U;) {
                prepared.events.push_back(
                    BehaviorEvent{2.0 * path_length - cumulative[point], point});
            }
            prepared.events.push_back(BehaviorEvent{2.0 * path_length, 0U});
        }
        prepared_behaviors.emplace(spec.entity_id, std::move(prepared));
    }

    for (auto const& entity : scene.entities) {
        TrackedEntity tracked;
        tracked.entity_id = entity.id;
        tracked.initial_position_m = entity.placement.position_m;
        tracked.yaw_rad = entity.placement.yaw_rad;
        tracked.physical = entity.layer == WorldLayer::kPhysical;
        tracked.velocity_mps = Vec3{};
        bool has_motion = false;
        for (auto const& motion : config_.motions) {
            if (motion.entity_id == entity.id) {
                has_motion = true;
                tracked.velocity_mps.x += motion.velocity_mps.x;
                tracked.velocity_mps.y += motion.velocity_mps.y;
                tracked.velocity_mps.z += motion.velocity_mps.z;
            }
        }
        for (std::size_t i = 0; i < config_.paths.size(); ++i) {
            EntityPathSpec const& path = config_.paths[i];
            if (path.entity_id != entity.id) {
                continue;
            }
            if (has_motion) {
                throw std::invalid_argument("entity '" + entity.id +
                                            "' cannot have both motion and path");
            }
            tracked.has_path = true;
            tracked.waypoints = path.waypoints;
            tracked.path_speed_mps = path.speed_mps;
            tracked.path_length_m = path_lengths[i];
            tracked.path_mode = path.mode;
        }
        if (auto behavior_it = prepared_behaviors.find(entity.id);
            behavior_it != prepared_behaviors.end()) {
            if (has_motion || tracked.has_path) {
                throw std::invalid_argument("entity '" + entity.id +
                                            "' cannot have behavior with motion/path");
            }
            const PreparedBehavior& prepared = behavior_it->second;
            tracked.has_behavior = true;
            tracked.behavior = prepared.spec;
            tracked.avoid_target_indices = prepared.avoid_target_indices;
            tracked.behavior_events = prepared.events;
            tracked.behavior_cycle_length_m = prepared.cycle_length_m;
            tracked.waypoints = prepared.spec.waypoints;
            tracked.path_speed_mps = prepared.spec.speed_mps;
            tracked.path_length_m = prepared.path_length_m;
            tracked.path_mode = prepared.spec.path_mode;
        }
        entities_.push_back(std::move(tracked));
    }
    behavior_states_.resize(entities_.size());
    for (std::size_t i = 0; i < entities_.size(); ++i) {
        if (entities_[i].has_behavior) {
            behavior_states_[i].start_remaining_s = entities_[i].behavior.start_delay_s;
        }
    }
}

void EntityDynamicsEngine::reset(TimeNs start_ns)
{
    start_ns_ = start_ns;
    for (std::size_t i = 0; i < entities_.size() && i < behavior_states_.size(); ++i) {
        behavior_states_[i] = BehaviorRuntimeState{};
        if (entities_[i].has_behavior) {
            behavior_states_[i].start_remaining_s = entities_[i].behavior.start_delay_s;
        }
    }
}

auto EntityDynamicsEngine::path_pose(TrackedEntity const& entity, double distance_m)
    -> EntityRuntimeState
{
    EntityRuntimeState state;
    state.entity_id = entity.entity_id;
    state.active = true;

    const auto interpolate_segment = [&](std::size_t start_index, double local_distance,
                                         bool reverse) {
        Vec3 const& a = entity.waypoints[start_index];
        Vec3 const& b = entity.waypoints[start_index + 1U];
        const double length = segment_length(a, b);
        const double fraction = length > 0.0 ? std::clamp(local_distance / length, 0.0, 1.0) : 0.0;
        state.position_m = Vec3{a.x + (b.x - a.x) * fraction, a.y + (b.y - a.y) * fraction,
                                a.z + (b.z - a.z) * fraction};
        double yaw = std::atan2(b.y - a.y, b.x - a.x);
        if (reverse) {
            yaw += kPi;
        }
        while (yaw > kPi) {
            yaw -= 2.0 * kPi;
        }
        while (yaw <= -kPi) {
            yaw += 2.0 * kPi;
        }
        state.yaw_rad = yaw;
    };

    const std::size_t count = entity.waypoints.size();
    if (entity.path_mode == EntityPathMode::kPingPong) {
        const double cycle = 2.0 * entity.path_length_m;
        double d = wrapped_distance(distance_m, cycle);
        bool reverse = false;
        if (d > entity.path_length_m) {
            d = cycle - d;
            reverse = true;
        }
        double accumulated = 0.0;
        for (std::size_t i = 0; i + 1U < count; ++i) {
            const double length = segment_length(entity.waypoints[i], entity.waypoints[i + 1U]);
            if (length <= 0.0) {
                continue;
            }
            if (d <= accumulated + length || i + 2U == count) {
                interpolate_segment(i, d - accumulated, reverse);
                return state;
            }
            accumulated += length;
        }
    } else {
        double d = wrapped_distance(distance_m, entity.path_length_m);
        if (d == entity.path_length_m) {
            d = 0.0;
        }
        double accumulated = 0.0;
        for (std::size_t i = 0; i + 1U < count; ++i) {
            const double length = segment_length(entity.waypoints[i], entity.waypoints[i + 1U]);
            if (length <= 0.0) {
                continue;
            }
            if (d <= accumulated + length) {
                interpolate_segment(i, d - accumulated, false);
                return state;
            }
            accumulated += length;
        }
        // Closing segment from the last waypoint back to the first.
        const double closing = segment_length(entity.waypoints.back(), entity.waypoints.front());
        if (closing > 0.0) {
            const std::size_t closing_start = count - 1U;
            Vec3 const& a = entity.waypoints[closing_start];
            Vec3 const& b = entity.waypoints.front();
            const double fraction = std::clamp((d - accumulated) / closing, 0.0, 1.0);
            state.position_m = Vec3{a.x + (b.x - a.x) * fraction, a.y + (b.y - a.y) * fraction,
                                    a.z + (b.z - a.z) * fraction};
            state.yaw_rad = std::atan2(b.y - a.y, b.x - a.x);
            return state;
        }
    }
    state.position_m = entity.waypoints.front();
    state.yaw_rad = entity.yaw_rad;
    return state;
}

auto EntityDynamicsEngine::update_step(TimeNs time_ns, DurationNs dt_ns, Pose2D const& vehicle_pose)
    -> EntityStateUpdate
{
    return update_step(time_ns, dt_ns, vehicle_pose, vehicle_pose);
}

auto EntityDynamicsEngine::update(TimeNs time_ns) const -> EntityStateUpdate
{
    EntityStateUpdate update;
    const double elapsed_s = static_cast<double>(time_ns - start_ns_) / 1.0e9;
    for (auto const& entity : entities_) {
        EntityRuntimeState state;
        if (entity.has_path || entity.has_behavior) {
            const double distance = entity.path_speed_mps * std::max(0.0, elapsed_s);
            state = path_pose(entity, distance);
        } else {
            state.entity_id = entity.entity_id;
            state.position_m =
                Vec3{entity.initial_position_m.x + entity.velocity_mps.x * elapsed_s,
                     entity.initial_position_m.y + entity.velocity_mps.y * elapsed_s,
                     entity.initial_position_m.z + entity.velocity_mps.z * elapsed_s};
            state.yaw_rad = entity.yaw_rad;
            state.active = true;
        }
        if (entity.physical) {
            update.physical_entities.push_back(std::move(state));
        } else {
            update.virtual_entities.push_back(std::move(state));
        }
    }
    return update;
}

auto EntityDynamicsEngine::update_step(TimeNs time_ns, DurationNs dt_ns,
                                       Pose2D const& physical_vehicle_pose,
                                       Pose2D const& virtual_vehicle_pose) -> EntityStateUpdate
{
    if (dt_ns < 0) {
        throw std::invalid_argument("entity dynamics update_step dt_ns must be non-negative");
    }
    EntityStateUpdate update;
    const double elapsed_s = static_cast<double>(time_ns - start_ns_) / 1.0e9;
    const double step_s = static_cast<double>(dt_ns) / 1.0e9;
    // Pre-step overview of every entity's position so avoid_entities behaviors
    // can observe other entities deterministically; entries updated as the loop
    // advances each entity (later entities observe the target's pre-step pose).
    std::vector<EntityRuntimeState> current_states(entities_.size());
    for (std::size_t index = 0; index < entities_.size(); ++index) {
        const TrackedEntity& tracked_entity = entities_[index];
        if (tracked_entity.has_behavior && index < behavior_states_.size()) {
            current_states[index] =
                path_pose(tracked_entity, behavior_states_[index].path_distance_m);
        } else if (tracked_entity.has_path) {
            current_states[index] =
                path_pose(tracked_entity, tracked_entity.path_speed_mps * std::max(0.0, elapsed_s));
        } else {
            EntityRuntimeState prefill;
            prefill.entity_id = tracked_entity.entity_id;
            prefill.position_m = Vec3{
                tracked_entity.initial_position_m.x + tracked_entity.velocity_mps.x * elapsed_s,
                tracked_entity.initial_position_m.y + tracked_entity.velocity_mps.y * elapsed_s,
                tracked_entity.initial_position_m.z + tracked_entity.velocity_mps.z * elapsed_s};
            prefill.yaw_rad = tracked_entity.yaw_rad;
            prefill.active = true;
            current_states[index] = std::move(prefill);
        }
    }
    for (std::size_t entity_index = 0; entity_index < entities_.size(); ++entity_index) {
        TrackedEntity const& entity = entities_[entity_index];
        EntityRuntimeState state;
        if (entity.has_behavior && entity_index < behavior_states_.size()) {
            BehaviorRuntimeState& runtime = behavior_states_[entity_index];
            if (dt_ns > 0 && std::isfinite(step_s) && step_s > 0.0) {
                double remaining_s = step_s;
                if (runtime.start_remaining_s > 0.0) {
                    if (remaining_s <= runtime.start_remaining_s) {
                        runtime.start_remaining_s -= remaining_s;
                        remaining_s = 0.0;
                    } else {
                        remaining_s -= runtime.start_remaining_s;
                        runtime.start_remaining_s = 0.0;
                    }
                }
                if (remaining_s > 1e-12) {
                    bool paused = false;
                    bool avoid_trigger = false;
                    if (entity.behavior.behavior == EntityBehaviorMode::kYieldToVehicle) {
                        const EntityRuntimeState current =
                            path_pose(entity, runtime.path_distance_m);
                        const Pose2D& vehicle_pose =
                            entity.physical ? physical_vehicle_pose : virtual_vehicle_pose;
                        const double dx = current.position_m.x - vehicle_pose.x_m;
                        const double dy = current.position_m.y - vehicle_pose.y_m;
                        const double vehicle_distance = std::sqrt(dx * dx + dy * dy);
                        avoid_trigger = std::isfinite(vehicle_distance) &&
                                        vehicle_distance <= entity.behavior.yield_distance_m;
                    } else if (entity.behavior.behavior == EntityBehaviorMode::kAvoidEntities) {
                        const EntityRuntimeState& current = current_states[entity_index];
                        for (std::size_t target_index : entity.avoid_target_indices) {
                            if (target_index >= current_states.size()) {
                                continue;
                            }
                            const EntityRuntimeState& target = current_states[target_index];
                            if (!target.active) {
                                continue;
                            }
                            const double dx = current.position_m.x - target.position_m.x;
                            const double dy = current.position_m.y - target.position_m.y;
                            const double distance = std::sqrt(dx * dx + dy * dy);
                            if (std::isfinite(distance) &&
                                distance <= entity.behavior.avoid_distance_m) {
                                avoid_trigger = true;
                                break;
                            }
                        }
                    }
                    if (avoid_trigger) {
                        runtime.yielded = true;
                        runtime.yield_hold_remaining_s = entity.behavior.resume_delay_s;
                        paused = true;
                    } else if (runtime.yielded) {
                        if (remaining_s <= runtime.yield_hold_remaining_s) {
                            runtime.yield_hold_remaining_s -= remaining_s;
                            paused = true;
                        } else {
                            remaining_s -= runtime.yield_hold_remaining_s;
                            runtime.yield_hold_remaining_s = 0.0;
                            runtime.yielded = false;
                        }
                    }
                    if (!paused && remaining_s > 1e-12 && runtime.dwell_remaining_s > 0.0) {
                        if (remaining_s <= runtime.dwell_remaining_s) {
                            runtime.dwell_remaining_s -= remaining_s;
                            remaining_s = 0.0;
                            paused = true;
                        } else {
                            remaining_s -= runtime.dwell_remaining_s;
                            runtime.dwell_remaining_s = 0.0;
                        }
                    }
                    if (!paused && remaining_s > 1e-12) {
                        const double speed = entity.behavior.speed_mps;
                        const double cycle = entity.behavior_cycle_length_m;
                        int guard = 0;
                        while (remaining_s > 1e-12 && guard < 100000) {
                            ++guard;
                            const double current = wrapped_distance(runtime.path_distance_m, cycle);
                            auto next_it = std::upper_bound(
                                entity.behavior_events.begin(), entity.behavior_events.end(),
                                current + 1e-9, [](double value, BehaviorEvent const& event) {
                                    return value < event.distance_m;
                                });
                            if (next_it == entity.behavior_events.end()) {
                                runtime.path_distance_m = 0.0;
                                continue;
                            }
                            const double to_event = next_it->distance_m - current;
                            const double max_move = speed * remaining_s;
                            if (max_move + 1e-12 < to_event) {
                                runtime.path_distance_m =
                                    wrapped_distance(current + max_move, cycle);
                                remaining_s = 0.0;
                            } else {
                                remaining_s = std::max(0.0, remaining_s - to_event / speed);
                                runtime.path_distance_m =
                                    wrapped_distance(next_it->distance_m, cycle);
                                const double dwell =
                                    entity.behavior.dwell_times_s.empty()
                                        ? 0.0
                                        : entity.behavior.dwell_times_s[next_it->waypoint_index];
                                if (dwell > 0.0) {
                                    if (remaining_s >= dwell) {
                                        remaining_s -= dwell;
                                    } else {
                                        runtime.dwell_remaining_s = dwell - remaining_s;
                                        remaining_s = 0.0;
                                    }
                                }
                            }
                        }
                    }
                }
            }
            state = path_pose(entity, runtime.path_distance_m);
        } else if (entity.has_path) {
            const double distance = entity.path_speed_mps * std::max(0.0, elapsed_s);
            state = path_pose(entity, distance);
        } else {
            state.entity_id = entity.entity_id;
            state.position_m =
                Vec3{entity.initial_position_m.x + entity.velocity_mps.x * elapsed_s,
                     entity.initial_position_m.y + entity.velocity_mps.y * elapsed_s,
                     entity.initial_position_m.z + entity.velocity_mps.z * elapsed_s};
            state.yaw_rad = entity.yaw_rad;
            state.active = true;
        }
        if (entity.physical) {
            update.physical_entities.push_back(state);
        } else {
            update.virtual_entities.push_back(state);
        }
        current_states[entity_index] = std::move(state);
    }
    return update;
}

auto EntityDynamicsEngine::config() const noexcept -> EntityDynamicsConfig const&
{
    return config_;
}

}  // namespace fogrescue::core
