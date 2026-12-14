#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "fogrescue/core/command_channel.hpp"
#include "fogrescue/core/observation.hpp"
#include "fogrescue/core/observation_pipeline.hpp"
#include "fogrescue/core/scene.hpp"
#include "fogrescue/core/session.hpp"
#include "fogrescue/core/world.hpp"

namespace fogrescue::core {

enum class AlgorithmStatus : std::uint8_t {
    kOk = 0,
    kError = 1,
};

/// Command intent returned by an algorithm; the runtime fills timestamps,
/// sequence numbers and session generation before command-channel delivery.
struct AlgorithmCommandIntent
{
    double speed_mps = 0.0;
    SteeringKind steering_kind = SteeringKind::kFrontWheelRad;
    double steering_value = 0.0;
};

struct AlgorithmResult
{
    AlgorithmStatus status = AlgorithmStatus::kOk;
    std::optional<AlgorithmCommandIntent> command;
    DebugOutput debug;
};

/// In-process algorithm lifecycle (docs/05_INTEGRATION.md).
/// Algorithms receive only observations and simulation time; initialization does
/// not expose the scene definition or any world ground truth. Algorithm-specific
/// configuration belongs to the implementation itself (e.g. constructor/config file).
/// Implementations must not rely on exceptions crossing the runtime boundary;
/// SimulationRuntime catches any exception from these callbacks and records it.
class IAlgorithm
{
   public:
    virtual ~IAlgorithm() = default;
    virtual auto on_init() -> AlgorithmStatus = 0;
    virtual auto on_step(ObservationBundle const& observation, TimeNs sim_time_ns)
        -> AlgorithmResult = 0;
    virtual auto on_reset() -> void = 0;
    virtual auto on_shutdown() -> void = 0;
};

struct RuntimeConfig
{
    SessionConfig session{};
    ObservationPipelineConfig observation{};
    CommandChannelConfig command{};
};

/// Wires the fixed-step session clock, observation delivery pipeline,
/// algorithm lifecycle, command perturbation channel and immutable snapshots.
/// The referenced algorithm object must outlive the SimulationRuntime.
///
/// Execution mode: algorithms are invoked synchronously inside step_physics()
/// as a deterministic in-process experiment runner. Blocking algorithm work
/// therefore pauses simulation progress; asynchronous workers and target-timing
/// delivery are planned separately and are not implemented yet.
class SimulationRuntime
{
   public:
    SimulationRuntime(RuntimeConfig config, IAlgorithm& algorithm);
    ~SimulationRuntime();

    SimulationRuntime(SimulationRuntime const&) = delete;
    auto operator=(SimulationRuntime const&) -> SimulationRuntime& = delete;

    auto now_ns() const noexcept -> TimeNs;
    auto generation() const noexcept -> std::uint64_t;
    auto is_paused() const noexcept -> bool;
    void pause() noexcept;
    void resume() noexcept;
    auto current_snapshot() const noexcept -> WorldSnapshot;

    auto is_healthy() const noexcept -> bool;
    auto error_count() const noexcept -> std::size_t;
    auto last_error() const -> std::string;

    /// Submits a rendered Frame (capture_time_ns drives observation delay/jitter).
    auto submit_frame(Frame const& frame) -> FrameSubmissionResult;

    /// Adapts one fixed physics step: advance time, deliver due observations to
    /// the algorithm, then collect effective delayed/noisy commands.
    auto step_physics() -> bool;

    /// Executes whole physics steps with next step timestamp <= target_ns.
    auto advance_to(TimeNs target_ns) -> std::int64_t;

    /// Starts a new session generation: resets algorithm, clock, scheduler, RNG,
    /// pipelines and all runtime logs.
    void reset(TimeNs start_ns = 0);

    auto delivered_observations() const noexcept -> std::vector<DeliveredObservation> const&;
    auto debug_outputs() const noexcept -> std::vector<DebugOutput> const&;
    auto effective_commands() const noexcept -> std::vector<AppliedCommand> const&;
    auto submitted_command_count() const noexcept -> std::uint64_t;

   private:
    void rebuild_io();
    void submit_command(AlgorithmCommandIntent const& intent, TimeNs issued_time_ns);
    void record_error(std::string message);

    RuntimeConfig config_;
    IAlgorithm* algorithm_ = nullptr;
    SimulationSession session_;
    std::unique_ptr<ObservationPipeline> observation_pipeline_;
    std::unique_ptr<CommandChannel> command_channel_;
    std::vector<DeliveredObservation> delivered_observations_;
    std::vector<DebugOutput> debug_outputs_;
    std::vector<AppliedCommand> effective_commands_;
    std::vector<std::string> errors_;
    std::uint64_t submitted_command_count_ = 0;
    std::uint64_t next_command_sequence_ = 1;
    bool init_failed_ = false;
    bool shutdown_called_ = false;
};

}  // namespace fogrescue::core
