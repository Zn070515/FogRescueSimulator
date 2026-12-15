#pragma once

#include <cstdint>
#include <string>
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

struct EntityDynamicsConfig
{
    std::vector<EntityMotionSpec> motions;
    std::vector<EntityPathSpec> paths;
};

/// Maintains runtime entity states (initialized from the static scene, then
/// advanced by configured constant-velocity motion or waypoint paths) for
/// commit into snapshots.
class EntityDynamicsEngine
{
   public:
    EntityDynamicsEngine(SceneDefinition const& scene, EntityDynamicsConfig const& config,
                         TimeNs start_ns = 0);

    void reset(TimeNs start_ns = 0);

    /// Computes entity runtime states at `time_ns` (deterministic).
    auto update(TimeNs time_ns) const -> EntityStateUpdate;

    auto config() const noexcept -> EntityDynamicsConfig const&;

   private:
    struct TrackedEntity
    {
        std::string entity_id;
        Vec3 initial_position_m{};
        double yaw_rad = 0.0;
        Vec3 velocity_mps{};
        bool physical = false;
        bool has_path = false;
        std::vector<Vec3> waypoints;
        double path_speed_mps = 0.0;
        double path_length_m = 0.0;
        EntityPathMode path_mode = EntityPathMode::kLoop;
    };

    static auto path_pose(TrackedEntity const& entity, double distance_m) -> EntityRuntimeState;

    EntityDynamicsConfig config_;
    std::vector<TrackedEntity> entities_;
    TimeNs start_ns_ = 0;
};

}  // namespace fogrescue::core
