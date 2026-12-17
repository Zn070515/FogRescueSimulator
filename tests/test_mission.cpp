#include <cmath>
#include <filesystem>
#include <limits>
#include <string>
#include <vector>

#include "check.hpp"
#include "fogrescue/core/mission.hpp"
#include "fogrescue/core/scene.hpp"

using fogrescue::core::EntityCollisionEvent;
using fogrescue::core::load_mission_from_file;
using fogrescue::core::load_mission_from_json;
using fogrescue::core::load_scene_from_file;
using fogrescue::core::MissionDefinition;
using fogrescue::core::MissionEngine;
using fogrescue::core::MissionError;
using fogrescue::core::MissionEvent;
using fogrescue::core::MissionRule;
using fogrescue::core::MissionRuleType;
using fogrescue::core::Pose2D;
using fogrescue::core::SceneDefinition;
using fogrescue::core::TimeNs;

namespace {

template <typename Fn>
bool throws_mission_error(Fn&& fn)
{
    try {
        fn();
        return false;
    } catch (MissionError const&) {
        return true;
    } catch (...) {
        return false;
    }
}

void test_shipped_mission_engine(SceneDefinition const& scene)
{
    const MissionDefinition definition = load_mission_from_file(
        std::string(FOGRE_SOURCE_DIR) + "/config/missions/demo_fog_rescue_experimental.json",
        &scene);
    FOGRE_CHECK(definition.schema_version == 1);
    FOGRE_CHECK(definition.id == "demo_fog_rescue_experimental");
    FOGRE_CHECK(definition.status == "experimental_not_official");
    FOGRE_CHECK(definition.rules.size() == 5);

    MissionEngine engine(scene, definition);
    FOGRE_CHECK(engine.definition().rules.size() == 5);

    const Pose2D outside{0.0, 0.0, 0.0};
    const Pose2D inside{2.0, 1.2, 0.0};
    FOGRE_CHECK(engine.update(0, outside).empty());
    FOGRE_CHECK(engine.events().empty());

    auto emitted = engine.update(100'000'000, inside);
    FOGRE_CHECK(emitted.size() == 1);
    if (emitted.size() == 1) {
        FOGRE_CHECK(emitted[0].rule_id == "enter_fog_zone");
        FOGRE_CHECK(emitted[0].type == MissionRuleType::kEnterZone);
        FOGRE_CHECK(emitted[0].event_label == "entered_fog_zone");
        FOGRE_CHECK(emitted[0].zone_entity_id == "fog_zone_1");
        FOGRE_CHECK(emitted[0].time_ns == 100'000'000);
    }

    FOGRE_CHECK(engine.update(200'000'000, inside).empty());
    emitted = engine.update(600'000'000, inside);  // 500 ms after entering
    FOGRE_CHECK(emitted.size() == 1);
    if (emitted.size() == 1) {
        FOGRE_CHECK(emitted[0].rule_id == "stay_fog_zone_500ms");
        FOGRE_CHECK(emitted[0].type == MissionRuleType::kStayInZone);
    }
    FOGRE_CHECK(engine.update(700'000'000, inside).empty());

    emitted = engine.update(800'000'000, outside);
    FOGRE_CHECK(emitted.size() == 1);
    if (emitted.size() == 1) {
        FOGRE_CHECK(emitted[0].rule_id == "exit_fog_zone");
        FOGRE_CHECK(emitted[0].type == MissionRuleType::kExitZone);
    }

    // Non-repeating rules stay quiet on re-entry.
    FOGRE_CHECK(engine.update(900'000'000, inside).empty());
    FOGRE_CHECK(engine.update(1'500'000'000, inside).empty());
    FOGRE_CHECK(engine.update(1'600'000'000, outside).empty());

    // Timeout fires once after 30 s from reset.
    FOGRE_CHECK(engine.update(29'999'999'999, outside).empty());
    emitted = engine.update(30'000'000'000, outside);
    FOGRE_CHECK(emitted.size() == 1);
    if (emitted.size() == 1) {
        FOGRE_CHECK(emitted[0].rule_id == "session_timeout_30s");
        FOGRE_CHECK(emitted[0].type == MissionRuleType::kTimeout);
    }
    FOGRE_CHECK(engine.update(31'000'000'000, outside).empty());
    FOGRE_CHECK(engine.events().size() == 4);

    // Collision rules consume objective collision events for the matching target only.
    EntityCollisionEvent collision;
    collision.time_ns = 31'500'000'000;
    collision.entity_id = "pedestrian_1";
    collision.layer = fogrescue::core::WorldLayer::kVirtual;
    emitted = engine.update(31'500'000'000, outside, {collision});
    FOGRE_CHECK(emitted.size() == 1);
    if (emitted.size() == 1) {
        FOGRE_CHECK(emitted[0].rule_id == "collision_pedestrian_1");
        FOGRE_CHECK(emitted[0].type == MissionRuleType::kCollision);
        FOGRE_CHECK(emitted[0].event_label == "virtual_pedestrian_contact");
        FOGRE_CHECK(emitted[0].target_entity_id == "pedestrian_1");
        FOGRE_CHECK(emitted[0].zone_entity_id.empty());
        FOGRE_CHECK(emitted[0].time_ns == 31'500'000'000);
    }
    FOGRE_CHECK(engine.events().size() == 5);
    FOGRE_CHECK(engine.update(31'600'000'000, outside, {collision}).empty());
    EntityCollisionEvent other = collision;
    other.entity_id = "barrel_1";
    FOGRE_CHECK(engine.update(31'700'000'000, outside, {other}).empty());

    // Reset clears events and rebases timeout at the new start time.
    engine.reset(5'000'000'000);
    FOGRE_CHECK(engine.events().empty());
    FOGRE_CHECK(engine.update(34'999'999'999, outside).empty());
    emitted = engine.update(35'000'000'000, outside);
    FOGRE_CHECK(emitted.size() == 1);
    if (emitted.size() == 1) {
        FOGRE_CHECK(emitted[0].type == MissionRuleType::kTimeout);
        FOGRE_CHECK(emitted[0].time_ns == 35'000'000'000);
    }
}

void test_repeat_and_rotated_zone()
{
    SceneDefinition scene;
    scene.schema_version = 1;
    scene.id = "rotated_zone_scene";
    scene.status = "test";
    scene.arena_width_m = 4.0;
    scene.arena_height_m = 4.0;
    fogrescue::core::EntityDefinition zone;
    zone.id = "rotated_zone";
    zone.layer = fogrescue::core::WorldLayer::kVirtual;
    zone.kind = fogrescue::core::EntityKind::kFogZone;
    zone.shape = fogrescue::core::EntityShape::kZone;
    zone.placement.position_m = {1.0, 1.0, 0.0};
    zone.placement.yaw_rad = std::acos(-1.0) / 2.0;
    zone.extent_x_m = 2.0;
    zone.extent_y_m = 1.0;
    zone.extent_z_m = 1.0;
    scene.entities.push_back(zone);

    MissionDefinition definition;
    definition.schema_version = 1;
    definition.id = "repeat_rules";
    definition.status = "experimental_not_official";

    MissionRule repeat_enter;
    repeat_enter.id = "repeat_enter";
    repeat_enter.type = MissionRuleType::kEnterZone;
    repeat_enter.zone_entity_id = "rotated_zone";
    repeat_enter.repeat = true;
    definition.rules.push_back(repeat_enter);

    MissionRule repeat_timeout;
    repeat_timeout.id = "repeat_timeout";
    repeat_timeout.type = MissionRuleType::kTimeout;
    repeat_timeout.duration_ns = 1'000'000'000;
    repeat_timeout.repeat = true;
    definition.rules.push_back(repeat_timeout);

    MissionEngine engine(scene, definition);
    engine.reset(0);
    const Pose2D local_inside{1.0, 1.4, 0.0};   // rotated long axis along +y
    const Pose2D local_outside{1.8, 1.0, 0.0};  // along world x, outside short axis
    FOGRE_CHECK(engine.update(100'000'000, local_outside).empty());
    auto events = engine.update(200'000'000, local_inside);
    FOGRE_CHECK(events.size() == 1);
    FOGRE_CHECK(engine.update(300'000'000, local_outside).empty());
    events = engine.update(400'000'000, local_inside);
    FOGRE_CHECK(events.size() == 1);
    if (events.size() == 1) {
        FOGRE_CHECK(events[0].rule_id == "repeat_enter");
    }

    FOGRE_CHECK(engine.update(1'000'000'000, local_outside).size() == 1);
    events = engine.update(2'000'000'000, local_outside);
    FOGRE_CHECK(events.size() == 1);
    if (events.size() == 1) {
        FOGRE_CHECK(events[0].rule_id == "repeat_timeout");
        FOGRE_CHECK(events[0].time_ns == 2'000'000'000);
    }
}

void test_cross_line_rule()
{
    SceneDefinition scene;
    scene.schema_version = 1;
    scene.id = "cross_line_scene";
    scene.status = "test";
    scene.arena_width_m = 4.0;
    scene.arena_height_m = 4.0;

    MissionDefinition definition;
    definition.schema_version = 1;
    definition.id = "cross_line_rules";
    definition.status = "experimental_not_official";
    MissionRule stop_line;
    stop_line.id = "cross_stop_line";
    stop_line.type = MissionRuleType::kCrossLine;
    stop_line.line_start_x_m = 0.0;
    stop_line.line_start_y_m = 1.0;
    stop_line.line_end_x_m = 2.0;
    stop_line.line_end_y_m = 1.0;
    stop_line.event_label = "crossed_stop_line";
    definition.rules.push_back(stop_line);

    // First pose anchors the side; no crossing before movement is observed.
    MissionEngine engine(scene, definition);
    FOGRE_CHECK(engine.update(0, Pose2D{1.0, 0.0, 0.0}).empty());
    auto events = engine.update(100'000'000, Pose2D{1.0, 2.0, 0.0});
    FOGRE_CHECK(events.size() == 1U);
    if (events.size() == 1U) {
        FOGRE_CHECK(events[0].rule_id == "cross_stop_line");
        FOGRE_CHECK(events[0].type == MissionRuleType::kCrossLine);
        FOGRE_CHECK(events[0].event_label == "crossed_stop_line");
        FOGRE_CHECK(events[0].time_ns == 100'000'000);
        FOGRE_CHECK(events[0].zone_entity_id.empty());
        FOGRE_CHECK(events[0].target_entity_id.empty());
    }
    // Non-repeating rule stays quiet on later crossings.
    FOGRE_CHECK(engine.update(200'000'000, Pose2D{1.0, 0.0, 0.0}).empty());
    FOGRE_CHECK(engine.events().size() == 1U);
    // Reset clears the crossing state: the first post-reset pose re-anchors.
    engine.reset(0);
    FOGRE_CHECK(engine.events().empty());
    FOGRE_CHECK(engine.update(300'000'000, Pose2D{1.0, 2.0, 0.0}).empty());
    events = engine.update(400'000'000, Pose2D{1.0, 0.0, 0.0});
    FOGRE_CHECK(events.size() == 1U && events[0].rule_id == "cross_stop_line");

    // Repeat + undirected: reverse crossing emits again.
    definition.rules[0].repeat = true;
    MissionEngine repeat_engine(scene, definition);
    FOGRE_CHECK(repeat_engine.update(0, Pose2D{1.0, 2.0, 0.0}).empty());
    events = repeat_engine.update(100'000'000, Pose2D{1.0, 0.0, 0.0});
    FOGRE_CHECK(events.size() == 1U && events[0].type == MissionRuleType::kCrossLine);
    events = repeat_engine.update(200'000'000, Pose2D{1.0, 2.0, 0.0});
    FOGRE_CHECK(events.size() == 1U && events[0].rule_id == "cross_stop_line");

    // Crossing the infinite line outside the segment extent does not emit.
    MissionEngine outside_engine(scene, definition);
    FOGRE_CHECK(outside_engine.update(0, Pose2D{-1.0, 0.0, 0.0}).empty());
    FOGRE_CHECK(outside_engine.update(100'000'000, Pose2D{-1.0, 2.0, 0.0}).empty());
    FOGRE_CHECK(outside_engine.update(200'000'000, Pose2D{-1.0, 0.0, 0.0}).empty());
    FOGRE_CHECK(outside_engine.update(300'000'000, Pose2D{3.0, 0.0, 0.0}).empty());
    FOGRE_CHECK(outside_engine.update(400'000'000, Pose2D{3.0, 2.0, 0.0}).empty());
    FOGRE_CHECK(outside_engine.events().empty());

    // Endpoint crossing counts (inclusive segment bounds).
    MissionEngine endpoint_engine(scene, definition);
    FOGRE_CHECK(endpoint_engine.update(0, Pose2D{0.0, 0.0, 0.0}).empty());
    events = endpoint_engine.update(100'000'000, Pose2D{0.0, 2.0, 0.0});
    FOGRE_CHECK(events.size() == 1U && events[0].rule_id == "cross_stop_line");

    // A pose lying exactly on the line keeps the previous side until a later
    // pose is clearly on the opposite side.
    MissionEngine online_engine(scene, definition);
    FOGRE_CHECK(online_engine.update(0, Pose2D{1.0, 0.0, 0.0}).empty());
    FOGRE_CHECK(online_engine.update(100'000'000, Pose2D{1.0, 1.0, 0.0}).empty());
    events = online_engine.update(200'000'000, Pose2D{1.0, 2.0, 0.0});
    FOGRE_CHECK(events.size() == 1U && events[0].rule_id == "cross_stop_line");

    // Invalid localization gap: recovery is suppressed by default (no
    // fabricated crossing), and the side is re-anchored on recovery.
    MissionEngine suppress_engine(scene, definition);
    FOGRE_CHECK(suppress_engine.update(0, Pose2D{1.0, 0.0, 0.0}).empty());
    FOGRE_CHECK(suppress_engine.update(100'000'000, Pose2D{1.0, 2.0, 0.0}, {}, false).empty());
    FOGRE_CHECK(suppress_engine.update(200'000'000, Pose2D{1.0, 2.0, 0.0}).empty());
    events = suppress_engine.update(300'000'000, Pose2D{1.0, 0.0, 0.0});
    FOGRE_CHECK(events.size() == 1U && events[0].rule_id == "cross_stop_line");

    // Opt-in recovery trigger reports a crossing only when the reconstructed
    // segment between the last valid pose and the recovered pose crosses the
    // rule segment.
    definition.rules[0].recovery_policy = fogrescue::core::MissionRecoveryPolicy::kTrigger;
    MissionEngine trigger_engine(scene, definition);
    FOGRE_CHECK(trigger_engine.update(0, Pose2D{1.0, 0.0, 0.0}).empty());
    FOGRE_CHECK(trigger_engine.update(100'000'000, Pose2D{1.0, 2.0, 0.0}, {}, false).empty());
    events = trigger_engine.update(200'000'000, Pose2D{1.0, 2.0, 0.0});
    FOGRE_CHECK(events.size() == 1U && events[0].time_ns == 200'000'000);
    MissionEngine trigger_miss_engine(scene, definition);
    FOGRE_CHECK(trigger_miss_engine.update(0, Pose2D{-1.0, 0.0, 0.0}).empty());
    FOGRE_CHECK(trigger_miss_engine.update(100'000'000, Pose2D{-1.0, 2.0, 0.0}, {}, false).empty());
    FOGRE_CHECK(trigger_miss_engine.update(200'000'000, Pose2D{-1.0, 2.0, 0.0}).empty());

    // JSON schema: line endpoints are required for cross_line and rejected for
    // other rule types.
    const MissionDefinition parsed = load_mission_from_json(R"json({
      "schema_version": 1,
      "id": "cross_line_json",
      "status": "experimental_not_official",
      "rules": [
        {"id": "line", "type": "cross_line", "line_start_m": [0.5, 1.0],
         "line_end_m": [2.5, 1.0], "event_label": "crossed", "repeat": true}
      ]
    })json");
    FOGRE_CHECK(parsed.rules.size() == 1U);
    if (parsed.rules.size() == 1U) {
        FOGRE_CHECK(parsed.rules[0].type == MissionRuleType::kCrossLine);
        FOGRE_CHECK_NEAR(parsed.rules[0].line_start_x_m, 0.5, 1e-12);
        FOGRE_CHECK_NEAR(parsed.rules[0].line_start_y_m, 1.0, 1e-12);
        FOGRE_CHECK_NEAR(parsed.rules[0].line_end_x_m, 2.5, 1e-12);
        FOGRE_CHECK_NEAR(parsed.rules[0].line_end_y_m, 1.0, 1e-12);
        FOGRE_CHECK(parsed.rules[0].repeat);
    }
    FOGRE_CHECK(throws_mission_error([] {
        (void)load_mission_from_json(R"json({"schema_version":1,"id":"m","status":"s",
            "rules":[{"id":"r","type":"cross_line","line_start_m":[0,0]}]})json");
    }));
    FOGRE_CHECK(throws_mission_error([] {
        (void)load_mission_from_json(R"json({"schema_version":1,"id":"m","status":"s",
            "rules":[{"id":"r","type":"cross_line","line_start_m":[0,0],"line_end_m":[0,0]}]})json");
    }));
    FOGRE_CHECK(throws_mission_error([] {
        (void)load_mission_from_json(R"json({"schema_version":1,"id":"m","status":"s",
            "rules":[{"id":"r","type":"cross_line","line_start_m":[0,0,0],"line_end_m":[1,0]}]})json");
    }));
    FOGRE_CHECK(throws_mission_error([] {
        (void)load_mission_from_json(R"json({"schema_version":1,"id":"m","status":"s",
            "rules":[{"id":"r","type":"cross_line","line_start_m":["x",0],"line_end_m":[1,0]}]})json");
    }));
    FOGRE_CHECK(throws_mission_error([] {
        (void)load_mission_from_json(R"json({"schema_version":1,"id":"m","status":"s",
            "rules":[{"id":"r","type":"timeout","duration_ns":1,"line_start_m":[0,0],
                      "line_end_m":[1,0]}]})json");
    }));
    FOGRE_CHECK(throws_mission_error([] {
        (void)load_mission_from_json(R"json({"schema_version":1,"id":"m","status":"s",
            "rules":[{"id":"r","type":"cross_line","line_start_m":[0,0],"line_end_m":[1,0],
                      "duration_ns":1}]})json");
    }));

    // Direct struct construction is validated by MissionEngine as well.
    MissionDefinition degenerate;
    degenerate.id = "degenerate";
    degenerate.status = "test";
    MissionRule bad_line = stop_line;
    bad_line.line_end_x_m = bad_line.line_start_x_m;
    bad_line.line_end_y_m = bad_line.line_start_y_m;
    degenerate.rules.push_back(bad_line);
    bool engine_threw = false;
    try {
        MissionEngine rejected(scene, degenerate);
        (void)rejected;
    } catch (MissionError const&) {
        engine_threw = true;
    }
    FOGRE_CHECK(engine_threw);

    MissionDefinition stray_line;
    stray_line.id = "stray_line";
    stray_line.status = "test";
    MissionRule stray = stop_line;
    stray.type = MissionRuleType::kTimeout;
    stray.duration_ns = 1'000'000'000;
    stray_line.rules.push_back(stray);
    engine_threw = false;
    try {
        MissionEngine rejected(scene, stray_line);
        (void)rejected;
    } catch (MissionError const&) {
        engine_threw = true;
    }
    FOGRE_CHECK(engine_threw);
}

void test_validation(SceneDefinition const& scene)
{
    const std::string valid = R"json({
      "schema_version": 1,
      "id": "m",
      "status": "experimental_not_official",
      "rules": [
        {"id": "e", "type": "enter_zone", "zone_entity_id": "fog_zone_1",
         "event_label": "entered"}
      ]
    })json";
    const MissionDefinition parsed = load_mission_from_json(valid, &scene);
    FOGRE_CHECK(parsed.rules.size() == 1);
    FOGRE_CHECK(load_mission_from_json(valid).rules.size() == 1);

    FOGRE_CHECK(throws_mission_error([] { (void)load_mission_from_json("{"); }));
    FOGRE_CHECK(throws_mission_error([] {
        (void)load_mission_from_json(R"json({"schema_version":2,"id":"m","status":"s",
            "rules":[{"id":"r","type":"timeout","duration_ns":1}]})json");
    }));
    FOGRE_CHECK(throws_mission_error([] {
        (void)load_mission_from_json(R"json({"schema_version":1,"id":"m","status":"s",
            "rules":[]})json");
    }));
    FOGRE_CHECK(throws_mission_error([] {
        (void)load_mission_from_json(R"json({"schema_version":1,"id":"m","status":"s",
            "rules":[{"id":"r","type":"unknown","zone_entity_id":"x"}]})json");
    }));
    FOGRE_CHECK(throws_mission_error([&] {
        (void)load_mission_from_json(
            R"json({"schema_version":1,"id":"m","status":"s",
            "rules":[{"id":"r","type":"enter_zone","zone_entity_id":"missing"}]})json",
            &scene);
    }));
    FOGRE_CHECK(throws_mission_error([] {
        (void)load_mission_from_json(R"json({"schema_version":1,"id":"m","status":"s",
            "rules":[{"id":"r","type":"enter_zone"},{"id":"r","type":"exit_zone",
            "zone_entity_id":"x"}]})json");
    }));
    FOGRE_CHECK(throws_mission_error([] {
        (void)load_mission_from_json(R"json({"schema_version":1,"id":"m","status":"s",
            "rules":[{"id":"r","type":"stay_in_zone","zone_entity_id":"x"}]})json");
    }));
    FOGRE_CHECK(throws_mission_error([] {
        (void)load_mission_from_json(R"json({"schema_version":1,"id":"m","status":"s",
            "rules":[{"id":"r","type":"stay_in_zone","zone_entity_id":"x",
            "duration_ns":0}]})json");
    }));
    FOGRE_CHECK(throws_mission_error([] {
        (void)load_mission_from_json(R"json({"schema_version":1,"id":"m","status":"s",
            "rules":[{"id":"r","type":"timeout","duration_ns":1,"zone_entity_id":"x"}]})json");
    }));
    FOGRE_CHECK(throws_mission_error([] {
        (void)load_mission_from_json(R"json({"schema_version":1,"id":"m","status":"s",
            "rules":[{"id":"r","type":"enter_zone","zone_entity_id":"x","duration_ns":1}]})json");
    }));
    FOGRE_CHECK(throws_mission_error([] {
        (void)load_mission_from_json(R"json({"schema_version":1,"id":"m","status":"s",
            "rules":[{"id":"r","type":"timeout","duration_ns":1,"extra":true}]})json");
    }));
    FOGRE_CHECK(throws_mission_error([] {
        (void)load_mission_from_json(R"json({"schema_version":1,"id":"m","status":"s",
            "rules":[{"id":"r","type":"timeout","duration_ns":1,"repeat":"yes"}]})json");
    }));
    FOGRE_CHECK(throws_mission_error(
        [] { (void)load_mission_from_file("nonexistent_mission_file.json"); }));

    const std::string valid_collision = R"json({
      "schema_version": 1,
      "id": "collision_mission",
      "status": "experimental_not_official",
      "rules": [
        {"id": "hit_ped", "type": "collision", "target_entity_id": "pedestrian_1",
         "event_label": "pedestrian_contact"}
      ]
    })json";
    const MissionDefinition parsed_collision = load_mission_from_json(valid_collision, &scene);
    FOGRE_CHECK(parsed_collision.rules.size() == 1);
    if (parsed_collision.rules.size() == 1) {
        FOGRE_CHECK(parsed_collision.rules[0].type == MissionRuleType::kCollision);
        FOGRE_CHECK(parsed_collision.rules[0].target_entity_id == "pedestrian_1");
    }
    FOGRE_CHECK(throws_mission_error([&] {
        (void)load_mission_from_json(
            R"json({"schema_version":1,"id":"m","status":"s",
            "rules":[{"id":"r","type":"collision"}]})json",
            &scene);
    }));
    FOGRE_CHECK(throws_mission_error([&] {
        (void)load_mission_from_json(
            R"json({"schema_version":1,"id":"m","status":"s",
            "rules":[{"id":"r","type":"collision","target_entity_id":"missing_entity"}]})json",
            &scene);
    }));
    FOGRE_CHECK(throws_mission_error([&] {
        (void)load_mission_from_json(
            R"json({"schema_version":1,"id":"m","status":"s",
            "rules":[{"id":"r","type":"collision","target_entity_id":"pedestrian_1",
            "duration_ns":1}]})json",
            &scene);
    }));
    FOGRE_CHECK(throws_mission_error([&] {
        (void)load_mission_from_json(
            R"json({"schema_version":1,"id":"m","status":"s",
            "rules":[{"id":"r","type":"timeout","duration_ns":1,
            "target_entity_id":"pedestrian_1"}]})json",
            &scene);
    }));
    MissionDefinition bad_collision;
    bad_collision.id = "bad_collision";
    bad_collision.status = "experimental_not_official";
    MissionRule collision_rule;
    collision_rule.id = "r";
    collision_rule.type = MissionRuleType::kCollision;
    collision_rule.target_entity_id = "missing_entity";
    bad_collision.rules.push_back(collision_rule);
    bool collision_engine_threw = false;
    try {
        MissionEngine rejected(scene, bad_collision);
        (void)rejected;
    } catch (MissionError const&) {
        collision_engine_threw = true;
    }
    FOGRE_CHECK(collision_engine_threw);

    MissionDefinition empty;
    empty.id = "empty";
    empty.status = "test";
    bool engine_threw = false;
    try {
        MissionEngine engine(scene, empty);
    } catch (MissionError const&) {
        engine_threw = true;
    }
    FOGRE_CHECK(engine_threw);

    MissionDefinition duplicate = parsed;
    MissionRule second;
    second.id = "e";
    second.type = MissionRuleType::kTimeout;
    second.duration_ns = 1'000'000'000;
    duplicate.rules.push_back(second);
    engine_threw = false;
    try {
        MissionEngine engine(scene, duplicate);
    } catch (MissionError const&) {
        engine_threw = true;
    }
    FOGRE_CHECK(engine_threw);

    MissionDefinition bad_zone;
    bad_zone.id = "bad_zone";
    bad_zone.status = "test";
    MissionRule rule;
    rule.id = "r";
    rule.type = MissionRuleType::kEnterZone;
    rule.zone_entity_id = "missing_zone";
    bad_zone.rules.push_back(rule);
    engine_threw = false;
    try {
        MissionEngine engine(scene, bad_zone);
    } catch (MissionError const&) {
        engine_threw = true;
    }
    FOGRE_CHECK(engine_threw);

    // Timeout timestamp overflow is rejected instead of invoking signed overflow UB.
    MissionDefinition overflow_definition;
    overflow_definition.id = "overflow";
    overflow_definition.status = "test";
    MissionRule timeout;
    timeout.id = "max_timeout";
    timeout.type = MissionRuleType::kTimeout;
    timeout.duration_ns = std::numeric_limits<fogrescue::core::DurationNs>::max();
    overflow_definition.rules.push_back(timeout);
    MissionEngine overflow_engine(scene, overflow_definition);
    bool overflow_threw = false;
    try {
        overflow_engine.reset(1);
    } catch (std::overflow_error const&) {
        overflow_threw = true;
    }
    FOGRE_CHECK(overflow_threw);

    // Retained event history is bounded while total/dropped counters stay accurate.
    MissionDefinition bounded_definition;
    bounded_definition.id = "bounded";
    bounded_definition.status = "test";
    MissionRule repeating_timeout;
    repeating_timeout.id = "repeat_timeout";
    repeating_timeout.type = MissionRuleType::kTimeout;
    repeating_timeout.duration_ns = 1'000'000'000;
    repeating_timeout.repeat = true;
    bounded_definition.rules.push_back(repeating_timeout);
    MissionEngine bounded_engine(scene, bounded_definition, 1);
    bounded_engine.reset(0);
    FOGRE_CHECK(bounded_engine.update(1'000'000'000, Pose2D{}).size() == 1);
    FOGRE_CHECK(bounded_engine.update(2'000'000'000, Pose2D{}).size() == 1);
    FOGRE_CHECK(bounded_engine.events().size() == 1);
    FOGRE_CHECK(bounded_engine.total_events() == 2);
    FOGRE_CHECK(bounded_engine.dropped_events() == 1);
    bounded_engine.reset(0);
    FOGRE_CHECK(bounded_engine.events().empty());
    FOGRE_CHECK(bounded_engine.total_events() == 0);
    FOGRE_CHECK(bounded_engine.dropped_events() == 0);
}

void test_invalid_virtual_pose_rules()
{
    // FRS-47: when virtual localization is invalid, zone rules freeze/reset
    // continuity and stay timers, while timeout and collision rules still run.
    SceneDefinition scene;
    scene.schema_version = 1;
    scene.id = "mission_validity_scene";
    scene.status = "experimental";
    scene.arena_width_m = 4.0;
    scene.arena_height_m = 4.0;
    fogrescue::core::EntityDefinition zone;
    zone.id = "zone";
    zone.layer = fogrescue::core::WorldLayer::kVirtual;
    zone.kind = fogrescue::core::EntityKind::kFogZone;
    zone.shape = fogrescue::core::EntityShape::kZone;
    zone.placement.position_m = {2.0, 2.0, 0.0};
    zone.extent_x_m = 2.0;
    zone.extent_y_m = 2.0;
    scene.entities.push_back(zone);
    fogrescue::core::EntityDefinition ped;
    ped.id = "pedestrian";
    ped.layer = fogrescue::core::WorldLayer::kPhysical;
    ped.kind = fogrescue::core::EntityKind::kRealObstacle;
    ped.shape = fogrescue::core::EntityShape::kBox;
    ped.placement.position_m = {1.0, 1.0, 0.0};
    ped.extent_x_m = 0.2;
    ped.extent_y_m = 0.2;
    scene.entities.push_back(ped);

    MissionDefinition definition;
    definition.schema_version = 1;
    definition.id = "validity_rules";
    definition.status = "experimental_not_official";
    MissionRule enter;
    enter.id = "enter";
    enter.type = MissionRuleType::kEnterZone;
    enter.zone_entity_id = "zone";
    definition.rules.push_back(enter);
    MissionRule stay;
    stay.id = "stay";
    stay.type = MissionRuleType::kStayInZone;
    stay.zone_entity_id = "zone";
    stay.duration_ns = 500'000'000;
    definition.rules.push_back(stay);
    MissionRule collision;
    collision.id = "hit";
    collision.type = MissionRuleType::kCollision;
    collision.target_entity_id = "pedestrian";
    definition.rules.push_back(collision);
    MissionRule timeout;
    timeout.id = "timeout";
    timeout.type = MissionRuleType::kTimeout;
    timeout.duration_ns = 1'000'000'000;
    definition.rules.push_back(timeout);

    MissionEngine engine(scene, definition);
    engine.reset(0);
    const Pose2D inside{2.0, 2.0, 0.0};
    const Pose2D outside{0.0, 0.0, 0.0};
    auto events = engine.update(100'000'000, inside, {}, true);
    FOGRE_CHECK(events.size() == 1 && events[0].rule_id == "enter");
    FOGRE_CHECK(engine.update(200'000'000, inside, {}, false).empty());
    FOGRE_CHECK(engine.update(800'000'000, inside, {}, false).empty());
    EntityCollisionEvent physical_hit;
    physical_hit.time_ns = 900'000'000;
    physical_hit.entity_id = "pedestrian";
    physical_hit.layer = fogrescue::core::WorldLayer::kPhysical;
    events = engine.update(900'000'000, inside, {physical_hit}, false);
    FOGRE_CHECK(events.size() == 1 && events[0].rule_id == "hit");
    // Timeout fires during the invalid-localization gap.
    events = engine.update(1'000'000'000, inside, {}, false);
    FOGRE_CHECK(events.size() == 1 && events[0].rule_id == "timeout");
    // Stay duration restarts after recovery and does not count the invalid gap.
    FOGRE_CHECK(engine.update(1'100'000'000, inside, {}, true).empty());
    FOGRE_CHECK(engine.update(1'500'000'000, inside, {}, true).empty());
    events = engine.update(1'600'000'000, inside, {}, true);
    FOGRE_CHECK(events.size() == 1 && events[0].rule_id == "stay");

    // Zone continuity is broken by invalid observation: no fabricated exit event
    // after an unobserved departure.
    MissionDefinition exit_definition;
    exit_definition.schema_version = 1;
    exit_definition.id = "exit_validity";
    exit_definition.status = "experimental_not_official";
    MissionRule exit;
    exit.id = "exit";
    exit.type = MissionRuleType::kExitZone;
    exit.zone_entity_id = "zone";
    exit_definition.rules.push_back(exit);
    MissionEngine exit_engine(scene, exit_definition);
    exit_engine.reset(0);
    FOGRE_CHECK(exit_engine.update(100'000'000, inside, {}, true).empty());
    FOGRE_CHECK(exit_engine.update(200'000'000, outside, {}, false).empty());
    FOGRE_CHECK(exit_engine.update(300'000'000, outside, {}, true).empty());

    // FRS-61: recovery from Unknown defaults to suppress for repeat enter rules,
    // but is configurable to trigger when experiments opt in.
    MissionDefinition recovery_definition;
    recovery_definition.schema_version = 1;
    recovery_definition.id = "recovery_semantics";
    recovery_definition.status = "experimental_not_official";
    MissionRule repeat_enter;
    repeat_enter.id = "repeat_enter";
    repeat_enter.type = MissionRuleType::kEnterZone;
    repeat_enter.zone_entity_id = "zone";
    repeat_enter.repeat = true;
    recovery_definition.rules.push_back(repeat_enter);
    MissionEngine suppress_engine(scene, recovery_definition);
    suppress_engine.reset(0);
    FOGRE_CHECK(suppress_engine.update(100'000'000, outside, {}, true).empty());
    FOGRE_CHECK(suppress_engine.update(200'000'000, inside, {}, true).size() == 1U);
    FOGRE_CHECK(suppress_engine.update(300'000'000, inside, {}, false).empty());
    FOGRE_CHECK(suppress_engine.update(400'000'000, inside, {}, true).empty());

    recovery_definition.rules.front().recovery_policy =
        fogrescue::core::MissionRecoveryPolicy::kTrigger;
    MissionEngine trigger_engine(scene, recovery_definition);
    trigger_engine.reset(0);
    FOGRE_CHECK(trigger_engine.update(100'000'000, outside, {}, true).empty());
    FOGRE_CHECK(trigger_engine.update(200'000'000, inside, {}, true).size() == 1U);
    FOGRE_CHECK(trigger_engine.update(300'000'000, inside, {}, false).empty());
    FOGRE_CHECK(trigger_engine.update(400'000'000, inside, {}, true).size() == 1U);

    const MissionDefinition parsed_trigger = load_mission_from_json(
        R"json({"schema_version":1,"id":"m","status":"experimental",
            "rules":[{"id":"e","type":"enter_zone","zone_entity_id":"zone",
                      "repeat":true,"on_recovery":"trigger"}]})json",
        &scene);
    FOGRE_CHECK(parsed_trigger.rules.size() == 1U);
    if (parsed_trigger.rules.size() == 1U) {
        FOGRE_CHECK(parsed_trigger.rules[0].recovery_policy ==
                    fogrescue::core::MissionRecoveryPolicy::kTrigger);
    }
    FOGRE_CHECK(throws_mission_error([] {
        (void)load_mission_from_json(
            R"json({"schema_version":1,"id":"m","status":"experimental",
                "rules":[{"id":"e","type":"enter_zone","zone_entity_id":"zone",
                          "on_recovery":"always"}]})json");
    }));
}

}  // namespace

int main()
{
    const SceneDefinition scene =
        load_scene_from_file(std::string(FOGRE_SOURCE_DIR) + "/config/scenes/demo_fog_rescue.json");
    test_shipped_mission_engine(scene);
    test_repeat_and_rotated_zone();
    test_cross_line_rule();
    test_validation(scene);
    test_invalid_virtual_pose_rules();
    return fogrescue::test::summary("test_mission");
}
