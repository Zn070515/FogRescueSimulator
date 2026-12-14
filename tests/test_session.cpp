// Acceptance A02/A09 support: immutable world snapshots, pause/resume, reset and session
// generation.
#include "check.hpp"
#include "fogrescue/core/session.hpp"

using fogrescue::core::EventPriority;
using fogrescue::core::SessionConfig;
using fogrescue::core::SimulationSession;
using fogrescue::core::TimeNs;

int main()
{
    SessionConfig config;
    config.physics_step_ns = 2'500'000;
    config.master_seed = 42;
    config.max_events_per_instant = 1024;
    SimulationSession session(config);
    FOGRE_CHECK(session.now_ns() == 0);
    FOGRE_CHECK(session.generation() == 1);
    FOGRE_CHECK(!session.is_paused());

    const auto snapshot0 = session.current_snapshot();
    FOGRE_CHECK(snapshot0 != nullptr);
    if (snapshot0) {
        FOGRE_CHECK(snapshot0->simulation_time_ns == 0);
        FOGRE_CHECK(snapshot0->revision == 0);
        FOGRE_CHECK(snapshot0->session_generation == 1);
        FOGRE_CHECK(snapshot0->competition.session_generation == 1);
        FOGRE_CHECK(snapshot0->physical.vehicle_pose.x_m == 0.0);
    }
    FOGRE_CHECK(session.accepts_generation(1));
    FOGRE_CHECK(!session.accepts_generation(0));
    FOGRE_CHECK(!session.accepts_generation(2));

    // Fixed-step advance commits a new immutable snapshot; old snapshot stays unchanged.
    FOGRE_CHECK(session.step_physics());
    FOGRE_CHECK(session.now_ns() == 2'500'000);
    const auto snapshot1 = session.current_snapshot();
    FOGRE_CHECK(snapshot1 != nullptr);
    FOGRE_CHECK(snapshot1 != snapshot0);
    if (snapshot1) {
        FOGRE_CHECK(snapshot1->simulation_time_ns == 2'500'000);
        FOGRE_CHECK(snapshot1->revision == 1);
        FOGRE_CHECK(snapshot1->session_generation == 1);
    }
    if (snapshot0) {
        FOGRE_CHECK(snapshot0->simulation_time_ns == 0);
        FOGRE_CHECK(snapshot0->revision == 0);
    }

    // Pause freezes time and snapshots; resume continues.
    session.pause();
    FOGRE_CHECK(session.is_paused());
    FOGRE_CHECK(!session.step_physics());
    FOGRE_CHECK(session.now_ns() == 2'500'000);
    FOGRE_CHECK(session.current_snapshot() == snapshot1);
    session.resume();
    FOGRE_CHECK(session.step_physics());
    FOGRE_CHECK(session.now_ns() == 5'000'000);
    const auto snapshot2 = session.current_snapshot();
    FOGRE_CHECK(snapshot2 != nullptr);
    if (snapshot2) {
        FOGRE_CHECK(snapshot2->revision == 2);
        FOGRE_CHECK(snapshot2->simulation_time_ns == 5'000'000);
    }

    // Due-event processing uses session simulation time.
    bool fired = false;
    TimeNs observed_due = -1;
    session.scheduler().schedule_at(session.now_ns(), EventPriority::kSampling, [&](TimeNs due) {
        fired = true;
        observed_due = due;
    });
    const auto stats_now = session.process_due_events();
    FOGRE_CHECK(stats_now.processed == 1);
    FOGRE_CHECK(fired);
    FOGRE_CHECK(observed_due == 5'000'000);

    bool future_fired = false;
    session.scheduler().schedule_after(session.now_ns(), 2'500'000, EventPriority::kCommandArrival,
                                       [&](TimeNs) { future_fired = true; });
    FOGRE_CHECK(session.process_due_events().processed == 0);
    FOGRE_CHECK(!future_fired);
    FOGRE_CHECK(session.step_physics());
    FOGRE_CHECK(session.process_due_events().processed == 1);
    FOGRE_CHECK(future_fired);

    // Reset: generation increments, clock/RNG/scheduler reset, old results are rejected.
    auto& old_stream = session.random_stream("speed_noise");
    const auto first_sample = old_stream.next_u64();
    (void)old_stream.next_u64();
    bool stale_event_fired = false;
    session.scheduler().schedule_at(session.now_ns() + 1, EventPriority::kResultDelivery,
                                    [&](TimeNs) { stale_event_fired = true; });

    const auto old_generation = session.generation();
    const auto old_snapshot = session.current_snapshot();
    session.pause();
    session.reset(1'000'000);

    FOGRE_CHECK(session.generation() == old_generation + 1);
    FOGRE_CHECK(session.now_ns() == 1'000'000);
    FOGRE_CHECK(!session.is_paused());
    FOGRE_CHECK(session.scheduler().is_empty());
    FOGRE_CHECK(!session.accepts_generation(old_generation));
    FOGRE_CHECK(session.accepts_generation(session.generation()));
    FOGRE_CHECK(!stale_event_fired);

    const auto fresh_snapshot = session.current_snapshot();
    FOGRE_CHECK(fresh_snapshot != nullptr);
    if (fresh_snapshot) {
        FOGRE_CHECK(fresh_snapshot->revision == 0);
        FOGRE_CHECK(fresh_snapshot->simulation_time_ns == 1'000'000);
        FOGRE_CHECK(fresh_snapshot->session_generation == session.generation());
        FOGRE_CHECK(fresh_snapshot->competition.session_generation == session.generation());
    }
    if (old_snapshot) {
        FOGRE_CHECK(old_snapshot->session_generation == old_generation);
    }

    auto& new_stream = session.random_stream("speed_noise");
    FOGRE_CHECK(new_stream.next_u64() == first_sample);
    FOGRE_CHECK(session.step_physics());
    FOGRE_CHECK(session.now_ns() == 3'500'000);
    FOGRE_CHECK(session.process_due_events().processed == 0);
    FOGRE_CHECK(!stale_event_fired);

    // Second reset increments again and keeps old generation rejected.
    const auto second_generation = session.generation();
    session.reset();
    FOGRE_CHECK(session.generation() == second_generation + 1);
    FOGRE_CHECK(!session.accepts_generation(second_generation));
    FOGRE_CHECK(session.now_ns() == 0);

    return fogrescue::test::summary("test_session");
}
