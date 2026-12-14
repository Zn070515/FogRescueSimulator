#pragma once

namespace fogrescue::core {

/// World coordinates: X/Y ground plane, Z up (metres). SI units throughout.
struct Vec3
{
    double x = 0.0;
    double y = 0.0;
    double z = 0.0;
};

auto dot(Vec3 a, Vec3 b) noexcept -> double;
auto cross(Vec3 a, Vec3 b) noexcept -> Vec3;

/// Pinhole camera intrinsics in fixed camera output pixels.
/// Image coordinates: u right, v down; origin at pixel corner convention
/// where the principal point defaults to (width/2, height/2).
struct CameraIntrinsics
{
    int width = 0;
    int height = 0;
    double fx = 0.0;
    double fy = 0.0;
    double cx = 0.0;
    double cy = 0.0;
    double near_m = 0.05;
    double far_m = 100.0;

    /// Builds intrinsics with square pixels from a vertical field of view in degrees.
    /// Throws std::invalid_argument for invalid dimensions/FOV/depth range.
    static auto from_fov(int width, int height, double vertical_fov_deg, double near_m = 0.05,
                         double far_m = 100.0) -> CameraIntrinsics;
};

/// Camera pose in world coordinates. `forward` and `up` are normalised by
/// PinholeCamera; for Z-up worlds the default up is +Z.
struct CameraPose
{
    Vec3 position_m{};
    Vec3 forward{1.0, 0.0, 0.0};
    Vec3 up{0.0, 0.0, 1.0};

    /// Looks from position_m toward target_m with the given up hint.
    /// Throws std::invalid_argument for zero direction or parallel up hint.
    static auto look_at(Vec3 position_m, Vec3 target_m, Vec3 up_hint) -> CameraPose;
};

struct ProjectedPoint
{
    double u_px = 0.0;
    double v_px = 0.0;
    double depth_m = 0.0;
    bool in_front = false;
    bool in_bounds = false;
    bool within_depth_range = false;
};

/// Virtual pinhole camera. Output depends only on intrinsics and pose, never on
/// any display/window size.
class PinholeCamera
{
   public:
    PinholeCamera(CameraIntrinsics intrinsics, CameraPose pose);

    auto project(Vec3 world_point_m) const noexcept -> ProjectedPoint;
    auto intrinsics() const noexcept -> CameraIntrinsics const&;
    auto pose() const noexcept -> CameraPose const&;

   private:
    CameraIntrinsics intrinsics_;
    CameraPose pose_;
    Vec3 right_{};
};

}  // namespace fogrescue::core
