#include "fogrescue/core/command_channel.hpp"

#include <cmath>
#include <stdexcept>

namespace fogrescue::core {
namespace {

auto valid_steering_kind(SteeringKind kind) noexcept -> bool
{
    return kind == SteeringKind::kFrontWheelRad || kind == SteeringKind::kYawRateRadPerS ||
           kind == SteeringKind::kServoShafRad;
}

}  // namespace

CommandChannel::CommandChannel(CommandChannelConfig config, RandomStream& jitter_stream,
                               RandomStream& speed_noise_stream,
                               RandomStream& steering_noise_stream)
    : config_(config),
      jitter_stream_(&jitter_stream),
      queue_(config.capacity, config.overflow),
      noise_model_(config.noise, speed_noise_stream, steering_noise_stream)
{
    if (config_.base_delay_ns < 0 || config_.max_jitter_ns < 0) {
        throw std::invalid_argument("command channel delays and jitter must be non-negative");
    }
}

auto CommandChannel::submit(ControlCommandDraft const& draft,
                            std::uint64_t current_session_generation) -> SubmissionResult
{
    if (draft.session_generation != current_session_generation) {
        ++stale_rejected_count_;
        return SubmissionResult::kStaleGeneration;
    }
    if (!std::isfinite(draft.speed_mps) || !std::isfinite(draft.steering_value) ||
        !valid_steering_kind(draft.steering_kind)) {
        ++invalid_rejected_count_;
        return SubmissionResult::kInvalidCommand;
    }

    DurationNs jitter_ns = 0;
    if (config_.max_jitter_ns > 0) {
        const auto span = static_cast<std::uint64_t>(config_.max_jitter_ns) + 1;
        jitter_ns = static_cast<DurationNs>(jitter_stream_->next_u64() % span);
    }

    Queued queued;
    queued.draft = draft;
    queued.jitter_ns = jitter_ns;
    const EnqueueResult result =
        queue_.enqueue(draft.issued_time_ns, config_.base_delay_ns, jitter_ns, queued);
    if (result == EnqueueResult::kAccepted) {
        return SubmissionResult::kAccepted;
    }
    return SubmissionResult::kRejectedFull;
}

auto CommandChannel::collect_effective(TimeNs now_ns) -> std::vector<AppliedCommand>
{
    auto delivered = queue_.pop_due(now_ns);
    std::vector<AppliedCommand> out;
    out.reserve(delivered.size());
    for (auto& item : delivered) {
        const ControlCommandDraft& draft = item.payload.draft;
        if (has_delivered_sequence_ && draft.sequence <= last_delivered_sequence_) {
            ++out_of_order_rejected_count_;
            continue;
        }
        has_delivered_sequence_ = true;
        last_delivered_sequence_ = draft.sequence;
        const PerturbedCommand perturbed = noise_model_.on_command_update(
            draft.speed_mps, draft.steering_kind, draft.steering_value);

        AppliedCommand applied;
        applied.steering_kind = draft.steering_kind;
        applied.command_sequence = draft.sequence;
        applied.session_generation = draft.session_generation;
        applied.issued_time_ns = draft.issued_time_ns;
        applied.target_effective_time_ns = item.ready_at_ns;
        applied.actual_effective_time_ns = now_ns;
        applied.original_speed_mps = draft.speed_mps;
        applied.original_steering_value = draft.steering_value;
        applied.effective_speed_mps = perturbed.speed_mps;
        applied.effective_steering_value = perturbed.steering;
        applied.speed_noise_delta_mps = perturbed.speed_mps - draft.speed_mps;
        applied.steering_noise_delta = perturbed.steering - draft.steering_value;
        out.push_back(applied);
    }
    return out;
}

auto CommandChannel::pending_count() const noexcept -> std::size_t
{
    return queue_.size();
}

auto CommandChannel::rejected_full_count() const noexcept -> std::uint64_t
{
    return queue_.rejected_count();
}

auto CommandChannel::dropped_count() const noexcept -> std::uint64_t
{
    return queue_.dropped_count();
}

auto CommandChannel::stale_rejected_count() const noexcept -> std::uint64_t
{
    return stale_rejected_count_;
}

auto CommandChannel::out_of_order_rejected_count() const noexcept -> std::uint64_t
{
    return out_of_order_rejected_count_;
}

auto CommandChannel::invalid_rejected_count() const noexcept -> std::uint64_t
{
    return invalid_rejected_count_;
}

void CommandChannel::clear() noexcept
{
    queue_.clear();
    stale_rejected_count_ = 0;
    out_of_order_rejected_count_ = 0;
    invalid_rejected_count_ = 0;
    has_delivered_sequence_ = false;
    last_delivered_sequence_ = 0;
}

void CommandChannel::discard_pending() noexcept
{
    queue_.clear();
}

}  // namespace fogrescue::core
