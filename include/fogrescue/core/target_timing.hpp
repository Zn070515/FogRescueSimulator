#pragma once

#include <array>
#include <cstdint>
#include <deque>
#include <optional>
#include <string>
#include <vector>

#include "fogrescue/core/observation.hpp"
#include "fogrescue/core/time.hpp"

namespace fogrescue::core {

/// Experimental target-compute timing mode for competition-chip algorithm
/// service budgets. Values are engineering assumptions, not measured LoongArch
/// microarchitecture or performance data.
enum class TargetTimingMode : std::uint8_t {
    /// Call the algorithm immediately on observation arrival, then delay/drop
    /// only the result through a serial target service queue. Suitable for
    /// stateless result-latency experiments only.
    kResultLatency = 1,
    /// Model the target chip execution service: observations wait in a bounded
    /// latest-wins queue and the stateful algorithm is called only when the
    /// simulated target grants CPU service. Dropped pending observations never
    /// invoke the algorithm.
    kExecutionService = 2,
};

enum class TargetLateResultPolicy : std::uint8_t {
    /// Deliver a result even after its deadline/target budget was missed (legacy).
    kApply = 1,
    /// Drop results whose deadline or target budget was missed.
    kDrop = 2,
};

struct TargetTimingConfig
{
    bool enabled = false;
    /// Default simulated target processing time (must be > 0 when enabled).
    DurationNs service_time_ns = 0;
    /// Optional per-task-kind service-time overrides (FRS-45). 0 inherits
    /// service_time_ns; positive values must be > 0. Engineering assumptions,
    /// not measured LoongArch performance data.
    DurationNs observation_service_time_ns = 0;
    DurationNs decision_service_time_ns = 0;
    DurationNs control_service_time_ns = 0;
    DurationNs emergency_service_time_ns = 0;
    /// When true, a wall-clock execution longer than the task's effective
    /// service time is recorded as a deadline miss. Never causes early delivery.
    bool realtime = false;
    /// Execution-service emulation is the default (FRS-25); result-latency emulation
    /// remains available as an explicit experimental mode.
    TargetTimingMode mode = TargetTimingMode::kExecutionService;
    /// Whether a late/deadline-missed result is applied or dropped (FRS-45).
    TargetLateResultPolicy late_result_policy = TargetLateResultPolicy::kApply;
    /// Optional target chip reference profile id (e.g. "loongson_2k0300" /
    /// "loongson_2k0301", ADR-051). Empty keeps the legacy unspecified-target
    /// behaviour. The chip model only validates/resolves timing metadata and
    /// scales explicit service times by CPU frequency; it is not a
    /// cycle-accurate microarchitecture simulation.
    std::string target_chip;
    /// Effective target CPU frequency; 0 resolves to the chip profile max
    /// frequency when `target_chip` is set.
    std::uint64_t effective_frequency_hz = 0;
    /// Frequency at which configured service times were measured/estimated;
    /// 0 means same as effective (no scaling). Non-zero differing values scale
    /// every positive service time by ceil(ref / effective).
    std::uint64_t reference_frequency_hz = 0;
    /// Effective service time for a task kind (per-kind override or default).
    auto service_time_for(AlgorithmTaskKind kind) const noexcept -> DurationNs
    {
        switch (kind) {
            case AlgorithmTaskKind::kObservation:
                return observation_service_time_ns > 0 ? observation_service_time_ns
                                                       : service_time_ns;
            case AlgorithmTaskKind::kDecision:
                return decision_service_time_ns > 0 ? decision_service_time_ns : service_time_ns;
            case AlgorithmTaskKind::kControl:
                return control_service_time_ns > 0 ? control_service_time_ns : service_time_ns;
            case AlgorithmTaskKind::kEmergency:
                return emergency_service_time_ns > 0 ? emergency_service_time_ns : service_time_ns;
        }
        return service_time_ns;
    }
};

struct TargetTimingSubmitResult
{
    std::uint64_t job_id = 0;
    bool replaced_pending = false;
    std::uint64_t dropped_job_id = 0;
    TimeNs target_start_ns = 0;
    TimeNs target_finish_ns = 0;
    /// Execution-service mode: true when the server was idle and the task gained
    /// service immediately at arrival.
    bool started_immediately = false;
    /// Task classification and per-kind replacement metadata (FRS-35/FRS-36).
    AlgorithmTaskKind task_kind = AlgorithmTaskKind::kObservation;
    AlgorithmTaskKind dropped_task_kind = AlgorithmTaskKind::kObservation;
    bool dropped_deadline_missed = false;
    /// False when an emergency request was rejected by the bounded sticky queue.
    bool accepted = true;
};

struct TargetTimingCompletion
{
    std::uint64_t job_id = 0;
    TimeNs target_start_ns = 0;
    TimeNs target_finish_ns = 0;
    AlgorithmTaskKind task_kind = AlgorithmTaskKind::kObservation;
    TimeNs release_time_ns = 0;
    TimeNs deadline_ns = 0;
    bool deadline_missed = false;
};

enum class TargetTimingEventKind : std::uint8_t {
    kServiceStart = 1,
    kCompletion = 2,
};

/// Chronological execution-service event emitted by process_next().
struct TargetTimingEvent
{
    TargetTimingEventKind kind = TargetTimingEventKind::kServiceStart;
    std::uint64_t job_id = 0;
    TimeNs target_start_ns = 0;
    TimeNs target_finish_ns = 0;
    AlgorithmTaskKind task_kind = AlgorithmTaskKind::kObservation;
    TimeNs release_time_ns = 0;
    TimeNs deadline_ns = 0;
    bool deadline_missed = false;
};

/// Experimental single-server target timing scheduler.
///
/// - kResultLatency: submit() accepts already-computed results and poll()
///   returns completions due at/before now_ns (single latest-wins pending slot,
///   legacy stateless result-delay semantics).
/// - kExecutionService: submit_task() queues typed work requests; process_next()
///   emits kServiceStart (call the stateful algorithm now) and kCompletion events
///   in chronological order for the runtime to execute/deliver. Scheduling uses
///   per-task-kind pending policies (FRS-35):
///   * Observation: latest-wins pending slot (old frame superseded).
///   * Decision / Control: separate periodic pending slots with absolute
///     deadlines; weighted fair credits plus earliest-deadline/tie-break ordering
///     prevent one high-rate kind from permanently starving another.
///   * Emergency: sticky bounded FIFO, never overwritten by ordinary tasks.
///   The model remains an uncalibrated engineering assumption, not LoongArch
///   microarchitecture timing.
class TargetTimingScheduler
{
   public:
    explicit TargetTimingScheduler(TargetTimingConfig config = {});

    void reset(TimeNs start_ns = 0);

    /// Result-latency mode: registers a completed result arriving at arrival_ns.
    /// Optional kind is preserved for dropped/timing classification.
    auto submit(TimeNs arrival_ns, AlgorithmTaskKind task_kind = AlgorithmTaskKind::kObservation)
        -> TargetTimingSubmitResult;

    /// Execution-service mode: queues an algorithm task request of `task_kind`
    /// arriving at `arrival_ns`; `deadline_ns` is an optional absolute simulation
    /// time deadline (0 = none). Earlier due completions/starts should be
    /// processed first via process_next(). The task may start immediately or wait
    /// in its per-kind pending policy.
    auto submit_task(TimeNs arrival_ns,
                     AlgorithmTaskKind task_kind = AlgorithmTaskKind::kObservation,
                     TimeNs deadline_ns = 0) -> TargetTimingSubmitResult;

    /// Result-latency mode: completes jobs whose target finish time <= now_ns
    /// and starts the latest pending job at max(previous finish, arrival).
    auto poll(TimeNs now_ns) -> std::vector<TargetTimingCompletion>;

    /// Execution-service mode: returns the next chronological Start/Completion
    /// event at/before now_ns, or nullopt when no event is due.
    auto process_next(TimeNs now_ns) -> std::optional<TargetTimingEvent>;

    auto config() const noexcept -> TargetTimingConfig const&;
    auto dropped_jobs() const noexcept -> std::uint64_t;
    auto pending_job_id() const -> std::optional<std::uint64_t>;
    auto current_job_id() const -> std::optional<std::uint64_t>;
    auto busy() const noexcept -> bool;

   private:
    struct Job
    {
        std::uint64_t id = 0;
        AlgorithmTaskKind task_kind = AlgorithmTaskKind::kObservation;
        TimeNs arrival_ns = 0;
        TimeNs release_time_ns = 0;
        TimeNs deadline_ns = 0;
        TimeNs start_ns = 0;
        TimeNs finish_ns = 0;
    };

    void advance_result_latency(TimeNs now_ns);
    auto start_job_at(Job job, TimeNs earliest_start_ns) const -> Job;
    auto has_execution_pending() const noexcept -> bool;
    auto pick_execution_job(TimeNs now_ns, Job& out) -> bool;
    auto normal_slot(AlgorithmTaskKind kind) noexcept -> std::optional<Job>*;

    TargetTimingConfig config_;
    std::optional<Job> current_;
    /// Result-latency mode pending slot.
    std::optional<Job> pending_;
    /// Execution-service per-kind pending policies.
    std::optional<Job> pending_observation_;
    std::optional<Job> pending_decision_;
    std::optional<Job> pending_control_;
    std::deque<Job> pending_emergency_;
    std::array<std::uint32_t, 3> normal_credits_{};
    std::deque<TargetTimingCompletion> completed_;
    TimeNs server_free_ns_ = 0;
    std::uint64_t next_job_id_ = 1;
    std::uint64_t dropped_jobs_ = 0;
};

}  // namespace fogrescue::core
