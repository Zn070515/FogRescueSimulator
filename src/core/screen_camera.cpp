#include "fogrescue/core/screen_camera.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <string>

#include "fogrescue/core/checked_math.hpp"

namespace fogrescue::core {
namespace {

auto finite(double value) noexcept -> bool
{
    return std::isfinite(value);
}

void validate_dual_view(DualViewDisplayConfig const& dual)
{
    const auto corner = static_cast<std::uint8_t>(dual.corner);
    if (corner < static_cast<std::uint8_t>(DualViewCorner::kTopLeft) ||
        corner > static_cast<std::uint8_t>(DualViewCorner::kBottomRight)) {
        throw std::invalid_argument("dual-view corner is invalid");
    }
    if (!finite(dual.inset_fraction) || !(dual.inset_fraction > 0.0) || dual.inset_fraction > 0.8) {
        throw std::invalid_argument("dual-view inset_fraction must be in (0, 0.8]");
    }
    if (!finite(dual.margin_fraction) || dual.margin_fraction < 0.0 ||
        dual.margin_fraction >= 0.25) {
        throw std::invalid_argument("dual-view margin_fraction must be in [0, 0.25)");
    }
    if (dual.border_px < 0 || dual.border_px > 32) {
        throw std::invalid_argument("dual-view border_px must be in [0, 32]");
    }
}

void validate_display(DisplayConfig const& config)
{
    if (config.width <= 0 || config.height <= 0) {
        throw std::invalid_argument("display dimensions must be positive");
    }
    if (config.refresh_interval_ns <= 0) {
        throw std::invalid_argument("display refresh_interval_ns must be positive");
    }
    if (config.refresh_phase_ns < 0) {
        throw std::invalid_argument("display refresh_phase_ns must be non-negative");
    }
    validate_dual_view(config.dual_view);
}

void validate_source(RgbImage8 const& source)
{
    if (source.width <= 0 || source.height <= 0) {
        throw std::invalid_argument("source image dimensions must be positive");
    }
    const std::size_t expected =
        checked_pixel_bytes(source.width, source.height, 3U, "display source image");
    if (source.pixels.size() != expected) {
        throw std::invalid_argument("source image pixel buffer size mismatch");
    }
}

auto fetch_pixel(std::uint8_t const* pixels, int width, int height, int x, int y,
                 std::array<std::uint8_t, 3>& out) noexcept -> bool
{
    if (x < 0 || y < 0 || x >= width || y >= height) {
        return false;
    }
    const std::size_t offset = (static_cast<std::size_t>(y) * static_cast<std::size_t>(width) +
                                static_cast<std::size_t>(x)) *
                               3U;
    out = {pixels[offset], pixels[offset + 1U], pixels[offset + 2U]};
    return true;
}

auto sample_bilinear(DisplayFrameView const& frame, double px, double py,
                     std::array<std::uint8_t, 3> const& background) noexcept
    -> std::array<double, 3>
{
    const double max_x = static_cast<double>(frame.width - 1);
    const double max_y = static_cast<double>(frame.height - 1);
    if (px < -0.5 || py < -0.5 || px > max_x + 0.5 || py > max_y + 0.5) {
        return {static_cast<double>(background[0]), static_cast<double>(background[1]),
                static_cast<double>(background[2])};
    }
    const double clamped_x = std::clamp(px, 0.0, max_x);
    const double clamped_y = std::clamp(py, 0.0, max_y);
    const int x0 = static_cast<int>(std::floor(clamped_x));
    const int y0 = static_cast<int>(std::floor(clamped_y));
    const double tx = clamped_x - static_cast<double>(x0);
    const double ty = clamped_y - static_cast<double>(y0);
    const int x1 = std::min(x0 + 1, frame.width - 1);
    const int y1 = std::min(y0 + 1, frame.height - 1);
    std::array<std::uint8_t, 3> c00{};
    std::array<std::uint8_t, 3> c10{};
    std::array<std::uint8_t, 3> c01{};
    std::array<std::uint8_t, 3> c11{};
    (void)fetch_pixel(frame.pixels, frame.width, frame.height, x0, y0, c00);
    (void)fetch_pixel(frame.pixels, frame.width, frame.height, x1, y0, c10);
    (void)fetch_pixel(frame.pixels, frame.width, frame.height, x0, y1, c01);
    (void)fetch_pixel(frame.pixels, frame.width, frame.height, x1, y1, c11);
    std::array<double, 3> result{};
    for (std::size_t channel = 0; channel < 3U; ++channel) {
        const double top =
            static_cast<double>(c00[channel]) * (1.0 - tx) + static_cast<double>(c10[channel]) * tx;
        const double bottom =
            static_cast<double>(c01[channel]) * (1.0 - tx) + static_cast<double>(c11[channel]) * tx;
        result[channel] = top * (1.0 - ty) + bottom * ty;
    }
    return result;
}

auto clamp_channel(double value) noexcept -> std::uint8_t
{
    if (!std::isfinite(value) || value <= 0.0) {
        return 0U;
    }
    if (value >= 255.0) {
        return 255U;
    }
    return static_cast<std::uint8_t>(std::lround(value));
}

void validate_capture_config(ScreenCaptureCameraConfig const& config)
{
    if (config.width <= 0 || config.height <= 0) {
        throw std::invalid_argument("capture dimensions must be positive");
    }
    if (config.exposure_ns < 0) {
        throw std::invalid_argument("capture exposure_ns must be non-negative");
    }
    if (config.line_time_ns < 0) {
        throw std::invalid_argument("capture line_time_ns must be non-negative");
    }
    if (config.reference_exposure_ns <= 0) {
        throw std::invalid_argument("capture reference_exposure_ns must be positive");
    }
    if (!finite(config.k1) || !finite(config.k2)) {
        throw std::invalid_argument("capture distortion coefficients must be finite");
    }
    if (!finite(config.min_exposure_gain) || !finite(config.max_exposure_gain) ||
        config.min_exposure_gain > config.max_exposure_gain || config.min_exposure_gain < 0.0) {
        throw std::invalid_argument("capture exposure gain bounds are invalid");
    }
}

auto checked_row_time(TimeNs exposure_start_ns, TimeNs line_time_ns, int row) -> TimeNs
{
    const auto row_index = static_cast<TimeNs>(row);
    if (line_time_ns > 0 &&
        row_index > (std::numeric_limits<TimeNs>::max() - exposure_start_ns) / line_time_ns) {
        throw std::invalid_argument("capture row timestamp overflows");
    }
    return exposure_start_ns + row_index * line_time_ns;
}

auto checked_add_ns(TimeNs base, TimeNs delta, char const* what) -> TimeNs
{
    if (delta < 0) {
        throw std::invalid_argument(std::string(what) + " must be non-negative");
    }
    if (base > std::numeric_limits<TimeNs>::max() - delta) {
        throw std::invalid_argument(std::string(what) + " timestamp overflows");
    }
    return base + delta;
}

}  // namespace

DisplayRefreshSchedule::DisplayRefreshSchedule(DisplayConfig config) : config_(config)
{
    validate_display(config_);
}

auto DisplayRefreshSchedule::config() const noexcept -> DisplayConfig const&
{
    return config_;
}

auto DisplayRefreshSchedule::latest_refresh_at_or_before(TimeNs time_ns) const noexcept
    -> std::optional<TimeNs>
{
    if (time_ns < config_.refresh_phase_ns) {
        return std::nullopt;
    }
    const TimeNs elapsed = time_ns - config_.refresh_phase_ns;
    const TimeNs count = elapsed / config_.refresh_interval_ns;
    const TimeNs offset = count * config_.refresh_interval_ns;
    if (offset > std::numeric_limits<TimeNs>::max() - config_.refresh_phase_ns) {
        return std::nullopt;
    }
    return config_.refresh_phase_ns + offset;
}

auto DisplayRefreshSchedule::next_refresh_after(TimeNs time_ns) const noexcept -> TimeNs
{
    if (time_ns < config_.refresh_phase_ns) {
        return config_.refresh_phase_ns;
    }
    const TimeNs elapsed = time_ns - config_.refresh_phase_ns;
    const TimeNs count = elapsed / config_.refresh_interval_ns + 1;
    const TimeNs offset = count * config_.refresh_interval_ns;
    if (offset > std::numeric_limits<TimeNs>::max() - config_.refresh_phase_ns) {
        return std::numeric_limits<TimeNs>::max();
    }
    return config_.refresh_phase_ns + offset;
}

auto dual_view_corner_name(DualViewCorner corner) noexcept -> char const*
{
    switch (corner) {
        case DualViewCorner::kTopLeft:
            return "tl";
        case DualViewCorner::kTopRight:
            return "tr";
        case DualViewCorner::kBottomLeft:
            return "bl";
        case DualViewCorner::kBottomRight:
            return "br";
    }
    return "unknown";
}

auto compose_display_image(RgbImage8 const& source, DisplayConfig const& display) -> RgbImage8
{
    validate_display(display);
    validate_source(source);
    RgbImage8 output;
    output.width = display.width;
    output.height = display.height;
    output.pixels.assign(
        checked_pixel_bytes(display.width, display.height, 3U, "display output image"), 0U);

    const double source_w = static_cast<double>(source.width);
    const double source_h = static_cast<double>(source.height);
    const double dest_w = static_cast<double>(display.width);
    const double dest_h = static_cast<double>(display.height);
    const double scale_x = dest_w / source_w;
    const double scale_y = dest_h / source_h;
    const double scale = display.fit == DisplayFitMode::kFill ? std::max(scale_x, scale_y)
                                                              : std::min(scale_x, scale_y);
    const double scaled_w = source_w * scale;
    const double scaled_h = source_h * scale;
    const double offset_x = (dest_w - scaled_w) * 0.5;
    const double offset_y = (dest_h - scaled_h) * 0.5;

    for (int y = 0; y < display.height; ++y) {
        for (int x = 0; x < display.width; ++x) {
            const double dest_px = static_cast<double>(x) + 0.5;
            const double dest_py = static_cast<double>(y) + 0.5;
            std::array<double, 3> color{static_cast<double>(display.background_rgb[0]),
                                        static_cast<double>(display.background_rgb[1]),
                                        static_cast<double>(display.background_rgb[2])};
            const double local_x = (dest_px - offset_x) / scale;
            const double local_y = (dest_py - offset_y) / scale;
            if (local_x >= 0.0 && local_y >= 0.0 && local_x <= source_w && local_y <= source_h) {
                const double sx = local_x - 0.5;
                const double sy = local_y - 0.5;
                DisplayFrameView view;
                view.width = source.width;
                view.height = source.height;
                view.pixels = source.pixels.data();
                color = sample_bilinear(view, sx, sy, display.background_rgb);
            }
            const std::size_t offset =
                (static_cast<std::size_t>(y) * static_cast<std::size_t>(display.width) +
                 static_cast<std::size_t>(x)) *
                3U;
            output.pixels[offset] = clamp_channel(color[0]);
            output.pixels[offset + 1U] = clamp_channel(color[1]);
            output.pixels[offset + 2U] = clamp_channel(color[2]);
        }
    }
    return output;
}

auto compose_dual_view_image(RgbImage8 const& main_source, RgbImage8 const& inset_source,
                             DisplayConfig const& display) -> RgbImage8
{
    validate_display(display);
    validate_source(main_source);
    validate_source(inset_source);
    if (!display.dual_view.enabled) {
        return compose_display_image(main_source, display);
    }
    RgbImage8 output = compose_display_image(main_source, display);
    const DualViewDisplayConfig& dual = display.dual_view;

    const int min_dimension = std::min(display.width, display.height);
    const int margin_px =
        static_cast<int>(std::lround(static_cast<double>(min_dimension) * dual.margin_fraction));
    const int available_w = display.width - 2 * margin_px;
    const int available_h = display.height - 2 * margin_px;
    if (available_w <= 0 || available_h <= 0) {
        throw std::invalid_argument("dual-view margins leave no room for the inset");
    }
    int inset_w =
        static_cast<int>(std::lround(static_cast<double>(display.width) * dual.inset_fraction));
    inset_w = std::clamp(inset_w, 1, available_w);
    const double inset_aspect =
        static_cast<double>(inset_source.width) / static_cast<double>(inset_source.height);
    int inset_h =
        std::max(1, static_cast<int>(std::lround(static_cast<double>(inset_w) / inset_aspect)));
    if (inset_h > available_h) {
        inset_h = available_h;
        inset_w =
            std::clamp(static_cast<int>(std::lround(static_cast<double>(inset_h) * inset_aspect)),
                       1, available_w);
    }
    int x0 = margin_px;
    int y0 = margin_px;
    switch (dual.corner) {
        case DualViewCorner::kTopLeft:
            break;
        case DualViewCorner::kTopRight:
            x0 = display.width - margin_px - inset_w;
            break;
        case DualViewCorner::kBottomLeft:
            y0 = display.height - margin_px - inset_h;
            break;
        case DualViewCorner::kBottomRight:
            x0 = display.width - margin_px - inset_w;
            y0 = display.height - margin_px - inset_h;
            break;
    }

    auto write_pixel = [&](int x, int y, std::array<std::uint8_t, 3> const& rgb) {
        if (x < 0 || y < 0 || x >= output.width || y >= output.height) {
            return;
        }
        const std::size_t offset =
            (static_cast<std::size_t>(y) * static_cast<std::size_t>(output.width) +
             static_cast<std::size_t>(x)) *
            3U;
        output.pixels[offset] = rgb[0];
        output.pixels[offset + 1U] = rgb[1];
        output.pixels[offset + 2U] = rgb[2];
    };

    if (dual.border_px > 0) {
        const int bx0 = x0 - dual.border_px;
        const int by0 = y0 - dual.border_px;
        const int bx1 = x0 + inset_w - 1 + dual.border_px;
        const int by1 = y0 + inset_h - 1 + dual.border_px;
        for (int y = std::max(0, by0); y <= std::min(output.height - 1, by1); ++y) {
            for (int x = std::max(0, bx0); x <= std::min(output.width - 1, bx1); ++x) {
                if (x < x0 || x >= x0 + inset_w || y < y0 || y >= y0 + inset_h) {
                    write_pixel(x, y, dual.border_rgb);
                }
            }
        }
    }

    DisplayFrameView inset_view;
    inset_view.width = inset_source.width;
    inset_view.height = inset_source.height;
    inset_view.pixels = inset_source.pixels.data();
    for (int iy = 0; iy < inset_h; ++iy) {
        for (int ix = 0; ix < inset_w; ++ix) {
            const double sx = (static_cast<double>(ix) + 0.5) / static_cast<double>(inset_w) *
                                  static_cast<double>(inset_source.width) -
                              0.5;
            const double sy = (static_cast<double>(iy) + 0.5) / static_cast<double>(inset_h) *
                                  static_cast<double>(inset_source.height) -
                              0.5;
            const std::array<double, 3> sampled =
                sample_bilinear(inset_view, sx, sy, display.background_rgb);
            write_pixel(
                x0 + ix, y0 + iy,
                {clamp_channel(sampled[0]), clamp_channel(sampled[1]), clamp_channel(sampled[2])});
        }
    }
    return output;
}

auto screen_capture_completed_time(ScreenCaptureCameraConfig const& config,
                                   TimeNs exposure_start_ns) -> TimeNs
{
    validate_capture_config(config);
    if (exposure_start_ns < 0) {
        throw std::invalid_argument("capture exposure_start_ns must be non-negative");
    }
    const TimeNs exposure_done =
        checked_add_ns(exposure_start_ns, config.exposure_ns, "capture exposure");
    return checked_row_time(exposure_done, config.line_time_ns, config.height - 1);
}

auto capture_screen_pixels(std::span<DisplayFrameView const> history,
                           ScreenCaptureCameraConfig const& config, TimeNs exposure_start_ns)
    -> ScreenCaptureResult
{
    validate_capture_config(config);
    if (exposure_start_ns < 0) {
        throw std::invalid_argument("capture exposure_start_ns must be non-negative");
    }
    if (history.empty()) {
        throw std::invalid_argument("capture requires at least one display frame");
    }
    std::vector<DisplayFrameView const*> ordered;
    ordered.reserve(history.size());
    for (auto const& frame : history) {
        if (frame.width <= 0 || frame.height <= 0 || frame.pixels == nullptr) {
            throw std::invalid_argument("display frame view is invalid");
        }
        ordered.push_back(&frame);
    }
    std::stable_sort(ordered.begin(), ordered.end(),
                     [](DisplayFrameView const* left, DisplayFrameView const* right) {
                         return left->refresh_time_ns < right->refresh_time_ns;
                     });

    ScreenCaptureResult result;
    result.width = config.width;
    result.height = config.height;
    result.pixels.assign(
        checked_pixel_bytes(config.width, config.height, 3U, "capture output image"), 0U);
    result.exposure_start_ns = exposure_start_ns;
    result.completed_time_ns = screen_capture_completed_time(config, exposure_start_ns);
    const double exposure_ratio =
        static_cast<double>(config.exposure_ns) / static_cast<double>(config.reference_exposure_ns);
    result.exposure_gain =
        std::clamp(exposure_ratio, config.min_exposure_gain, config.max_exposure_gain);

    const double focal = 0.5 * static_cast<double>(std::max(config.width, config.height));
    const double center_x = static_cast<double>(config.width) * 0.5;
    const double center_y = static_cast<double>(config.height) * 0.5;
    DisplayFrameView const* previous_frame = nullptr;
    const TimeNs exposure_done =
        checked_add_ns(exposure_start_ns, config.exposure_ns, "capture exposure");

    for (int y = 0; y < config.height; ++y) {
        const TimeNs row_time = checked_row_time(exposure_done, config.line_time_ns, y);
        DisplayFrameView const* chosen = nullptr;
        for (auto const* candidate : ordered) {
            if (candidate->refresh_time_ns <= row_time) {
                chosen = candidate;
            } else {
                break;
            }
        }
        if (chosen == nullptr) {
            chosen = ordered.front();
            result.used_before_first_refresh = true;
        }
        if (previous_frame != nullptr && chosen != previous_frame) {
            result.tear_rows.push_back(y);
        }
        previous_frame = chosen;

        const double ny = (static_cast<double>(y) + 0.5 - center_y) / focal;
        for (int x = 0; x < config.width; ++x) {
            const double nx = (static_cast<double>(x) + 0.5 - center_x) / focal;
            const double r2 = nx * nx + ny * ny;
            const double distortion = 1.0 + config.k1 * r2 + config.k2 * r2 * r2;
            const double distorted_x = nx * distortion;
            const double distorted_y = ny * distortion;
            const double px =
                static_cast<double>(chosen->width) * 0.5 +
                distorted_x * focal *
                    (static_cast<double>(chosen->width) / static_cast<double>(config.width)) -
                0.5;
            const double py =
                static_cast<double>(chosen->height) * 0.5 +
                distorted_y * focal *
                    (static_cast<double>(chosen->height) / static_cast<double>(config.height)) -
                0.5;
            const auto color = sample_bilinear(*chosen, px, py, config.background_rgb);
            const std::size_t offset =
                (static_cast<std::size_t>(y) * static_cast<std::size_t>(config.width) +
                 static_cast<std::size_t>(x)) *
                3U;
            result.pixels[offset] = clamp_channel(color[0] * result.exposure_gain);
            result.pixels[offset + 1U] = clamp_channel(color[1] * result.exposure_gain);
            result.pixels[offset + 2U] = clamp_channel(color[2] * result.exposure_gain);
        }
    }
    return result;
}

}  // namespace fogrescue::core
