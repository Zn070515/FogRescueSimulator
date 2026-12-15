#pragma once

#include <cmath>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "fogrescue/core/scene.hpp"
#include "fogrescue/core/time.hpp"

namespace fogrescue::core {

struct Pose2D
{
    double x_m = 0.0;
    double y_m = 0.0;
    double yaw_rad = 0.0;
};

/// Explicit PhysicalFrame -> VirtualFrame coordinate mapping (docs/03_WORLD.md).
/// The default is the identity mapping; official competition scale/offset is
/// intentionally not assumed.
struct PhysicalToVirtualTransform
{
    double scale = 1.0;
    double yaw_rad = 0.0;
    double offset_x_m = 0.0;
    double offset_y_m = 0.0;
};

inline auto map_physical_pose_to_virtual(Pose2D const& physical,
                                         PhysicalToVirtualTransform const& transform) noexcept
    -> Pose2D
{
    const double c = std::cos(transform.yaw_rad);
    const double s = std::sin(transform.yaw_rad);
    return Pose2D{transform.scale * (c * physical.x_m - s * physical.y_m) + transform.offset_x_m,
                  transform.scale * (s * physical.x_m + c * physical.y_m) + transform.offset_y_m,
                  physical.yaw_rad + transform.yaw_rad};
}

/// Runtime state overriding the static SceneDefinition placement for one entity.
/// `position_m` follows the scene convention (bottom-center reference point, Z up).
struct EntityRuntimeState
{
    std::string entity_id;
    Vec3 position_m{};
    double yaw_rad = 0.0;
    bool active = true;
};

/// Atomic entity-state update committed with a world snapshot.
struct EntityStateUpdate
{
    std::vector<EntityRuntimeState> physical_entities;
    std::vector<EntityRuntimeState> virtual_entities;
};

/// Authoritative physical world state (SI units: m, s, rad).
struct PhysicalState
{
    Pose2D vehicle_pose{};
    std::vector<EntityRuntimeState> entity_states;
};

/// Virtual competition-world state (task/entity layer; extended in W2).
struct VirtualState
{
    std::uint64_t mission_events_recorded = 0;
    std::vector<EntityRuntimeState> entity_states;
};

/// Competition / referee layer state.
struct CompetitionState
{
    std::uint64_t session_generation = 0;
};

/// Authoritative world state at one simulation instant.
/// Snapshots published to renderers/algorithms are shared as const values;
/// only the simulation session commits new revisions.
struct WorldState
{
    TimeNs simulation_time_ns = 0;
    std::uint64_t revision = 0;
    std::uint64_t session_generation = 0;
    std::shared_ptr<const SceneDefinition> scene;
    PhysicalState physical{};
    VirtualState virtual_world{};
    CompetitionState competition{};
};

using WorldSnapshot = std::shared_ptr<const WorldState>;

}  // namespace fogrescue::core
