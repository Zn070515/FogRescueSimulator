// W2/W3 observation delivery pipeline: frame metadata update, delay/jitter,
// stale-generation filtering, bounded queue and reset behavior.
#include <stdexcept>
#include <vector>

#include "check.hpp"
#include "fogrescue/core/observation_pipeline.hpp"

using fogrescue::core::DeliveredObservation;
using fogrescue::core::Frame;
using fogrescue::core::FrameSubmissionResult;
using fogrescue::core::ObservationOrderPolicy;
using fogrescue::core::ObservationPipeline;
using fogrescue::core::ObservationPipelineConfig;
using fogrescue::core::ObservationSource;
using fogrescue::core::OverflowPolicy;
using fogrescue::core::PixelFormat;
using fogrescue::core::RandomStream;
using fogrescue::core::TimeNs;

namespace {

template <typename Fn>
bool throws_invalid_argument(Fn&& fn)
{
    try {
        fn();
        return false;
    } catch (std::invalid_argument const&) {
        return true;
    } catch (...) {
        return false;
    }
}

Frame make_frame(std::uint64_t frame_id, std::uint64_t generation, TimeNs capture,
                 TimeNs delivery = -1)
{
    const TimeNs available = delivery >= 0 ? delivery : capture;
    return Frame(1, frame_id, generation, capture, available, ObservationSource::kVirtualCamera, 1,
                 1, PixelFormat::kGray8,
                 std::vector<std::uint8_t>{static_cast<std::uint8_t>(frame_id)});
}

}  // namespace

int main()
{
    // Frame::with_delivery_time keeps the immutable pixel buffer shared.
    {
        const Frame frame = make_frame(7, 3, 100);
        const Frame delivered = frame.with_delivery_time(250);
        FOGRE_CHECK(delivered.delivery_time_ns() == 250);
        FOGRE_CHECK(delivered.capture_time_ns() == 100);
        FOGRE_CHECK(delivered.frame_id() == frame.frame_id());
        FOGRE_CHECK(delivered.session_generation() == frame.session_generation());
        FOGRE_CHECK(delivered.width() == frame.width());
        FOGRE_CHECK(delivered.height() == frame.height());
        FOGRE_CHECK(delivered.pixel_format() == frame.pixel_format());
        FOGRE_CHECK(delivered.source() == frame.source());
        FOGRE_CHECK(delivered.data() == frame.data());
        FOGRE_CHECK(delivered.byte_size() == frame.byte_size());
        FOGRE_CHECK(frame.delivery_time_ns() == 100);
        FOGRE_CHECK(throws_invalid_argument([&] { (void)frame.with_delivery_time(99); }));
    }

    // Configuration validation.
    FOGRE_CHECK(throws_invalid_argument([] {
        RandomStream jitter(1);
        ObservationPipelineConfig config;
        config.base_delay_ns = -1;
        ObservationPipeline bad(config, jitter);
    }));
    FOGRE_CHECK(throws_invalid_argument([] {
        RandomStream jitter(1);
        ObservationPipelineConfig config;
        config.max_jitter_ns = -1;
        ObservationPipeline bad(config, jitter);
    }));
    FOGRE_CHECK(throws_invalid_argument([] {
        RandomStream jitter(1);
        ObservationPipelineConfig config;
        config.capacity = 0;
        ObservationPipeline bad(config, jitter);
    }));

    // Zero delay/jitter: exact delivery at capture time, no RNG consumption.
    {
        RandomStream jitter(11);
        RandomStream jitter_fresh(11);
        ObservationPipelineConfig config;
        ObservationPipeline pipeline(config, jitter);
        FOGRE_CHECK(pipeline.submit(make_frame(1, 5, 1000), 5) == FrameSubmissionResult::kAccepted);
        FOGRE_CHECK(pipeline.pending_count() == 1);
        FOGRE_CHECK(pipeline.poll_delivered(999, 5).empty());
        auto delivered = pipeline.poll_delivered(1000, 5);
        FOGRE_CHECK(delivered.size() == 1);
        if (delivered.size() == 1) {
            FOGRE_CHECK(delivered[0].frame_id == 1);
            FOGRE_CHECK(delivered[0].session_generation == 5);
            FOGRE_CHECK(delivered[0].capture_time_ns == 1000);
            FOGRE_CHECK(delivered[0].target_delivery_time_ns == 1000);
            FOGRE_CHECK(delivered[0].actual_delivery_time_ns == 1000);
            FOGRE_CHECK(delivered[0].frame.delivery_time_ns() == 1000);
            FOGRE_CHECK(delivered[0].frame.is_current_for(5));
        }
        FOGRE_CHECK(pipeline.pending_count() == 0);
        FOGRE_CHECK(jitter.next_u64() == jitter_fresh.next_u64());
    }

    // 40 ms fixed delay: delivered exactly at/after ready time, with actual time recorded.
    {
        RandomStream jitter(22);
        ObservationPipelineConfig config;
        config.base_delay_ns = 40'000'000;
        ObservationPipeline pipeline(config, jitter);
        const TimeNs capture = 1'000'000'000;
        FOGRE_CHECK(pipeline.submit(make_frame(9, 1, capture), 1) ==
                    FrameSubmissionResult::kAccepted);
        FOGRE_CHECK(pipeline.poll_delivered(capture + 39'999'999, 1).empty());
        FOGRE_CHECK(pipeline.pending_count() == 1);
        auto delivered = pipeline.poll_delivered(capture + 40'000'001, 1);
        FOGRE_CHECK(delivered.size() == 1);
        if (delivered.size() == 1) {
            FOGRE_CHECK(delivered[0].target_delivery_time_ns == capture + 40'000'000);
            FOGRE_CHECK(delivered[0].actual_delivery_time_ns == capture + 40'000'001);
            FOGRE_CHECK(delivered[0].frame.delivery_time_ns() == capture + 40'000'001);
            FOGRE_CHECK(delivered[0].frame.capture_time_ns() == capture);
        }
        FOGRE_CHECK(pipeline.pending_count() == 0);
    }

    // Bounded jitter and deterministic ordering across two identical pipelines.
    {
        ObservationPipelineConfig config;
        config.base_delay_ns = 40'000'000;
        config.max_jitter_ns = 5'000'000;
        config.capacity = 32;
        config.order_policy = ObservationOrderPolicy::kAllowOutOfOrder;
        RandomStream jitter_a(42), jitter_b(42);
        ObservationPipeline a(config, jitter_a);
        ObservationPipeline b(config, jitter_b);
        for (std::uint64_t i = 0; i < 10; ++i) {
            FOGRE_CHECK(a.submit(make_frame(i + 1, 1, 0), 1) == FrameSubmissionResult::kAccepted);
            FOGRE_CHECK(b.submit(make_frame(i + 1, 1, 0), 1) == FrameSubmissionResult::kAccepted);
        }
        FOGRE_CHECK(a.poll_delivered(39'999'999, 1).empty());
        auto due_a = a.poll_delivered(45'000'000, 1);
        auto due_b = b.poll_delivered(45'000'000, 1);
        FOGRE_CHECK(due_a.size() == 10);
        FOGRE_CHECK(due_b.size() == 10);
        if (due_a.size() == due_b.size()) {
            TimeNs previous_target = -1;
            for (std::size_t i = 0; i < due_a.size(); ++i) {
                FOGRE_CHECK(due_a[i].target_delivery_time_ns == due_b[i].target_delivery_time_ns);
                FOGRE_CHECK(due_a[i].frame_id == due_b[i].frame_id);
                FOGRE_CHECK(due_a[i].target_delivery_time_ns >= 40'000'000);
                FOGRE_CHECK(due_a[i].target_delivery_time_ns <= 45'000'000);
                FOGRE_CHECK(due_a[i].actual_delivery_time_ns == 45'000'000);
                FOGRE_CHECK(due_a[i].target_delivery_time_ns >= previous_target);
                previous_target = due_a[i].target_delivery_time_ns;
            }
        }
    }

    // Frame availability/time completion: delivery delay starts after the frame
    // is available (delivery_time_ns), not before exposure/readout completes.
    {
        RandomStream jitter(55);
        ObservationPipelineConfig config;
        config.base_delay_ns = 10'000'000;
        ObservationPipeline pipeline(config, jitter);
        const TimeNs capture = 1'000'000;
        const TimeNs available = capture + 500'000;
        FOGRE_CHECK(pipeline.submit(make_frame(4, 1, capture, available), 1) ==
                    FrameSubmissionResult::kAccepted);
        FOGRE_CHECK(pipeline.poll_delivered(available + 9'999'999, 1).empty());
        auto delivered = pipeline.poll_delivered(available + 10'000'000, 1);
        FOGRE_CHECK(delivered.size() == 1);
        if (delivered.size() == 1) {
            FOGRE_CHECK(delivered[0].capture_time_ns == capture);
            FOGRE_CHECK(delivered[0].target_delivery_time_ns == available + 10'000'000);
            FOGRE_CHECK(delivered[0].actual_delivery_time_ns == available + 10'000'000);
        }
    }

    // Old observations cannot be delivered after newer ones by default: a frame
    // that arrives late with an older frame_id is dropped.
    {
        RandomStream jitter(56);
        ObservationPipelineConfig config;
        config.base_delay_ns = 0;
        ObservationPipeline pipeline(config, jitter);
        // F1 captured earlier but becomes available at t=60; F2 available at t=50.
        FOGRE_CHECK(pipeline.submit(make_frame(1, 1, 0, 60), 1) ==
                    FrameSubmissionResult::kAccepted);
        FOGRE_CHECK(pipeline.submit(make_frame(2, 1, 20, 50), 1) ==
                    FrameSubmissionResult::kAccepted);
        auto first = pipeline.poll_delivered(55, 1);
        FOGRE_CHECK(first.size() == 1);
        if (first.size() == 1) {
            FOGRE_CHECK(first[0].frame_id == 2);
        }
        auto second = pipeline.poll_delivered(65, 1);
        FOGRE_CHECK(second.empty());
        FOGRE_CHECK(pipeline.out_of_order_dropped_count() == 1);

        // AllowOutOfOrder policy preserves legacy ready-time delivery for opt-in comparisons.
        RandomStream jitter_legacy(56);
        config.order_policy = ObservationOrderPolicy::kAllowOutOfOrder;
        ObservationPipeline legacy(config, jitter_legacy);
        FOGRE_CHECK(legacy.submit(make_frame(1, 1, 0, 60), 1) == FrameSubmissionResult::kAccepted);
        FOGRE_CHECK(legacy.submit(make_frame(2, 1, 20, 50), 1) == FrameSubmissionResult::kAccepted);
        auto legacy_first = legacy.poll_delivered(55, 1);
        FOGRE_CHECK(legacy_first.size() == 1 && legacy_first[0].frame_id == 2);
        auto legacy_second = legacy.poll_delivered(65, 1);
        FOGRE_CHECK(legacy_second.size() == 1 && legacy_second[0].frame_id == 1);
        FOGRE_CHECK(legacy.out_of_order_dropped_count() == 0);
    }

    // Stale generation rejection on submit and discarding of queued old frames on poll.
    {
        ObservationPipelineConfig config;
        config.base_delay_ns = 10'000'000;
        config.capacity = 4;
        RandomStream jitter(33);
        ObservationPipeline pipeline(config, jitter);
        FOGRE_CHECK(pipeline.submit(make_frame(1, 1, 0), 2) ==
                    FrameSubmissionResult::kStaleGeneration);
        FOGRE_CHECK(pipeline.pending_count() == 0);
        FOGRE_CHECK(pipeline.stale_rejected_count() == 1);

        FOGRE_CHECK(pipeline.submit(make_frame(2, 2, 0), 2) == FrameSubmissionResult::kAccepted);
        FOGRE_CHECK(pipeline.submit(make_frame(3, 2, 0), 2) == FrameSubmissionResult::kAccepted);
        auto discarded = pipeline.poll_delivered(100'000'000, 3);
        FOGRE_CHECK(discarded.empty());
        FOGRE_CHECK(pipeline.pending_count() == 0);
        FOGRE_CHECK(pipeline.stale_discarded_count() == 2);
    }

    // Overflow policies and clear().
    {
        ObservationPipelineConfig reject_config;
        reject_config.base_delay_ns = 1'000'000;
        reject_config.capacity = 1;
        reject_config.overflow = OverflowPolicy::kRejectNew;
        RandomStream j1(1);
        ObservationPipeline reject_pipeline(reject_config, j1);
        FOGRE_CHECK(reject_pipeline.submit(make_frame(1, 1, 0), 1) ==
                    FrameSubmissionResult::kAccepted);
        FOGRE_CHECK(reject_pipeline.submit(make_frame(2, 1, 0), 1) ==
                    FrameSubmissionResult::kRejectedFull);
        FOGRE_CHECK(reject_pipeline.pending_count() == 1);
        FOGRE_CHECK(reject_pipeline.rejected_full_count() == 1);
        FOGRE_CHECK(reject_pipeline.dropped_count() == 0);
        auto only = reject_pipeline.poll_delivered(1'000'000, 1);
        FOGRE_CHECK(only.size() == 1);
        if (only.size() == 1) {
            FOGRE_CHECK(only[0].frame_id == 1);
        }

        ObservationPipelineConfig drop_config = reject_config;
        drop_config.overflow = OverflowPolicy::kDropOldest;
        RandomStream j2(1);
        ObservationPipeline drop_pipeline(drop_config, j2);
        FOGRE_CHECK(drop_pipeline.submit(make_frame(1, 1, 0), 1) ==
                    FrameSubmissionResult::kAccepted);
        FOGRE_CHECK(drop_pipeline.submit(make_frame(2, 1, 0), 1) ==
                    FrameSubmissionResult::kAccepted);
        FOGRE_CHECK(drop_pipeline.dropped_count() == 1);
        FOGRE_CHECK(drop_pipeline.rejected_full_count() == 0);
        auto kept = drop_pipeline.poll_delivered(1'000'000, 1);
        FOGRE_CHECK(kept.size() == 1);
        if (kept.size() == 1) {
            FOGRE_CHECK(kept[0].frame_id == 2);
        }

        FOGRE_CHECK(drop_pipeline.submit(make_frame(3, 1, 0), 1) ==
                    FrameSubmissionResult::kAccepted);
        drop_pipeline.clear();
        FOGRE_CHECK(drop_pipeline.pending_count() == 0);
        FOGRE_CHECK(drop_pipeline.dropped_count() == 0);
        FOGRE_CHECK(drop_pipeline.rejected_full_count() == 0);
        FOGRE_CHECK(drop_pipeline.stale_rejected_count() == 0);
        FOGRE_CHECK(drop_pipeline.stale_discarded_count() == 0);
        FOGRE_CHECK(drop_pipeline.poll_delivered(100'000'000, 1).empty());
    }

    return fogrescue::test::summary("test_observation_pipeline");
}
