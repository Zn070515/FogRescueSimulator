#include "fogrescue/core/vehicle.hpp"

#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <utility>

namespace fogrescue::core {
namespace {

auto finite_pose(Pose2D const& pose) noexcept -> bool
{
    return std::isfinite(pose.x_m) && std::isfinite(pose.y_m) && std::isfinite(pose.yaw_rad);
}

}  // namespace

TestPoseProvider::TestPoseProvider(Pose2D initial_pose) : initial_pose_(initial_pose)
{
    if (!finite_pose(initial_pose_)) {
        throw std::invalid_argument("TestPoseProvider initial pose must be finite");
    }
}

void TestPoseProvider::add_waypoint(TimeNs time_ns, Pose2D pose)
{
    if (time_ns < 0) {
        throw std::invalid_argument("waypoint time_ns must be non-negative");
    }
    if (!finite_pose(pose)) {
        throw std::invalid_argument("waypoint pose must be finite");
    }
    PoseWaypoint waypoint;
    waypoint.time_ns = time_ns;
    waypoint.pose = pose;
    waypoints_.push_back(waypoint);
    std::stable_sort(
        waypoints_.begin(), waypoints_.end(),
        [](PoseWaypoint const& a, PoseWaypoint const& b) { return a.time_ns < b.time_ns; });
}

auto TestPoseProvider::model_id() const noexcept -> std::string_view
{
    return "TestPoseProvider";
}

auto TestPoseProvider::calibration_status() const noexcept -> std::string_view
{
    return "UNCALIBRATED_TEST_POSE_PROVIDER";
}

auto TestPoseProvider::is_calibrated() const noexcept -> bool
{
    return false;
}

void TestPoseProvider::on_reset(Pose2D& pose)
{
    pose = initial_pose_;
}

void TestPoseProvider::step(TimeNs time_ns, DurationNs, std::optional<AppliedCommand> const&,
                            Pose2D& pose)
{
    pose = pose_at(time_ns);
}

auto TestPoseProvider::initial_pose() const noexcept -> Pose2D const&
{
    return initial_pose_;
}

auto TestPoseProvider::waypoints() const noexcept -> std::vector<PoseWaypoint> const&
{
    return waypoints_;
}

auto TestPoseProvider::pose_at(TimeNs time_ns) const noexcept -> Pose2D
{
    if (waypoints_.empty() || time_ns < waypoints_.front().time_ns) {
        return initial_pose_;
    }
    auto upper = std::upper_bound(
        waypoints_.begin(), waypoints_.end(), time_ns,
        [](TimeNs value, PoseWaypoint const& waypoint) { return value < waypoint.time_ns; });
    if (upper == waypoints_.begin()) {
        return initial_pose_;
    }
    --upper;
    return upper->pose;
}

TestVehicleStub::TestVehicleStub(TestVehicleStubConfig config, Pose2D initial_pose)
    : config_(config), initial_pose_(initial_pose)
{
    if (!std::isfinite(config_.test_speed_scale)) {
        throw std::invalid_argument("TestVehicleStub test_speed_scale must be finite");
    }
    if (!finite_pose(initial_pose_)) {
        throw std::invalid_argument("TestVehicleStub initial pose must be finite");
    }
}

auto TestVehicleStub::model_id() const noexcept -> std::string_view
{
    return "TestVehicleStub";
}

auto TestVehicleStub::calibration_status() const noexcept -> std::string_view
{
    return "UNCALIBRATED_NON_PHYSICAL_TEST_STUB";
}

auto TestVehicleStub::is_calibrated() const noexcept -> bool
{
    return false;
}

void TestVehicleStub::on_reset(Pose2D& pose)
{
    pose = initial_pose_;
    last_command_.reset();
}

void TestVehicleStub::step(TimeNs, DurationNs dt_ns,
                           std::optional<AppliedCommand> const& active_command, Pose2D& pose)
{
    if (!finite_pose(pose)) {
        return;
    }
    if (active_command) {
        if (!std::isfinite(active_command->effective_speed_mps) ||
            !std::isfinite(active_command->effective_steering_value)) {
            return;
        }
        last_command_ = active_command;
    }
    if (!last_command_ || dt_ns <= 0) {
        return;
    }
    const double seconds = static_cast<double>(dt_ns) / static_cast<double>(kNsPerSecond);
    const double distance = last_command_->effective_speed_mps * config_.test_speed_scale * seconds;
    const double next_x = pose.x_m + std::cos(pose.yaw_rad) * distance;
    const double next_y = pose.y_m + std::sin(pose.yaw_rad) * distance;
    if (!std::isfinite(next_x) || !std::isfinite(next_y)) {
        return;
    }
    pose.x_m = next_x;
    pose.y_m = next_y;
}

auto TestVehicleStub::config() const noexcept -> TestVehicleStubConfig const&
{
    return config_;
}

auto TestVehicleStub::last_command() const noexcept -> std::optional<AppliedCommand> const&
{
    return last_command_;
}

auto TestVehicleStub::initial_pose() const noexcept -> Pose2D const&
{
    return initial_pose_;
}

}  // namespace fogrescue::core
