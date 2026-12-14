// Acceptance A03/A09 support: deterministic event ordering and bounded zero-delay handling.
#include <functional>
#include <memory>
#include <stdexcept>
#include <vector>

#include "check.hpp"
#include "fogrescue/core/event_scheduler.hpp"

using fogrescue::core::EventPriority;
using fogrescue::core::EventScheduler;
using fogrescue::core::TimeNs;

int main()
{
    EventScheduler scheduler;
    FOGRE_CHECK(scheduler.is_empty());
    FOGRE_CHECK(scheduler.pending_count() == 0);
    FOGRE_CHECK(!scheduler.next_due_time_ns().has_value());

    std::vector<int> order;
    const auto first =
        scheduler.schedule_at(10, EventPriority::kSampling, [&](TimeNs) { order.push_back(1); });
    const auto second = scheduler.schedule_at(5, EventPriority::kCommandArrival,
                                              [&](TimeNs) { order.push_back(2); });
    const auto third = scheduler.schedule_at(10, EventPriority::kObservationDelivery,
                                             [&](TimeNs) { order.push_back(3); });
    const auto fourth =
        scheduler.schedule_at(10, EventPriority::kSampling, [&](TimeNs) { order.push_back(4); });

    FOGRE_CHECK(first.id != 0);
    FOGRE_CHECK(first.id != second.id && second.id != third.id && third.id != fourth.id);
    FOGRE_CHECK(scheduler.pending_count() == 4);
    FOGRE_CHECK(scheduler.next_due_time_ns().has_value());
    FOGRE_CHECK(*scheduler.next_due_time_ns() == 5);

    auto stats = scheduler.process_due(4);
    FOGRE_CHECK(stats.processed == 0);
    FOGRE_CHECK(!stats.limit_hit);
    FOGRE_CHECK(order.empty());

    stats = scheduler.process_due(10);
    FOGRE_CHECK(stats.processed == 4);
    FOGRE_CHECK(!stats.limit_hit);
    FOGRE_CHECK(order.size() == 4);
    if (order.size() == 4) {
        FOGRE_CHECK(order[0] == 2);
        FOGRE_CHECK(order[1] == 1);
        FOGRE_CHECK(order[2] == 4);
        FOGRE_CHECK(order[3] == 3);
    }
    FOGRE_CHECK(scheduler.is_empty());
    stats = scheduler.process_due(10);
    FOGRE_CHECK(stats.processed == 0);

    // Callback receives the scheduled due timestamp, not the processing time.
    TimeNs observed_due = -1;
    scheduler.schedule_at(20, EventPriority::kCustom, [&](TimeNs due) { observed_due = due; });
    scheduler.process_due(35);
    FOGRE_CHECK(observed_due == 20);

    // A zero-delay follow-up event scheduled by a callback is processed in the same call,
    // ordered by priority and sequence after the current event.
    std::vector<int> zero_order;
    scheduler.schedule_at(100, EventPriority::kAlgorithmSchedule, [&](TimeNs due) {
        zero_order.push_back(1);
        scheduler.schedule_at(due, EventPriority::kResultDelivery,
                              [&](TimeNs) { zero_order.push_back(3); });
        scheduler.schedule_at(due, EventPriority::kAlgorithmSchedule,
                              [&](TimeNs) { zero_order.push_back(2); });
    });
    stats = scheduler.process_due(100);
    FOGRE_CHECK(stats.processed == 3);
    FOGRE_CHECK(!stats.limit_hit);
    FOGRE_CHECK(zero_order.size() == 3);
    if (zero_order.size() == 3) {
        FOGRE_CHECK(zero_order[0] == 1);
        FOGRE_CHECK(zero_order[1] == 2);
        FOGRE_CHECK(zero_order[2] == 3);
    }

    // Endless same-instant recursion is bounded and reported via limit_hit.
    EventScheduler self_loop;
    auto reschedule = std::make_shared<std::function<void(TimeNs)>>();
    *reschedule = [&](TimeNs due) {
        self_loop.schedule_at(due, EventPriority::kCustom, *reschedule);
    };
    self_loop.schedule_at(0, EventPriority::kCustom, *reschedule);

    const auto bounded = self_loop.process_due(0, 5);
    FOGRE_CHECK(bounded.processed == 5);
    FOGRE_CHECK(bounded.limit_hit);
    FOGRE_CHECK(self_loop.pending_count() == 1);
    FOGRE_CHECK(self_loop.next_due_time_ns().has_value());
    FOGRE_CHECK(*self_loop.next_due_time_ns() == 0);
    const auto bounded_again = self_loop.process_due(0, 2);
    FOGRE_CHECK(bounded_again.processed == 2);
    FOGRE_CHECK(bounded_again.limit_hit);
    self_loop.clear();
    FOGRE_CHECK(self_loop.is_empty());

    // schedule_after enforces non-negative delays; empty callbacks are rejected.
    EventScheduler after;
    bool bad_delay = false;
    try {
        after.schedule_after(100, -1, EventPriority::kCustom, [](TimeNs) {});
    } catch (std::invalid_argument const&) {
        bad_delay = true;
    }
    FOGRE_CHECK(bad_delay);
    auto zero_due = after.schedule_after(100, 0, EventPriority::kCustom, [](TimeNs) {});
    FOGRE_CHECK(zero_due.id != 0);
    FOGRE_CHECK(after.next_due_time_ns().has_value() && *after.next_due_time_ns() == 100);
    after.schedule_after(100, 40, EventPriority::kCustom, [](TimeNs) {});
    const auto after_stats = after.process_due(140);
    FOGRE_CHECK(after_stats.processed == 2);
    bool empty_cb = false;
    try {
        after.schedule_at(0, EventPriority::kCustom, {});
    } catch (std::invalid_argument const&) {
        empty_cb = true;
    }
    FOGRE_CHECK(empty_cb);

    scheduler.clear();
    FOGRE_CHECK(scheduler.is_empty());
    FOGRE_CHECK(scheduler.pending_count() == 0);

    return fogrescue::test::summary("test_event_scheduler");
}
