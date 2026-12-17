#include "fogrescue/core/mission.hpp"

#include <cmath>
#include <fstream>
#include <initializer_list>
#include <limits>
#include <nlohmann/json.hpp>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>

namespace fogrescue::core {
namespace {

using Json = nlohmann::json;

auto error_at(std::string const& path, std::string const& message) -> MissionError
{
    return MissionError(path + ": " + message);
}

auto parse_json(std::string_view text, std::string const& path) -> Json
{
    try {
        return Json::parse(text.begin(), text.end());
    } catch (Json::exception const& error) {
        throw error_at(path, std::string("invalid JSON: ") + error.what());
    }
}

auto require_object(Json const& value, std::string const& path) -> Json const&
{
    if (!value.is_object()) {
        throw error_at(path, "expected object");
    }
    return value;
}

void require_allowed_keys(Json const& value, std::initializer_list<char const*> allowed,
                          std::string const& path)
{
    require_object(value, path);
    for (auto const& item : value.items()) {
        bool ok = false;
        for (char const* key : allowed) {
            if (item.key() == key) {
                ok = true;
                break;
            }
        }
        if (!ok) {
            throw error_at(path, "unknown field '" + item.key() + "'");
        }
    }
}

auto require_field(Json const& object, char const* key, std::string const& path) -> Json const&
{
    require_object(object, path);
    auto const it = object.find(key);
    if (it == object.end()) {
        throw error_at(path, std::string("missing field '") + key + "'");
    }
    return *it;
}

auto require_nonempty_string(Json const& object, char const* key, std::string const& path)
    -> std::string
{
    const Json& value = require_field(object, key, path);
    if (!value.is_string() || value.get<std::string>().empty()) {
        throw error_at(path + "." + key, "expected non-empty string");
    }
    return value.get<std::string>();
}

auto require_uint64(Json const& value, std::string const& path) -> std::uint64_t
{
    if (!value.is_number_integer()) {
        throw error_at(path, "expected integer");
    }
    if (value.is_number_unsigned()) {
        return value.get<std::uint64_t>();
    }
    const auto signed_value = value.get<std::int64_t>();
    if (signed_value < 0) {
        throw error_at(path, "must be non-negative");
    }
    return static_cast<std::uint64_t>(signed_value);
}

auto require_number(Json const& value, std::string const& path) -> double
{
    if (!value.is_number()) {
        throw error_at(path, "expected number");
    }
    const double number = value.get<double>();
    if (!std::isfinite(number)) {
        throw error_at(path, "expected finite number");
    }
    return number;
}

auto parse_point2(Json const& value, std::string const& path) -> std::pair<double, double>
{
    if (!value.is_array() || value.size() != 2U) {
        throw error_at(path, "expected array of 2 finite numbers");
    }
    return {require_number(value[0], path + "[0]"), require_number(value[1], path + "[1]")};
}

auto parse_rule_type(std::string const& text, std::string const& path) -> MissionRuleType
{
    if (text == "enter_zone") {
        return MissionRuleType::kEnterZone;
    }
    if (text == "exit_zone") {
        return MissionRuleType::kExitZone;
    }
    if (text == "stay_in_zone") {
        return MissionRuleType::kStayInZone;
    }
    if (text == "timeout") {
        return MissionRuleType::kTimeout;
    }
    if (text == "collision") {
        return MissionRuleType::kCollision;
    }
    if (text == "cross_line") {
        return MissionRuleType::kCrossLine;
    }
    throw error_at(path, "unsupported mission rule type '" + text + "'");
}

auto type_name(MissionRuleType type) -> char const*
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

auto requires_zone(MissionRuleType type) noexcept -> bool
{
    return type == MissionRuleType::kEnterZone || type == MissionRuleType::kExitZone ||
           type == MissionRuleType::kStayInZone;
}

auto requires_duration(MissionRuleType type) noexcept -> bool
{
    return type == MissionRuleType::kStayInZone || type == MissionRuleType::kTimeout;
}

auto requires_line(MissionRuleType type) noexcept -> bool
{
    return type == MissionRuleType::kCrossLine;
}

auto validate_cross_line_segment(MissionRule const& rule, std::string const& path) -> void
{
    if (!std::isfinite(rule.line_start_x_m) || !std::isfinite(rule.line_start_y_m) ||
        !std::isfinite(rule.line_end_x_m) || !std::isfinite(rule.line_end_y_m)) {
        throw error_at(path, "cross_line endpoints must be finite numbers");
    }
    const double length = std::hypot(rule.line_end_x_m - rule.line_start_x_m,
                                     rule.line_end_y_m - rule.line_start_y_m);
    if (!(length > 0.0) || !std::isfinite(length)) {
        throw error_at(path, "cross_line endpoints must define a non-degenerate segment");
    }
}

auto rule_line_side(MissionRule const& rule, Pose2D const& pose) noexcept -> double
{
    const double sx = rule.line_end_x_m - rule.line_start_x_m;
    const double sy = rule.line_end_y_m - rule.line_start_y_m;
    const double px = pose.x_m - rule.line_start_x_m;
    const double py = pose.y_m - rule.line_start_y_m;
    return sx * py - sy * px;
}

/// True when the pose movement segment P->Q intersects the rule segment A->B
/// (inclusive endpoints; finite arithmetic only).
auto segment_crosses_rule_line(MissionRule const& rule, double prev_x_m, double prev_y_m,
                               Pose2D const& pose) noexcept -> bool
{
    const double rx = pose.x_m - prev_x_m;
    const double ry = pose.y_m - prev_y_m;
    const double sx = rule.line_end_x_m - rule.line_start_x_m;
    const double sy = rule.line_end_y_m - rule.line_start_y_m;
    const double denom = rx * sy - ry * sx;
    if (!std::isfinite(denom) || denom == 0.0) {
        return false;
    }
    const double qpx = rule.line_start_x_m - prev_x_m;
    const double qpy = rule.line_start_y_m - prev_y_m;
    const double t = (qpx * sy - qpy * sx) / denom;  // parameter along P->Q
    const double u = (qpx * ry - qpy * rx) / denom;  // parameter along A->B
    constexpr double kTolerance = 1e-12;
    return std::isfinite(t) && std::isfinite(u) && t >= -kTolerance && t <= 1.0 + kTolerance &&
           u >= -kTolerance && u <= 1.0 + kTolerance;
}

auto inside_zone(MissionZoneGeometry const& zone, Pose2D const& pose) noexcept -> bool
{
    const double dx = pose.x_m - zone.center_x_m;
    const double dy = pose.y_m - zone.center_y_m;
    const double cos_yaw = std::cos(zone.yaw_rad);
    const double sin_yaw = std::sin(zone.yaw_rad);
    const double local_x = cos_yaw * dx + sin_yaw * dy;
    const double local_y = -sin_yaw * dx + cos_yaw * dy;
    return std::fabs(local_x) <= zone.half_x_m && std::fabs(local_y) <= zone.half_y_m;
}

auto compile_zone(SceneDefinition const& scene, std::string const& entity_id,
                  std::string const& path) -> MissionZoneGeometry
{
    EntityDefinition const* entity = scene.find_entity(entity_id);
    if (entity == nullptr) {
        throw error_at(path, "zone entity '" + entity_id + "' not found in scene");
    }
    if (!(entity->extent_x_m > 0.0) || !(entity->extent_y_m > 0.0)) {
        throw error_at(path,
                       "zone entity '" + entity_id + "' must have positive horizontal extents");
    }
    MissionZoneGeometry zone;
    zone.center_x_m = entity->placement.position_m.x;
    zone.center_y_m = entity->placement.position_m.y;
    zone.half_x_m = entity->extent_x_m * 0.5;
    zone.half_y_m = entity->extent_y_m * 0.5;
    zone.yaw_rad = entity->placement.yaw_rad;
    return zone;
}

}  // namespace

auto load_mission_from_json(std::string_view json_text, SceneDefinition const* scene)
    -> MissionDefinition
{
    const std::string root_path = "$";
    const Json root = parse_json(json_text, root_path);
    require_allowed_keys(root, {"schema_version", "id", "status", "rules"}, root_path);

    const std::uint64_t version =
        require_uint64(require_field(root, "schema_version", root_path), "$.schema_version");
    if (version != 1U) {
        throw error_at("$.schema_version", "unsupported schema_version (expected 1)");
    }

    MissionDefinition definition;
    definition.schema_version = 1;
    definition.id = require_nonempty_string(root, "id", root_path);
    definition.status = require_nonempty_string(root, "status", root_path);
    const Json& rules_value = require_field(root, "rules", root_path);
    if (!rules_value.is_array() || rules_value.empty()) {
        throw error_at("$.rules", "expected non-empty array");
    }

    for (std::size_t i = 0; i < rules_value.size(); ++i) {
        const std::string path = "$.rules[" + std::to_string(i) + "]";
        const Json& item = require_object(rules_value[i], path);
        require_allowed_keys(item,
                             {"id", "type", "zone_entity_id", "target_entity_id", "line_start_m",
                              "line_end_m", "duration_ns", "event_label", "repeat", "on_recovery"},
                             path);
        MissionRule rule;
        rule.id = require_nonempty_string(item, "id", path);
        for (auto const& existing : definition.rules) {
            if (existing.id == rule.id) {
                throw error_at(path + ".id", "duplicate rule id '" + rule.id + "'");
            }
        }
        rule.type = parse_rule_type(require_nonempty_string(item, "type", path), path + ".type");
        if (requires_zone(rule.type)) {
            rule.zone_entity_id = require_nonempty_string(item, "zone_entity_id", path);
            if (scene != nullptr) {
                (void)compile_zone(*scene, rule.zone_entity_id, path + ".zone_entity_id");
            }
        } else if (item.contains("zone_entity_id")) {
            throw error_at(path + ".zone_entity_id",
                           "zone_entity_id is only allowed for zone rules");
        }
        if (rule.type == MissionRuleType::kCollision) {
            rule.target_entity_id = require_nonempty_string(item, "target_entity_id", path);
            if (scene != nullptr && scene->find_entity(rule.target_entity_id) == nullptr) {
                throw error_at(path + ".target_entity_id",
                               "target entity '" + rule.target_entity_id + "' not found in scene");
            }
        } else if (item.contains("target_entity_id")) {
            throw error_at(path + ".target_entity_id",
                           "target_entity_id is only allowed for collision rules");
        }
        const auto line_start_it = item.find("line_start_m");
        const auto line_end_it = item.find("line_end_m");
        if (requires_line(rule.type)) {
            if (line_start_it == item.end()) {
                throw error_at(path + ".line_start_m",
                               "missing field 'line_start_m' for cross_line rules");
            }
            if (line_end_it == item.end()) {
                throw error_at(path + ".line_end_m",
                               "missing field 'line_end_m' for cross_line rules");
            }
            const auto line_start = parse_point2(*line_start_it, path + ".line_start_m");
            const auto line_end = parse_point2(*line_end_it, path + ".line_end_m");
            rule.line_start_x_m = line_start.first;
            rule.line_start_y_m = line_start.second;
            rule.line_end_x_m = line_end.first;
            rule.line_end_y_m = line_end.second;
            validate_cross_line_segment(rule, path + ".line_start_m");
        } else if (line_start_it != item.end() || line_end_it != item.end()) {
            throw error_at(path + ".line_start_m",
                           "line_start_m/line_end_m are only allowed for cross_line rules");
        }
        const auto duration_it = item.find("duration_ns");
        if (requires_duration(rule.type)) {
            if (duration_it == item.end()) {
                throw error_at(path + ".duration_ns", "missing field 'duration_ns' for " +
                                                          std::string(type_name(rule.type)));
            }
            const std::uint64_t duration = require_uint64(*duration_it, path + ".duration_ns");
            if (duration == 0U ||
                duration > static_cast<std::uint64_t>(std::numeric_limits<DurationNs>::max())) {
                throw error_at(path + ".duration_ns", "must be a positive int64 nanosecond value");
            }
            rule.duration_ns = static_cast<DurationNs>(duration);
        } else if (duration_it != item.end()) {
            throw error_at(path + ".duration_ns",
                           "duration_ns is only allowed for stay_in_zone/timeout rules");
        }
        const auto label_it = item.find("event_label");
        if (label_it != item.end()) {
            if (!label_it->is_string() || label_it->get<std::string>().empty()) {
                throw error_at(path + ".event_label", "expected non-empty string");
            }
            rule.event_label = label_it->get<std::string>();
        }
        const auto repeat_it = item.find("repeat");
        if (repeat_it != item.end()) {
            if (!repeat_it->is_boolean()) {
                throw error_at(path + ".repeat", "expected boolean");
            }
            rule.repeat = repeat_it->get<bool>();
        }
        const auto recovery_it = item.find("on_recovery");
        if (recovery_it != item.end()) {
            if (!recovery_it->is_string()) {
                throw error_at(path + ".on_recovery", "expected string 'suppress' or 'trigger'");
            }
            const std::string value = recovery_it->get<std::string>();
            if (value == "suppress") {
                rule.recovery_policy = MissionRecoveryPolicy::kSuppress;
            } else if (value == "trigger") {
                rule.recovery_policy = MissionRecoveryPolicy::kTrigger;
            } else {
                throw error_at(path + ".on_recovery", "expected 'suppress' or 'trigger'");
            }
        }
        definition.rules.push_back(std::move(rule));
    }
    return definition;
}

auto load_mission_from_file(std::filesystem::path const& path, SceneDefinition const* scene)
    -> MissionDefinition
{
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        throw MissionError("failed to open mission file: " + path.string());
    }
    std::ostringstream buffer;
    buffer << input.rdbuf();
    if (input.bad()) {
        throw MissionError("failed to read mission file: " + path.string());
    }
    try {
        return load_mission_from_json(buffer.str(), scene);
    } catch (MissionError const& error) {
        throw MissionError(path.string() + ": " + error.what());
    }
}

MissionEngine::MissionEngine(SceneDefinition const& scene, MissionDefinition definition,
                             std::size_t max_retained_events)
    : max_retained_events_(max_retained_events)
{
    if (definition.rules.empty()) {
        throw MissionError("mission engine requires at least one rule");
    }
    for (std::size_t i = 0; i < definition.rules.size(); ++i) {
        const MissionRule& rule = definition.rules[i];
        const std::string path = "$.rules[" + std::to_string(i) + "]";
        if (rule.id.empty()) {
            throw error_at(path + ".id", "rule id must not be empty");
        }
        for (std::size_t j = 0; j < rules_.size(); ++j) {
            if (rules_[j].rule.id == rule.id) {
                throw error_at(path + ".id", "duplicate rule id '" + rule.id + "'");
            }
        }
        CompiledRule compiled;
        compiled.rule = rule;
        if (requires_zone(rule.type)) {
            compiled.zone = compile_zone(scene, rule.zone_entity_id, path + ".zone_entity_id");
        } else if (!rule.zone_entity_id.empty()) {
            throw error_at(path + ".zone_entity_id",
                           "zone_entity_id is only allowed for zone rules");
        }
        if (rule.type == MissionRuleType::kCollision) {
            if (rule.target_entity_id.empty()) {
                throw error_at(path + ".target_entity_id",
                               "collision rule requires a non-empty target_entity_id");
            }
            if (scene.find_entity(rule.target_entity_id) == nullptr) {
                throw error_at(path + ".target_entity_id",
                               "target entity '" + rule.target_entity_id + "' not found in scene");
            }
        } else if (!rule.target_entity_id.empty()) {
            throw error_at(path + ".target_entity_id",
                           "target_entity_id is only allowed for collision rules");
        }
        if (requires_line(rule.type)) {
            validate_cross_line_segment(rule, path + ".line_start_m");
        } else if (rule.line_start_x_m != 0.0 || rule.line_start_y_m != 0.0 ||
                   rule.line_end_x_m != 0.0 || rule.line_end_y_m != 0.0) {
            throw error_at(path + ".line_start_m",
                           "line_start_m/line_end_m are only allowed for cross_line rules");
        }
        if (requires_duration(rule.type)) {
            if (rule.duration_ns <= 0) {
                throw error_at(path + ".duration_ns", "must be a positive duration");
            }
        } else if (rule.duration_ns != 0) {
            throw error_at(path + ".duration_ns",
                           "duration_ns is only allowed for stay_in_zone/timeout rules");
        }
        rules_.push_back(std::move(compiled));
    }
    definition_ = definition;
    reset(0);
}

void MissionEngine::reset(TimeNs start_ns)
{
    start_ns_ = start_ns;
    events_.clear();
    total_events_ = 0;
    dropped_events_ = 0;
    for (auto& rule : rules_) {
        rule.state = RuleState{};
        rule.state.prev_known = true;
        if (rule.rule.type == MissionRuleType::kTimeout) {
            if (rule.rule.duration_ns > 0 &&
                start_ns > std::numeric_limits<TimeNs>::max() - rule.rule.duration_ns) {
                throw std::overflow_error("mission timeout timestamp overflow");
            }
            rule.state.next_timeout_ns = start_ns + rule.rule.duration_ns;
        }
    }
}

auto MissionEngine::update(TimeNs now_ns, Pose2D const& pose,
                           std::vector<EntityCollisionEvent> const& collisions,
                           bool virtual_pose_valid) -> std::vector<MissionEvent>
{
    std::vector<MissionEvent> new_events;
    auto emit = [&](CompiledRule& rule) {
        MissionEvent event;
        event.time_ns = now_ns;
        event.rule_id = rule.rule.id;
        event.type = rule.rule.type;
        event.event_label = rule.rule.event_label;
        event.zone_entity_id = rule.rule.zone_entity_id;
        event.target_entity_id = rule.rule.target_entity_id;
        ++total_events_;
        if (events_.size() < max_retained_events_) {
            events_.push_back(event);
        } else {
            ++dropped_events_;
        }
        new_events.push_back(std::move(event));
        rule.state.completed = true;
    };

    for (auto& rule : rules_) {
        RuleState& state = rule.state;
        switch (rule.rule.type) {
            case MissionRuleType::kEnterZone:
            case MissionRuleType::kExitZone: {
                if (!rule.zone.has_value()) {
                    break;
                }
                if (!virtual_pose_valid) {
                    // Virtual observation unavailable: enter Unknown state so
                    // recovery semantics are explicit/configurable (FRS-61).
                    state.prev_known = false;
                    break;
                }
                const MissionZoneGeometry& zone = *rule.zone;
                const bool inside = inside_zone(zone, pose);
                if (!state.prev_known) {
                    if (rule.rule.recovery_policy == MissionRecoveryPolicy::kTrigger &&
                        rule.rule.type == MissionRuleType::kEnterZone && inside &&
                        (!state.completed || rule.rule.repeat)) {
                        emit(rule);
                    }
                    state.prev_known = true;
                    state.prev_inside = inside;
                    break;
                }
                if (rule.rule.type == MissionRuleType::kEnterZone) {
                    if (!state.prev_inside && inside && (!state.completed || rule.rule.repeat)) {
                        emit(rule);
                    }
                } else if (state.prev_inside && !inside && (!state.completed || rule.rule.repeat)) {
                    emit(rule);
                }
                state.prev_inside = inside;
                break;
            }
            case MissionRuleType::kStayInZone: {
                if (!rule.zone.has_value()) {
                    break;
                }
                if (!virtual_pose_valid) {
                    // Do not count an unobserved localization gap toward
                    // continuous zone-stay duration.
                    state.inside = false;
                    state.inside_since.reset();
                    break;
                }
                const MissionZoneGeometry& zone = *rule.zone;
                const bool inside = inside_zone(zone, pose);
                if (!inside) {
                    state.inside = false;
                    state.inside_since.reset();
                    break;
                }
                if (!state.inside) {
                    state.inside = true;
                    state.inside_since = now_ns;
                }
                const bool elapsed = state.inside_since.has_value() &&
                                     now_ns >= *state.inside_since &&
                                     (static_cast<std::uint64_t>(now_ns) -
                                      static_cast<std::uint64_t>(*state.inside_since)) >=
                                         static_cast<std::uint64_t>(rule.rule.duration_ns);
                if ((!state.completed || rule.rule.repeat) && elapsed) {
                    emit(rule);
                    if (rule.rule.repeat) {
                        state.completed = false;
                        state.inside_since = now_ns;
                    }
                }
                break;
            }
            case MissionRuleType::kTimeout: {
                if (state.completed && !rule.rule.repeat) {
                    break;
                }
                while (now_ns >= state.next_timeout_ns) {
                    emit(rule);
                    if (!rule.rule.repeat) {
                        break;
                    }
                    state.completed = false;
                    if (state.next_timeout_ns >
                        std::numeric_limits<TimeNs>::max() - rule.rule.duration_ns) {
                        break;
                    }
                    state.next_timeout_ns += rule.rule.duration_ns;
                }
                break;
            }
            case MissionRuleType::kCollision: {
                if (state.completed && !rule.rule.repeat) {
                    break;
                }
                bool matched = false;
                for (auto const& collision : collisions) {
                    if (collision.entity_id == rule.rule.target_entity_id) {
                        matched = true;
                        break;
                    }
                }
                if (matched) {
                    emit(rule);
                    if (rule.rule.repeat) {
                        state.completed = false;
                    }
                }
                break;
            }
            case MissionRuleType::kCrossLine: {
                if (!virtual_pose_valid) {
                    // Virtual observation unavailable: mark a gap so recovery
                    // does not fabricate a crossing; suppressed by default.
                    if (state.line_has_pose) {
                        state.prev_known = false;
                    }
                    break;
                }
                const double side = rule_line_side(rule.rule, pose);
                const int sign = side > 0.0 ? 1 : (side < 0.0 ? -1 : 0);
                const bool allowed = !state.completed || rule.rule.repeat;
                bool crossed = false;
                if (!state.prev_known) {
                    // Unknown -> observed after a localization gap: only an
                    // opt-in recovery trigger may report a crossing, and only
                    // when the reconstructed movement segment actually crosses
                    // the rule segment.
                    if (rule.rule.recovery_policy == MissionRecoveryPolicy::kTrigger &&
                        state.line_has_side && state.line_has_pose && sign != 0 &&
                        sign != state.line_side &&
                        segment_crosses_rule_line(rule.rule, state.line_last_x_m,
                                                  state.line_last_y_m, pose)) {
                        crossed = true;
                    }
                    state.prev_known = true;
                } else if (state.line_has_side && state.line_has_pose && sign != 0 &&
                           sign != state.line_side &&
                           segment_crosses_rule_line(rule.rule, state.line_last_x_m,
                                                     state.line_last_y_m, pose)) {
                    crossed = true;
                }
                if (crossed && allowed) {
                    emit(rule);
                    if (rule.rule.repeat) {
                        state.completed = false;
                    }
                }
                if (sign != 0) {
                    state.line_side = sign;
                    state.line_has_side = true;
                }
                state.line_has_pose = true;
                state.line_last_x_m = pose.x_m;
                state.line_last_y_m = pose.y_m;
                break;
            }
        }
    }
    return new_events;
}

auto MissionEngine::events() const noexcept -> std::vector<MissionEvent> const&
{
    return events_;
}

auto MissionEngine::total_events() const noexcept -> std::uint64_t
{
    return total_events_;
}

auto MissionEngine::dropped_events() const noexcept -> std::uint64_t
{
    return dropped_events_;
}

auto MissionEngine::definition() const noexcept -> MissionDefinition const&
{
    return definition_;
}

}  // namespace fogrescue::core
