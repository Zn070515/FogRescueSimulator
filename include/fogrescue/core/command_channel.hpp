#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include "fogrescue/core/delay_queue.hpp"
#include "fogrescue/core/random.hpp"
#include "fogrescue/core/time.hpp"

namespace fogrescue::core {

/// Draft command emitted by the upstream controller (experimental contract, docs/05).
struct ControlCommandDraft
{
    double speed_mps = 0.0;
    SteeringKind steering_kind = SteeringKind::kFrontWheelRad;
    double steering_value = 0.0;
    TimeNs issued_time_ns = 0;
    std::uint64_t sequence = 0;
    std::uint64_t session_generation = 0;
};

struct CommandChannelConfig
{
    DurationNs base_delay_ns = 0;
    DurationNs max_jitter_ns = 0;  // uniform integer jitter in [0, max_jitter_ns]
    CommandNoiseConfig noise{};
    std::size_t capacity = 256;
    OverflowPolicy overflow = OverflowPolicy::kRejectNew;
};

enum class SubmissionResult {
    kAccepted,
    kRejectedFull,
    kStaleGeneration,
    kInvalidCommand,
};

/// Effective command with perturbation provenance:
/// original command -> delay/jitter -> Gaussian noise -> effective command.
struct AppliedCommand
{
    SteeringKind steering_kind = SteeringKind::kFrontWheelRad;
    std::uint64_t command_sequence = 0;
    std::uint64_t session_generation = 0;
    TimeNs issued_time_ns = 0;
    TimeNs target_effective_time_ns = 0;
    TimeNs actual_effective_time_ns = 0;
    double original_speed_mps = 0.0;
    double original_steering_value = 0.0;
    double speed_noise_delta_mps = 0.0;
    double steering_noise_delta = 0.0;
    double effective_speed_mps = 0.0;
    double effective_steering_value = 0.0;
};

/// Control-command channel combining bounded delay/jitter queue, session-generation
/// filtering and sample-and-hold Gaussian noise injection.
class CommandChannel
{
   public:
    CommandChannel(CommandChannelConfig config, RandomStream& jitter_stream,
                   RandomStream& speed_noise_stream, RandomStream& steering_noise_stream);

    /// Enqueues a command if its generation matches current_session_generation.
    /// Jitter is sampled once here when max_jitter_ns > 0; negative delays are rejected at
    /// construction.
    auto submit(ControlCommandDraft const& draft, std::uint64_t current_session_generation)
        -> SubmissionResult;

    /// Returns commands whose target effective time <= now_ns, ordered by target time and
    /// submission sequence. Noise is sampled once per delivered command (sample-and-hold);
    /// calling this with nothing due does not consume random numbers.
    auto collect_effective(TimeNs now_ns) -> std::vector<AppliedCommand>;

    auto pending_count() const noexcept -> std::size_t;
    auto rejected_full_count() const noexcept -> std::uint64_t;
    auto dropped_count() const noexcept -> std::uint64_t;
    auto stale_rejected_count() const noexcept -> std::uint64_t;
    auto out_of_order_rejected_count() const noexcept -> std::uint64_t;
    auto invalid_rejected_count() const noexcept -> std::uint64_t;

    /// Clears pending commands and counters (for session reset).
    void clear() noexcept;

    /// Drops queued commands from a previous controller epoch without touching
    /// channel counters or delivered-sequence tracking.
    void discard_pending() noexcept;

   private:
    struct Queued
    {
        ControlCommandDraft draft{};
        DurationNs jitter_ns = 0;
    };

    CommandChannelConfig config_;
    RandomStream* jitter_stream_ = nullptr;
    DelayQueue<Queued> queue_;
    CommandNoiseModel noise_model_;
    std::uint64_t stale_rejected_count_ = 0;
    std::uint64_t out_of_order_rejected_count_ = 0;
    std::uint64_t invalid_rejected_count_ = 0;
    bool has_delivered_sequence_ = false;
    std::uint64_t last_delivered_sequence_ = 0;
};

}  // namespace fogrescue::core
