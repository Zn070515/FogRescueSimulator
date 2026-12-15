#include "fogrescue/algorithms/demo_vision.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <stdexcept>
#include <utility>

namespace fogrescue::algorithms {
namespace {

using core::AlgorithmCommandIntent;
using core::AlgorithmResult;
using core::AlgorithmStatus;
using core::DebugDetection;
using core::Frame;
using core::ObservationBundle;
using core::PixelFormat;
using core::SteeringKind;
using core::TimeNs;

auto finite_non_negative(double value) noexcept -> bool
{
    return std::isfinite(value) && value >= 0.0;
}

void validate_config(DemoVisionConfig const& config)
{
    if (!finite_non_negative(config.cruise_speed_mps) ||
        !finite_non_negative(config.slowed_speed_mps) ||
        !finite_non_negative(config.steering_gain_rad) ||
        !finite_non_negative(config.red_area_threshold) ||
        !finite_non_negative(config.min_road_brightness)) {
        throw std::invalid_argument("demo vision config values must be finite and non-negative");
    }
    if (config.red_area_threshold > 1.0 || config.min_road_brightness > 255.0) {
        throw std::invalid_argument("demo vision threshold outside valid range");
    }
}

}  // namespace

DemoVisionAlgorithm::DemoVisionAlgorithm(DemoVisionConfig config) : config_(config)
{
    validate_config(config_);
}

void DemoVisionAlgorithm::set_config(DemoVisionConfig config)
{
    validate_config(config);
    config_ = config;
}

auto DemoVisionAlgorithm::on_init() -> AlgorithmStatus
{
    return AlgorithmStatus::kOk;
}

auto DemoVisionAlgorithm::on_step(ObservationBundle const& observation, TimeNs) -> AlgorithmResult
{
    AlgorithmResult result;
    if (!observation.frame) {
        result.debug.texts.push_back("no_frame");
        return result;
    }

    const Frame& frame = *observation.frame;
    result.debug = core::make_debug_output(frame);

    const int width = frame.width();
    const int height = frame.height();
    const std::size_t channels = frame.channels();
    const std::size_t stride = frame.stride();
    const std::uint8_t* pixels = frame.data();
    const PixelFormat format = frame.pixel_format();

    auto read_rgb = [&](int x, int y, int& r, int& g, int& b) noexcept {
        const std::uint8_t* p =
            pixels + static_cast<std::size_t>(y) * stride + static_cast<std::size_t>(x) * channels;
        if (format == PixelFormat::kGray8) {
            r = p[0];
            g = p[0];
            b = p[0];
        } else if (format == PixelFormat::kRgb8) {
            r = p[0];
            g = p[1];
            b = p[2];
        } else {
            b = p[0];
            g = p[1];
            r = p[2];
        }
    };

    const int band_top = (height * 3) / 4;
    std::int64_t road_count = 0;
    double road_sum_x = 0.0;
    std::int64_t red_count = 0;
    int red_min_x = width;
    int red_min_y = height;
    int red_max_x = -1;
    int red_max_y = -1;

    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            int r = 0;
            int g = 0;
            int b = 0;
            read_rgb(x, y, r, g, b);

            if (r >= 160 && g <= 90 && b <= 90) {
                ++red_count;
                red_min_x = std::min(red_min_x, x);
                red_min_y = std::min(red_min_y, y);
                red_max_x = std::max(red_max_x, x);
                red_max_y = std::max(red_max_y, y);
            }
            if (y >= band_top && static_cast<double>(r) >= config_.min_road_brightness &&
                static_cast<double>(g) >= config_.min_road_brightness &&
                static_cast<double>(b) >= config_.min_road_brightness) {
                ++road_count;
                road_sum_x += static_cast<double>(x);
            }
        }
    }

    ++frames_processed_;

    const auto total_pixels = static_cast<std::size_t>(width) * static_cast<std::size_t>(height);
    const std::size_t min_road_pixels = std::max<std::size_t>(16U, total_pixels / 1000U);
    const bool road_found = road_count >= static_cast<std::int64_t>(min_road_pixels);

    char text[160] = {};
    if (!road_found) {
        result.debug.texts.push_back("road_not_found");
        if (config_.stop_when_road_lost) {
            AlgorithmCommandIntent stop;
            stop.speed_mps = 0.0;
            stop.steering_kind = SteeringKind::kFrontWheelRad;
            stop.steering_value = 0.0;
            result.command = stop;
        }
        return result;
    }

    const double centroid_x = road_sum_x / static_cast<double>(road_count);
    const double half_extent = 0.5 * static_cast<double>(width - 1);
    const double center_error = half_extent > 0.0 ? (centroid_x - half_extent) / half_extent : 0.0;
    const double steering = config_.steering_gain_rad * center_error;
    std::snprintf(text, sizeof(text), "road_center_x=%.2f center_error=%.4f", centroid_x,
                  center_error);
    result.debug.texts.push_back(text);

    const double red_fraction =
        total_pixels > 0 ? static_cast<double>(red_count) / static_cast<double>(total_pixels) : 0.0;
    const bool obstacle_present = red_count > 0 && red_fraction >= config_.red_area_threshold;
    if (obstacle_present) {
        DebugDetection detection;
        detection.label = "red_entity";
        detection.confidence =
            std::min(1.0, red_fraction / std::max(config_.red_area_threshold, 1e-9));
        detection.x_px = static_cast<double>(red_min_x);
        detection.y_px = static_cast<double>(red_min_y);
        detection.width_px = static_cast<double>(red_max_x - red_min_x + 1);
        detection.height_px = static_cast<double>(red_max_y - red_min_y + 1);
        result.debug.detections.push_back(std::move(detection));

        std::snprintf(text, sizeof(text), "red_entity_detected area=%.4f", red_fraction);
        result.debug.texts.push_back(text);
    }

    AlgorithmCommandIntent intent;
    intent.speed_mps = obstacle_present ? config_.slowed_speed_mps : config_.cruise_speed_mps;
    intent.steering_kind = SteeringKind::kFrontWheelRad;
    intent.steering_value = steering;
    result.command = intent;
    return result;
}

auto DemoVisionAlgorithm::on_reset() -> void
{
    frames_processed_ = 0;
}

auto DemoVisionAlgorithm::on_shutdown() -> void {}

auto DemoVisionAlgorithm::frames_processed() const noexcept -> std::uint64_t
{
    return frames_processed_;
}

auto DemoVisionAlgorithm::config() const noexcept -> DemoVisionConfig const&
{
    return config_;
}

}  // namespace fogrescue::algorithms
