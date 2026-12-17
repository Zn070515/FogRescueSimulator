#include "fogrescue/core/target_timing.hpp"

#include <algorithm>
#include <limits>
#include <stdexcept>
#include <string>
#include <utility>

#include "fogrescue/core/target_chip.hpp"

namespace fogrescue::core {
namespace {

constexpr std::size_t kMaxStickyEmergencyJobs = 64U;
constexpr std::array<std::uint32_t, 3> kNormalWeights{1U, 1U, 2U};  // obs, decision, control

auto checked_add(TimeNs base, DurationNs delta) -> TimeNs
{
    if (delta > 0 && base > std::numeric_limits<TimeNs>::max() - delta) {
        throw std::overflow_error("target timing timestamp overflow");
    }
    return base + delta;
}

auto valid_task_kind(AlgorithmTaskKind kind) noexcept -> bool
{
    return kind == AlgorithmTaskKind::kObservation || kind == AlgorithmTaskKind::kDecision ||
           kind == AlgorithmTaskKind::kControl || kind == AlgorithmTaskKind::kEmergency;
}

auto kind_priority(AlgorithmTaskKind kind) noexcept -> int
{
    switch (kind) {
        case AlgorithmTaskKind::kControl:
            return 3;
        case AlgorithmTaskKind::kDecision:
            return 2;
        case AlgorithmTaskKind::kObservation:
            return 1;
        default:
            return 0;
    }
}

}  // namespace

TargetTimingScheduler::TargetTimingScheduler(TargetTimingConfig config) : config_(config)
{
    if (!config_.target_chip.empty()) {
        const auto profile = find_target_chip_profile(config_.target_chip);
        if (!profile.has_value()) {
            throw std::invalid_argument("unknown target chip profile '" + config_.target_chip +
                                        "'");
        }
        const std::uint64_t effective = config_.effective_frequency_hz == 0U
                                            ? profile->max_frequency_hz
                                            : config_.effective_frequency_hz;
        const std::uint64_t reference =
            config_.reference_frequency_hz == 0U ? effective : config_.reference_frequency_hz;
        if (effective == 0U || effective > profile->max_frequency_hz) {
            throw std::invalid_argument(
                "target chip effective_frequency_hz must be in (0, profile max frequency]");
        }
        if (reference == 0U) {
            throw std::invalid_argument("target chip reference_frequency_hz must be positive");
        }
        if (reference != effective) {
            const auto scale_positive = [&](DurationNs value) -> DurationNs {
                return value > 0 ? scale_target_service_time(value, reference, effective) : value;
            };
            config_.service_time_ns = scale_positive(config_.service_time_ns);
            config_.observation_service_time_ns =
                scale_positive(config_.observation_service_time_ns);
            config_.decision_service_time_ns = scale_positive(config_.decision_service_time_ns);
            config_.control_service_time_ns = scale_positive(config_.control_service_time_ns);
            config_.emergency_service_time_ns = scale_positive(config_.emergency_service_time_ns);
        }
        config_.effective_frequency_hz = effective;
        config_.reference_frequency_hz = reference;
    } else if (config_.effective_frequency_hz != 0U || config_.reference_frequency_hz != 0U) {
        throw std::invalid_argument(
            "target chip frequency fields require a non-empty target_chip profile id");
    }
    if (config_.enabled && config_.service_time_ns <= 0) {
        throw std::invalid_argument("target timing service_time_ns must be positive when enabled");
    }
    if (config_.enabled) {
        const std::array<DurationNs, 4> overrides{
            config_.observation_service_time_ns, config_.decision_service_time_ns,
            config_.control_service_time_ns, config_.emergency_service_time_ns};
        for (const DurationNs override_ns : overrides) {
            if (override_ns < 0) {
                throw std::invalid_argument("target timing per-kind service time must be >= 0");
            }
        }
        if (config_.observation_service_time_ns == 0 && config_.decision_service_time_ns == 0 &&
            config_.control_service_time_ns == 0 && config_.emergency_service_time_ns == 0 &&
            config_.service_time_ns <= 0) {
            throw std::invalid_argument("target timing service_time_ns must be positive");
        }
    }
    normal_credits_ = kNormalWeights;
}

void TargetTimingScheduler::reset(TimeNs start_ns)
{
    current_.reset();
    pending_.reset();
    pending_observation_.reset();
    pending_decision_.reset();
    pending_control_.reset();
    pending_emergency_.clear();
    normal_credits_ = kNormalWeights;
    completed_.clear();
    server_free_ns_ = start_ns;
    next_job_id_ = 1;
    dropped_jobs_ = 0;
}

auto TargetTimingScheduler::start_job_at(Job job, TimeNs earliest_start_ns) const -> Job
{
    job.start_ns = std::max(earliest_start_ns, job.arrival_ns);
    job.finish_ns = checked_add(job.start_ns, config_.service_time_for(job.task_kind));
    return job;
}

auto TargetTimingScheduler::normal_slot(AlgorithmTaskKind kind) noexcept -> std::optional<Job>*
{
    switch (kind) {
        case AlgorithmTaskKind::kObservation:
            return &pending_observation_;
        case AlgorithmTaskKind::kDecision:
            return &pending_decision_;
        case AlgorithmTaskKind::kControl:
            return &pending_control_;
        default:
            return nullptr;
    }
}

auto TargetTimingScheduler::has_execution_pending() const noexcept -> bool
{
    return pending_observation_.has_value() || pending_decision_.has_value() ||
           pending_control_.has_value() || !pending_emergency_.empty();
}

void TargetTimingScheduler::advance_result_latency(TimeNs now_ns)
{
    while (true) {
        if (current_.has_value() && current_->finish_ns <= now_ns) {
            completed_.push_back(TargetTimingCompletion{
                current_->id, current_->start_ns, current_->finish_ns, current_->task_kind,
                current_->release_time_ns, current_->deadline_ns, false});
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

auto TargetTimingScheduler::submit(TimeNs arrival_ns, AlgorithmTaskKind task_kind)
    -> TargetTimingSubmitResult
{
    TargetTimingSubmitResult result;
    if (!config_.enabled) {
        throw std::invalid_argument("target timing scheduler is disabled");
    }
    if (config_.mode != TargetTimingMode::kResultLatency) {
        throw std::invalid_argument(
            "result-latency submit() requires TargetTimingMode::kResultLatency");
    }
    if (!valid_task_kind(task_kind)) {
        throw std::invalid_argument("invalid target timing task kind");
    }
    // Settle service grants/completions strictly earlier than this arrival so a
    // later result cannot modify a decision that already happened.
    advance_result_latency(arrival_ns);

    Job job;
    job.id = next_job_id_++;
    job.task_kind = task_kind;
    job.arrival_ns = arrival_ns;
    job.release_time_ns = arrival_ns;
    result.job_id = job.id;
    result.task_kind = task_kind;

    if (!current_.has_value()) {
        current_ = start_job_at(job, server_free_ns_);
        result.target_start_ns = current_->start_ns;
        result.target_finish_ns = current_->finish_ns;
        return result;
    }

    if (pending_.has_value()) {
        result.replaced_pending = true;
        result.dropped_job_id = pending_->id;
        result.dropped_task_kind = pending_->task_kind;
        ++dropped_jobs_;
    }
    pending_ = job;
    const TimeNs predicted_start = std::max(current_->finish_ns, arrival_ns);
    result.target_start_ns = predicted_start;
    result.target_finish_ns = checked_add(predicted_start, config_.service_time_for(task_kind));
    return result;
}

auto TargetTimingScheduler::submit_task(TimeNs arrival_ns, AlgorithmTaskKind task_kind,
                                        TimeNs deadline_ns) -> TargetTimingSubmitResult
{
    TargetTimingSubmitResult result;
    if (!config_.enabled) {
        throw std::invalid_argument("target timing scheduler is disabled");
    }
    if (config_.mode != TargetTimingMode::kExecutionService) {
        throw std::invalid_argument(
            "execution-service submit_task() requires TargetTimingMode::kExecutionService");
    }
    if (!valid_task_kind(task_kind)) {
        throw std::invalid_argument("invalid target timing task kind");
    }
    Job job;
    job.id = next_job_id_++;
    job.task_kind = task_kind;
    job.arrival_ns = arrival_ns;
    job.release_time_ns = arrival_ns;
    job.deadline_ns = deadline_ns;
    result.job_id = job.id;
    result.task_kind = task_kind;

    if (!current_.has_value() && !has_execution_pending()) {
        const TimeNs start = std::max(server_free_ns_, arrival_ns);
        if (start <= arrival_ns) {
            current_ = start_job_at(job, server_free_ns_);
            result.target_start_ns = current_->start_ns;
            result.target_finish_ns = current_->finish_ns;
            result.started_immediately = true;
            return result;
        }
    }

    if (task_kind == AlgorithmTaskKind::kEmergency) {
        if (pending_emergency_.size() >= kMaxStickyEmergencyJobs) {
            result.accepted = false;
            return result;
        }
        pending_emergency_.push_back(job);
    } else {
        std::optional<Job>* slot = normal_slot(task_kind);
        if (slot == nullptr) {
            throw std::invalid_argument("invalid normal target timing task kind");
        }
        if (slot->has_value()) {
            result.replaced_pending = true;
            result.dropped_job_id = slot->value().id;
            result.dropped_task_kind = slot->value().task_kind;
            result.dropped_deadline_missed =
                slot->value().deadline_ns != 0 && arrival_ns >= slot->value().deadline_ns;
            ++dropped_jobs_;
        }
        *slot = job;
    }

    const TimeNs busy_until =
        current_.has_value() ? std::max(server_free_ns_, current_->finish_ns) : server_free_ns_;
    const TimeNs predicted_start = std::max(busy_until, arrival_ns);
    result.target_start_ns = predicted_start;
    result.target_finish_ns = checked_add(predicted_start, config_.service_time_for(task_kind));
    return result;
}

auto TargetTimingScheduler::pick_execution_job(TimeNs now_ns, Job& out) -> bool
{
    std::optional<Job>* const slots[3] = {&pending_observation_, &pending_decision_,
                                          &pending_control_};
    bool any_startable_normal = false;
    bool any_credit_for_pending = false;
    for (std::size_t i = 0; i < 3U; ++i) {
        if (!slots[i]->has_value()) {
            continue;
        }
        if (normal_credits_[i] > 0U) {
            any_credit_for_pending = true;
        }
        if (std::max(server_free_ns_, slots[i]->value().arrival_ns) <= now_ns) {
            any_startable_normal = true;
        }
    }
    if (!any_startable_normal && pending_emergency_.empty()) {
        return false;
    }
    if (!pending_emergency_.empty()) {
        const TimeNs start = std::max(server_free_ns_, pending_emergency_.front().arrival_ns);
        if (start <= now_ns) {
            out = pending_emergency_.front();
            pending_emergency_.pop_front();
            return true;
        }
    }
    if (!any_startable_normal) {
        return false;
    }
    if (!any_credit_for_pending) {
        normal_credits_ = kNormalWeights;
    }
    bool found = false;
    std::size_t best_index = 0U;
    for (std::size_t i = 0; i < 3U; ++i) {
        if (!slots[i]->has_value() || normal_credits_[i] == 0U) {
            continue;
        }
        const Job& candidate = slots[i]->value();
        if (std::max(server_free_ns_, candidate.arrival_ns) > now_ns) {
            continue;
        }
        if (!found) {
            found = true;
            best_index = i;
            continue;
        }
        const Job& best = slots[best_index]->value();
        const TimeNs candidate_deadline =
            candidate.deadline_ns != 0 ? candidate.deadline_ns : candidate.release_time_ns;
        const TimeNs best_deadline =
            best.deadline_ns != 0 ? best.deadline_ns : best.release_time_ns;
        bool better = false;
        if (candidate_deadline != best_deadline) {
            better = candidate_deadline < best_deadline;
        } else if (kind_priority(candidate.task_kind) != kind_priority(best.task_kind)) {
            better = kind_priority(candidate.task_kind) > kind_priority(best.task_kind);
        } else if (candidate.release_time_ns != best.release_time_ns) {
            better = candidate.release_time_ns < best.release_time_ns;
        } else {
            better = candidate.id < best.id;
        }
        if (better) {
            best_index = i;
        }
    }
    if (!found) {
        return false;
    }
    out = slots[best_index]->value();
    slots[best_index]->reset();
    --normal_credits_[best_index];
    return true;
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
        event.task_kind = current_->task_kind;
        event.release_time_ns = current_->release_time_ns;
        event.deadline_ns = current_->deadline_ns;
        event.deadline_missed =
            current_->deadline_ns != 0 && current_->finish_ns > current_->deadline_ns;
        server_free_ns_ = current_->finish_ns;
        current_.reset();
        return event;
    }
    if (!current_.has_value()) {
        Job next;
        if (!pick_execution_job(now_ns, next)) {
            return std::nullopt;
        }
        next = start_job_at(next, server_free_ns_);
        current_ = next;
        TargetTimingEvent event;
        event.kind = TargetTimingEventKind::kServiceStart;
        event.job_id = current_->id;
        event.target_start_ns = current_->start_ns;
        event.target_finish_ns = current_->finish_ns;
        event.task_kind = current_->task_kind;
        event.release_time_ns = current_->release_time_ns;
        event.deadline_ns = current_->deadline_ns;
        event.deadline_missed =
            current_->deadline_ns != 0 && current_->finish_ns > current_->deadline_ns;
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
    if (pending_.has_value()) {
        return pending_->id;
    }
    if (!pending_emergency_.empty()) {
        return pending_emergency_.front().id;
    }
    for (const auto* slot : {&pending_observation_, &pending_decision_, &pending_control_}) {
        if (slot->has_value()) {
            return slot->value().id;
        }
    }
    return std::nullopt;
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
