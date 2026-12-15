#pragma once

#include <cstdint>
#include <optional>
#include <vector>

#include "fogrescue/core/time.hpp"

namespace fogrescue::core {

/// Experimental target-compute timing model for competition-chip algorithm
/// service budgets. Values are engineering assumptions, not measured LoongArch
/// microarchitecture or performance data.
struct TargetTimingConfig
{
    bool enabled = false;
    /// Simulated target processing time for one algorithm result (must be > 0
    /// when enabled).
    DurationNs service_time_ns = 0;
    /// When true, a wall-clock execution longer than service_time_ns is
    /// recorded as a deadline miss. Never causes early delivery.
    bool realtime = false;
};

struct TargetTimingSubmitResult
{
    std::uint64_t job_id = 0;
    bool replaced_pending = false;
    std::uint64_t dropped_job_id = 0;
    TimeNs target_start_ns = 0;
    TimeNs target_finish_ns = 0;
};

struct TargetTimingCompletion
{
    std::uint64_t job_id = 0;
    TimeNs target_start_ns = 0;
    TimeNs target_finish_ns = 0;
};

/// Experimental single-server target timing scheduler. Results are processed
/// serially with configured service_time_ns; at most one job is pending and a
/// newer submission replaces the pending job (latest-wins). Results are
/// delivered only when both the scheduler completion time and the real result
/// are available; the runtime calls submit() when a real result arrives so a
/// result is never delivered before it exists.
class TargetTimingScheduler
{
   public:
    explicit TargetTimingScheduler(TargetTimingConfig config = {});

    void reset(TimeNs start_ns = 0);

    /// Registers a completed algorithm result arriving at `arrival_ns`.
    auto submit(TimeNs arrival_ns) -> TargetTimingSubmitResult;

    /// Completes jobs whose target finish time <= now_ns and starts the
    /// latest pending job at max(previous finish, pending arrival).
    auto poll(TimeNs now_ns) -> std::vector<TargetTimingCompletion>;

    auto config() const noexcept -> TargetTimingConfig const&;
    auto dropped_jobs() const noexcept -> std::uint64_t;
    auto pending_job_id() const -> std::optional<std::uint64_t>;
    auto busy() const noexcept -> bool;

   private:
    struct Job
    {
        std::uint64_t id = 0;
        TimeNs arrival_ns = 0;
        TimeNs start_ns = 0;
        TimeNs finish_ns = 0;
    };

    auto start_job(Job pending) const -> Job;

    TargetTimingConfig config_;
    std::optional<Job> current_;
    std::optional<Job> pending_;
    std::uint64_t next_job_id_ = 1;
    std::uint64_t dropped_jobs_ = 0;
};

}  // namespace fogrescue::core
