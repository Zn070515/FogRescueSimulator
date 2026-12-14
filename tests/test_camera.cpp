// Acceptance A06 support: pinhole projection conventions independent of display size.
#include <cmath>
#include <stdexcept>

#include "check.hpp"
#include "fogrescue/core/camera.hpp"

using fogrescue::core::CameraIntrinsics;
using fogrescue::core::CameraPose;
using fogrescue::core::PinholeCamera;
using fogrescue::core::Vec3;

namespace {

template <typename Fn>
bool throws_invalid_argument(Fn&& fn)
{
    try {
        fn();
        return false;
    } catch (std::invalid_argument const&) {
        return true;
    } catch (...) {
        return false;
    }
}

}  // namespace

int main()
{
    // Intrinsics from vertical FOV: 720x540, 60 deg -> fx = fy = 270 / tan(30 deg).
    const auto intrinsics = CameraIntrinsics::from_fov(720, 540, 60.0);
    FOGRE_CHECK(intrinsics.width == 720);
    FOGRE_CHECK(intrinsics.height == 540);
    FOGRE_CHECK_NEAR(intrinsics.cx, 360.0, 1e-12);
    FOGRE_CHECK_NEAR(intrinsics.cy, 270.0, 1e-12);
    const double expected_f = 270.0 / std::tan(30.0 * 3.14159265358979323846 / 180.0);
    FOGRE_CHECK_NEAR(intrinsics.fx, expected_f, 1e-9);
    FOGRE_CHECK_NEAR(intrinsics.fy, expected_f, 1e-9);

    // Invalid intrinsics / poses are rejected.
    FOGRE_CHECK(throws_invalid_argument([] { (void)CameraIntrinsics::from_fov(0, 540, 60.0); }));
    FOGRE_CHECK(throws_invalid_argument([] { (void)CameraIntrinsics::from_fov(720, 0, 60.0); }));
    FOGRE_CHECK(throws_invalid_argument([] { (void)CameraIntrinsics::from_fov(720, 540, 0.0); }));
    FOGRE_CHECK(throws_invalid_argument([] { (void)CameraIntrinsics::from_fov(720, 540, 180.0); }));
    FOGRE_CHECK(throws_invalid_argument([] {
        CameraIntrinsics bad;
        bad.width = 10;
        bad.height = 10;
        bad.fx = 0.0;
        bad.fy = 10.0;
        (void)PinholeCamera(bad, CameraPose{});
    }));
    FOGRE_CHECK(throws_invalid_argument(
        [] { (void)CameraPose::look_at(Vec3{0, 0, 0}, Vec3{0, 0, 0}, Vec3{0, 0, 1}); }));
    FOGRE_CHECK(throws_invalid_argument(
        [] { (void)CameraPose::look_at(Vec3{0, 0, 0}, Vec3{1, 0, 0}, Vec3{2, 0, 0}); }));

    // World convention: X/Y ground, Z up; camera at origin looking +X with up +Z.
    // Vehicle/camera right is -Y, so image u increases toward -Y; v increases downward.
    const CameraPose pose = CameraPose::look_at(Vec3{0, 0, 0}, Vec3{1, 0, 0}, Vec3{0, 0, 1});
    PinholeCamera camera(intrinsics, pose);

    const auto center = camera.project(Vec3{5.0, 0.0, 0.0});
    FOGRE_CHECK(center.in_front);
    FOGRE_CHECK(center.in_bounds);
    FOGRE_CHECK(center.within_depth_range);
    FOGRE_CHECK_NEAR(center.u_px, 360.0, 1e-9);
    FOGRE_CHECK_NEAR(center.v_px, 270.0, 1e-9);
    FOGRE_CHECK_NEAR(center.depth_m, 5.0, 1e-9);

    // Left in world (+Y) appears on the left of the image (smaller u).
    const auto left_point = camera.project(Vec3{5.0, 1.0, 0.0});
    FOGRE_CHECK(left_point.in_bounds);
    FOGRE_CHECK(left_point.u_px < center.u_px);
    FOGRE_CHECK_NEAR(left_point.u_px, 360.0 - expected_f * 0.2, 1e-9);
    FOGRE_CHECK_NEAR(left_point.v_px, 270.0, 1e-9);

    // Above ground (+Z) appears above image center (smaller v).
    const auto above_point = camera.project(Vec3{5.0, 0.0, 1.0});
    FOGRE_CHECK(above_point.in_bounds);
    FOGRE_CHECK(above_point.v_px < center.v_px);
    FOGRE_CHECK_NEAR(above_point.v_px, 270.0 - expected_f * 0.2, 1e-9);

    // Points behind the camera are not projected.
    const auto behind = camera.project(Vec3{-1.0, 0.0, 0.0});
    FOGRE_CHECK(!behind.in_front);
    FOGRE_CHECK(!behind.in_bounds);

    // Outside horizontal FOV / outside depth range.
    const auto far_side = camera.project(Vec3{1.0, 5.0, 0.0});
    FOGRE_CHECK(far_side.in_front);
    FOGRE_CHECK(!far_side.in_bounds);
    const auto too_close = camera.project(Vec3{0.01, 0.0, 0.0});
    FOGRE_CHECK(too_close.in_front);
    FOGRE_CHECK(!too_close.within_depth_range);
    const auto too_far = camera.project(Vec3{200.0, 0.0, 0.0});
    FOGRE_CHECK(too_far.in_front);
    FOGRE_CHECK(!too_far.within_depth_range);

    // Camera output is fixed by its own intrinsics/pose; nothing about a display window
    // enters the projection. Same world point always yields the same pixel.
    const PinholeCamera same_camera(
        intrinsics, CameraPose::look_at(Vec3{0, 0, 0}, Vec3{1, 0, 0}, Vec3{0, 0, 1}));
    const auto repeat = same_camera.project(Vec3{5.0, 1.0, 0.0});
    FOGRE_CHECK(repeat.u_px == left_point.u_px);
    FOGRE_CHECK(repeat.v_px == left_point.v_px);

    // Non-axis-aligned pose projection remains consistent with look_at basis.
    const CameraPose angled =
        CameraPose::look_at(Vec3{1.0, 1.0, 0.5}, Vec3{5.0, 1.0, 0.5}, Vec3{0, 0, 1});
    PinholeCamera angled_camera(intrinsics, angled);
    const auto looked = angled_camera.project(Vec3{5.0, 1.0, 0.5});
    FOGRE_CHECK(looked.in_front);
    FOGRE_CHECK_NEAR(looked.depth_m, 4.0, 1e-9);
    FOGRE_CHECK_NEAR(looked.u_px, 360.0, 1e-9);
    FOGRE_CHECK_NEAR(looked.v_px, 270.0, 1e-9);

    return fogrescue::test::summary("test_camera");
}
