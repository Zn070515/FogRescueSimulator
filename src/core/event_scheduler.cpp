#include "fogrescue/core/event_scheduler.hpp"

#include <limits>
#include <stdexcept>
#include <utility>

namespace fogrescue::core {

auto EventScheduler::Compare::operator()(Entry const& a, Entry const& b) const noexcept -> bool
{
    if (a.due_time_ns != b.due_time_ns) {
        return a.due_time_ns > b.due_time_ns;
    }
    if (a.priority != b.priority) {
        return a.priority > b.priority;
    }
    return a.sequence > b.sequence;
}

auto EventScheduler::schedule_at(TimeNs due_time_ns, EventPriority priority, Callback callback)
    -> EventHandle
{
    if (!callback) {
        throw std::invalid_argument("event callback must not be empty");
    }
    Entry entry;
    entry.due_time_ns = due_time_ns;
    entry.priority = static_cast<int>(priority);
    entry.sequence = next_sequence_++;
    entry.callback = std::move(callback);
    queue_.push(std::move(entry));
    return EventHandle{next_id_++};
}

auto EventScheduler::schedule_after(TimeNs now_ns, DurationNs delay_ns, EventPriority priority,
                                    Callback callback) -> EventHandle
{
    if (delay_ns < 0) {
        throw std::invalid_argument("event delay must be non-negative");
    }
    if (delay_ns > 0 && now_ns > std::numeric_limits<TimeNs>::max() - delay_ns) {
        throw std::overflow_error("event due time overflow");
    }
    return schedule_at(now_ns + delay_ns, priority, std::move(callback));
}

auto EventScheduler::process_due(TimeNs now_ns, std::size_t max_events) -> ProcessStats
{
    ProcessStats stats;
    while (!queue_.empty() && queue_.top().due_time_ns <= now_ns && stats.processed < max_events) {
        Entry entry = queue_.top();
        queue_.pop();
        Callback callback = std::move(entry.callback);
        if (callback) {
            callback(entry.due_time_ns);
        }
        ++stats.processed;
    }
    if (!queue_.empty() && queue_.top().due_time_ns <= now_ns) {
        stats.limit_hit = true;
    }
    return stats;
}

auto EventScheduler::pending_count() const noexcept -> std::size_t
{
    return queue_.size();
}

auto EventScheduler::next_due_time_ns() const noexcept -> std::optional<TimeNs>
{
    if (queue_.empty()) {
        return std::nullopt;
    }
    return queue_.top().due_time_ns;
}

auto EventScheduler::is_empty() const noexcept -> bool
{
    return queue_.empty();
}

void EventScheduler::clear() noexcept
{
    queue_ = decltype(queue_){};
    next_id_ = 1;
    next_sequence_ = 1;
}

}  // namespace fogrescue::core
