#pragma once

#include "fogrescue/core/camera.hpp"
#include "fogrescue/core/world.hpp"

namespace fogrescue::core {

/// Externally parameterized vehicle-mounted camera geometry. Defaults only
/// reproduce the render PoC's front camera; they are NOT calibrated vehicle data.
struct VehicleCameraMount
{
    double offset_forward_m = 0.0;
    double offset_left_m = 0.0;
    double camera_height_m = 0.85;
    double look_ahead_m = 1.85;
    double look_height_m = 0.42;
};

/// Maps the authoritative vehicle pose to a world-space camera pose so rendering
/// and observation sampling follow the current world snapshot pose.
/// Throws std::invalid_argument for non-finite inputs or degenerate look targets.
auto camera_pose_from_vehicle_pose(Pose2D const& vehicle_pose, VehicleCameraMount const& mount = {})
    -> CameraPose;

}  // namespace fogrescue::core
