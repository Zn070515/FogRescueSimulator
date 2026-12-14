#pragma once

#include <cstdint>
#include <memory>

#include "fogrescue/core/scene.hpp"
#include "fogrescue/core/time.hpp"

namespace fogrescue::core {

struct Pose2D
{
    double x_m = 0.0;
    double y_m = 0.0;
    double yaw_rad = 0.0;
};

/// Authoritative physical world state (SI units: m, s, rad).
struct PhysicalState
{
    Pose2D vehicle_pose{};
};

/// Virtual competition-world state (task/entity layer; extended in W2).
struct VirtualState
{
    std::uint64_t mission_events_recorded = 0;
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
