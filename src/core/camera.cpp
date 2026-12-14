#include "fogrescue/core/camera.hpp"

#include <cmath>
#include <stdexcept>

namespace fogrescue::core {
namespace {

constexpr double kPi = 3.14159265358979323846;

auto length(Vec3 v) noexcept -> double
{
    return std::sqrt(dot(v, v));
}

auto normalized(Vec3 v) -> Vec3
{
    const double len = length(v);
    if (!(len > 1e-12) || !std::isfinite(len)) {
        throw std::invalid_argument("vector must be finite and non-zero");
    }
    return Vec3{v.x / len, v.y / len, v.z / len};
}

auto is_finite_vec(Vec3 v) noexcept -> bool
{
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

}  // namespace

auto dot(Vec3 a, Vec3 b) noexcept -> double
{
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

auto cross(Vec3 a, Vec3 b) noexcept -> Vec3
{
    return Vec3{a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}

auto CameraIntrinsics::from_fov(int width, int height, double vertical_fov_deg, double near_m,
                                double far_m) -> CameraIntrinsics
{
    if (width <= 0 || height <= 0) {
        throw std::invalid_argument("camera width and height must be positive");
    }
    if (!std::isfinite(vertical_fov_deg) || vertical_fov_deg <= 0.0 || vertical_fov_deg >= 180.0) {
        throw std::invalid_argument("vertical FOV must be in (0, 180) degrees");
    }
    if (!std::isfinite(near_m) || !std::isfinite(far_m) || near_m <= 0.0 || far_m <= near_m) {
        throw std::invalid_argument("camera depth range must satisfy 0 < near < far");
    }
    const double half_fov_rad = 0.5 * vertical_fov_deg * kPi / 180.0;
    const double f = (0.5 * static_cast<double>(height)) / std::tan(half_fov_rad);
    if (!std::isfinite(f) || f <= 0.0) {
        throw std::invalid_argument("invalid focal length derived from FOV");
    }
    CameraIntrinsics result;
    result.width = width;
    result.height = height;
    result.fx = f;
    result.fy = f;
    result.cx = 0.5 * static_cast<double>(width);
    result.cy = 0.5 * static_cast<double>(height);
    result.near_m = near_m;
    result.far_m = far_m;
    return result;
}

auto CameraPose::look_at(Vec3 position_m, Vec3 target_m, Vec3 up_hint) -> CameraPose
{
    if (!is_finite_vec(position_m) || !is_finite_vec(target_m) || !is_finite_vec(up_hint)) {
        throw std::invalid_argument("camera pose vectors must be finite");
    }
    const Vec3 direction =
        Vec3{target_m.x - position_m.x, target_m.y - position_m.y, target_m.z - position_m.z};
    const double dir_len = length(direction);
    if (!(dir_len > 1e-12)) {
        throw std::invalid_argument("look_at target must differ from position");
    }
    const Vec3 forward = Vec3{direction.x / dir_len, direction.y / dir_len, direction.z / dir_len};
    const Vec3 right_vec = cross(forward, up_hint);
    if (!(length(right_vec) > 1e-12)) {
        throw std::invalid_argument("look_at up hint must not be parallel to view direction");
    }
    CameraPose pose;
    pose.position_m = position_m;
    pose.forward = forward;
    pose.up = up_hint;
    return pose;
}

PinholeCamera::PinholeCamera(CameraIntrinsics intrinsics, CameraPose pose)
    : intrinsics_(intrinsics), pose_(pose)
{
    if (intrinsics_.width <= 0 || intrinsics_.height <= 0) {
        throw std::invalid_argument("camera width and height must be positive");
    }
    if (!std::isfinite(intrinsics_.fx) || !std::isfinite(intrinsics_.fy) || intrinsics_.fx <= 0.0 ||
        intrinsics_.fy <= 0.0) {
        throw std::invalid_argument("camera focal lengths must be finite and positive");
    }
    if (!std::isfinite(intrinsics_.cx) || !std::isfinite(intrinsics_.cy)) {
        throw std::invalid_argument("camera principal point must be finite");
    }
    if (!std::isfinite(intrinsics_.near_m) || !std::isfinite(intrinsics_.far_m) ||
        intrinsics_.near_m <= 0.0 || intrinsics_.far_m <= intrinsics_.near_m) {
        throw std::invalid_argument("camera depth range must satisfy 0 < near < far");
    }
    if (!is_finite_vec(pose_.position_m) || !is_finite_vec(pose_.forward) ||
        !is_finite_vec(pose_.up)) {
        throw std::invalid_argument("camera pose vectors must be finite");
    }

    pose_.forward = normalized(pose_.forward);
    const Vec3 right_vec = cross(pose_.forward, pose_.up);
    if (!(length(right_vec) > 1e-12)) {
        throw std::invalid_argument("camera up must not be parallel to forward");
    }
    right_ = normalized(right_vec);
    // Re-orthogonalise up so the basis is right-handed and orthonormal.
    pose_.up = normalized(cross(right_, pose_.forward));
}

auto PinholeCamera::project(Vec3 world_point_m) const noexcept -> ProjectedPoint
{
    ProjectedPoint out;
    const Vec3 offset{world_point_m.x - pose_.position_m.x, world_point_m.y - pose_.position_m.y,
                      world_point_m.z - pose_.position_m.z};
    const double depth = dot(offset, pose_.forward);
    out.depth_m = depth;
    out.in_front = depth > 0.0;
    out.within_depth_range =
        out.in_front && depth >= intrinsics_.near_m && depth <= intrinsics_.far_m;
    if (!out.in_front) {
        return out;
    }
    const double x_camera = dot(offset, right_);
    const double y_camera = dot(offset, pose_.up);
    out.u_px = intrinsics_.cx + intrinsics_.fx * (x_camera / depth);
    out.v_px = intrinsics_.cy - intrinsics_.fy * (y_camera / depth);
    out.in_bounds = out.u_px >= 0.0 && out.u_px < static_cast<double>(intrinsics_.width) &&
                    out.v_px >= 0.0 && out.v_px < static_cast<double>(intrinsics_.height);
    return out;
}

auto PinholeCamera::intrinsics() const noexcept -> CameraIntrinsics const&
{
    return intrinsics_;
}

auto PinholeCamera::pose() const noexcept -> CameraPose const&
{
    return pose_;
}

}  // namespace fogrescue::core
