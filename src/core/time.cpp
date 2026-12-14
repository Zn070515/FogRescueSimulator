#include "fogrescue/core/time.hpp"

#include <limits>
#include <stdexcept>

namespace fogrescue::core {
namespace {

constexpr auto kMaxTime = std::numeric_limits<TimeNs>::max();
constexpr auto kMinTime = std::numeric_limits<TimeNs>::min();
constexpr auto kMaxU64 = std::numeric_limits<std::uint64_t>::max();

auto checked_mul_u64(std::uint64_t a, std::uint64_t b) -> std::uint64_t
{
    if (a != 0 && b > kMaxU64 / a) {
        throw std::overflow_error("simulation timestamp overflow");
    }
    return a * b;
}

auto checked_add_time(TimeNs a, TimeNs b) -> TimeNs
{
    if (b > 0 && a > kMaxTime - b) {
        throw std::overflow_error("simulation timestamp overflow");
    }
    if (b < 0 && a < kMinTime - b) {
        throw std::overflow_error("simulation timestamp underflow");
    }
    return a + b;
}

}  // namespace

auto periodic_time_ns(TimeNs origin_ns, std::int64_t index, RationalRate rate) -> TimeNs
{
    if (rate.numerator_hz == 0 || rate.denominator == 0) {
        throw std::invalid_argument("rational rate must have non-zero numerator and denominator");
    }
    if (index < 0) {
        throw std::invalid_argument("tick index must be non-negative");
    }

    constexpr auto kMaxNsPerSecond = static_cast<std::uint64_t>(kMaxTime);
    if (rate.denominator > kMaxNsPerSecond / static_cast<std::uint64_t>(kNsPerSecond)) {
        throw std::overflow_error("simulation timestamp overflow");
    }

    // Split denominator * 1e9 by numerator_hz to keep intermediate values small:
    // floor(index * denominator * 1e9 / numerator_hz)
    //   = index * (dQ / num) + floor(index * (dQ % num) / num)
    const std::uint64_t dQ = rate.denominator * static_cast<std::uint64_t>(kNsPerSecond);
    const std::uint64_t whole_ns = dQ / rate.numerator_hz;
    const std::uint64_t rem = dQ % rate.numerator_hz;
    const auto idx = static_cast<std::uint64_t>(index);

    const std::uint64_t term1 = checked_mul_u64(idx, whole_ns);
    const std::uint64_t term2 = checked_mul_u64(idx, rem) / rate.numerator_hz;
    if (term1 > kMaxU64 - term2) {
        throw std::overflow_error("simulation timestamp overflow");
    }
    const std::uint64_t offset_ns = term1 + term2;
    if (offset_ns > static_cast<std::uint64_t>(kMaxTime)) {
        throw std::overflow_error("simulation timestamp overflow");
    }
    return checked_add_time(origin_ns, static_cast<TimeNs>(offset_ns));
}

SimClock::SimClock(DurationNs physics_step_ns) : physics_step_ns_(physics_step_ns)
{
    if (physics_step_ns_ <= 0) {
        throw std::invalid_argument("physics step must be positive");
    }
}

auto SimClock::now_ns() const noexcept -> TimeNs
{
    return current_ns_;
}

auto SimClock::physics_step_ns() const noexcept -> DurationNs
{
    return physics_step_ns_;
}

auto SimClock::step_count() const noexcept -> std::uint64_t
{
    return step_count_;
}

auto SimClock::is_paused() const noexcept -> bool
{
    return paused_;
}

void SimClock::pause() noexcept
{
    paused_ = true;
}

void SimClock::resume() noexcept
{
    paused_ = false;
}

auto SimClock::step() -> bool
{
    if (paused_) {
        return false;
    }
    if (step_count_ == kMaxU64) {
        throw std::overflow_error("simulation clock step count overflow");
    }
    const TimeNs next = checked_add_time(current_ns_, physics_step_ns_);
    current_ns_ = next;
    ++step_count_;
    return true;
}

auto SimClock::advance_to(TimeNs target_ns) -> std::int64_t
{
    if (paused_) {
        return 0;
    }
    const TimeNs now = current_ns_;
    if (target_ns <= now) {
        return 0;
    }
    const std::uint64_t remaining =
        static_cast<std::uint64_t>(target_ns) - static_cast<std::uint64_t>(now);
    const std::uint64_t steps = remaining / static_cast<std::uint64_t>(physics_step_ns_);
    if (steps == 0U) {
        return 0;
    }
    if (steps > kMaxU64 - step_count_) {
        throw std::overflow_error("simulation clock step count overflow");
    }
    const std::uint64_t delta_ns =
        checked_mul_u64(steps, static_cast<std::uint64_t>(physics_step_ns_));
    const std::uint64_t next_unsigned = static_cast<std::uint64_t>(now) + delta_ns;
    if (next_unsigned > static_cast<std::uint64_t>(kMaxTime)) {
        throw std::overflow_error("simulation timestamp overflow");
    }
    current_ns_ = static_cast<TimeNs>(next_unsigned);
    step_count_ += steps;
    return static_cast<std::int64_t>(steps);
}

void SimClock::reset(TimeNs start_ns) noexcept
{
    current_ns_ = start_ns;
    step_count_ = 0;
    paused_ = false;
}

}  // namespace fogrescue::core
