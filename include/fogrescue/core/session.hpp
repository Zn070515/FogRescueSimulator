#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

#include "fogrescue/core/event_scheduler.hpp"
#include "fogrescue/core/random.hpp"
#include "fogrescue/core/time.hpp"
#include "fogrescue/core/world.hpp"

namespace fogrescue::core {

struct SessionConfig
{
    DurationNs physics_step_ns = kDefaultPhysicsStepNs;
    std::uint64_t master_seed = 0;
    std::size_t max_events_per_instant = 1024;
    std::shared_ptr<const SceneDefinition> scene;
};

/// Owns the simulation clock, event scheduler, named RNG registry and
/// authoritative world snapshot for one run session.
class SimulationSession
{
   public:
    explicit SimulationSession(SessionConfig config = {});

    auto config() const noexcept -> const SessionConfig&;
    auto now_ns() const noexcept -> TimeNs;
    auto generation() const noexcept -> std::uint64_t;

    auto clock() noexcept -> SimClock&;
    auto clock() const noexcept -> const SimClock&;
    auto scheduler() noexcept -> EventScheduler&;
    auto scheduler() const noexcept -> const EventScheduler&;

    /// Returns the named RNG stream owned by this session.
    auto random_stream(std::string_view name) -> RandomStream&;
    auto rng() noexcept -> RngRegistry&;
    auto rng() const noexcept -> RngRegistry const&;

    void pause() noexcept;
    void resume() noexcept;
    auto is_paused() const noexcept -> bool;

    /// Advances one fixed physics step unless paused, committing a new immutable snapshot.
    auto step_physics() -> bool;

    /// Advances one fixed physics step and atomically commits the vehicle pose and
    /// mission event count into the authoritative state/snapshot.
    auto step_physics_with_state(Pose2D vehicle_pose, std::uint64_t mission_events_recorded)
        -> bool;

    /// Advances one fixed physics step and atomically commits vehicle pose,
    /// mission event count and runtime entity states into the snapshot.
    auto step_physics_with_state(Pose2D vehicle_pose, std::uint64_t mission_events_recorded,
                                 EntityStateUpdate const& entity_update) -> bool;

    /// Advances one fixed physics step and atomically commits physical vehicle
    /// pose, mission count, entity states and the virtual-frame vehicle pose
    /// contract (Virtual Ground Truth + Virtual Observed Pose).
    auto step_physics_with_state(Pose2D vehicle_pose, std::uint64_t mission_events_recorded,
                                 EntityStateUpdate const& entity_update,
                                 VirtualPoseContractState const& virtual_vehicle_pose) -> bool;

    /// Processes scheduler events due at the current simulation time.
    auto process_due_events() -> EventScheduler::ProcessStats;

    /// Latest committed immutable world snapshot (never null).
    auto current_snapshot() const noexcept -> WorldSnapshot;

    /// Commits a vehicle/projected pose into the authoritative physical state and
    /// publishes a new immutable snapshot (used by runtime vehicle adapters).
    void set_vehicle_pose(Pose2D pose);

    /// Commits runtime entity states into the snapshot without stepping time.
    void set_entity_states(EntityStateUpdate const& entity_update);

    /// Commits the virtual-frame pose contract without stepping time.
    void set_virtual_vehicle_pose(VirtualPoseContractState const& virtual_vehicle_pose);

    /// Rejects results/commands produced in a previous session generation.
    auto accepts_generation(std::uint64_t generation) const noexcept -> bool;

    /// Starts a new session generation: clock to start_ns, scheduler and RNG streams
    /// cleared, world snapshot/revision reset, unpaused. Returns the new generation.
    auto reset(TimeNs start_ns = 0) -> std::uint64_t;

   private:
    void publish_snapshot();

    SessionConfig config_;
    SimClock clock_;
    EventScheduler scheduler_;
    RngRegistry rng_;
    std::uint64_t generation_ = 1;
    std::uint64_t revision_ = 0;
    WorldState state_;
    WorldSnapshot snapshot_;
};

}  // namespace fogrescue::core
