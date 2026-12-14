#include "fogrescue/core/observation_pipeline.hpp"

#include <stdexcept>
#include <utility>

namespace fogrescue::core {

ObservationPipeline::ObservationPipeline(ObservationPipelineConfig config,
                                         RandomStream& jitter_stream)
    : config_(config), jitter_stream_(&jitter_stream), queue_(config.capacity, config.overflow)
{
    if (config_.base_delay_ns < 0 || config_.max_jitter_ns < 0) {
        throw std::invalid_argument("observation pipeline delays and jitter must be non-negative");
    }
}

auto ObservationPipeline::submit(Frame const& frame, std::uint64_t current_session_generation)
    -> FrameSubmissionResult
{
    if (!frame.is_current_for(current_session_generation)) {
        ++stale_rejected_count_;
        return FrameSubmissionResult::kStaleGeneration;
    }

    DurationNs jitter_ns = 0;
    if (config_.max_jitter_ns > 0) {
        const auto span = static_cast<std::uint64_t>(config_.max_jitter_ns) + 1U;
        jitter_ns = static_cast<DurationNs>(jitter_stream_->next_u64() % span);
    }

    auto stored = std::make_shared<const Frame>(frame);
    const EnqueueResult result = queue_.enqueue(frame.capture_time_ns(), config_.base_delay_ns,
                                                jitter_ns, std::move(stored));
    if (result == EnqueueResult::kAccepted) {
        return FrameSubmissionResult::kAccepted;
    }
    return FrameSubmissionResult::kRejectedFull;
}

auto ObservationPipeline::poll_delivered(TimeNs now_ns, std::uint64_t current_session_generation)
    -> std::vector<DeliveredObservation>
{
    auto due = queue_.pop_due(now_ns);
    std::vector<DeliveredObservation> out;
    out.reserve(due.size());
    for (auto& item : due) {
        if (!item.payload) {
            continue;
        }
        if (!item.payload->is_current_for(current_session_generation)) {
            ++stale_discarded_count_;
            continue;
        }
        const Frame& stored = *item.payload;
        Frame delivered = stored.with_delivery_time(now_ns);
        DeliveredObservation observation{stored.frame_id(),
                                         stored.session_generation(),
                                         stored.capture_time_ns(),
                                         item.ready_at_ns,
                                         now_ns,
                                         std::move(delivered)};
        out.push_back(std::move(observation));
    }
    return out;
}

auto ObservationPipeline::pending_count() const noexcept -> std::size_t
{
    return queue_.size();
}

auto ObservationPipeline::rejected_full_count() const noexcept -> std::uint64_t
{
    return queue_.rejected_count();
}

auto ObservationPipeline::dropped_count() const noexcept -> std::uint64_t
{
    return queue_.dropped_count();
}

auto ObservationPipeline::stale_rejected_count() const noexcept -> std::uint64_t
{
    return stale_rejected_count_;
}

auto ObservationPipeline::stale_discarded_count() const noexcept -> std::uint64_t
{
    return stale_discarded_count_;
}

void ObservationPipeline::clear() noexcept
{
    queue_.clear();
    stale_rejected_count_ = 0;
    stale_discarded_count_ = 0;
}

}  // namespace fogrescue::core
