#include "fogrescue/core/vehicle.hpp"

#include <algorithm>
#include <cmath>
#include <nlohmann/json.hpp>
#include <stdexcept>
#include <utility>

namespace fogrescue::core {
namespace {

constexpr double kPi = 3.14159265358979323846;

auto finite_pose(Pose2D const& pose) noexcept -> bool
{
    return std::isfinite(pose.x_m) && std::isfinite(pose.y_m) && std::isfinite(pose.yaw_rad);
}

auto finite_positive(double value) noexcept -> bool
{
    return std::isfinite(value) && value > 0.0;
}

auto clamp_symmetric(double value, double limit) noexcept -> double
{
    return std::clamp(value, -limit, limit);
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

auto TestVehicleStub::parameters_json() const -> std::string
{
    nlohmann::json parameters = nlohmann::json::object();
    parameters["kind"] = "test_vehicle_stub";
    parameters["uncalibrated"] = true;
    parameters["test_speed_scale"] = config_.test_speed_scale;
    return parameters.dump();
}

ExperimentalKinematicVehicleModel::ExperimentalKinematicVehicleModel(
    ExperimentalKinematicVehicleConfig config, Pose2D initial_pose)
    : config_(config), initial_pose_(initial_pose)
{
    if (!finite_positive(config_.wheelbase_m)) {
        throw std::invalid_argument(
            "ExperimentalKinematicVehicleModel wheelbase_m must be explicitly configured and > 0");
    }
    if (!finite_positive(config_.max_front_wheel_rad) ||
        !(config_.max_front_wheel_rad < kPi * 0.5 - 1e-3)) {
        throw std::invalid_argument(
            "ExperimentalKinematicVehicleModel max_front_wheel_rad must be in (0, pi/2)");
    }
    if (!finite_positive(config_.max_speed_mps)) {
        throw std::invalid_argument(
            "ExperimentalKinematicVehicleModel max_speed_mps must be explicitly configured and > "
            "0");
    }
    if (config_.servo_shaft_to_front_wheel_rad.has_value() &&
        !finite_positive(*config_.servo_shaft_to_front_wheel_rad)) {
        throw std::invalid_argument(
            "ExperimentalKinematicVehicleModel servo mapping must be finite and > 0 when present");
    }
    if (!finite_pose(initial_pose_)) {
        throw std::invalid_argument(
            "ExperimentalKinematicVehicleModel initial pose must be finite");
    }
}

auto ExperimentalKinematicVehicleModel::model_id() const noexcept -> std::string_view
{
    return "ExperimentalKinematicVehicleModel";
}

auto ExperimentalKinematicVehicleModel::calibration_status() const noexcept -> std::string_view
{
    return "UNCALIBRATED_EXPERIMENTAL_KINEMATIC_TEST_MODEL";
}

auto ExperimentalKinematicVehicleModel::is_calibrated() const noexcept -> bool
{
    return false;
}

void ExperimentalKinematicVehicleModel::on_reset(Pose2D& pose)
{
    pose = initial_pose_;
    last_command_.reset();
    applied_speed_mps_ = 0.0;
    applied_front_wheel_rad_ = 0.0;
    applied_yaw_rate_radps_ = 0.0;
}

void ExperimentalKinematicVehicleModel::step(TimeNs, DurationNs dt_ns,
                                             std::optional<AppliedCommand> const& active_command,
                                             Pose2D& pose)
{
    if (!finite_pose(pose)) {
        return;
    }
    if (active_command.has_value()) {
        if (!std::isfinite(active_command->effective_speed_mps) ||
            !std::isfinite(active_command->effective_steering_value)) {
            return;
        }
        last_command_ = active_command;
    }
    if (!last_command_.has_value() || dt_ns <= 0) {
        return;
    }
    const double seconds = static_cast<double>(dt_ns) / static_cast<double>(kNsPerSecond);
    if (!finite_positive(seconds)) {
        return;
    }

    const double speed = clamp_symmetric(last_command_->effective_speed_mps, config_.max_speed_mps);
    const double steering_value = last_command_->effective_steering_value;
    double front_wheel_rad = 0.0;
    double yaw_rate_radps = 0.0;
    switch (last_command_->steering_kind) {
        case SteeringKind::kFrontWheelRad:
            front_wheel_rad = clamp_symmetric(steering_value, config_.max_front_wheel_rad);
            yaw_rate_radps = speed * std::tan(front_wheel_rad) / config_.wheelbase_m;
            break;
        case SteeringKind::kServoShafRad:
            if (config_.servo_shaft_to_front_wheel_rad.has_value()) {
                front_wheel_rad =
                    clamp_symmetric(steering_value * *config_.servo_shaft_to_front_wheel_rad,
                                    config_.max_front_wheel_rad);
                yaw_rate_radps = speed * std::tan(front_wheel_rad) / config_.wheelbase_m;
            }
            break;
        case SteeringKind::kYawRateRadPerS: {
            const double max_yaw_rate =
                config_.max_speed_mps * std::tan(config_.max_front_wheel_rad) / config_.wheelbase_m;
            const double requested = clamp_symmetric(steering_value, max_yaw_rate);
            if (std::fabs(speed) > 1e-9) {
                front_wheel_rad =
                    clamp_symmetric(std::atan(requested * config_.wheelbase_m / speed),
                                    config_.max_front_wheel_rad);
                yaw_rate_radps = speed * std::tan(front_wheel_rad) / config_.wheelbase_m;
            }
            break;
        }
    }
    if (!std::isfinite(speed) || !std::isfinite(front_wheel_rad) ||
        !std::isfinite(yaw_rate_radps)) {
        return;
    }

    const double yaw = pose.yaw_rad;
    double next_x = pose.x_m;
    double next_y = pose.y_m;
    double next_yaw = yaw;
    if (std::fabs(yaw_rate_radps) <= 1e-12) {
        next_x += speed * std::cos(yaw) * seconds;
        next_y += speed * std::sin(yaw) * seconds;
    } else {
        next_yaw = yaw + yaw_rate_radps * seconds;
        const double ratio = speed / yaw_rate_radps;
        next_x += ratio * (std::sin(next_yaw) - std::sin(yaw));
        next_y += ratio * (std::cos(yaw) - std::cos(next_yaw));
    }
    if (!std::isfinite(next_x) || !std::isfinite(next_y) || !std::isfinite(next_yaw)) {
        return;
    }
    pose.x_m = next_x;
    pose.y_m = next_y;
    pose.yaw_rad = next_yaw;
    applied_speed_mps_ = speed;
    applied_front_wheel_rad_ = front_wheel_rad;
    applied_yaw_rate_radps_ = yaw_rate_radps;
}

auto ExperimentalKinematicVehicleModel::config() const noexcept
    -> ExperimentalKinematicVehicleConfig const&
{
    return config_;
}

auto ExperimentalKinematicVehicleModel::initial_pose() const noexcept -> Pose2D const&
{
    return initial_pose_;
}

auto ExperimentalKinematicVehicleModel::last_command() const noexcept
    -> std::optional<AppliedCommand> const&
{
    return last_command_;
}

auto ExperimentalKinematicVehicleModel::applied_speed_mps() const noexcept -> double
{
    return applied_speed_mps_;
}

auto ExperimentalKinematicVehicleModel::applied_front_wheel_rad() const noexcept -> double
{
    return applied_front_wheel_rad_;
}

auto ExperimentalKinematicVehicleModel::applied_yaw_rate_radps() const noexcept -> double
{
    return applied_yaw_rate_radps_;
}

auto ExperimentalKinematicVehicleModel::parameters_json() const -> std::string
{
    nlohmann::json parameters = nlohmann::json::object();
    parameters["kind"] = "experimental_kinematic_bicycle";
    parameters["uncalibrated"] = true;
    parameters["wheelbase_m"] = config_.wheelbase_m;
    parameters["max_front_wheel_rad"] = config_.max_front_wheel_rad;
    parameters["max_speed_mps"] = config_.max_speed_mps;
    if (config_.servo_shaft_to_front_wheel_rad.has_value()) {
        parameters["servo_shaft_to_front_wheel_rad"] = *config_.servo_shaft_to_front_wheel_rad;
    } else {
        parameters["servo_shaft_to_front_wheel_rad"] = nullptr;
    }
    return parameters.dump();
}

}  // namespace fogrescue::core
