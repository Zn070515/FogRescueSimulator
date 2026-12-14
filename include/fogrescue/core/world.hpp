#pragma once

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
