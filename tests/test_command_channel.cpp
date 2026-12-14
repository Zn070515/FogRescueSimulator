// Acceptance A03/A04/A10: command delay, jitter, noise and provenance trace.
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <vector>

#include "check.hpp"
#include "fogrescue/core/command_channel.hpp"

using fogrescue::core::CommandChannel;
using fogrescue::core::CommandChannelConfig;
using fogrescue::core::CommandNoiseConfig;
using fogrescue::core::ControlCommandDraft;
using fogrescue::core::OverflowPolicy;
using fogrescue::core::RandomStream;
using fogrescue::core::SteeringKind;
using fogrescue::core::SubmissionResult;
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

ControlCommandDraft make_draft(std::uint64_t sequence, TimeNs issued, std::uint64_t generation)
{
    ControlCommandDraft draft;
    draft.speed_mps = 1.5;
    draft.steering_kind = SteeringKind::kFrontWheelRad;
    draft.steering_value = 0.2;
    draft.issued_time_ns = issued;
    draft.sequence = sequence;
    draft.session_generation = generation;
    return draft;
}

}  // namespace

int main()
{
    // Configuration validation.
    FOGRE_CHECK(throws_invalid_argument([] {
        RandomStream j(1), s(2), t(3);
        CommandChannelConfig config;
        config.base_delay_ns = -1;
        CommandChannel bad(config, j, s, t);
    }));
    FOGRE_CHECK(throws_invalid_argument([] {
        RandomStream j(1), s(2), t(3);
        CommandChannelConfig config;
        config.max_jitter_ns = -1;
        CommandChannel bad(config, j, s, t);
    }));
    FOGRE_CHECK(throws_invalid_argument([] {
        RandomStream j(1), s(2), t(3);
        CommandChannelConfig config;
        config.capacity = 0;
        CommandChannel bad(config, j, s, t);
    }));

    // Fixed 40 ms delay, zero noise: full provenance trace, never early.
    {
        RandomStream jitter(1);
        RandomStream speed_noise(2);
        RandomStream steer_noise(3);
        CommandChannelConfig config;
        config.base_delay_ns = 40'000'000;
        config.noise = CommandNoiseConfig{0.0, 0.0};
        CommandChannel channel(config, jitter, speed_noise, steer_noise);

        ControlCommandDraft draft = make_draft(7, 10'000'000, 1);
        draft.steering_kind = SteeringKind::kYawRateRadPerS;
        draft.speed_mps = 1.5;
        draft.steering_value = 0.25;
        FOGRE_CHECK(channel.submit(draft, 1) == SubmissionResult::kAccepted);
        FOGRE_CHECK(channel.pending_count() == 1);

        auto early = channel.collect_effective(10'000'000 + 39'999'999);
        FOGRE_CHECK(early.empty());
        FOGRE_CHECK(channel.pending_count() == 1);

        auto due = channel.collect_effective(10'000'000 + 40'000'000);
        FOGRE_CHECK(due.size() == 1);
        if (due.size() == 1) {
            FOGRE_CHECK(due[0].steering_kind == SteeringKind::kYawRateRadPerS);
            FOGRE_CHECK(due[0].command_sequence == 7);
            FOGRE_CHECK(due[0].session_generation == 1);
            FOGRE_CHECK(due[0].issued_time_ns == 10'000'000);
            FOGRE_CHECK(due[0].target_effective_time_ns == 10'000'000 + 40'000'000);
            FOGRE_CHECK(due[0].actual_effective_time_ns == 10'000'000 + 40'000'000);
            FOGRE_CHECK(due[0].original_speed_mps == 1.5);
            FOGRE_CHECK(due[0].original_steering_value == 0.25);
            FOGRE_CHECK(due[0].speed_noise_delta_mps == 0.0);
            FOGRE_CHECK(due[0].steering_noise_delta == 0.0);
            FOGRE_CHECK(due[0].effective_speed_mps == 1.5);
            FOGRE_CHECK(due[0].effective_steering_value == 0.25);
        }
        FOGRE_CHECK(channel.pending_count() == 0);
        FOGRE_CHECK(channel.collect_effective(100'000'000).empty());

        // Zero noise and zero jitter did not consume RNG streams.
        RandomStream jitter_fresh(1);
        RandomStream speed_fresh(2);
        RandomStream steer_fresh(3);
        FOGRE_CHECK(jitter.next_u64() == jitter_fresh.next_u64());
        FOGRE_CHECK(speed_noise.next_u64() == speed_fresh.next_u64());
        FOGRE_CHECK(steer_noise.next_u64() == steer_fresh.next_u64());
    }

    // Stale session generation is rejected without entering the queue.
    {
        RandomStream jitter(1), speed_noise(2), steer_noise(3);
        CommandChannelConfig config;
        config.base_delay_ns = 1'000'000;
        CommandChannel channel(config, jitter, speed_noise, steer_noise);
        FOGRE_CHECK(channel.submit(make_draft(1, 0, 1), 2) == SubmissionResult::kStaleGeneration);
        FOGRE_CHECK(channel.pending_count() == 0);
        FOGRE_CHECK(channel.stale_rejected_count() == 1);
        FOGRE_CHECK(channel.submit(make_draft(2, 0, 2), 2) == SubmissionResult::kAccepted);
        FOGRE_CHECK(channel.pending_count() == 1);
    }

    // Non-negative bounded jitter, deterministic with the same seed, ordered by ready time.
    {
        CommandChannelConfig config;
        config.base_delay_ns = 40'000'000;
        config.max_jitter_ns = 5'000'000;
        config.capacity = 64;

        RandomStream jitter_a(42), speed_a(5), steer_a(6);
        CommandChannel channel_a(config, jitter_a, speed_a, steer_a);
        RandomStream jitter_b(42), speed_b(5), steer_b(6);
        CommandChannel channel_b(config, jitter_b, speed_b, steer_b);

        for (std::uint64_t i = 0; i < 20; ++i) {
            ControlCommandDraft draft = make_draft(i + 1, 0, 1);
            draft.speed_mps = static_cast<double>(i);
            FOGRE_CHECK(channel_a.submit(draft, 1) == SubmissionResult::kAccepted);
            FOGRE_CHECK(channel_b.submit(draft, 1) == SubmissionResult::kAccepted);
        }
        FOGRE_CHECK(channel_a.collect_effective(39'999'999).empty());
        auto due_a = channel_a.collect_effective(45'000'000);
        auto due_b = channel_b.collect_effective(45'000'000);
        FOGRE_CHECK(due_a.size() == due_b.size());
        FOGRE_CHECK(due_a.size() + channel_a.out_of_order_rejected_count() == 20U);
        FOGRE_CHECK(channel_b.out_of_order_rejected_count() ==
                    channel_a.out_of_order_rejected_count());
        if (due_a.size() == due_b.size()) {
            TimeNs previous_target = -1;
            std::uint64_t previous_sequence = 0;
            for (std::size_t i = 0; i < due_a.size(); ++i) {
                FOGRE_CHECK(due_a[i].target_effective_time_ns == due_b[i].target_effective_time_ns);
                FOGRE_CHECK(due_a[i].command_sequence == due_b[i].command_sequence);
                FOGRE_CHECK(due_a[i].command_sequence > previous_sequence);
                FOGRE_CHECK(due_a[i].target_effective_time_ns >= 40'000'000);
                FOGRE_CHECK(due_a[i].target_effective_time_ns <= 45'000'000);
                FOGRE_CHECK(due_a[i].actual_effective_time_ns == 45'000'000);
                FOGRE_CHECK(due_a[i].actual_effective_time_ns >= due_a[i].target_effective_time_ns);
                FOGRE_CHECK(due_a[i].target_effective_time_ns >= previous_target);
                previous_target = due_a[i].target_effective_time_ns;
                previous_sequence = due_a[i].command_sequence;
            }
        }
    }

    // Invalid (NaN/Inf/unknown-kind) commands are rejected before queueing.
    {
        CommandChannelConfig config;
        config.base_delay_ns = 1'000'000;
        RandomStream jitter(1), speed_noise(2), steer_noise(3);
        CommandChannel channel(config, jitter, speed_noise, steer_noise);

        ControlCommandDraft nan_speed = make_draft(1, 0, 1);
        nan_speed.speed_mps = std::numeric_limits<double>::quiet_NaN();
        FOGRE_CHECK(channel.submit(nan_speed, 1) == SubmissionResult::kInvalidCommand);
        ControlCommandDraft inf_steer = make_draft(2, 0, 1);
        inf_steer.steering_value = std::numeric_limits<double>::infinity();
        FOGRE_CHECK(channel.submit(inf_steer, 1) == SubmissionResult::kInvalidCommand);
        ControlCommandDraft bad_kind = make_draft(3, 0, 1);
        bad_kind.steering_kind = static_cast<SteeringKind>(99);
        FOGRE_CHECK(channel.submit(bad_kind, 1) == SubmissionResult::kInvalidCommand);
        FOGRE_CHECK(channel.pending_count() == 0);
        FOGRE_CHECK(channel.invalid_rejected_count() == 3);
        FOGRE_CHECK(channel.collect_effective(1'000'000).empty());
        channel.clear();
        FOGRE_CHECK(channel.invalid_rejected_count() == 0);
    }

    // Older-sequence commands arriving after a newer sequence are discarded.
    {
        CommandChannelConfig config;
        config.base_delay_ns = 0;
        RandomStream jitter(1), speed_noise(2), steer_noise(3);
        CommandChannel channel(config, jitter, speed_noise, steer_noise);
        FOGRE_CHECK(channel.submit(make_draft(2, 0, 1), 1) == SubmissionResult::kAccepted);
        FOGRE_CHECK(channel.submit(make_draft(1, 0, 1), 1) == SubmissionResult::kAccepted);
        auto due = channel.collect_effective(0);
        FOGRE_CHECK(due.size() == 1);
        if (due.size() == 1) {
            FOGRE_CHECK(due[0].command_sequence == 2);
        }
        FOGRE_CHECK(channel.out_of_order_rejected_count() == 1);
        FOGRE_CHECK(channel.submit(make_draft(3, 0, 1), 1) == SubmissionResult::kAccepted);
        auto next = channel.collect_effective(0);
        FOGRE_CHECK(next.size() == 1);
        if (next.size() == 1) {
            FOGRE_CHECK(next[0].command_sequence == 3);
        }
        channel.clear();
        FOGRE_CHECK(channel.out_of_order_rejected_count() == 0);
        FOGRE_CHECK(channel.submit(make_draft(1, 0, 1), 1) == SubmissionResult::kAccepted);
        auto after_clear = channel.collect_effective(0);
        FOGRE_CHECK(after_clear.size() == 1);
    }

    // Noise is applied once per delivered command, not per collect/physics step.
    {
        CommandChannelConfig config;
        config.base_delay_ns = 40'000'000;
        config.noise = CommandNoiseConfig{0.05, 0.008726646};
        config.capacity = 8;

        RandomStream jitter_a(10), speed_a(11), steer_a(12);
        CommandChannel channel_a(config, jitter_a, speed_a, steer_a);
        RandomStream jitter_b(10), speed_b(11), steer_b(12);
        CommandChannel channel_b(config, jitter_b, speed_b, steer_b);

        FOGRE_CHECK(channel_a.submit(make_draft(1, 0, 1), 1) == SubmissionResult::kAccepted);
        FOGRE_CHECK(channel_a.submit(make_draft(2, 40'000'000, 1), 1) ==
                    SubmissionResult::kAccepted);
        FOGRE_CHECK(channel_b.submit(make_draft(1, 0, 1), 1) == SubmissionResult::kAccepted);
        FOGRE_CHECK(channel_b.submit(make_draft(2, 40'000'000, 1), 1) ==
                    SubmissionResult::kAccepted);

        auto first_a = channel_a.collect_effective(40'000'000);
        FOGRE_CHECK(first_a.size() == 1);
        // Intermediate physics-step collect calls with nothing due must not draw noise.
        FOGRE_CHECK(channel_a.collect_effective(42'500'000).empty());
        FOGRE_CHECK(channel_a.collect_effective(45'000'000).empty());
        FOGRE_CHECK(channel_a.collect_effective(47'500'000).empty());
        auto second_a = channel_a.collect_effective(80'000'000);
        FOGRE_CHECK(second_a.size() == 1);

        auto first_b = channel_b.collect_effective(40'000'000);
        auto second_b = channel_b.collect_effective(80'000'000);
        FOGRE_CHECK(first_b.size() == 1);
        FOGRE_CHECK(second_b.size() == 1);
        if (first_a.size() == 1 && first_b.size() == 1) {
            FOGRE_CHECK(first_a[0].speed_noise_delta_mps != 0.0);
            FOGRE_CHECK(first_a[0].effective_speed_mps ==
                        first_a[0].original_speed_mps + first_a[0].speed_noise_delta_mps);
            FOGRE_CHECK(first_a[0].effective_steering_value ==
                        first_a[0].original_steering_value + first_a[0].steering_noise_delta);
            FOGRE_CHECK(first_a[0].speed_noise_delta_mps == first_b[0].speed_noise_delta_mps);
            FOGRE_CHECK(first_a[0].steering_noise_delta == first_b[0].steering_noise_delta);
        }
        if (second_a.size() == 1 && second_b.size() == 1) {
            FOGRE_CHECK(second_a[0].speed_noise_delta_mps == second_b[0].speed_noise_delta_mps);
            FOGRE_CHECK(second_a[0].steering_noise_delta == second_b[0].steering_noise_delta);
            if (first_a.size() == 1) {
                FOGRE_CHECK(second_a[0].speed_noise_delta_mps != first_a[0].speed_noise_delta_mps);
            }
        }
    }

    // Bounded queue policies and clear().
    {
        CommandChannelConfig reject_config;
        reject_config.base_delay_ns = 10'000'000;
        reject_config.capacity = 1;
        reject_config.overflow = OverflowPolicy::kRejectNew;
        RandomStream j1(1), s1(2), t1(3);
        CommandChannel reject_channel(reject_config, j1, s1, t1);
        FOGRE_CHECK(reject_channel.submit(make_draft(1, 0, 1), 1) == SubmissionResult::kAccepted);
        FOGRE_CHECK(reject_channel.submit(make_draft(2, 0, 1), 1) ==
                    SubmissionResult::kRejectedFull);
        FOGRE_CHECK(reject_channel.pending_count() == 1);
        FOGRE_CHECK(reject_channel.rejected_full_count() == 1);
        FOGRE_CHECK(reject_channel.dropped_count() == 0);
        auto only = reject_channel.collect_effective(10'000'000);
        FOGRE_CHECK(only.size() == 1);
        if (only.size() == 1) {
            FOGRE_CHECK(only[0].command_sequence == 1);
        }

        CommandChannelConfig drop_config = reject_config;
        drop_config.overflow = OverflowPolicy::kDropOldest;
        RandomStream j2(1), s2(2), t2(3);
        CommandChannel drop_channel(drop_config, j2, s2, t2);
        FOGRE_CHECK(drop_channel.submit(make_draft(1, 0, 1), 1) == SubmissionResult::kAccepted);
        FOGRE_CHECK(drop_channel.submit(make_draft(2, 0, 1), 1) == SubmissionResult::kAccepted);
        FOGRE_CHECK(drop_channel.dropped_count() == 1);
        FOGRE_CHECK(drop_channel.rejected_full_count() == 0);
        auto kept = drop_channel.collect_effective(10'000'000);
        FOGRE_CHECK(kept.size() == 1);
        if (kept.size() == 1) {
            FOGRE_CHECK(kept[0].command_sequence == 2);
        }

        FOGRE_CHECK(drop_channel.submit(make_draft(3, 0, 1), 1) == SubmissionResult::kAccepted);
        FOGRE_CHECK(drop_channel.submit(make_draft(4, 0, 1), 2) ==
                    SubmissionResult::kStaleGeneration);
        drop_channel.clear();
        FOGRE_CHECK(drop_channel.pending_count() == 0);
        FOGRE_CHECK(drop_channel.dropped_count() == 0);
        FOGRE_CHECK(drop_channel.rejected_full_count() == 0);
        FOGRE_CHECK(drop_channel.stale_rejected_count() == 0);
        FOGRE_CHECK(drop_channel.collect_effective(100'000'000).empty());
    }

    return fogrescue::test::summary("test_command_channel");
}
