#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

#include "fogrescue/core/delay_queue.hpp"
#include "fogrescue/core/observation.hpp"
#include "fogrescue/core/random.hpp"
#include "fogrescue/core/time.hpp"

namespace fogrescue::core {

enum class ObservationOrderPolicy : std::uint8_t {
    /// Drop any due frame whose frame_id is not newer than the latest delivered
    /// frame (prevents older observations from producing newer control commands).
    kDropStaleFrameId = 1,
    /// Legacy/experimental: deliver in ready-time order even when an older
    /// frame arrives after a newer one.
    kAllowOutOfOrder = 2,
};

struct ObservationPipelineConfig
{
    DurationNs base_delay_ns = 0;
    DurationNs max_jitter_ns = 0;  // uniform integer jitter in [0, max_jitter_ns]
    std::size_t capacity = 64;
    OverflowPolicy overflow = OverflowPolicy::kRejectNew;
    ObservationOrderPolicy order_policy = ObservationOrderPolicy::kDropStaleFrameId;
};

enum class FrameSubmissionResult {
    kAccepted,
    kRejectedFull,
    kStaleGeneration,
};

/// Delivered observation with target/actual delivery timestamps and a Frame
/// whose delivery_time_ns is set to the actual delivery time.
struct DeliveredObservation
{
    std::uint64_t frame_id = 0;
    std::uint64_t session_generation = 0;
    TimeNs capture_time_ns = 0;
    TimeNs target_delivery_time_ns = 0;
    TimeNs actual_delivery_time_ns = 0;
    Frame frame;
};

/// Bounded observation-frames delivery pipeline with non-negative delay/jitter
/// sampled once per frame submission and stale-generation filtering.
class ObservationPipeline
{
   public:
    ObservationPipeline(ObservationPipelineConfig config, RandomStream& jitter_stream);

    /// Enqueues a frame if its generation matches current_session_generation.
    /// The ready time is frame.capture_time_ns() + base_delay_ns + jitter_ns.
    auto submit(Frame const& frame, std::uint64_t current_session_generation)
        -> FrameSubmissionResult;

    /// Returns due frames ordered by (ready time, submission sequence), updating
    /// each delivered Frame's delivery_time_ns to now_ns. Frames from other
    /// generations are discarded and counted in stale_discarded_count().
    auto poll_delivered(TimeNs now_ns, std::uint64_t current_session_generation)
        -> std::vector<DeliveredObservation>;

    auto pending_count() const noexcept -> std::size_t;
    auto rejected_full_count() const noexcept -> std::uint64_t;
    auto dropped_count() const noexcept -> std::uint64_t;
    auto stale_rejected_count() const noexcept -> std::uint64_t;
    auto stale_discarded_count() const noexcept -> std::uint64_t;
    auto out_of_order_dropped_count() const noexcept -> std::uint64_t;

    /// Clears pending frames and counters (for session reset).
    void clear() noexcept;

   private:
    ObservationPipelineConfig config_;
    RandomStream* jitter_stream_ = nullptr;
    DelayQueue<std::shared_ptr<const Frame>> queue_;
    std::uint64_t stale_rejected_count_ = 0;
    std::uint64_t stale_discarded_count_ = 0;
    std::uint64_t out_of_order_dropped_count_ = 0;
    std::uint64_t last_delivery_generation_ = 0;
    std::optional<std::uint64_t> last_delivered_frame_id_;
};

}  // namespace fogrescue::core
