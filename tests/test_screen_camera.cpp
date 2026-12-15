// Virtual display refresh schedule, composition and screen-capture model tests.
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

#include "check.hpp"
#include "fogrescue/core/screen_camera.hpp"

using fogrescue::core::capture_screen_pixels;
using fogrescue::core::compose_display_image;
using fogrescue::core::compose_dual_view_image;
using fogrescue::core::DisplayConfig;
using fogrescue::core::DisplayFitMode;
using fogrescue::core::DisplayFrameView;
using fogrescue::core::DisplayRefreshSchedule;
using fogrescue::core::dual_view_corner_name;
using fogrescue::core::DualViewCorner;
using fogrescue::core::DualViewDisplayConfig;
using fogrescue::core::RgbImage8;
using fogrescue::core::screen_capture_completed_time;
using fogrescue::core::ScreenCaptureCameraConfig;
using fogrescue::core::TimeNs;

namespace {

template <typename Fn>
bool throws_invalid_argument(Fn&& fn)
{
    try {
        fn();
        return false;
    } catch (std::invalid_argument const&) {
        return true;
    } catch (...) {
        return false;
    }
}

std::array<std::uint8_t, 3> pixel_at(std::vector<std::uint8_t> const& pixels, int width, int x,
                                     int y)
{
    const std::size_t offset = (static_cast<std::size_t>(y) * static_cast<std::size_t>(width) +
                                static_cast<std::size_t>(x)) *
                               3U;
    return {pixels[offset], pixels[offset + 1U], pixels[offset + 2U]};
}

bool is_rgb(std::array<std::uint8_t, 3> pixel, std::uint8_t r, std::uint8_t g, std::uint8_t b)
{
    return pixel[0] == r && pixel[1] == g && pixel[2] == b;
}

}  // namespace

int main()
{
    // Refresh schedule uses exact integer arithmetic.
    DisplayConfig display_cfg;
    display_cfg.width = 4;
    display_cfg.height = 4;
    display_cfg.refresh_interval_ns = 10;
    display_cfg.refresh_phase_ns = 2;
    DisplayRefreshSchedule schedule(display_cfg);
    FOGRE_CHECK(!schedule.latest_refresh_at_or_before(1).has_value());
    FOGRE_CHECK(schedule.latest_refresh_at_or_before(2).value() == 2);
    FOGRE_CHECK(schedule.latest_refresh_at_or_before(11).value() == 2);
    FOGRE_CHECK(schedule.latest_refresh_at_or_before(12).value() == 12);
    FOGRE_CHECK(schedule.latest_refresh_at_or_before(2 + 10 * 1000000LL).value() ==
                2 + 10 * 1000000LL);
    FOGRE_CHECK(schedule.next_refresh_after(0) == 2);
    FOGRE_CHECK(schedule.next_refresh_after(2) == 12);
    FOGRE_CHECK(schedule.next_refresh_after(11) == 12);
    FOGRE_CHECK(throws_invalid_argument([] {
        DisplayConfig bad;
        bad.width = 0;
        (void)DisplayRefreshSchedule(bad);
    }));
    FOGRE_CHECK(throws_invalid_argument([] {
        DisplayConfig bad;
        bad.refresh_interval_ns = 0;
        (void)DisplayRefreshSchedule(bad);
    }));
    FOGRE_CHECK(throws_invalid_argument([] {
        DisplayConfig bad;
        bad.refresh_phase_ns = -1;
        (void)DisplayRefreshSchedule(bad);
    }));

    // Contain letterboxes 4x2 source into 4x4 display with background rows.
    RgbImage8 source;
    source.width = 4;
    source.height = 2;
    source.pixels = {
        255, 0,   0, 255, 0,   0, 255, 0,   0, 255, 0,   0,  // row 0: red
        0,   255, 0, 0,   255, 0, 0,   255, 0, 0,   255, 0,  // row 1: green
    };
    DisplayConfig display;
    display.width = 4;
    display.height = 4;
    display.fit = DisplayFitMode::kContain;
    display.background_rgb = {1, 2, 3};
    const auto composed = compose_display_image(source, display);
    FOGRE_CHECK(composed.width == 4 && composed.height == 4);
    FOGRE_CHECK(is_rgb(pixel_at(composed.pixels, 4, 1, 0), 1, 2, 3));
    FOGRE_CHECK(is_rgb(pixel_at(composed.pixels, 4, 1, 3), 1, 2, 3));
    FOGRE_CHECK(is_rgb(pixel_at(composed.pixels, 4, 0, 1), 255, 0, 0));
    FOGRE_CHECK(is_rgb(pixel_at(composed.pixels, 4, 2, 2), 0, 255, 0));

    display.fit = DisplayFitMode::kFill;
    const auto filled = compose_display_image(source, display);
    FOGRE_CHECK(filled.width == 4 && filled.height == 4);
    FOGRE_CHECK(filled.pixels.size() == 4U * 4U * 3U);
    FOGRE_CHECK(throws_invalid_argument([&] {
        RgbImage8 bad = source;
        bad.pixels.pop_back();
        (void)compose_display_image(bad, display);
    }));

    // Experimental dual-view composition: disabled is identical to single view.
    RgbImage8 main_image;
    main_image.width = 8;
    main_image.height = 8;
    main_image.pixels.assign(8U * 8U * 3U, 0U);
    for (std::size_t i = 0; i < 8U * 8U; ++i) {
        main_image.pixels[i * 3U] = 255U;
    }
    RgbImage8 inset_image;
    inset_image.width = 4;
    inset_image.height = 2;
    inset_image.pixels = {
        0, 255, 0,   0, 255, 0,   0, 255, 0,   0, 255, 0,    // top row green
        0, 0,   255, 0, 0,   255, 0, 0,   255, 0, 0,   255,  // bottom row blue
    };
    DisplayConfig dual_display;
    dual_display.width = 8;
    dual_display.height = 8;
    dual_display.fit = DisplayFitMode::kFill;
    dual_display.background_rgb = {1, 2, 3};
    dual_display.dual_view.enabled = false;
    dual_display.dual_view.corner = DualViewCorner::kTopRight;
    dual_display.dual_view.inset_fraction = 0.5;
    dual_display.dual_view.margin_fraction = 0.125;
    dual_display.dual_view.border_px = 1;
    dual_display.dual_view.border_rgb = {255, 255, 0};
    FOGRE_CHECK(compose_dual_view_image(main_image, inset_image, dual_display).pixels ==
                compose_display_image(main_image, dual_display).pixels);

    dual_display.dual_view.enabled = true;
    const auto dual = compose_dual_view_image(main_image, inset_image, dual_display);
    FOGRE_CHECK(dual.width == 8 && dual.height == 8);
    FOGRE_CHECK(is_rgb(pixel_at(dual.pixels, 8, 0, 0), 255, 0, 0));
    FOGRE_CHECK(is_rgb(pixel_at(dual.pixels, 8, 2, 0), 255, 255, 0));  // top border
    FOGRE_CHECK(is_rgb(pixel_at(dual.pixels, 8, 2, 1), 255, 255, 0));  // left border
    FOGRE_CHECK(is_rgb(pixel_at(dual.pixels, 8, 3, 1), 0, 255, 0));    // inset top row
    FOGRE_CHECK(is_rgb(pixel_at(dual.pixels, 8, 6, 2), 0, 0, 255));    // inset bottom row
    FOGRE_CHECK(is_rgb(pixel_at(dual.pixels, 8, 7, 3), 255, 255, 0));  // bottom-right border
    FOGRE_CHECK(is_rgb(pixel_at(dual.pixels, 8, 7, 4), 255, 0, 0));    // main outside inset
    FOGRE_CHECK(std::string(dual_view_corner_name(DualViewCorner::kTopLeft)) == "tl");
    FOGRE_CHECK(std::string(dual_view_corner_name(DualViewCorner::kBottomRight)) == "br");

    // Bottom-left placement with zero margin/border uses the lower-left corner.
    RgbImage8 tiny_inset;
    tiny_inset.width = 2;
    tiny_inset.height = 2;
    tiny_inset.pixels = {
        0, 255, 0,   0, 255, 0,    // top row green
        0, 0,   255, 0, 0,   255,  // bottom row blue
    };
    dual_display.dual_view.corner = DualViewCorner::kBottomLeft;
    dual_display.dual_view.margin_fraction = 0.0;
    dual_display.dual_view.inset_fraction = 0.25;
    dual_display.dual_view.border_px = 0;
    const auto bottom_left = compose_dual_view_image(main_image, tiny_inset, dual_display);
    FOGRE_CHECK(is_rgb(pixel_at(bottom_left.pixels, 8, 0, 6), 0, 255, 0));
    FOGRE_CHECK(is_rgb(pixel_at(bottom_left.pixels, 8, 1, 6), 0, 255, 0));
    FOGRE_CHECK(is_rgb(pixel_at(bottom_left.pixels, 8, 0, 7), 0, 0, 255));
    FOGRE_CHECK(is_rgb(pixel_at(bottom_left.pixels, 8, 2, 7), 255, 0, 0));
    FOGRE_CHECK(is_rgb(pixel_at(bottom_left.pixels, 8, 0, 5), 255, 0, 0));

    FOGRE_CHECK(throws_invalid_argument([&] {
        DisplayConfig bad = dual_display;
        bad.dual_view.inset_fraction = 0.0;
        (void)compose_dual_view_image(main_image, inset_image, bad);
    }));
    FOGRE_CHECK(throws_invalid_argument([&] {
        DisplayConfig bad = dual_display;
        bad.dual_view.inset_fraction = std::numeric_limits<double>::quiet_NaN();
        (void)compose_dual_view_image(main_image, inset_image, bad);
    }));
    FOGRE_CHECK(throws_invalid_argument([&] {
        DisplayConfig bad = dual_display;
        bad.dual_view.margin_fraction = 0.25;
        (void)compose_dual_view_image(main_image, inset_image, bad);
    }));
    FOGRE_CHECK(throws_invalid_argument([&] {
        DisplayConfig bad = dual_display;
        bad.dual_view.border_px = -1;
        (void)compose_dual_view_image(main_image, inset_image, bad);
    }));
    FOGRE_CHECK(throws_invalid_argument([&] {
        DisplayConfig bad = dual_display;
        bad.dual_view.corner = static_cast<DualViewCorner>(0);
        (void)compose_dual_view_image(main_image, inset_image, bad);
    }));
    FOGRE_CHECK(throws_invalid_argument([&] {
        RgbImage8 bad_inset = inset_image;
        bad_inset.pixels.pop_back();
        (void)compose_dual_view_image(main_image, bad_inset, dual_display);
    }));

    // Exact 1:1 capture with zero distortion/readout and reference exposure.
    std::vector<std::uint8_t> display_pixels = {
        10, 20, 30, 40, 50, 60, 70, 80, 90, 100, 110, 120, 130, 140, 150, 160, 170, 180,
    };
    DisplayFrameView frame_view;
    frame_view.refresh_time_ns = 0;
    frame_view.width = 3;
    frame_view.height = 2;
    frame_view.pixels = display_pixels.data();
    ScreenCaptureCameraConfig capture;
    capture.width = 3;
    capture.height = 2;
    capture.exposure_ns = 10'000'000;
    capture.reference_exposure_ns = 10'000'000;
    capture.line_time_ns = 0;
    const std::array<DisplayFrameView, 1> history{frame_view};
    const auto exact = capture_screen_pixels(history, capture, 5);
    FOGRE_CHECK(exact.width == 3 && exact.height == 2);
    FOGRE_CHECK(exact.exposure_start_ns == 5);
    FOGRE_CHECK(exact.completed_time_ns == 5 + 10'000'000);
    FOGRE_CHECK(screen_capture_completed_time(capture, 5) == 5 + 10'000'000);
    FOGRE_CHECK_NEAR(exact.exposure_gain, 1.0, 1e-12);
    FOGRE_CHECK(!exact.used_before_first_refresh);
    FOGRE_CHECK(exact.tear_rows.empty());
    FOGRE_CHECK(exact.pixels == display_pixels);

    // Rolling shutter samples the display refresh active at each row time.
    std::vector<std::uint8_t> red_pixels(4U * 8U * 3U, 0U);
    for (std::size_t i = 0; i < 4U * 8U; ++i) {
        red_pixels[i * 3U] = 255U;
    }
    std::vector<std::uint8_t> green_pixels(4U * 8U * 3U, 0U);
    for (std::size_t i = 0; i < 4U * 8U; ++i) {
        green_pixels[i * 3U + 1U] = 255U;
    }
    DisplayFrameView red_frame;
    red_frame.refresh_time_ns = 0;
    red_frame.width = 4;
    red_frame.height = 8;
    red_frame.pixels = red_pixels.data();
    DisplayFrameView green_frame;
    green_frame.refresh_time_ns = 10'000'125;
    green_frame.width = 4;
    green_frame.height = 8;
    green_frame.pixels = green_pixels.data();
    const std::array<DisplayFrameView, 2> two_refreshes{green_frame, red_frame};
    capture.width = 4;
    capture.height = 4;
    capture.line_time_ns = 10;
    const auto tearing = capture_screen_pixels(two_refreshes, capture, 100);
    FOGRE_CHECK(tearing.completed_time_ns == 100 + 10'000'000 + 3 * 10);
    FOGRE_CHECK(tearing.tear_rows.size() == 1 && tearing.tear_rows[0] == 3);
    FOGRE_CHECK(is_rgb(pixel_at(tearing.pixels, 4, 0, 0), 255, 0, 0));
    FOGRE_CHECK(is_rgb(pixel_at(tearing.pixels, 4, 0, 2), 255, 0, 0));
    FOGRE_CHECK(is_rgb(pixel_at(tearing.pixels, 4, 0, 3), 0, 255, 0));

    // Capture before the first refresh uses the earliest frame and flags it.
    const std::array<DisplayFrameView, 1> future_history{green_frame};
    const auto before = capture_screen_pixels(future_history, capture, 0);
    FOGRE_CHECK(before.used_before_first_refresh);
    FOGRE_CHECK(is_rgb(pixel_at(before.pixels, 4, 0, 0), 0, 255, 0));

    // Radial distortion keeps the center pixel and changes borders; extreme
    // distortion maps corners outside the display to background.
    RgbImage8 pattern;
    pattern.width = 5;
    pattern.height = 5;
    for (int y = 0; y < 5; ++y) {
        for (int x = 0; x < 5; ++x) {
            pattern.pixels.push_back(static_cast<std::uint8_t>(20 + x * 30));
            pattern.pixels.push_back(static_cast<std::uint8_t>(20 + y * 30));
            pattern.pixels.push_back(100);
        }
    }
    DisplayFrameView pattern_frame;
    pattern_frame.refresh_time_ns = 0;
    pattern_frame.width = 5;
    pattern_frame.height = 5;
    pattern_frame.pixels = pattern.pixels.data();
    const std::array<DisplayFrameView, 1> pattern_history{pattern_frame};
    capture.width = 5;
    capture.height = 5;
    capture.line_time_ns = 0;
    capture.k1 = 0.0;
    capture.k2 = 0.0;
    const auto undistorted = capture_screen_pixels(pattern_history, capture, 0);
    capture.k1 = 1.5;
    const auto distorted = capture_screen_pixels(pattern_history, capture, 0);
    const auto center_undistorted = pixel_at(undistorted.pixels, 5, 2, 2);
    const auto center_distorted = pixel_at(distorted.pixels, 5, 2, 2);
    FOGRE_CHECK(center_distorted == center_undistorted);
    FOGRE_CHECK(pixel_at(distorted.pixels, 5, 0, 0) != pixel_at(undistorted.pixels, 5, 0, 0));
    capture.k1 = 100.0;
    capture.background_rgb = {7, 8, 9};
    const auto extreme = capture_screen_pixels(pattern_history, capture, 0);
    FOGRE_CHECK(is_rgb(pixel_at(extreme.pixels, 5, 0, 0), 7, 8, 9));
    FOGRE_CHECK(pixel_at(extreme.pixels, 5, 2, 2) == center_undistorted);

    // Exposure gain scales and clamps.
    capture.k1 = 0.0;
    capture.exposure_ns = 20'000'000;
    capture.reference_exposure_ns = 10'000'000;
    capture.min_exposure_gain = 0.25;
    capture.max_exposure_gain = 4.0;
    const auto brighter = capture_screen_pixels(pattern_history, capture, 0);
    FOGRE_CHECK_NEAR(brighter.exposure_gain, 2.0, 1e-12);
    FOGRE_CHECK(pixel_at(brighter.pixels, 5, 0, 0)[0] == 40U);
    capture.exposure_ns = 100'000'000;
    const auto capped = capture_screen_pixels(pattern_history, capture, 0);
    FOGRE_CHECK_NEAR(capped.exposure_gain, 4.0, 1e-12);

    // Invalid capture inputs are rejected.
    FOGRE_CHECK(throws_invalid_argument([] {
        std::array<DisplayFrameView, 0> empty{};
        (void)capture_screen_pixels(empty, ScreenCaptureCameraConfig{}, 0);
    }));
    FOGRE_CHECK(throws_invalid_argument([&] {
        ScreenCaptureCameraConfig bad = capture;
        bad.width = 0;
        (void)capture_screen_pixels(pattern_history, bad, 0);
    }));
    FOGRE_CHECK(throws_invalid_argument([&] {
        ScreenCaptureCameraConfig bad = capture;
        bad.reference_exposure_ns = 0;
        (void)capture_screen_pixels(pattern_history, bad, 0);
    }));
    FOGRE_CHECK(throws_invalid_argument([&] {
        ScreenCaptureCameraConfig bad = capture;
        bad.k1 = std::numeric_limits<double>::quiet_NaN();
        (void)capture_screen_pixels(pattern_history, bad, 0);
    }));
    FOGRE_CHECK(throws_invalid_argument([&] {
        ScreenCaptureCameraConfig bad = capture;
        bad.min_exposure_gain = 2.0;
        bad.max_exposure_gain = 1.0;
        (void)capture_screen_pixels(pattern_history, bad, 0);
    }));
    FOGRE_CHECK(throws_invalid_argument(
        [&] { (void)capture_screen_pixels(pattern_history, capture, -1); }));

    return fogrescue::test::summary("test_screen_camera");
}
