// Experimental vehicle/entity collision events: physical vs virtual task
// interaction semantics, edge triggering, runtime transaction integration and
// collision mission rule recording.
#include <cmath>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

#include "check.hpp"
#include "fogrescue/core/collision.hpp"
#include "fogrescue/core/entity_dynamics.hpp"
#include "fogrescue/core/mission.hpp"
#include "fogrescue/core/runtime.hpp"
#include "fogrescue/core/workbench.hpp"

using fogrescue::core::CollisionConfig;
using fogrescue::core::CollisionDetector;
using fogrescue::core::EntityCollisionEvent;
using fogrescue::core::EntityDefinition;
using fogrescue::core::EntityDynamicsConfig;
using fogrescue::core::EntityKind;
using fogrescue::core::EntityMotionSpec;
using fogrescue::core::EntityRuntimeState;
using fogrescue::core::EntityShape;
using fogrescue::core::InteractionKind;
using fogrescue::core::MissionDefinition;
using fogrescue::core::MissionRule;
using fogrescue::core::MissionRuleType;
using fogrescue::core::Pose2D;
using fogrescue::core::RuntimeConfig;
using fogrescue::core::SceneDefinition;
using fogrescue::core::SimulationRuntime;
using fogrescue::core::Vec3;
using fogrescue::core::WorkbenchConfig;
using fogrescue::core::WorkbenchController;
using fogrescue::core::WorldLayer;
using fogrescue::core::WorldSnapshot;

namespace {

EntityDefinition make_entity(std::string id, WorldLayer layer, EntityKind kind, Vec3 position,
                             Vec3 extent, bool collidable, bool virtual_collidable)
{
    EntityDefinition entity;
    entity.id = std::move(id);
    entity.layer = layer;
    entity.kind = kind;
    entity.shape = EntityShape::kBox;
    entity.placement.position_m = position;
    entity.extent_x_m = extent.x;
    entity.extent_y_m = extent.y;
    entity.extent_z_m = extent.z;
    entity.collidable = collidable;
    entity.virtual_collidable = virtual_collidable;
    return entity;
}

auto make_scene(Vec3 barrel_position, Vec3 pedestrian_position) -> std::shared_ptr<SceneDefinition>
{
    auto scene = std::make_shared<SceneDefinition>();
    scene->schema_version = 1;
    scene->id = "collision_test";
    scene->status = "experimental";
    scene->arena_width_m = 4.0;
    scene->arena_height_m = 2.4;
    scene->entities.push_back(make_entity("barrel_1", WorldLayer::kPhysical,
                                          EntityKind::kRealObstacle, barrel_position,
                                          Vec3{0.4, 0.4, 0.5}, true, false));
    scene->entities.push_back(make_entity("pedestrian_1", WorldLayer::kVirtual,
                                          EntityKind::kVirtualEntity, pedestrian_position,
                                          Vec3{0.2, 0.2, 0.6}, false, true));
    scene->entities.push_back(make_entity("road_1", WorldLayer::kVirtual, EntityKind::kRoad,
                                          Vec3{0.0, 0.0, 0.0}, Vec3{0.2, 0.2, 0.01}, false, false));
    return scene;
}

class NoopAlgorithm : public fogrescue::core::IAlgorithm
{
   public:
    auto on_init() -> fogrescue::core::AlgorithmStatus override
    {
        return fogrescue::core::AlgorithmStatus::kOk;
    }
    auto on_step(fogrescue::core::ObservationBundle const&, fogrescue::core::TimeNs)
        -> fogrescue::core::AlgorithmResult override
    {
        return {};
    }
    auto on_reset() -> void override {}
    auto on_shutdown() -> void override {}
};

}  // namespace

int main()
{
    // Direct detector: edge-triggered physical and virtual task interactions.
    {
        auto scene = make_scene(Vec3{1.0, 0.0, 0.0}, Vec3{0.0, 1.0, 0.0});
        CollisionConfig config;
        config.enabled = true;
        config.vehicle_radius_m = 0.15;  // thresholds: barrel 0.35, pedestrian 0.25
        CollisionDetector detector(*scene, config);
        const std::vector<EntityRuntimeState> no_states;

        auto events = detector.update(0, Pose2D{0.5, 0.0, 0.0}, no_states, no_states);
        FOGRE_CHECK(events.empty());
        events = detector.update(10'000'000, Pose2D{0.8, 0.0, 0.0}, no_states, no_states);
        FOGRE_CHECK(events.size() == 1U);
        if (events.size() == 1U) {
            FOGRE_CHECK(events[0].entity_id == "barrel_1");
            FOGRE_CHECK(events[0].layer == WorldLayer::kPhysical);
            FOGRE_CHECK(events[0].kind == EntityKind::kRealObstacle);
            FOGRE_CHECK(events[0].interaction == InteractionKind::kPhysical);
            FOGRE_CHECK_NEAR(events[0].penetration_m, 0.15, 1e-9);
            FOGRE_CHECK(events[0].time_ns == 10'000'000);
            FOGRE_CHECK_NEAR(events[0].vehicle_position_m.x, 0.8, 1e-12);
            FOGRE_CHECK_NEAR(events[0].entity_position_m.x, 1.0, 1e-12);
        }
        // Still overlapping: no repeat event.
        FOGRE_CHECK(
            detector.update(20'000'000, Pose2D{0.85, 0.0, 0.0}, no_states, no_states).empty());
        // Leave then re-enter: new edge-triggered event.
        FOGRE_CHECK(
            detector.update(30'000'000, Pose2D{0.0, 0.0, 0.0}, no_states, no_states).empty());
        events = detector.update(40'000'000, Pose2D{0.8, 0.0, 0.0}, no_states, no_states);
        FOGRE_CHECK(events.size() == 1U);

        // Virtual pedestrian task interaction is reported separately and never
        // classified as a physical obstacle.
        events = detector.update(50'000'000, Pose2D{0.0, 0.85, 0.0}, no_states, no_states);
        FOGRE_CHECK(events.size() == 1U);
        if (events.size() == 1U) {
            FOGRE_CHECK(events[0].entity_id == "pedestrian_1");
            FOGRE_CHECK(events[0].layer == WorldLayer::kVirtual);
            FOGRE_CHECK(events[0].kind == EntityKind::kVirtualEntity);
            FOGRE_CHECK(events[0].interaction == InteractionKind::kVirtualTask);
            FOGRE_CHECK_NEAR(events[0].penetration_m, 0.10, 1e-9);
        }
        // Non-collidable virtual road at origin never produces events.
        FOGRE_CHECK(
            detector.update(60'000'000, Pose2D{0.0, 0.0, 0.0}, no_states, no_states).empty());

        // Inactive runtime entity state is ignored; re-activation can re-trigger.
        std::vector<EntityRuntimeState> inactive_barrel{
            EntityRuntimeState{"barrel_1", Vec3{0.8, 0.0, 0.0}, 0.0, false}};
        detector.reset();
        FOGRE_CHECK(
            detector.update(70'000'000, Pose2D{0.9, 0.0, 0.0}, inactive_barrel, no_states).empty());
        std::vector<EntityRuntimeState> active_barrel{
            EntityRuntimeState{"barrel_1", Vec3{0.9, 0.0, 0.0}, 0.0, true}};
        events = detector.update(80'000'000, Pose2D{0.9, 0.0, 0.0}, active_barrel, no_states);
        FOGRE_CHECK(events.size() == 1U);

        // Snapshot-based update overload uses snapshot time and entity states.
        auto snapshot = std::make_shared<fogrescue::core::WorldState>();
        snapshot->simulation_time_ns = 90'000'000;
        snapshot->physical.vehicle_pose = Pose2D{0.9, 0.0, 0.0};
        snapshot->physical.entity_states = active_barrel;
        detector.reset();
        events = detector.update(90'000'000, snapshot);
        FOGRE_CHECK(events.size() == 1U);
        if (events.size() == 1U) {
            FOGRE_CHECK(events[0].time_ns == 90'000'000);
        }

        // Disabled detector never emits events.
        CollisionConfig disabled = config;
        disabled.enabled = false;
        CollisionDetector off(*scene, disabled);
        FOGRE_CHECK(off.update(0, Pose2D{1.0, 0.0, 0.0}, no_states, no_states).empty());

        // Invalid collision envelope is rejected.
        CollisionConfig bad = config;
        bad.vehicle_radius_m = 0.0;
        bool threw = false;
        try {
            CollisionDetector rejected(*scene, bad);
            (void)rejected;
        } catch (std::invalid_argument const&) {
            threw = true;
        }
        FOGRE_CHECK(threw);
        bad.vehicle_radius_m = std::numeric_limits<double>::infinity();
        threw = false;
        try {
            CollisionDetector rejected(*scene, bad);
            (void)rejected;
        } catch (std::invalid_argument const&) {
            threw = true;
        }
        FOGRE_CHECK(threw);
    }

    // Runtime integration: moving physical barrel enters the vehicle envelope;
    // virtual pedestrian overlaps immediately; collision mission rules record
    // events without modifying authoritative vehicle pose.
    {
        auto scene = make_scene(Vec3{2.0, 0.0, 0.0}, Vec3{0.0, 0.2, 0.0});

        MissionDefinition mission;
        mission.schema_version = 1;
        mission.id = "collision_rules";
        mission.status = "experimental_not_official";
        MissionRule barrel_rule;
        barrel_rule.id = "hit_barrel";
        barrel_rule.type = MissionRuleType::kCollision;
        barrel_rule.target_entity_id = "barrel_1";
        barrel_rule.event_label = "barrel_contact";
        mission.rules.push_back(barrel_rule);
        MissionRule pedestrian_rule;
        pedestrian_rule.id = "contact_pedestrian";
        pedestrian_rule.type = MissionRuleType::kCollision;
        pedestrian_rule.target_entity_id = "pedestrian_1";
        pedestrian_rule.event_label = "pedestrian_contact";
        mission.rules.push_back(pedestrian_rule);

        RuntimeConfig runtime_config;
        runtime_config.session.scene = scene;
        runtime_config.session.physics_step_ns = 100'000'000;
        runtime_config.mission = mission;
        CollisionConfig collisions;
        collisions.enabled = true;
        collisions.vehicle_radius_m = 0.15;
        runtime_config.collisions = collisions;
        EntityDynamicsConfig dynamics;
        EntityMotionSpec barrel_motion;
        barrel_motion.entity_id = "barrel_1";
        barrel_motion.velocity_mps = Vec3{-1.0, 0.0, 0.0};
        dynamics.motions.push_back(barrel_motion);
        runtime_config.entity_dynamics = dynamics;

        std::vector<EntityCollisionEvent> callback_events;
        std::vector<fogrescue::core::MissionEvent> mission_callback_events;
        NoopAlgorithm algorithm;
        SimulationRuntime runtime(runtime_config, algorithm);
        runtime.set_event_callbacks(fogrescue::core::RuntimeEventCallbacks{
            {},
            {},
            {},
            {},
            {},
            [&](fogrescue::core::MissionEvent const& event) {
                mission_callback_events.push_back(event);
            },
            [&](EntityCollisionEvent const& event) { callback_events.push_back(event); },
            {},
            {},
        });
        FOGRE_CHECK(runtime.collision_events().empty());
        FOGRE_CHECK(runtime.collision_event_count() == 0U);
        for (int i = 0; i < 20; ++i) {
            FOGRE_CHECK(runtime.step_physics());
        }
        FOGRE_CHECK(runtime.collision_event_count() == 2U);
        FOGRE_CHECK(runtime.collision_events().size() == 2U);
        FOGRE_CHECK(callback_events.size() == 2U);
        FOGRE_CHECK(mission_callback_events.size() == 2U);
        FOGRE_CHECK(runtime.current_snapshot()->virtual_world.mission_events_recorded == 2U);
        FOGRE_CHECK_NEAR(runtime.current_snapshot()->physical.vehicle_pose.x_m, 0.0, 1e-12);
        FOGRE_CHECK_NEAR(runtime.current_snapshot()->physical.vehicle_pose.y_m, 0.0, 1e-12);

        bool saw_barrel = false;
        bool saw_pedestrian = false;
        for (auto const& event : runtime.collision_events()) {
            if (event.entity_id == "barrel_1") {
                saw_barrel = true;
                FOGRE_CHECK(event.interaction == InteractionKind::kPhysical);
                // Barrel starts at x=2.0 moving -1 m/s; threshold 0.35 is crossed at
                // t=1.65s, so the first 100ms step at/after that is t=1.7s (x=0.3).
                FOGRE_CHECK(event.time_ns == 1'700'000'000);
                FOGRE_CHECK_NEAR(event.penetration_m, 0.05, 1e-9);
            } else if (event.entity_id == "pedestrian_1") {
                saw_pedestrian = true;
                FOGRE_CHECK(event.interaction == InteractionKind::kVirtualTask);
                FOGRE_CHECK(event.time_ns == 100'000'000);
                FOGRE_CHECK_NEAR(event.penetration_m, 0.05, 1e-9);
            }
        }
        FOGRE_CHECK(saw_barrel);
        FOGRE_CHECK(saw_pedestrian);
        bool saw_mission_barrel = false;
        for (auto const& event : mission_callback_events) {
            FOGRE_CHECK(event.type == MissionRuleType::kCollision);
            if (event.rule_id == "hit_barrel") {
                saw_mission_barrel = true;
                FOGRE_CHECK(event.target_entity_id == "barrel_1");
                FOGRE_CHECK(event.time_ns == 1'700'000'000);
            }
        }
        FOGRE_CHECK(saw_mission_barrel);

        runtime.reset(0);
        FOGRE_CHECK(runtime.collision_events().empty());
        FOGRE_CHECK(runtime.collision_event_count() == 0U);
        FOGRE_CHECK(runtime.step_physics());
        FOGRE_CHECK(runtime.collision_event_count() == 1U);  // pedestrian overlaps again
        if (!runtime.collision_events().empty()) {
            FOGRE_CHECK(runtime.collision_events()[0].entity_id == "pedestrian_1");
        }
    }

    // Workbench records collision events in the experiment log and telemetry.
    {
        auto scene = make_scene(Vec3{3.0, 0.0, 0.0}, Vec3{0.0, 0.2, 0.0});
        MissionDefinition mission;
        mission.schema_version = 1;
        mission.id = "workbench_collision";
        mission.status = "experimental_not_official";
        MissionRule rule;
        rule.id = "contact_pedestrian";
        rule.type = MissionRuleType::kCollision;
        rule.target_entity_id = "pedestrian_1";
        rule.event_label = "pedestrian_contact";
        mission.rules.push_back(rule);

        WorkbenchConfig config;
        config.runtime.session.scene = scene;
        config.runtime.session.physics_step_ns = 10'000'000;
        config.runtime.mission = mission;
        CollisionConfig collisions;
        collisions.enabled = true;
        config.runtime.collisions = collisions;
        NoopAlgorithm algorithm;
        WorkbenchController controller(config, algorithm);
        FOGRE_CHECK(controller.run_step());
        FOGRE_CHECK(controller.telemetry().collision_events_recorded == 1U);
        FOGRE_CHECK(controller.telemetry().mission_events_recorded == 1U);
        bool saw_collision_event = false;
        bool saw_collision_mission = false;
        for (auto const& event : controller.recorder().events()) {
            if (event.kind == "collision") {
                saw_collision_event = true;
                FOGRE_CHECK(event.payload_json.find("\"entity_id\":\"pedestrian_1\"") !=
                            std::string::npos);
                FOGRE_CHECK(event.payload_json.find("\"interaction\":\"virtual_task\"") !=
                            std::string::npos);
                FOGRE_CHECK(event.payload_json.find("\"uncalibrated\":true") != std::string::npos);
            }
            if (event.kind == "mission_event" &&
                event.payload_json.find("collision") != std::string::npos) {
                saw_collision_mission = true;
                FOGRE_CHECK(event.payload_json.find("\"target_entity_id\":\"pedestrian_1\"") !=
                            std::string::npos);
            }
        }
        FOGRE_CHECK(saw_collision_event);
        FOGRE_CHECK(saw_collision_mission);
        const std::string exported = controller.export_json();
        FOGRE_CHECK(exported.find("\"collisions\"") != std::string::npos);
        FOGRE_CHECK(exported.find("\"calibrated\": false") != std::string::npos ||
                    exported.find("\"calibrated\":false") != std::string::npos);
    }

    return fogrescue::test::summary("test_collision");
}
