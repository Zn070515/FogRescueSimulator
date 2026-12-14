#include "fogrescue/core/observation_pipeline.hpp"

#include <algorithm>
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
    // Frame.delivery_time_ns() carries the earliest availability time (e.g.
    // screen-capture exposure/readout completion); configured image delay/jitter
    // is applied after that availability time, never before the image exists.
    const EnqueueResult result = queue_.enqueue(frame.delivery_time_ns(), config_.base_delay_ns,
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
    if (config_.order_policy == ObservationOrderPolicy::kDropStaleFrameId) {
        // Frames may become ready out of capture order because of jitter/different
        // delays. Deliver due frames in frame_id order and drop any frame that is
        // not newer than the latest delivered frame for this generation.
        std::vector<decltype(due)::value_type*> valid;
        valid.reserve(due.size());
        for (auto& item : due) {
            if (!item.payload) {
                continue;
            }
            if (!item.payload->is_current_for(current_session_generation)) {
                ++stale_discarded_count_;
                continue;
            }
            valid.push_back(&item);
        }
        std::stable_sort(valid.begin(), valid.end(), [](auto const* left, auto const* right) {
            if (left->payload->frame_id() != right->payload->frame_id()) {
                return left->payload->frame_id() < right->payload->frame_id();
            }
            return left->ready_at_ns < right->ready_at_ns;
        });
        if (last_delivery_generation_ != current_session_generation) {
            last_delivery_generation_ = current_session_generation;
            last_delivered_frame_id_.reset();
        }
        std::vector<DeliveredObservation> out;
        out.reserve(valid.size());
        for (auto* item : valid) {
            const Frame& stored = *item->payload;
            if (last_delivered_frame_id_.has_value() &&
                stored.frame_id() <= *last_delivered_frame_id_) {
                ++out_of_order_dropped_count_;
                continue;
            }
            Frame delivered = stored.with_delivery_time(now_ns);
            out.push_back(DeliveredObservation{stored.frame_id(), stored.session_generation(),
                                               stored.capture_time_ns(), item->ready_at_ns, now_ns,
                                               std::move(delivered)});
            last_delivered_frame_id_ = stored.frame_id();
        }
        return out;
    }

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

auto ObservationPipeline::out_of_order_dropped_count() const noexcept -> std::uint64_t
{
    return out_of_order_dropped_count_;
}

void ObservationPipeline::clear() noexcept
{
    queue_.clear();
    stale_rejected_count_ = 0;
    stale_discarded_count_ = 0;
    out_of_order_dropped_count_ = 0;
    last_delivery_generation_ = 0;
    last_delivered_frame_id_.reset();
}

}  // namespace fogrescue::core
