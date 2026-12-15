#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

#include "fogrescue/core/time.hpp"

namespace fogrescue::core {

/// How a source image fits into the fixed-resolution virtual display buffer.
enum class DisplayFitMode : std::uint8_t {
    kContain = 1,  // preserve aspect, letterbox with background
    kFill = 2,     // preserve aspect, cover/crop
};

/// Corner placement for the experimental dual-view inset. The official
/// competition display layout/protocol has not been confirmed; this is a
/// configurable preview capability, not an official rule.
enum class DualViewCorner : std::uint8_t {
    kTopLeft = 1,
    kTopRight = 2,
    kBottomLeft = 3,
    kBottomRight = 4,
};

/// Experimental dual-view composition layout: main first-person camera view
/// plus a configurable secondary overview inset (default disabled). Parameters
/// are visual-preview assumptions, not calibrated/offical protocol values.
struct DualViewDisplayConfig
{
    bool enabled = false;
    DualViewCorner corner = DualViewCorner::kTopRight;
    double inset_fraction = 0.30;   // fraction of display width before aspect fit
    double margin_fraction = 0.02;  // fraction of min(display width, height)
    int border_px = 2;
    std::array<std::uint8_t, 3> border_rgb{235, 235, 235};
};

/// Virtual competition display configuration (experimental, uncalibrated).
struct DisplayConfig
{
    int width = 640;
    int height = 480;
    TimeNs refresh_interval_ns = 16'666'667;
    TimeNs refresh_phase_ns = 0;
    DisplayFitMode fit = DisplayFitMode::kContain;
    std::array<std::uint8_t, 3> background_rgb{0, 0, 0};
    DualViewDisplayConfig dual_view{};
};

auto dual_view_corner_name(DualViewCorner corner) noexcept -> char const*;

/// Deterministic RGB8 image buffer.
struct RgbImage8
{
    int width = 0;
    int height = 0;
    std::vector<std::uint8_t> pixels;  // row-major RGB
};

/// Integer-nanosecond display refresh schedule. The first refresh occurs at
/// refresh_phase_ns; subsequent refreshes are spaced by refresh_interval_ns.
class DisplayRefreshSchedule
{
   public:
    explicit DisplayRefreshSchedule(DisplayConfig config = {});

    auto config() const noexcept -> DisplayConfig const&;
    /// Latest refresh time <= time_ns, or nullopt when time_ns precedes the first refresh.
    auto latest_refresh_at_or_before(TimeNs time_ns) const noexcept -> std::optional<TimeNs>;
    /// First refresh time strictly after time_ns.
    auto next_refresh_after(TimeNs time_ns) const noexcept -> TimeNs;

   private:
    DisplayConfig config_;
};

/// Composes a source camera image into the fixed-size virtual display buffer.
/// Throws std::invalid_argument for invalid dimensions/pixel buffers.
auto compose_display_image(RgbImage8 const& source, DisplayConfig const& display) -> RgbImage8;

/// Composes the fixed-size virtual display with an optional experimental
/// second-view inset. When `display.dual_view.enabled` is false this is
/// equivalent to compose_display_image(main_source, display). Otherwise the
/// main source is fitted into the full display and `inset_source` is fitted
/// into a bordered corner inset. Throws std::invalid_argument on invalid
/// dimensions, pixel buffers or dual-view layout configuration.
auto compose_dual_view_image(RgbImage8 const& main_source, RgbImage8 const& inset_source,
                             DisplayConfig const& display) -> RgbImage8;

/// One refresh of the virtual display, referenced (not copied) by the screen
/// capture model. `pixels` must be width*height*3 RGB8 bytes.
struct DisplayFrameView
{
    TimeNs refresh_time_ns = 0;
    int width = 0;
    int height = 0;
    std::uint8_t const* pixels = nullptr;
};

/// Experimental screen-capture camera (exposure, rolling readout and radial
/// lens distortion). All parameters are uncalibrated assumptions.
struct ScreenCaptureCameraConfig
{
    int width = 720;
    int height = 540;
    TimeNs exposure_ns = 10'000'000;
    TimeNs line_time_ns = 0;
    double k1 = 0.0;
    double k2 = 0.0;
    TimeNs reference_exposure_ns = 10'000'000;
    double min_exposure_gain = 0.25;
    double max_exposure_gain = 8.0;
    std::array<std::uint8_t, 3> background_rgb{0, 0, 0};
};

/// Result of one deterministic screen-capture exposure.
struct ScreenCaptureResult
{
    int width = 0;
    int height = 0;
    std::vector<std::uint8_t> pixels;  // RGB8
    TimeNs exposure_start_ns = 0;
    TimeNs completed_time_ns = 0;
    double exposure_gain = 1.0;
    bool used_before_first_refresh = false;
    /// Row indices where the sampled display refresh changes relative to the previous row.
    std::vector<int> tear_rows;
};

/// Earliest time the captured frame completes exposure/readout:
/// exposure_start_ns + exposure_ns + (height - 1) * line_time_ns.
/// Each row completes exposure at exposure_start_ns + exposure_ns + row * line_time_ns.
/// Throws std::invalid_argument for invalid configuration/start or timestamp overflow.
auto screen_capture_completed_time(ScreenCaptureCameraConfig const& config,
                                   TimeNs exposure_start_ns) -> TimeNs;

/// Captures the virtual display through the experimental screen-camera model.
/// Each output row samples the display frame active when that row completes its
/// exposure: exposure_start_ns + exposure_ns + row * line_time_ns. The frame
/// cannot be available before screen_capture_completed_time(). History entries
/// may be in any order. Throws std::invalid_argument for invalid config/history.
auto capture_screen_pixels(std::span<DisplayFrameView const> history,
                           ScreenCaptureCameraConfig const& config, TimeNs exposure_start_ns)
    -> ScreenCaptureResult;

}  // namespace fogrescue::core
