// Acceptance A03: non-negative delay/jitter, exact due times, bounded queue policies.
#include <limits>
#include <stdexcept>
#include <vector>

#include "check.hpp"
#include "fogrescue/core/delay_queue.hpp"

using fogrescue::core::DelayQueue;
using fogrescue::core::EnqueueResult;
using fogrescue::core::OverflowPolicy;

int main()
{
    bool zero_capacity = false;
    try {
        DelayQueue<int> bad(0);
    } catch (std::invalid_argument const&) {
        zero_capacity = true;
    }
    FOGRE_CHECK(zero_capacity);

    DelayQueue<int> queue(4);
    FOGRE_CHECK(queue.capacity() == 4);
    FOGRE_CHECK(queue.empty());
    FOGRE_CHECK(queue.size() == 0);

    // 40 ms fixed delay: never delivered early, delivered exactly at ready time.
    constexpr auto kBase = 1'000'000'000;
    FOGRE_CHECK(queue.enqueue(kBase, 40'000'000, 0, 7) == EnqueueResult::kAccepted);
    auto early = queue.pop_due(kBase + 39'999'999);
    FOGRE_CHECK(early.empty());
    FOGRE_CHECK(queue.size() == 1);

    auto due = queue.pop_due(kBase + 40'000'000);
    FOGRE_CHECK(due.size() == 1);
    if (due.size() == 1) {
        FOGRE_CHECK(due[0].payload == 7);
        FOGRE_CHECK(due[0].scheduled_at_ns == kBase);
        FOGRE_CHECK(due[0].ready_at_ns == kBase + 40'000'000);
        FOGRE_CHECK(due[0].sequence == 1);
    }
    FOGRE_CHECK(queue.empty());

    // Negative base delay or jitter is rejected.
    bool negative_base = false;
    bool negative_jitter = false;
    try {
        (void)queue.enqueue(kBase, -1, 0, 1);
    } catch (std::invalid_argument const&) {
        negative_base = true;
    }
    try {
        (void)queue.enqueue(kBase, 0, -1, 1);
    } catch (std::invalid_argument const&) {
        negative_jitter = true;
    }
    FOGRE_CHECK(negative_base);
    FOGRE_CHECK(negative_jitter);

    // Jitter adds to the base delay and is never negative.
    DelayQueue<int> jittered(2);
    FOGRE_CHECK(jittered.enqueue(kBase, 40'000'000, 5'000'000, 11) == EnqueueResult::kAccepted);
    FOGRE_CHECK(jittered.pop_due(kBase + 44'999'999).empty());
    auto jittered_due = jittered.pop_due(kBase + 45'000'000);
    FOGRE_CHECK(jittered_due.size() == 1);
    if (jittered_due.size() == 1) {
        FOGRE_CHECK(jittered_due[0].ready_at_ns == kBase + 45'000'000);
    }

    // Ordering: ready time first, insertion sequence on ties; not-due entries stay queued.
    DelayQueue<char> ordered(8);
    ordered.enqueue(0, 30, 0, 'A');   // ready 30, seq 1
    ordered.enqueue(0, 10, 0, 'B');   // ready 10, seq 2
    ordered.enqueue(0, 10, 0, 'C');   // ready 10, seq 3
    ordered.enqueue(10, 10, 0, 'D');  // ready 20, seq 4
    auto due_at_10 = ordered.pop_due(10);
    FOGRE_CHECK(due_at_10.size() == 2);
    if (due_at_10.size() == 2) {
        FOGRE_CHECK(due_at_10[0].payload == 'B');
        FOGRE_CHECK(due_at_10[1].payload == 'C');
    }
    auto due_at_20 = ordered.pop_due(20);
    FOGRE_CHECK(due_at_20.size() == 1);
    if (due_at_20.size() == 1) {
        FOGRE_CHECK(due_at_20[0].payload == 'D');
    }
    FOGRE_CHECK(ordered.size() == 1);
    auto due_at_30 = ordered.pop_due(30);
    FOGRE_CHECK(due_at_30.size() == 1);
    if (due_at_30.size() == 1) {
        FOGRE_CHECK(due_at_30[0].payload == 'A');
    }

    // Bounded queue: RejectNew keeps existing entries and counts rejection.
    DelayQueue<int> reject_queue(2, OverflowPolicy::kRejectNew);
    FOGRE_CHECK(reject_queue.enqueue(0, 10, 0, 1) == EnqueueResult::kAccepted);
    FOGRE_CHECK(reject_queue.enqueue(0, 20, 0, 2) == EnqueueResult::kAccepted);
    FOGRE_CHECK(reject_queue.enqueue(0, 30, 0, 3) == EnqueueResult::kRejectedFull);
    FOGRE_CHECK(reject_queue.size() == 2);
    FOGRE_CHECK(reject_queue.rejected_count() == 1);
    FOGRE_CHECK(reject_queue.dropped_count() == 0);
    auto rejected_due = reject_queue.pop_due(100);
    FOGRE_CHECK(rejected_due.size() == 2);
    if (rejected_due.size() == 2) {
        FOGRE_CHECK(rejected_due[0].payload == 1);
        FOGRE_CHECK(rejected_due[1].payload == 2);
    }

    // Bounded queue: DropOldest evicts the earliest inserted pending entry.
    DelayQueue<int> drop_queue(2, OverflowPolicy::kDropOldest);
    FOGRE_CHECK(drop_queue.enqueue(0, 10, 0, 1) == EnqueueResult::kAccepted);
    FOGRE_CHECK(drop_queue.enqueue(0, 20, 0, 2) == EnqueueResult::kAccepted);
    FOGRE_CHECK(drop_queue.enqueue(0, 30, 0, 3) == EnqueueResult::kAccepted);
    FOGRE_CHECK(drop_queue.size() == 2);
    FOGRE_CHECK(drop_queue.dropped_count() == 1);
    FOGRE_CHECK(drop_queue.rejected_count() == 0);
    auto dropped_due = drop_queue.pop_due(100);
    FOGRE_CHECK(dropped_due.size() == 2);
    if (dropped_due.size() == 2) {
        FOGRE_CHECK(dropped_due[0].payload == 2);
        FOGRE_CHECK(dropped_due[1].payload == 3);
    }

    // Default policy is RejectNew.
    DelayQueue<int> default_queue(1);
    FOGRE_CHECK(default_queue.enqueue(0, 1, 0, 1) == EnqueueResult::kAccepted);
    FOGRE_CHECK(default_queue.enqueue(0, 1, 0, 2) == EnqueueResult::kRejectedFull);

    // clear() resets items, counters and sequence for a fresh session.
    FOGRE_CHECK(drop_queue.enqueue(0, 1, 0, 9) == EnqueueResult::kAccepted);
    drop_queue.clear();
    FOGRE_CHECK(drop_queue.empty());
    FOGRE_CHECK(drop_queue.dropped_count() == 0);
    FOGRE_CHECK(drop_queue.rejected_count() == 0);
    FOGRE_CHECK(drop_queue.enqueue(0, 1, 0, 42) == EnqueueResult::kAccepted);
    auto after_clear = drop_queue.pop_due(100);
    FOGRE_CHECK(after_clear.size() == 1);
    if (after_clear.size() == 1) {
        FOGRE_CHECK(after_clear[0].payload == 42);
        FOGRE_CHECK(after_clear[0].sequence == 1);
    }

    // Ready-time overflow is rejected without mutating the queue.
    {
        DelayQueue<int> overflow_queue(2);
        bool overflow = false;
        try {
            (void)overflow_queue.enqueue(std::numeric_limits<fogrescue::core::TimeNs>::max() - 5,
                                         10, 0, 1);
        } catch (std::overflow_error const&) {
            overflow = true;
        }
        FOGRE_CHECK(overflow);
        FOGRE_CHECK(overflow_queue.empty());
        bool delay_overflow = false;
        try {
            (void)overflow_queue.enqueue(0, std::numeric_limits<fogrescue::core::DurationNs>::max(),
                                         1, 1);
        } catch (std::overflow_error const&) {
            delay_overflow = true;
        }
        FOGRE_CHECK(delay_overflow);
        FOGRE_CHECK(overflow_queue.empty());
    }

    return fogrescue::test::summary("test_delay_queue");
}
