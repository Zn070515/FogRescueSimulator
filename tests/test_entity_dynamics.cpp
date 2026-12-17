// Dynamic entity runtime states: static SceneDefinition + scripted runtime
// entity states committed atomically into WorldSnapshot and reset handling.
#include <cmath>
#include <filesystem>
#include <limits>
#include <memory>
#include <stdexcept>
#include <vector>

#include "check.hpp"
#include "fogrescue/core/entity_dynamics.hpp"
#include "fogrescue/core/runtime.hpp"

using fogrescue::core::EntityBehaviorMode;
using fogrescue::core::EntityBehaviorSpec;
using fogrescue::core::EntityDefinition;
using fogrescue::core::EntityDynamicsConfig;
using fogrescue::core::EntityDynamicsEngine;
using fogrescue::core::EntityKind;
using fogrescue::core::EntityMotionSpec;
using fogrescue::core::EntityPathMode;
using fogrescue::core::EntityPathSpec;
using fogrescue::core::EntityRuntimeState;
using fogrescue::core::EntityShape;
using fogrescue::core::EntityStateUpdate;
using fogrescue::core::RuntimeConfig;
using fogrescue::core::SceneDefinition;
using fogrescue::core::SimulationRuntime;
using fogrescue::core::TimeNs;
using fogrescue::core::Vec3;
using fogrescue::core::WorldLayer;

namespace {

EntityDefinition make_entity(std::string id, WorldLayer layer, EntityKind kind, Vec3 position,
                             Vec3 extent)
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
    return entity;
}

auto find_state(std::vector<EntityRuntimeState> const& states, std::string const& id)
    -> EntityRuntimeState const*
{
    for (auto const& state : states) {
        if (state.entity_id == id) {
            return &state;
        }
    }
    return nullptr;
}

}  // namespace

int main()
{
    auto scene = std::make_shared<SceneDefinition>();
    scene->schema_version = 1;
    scene->id = "entity_dynamics_test";
    scene->status = "experimental";
    scene->arena_width_m = 4.0;
    scene->arena_height_m = 2.4;
    scene->entities.push_back(make_entity("pedestrian_1", WorldLayer::kVirtual,
                                          EntityKind::kVirtualEntity, Vec3{1.0, 1.0, 0.0},
                                          Vec3{0.2, 0.2, 0.5}));
    scene->entities.push_back(make_entity("barrel_1", WorldLayer::kPhysical,
                                          EntityKind::kRealObstacle, Vec3{2.0, 1.2, 0.0},
                                          Vec3{0.4, 0.4, 0.5}));

    EntityDynamicsConfig dynamics;
    EntityMotionSpec motion;
    motion.entity_id = "pedestrian_1";
    motion.velocity_mps = Vec3{0.5, 0.25, 0.0};
    dynamics.motions.push_back(motion);

    // Engine tracks all scene entities and applies configured velocity deterministically.
    {
        EntityDynamicsEngine engine(*scene, dynamics, 0);
        const EntityStateUpdate at0 = engine.update(0);
        FOGRE_CHECK(at0.virtual_entities.size() == 1);
        FOGRE_CHECK(at0.physical_entities.size() == 1);
        const auto* ped0 = find_state(at0.virtual_entities, "pedestrian_1");
        FOGRE_CHECK(ped0 != nullptr);
        if (ped0 != nullptr) {
            FOGRE_CHECK_NEAR(ped0->position_m.x, 1.0, 1e-12);
            FOGRE_CHECK_NEAR(ped0->position_m.y, 1.0, 1e-12);
        }
        const EntityStateUpdate at1s = engine.update(1'000'000'000);
        const auto* ped1 = find_state(at1s.virtual_entities, "pedestrian_1");
        FOGRE_CHECK(ped1 != nullptr && ped1->active);
        if (ped1 != nullptr) {
            FOGRE_CHECK_NEAR(ped1->position_m.x, 1.5, 1e-12);
            FOGRE_CHECK_NEAR(ped1->position_m.y, 1.25, 1e-12);
        }
        const auto* barrel = find_state(at1s.physical_entities, "barrel_1");
        FOGRE_CHECK(barrel != nullptr);
        if (barrel != nullptr) {
            FOGRE_CHECK_NEAR(barrel->position_m.x, 2.0, 1e-12);
            FOGRE_CHECK_NEAR(barrel->position_m.y, 1.2, 1e-12);
        }
        engine.reset(1'000'000'000);
        const EntityStateUpdate after_reset = engine.update(2'000'000'000);
        const auto* ped_reset = find_state(after_reset.virtual_entities, "pedestrian_1");
        FOGRE_CHECK(ped_reset != nullptr);
        if (ped_reset != nullptr) {
            FOGRE_CHECK_NEAR(ped_reset->position_m.x, 1.5, 1e-12);
            FOGRE_CHECK_NEAR(ped_reset->position_m.y, 1.25, 1e-12);
        }
    }

    // Waypoint path modes: closed loop, ping-pong reversal and validation.
    {
        EntityDynamicsConfig path_config;
        EntityPathSpec loop;
        loop.entity_id = "pedestrian_1";
        loop.waypoints = {Vec3{1.0, 1.0, 0.0}, Vec3{2.0, 1.0, 0.0}, Vec3{2.0, 2.0, 0.0}};
        loop.speed_mps = 1.0;
        loop.mode = EntityPathMode::kLoop;
        path_config.paths.push_back(loop);
        EntityDynamicsEngine loop_engine(*scene, path_config, 0);
        const auto loop0 = loop_engine.update(0);
        const auto* loop_start = find_state(loop0.virtual_entities, "pedestrian_1");
        FOGRE_CHECK(loop_start != nullptr);
        if (loop_start != nullptr) {
            FOGRE_CHECK_NEAR(loop_start->position_m.x, 1.0, 1e-12);
            FOGRE_CHECK_NEAR(loop_start->position_m.y, 1.0, 1e-12);
            FOGRE_CHECK_NEAR(loop_start->yaw_rad, 0.0, 1e-12);
        }
        const auto loop_1s = loop_engine.update(1'500'000'000);
        const auto* loop_mid = find_state(loop_1s.virtual_entities, "pedestrian_1");
        FOGRE_CHECK(loop_mid != nullptr);
        if (loop_mid != nullptr) {
            FOGRE_CHECK_NEAR(loop_mid->position_m.x, 2.0, 1e-9);
            FOGRE_CHECK_NEAR(loop_mid->position_m.y, 1.5, 1e-9);
            FOGRE_CHECK_NEAR(loop_mid->yaw_rad, 1.5707963267948966, 1e-9);
        }
        // Closing segment from (2,2) back to (1,1): at 2.5s it is halfway.
        const auto loop_close = loop_engine.update(2'500'000'000);
        const auto* loop_return = find_state(loop_close.virtual_entities, "pedestrian_1");
        FOGRE_CHECK(loop_return != nullptr);
        if (loop_return != nullptr) {
            FOGRE_CHECK_NEAR(loop_return->position_m.x, 2.0 - 0.5 / std::sqrt(2.0), 1e-9);
            FOGRE_CHECK_NEAR(loop_return->position_m.y, 2.0 - 0.5 / std::sqrt(2.0), 1e-9);
            FOGRE_CHECK_NEAR(loop_return->yaw_rad, -2.356194490192345, 1e-9);
        }
        const double closing_total = 2.0 + std::sqrt(2.0);
        const auto loop_wrapped = loop_engine.update(
            static_cast<fogrescue::core::TimeNs>(std::llround(closing_total * 1.0e9)));
        const auto* loop_again = find_state(loop_wrapped.virtual_entities, "pedestrian_1");
        FOGRE_CHECK(loop_again != nullptr);
        if (loop_again != nullptr) {
            FOGRE_CHECK_NEAR(loop_again->position_m.x, 1.0, 1e-6);
            FOGRE_CHECK_NEAR(loop_again->position_m.y, 1.0, 1e-6);
        }

        EntityDynamicsConfig pingpong_config;
        EntityPathSpec pingpong;
        pingpong.entity_id = "pedestrian_1";
        pingpong.waypoints = {Vec3{1.0, 1.0, 0.0}, Vec3{3.0, 1.0, 0.0}};
        pingpong.speed_mps = 1.0;
        pingpong.mode = EntityPathMode::kPingPong;
        pingpong_config.paths.push_back(pingpong);
        EntityDynamicsEngine pingpong_engine(*scene, pingpong_config, 0);
        const auto pp_forward = pingpong_engine.update(1'000'000'000);
        const auto* pp_mid = find_state(pp_forward.virtual_entities, "pedestrian_1");
        FOGRE_CHECK(pp_mid != nullptr);
        if (pp_mid != nullptr) {
            FOGRE_CHECK_NEAR(pp_mid->position_m.x, 2.0, 1e-9);
            FOGRE_CHECK_NEAR(pp_mid->yaw_rad, 0.0, 1e-9);
        }
        const auto pp_return = pingpong_engine.update(3'000'000'000);
        const auto* pp_back = find_state(pp_return.virtual_entities, "pedestrian_1");
        FOGRE_CHECK(pp_back != nullptr);
        if (pp_back != nullptr) {
            FOGRE_CHECK_NEAR(pp_back->position_m.x, 2.0, 1e-9);
            FOGRE_CHECK_NEAR(std::fabs(pp_back->yaw_rad), 3.14159265358979323846, 1e-9);
        }
        const auto pp_end = pingpong_engine.update(4'000'000'000);
        const auto* pp_start = find_state(pp_end.virtual_entities, "pedestrian_1");
        FOGRE_CHECK(pp_start != nullptr);
        if (pp_start != nullptr) {
            FOGRE_CHECK_NEAR(pp_start->position_m.x, 1.0, 1e-9);
        }
    }

    // Path config validation rejects malformed paths and motion/path conflicts.
    {
        auto rejects = [&](EntityDynamicsConfig const& config) -> bool {
            try {
                EntityDynamicsEngine engine(*scene, config, 0);
                (void)engine;
                return false;
            } catch (std::invalid_argument const&) {
                return true;
            }
        };
        EntityDynamicsConfig short_path;
        EntityPathSpec one_point;
        one_point.entity_id = "pedestrian_1";
        one_point.waypoints = {Vec3{1.0, 1.0, 0.0}};
        short_path.paths.push_back(one_point);
        FOGRE_CHECK(rejects(short_path));

        EntityDynamicsConfig nonfinite_path;
        EntityPathSpec bad_point;
        bad_point.entity_id = "pedestrian_1";
        bad_point.waypoints = {Vec3{1.0, 1.0, 0.0},
                               Vec3{std::numeric_limits<double>::quiet_NaN(), 1.0, 0.0}};
        bad_point.speed_mps = 1.0;
        nonfinite_path.paths.push_back(bad_point);
        FOGRE_CHECK(rejects(nonfinite_path));

        EntityDynamicsConfig zero_speed;
        EntityPathSpec slow;
        slow.entity_id = "pedestrian_1";
        slow.waypoints = {Vec3{1.0, 1.0, 0.0}, Vec3{2.0, 1.0, 0.0}};
        slow.speed_mps = 0.0;
        zero_speed.paths.push_back(slow);
        FOGRE_CHECK(rejects(zero_speed));

        EntityDynamicsConfig zero_length;
        EntityPathSpec identical;
        identical.entity_id = "pedestrian_1";
        identical.waypoints = {Vec3{1.0, 1.0, 0.0}, Vec3{1.0, 1.0, 0.0}};
        identical.speed_mps = 1.0;
        zero_length.paths.push_back(identical);
        FOGRE_CHECK(rejects(zero_length));

        EntityDynamicsConfig duplicate;
        EntityPathSpec first;
        first.entity_id = "pedestrian_1";
        first.waypoints = {Vec3{1.0, 1.0, 0.0}, Vec3{2.0, 1.0, 0.0}};
        first.speed_mps = 1.0;
        duplicate.paths.push_back(first);
        duplicate.paths.push_back(first);
        FOGRE_CHECK(rejects(duplicate));

        EntityDynamicsConfig conflict;
        conflict.paths.push_back(first);
        EntityMotionSpec path_conflict_motion;
        path_conflict_motion.entity_id = "pedestrian_1";
        path_conflict_motion.velocity_mps = Vec3{0.1, 0.0, 0.0};
        conflict.motions.push_back(path_conflict_motion);
        FOGRE_CHECK(rejects(conflict));
    }

    // Non-finite motion speeds are rejected; unknown ids are ignored.
    {
        EntityDynamicsConfig bad;
        EntityMotionSpec NaN_motion;
        NaN_motion.entity_id = "pedestrian_1";
        NaN_motion.velocity_mps = Vec3{std::numeric_limits<double>::quiet_NaN(), 0.0, 0.0};
        bad.motions.push_back(NaN_motion);
        bool threw = false;
        try {
            EntityDynamicsEngine engine(*scene, bad, 0);
        } catch (std::invalid_argument const&) {
            threw = true;
        }
        FOGRE_CHECK(threw);

        EntityDynamicsConfig unknown;
        EntityMotionSpec ghost;
        ghost.entity_id = "nonexistent";
        ghost.velocity_mps = Vec3{1.0, 0.0, 0.0};
        unknown.motions.push_back(ghost);
        EntityDynamicsEngine engine(*scene, unknown, 0);
        const auto update = engine.update(1'000'000'000);
        FOGRE_CHECK(update.virtual_entities.size() == 1);
        const auto* ped = find_state(update.virtual_entities, "pedestrian_1");
        FOGRE_CHECK(ped != nullptr && ped->position_m.x == 1.0);
    }

    // Runtime commits entity states atomically each step and resets them.
    {
        RuntimeConfig config;
        config.session.scene = scene;
        config.session.physics_step_ns = 10'000'000;
        config.entity_dynamics = dynamics;
        EntityDynamicsEngine unused(*scene, dynamics, 0);
        (void)unused;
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
        } algorithm;
        SimulationRuntime runtime(config, algorithm);
        const auto initial = runtime.current_snapshot();
        const auto* initial_ped = find_state(initial->virtual_world.entity_states, "pedestrian_1");
        FOGRE_CHECK(initial_ped != nullptr);
        if (initial_ped != nullptr) {
            FOGRE_CHECK_NEAR(initial_ped->position_m.x, 1.0, 1e-12);
        }
        FOGRE_CHECK(runtime.step_physics());
        const auto after_step = runtime.current_snapshot();
        const auto* moved_ped = find_state(after_step->virtual_world.entity_states, "pedestrian_1");
        FOGRE_CHECK(moved_ped != nullptr);
        if (moved_ped != nullptr) {
            FOGRE_CHECK_NEAR(moved_ped->position_m.x, 1.0 + 0.5 * 0.01, 1e-12);
            FOGRE_CHECK_NEAR(moved_ped->position_m.y, 1.0 + 0.25 * 0.01, 1e-12);
        }
        FOGRE_CHECK(find_state(after_step->physical.entity_states, "barrel_1") != nullptr);
        runtime.reset(0);
        const auto after_reset = runtime.current_snapshot();
        const auto* reset_ped =
            find_state(after_reset->virtual_world.entity_states, "pedestrian_1");
        FOGRE_CHECK(reset_ped != nullptr);
        if (reset_ped != nullptr) {
            FOGRE_CHECK_NEAR(reset_ped->position_m.x, 1.0, 1e-12);
        }
    }

    // Experimental dwell patrol behavior: dwell at waypoints pauses movement;
    // ping-pong reversal resumes afterwards; legacy update ignores dwell state.
    {
        EntityDynamicsConfig behavior_config;
        EntityBehaviorSpec patrol;
        patrol.entity_id = "pedestrian_1";
        patrol.behavior = EntityBehaviorMode::kDwellPatrol;
        patrol.path_mode = EntityPathMode::kPingPong;
        patrol.speed_mps = 1.0;
        patrol.waypoints = {Vec3{1.0, 1.0, 0.0}, Vec3{2.0, 1.0, 0.0}};
        patrol.dwell_times_s = {0.5, 0.5};
        behavior_config.behaviors.push_back(patrol);
        EntityDynamicsEngine engine(*scene, behavior_config, 0);
        auto position_at = [&](TimeNs dt_ns, fogrescue::core::Pose2D vehicle = {}) -> double {
            const auto update = engine.update_step(0, dt_ns, vehicle);
            const EntityRuntimeState* state = find_state(update.virtual_entities, "pedestrian_1");
            FOGRE_CHECK(state != nullptr);
            return state != nullptr ? state->position_m.x : -1.0;
        };
        FOGRE_CHECK_NEAR(position_at(0), 1.0, 1e-12);
        FOGRE_CHECK_NEAR(position_at(250'000'000), 1.25, 1e-12);
        FOGRE_CHECK_NEAR(position_at(500'000'000), 1.75, 1e-12);
        // Arrives at x=2 at 1.0s total; remaining 0.25s < 0.5s dwell -> paused.
        FOGRE_CHECK_NEAR(position_at(500'000'000), 2.0, 1e-12);
        // Consume remaining dwell without movement.
        FOGRE_CHECK_NEAR(position_at(250'000'000), 2.0, 1e-12);
        // Resume reverse travel along ping-pong path.
        FOGRE_CHECK_NEAR(position_at(250'000'000), 1.75, 1e-12);
        // Legacy stateless update ignores dwell/yield state.
        const auto legacy = engine.update(1'000'000'000);
        const auto* legacy_state = find_state(legacy.virtual_entities, "pedestrian_1");
        FOGRE_CHECK(legacy_state != nullptr);
        if (legacy_state != nullptr) {
            FOGRE_CHECK_NEAR(legacy_state->position_m.x, 2.0, 1e-9);
        }
        engine.reset(0);
        FOGRE_CHECK_NEAR(position_at(250'000'000), 1.25, 1e-12);
    }

    // Yield-to-vehicle behavior: pauses while vehicle is within radius, resumes
    // after resume_delay_s once clear; start_delay holds at initial position.
    {
        EntityDynamicsConfig yield_config;
        EntityBehaviorSpec yielder;
        yielder.entity_id = "pedestrian_1";
        yielder.behavior = EntityBehaviorMode::kYieldToVehicle;
        yielder.path_mode = EntityPathMode::kPingPong;
        yielder.speed_mps = 1.0;
        yielder.waypoints = {Vec3{1.0, 1.0, 0.0}, Vec3{3.0, 1.0, 0.0}};
        yielder.start_delay_s = 0.5;
        yielder.yield_distance_m = 1.0;
        yielder.resume_delay_s = 0.5;
        yield_config.behaviors.push_back(yielder);
        EntityDynamicsEngine engine(*scene, yield_config, 0);
        const fogrescue::core::Pose2D near_vehicle{1.0, 1.0, 0.0};
        const fogrescue::core::Pose2D far_vehicle{10.0, 10.0, 0.0};
        auto pos = [&](TimeNs dt_ns, fogrescue::core::Pose2D vehicle) -> double {
            const auto update = engine.update_step(0, dt_ns, vehicle);
            const EntityRuntimeState* state = find_state(update.virtual_entities, "pedestrian_1");
            FOGRE_CHECK(state != nullptr);
            return state != nullptr ? state->position_m.x : -1.0;
        };
        // Start delay 0.5s: first 0.25s consumes delay only.
        FOGRE_CHECK_NEAR(pos(250'000'000, far_vehicle), 1.0, 1e-12);
        FOGRE_CHECK_NEAR(pos(250'000'000, far_vehicle), 1.0, 1e-12);
        FOGRE_CHECK_NEAR(pos(500'000'000, far_vehicle), 1.5, 1e-12);
        // Vehicle approaches within 1.0m: entity yields immediately at current x.
        FOGRE_CHECK_NEAR(pos(1'000'000'000, fogrescue::core::Pose2D{1.5, 1.2, 0.0}), 1.5, 1e-12);
        // Still near -> remains paused.
        FOGRE_CHECK_NEAR(pos(1'000'000'000, near_vehicle), 1.5, 1e-12);
        // Vehicle leaves: resume delay 0.5s must elapse before movement.
        FOGRE_CHECK_NEAR(pos(250'000'000, far_vehicle), 1.5, 1e-12);
        FOGRE_CHECK_NEAR(pos(250'000'000, far_vehicle), 1.5, 1e-12);
        FOGRE_CHECK_NEAR(pos(500'000'000, far_vehicle), 2.0, 1e-12);
        // Negative dt is rejected.
        bool negative_threw = false;
        try {
            (void)engine.update_step(0, -1, far_vehicle);
        } catch (std::invalid_argument const&) {
            negative_threw = true;
        }
        FOGRE_CHECK(negative_threw);
    }

    // FRS-37: dual-domain vehicle poses. Virtual actors observe the virtual
    // vehicle pose; physical actors observe the physical vehicle pose.
    {
        EntityDynamicsConfig yield_config;
        EntityBehaviorSpec pedestrian;
        pedestrian.entity_id = "pedestrian_1";
        pedestrian.behavior = EntityBehaviorMode::kYieldToVehicle;
        pedestrian.path_mode = EntityPathMode::kPingPong;
        pedestrian.speed_mps = 1.0;
        pedestrian.waypoints = {Vec3{1.0, 1.0, 0.0}, Vec3{3.0, 1.0, 0.0}};
        pedestrian.yield_distance_m = 0.5;
        pedestrian.resume_delay_s = 0.1;
        yield_config.behaviors.push_back(pedestrian);
        const fogrescue::core::Pose2D far_physical{10.0, 10.0, 0.0};
        const fogrescue::core::Pose2D near_physical{1.1, 1.0, 0.0};
        const fogrescue::core::Pose2D far_virtual{20.0, 20.0, 0.0};
        const fogrescue::core::Pose2D near_virtual{1.1, 1.0, 0.0};
        auto virtual_x_after = [&](fogrescue::core::Pose2D physical,
                                   fogrescue::core::Pose2D virtual_pose) -> double {
            EntityDynamicsEngine engine(*scene, yield_config, 0);
            const auto update = engine.update_step(0, 1'000'000'000, physical, virtual_pose);
            const EntityRuntimeState* state = find_state(update.virtual_entities, "pedestrian_1");
            FOGRE_CHECK(state != nullptr);
            return state != nullptr ? state->position_m.x : -1.0;
        };
        // Virtual pedestrian yields to near virtual pose even though physical is far.
        FOGRE_CHECK_NEAR(virtual_x_after(far_physical, near_virtual), 1.0, 1e-12);
        // Near physical pose must NOT pause a virtual pedestrian when virtual is far.
        FOGRE_CHECK_NEAR(virtual_x_after(near_physical, far_virtual), 2.0, 1e-12);

        EntityDynamicsConfig physical_yield_config;
        EntityBehaviorSpec barrel;
        barrel.entity_id = "barrel_1";
        barrel.behavior = EntityBehaviorMode::kYieldToVehicle;
        barrel.path_mode = EntityPathMode::kPingPong;
        barrel.speed_mps = 1.0;
        barrel.waypoints = {Vec3{2.0, 1.2, 0.0}, Vec3{4.0, 1.2, 0.0}};
        barrel.yield_distance_m = 0.5;
        barrel.resume_delay_s = 0.1;
        physical_yield_config.behaviors.push_back(barrel);
        auto physical_x_after = [&](fogrescue::core::Pose2D physical,
                                    fogrescue::core::Pose2D virtual_pose) -> double {
            EntityDynamicsEngine engine(*scene, physical_yield_config, 0);
            const auto update = engine.update_step(0, 1'000'000'000, physical, virtual_pose);
            const EntityRuntimeState* state = find_state(update.physical_entities, "barrel_1");
            FOGRE_CHECK(state != nullptr);
            return state != nullptr ? state->position_m.x : -1.0;
        };
        // Physical obstacle yields to near physical pose even though virtual is far.
        FOGRE_CHECK_NEAR(physical_x_after(fogrescue::core::Pose2D{2.1, 1.2, 0.0}, far_virtual), 2.0,
                         1e-12);
        // Near virtual pose must NOT pause a physical obstacle when physical is far.
        FOGRE_CHECK_NEAR(physical_x_after(far_physical, fogrescue::core::Pose2D{2.1, 1.2, 0.0}),
                         3.0, 1e-12);

        // Runtime integration with a non-identity physical->virtual offset:
        // virtual pedestrian at virtual (5.2, 0) sees mapped vehicle (5, 0).
        auto runtime_scene = std::make_shared<SceneDefinition>();
        runtime_scene->schema_version = 1;
        runtime_scene->id = "entity_dual_pose_runtime";
        runtime_scene->status = "experimental";
        runtime_scene->arena_width_m = 8.0;
        runtime_scene->arena_height_m = 4.0;
        runtime_scene->entities.push_back(make_entity("pedestrian_1", WorldLayer::kVirtual,
                                                      EntityKind::kVirtualEntity,
                                                      Vec3{5.2, 0.0, 0.0}, Vec3{0.2, 0.2, 0.5}));
        EntityDynamicsConfig runtime_dynamics;
        EntityBehaviorSpec runtime_ped;
        runtime_ped.entity_id = "pedestrian_1";
        runtime_ped.behavior = EntityBehaviorMode::kYieldToVehicle;
        runtime_ped.path_mode = EntityPathMode::kPingPong;
        runtime_ped.speed_mps = 1.0;
        runtime_ped.waypoints = {Vec3{5.2, 0.0, 0.0}, Vec3{6.2, 0.0, 0.0}};
        runtime_ped.yield_distance_m = 0.5;
        runtime_ped.resume_delay_s = 0.1;
        runtime_dynamics.behaviors.push_back(runtime_ped);
        RuntimeConfig runtime_config;
        runtime_config.session.scene = runtime_scene;
        runtime_config.session.physics_step_ns = 10'000'000;
        runtime_config.entity_dynamics = runtime_dynamics;
        runtime_config.virtual_frame_transform.offset_x_m = 5.0;
        struct QuietAlgorithm : fogrescue::core::IAlgorithm
        {
            auto on_init() -> fogrescue::core::AlgorithmStatus override
            {
                return fogrescue::core::AlgorithmStatus::kOk;
            }
            auto on_step(fogrescue::core::ObservationBundle const&, TimeNs)
                -> fogrescue::core::AlgorithmResult override
            {
                return {};
            }
            auto on_reset() -> void override {}
            auto on_shutdown() -> void override {}
        } algorithm;
        SimulationRuntime runtime(runtime_config, algorithm);
        for (int i = 0; i < 10; ++i) {
            FOGRE_CHECK(runtime.step_physics());
        }
        const auto snapshot = runtime.current_snapshot();
        const EntityRuntimeState* ped =
            find_state(snapshot->virtual_world.entity_states, "pedestrian_1");
        FOGRE_CHECK(ped != nullptr);
        if (ped != nullptr) {
            FOGRE_CHECK_NEAR(ped->position_m.x, 5.2, 1e-9);
            FOGRE_CHECK_NEAR(ped->position_m.y, 0.0, 1e-9);
        }
    }

    // Behavior validation and strict JSON loader.
    {
        auto rejects = [&](EntityDynamicsConfig const& config) -> bool {
            try {
                EntityDynamicsEngine engine(*scene, config, 0);
                (void)engine;
                return false;
            } catch (std::invalid_argument const&) {
                return true;
            }
        };
        EntityBehaviorSpec valid;
        valid.entity_id = "pedestrian_1";
        valid.speed_mps = 1.0;
        valid.waypoints = {Vec3{1.0, 1.0, 0.0}, Vec3{2.0, 1.0, 0.0}};
        EntityDynamicsConfig base;
        base.behaviors.push_back(valid);
        FOGRE_CHECK(!rejects(base));

        auto bad = base;
        bad.behaviors[0].entity_id = "unknown";
        FOGRE_CHECK(rejects(bad));
        bad = base;
        bad.behaviors[0].dwell_times_s = {0.1};
        FOGRE_CHECK(rejects(bad));
        bad = base;
        bad.behaviors[0].dwell_times_s = {-0.1, 0.1};
        FOGRE_CHECK(rejects(bad));
        bad = base;
        bad.behaviors[0].behavior = EntityBehaviorMode::kYieldToVehicle;
        bad.behaviors[0].yield_distance_m = 0.0;
        FOGRE_CHECK(rejects(bad));
        bad = base;
        bad.behaviors[0].yield_distance_m = 0.5;
        FOGRE_CHECK(rejects(bad));
        bad = base;
        bad.behaviors[0].speed_mps = 0.0;
        FOGRE_CHECK(rejects(bad));
        bad = base;
        bad.behaviors[0].path_mode = static_cast<EntityPathMode>(99);
        FOGRE_CHECK(rejects(bad));
        bad = base;
        bad.behaviors[0].waypoints[1] = bad.behaviors[0].waypoints[0];
        FOGRE_CHECK(rejects(bad));
        bad = base;
        bad.behaviors.push_back(valid);
        FOGRE_CHECK(rejects(bad));
        bad = base;
        EntityMotionSpec conflict_motion;
        conflict_motion.entity_id = "pedestrian_1";
        conflict_motion.velocity_mps = Vec3{0.1, 0.0, 0.0};
        bad.motions.push_back(conflict_motion);
        FOGRE_CHECK(rejects(bad));
        bad = base;
        EntityPathSpec conflict_path;
        conflict_path.entity_id = "pedestrian_1";
        conflict_path.speed_mps = 1.0;
        conflict_path.waypoints = {Vec3{1.0, 1.0, 0.0}, Vec3{2.0, 1.0, 0.0}};
        bad.paths.push_back(conflict_path);
        FOGRE_CHECK(rejects(bad));

        const auto loaded = fogrescue::core::load_entity_behaviors_from_file(
            std::filesystem::path(FOGRE_SOURCE_DIR) / "config" / "behaviors" /
            "exp_intersection_pedestrians.json");
        FOGRE_CHECK(loaded.size() == 2U);
        if (loaded.size() == 2U) {
            FOGRE_CHECK(loaded[0].entity_id == "pedestrian_1");
            FOGRE_CHECK(loaded[0].behavior == EntityBehaviorMode::kYieldToVehicle);
            FOGRE_CHECK_NEAR(loaded[0].yield_distance_m, 0.55, 1e-12);
            FOGRE_CHECK(loaded[0].dwell_times_s.size() == 2U);
            FOGRE_CHECK(loaded[1].entity_id == "pedestrian_2");
            FOGRE_CHECK(loaded[1].behavior == EntityBehaviorMode::kDwellPatrol);
            FOGRE_CHECK(loaded[1].dwell_times_s.size() == 3U);
        }
        auto rejects_json = [](std::string const& text) {
            try {
                (void)fogrescue::core::load_entity_behaviors_from_json(text);
                return false;
            } catch (std::invalid_argument const&) {
                return true;
            }
        };
        FOGRE_CHECK(rejects_json(R"({"schema_version":1,"status":"experimental","behaviors":[]})"));
        FOGRE_CHECK(rejects_json(
            R"({"schema_version":1,"status":"experimental","behaviors":[{"entity_id":"a","waypoints":[[0,0],[1,0]],"speed_mps":1.0,"path_mode":"pingpong","behavior":"yield_to_vehicle"}]})"));
        FOGRE_CHECK(rejects_json(
            R"({"schema_version":1,"status":"experimental","behaviors":[{"entity_id":"a","waypoints":[[0,0],[1,0]],"speed_mps":1.0,"path_mode":"loop","behavior":"dwell_patrol","unknown":1}]})"));
        FOGRE_CHECK(rejects_json(
            R"({"schema_version":2,"status":"experimental","behaviors":[{"entity_id":"a","waypoints":[[0,0],[1,0]],"speed_mps":1.0,"path_mode":"loop","behavior":"dwell_patrol"}]})"));
    }

    // Experimental avoid_entities behavior: pauses while a listed target entity
    // is within avoid_distance_m and resumes after resume_delay_s once clear.
    {
        auto avoid_scene = std::make_shared<SceneDefinition>();
        avoid_scene->schema_version = 1;
        avoid_scene->id = "avoid_test";
        avoid_scene->status = "experimental";
        avoid_scene->arena_width_m = 4.0;
        avoid_scene->arena_height_m = 3.0;
        avoid_scene->entities.push_back(make_entity("pedestrian_1", WorldLayer::kVirtual,
                                                    EntityKind::kVirtualEntity, Vec3{1.0, 1.0, 0.0},
                                                    Vec3{0.2, 0.2, 0.5}));
        avoid_scene->entities.push_back(make_entity("pedestrian_2", WorldLayer::kVirtual,
                                                    EntityKind::kVirtualEntity, Vec3{2.0, 1.0, 0.0},
                                                    Vec3{0.2, 0.2, 0.5}));
        EntityDynamicsConfig avoid_config;
        EntityBehaviorSpec avoidor;
        avoidor.entity_id = "pedestrian_1";
        avoidor.behavior = EntityBehaviorMode::kAvoidEntities;
        avoidor.path_mode = EntityPathMode::kPingPong;
        avoidor.speed_mps = 1.0;
        avoidor.waypoints = {Vec3{1.0, 1.0, 0.0}, Vec3{3.0, 1.0, 0.0}};
        avoidor.avoid_distance_m = 0.8;
        avoidor.avoid_entity_ids = {"pedestrian_2"};
        avoidor.resume_delay_s = 0.5;
        avoid_config.behaviors.push_back(avoidor);
        EntityBehaviorSpec target;
        target.entity_id = "pedestrian_2";
        target.behavior = EntityBehaviorMode::kDwellPatrol;
        target.path_mode = EntityPathMode::kPingPong;
        target.speed_mps = 1.0;
        target.waypoints = {Vec3{2.0, 1.0, 0.0}, Vec3{2.0, 3.0, 0.0}};
        avoid_config.behaviors.push_back(target);
        EntityDynamicsEngine engine(*avoid_scene, avoid_config, 0);
        auto x_after = [&](TimeNs dt_ns) -> double {
            const auto update = engine.update_step(0, dt_ns, fogrescue::core::Pose2D{});
            const EntityRuntimeState* state = find_state(update.virtual_entities, "pedestrian_1");
            FOGRE_CHECK(state != nullptr);
            return state != nullptr ? state->position_m.x : -1.0;
        };
        FOGRE_CHECK_NEAR(x_after(0), 1.0, 1e-12);
        // Step 1: both move (distance 1.0 > 0.8); after step target is 0.79 m away.
        FOGRE_CHECK_NEAR(x_after(250'000'000), 1.25, 1e-12);
        // Step 2: target within 0.8 m -> avoidor pauses; target keeps moving.
        FOGRE_CHECK_NEAR(x_after(250'000'000), 1.25, 1e-12);
        // Steps 3-4: target now clear, resume_delay_s (0.5 s) holds before moving.
        FOGRE_CHECK_NEAR(x_after(250'000'000), 1.25, 1e-12);
        FOGRE_CHECK_NEAR(x_after(250'000'000), 1.25, 1e-12);
        // Step 5: resume delay elapsed, movement resumes.
        FOGRE_CHECK_NEAR(x_after(250'000'000), 1.5, 1e-12);
        engine.reset(0);
        FOGRE_CHECK_NEAR(x_after(0), 1.0, 1e-12);
    }

    // avoid_entities validation and JSON example loading.
    {
        auto rejects = [](EntityDynamicsConfig const& config) {
            try {
                auto avoid_scene = std::make_shared<SceneDefinition>();
                avoid_scene->schema_version = 1;
                avoid_scene->id = "avoid_validation";
                avoid_scene->status = "experimental";
                avoid_scene->arena_width_m = 4.0;
                avoid_scene->arena_height_m = 3.0;
                avoid_scene->entities.push_back(
                    make_entity("pedestrian_1", WorldLayer::kVirtual, EntityKind::kVirtualEntity,
                                Vec3{1.0, 1.0, 0.0}, Vec3{0.2, 0.2, 0.5}));
                avoid_scene->entities.push_back(
                    make_entity("pedestrian_2", WorldLayer::kVirtual, EntityKind::kVirtualEntity,
                                Vec3{2.0, 1.0, 0.0}, Vec3{0.2, 0.2, 0.5}));
                EntityDynamicsEngine engine(*avoid_scene, config, 0);
                (void)engine;
                return false;
            } catch (std::invalid_argument const&) {
                return true;
            }
        };
        EntityBehaviorSpec valid;
        valid.entity_id = "pedestrian_1";
        valid.behavior = EntityBehaviorMode::kAvoidEntities;
        valid.speed_mps = 1.0;
        valid.waypoints = {Vec3{1.0, 1.0, 0.0}, Vec3{2.0, 1.0, 0.0}};
        valid.avoid_distance_m = 0.8;
        valid.avoid_entity_ids = {"pedestrian_2"};
        EntityDynamicsConfig base;
        base.behaviors.push_back(valid);
        FOGRE_CHECK(!rejects(base));
        auto bad = base;
        bad.behaviors[0].avoid_distance_m = 0.0;
        FOGRE_CHECK(rejects(bad));
        bad = base;
        bad.behaviors[0].avoid_entity_ids.clear();
        FOGRE_CHECK(rejects(bad));
        bad = base;
        bad.behaviors[0].avoid_entity_ids = {"pedestrian_1"};
        FOGRE_CHECK(rejects(bad));
        bad = base;
        bad.behaviors[0].avoid_entity_ids = {"pedestrian_2", "pedestrian_2"};
        FOGRE_CHECK(rejects(bad));
        bad = base;
        bad.behaviors[0].avoid_entity_ids = {"pedestrian_2", ""};
        FOGRE_CHECK(rejects(bad));
        bad = base;
        bad.behaviors[0].avoid_entity_ids = {"missing_entity"};
        FOGRE_CHECK(rejects(bad));
        bad = base;
        bad.behaviors[0].yield_distance_m = 0.5;
        FOGRE_CHECK(rejects(bad));
        bad = base;
        bad.behaviors[0].avoid_distance_m = -1.0;
        FOGRE_CHECK(rejects(bad));
        bad = base;
        bad.behaviors[0].behavior = EntityBehaviorMode::kYieldToVehicle;
        bad.behaviors[0].yield_distance_m = 0.5;
        FOGRE_CHECK(rejects(bad));
        bad = base;
        bad.behaviors[0].behavior = EntityBehaviorMode::kDwellPatrol;
        FOGRE_CHECK(rejects(bad));

        const auto loaded = fogrescue::core::load_entity_behaviors_from_file(
            std::filesystem::path(FOGRE_SOURCE_DIR) / "config" / "behaviors" /
            "exp_crossing_avoidance.json");
        FOGRE_CHECK(loaded.size() == 2U);
        if (loaded.size() == 2U) {
            FOGRE_CHECK(loaded[0].entity_id == "pedestrian_1");
            FOGRE_CHECK(loaded[0].behavior == EntityBehaviorMode::kAvoidEntities);
            FOGRE_CHECK_NEAR(loaded[0].avoid_distance_m, 0.6, 1e-12);
            FOGRE_CHECK(loaded[0].avoid_entity_ids.size() == 1U);
            if (loaded[0].avoid_entity_ids.size() == 1U) {
                FOGRE_CHECK(loaded[0].avoid_entity_ids[0] == "pedestrian_2");
            }
            FOGRE_CHECK_NEAR(loaded[0].resume_delay_s, 0.2, 1e-12);
            FOGRE_CHECK(loaded[1].behavior == EntityBehaviorMode::kDwellPatrol);
        }
        auto rejects_json = [](std::string const& text) {
            try {
                (void)fogrescue::core::load_entity_behaviors_from_json(text);
                return false;
            } catch (std::invalid_argument const&) {
                return true;
            }
        };
        // avoid_entities without distance or targets is rejected.
        FOGRE_CHECK(rejects_json(
            R"({"schema_version":1,"status":"experimental","behaviors":[{"entity_id":"a","waypoints":[[0,0],[1,0]],"speed_mps":1.0,"path_mode":"loop","behavior":"avoid_entities","avoid_entity_ids":["b"]}]})"));
        FOGRE_CHECK(rejects_json(
            R"({"schema_version":1,"status":"experimental","behaviors":[{"entity_id":"a","waypoints":[[0,0],[1,0]],"speed_mps":1.0,"path_mode":"loop","behavior":"avoid_entities","avoid_distance_m":0.5}]})"));
        FOGRE_CHECK(rejects_json(
            R"({"schema_version":1,"status":"experimental","behaviors":[{"entity_id":"a","waypoints":[[0,0],[1,0]],"speed_mps":1.0,"path_mode":"loop","behavior":"avoid_entities","avoid_distance_m":0.5,"avoid_entity_ids":[1]}]})"));
    }

    return fogrescue::test::summary("test_entity_dynamics");
}
