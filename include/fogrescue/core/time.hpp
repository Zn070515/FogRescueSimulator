#pragma once

#include <cstdint>

namespace fogrescue::core {

using TimeNs = std::int64_t;
using DurationNs = std::int64_t;

inline constexpr DurationNs kNsPerSecond = 1'000'000'000;
inline constexpr DurationNs kDefaultPhysicsStepNs = 2'500'000;  // 400 Hz

/// Rational frequency in Hz, e.g. {50, 1} = 50 Hz, {30000, 1001} = 29.97 Hz.
struct RationalRate
{
    std::uint64_t numerator_hz = 1;
    std::uint64_t denominator = 1;
};

/// Timestamp of tick `index` (0-based) for `rate` starting at `origin_ns`.
///
/// Uses exact integer floor arithmetic:
///   origin_ns + floor(index * denominator * 1e9 / numerator_hz)
/// so non-integer multiples of the physics step never accumulate rounding drift.
///
/// Throws std::invalid_argument for an invalid rate or negative index,
/// and std::overflow_error if the timestamp cannot be represented.
auto periodic_time_ns(TimeNs origin_ns, std::int64_t index, RationalRate rate) -> TimeNs;

/// Fixed-step simulation clock. Simulation time only advances via step() or
/// advance_to(); it is independent of wall-clock time and UI frame rate.
class SimClock
{
   public:
    explicit SimClock(DurationNs physics_step_ns = kDefaultPhysicsStepNs);

    auto now_ns() const noexcept -> TimeNs;
    auto physics_step_ns() const noexcept -> DurationNs;
    auto step_count() const noexcept -> std::uint64_t;
    auto is_paused() const noexcept -> bool;

    void pause() noexcept;
    void resume() noexcept;

    /// Advances one fixed physics step. Returns false when paused. Throws
    /// std::overflow_error if the timestamp would overflow int64.
    auto step() -> bool;

    /// Executes whole physics steps while the next step timestamp is <= target_ns.
    /// Returns the number of steps executed (0 when paused or target is not reached).
    /// Throws std::overflow_error if stepping/target arithmetic would overflow.
    auto advance_to(TimeNs target_ns) -> std::int64_t;

    /// Resets to `start_ns`, step count 0, unpaused.
    void reset(TimeNs start_ns = 0) noexcept;

   private:
    DurationNs physics_step_ns_;
    TimeNs current_ns_ = 0;
    std::uint64_t step_count_ = 0;
    bool paused_ = false;
};

}  // namespace fogrescue::core
