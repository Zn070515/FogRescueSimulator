#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <queue>
#include <vector>

#include "fogrescue/core/time.hpp"

namespace fogrescue::core {

/// Processing order for events sharing the same timestamp (lower value first).
enum class EventPriority : std::uint8_t {
    kWorldAdvance = 0,
    kSampling = 10,
    kObservationDelivery = 20,
    kAlgorithmSchedule = 30,
    kResultDelivery = 40,
    kCommandArrival = 50,
    kCustom = 100,
};

struct EventHandle
{
    std::uint64_t id = 0;
};

/// Deterministic discrete-event scheduler ordered by
/// (due_time_ns, priority, insertion sequence).
class EventScheduler
{
   public:
    using Callback = std::function<void(TimeNs due_time_ns)>;

    struct ProcessStats
    {
        std::size_t processed = 0;
        bool limit_hit = false;
    };

    EventScheduler() = default;

    /// Schedules an event at an absolute simulation timestamp.
    /// Throws std::invalid_argument when callback is empty.
    auto schedule_at(TimeNs due_time_ns, EventPriority priority, Callback callback) -> EventHandle;

    /// Convenience wrapper around schedule_at().
    /// Throws std::invalid_argument for negative delay_ns or empty callback.
    auto schedule_after(TimeNs now_ns, DurationNs delay_ns, EventPriority priority,
                        Callback callback) -> EventHandle;

    /// Executes all events with due_time_ns <= now_ns in deterministic order.
    /// Follow-up events scheduled by callbacks at <= now_ns are processed in the
    /// same call, bounded by max_events to prevent unbounded same-instant recursion.
    auto process_due(TimeNs now_ns, std::size_t max_events = 1024) -> ProcessStats;

    auto pending_count() const noexcept -> std::size_t;
    auto next_due_time_ns() const noexcept -> std::optional<TimeNs>;
    auto is_empty() const noexcept -> bool;

    /// Clears pending events and resets event/sequence counters.
    void clear() noexcept;

   private:
    struct Entry
    {
        TimeNs due_time_ns = 0;
        int priority = 0;
        std::uint64_t sequence = 0;
        Callback callback;
    };

    struct Compare
    {
        bool operator()(Entry const& a, Entry const& b) const noexcept;
    };

    std::priority_queue<Entry, std::vector<Entry>, Compare> queue_;
    std::uint64_t next_id_ = 1;
    std::uint64_t next_sequence_ = 1;
};

}  // namespace fogrescue::core
