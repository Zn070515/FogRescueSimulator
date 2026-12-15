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
    current_.reset();
    pending_.reset();
    completed_.clear();
    server_free_ns_ = start_ns;
    next_job_id_ = 1;
    dropped_jobs_ = 0;
}

auto TargetTimingScheduler::start_job_at(Job job, TimeNs earliest_start_ns) const -> Job
{
    job.start_ns = std::max(earliest_start_ns, job.arrival_ns);
    job.finish_ns = checked_add(job.start_ns, config_.service_time_ns);
    return job;
}

void TargetTimingScheduler::advance_result_latency(TimeNs now_ns)
{
    while (true) {
        if (current_.has_value() && current_->finish_ns <= now_ns) {
            completed_.push_back(
                TargetTimingCompletion{current_->id, current_->start_ns, current_->finish_ns});
            server_free_ns_ = current_->finish_ns;
            current_.reset();
            continue;
        }
        if (!current_.has_value() && pending_.has_value()) {
            Job next = *pending_;
            pending_.reset();
            next = start_job_at(next, server_free_ns_);
            if (next.start_ns <= now_ns) {
                current_ = next;
                continue;
            }
            pending_ = next;
        }
        break;
    }
}

auto TargetTimingScheduler::submit(TimeNs arrival_ns) -> TargetTimingSubmitResult
{
    TargetTimingSubmitResult result;
    if (!config_.enabled) {
        throw std::invalid_argument("target timing scheduler is disabled");
    }
    if (config_.mode != TargetTimingMode::kResultLatency) {
        throw std::invalid_argument(
            "result-latency submit() requires TargetTimingMode::kResultLatency");
    }
    // Settle service grants/completions strictly earlier than this arrival so a
    // later result cannot modify a decision that already happened.
    advance_result_latency(arrival_ns);

    Job job;
    job.id = next_job_id_++;
    job.arrival_ns = arrival_ns;
    result.job_id = job.id;

    if (!current_.has_value()) {
        current_ = start_job_at(job, server_free_ns_);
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

auto TargetTimingScheduler::submit_task(TimeNs arrival_ns) -> TargetTimingSubmitResult
{
    TargetTimingSubmitResult result;
    if (!config_.enabled) {
        throw std::invalid_argument("target timing scheduler is disabled");
    }
    if (config_.mode != TargetTimingMode::kExecutionService) {
        throw std::invalid_argument(
            "execution-service submit_task() requires TargetTimingMode::kExecutionService");
    }
    Job job;
    job.id = next_job_id_++;
    job.arrival_ns = arrival_ns;
    result.job_id = job.id;

    if (!current_.has_value() && !pending_.has_value()) {
        const TimeNs start = std::max(server_free_ns_, arrival_ns);
        if (start > arrival_ns) {
            // Previous work was not drained by the caller; queue instead of
            // silently changing an already-due service grant.
            pending_ = job;
            result.target_start_ns = start;
            result.target_finish_ns = checked_add(start, config_.service_time_ns);
            return result;
        }
        current_ = start_job_at(job, server_free_ns_);
        result.target_start_ns = current_->start_ns;
        result.target_finish_ns = current_->finish_ns;
        result.started_immediately = true;
        return result;
    }

    if (pending_.has_value()) {
        result.replaced_pending = true;
        result.dropped_job_id = pending_->id;
        ++dropped_jobs_;
    }
    pending_ = job;
    const TimeNs predicted_start = current_.has_value() ? std::max(current_->finish_ns, arrival_ns)
                                                        : std::max(server_free_ns_, arrival_ns);
    result.target_start_ns = predicted_start;
    result.target_finish_ns = checked_add(predicted_start, config_.service_time_ns);
    return result;
}

auto TargetTimingScheduler::poll(TimeNs now_ns) -> std::vector<TargetTimingCompletion>
{
    std::vector<TargetTimingCompletion> out;
    if (!config_.enabled || config_.mode != TargetTimingMode::kResultLatency) {
        return out;
    }
    advance_result_latency(now_ns);
    out.assign(completed_.begin(), completed_.end());
    completed_.clear();
    return out;
}

auto TargetTimingScheduler::process_next(TimeNs now_ns) -> std::optional<TargetTimingEvent>
{
    if (!config_.enabled || config_.mode != TargetTimingMode::kExecutionService) {
        return std::nullopt;
    }
    if (current_.has_value() && current_->finish_ns <= now_ns) {
        TargetTimingEvent event;
        event.kind = TargetTimingEventKind::kCompletion;
        event.job_id = current_->id;
        event.target_start_ns = current_->start_ns;
        event.target_finish_ns = current_->finish_ns;
        server_free_ns_ = current_->finish_ns;
        current_.reset();
        return event;
    }
    if (!current_.has_value() && pending_.has_value()) {
        Job next = *pending_;
        const TimeNs start = std::max(server_free_ns_, next.arrival_ns);
        if (start > now_ns) {
            return std::nullopt;
        }
        pending_.reset();
        next = start_job_at(next, server_free_ns_);
        current_ = next;
        TargetTimingEvent event;
        event.kind = TargetTimingEventKind::kServiceStart;
        event.job_id = current_->id;
        event.target_start_ns = current_->start_ns;
        event.target_finish_ns = current_->finish_ns;
        return event;
    }
    return std::nullopt;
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

auto TargetTimingScheduler::current_job_id() const -> std::optional<std::uint64_t>
{
    if (!current_.has_value()) {
        return std::nullopt;
    }
    return current_->id;
}

auto TargetTimingScheduler::busy() const noexcept -> bool
{
    return current_.has_value();
}

}  // namespace fogrescue::core
