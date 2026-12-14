#include "fogrescue/core/vehicle_camera.hpp"

#include <cmath>
#include <stdexcept>

namespace fogrescue::core {
namespace {

auto finite(double value) noexcept -> bool
{
    return std::isfinite(value);
}

}  // namespace

auto camera_pose_from_vehicle_pose(Pose2D const& vehicle_pose, VehicleCameraMount const& mount)
    -> CameraPose
{
    if (!finite(vehicle_pose.x_m) || !finite(vehicle_pose.y_m) || !finite(vehicle_pose.yaw_rad) ||
        !finite(mount.offset_forward_m) || !finite(mount.offset_left_m) ||
        !finite(mount.camera_height_m) || !finite(mount.look_ahead_m) ||
        !finite(mount.look_height_m)) {
        throw std::invalid_argument("vehicle camera pose/mount values must be finite");
    }
    if (!(mount.look_ahead_m > 0.0)) {
        throw std::invalid_argument("vehicle camera look_ahead_m must be positive");
    }
    const double cos_yaw = std::cos(vehicle_pose.yaw_rad);
    const double sin_yaw = std::sin(vehicle_pose.yaw_rad);
    const double camera_x =
        vehicle_pose.x_m + cos_yaw * mount.offset_forward_m - sin_yaw * mount.offset_left_m;
    const double camera_y =
        vehicle_pose.y_m + sin_yaw * mount.offset_forward_m + cos_yaw * mount.offset_left_m;
    Vec3 camera_position{camera_x, camera_y, mount.camera_height_m};
    Vec3 target{camera_x + cos_yaw * mount.look_ahead_m, camera_y + sin_yaw * mount.look_ahead_m,
                mount.look_height_m};
    return CameraPose::look_at(camera_position, target, Vec3{0.0, 0.0, 1.0});
}

}  // namespace fogrescue::core
