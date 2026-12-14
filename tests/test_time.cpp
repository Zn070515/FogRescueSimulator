// Acceptance A02: fixed-step simulation clock and rational periodic timestamps.
#include <limits>
#include <stdexcept>

#include "check.hpp"
#include "fogrescue/core/time.hpp"

using fogrescue::core::kDefaultPhysicsStepNs;
using fogrescue::core::kNsPerSecond;
using fogrescue::core::periodic_time_ns;
using fogrescue::core::RationalRate;
using fogrescue::core::SimClock;

namespace {

template <typename Exception, typename Fn>
bool throws_as(Fn&& fn)
{
    try {
        fn();
        return false;
    } catch (Exception const&) {
        return true;
    } catch (...) {
        return false;
    }
}

bool throws_invalid_argument(auto&& fn)
{
    return throws_as<std::invalid_argument>(fn);
}

}  // namespace

int main()
{
    // Rational periodic timestamps: exact integer floor, no cumulative drift.
    const RationalRate hz50{50, 1};
    FOGRE_CHECK(periodic_time_ns(0, 0, hz50) == 0);
    FOGRE_CHECK(periodic_time_ns(0, 1, hz50) == 20'000'000);
    FOGRE_CHECK(periodic_time_ns(0, 8, hz50) == 160'000'000);
    FOGRE_CHECK(periodic_time_ns(1'000'000, 2, hz50) == 41'000'000);

    const RationalRate hz30{30, 1};
    FOGRE_CHECK(periodic_time_ns(0, 0, hz30) == 0);
    FOGRE_CHECK(periodic_time_ns(0, 1, hz30) == 33'333'333);
    FOGRE_CHECK(periodic_time_ns(0, 2, hz30) == 66'666'666);
    FOGRE_CHECK(periodic_time_ns(0, 3, hz30) == 100'000'000);
    FOGRE_CHECK(periodic_time_ns(0, 30, hz30) == 1'000'000'000);
    FOGRE_CHECK(periodic_time_ns(0, 300, hz30) == 10'000'000'000);
    FOGRE_CHECK(periodic_time_ns(0, 2999, hz30) == 99'966'666'666);
    FOGRE_CHECK(periodic_time_ns(0, 3000, hz30) == 100'000'000'000);

    // NTSC-style rational rate 30000/1001 Hz.
    const RationalRate ntsc{30000, 1001};
    FOGRE_CHECK(periodic_time_ns(0, 1, ntsc) == 33'366'666);
    FOGRE_CHECK(periodic_time_ns(0, 30000, ntsc) == 1'001'000'000'000);

    FOGRE_CHECK(throws_invalid_argument([] { (void)periodic_time_ns(0, 1, RationalRate{0, 1}); }));
    FOGRE_CHECK(throws_invalid_argument([] { (void)periodic_time_ns(0, 1, RationalRate{50, 0}); }));
    FOGRE_CHECK(throws_invalid_argument([&] { (void)periodic_time_ns(0, -1, hz50); }));
    FOGRE_CHECK(throws_as<std::overflow_error>([&] {
        (void)periodic_time_ns(std::numeric_limits<fogrescue::core::TimeNs>::max() - 10, 1, hz50);
    }));

    // Fixed-step clock.
    SimClock clock;
    FOGRE_CHECK(clock.physics_step_ns() == kDefaultPhysicsStepNs);
    FOGRE_CHECK(clock.now_ns() == 0);
    FOGRE_CHECK(clock.step_count() == 0);
    FOGRE_CHECK(!clock.is_paused());
    FOGRE_CHECK(clock.step());
    FOGRE_CHECK(clock.now_ns() == 2'500'000);
    FOGRE_CHECK(clock.step_count() == 1);

    // Pause freezes simulation time; stepping returns false.
    clock.pause();
    FOGRE_CHECK(clock.is_paused());
    FOGRE_CHECK(!clock.step());
    FOGRE_CHECK(clock.now_ns() == 2'500'000);
    FOGRE_CHECK(clock.step_count() == 1);
    clock.resume();
    FOGRE_CHECK(clock.step());
    FOGRE_CHECK(clock.now_ns() == 5'000'000);

    SimClock reset_clock;
    reset_clock.pause();
    reset_clock.reset(1234);
    FOGRE_CHECK(reset_clock.now_ns() == 1234);
    FOGRE_CHECK(reset_clock.step_count() == 0);
    FOGRE_CHECK(!reset_clock.is_paused());

    // advance_to moves only whole fixed steps up to the target.
    SimClock to10;
    FOGRE_CHECK(to10.advance_to(10'000'000) == 4);
    FOGRE_CHECK(to10.now_ns() == 10'000'000);

    SimClock to9;
    FOGRE_CHECK(to9.advance_to(9'999'999) == 3);
    FOGRE_CHECK(to9.now_ns() == 7'500'000);

    SimClock backwards;
    backwards.advance_to(5'000'000);
    FOGRE_CHECK(backwards.advance_to(2'000'000) == 0);
    FOGRE_CHECK(backwards.now_ns() == 5'000'000);

    // 30 Hz tick at 33.333333 ms cannot be delivered before its due time on a 2.5 ms grid.
    SimClock quantized;
    const auto due = periodic_time_ns(0, 1, hz30);
    FOGRE_CHECK(quantized.advance_to(due) == 13);
    FOGRE_CHECK(quantized.now_ns() == 32'500'000);
    FOGRE_CHECK(quantized.now_ns() < due);
    FOGRE_CHECK(quantized.step());
    FOGRE_CHECK(quantized.now_ns() == 35'000'000);
    FOGRE_CHECK(quantized.now_ns() >= due);

    FOGRE_CHECK(throws_invalid_argument([] { SimClock bad{0}; }));
    FOGRE_CHECK(throws_invalid_argument([] { SimClock bad{-1}; }));

    // Timestamp overflow is detected before mutating clock state.
    {
        SimClock near_max;
        near_max.reset(std::numeric_limits<fogrescue::core::TimeNs>::max() - 1'000'000);
        const auto before = near_max.now_ns();
        FOGRE_CHECK(throws_as<std::overflow_error>([&] { (void)near_max.step(); }));
        FOGRE_CHECK(near_max.now_ns() == before);
        FOGRE_CHECK(near_max.step_count() == 0);

        SimClock to_max;
        to_max.reset(std::numeric_limits<fogrescue::core::TimeNs>::max() - 10'000'000);
        FOGRE_CHECK(to_max.advance_to(std::numeric_limits<fogrescue::core::TimeNs>::max()) == 4);
        FOGRE_CHECK(to_max.now_ns() == std::numeric_limits<fogrescue::core::TimeNs>::max());
        FOGRE_CHECK(throws_as<std::overflow_error>([&] { (void)to_max.step(); }));
    }

    return fogrescue::test::summary("test_time");
}
