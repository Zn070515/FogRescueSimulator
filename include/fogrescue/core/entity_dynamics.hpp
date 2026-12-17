#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

#include "fogrescue/core/scene.hpp"
#include "fogrescue/core/time.hpp"
#include "fogrescue/core/world.hpp"

namespace fogrescue::core {

/// Experimental constant-velocity motion spec for one scene entity. This is a
/// deterministic scripted motion model, not a pedestrian/vehicle behavior model.
struct EntityMotionSpec
{
    std::string entity_id;
    Vec3 velocity_mps{};
};

enum class EntityPathMode : std::uint8_t {
    /// Follows waypoint polyline and closes back to the first waypoint continuously.
    kLoop = 1,
    /// Follows waypoint polyline forward then reverses back along the same path.
    kPingPong = 2,
};

/// Experimental deterministic waypoint path behavior (e.g. scripted virtual
/// pedestrian patrol). Not a real pedestrian behavior or calibrated dynamics.
struct EntityPathSpec
{
    std::string entity_id;
    std::vector<Vec3> waypoints;
    double speed_mps = 0.0;
    EntityPathMode mode = EntityPathMode::kLoop;
};

/// Experimental deterministic actor behavior kind (versioned experimental
/// semantics; not a full pedestrian behavior model or official traffic rule).
enum class EntityBehaviorMode : std::uint8_t {
    /// Follow waypoints with optional start delay and per-waypoint dwell pauses.
    kDwellPatrol = 1,
    /// Follow waypoints, pausing while the vehicle is within yield_distance_m
    /// and resuming after resume_delay_s once the vehicle leaves that radius.
    kYieldToVehicle = 2,
    /// Follow waypoints, pausing while any explicitly listed target entity is
    /// within avoid_distance_m (experimental discrete-step social avoidance;
    /// uses the other entity's current step pose, not full intent planning).
    kAvoidEntities = 3,
};

/// Experimental stateful waypoint actor behavior. Deterministic under fixed
/// physics steps; requires stepwise update_step() (pure update() remains for
/// stateless motions/paths). All dwell/yield/avoid parameters are uncalibrated
/// test assumptions, not official pedestrian rules.
struct EntityBehaviorSpec
{
    std::string entity_id;
    std::vector<Vec3> waypoints;
    double speed_mps = 0.0;
    EntityPathMode path_mode = EntityPathMode::kLoop;
    EntityBehaviorMode behavior = EntityBehaviorMode::kDwellPatrol;
    /// Empty (no dwell) or one finite non-negative dwell per waypoint.
    std::vector<double> dwell_times_s;
    double start_delay_s = 0.0;
    /// Yield behavior requires > 0; dwell patrol requires 0.
    double yield_distance_m = 0.0;
    double resume_delay_s = 0.0;
    /// avoid_entities requires > 0; other modes require 0.
    double avoid_distance_m = 0.0;
    /// avoid_entities requires a non-empty list of other scene entity IDs;
    /// other modes require an empty list. Reuses resume_delay_s as post-avoid
    /// hold time before movement resumes.
    std::vector<std::string> avoid_entity_ids;
};

struct EntityDynamicsConfig
{
    std::vector<EntityMotionSpec> motions;
    std::vector<EntityPathSpec> paths;
    std::vector<EntityBehaviorSpec> behaviors;
};

/// Strict loader for versioned experimental behavior JSON (schema_version 1):
/// {"schema_version":1,"status":"experimental_not_official","behaviors":[...]}.
/// Throws std::invalid_argument with field context on malformed/invalid input.
auto load_entity_behaviors_from_json(std::string_view json_text) -> std::vector<EntityBehaviorSpec>;
auto load_entity_behaviors_from_file(std::filesystem::path const& path)
    -> std::vector<EntityBehaviorSpec>;

/// Maintains runtime entity states (initialized from the static scene, then
/// advanced by configured constant-velocity motion or waypoint paths) for
/// commit into snapshots.
class EntityDynamicsEngine
{
   public:
    EntityDynamicsEngine(SceneDefinition const& scene, EntityDynamicsConfig const& config,
                         TimeNs start_ns = 0);

    void reset(TimeNs start_ns = 0);

    /// Stateless deterministic evaluation of constant-velocity motions and
    /// EntityPathSpec paths at `time_ns` from start_ns (legacy pure interface).
    /// Behavior entities are evaluated as plain speed*distance paths here;
    /// use update_step() for dwell/yield behavior state.
    auto update(TimeNs time_ns) const -> EntityStateUpdate;

    /// Stepwise deterministic update used by SimulationRuntime. Advances
    /// stateful EntityBehaviorSpec actors by dt_ns using explicit dual-domain
    /// vehicle poses: physical entities observe `physical_vehicle_pose`, while
    /// virtual entities observe `virtual_vehicle_pose` (the virtual task pose
    /// after the localization fallback policy; non-finite coordinates mean the
    /// virtual pose is unavailable and yield behaviour must not infer truth).
    /// dt_ns==0 initializes/returns current behavior state without advancing.
    auto update_step(TimeNs time_ns, DurationNs dt_ns, Pose2D const& physical_vehicle_pose,
                     Pose2D const& virtual_vehicle_pose) -> EntityStateUpdate;

    /// Backward-compatible single-pose overload (uses the same pose for both
    /// domains; intended for unit tests/legacy callers with an identity mapping).
    auto update_step(TimeNs time_ns, DurationNs dt_ns, Pose2D const& vehicle_pose)
        -> EntityStateUpdate;

    auto config() const noexcept -> EntityDynamicsConfig const&;

   private:
    struct BehaviorEvent
    {
        double distance_m = 0.0;
        std::size_t waypoint_index = 0;
    };
    struct BehaviorRuntimeState
    {
        double path_distance_m = 0.0;
        double start_remaining_s = 0.0;
        double dwell_remaining_s = 0.0;
        double yield_hold_remaining_s = 0.0;
        bool yielded = false;
    };
    struct TrackedEntity
    {
        std::string entity_id;
        Vec3 initial_position_m{};
        double yaw_rad = 0.0;
        Vec3 velocity_mps{};
        bool physical = false;
        bool has_path = false;
        bool has_behavior = false;
        EntityBehaviorSpec behavior{};
        std::vector<std::size_t> avoid_target_indices;
        std::vector<BehaviorEvent> behavior_events;
        double behavior_cycle_length_m = 0.0;
        std::vector<Vec3> waypoints;
        double path_speed_mps = 0.0;
        double path_length_m = 0.0;
        EntityPathMode path_mode = EntityPathMode::kLoop;
    };

    static auto path_pose(TrackedEntity const& entity, double distance_m) -> EntityRuntimeState;

    EntityDynamicsConfig config_;
    std::vector<TrackedEntity> entities_;
    std::vector<BehaviorRuntimeState> behavior_states_;
    TimeNs start_ns_ = 0;
};

}  // namespace fogrescue::core
