#pragma once

#include <cstdint>
#include <optional>
#include <vector>

#include "fogrescue/core/observation.hpp"
#include "fogrescue/core/screen_camera.hpp"
#include "fogrescue/core/time.hpp"
#include "fogrescue/core/world.hpp"
#include "fogrescue/render/renderer.hpp"

namespace fogrescue::render {

/// How observation frames are generated.
enum class ObservationChainMode : std::uint8_t {
    /// Direct fixed-resolution virtual camera frame (source kVirtualCamera).
    kVirtualCamera = 1,
    /// Virtual camera -> competition display refresh -> screen-capture camera
    /// (source kScreenCapture).
    kScreenCapture = 2,
};

struct RenderObservationSourceConfig
{
    ObservationChainMode mode = ObservationChainMode::kScreenCapture;
    core::DurationNs capture_period_ns = 20'000'000;
    core::DurationNs capture_phase_ns = 0;
    core::TimeNs start_time_ns = 0;
    /// Captures/refreshes at or after this simulation time are stopped.
    std::optional<core::TimeNs> stop_time_ns{};
};

/// Time-driven display-refresh and capture scheduler. Does not own or advance
/// simulation time; it renders from the authoritative snapshot passed in and
/// returns frames for SimulationRuntime::submit_frame().
class RenderObservationSource
{
   public:
    RenderObservationSource(WorldRenderer& renderer, RenderObservationSourceConfig config);

    /// Processes all due refresh/capture events at or before now_ns (equal-time
    /// refreshes run before captures) and returns frames generated in order.
    auto advance(core::WorldSnapshot const& snapshot, core::TimeNs now_ns, std::uint64_t generation)
        -> std::vector<core::Frame>;

    /// Clears scheduling state and frame numbering.
    void reset();

    auto frames_generated() const noexcept -> std::uint64_t;
    auto next_capture_time_ns() const noexcept -> core::TimeNs;

   private:
    void reset_schedule();

    WorldRenderer* renderer_ = nullptr;
    RenderObservationSourceConfig config_;
    core::DisplayRefreshSchedule display_schedule_;
    core::TimeNs next_refresh_ns_ = 0;
    core::TimeNs next_capture_ns_ = 0;
    std::uint64_t next_frame_id_ = 1;
    std::uint64_t frames_generated_ = 0;
    bool refresh_active_ = true;
    bool capture_active_ = true;
};

}  // namespace fogrescue::render
