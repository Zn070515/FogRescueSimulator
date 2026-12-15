#include "fogrescue/core/target_timing.hpp"

#include <algorithm>
#include <limits>
#include <stdexcept>
#include <utility>

namespace fogrescue::core {
namespace {

auto checked_add(TimeNs base, DurationNs delta) -> TimeNs
{
    if (delta > 0 && base > std::numeric_limits<TimeNs>::max() - delta) {
        throw std::overflow_error("target timing timestamp overflow");
    }
    return base + delta;
}

}  // namespace

TargetTimingScheduler::TargetTimingScheduler(TargetTimingConfig config) : config_(config)
{
    if (config_.enabled && config_.service_time_ns <= 0) {
        throw std::invalid_argument("target timing service_time_ns must be positive when enabled");
    }
}

void TargetTimingScheduler::reset(TimeNs start_ns)
{
    (void)start_ns;
    current_.reset();
    pending_.reset();
    next_job_id_ = 1;
    dropped_jobs_ = 0;
}

auto TargetTimingScheduler::start_job(Job pending) const -> Job
{
    pending.start_ns = pending.arrival_ns;
    pending.finish_ns = checked_add(pending.start_ns, config_.service_time_ns);
    return pending;
}

auto TargetTimingScheduler::submit(TimeNs arrival_ns) -> TargetTimingSubmitResult
{
    TargetTimingSubmitResult result;
    if (!config_.enabled) {
        throw std::invalid_argument("target timing scheduler is disabled");
    }
    Job job;
    job.id = next_job_id_++;
    job.arrival_ns = arrival_ns;
    result.job_id = job.id;

    if (!current_.has_value()) {
        current_ = start_job(job);
        result.target_start_ns = current_->start_ns;
        result.target_finish_ns = current_->finish_ns;
        return result;
    }

    if (pending_.has_value()) {
        result.replaced_pending = true;
        result.dropped_job_id = pending_->id;
        ++dropped_jobs_;
    }
    pending_ = job;
    const TimeNs predicted_start = std::max(current_->finish_ns, arrival_ns);
    result.target_start_ns = predicted_start;
    result.target_finish_ns = checked_add(predicted_start, config_.service_time_ns);
    return result;
}

auto TargetTimingScheduler::poll(TimeNs now_ns) -> std::vector<TargetTimingCompletion>
{
    std::vector<TargetTimingCompletion> completed;
    if (!config_.enabled) {
        return completed;
    }
    while (current_.has_value() && current_->finish_ns <= now_ns) {
        completed.push_back(
            TargetTimingCompletion{current_->id, current_->start_ns, current_->finish_ns});
        const TimeNs previous_finish = current_->finish_ns;
        current_.reset();
        if (!pending_.has_value()) {
            break;
        }
        Job next = *pending_;
        pending_.reset();
        next.start_ns = std::max(previous_finish, next.arrival_ns);
        next.finish_ns = checked_add(next.start_ns, config_.service_time_ns);
        current_ = next;
    }
    return completed;
}

auto TargetTimingScheduler::config() const noexcept -> TargetTimingConfig const&
{
    return config_;
}

auto TargetTimingScheduler::dropped_jobs() const noexcept -> std::uint64_t
{
    return dropped_jobs_;
}

auto TargetTimingScheduler::pending_job_id() const -> std::optional<std::uint64_t>
{
    if (!pending_.has_value()) {
        return std::nullopt;
    }
    return pending_->id;
}

auto TargetTimingScheduler::busy() const noexcept -> bool
{
    return current_.has_value();
}

}  // namespace fogrescue::core
