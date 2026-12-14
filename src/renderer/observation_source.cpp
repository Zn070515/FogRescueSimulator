#include "fogrescue/render/observation_source.hpp"

#include <limits>
#include <stdexcept>
#include <string>
#include <utility>

#include "fogrescue/core/observation.hpp"

namespace fogrescue::render {
namespace {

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
    reset_schedule();
}

auto RenderObservationSource::advance(core::WorldSnapshot const& snapshot, core::TimeNs now_ns,
                                      std::uint64_t generation) -> std::vector<core::Frame>
{
    std::vector<core::Frame> frames;
    while (true) {
        const bool refresh_due = refresh_active_ && next_refresh_ns_ <= now_ns;
        const bool capture_due = capture_active_ && next_capture_ns_ <= now_ns;
        if (!refresh_due && !capture_due) {
            break;
        }
        // Refreshes at the same instant must be visible to a capture at that instant.
        if (refresh_due && (!capture_due || next_refresh_ns_ <= next_capture_ns_)) {
            renderer_->refresh_display(snapshot, next_refresh_ns_);
            next_refresh_ns_ =
                add_checked(next_refresh_ns_, display_schedule_.config().refresh_interval_ns,
                            "display refresh");
            if (config_.stop_time_ns.has_value() && next_refresh_ns_ >= *config_.stop_time_ns) {
                refresh_active_ = false;
            }
            continue;
        }

        const core::TimeNs capture_time = next_capture_ns_;
        const std::uint64_t frame_id = next_frame_id_;
        if (config_.mode == ObservationChainMode::kVirtualCamera) {
            RenderedImage image = renderer_->render_view(snapshot, core::ViewKind::kVehicleCamera,
                                                         capture_time, frame_id);
            frames.emplace_back(1U, frame_id, generation, capture_time, capture_time,
                                core::ObservationSource::kVirtualCamera, image.width, image.height,
                                core::PixelFormat::kRgb8, std::move(image.pixels));
        } else {
            frames.push_back(renderer_->capture_observation(frame_id, generation, capture_time));
        }
        ++next_frame_id_;
        ++frames_generated_;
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

}  // namespace fogrescue::render
