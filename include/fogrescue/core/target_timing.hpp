#pragma once

#include <cstdint>
#include <deque>
#include <optional>
#include <vector>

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

struct TargetTimingConfig
{
    bool enabled = false;
    /// Simulated target processing time for one algorithm result/task (must be
    /// > 0 when enabled).
    DurationNs service_time_ns = 0;
    /// When true, a wall-clock execution longer than service_time_ns is
    /// recorded as a deadline miss. Never causes early delivery.
    bool realtime = false;
    /// Execution-service emulation is the default (FRS-25); result-latency emulation
    /// remains available as an explicit experimental mode.
    TargetTimingMode mode = TargetTimingMode::kExecutionService;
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
};

struct TargetTimingCompletion
{
    std::uint64_t job_id = 0;
    TimeNs target_start_ns = 0;
    TimeNs target_finish_ns = 0;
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
};

/// Experimental single-server target timing scheduler. Single server + one
/// pending slot with latest-wins replacement. Service completion and pending
/// service-grant transitions earlier than a new arrival are settled before the
/// new arrival is accepted, preserving simulation-time causality.
///
/// - kResultLatency: submit() accepts already-computed results and poll()
///   returns completions due at/before now_ns.
/// - kExecutionService: submit_task() queues work requests; process_next() emits
///   kServiceStart (call the stateful algorithm now) and kCompletion events in
///   chronological order for the runtime to execute/deliver.
class TargetTimingScheduler
{
   public:
    explicit TargetTimingScheduler(TargetTimingConfig config = {});

    void reset(TimeNs start_ns = 0);

    /// Result-latency mode: registers a completed result arriving at arrival_ns.
    auto submit(TimeNs arrival_ns) -> TargetTimingSubmitResult;

    /// Execution-service mode: queues an algorithm task request arriving at
    /// arrival_ns. Earlier due completions/starts should be processed first via
    /// process_next(); the task may start immediately or wait in pending.
    auto submit_task(TimeNs arrival_ns) -> TargetTimingSubmitResult;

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
        TimeNs arrival_ns = 0;
        TimeNs start_ns = 0;
        TimeNs finish_ns = 0;
    };

    void advance_result_latency(TimeNs now_ns);
    auto start_job_at(Job job, TimeNs earliest_start_ns) const -> Job;

    TargetTimingConfig config_;
    std::optional<Job> current_;
    std::optional<Job> pending_;
    std::deque<TargetTimingCompletion> completed_;
    TimeNs server_free_ns_ = 0;
    std::uint64_t next_job_id_ = 1;
    std::uint64_t dropped_jobs_ = 0;
};

}  // namespace fogrescue::core
