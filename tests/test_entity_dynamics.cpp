// Dynamic entity runtime states: static SceneDefinition + scripted runtime
// entity states committed atomically into WorldSnapshot and reset handling.
#include <cmath>
#include <limits>
#include <memory>
#include <stdexcept>
#include <vector>

#include "check.hpp"
#include "fogrescue/core/entity_dynamics.hpp"
#include "fogrescue/core/runtime.hpp"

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

    return fogrescue::test::summary("test_entity_dynamics");
}
