#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <utility>
#include <vector>

#include "fogrescue/core/time.hpp"

namespace fogrescue::core {

enum class OverflowPolicy {
    kRejectNew,
    kDropOldest,
};

enum class EnqueueResult {
    kAccepted,
    kRejectedFull,
};

/// Bounded delay queue for command/observation pipelines.
/// Each entry is released at scheduled_at_ns + base_delay_ns + jitter_ns;
/// delays and jitter must be non-negative so entries are never delivered early.
template <typename T>
class DelayQueue
{
   public:
    struct Delivered
    {
        TimeNs scheduled_at_ns = 0;
        TimeNs ready_at_ns = 0;
        std::uint64_t sequence = 0;
        T payload{};
    };

    explicit DelayQueue(std::size_t capacity, OverflowPolicy overflow = OverflowPolicy::kRejectNew)
        : capacity_(capacity), overflow_(overflow)
    {
        if (capacity_ == 0) {
            throw std::invalid_argument("delay queue capacity must be positive");
        }
    }

    /// Inserts an entry due at now_ns + base_delay_ns + jitter_ns.
    /// Throws std::invalid_argument when base_delay_ns or jitter_ns is negative.
    auto enqueue(TimeNs now_ns, DurationNs base_delay_ns, DurationNs jitter_ns, T payload)
        -> EnqueueResult
    {
        if (base_delay_ns < 0 || jitter_ns < 0) {
            throw std::invalid_argument("delay and jitter must be non-negative");
        }
        if (base_delay_ns > std::numeric_limits<DurationNs>::max() - jitter_ns) {
            throw std::overflow_error("delay plus jitter overflows");
        }
        const DurationNs total_delay_ns = base_delay_ns + jitter_ns;
        if (now_ns > std::numeric_limits<TimeNs>::max() - total_delay_ns) {
            throw std::overflow_error("scheduled ready time overflows");
        }
        const TimeNs ready_at_ns = now_ns + total_delay_ns;
        if (items_.size() >= capacity_) {
            if (overflow_ == OverflowPolicy::kRejectNew) {
                ++rejected_count_;
                return EnqueueResult::kRejectedFull;
            }
            auto oldest = std::min_element(
                items_.begin(), items_.end(),
                [](Item const& a, Item const& b) { return a.sequence < b.sequence; });
            items_.erase(oldest);
            ++dropped_count_;
        }

        Item item;
        item.scheduled_at_ns = now_ns;
        item.ready_at_ns = ready_at_ns;
        item.sequence = next_sequence_++;
        item.payload = std::move(payload);
        items_.push_back(std::move(item));
        return EnqueueResult::kAccepted;
    }

    /// Removes and returns entries with ready_at_ns <= now_ns, ordered by
    /// (ready_at_ns, insertion sequence). Other entries remain queued.
    auto pop_due(TimeNs now_ns) -> std::vector<Delivered>
    {
        std::vector<Item> remaining;
        remaining.reserve(items_.size());
        std::vector<Delivered> due;

        for (auto& item : items_) {
            if (item.ready_at_ns <= now_ns) {
                due.push_back(Delivered{item.scheduled_at_ns, item.ready_at_ns, item.sequence,
                                        std::move(item.payload)});
            } else {
                remaining.push_back(std::move(item));
            }
        }
        items_ = std::move(remaining);

        std::sort(due.begin(), due.end(), [](Delivered const& a, Delivered const& b) {
            if (a.ready_at_ns != b.ready_at_ns) {
                return a.ready_at_ns < b.ready_at_ns;
            }
            return a.sequence < b.sequence;
        });
        return due;
    }

    auto size() const noexcept -> std::size_t
    {
        return items_.size();
    }

    auto capacity() const noexcept -> std::size_t
    {
        return capacity_;
    }

    auto empty() const noexcept -> bool
    {
        return items_.empty();
    }

    auto dropped_count() const noexcept -> std::uint64_t
    {
        return dropped_count_;
    }

    auto rejected_count() const noexcept -> std::uint64_t
    {
        return rejected_count_;
    }

    /// Clears pending entries, counters and sequence numbering.
    void clear() noexcept
    {
        items_.clear();
        next_sequence_ = 1;
        dropped_count_ = 0;
        rejected_count_ = 0;
    }

   private:
    struct Item
    {
        TimeNs scheduled_at_ns = 0;
        TimeNs ready_at_ns = 0;
        std::uint64_t sequence = 0;
        T payload{};
    };

    std::vector<Item> items_;
    std::size_t capacity_ = 0;
    OverflowPolicy overflow_ = OverflowPolicy::kRejectNew;
    std::uint64_t next_sequence_ = 1;
    std::uint64_t dropped_count_ = 0;
    std::uint64_t rejected_count_ = 0;
};

}  // namespace fogrescue::core
