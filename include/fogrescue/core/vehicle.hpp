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

   private:
    TestVehicleStubConfig config_;
    Pose2D initial_pose_{};
    std::optional<AppliedCommand> last_command_;
};

}  // namespace fogrescue::core
