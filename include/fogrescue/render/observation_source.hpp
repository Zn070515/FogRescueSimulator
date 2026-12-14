#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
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
/// simulation time; it records the authoritative snapshots passed to advance()
/// and uses zero-order hold at each event time so historical events never render
/// from a future world snapshot.
///
/// Screen-capture frames are split into CaptureStart (exposure_start) and
/// CaptureComplete (exposure + rolling-shutter completion); display refreshes
/// occurring between start and completion are rendered into display history
/// before the frame is composed, and the emitted Frame carries
/// delivery_time_ns = completion time.
class RenderObservationSource
{
   public:
    RenderObservationSource(WorldRenderer& renderer, RenderObservationSourceConfig config);

    /// Records the authoritative snapshot at its simulation timestamp, then
    /// processes all due refresh/capture-start/capture-complete events at or
    /// before now_ns in chronological order and returns emitted frames in order.
    auto advance(core::WorldSnapshot const& snapshot, core::TimeNs now_ns, std::uint64_t generation)
        -> std::vector<core::Frame>;

    /// Clears scheduling state, pending captures, snapshot history, display
    /// history and frame numbering.
    void reset();

    auto frames_generated() const noexcept -> std::uint64_t;
    auto next_capture_time_ns() const noexcept -> core::TimeNs;
    auto pending_capture_count() const noexcept -> std::size_t;

   private:
    struct SnapshotEntry
    {
        core::TimeNs time_ns = 0;
        core::WorldSnapshot snapshot;
    };

    struct PendingCapture
    {
        std::uint64_t frame_id = 0;
        std::uint64_t generation = 0;
        core::TimeNs exposure_start_ns = 0;
        core::TimeNs completed_time_ns = 0;
    };

    void reset_schedule();
    void record_snapshot(core::WorldSnapshot const& snapshot);
    auto snapshot_at_or_before(core::TimeNs event_time_ns) const -> core::WorldSnapshot;

    WorldRenderer* renderer_ = nullptr;
    RenderObservationSourceConfig config_;
    core::DisplayRefreshSchedule display_schedule_;
    core::TimeNs next_refresh_ns_ = 0;
    core::TimeNs next_capture_ns_ = 0;
    std::uint64_t next_frame_id_ = 1;
    std::uint64_t frames_generated_ = 0;
    bool refresh_active_ = true;
    bool capture_active_ = true;
    std::deque<SnapshotEntry> snapshot_history_;
    std::vector<PendingCapture> pending_captures_;
};

}  // namespace fogrescue::render
