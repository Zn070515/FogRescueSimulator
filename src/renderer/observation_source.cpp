#include "fogrescue/render/observation_source.hpp"

#include <algorithm>
#include <iterator>
#include <limits>
#include <stdexcept>
#include <string>
#include <utility>

#include "fogrescue/core/observation.hpp"

namespace fogrescue::render {
namespace {

constexpr std::size_t kMaxSnapshotHistory = 4096U;
constexpr std::size_t kMaxPendingCaptures = 64U;
constexpr core::TimeNs kNoEventTime = std::numeric_limits<core::TimeNs>::max();

auto add_checked(core::TimeNs base, core::DurationNs delta, char const* what) -> core::TimeNs
{
    if (delta > 0 && base > std::numeric_limits<core::TimeNs>::max() - delta) {
        throw std::overflow_error(std::string(what) + " timestamp overflow");
    }
    return base + delta;
}

}  // namespace

RenderObservationSource::RenderObservationSource(WorldRenderer& renderer,
                                                 RenderObservationSourceConfig config)
    : renderer_(&renderer), config_(config), display_schedule_(renderer.config().display)
{
    if (config_.capture_period_ns <= 0) {
        throw std::invalid_argument("capture_period_ns must be positive");
    }
    if (config_.capture_phase_ns < 0 || config_.capture_phase_ns >= config_.capture_period_ns) {
        throw std::invalid_argument("capture_phase_ns must be in [0, capture_period_ns)");
    }
    if (config_.start_time_ns < 0) {
        throw std::invalid_argument("start_time_ns must be non-negative");
    }
    if (config_.stop_time_ns.has_value() && *config_.stop_time_ns < config_.start_time_ns) {
        throw std::invalid_argument("stop_time_ns must not precede start_time_ns");
    }
    reset_schedule();
}

void RenderObservationSource::reset_schedule()
{
    const core::TimeNs start = config_.start_time_ns;
    const auto latest = display_schedule_.latest_refresh_at_or_before(start);
    if (latest.has_value() && *latest == start) {
        next_refresh_ns_ = start;
    } else {
        next_refresh_ns_ = display_schedule_.next_refresh_after(start);
    }
    next_capture_ns_ = add_checked(start, config_.capture_phase_ns, "capture");
    auto stopped = [&](core::TimeNs time_ns) {
        return config_.stop_time_ns.has_value() && time_ns >= *config_.stop_time_ns;
    };
    refresh_active_ = !stopped(next_refresh_ns_);
    capture_active_ = !stopped(next_capture_ns_);
}

void RenderObservationSource::reset()
{
    next_frame_id_ = 1;
    frames_generated_ = 0;
    pending_captures_.clear();
    snapshot_history_.clear();
    if (renderer_ != nullptr) {
        renderer_->clear_display_history();
    }
    reset_schedule();
}

void RenderObservationSource::record_snapshot(core::WorldSnapshot const& snapshot)
{
    if (!snapshot) {
        throw std::invalid_argument("render observation source snapshot must not be null");
    }
    const core::TimeNs time_ns = snapshot->simulation_time_ns;
    if (!snapshot_history_.empty()) {
        auto& back = snapshot_history_.back();
        if (time_ns < back.time_ns) {
            throw std::logic_error(
                "render observation source snapshots must be recorded in time order");
        }
        if (time_ns == back.time_ns) {
            if (snapshot->revision >= back.snapshot->revision) {
                back.snapshot = snapshot;
            }
            return;
        }
    }
    snapshot_history_.push_back(SnapshotEntry{time_ns, snapshot});
    while (snapshot_history_.size() > kMaxSnapshotHistory) {
        snapshot_history_.pop_front();
    }
}

auto RenderObservationSource::snapshot_at_or_before(core::TimeNs event_time_ns) const
    -> core::WorldSnapshot
{
    if (snapshot_history_.empty()) {
        throw std::logic_error("no world snapshot recorded for render event time");
    }
    const auto it = std::upper_bound(
        snapshot_history_.begin(), snapshot_history_.end(), event_time_ns,
        [](core::TimeNs time_ns, SnapshotEntry const& entry) { return time_ns < entry.time_ns; });
    if (it == snapshot_history_.begin()) {
        throw std::logic_error(
            "no world snapshot exists at or before render event time (future snapshot rejected)");
    }
    return std::prev(it)->snapshot;
}

auto RenderObservationSource::advance(core::WorldSnapshot const& snapshot, core::TimeNs now_ns,
                                      std::uint64_t generation) -> std::vector<core::Frame>
{
    record_snapshot(snapshot);
    std::vector<core::Frame> frames;
    while (true) {
        core::TimeNs event_time = kNoEventTime;
        int event_kind = -1;  // 0 = display refresh, 1 = capture complete, 2 = capture start
        std::size_t pending_index = 0;

        if (refresh_active_ && next_refresh_ns_ <= now_ns) {
            event_time = next_refresh_ns_;
            event_kind = 0;
        }
        if (!pending_captures_.empty()) {
            core::TimeNs earliest_complete = kNoEventTime;
            std::size_t earliest_index = 0;
            for (std::size_t i = 0; i < pending_captures_.size(); ++i) {
                if (pending_captures_[i].completed_time_ns < earliest_complete) {
                    earliest_complete = pending_captures_[i].completed_time_ns;
                    earliest_index = i;
                }
            }
            if (earliest_complete <= now_ns &&
                (event_kind < 0 || earliest_complete < event_time ||
                 (earliest_complete == event_time && 1 < event_kind))) {
                event_time = earliest_complete;
                event_kind = 1;
                pending_index = earliest_index;
            }
        }
        if (capture_active_ && next_capture_ns_ <= now_ns &&
            (event_kind < 0 || next_capture_ns_ < event_time ||
             (next_capture_ns_ == event_time && 2 < event_kind))) {
            event_time = next_capture_ns_;
            event_kind = 2;
        }
        if (event_kind < 0) {
            break;
        }

        if (event_kind == 0) {
            renderer_->refresh_display(snapshot_at_or_before(event_time), event_time);
            next_refresh_ns_ =
                add_checked(next_refresh_ns_, display_schedule_.config().refresh_interval_ns,
                            "display refresh");
            if (config_.stop_time_ns.has_value() && next_refresh_ns_ >= *config_.stop_time_ns) {
                refresh_active_ = false;
            }
            continue;
        }

        if (event_kind == 1) {
            const PendingCapture pending = pending_captures_[pending_index];
            pending_captures_.erase(pending_captures_.begin() +
                                    static_cast<std::ptrdiff_t>(pending_index));
            frames.push_back(renderer_->capture_observation(pending.frame_id, pending.generation,
                                                            pending.exposure_start_ns));
            ++frames_generated_;
            continue;
        }

        const core::TimeNs capture_time = next_capture_ns_;
        const std::uint64_t frame_id = next_frame_id_;
        if (config_.mode == ObservationChainMode::kVirtualCamera) {
            RenderedImage image =
                renderer_->render_view(snapshot_at_or_before(capture_time),
                                       core::ViewKind::kVehicleCamera, capture_time, frame_id);
            frames.emplace_back(1U, frame_id, generation, capture_time, capture_time,
                                core::ObservationSource::kVirtualCamera, image.width, image.height,
                                core::PixelFormat::kRgb8, std::move(image.pixels));
            ++frames_generated_;
        } else {
            if (pending_captures_.size() >= kMaxPendingCaptures) {
                throw std::runtime_error("too many pending screen captures");
            }
            PendingCapture pending;
            pending.frame_id = frame_id;
            pending.generation = generation;
            pending.exposure_start_ns = capture_time;
            pending.completed_time_ns =
                core::screen_capture_completed_time(renderer_->config().capture, capture_time);
            pending_captures_.push_back(pending);
        }
        ++next_frame_id_;
        next_capture_ns_ = add_checked(next_capture_ns_, config_.capture_period_ns, "capture");
        if (config_.stop_time_ns.has_value() && next_capture_ns_ >= *config_.stop_time_ns) {
            capture_active_ = false;
        }
    }
    return frames;
}

auto RenderObservationSource::frames_generated() const noexcept -> std::uint64_t
{
    return frames_generated_;
}

auto RenderObservationSource::next_capture_time_ns() const noexcept -> core::TimeNs
{
    return next_capture_ns_;
}

auto RenderObservationSource::pending_capture_count() const noexcept -> std::size_t
{
    return pending_captures_.size();
}

}  // namespace fogrescue::render
