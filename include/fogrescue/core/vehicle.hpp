#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "fogrescue/core/command_channel.hpp"
#include "fogrescue/core/time.hpp"
#include "fogrescue/core/world.hpp"

namespace fogrescue::core {

/// Neutral vehicle interface boundary (docs/03_WORLD.md). Concrete calibrated
/// vehicle dynamics wait for confirmed parameters and real measurements (W6/A12).
class IVehicleModel
{
   public:
    virtual ~IVehicleModel() = default;
    virtual auto model_id() const noexcept -> std::string_view = 0;
    virtual auto calibration_status() const noexcept -> std::string_view = 0;
    virtual auto is_calibrated() const noexcept -> bool = 0;
    /// Called on runtime construction/reset to restore the initial pose/state.
    virtual void on_reset(Pose2D& pose) = 0;
    /// Advances the vehicle/projected pose for one fixed physics step.
    virtual void step(TimeNs time_ns, DurationNs dt_ns,
                      std::optional<AppliedCommand> const& active_command, Pose2D& pose) = 0;
    /// Optional JSON object describing explicitly uncalibrated test-model
    /// parameters for experiment manifests and offline re-simulation. This is
    /// never measurement/calibration data.
    virtual auto parameters_json() const -> std::string
    {
        return "{}";
    }
};

struct PoseWaypoint
{
    TimeNs time_ns = 0;
    Pose2D pose{};
};

/// Scripted/manual pose provider for projection and timing tests.
/// Not a vehicle dynamics model and not calibrated.
class TestPoseProvider : public IVehicleModel
{
   public:
    explicit TestPoseProvider(Pose2D initial_pose = {});

    /// Adds a scripted pose sample; waypoints are ordered by time_ns (stable for equal times).
    void add_waypoint(TimeNs time_ns, Pose2D pose);

    auto model_id() const noexcept -> std::string_view override;
    auto calibration_status() const noexcept -> std::string_view override;
    auto is_calibrated() const noexcept -> bool override;
    void on_reset(Pose2D& pose) override;
    void step(TimeNs time_ns, DurationNs dt_ns, std::optional<AppliedCommand> const& active_command,
              Pose2D& pose) override;

    auto initial_pose() const noexcept -> Pose2D const&;
    auto waypoints() const noexcept -> std::vector<PoseWaypoint> const&;
    auto pose_at(TimeNs time_ns) const noexcept -> Pose2D;

   private:
    Pose2D initial_pose_{};
    std::vector<PoseWaypoint> waypoints_;
};

struct TestVehicleStubConfig
{
    /// Experimental test-only translation scale; never a calibrated vehicle parameter.
    double test_speed_scale = 1.0;
};

/// Explicit non-physical command-chain test stub. It translates along the current
/// heading using effective speed * test_speed_scale * dt and ignores steering; it
/// is NOT a vehicle dynamics model and must not be used as real trajectory prediction.
class TestVehicleStub : public IVehicleModel
{
   public:
    explicit TestVehicleStub(TestVehicleStubConfig config = {}, Pose2D initial_pose = {});

    auto model_id() const noexcept -> std::string_view override;
    auto calibration_status() const noexcept -> std::string_view override;
    auto is_calibrated() const noexcept -> bool override;
    void on_reset(Pose2D& pose) override;
    void step(TimeNs time_ns, DurationNs dt_ns, std::optional<AppliedCommand> const& active_command,
              Pose2D& pose) override;

    auto config() const noexcept -> TestVehicleStubConfig const&;
    auto last_command() const noexcept -> std::optional<AppliedCommand> const&;
    auto initial_pose() const noexcept -> Pose2D const&;
    auto parameters_json() const -> std::string override;

   private:
    TestVehicleStubConfig config_;
    Pose2D initial_pose_{};
    std::optional<AppliedCommand> last_command_;
};

/// Parameters for the explicitly uncalibrated experimental kinematic bicycle
/// test model. No defaults are assumed for real vehicle dimensions: callers
/// must provide all three mandatory parameters explicitly. This model is for
/// steering/kinematics tests and replay research only; it is NOT a calibrated
/// or validated real-vehicle dynamics model.
struct ExperimentalKinematicVehicleConfig
{
    double wheelbase_m = 0.0;          ///< must be > 0 (explicit test parameter)
    double max_front_wheel_rad = 0.0;  ///< must be in (0, pi/2) (explicit test parameter)
    double max_speed_mps = 0.0;        ///< must be > 0 (explicit test parameter)
    /// Optional servo-shaft -> front-wheel rad mapping. When absent, commands
    /// with kServoShafRad produce zero steering rather than assuming a mapping.
    std::optional<double> servo_shaft_to_front_wheel_rad{};
};

/// Experimental kinematic bicycle (Ackermann-equivalent) test model.
///
/// - Supports kFrontWheelRad, optional servo-shaft mapping, and
///   kYawRateRadPerS (converted through the bicycle relation with clamping).
/// - Integrates exact circular-arc motion per step using a sample-and-hold
///   effective command; rejects non-finite values safely.
/// - model_id="ExperimentalKinematicVehicleModel",
///   calibration_status="UNCALIBRATED_EXPERIMENTAL_KINEMATIC_TEST_MODEL",
///   is_calibrated()==false. Must never be presented as real-vehicle prediction.
class ExperimentalKinematicVehicleModel : public IVehicleModel
{
   public:
    ExperimentalKinematicVehicleModel(ExperimentalKinematicVehicleConfig config,
                                      Pose2D initial_pose = {});

    auto model_id() const noexcept -> std::string_view override;
    auto calibration_status() const noexcept -> std::string_view override;
    auto is_calibrated() const noexcept -> bool override;
    void on_reset(Pose2D& pose) override;
    void step(TimeNs time_ns, DurationNs dt_ns, std::optional<AppliedCommand> const& active_command,
              Pose2D& pose) override;

    auto config() const noexcept -> ExperimentalKinematicVehicleConfig const&;
    auto initial_pose() const noexcept -> Pose2D const&;
    auto last_command() const noexcept -> std::optional<AppliedCommand> const&;
    auto applied_speed_mps() const noexcept -> double;
    auto applied_front_wheel_rad() const noexcept -> double;
    auto applied_yaw_rate_radps() const noexcept -> double;
    auto parameters_json() const -> std::string override;

   private:
    ExperimentalKinematicVehicleConfig config_;
    Pose2D initial_pose_{};
    std::optional<AppliedCommand> last_command_;
    double applied_speed_mps_ = 0.0;
    double applied_front_wheel_rad_ = 0.0;
    double applied_yaw_rate_radps_ = 0.0;
};

}  // namespace fogrescue::core
