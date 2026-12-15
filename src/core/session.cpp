#include "fogrescue/core/session.hpp"

#include <memory>

namespace fogrescue::core {

SimulationSession::SimulationSession(SessionConfig config)
    : config_(config), clock_(config.physics_step_ns), rng_(config.master_seed, 1)
{
    state_.simulation_time_ns = clock_.now_ns();
    state_.scene = config_.scene;
    state_.revision = 0;
    state_.session_generation = generation_;
    state_.competition.session_generation = generation_;
    publish_snapshot();
}

auto SimulationSession::config() const noexcept -> const SessionConfig&
{
    return config_;
}

auto SimulationSession::now_ns() const noexcept -> TimeNs
{
    return clock_.now_ns();
}

auto SimulationSession::generation() const noexcept -> std::uint64_t
{
    return generation_;
}

auto SimulationSession::clock() noexcept -> SimClock&
{
    return clock_;
}

auto SimulationSession::clock() const noexcept -> const SimClock&
{
    return clock_;
}

auto SimulationSession::scheduler() noexcept -> EventScheduler&
{
    return scheduler_;
}

auto SimulationSession::scheduler() const noexcept -> const EventScheduler&
{
    return scheduler_;
}

auto SimulationSession::random_stream(std::string_view name) -> RandomStream&
{
    return rng_.random_stream(name);
}

auto SimulationSession::rng() noexcept -> RngRegistry&
{
    return rng_;
}

auto SimulationSession::rng() const noexcept -> RngRegistry const&
{
    return rng_;
}

void SimulationSession::pause() noexcept
{
    clock_.pause();
}

void SimulationSession::resume() noexcept
{
    clock_.resume();
}

auto SimulationSession::is_paused() const noexcept -> bool
{
    return clock_.is_paused();
}

auto SimulationSession::step_physics() -> bool
{
    if (!clock_.step()) {
        return false;
    }
    ++revision_;
    state_.simulation_time_ns = clock_.now_ns();
    state_.revision = revision_;
    state_.session_generation = generation_;
    state_.competition.session_generation = generation_;
    publish_snapshot();
    return true;
}

auto SimulationSession::step_physics_with_state(Pose2D vehicle_pose,
                                                std::uint64_t mission_events_recorded) -> bool
{
    EntityStateUpdate existing{state_.physical.entity_states, state_.virtual_world.entity_states};
    return step_physics_with_state(vehicle_pose, mission_events_recorded, existing);
}

auto SimulationSession::step_physics_with_state(Pose2D vehicle_pose,
                                                std::uint64_t mission_events_recorded,
                                                EntityStateUpdate const& entity_update) -> bool
{
    VirtualPoseContractState identity_pose;
    identity_pose.ground_truth_pose = vehicle_pose;
    return step_physics_with_state(vehicle_pose, mission_events_recorded, entity_update,
                                   identity_pose);
}

auto SimulationSession::step_physics_with_state(
    Pose2D vehicle_pose, std::uint64_t mission_events_recorded,
    EntityStateUpdate const& entity_update, VirtualPoseContractState const& virtual_vehicle_pose)
    -> bool
{
    if (!clock_.step()) {
        return false;
    }
    ++revision_;
    state_.simulation_time_ns = clock_.now_ns();
    state_.revision = revision_;
    state_.session_generation = generation_;
    state_.competition.session_generation = generation_;
    state_.physical.vehicle_pose = vehicle_pose;
    state_.virtual_world.mission_events_recorded = mission_events_recorded;
    state_.physical.entity_states = entity_update.physical_entities;
    state_.virtual_world.entity_states = entity_update.virtual_entities;
    state_.virtual_world.vehicle_pose = virtual_vehicle_pose;
    publish_snapshot();
    return true;
}

auto SimulationSession::process_due_events() -> EventScheduler::ProcessStats
{
    return scheduler_.process_due(clock_.now_ns(), config_.max_events_per_instant);
}

auto SimulationSession::current_snapshot() const noexcept -> WorldSnapshot
{
    return snapshot_;
}

void SimulationSession::set_vehicle_pose(Pose2D pose)
{
    state_.physical.vehicle_pose = pose;
    state_.virtual_world.vehicle_pose.ground_truth_pose = pose;
    ++revision_;
    state_.revision = revision_;
    publish_snapshot();
}

void SimulationSession::set_entity_states(EntityStateUpdate const& entity_update)
{
    state_.physical.entity_states = entity_update.physical_entities;
    state_.virtual_world.entity_states = entity_update.virtual_entities;
    ++revision_;
    state_.revision = revision_;
    publish_snapshot();
}

void SimulationSession::set_virtual_vehicle_pose(
    VirtualPoseContractState const& virtual_vehicle_pose)
{
    state_.virtual_world.vehicle_pose = virtual_vehicle_pose;
    ++revision_;
    state_.revision = revision_;
    publish_snapshot();
}

auto SimulationSession::accepts_generation(std::uint64_t generation) const noexcept -> bool
{
    return generation == generation_;
}

auto SimulationSession::reset(TimeNs start_ns) -> std::uint64_t
{
    ++generation_;
    clock_.reset(start_ns);
    scheduler_.clear();
    rng_.reset();
    revision_ = 0;
    state_ = WorldState{};
    state_.scene = config_.scene;
    state_.simulation_time_ns = start_ns;
    state_.revision = 0;
    state_.session_generation = generation_;
    state_.competition.session_generation = generation_;
    publish_snapshot();
    return generation_;
}

void SimulationSession::publish_snapshot()
{
    snapshot_ = std::make_shared<const WorldState>(state_);
}

}  // namespace fogrescue::core
