// Demo vision algorithm: real pixel-based road/red-entity detection on Frame data.
#include <cmath>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <vector>

#include "check.hpp"
#include "fogrescue/algorithms/demo_vision.hpp"

using fogrescue::algorithms::DemoVisionAlgorithm;
using fogrescue::algorithms::DemoVisionConfig;
using fogrescue::core::Frame;
using fogrescue::core::ObservationBundle;
using fogrescue::core::ObservationSource;
using fogrescue::core::PixelFormat;
using fogrescue::core::SteeringKind;
using fogrescue::core::TimeNs;

namespace {

constexpr int kWidth = 100;
constexpr int kHeight = 80;

Frame make_frame(std::vector<std::uint8_t> pixels, std::uint64_t frame_id = 1,
                 PixelFormat format = PixelFormat::kRgb8)
{
    return Frame(1, frame_id, 1, 0, 0, ObservationSource::kVirtualCamera, kWidth, kHeight, format,
                 std::move(pixels));
}

std::vector<std::uint8_t> blank_rgb()
{
    return std::vector<std::uint8_t>(static_cast<std::size_t>(kWidth) * kHeight * 3, 10);
}

void fill_rect_rgb(std::vector<std::uint8_t>& pixels, int x0, int y0, int x1, int y1,
                   std::uint8_t r, std::uint8_t g, std::uint8_t b)
{
    for (int y = y0; y < y1; ++y) {
        for (int x = x0; x < x1; ++x) {
            const std::size_t offset =
                (static_cast<std::size_t>(y) * kWidth + static_cast<std::size_t>(x)) * 3U;
            pixels[offset] = r;
            pixels[offset + 1] = g;
            pixels[offset + 2] = b;
        }
    }
}

ObservationBundle bundle_for(Frame const& frame)
{
    ObservationBundle bundle;
    bundle.session_generation = 1;
    bundle.frame = frame;
    return bundle;
}

}  // namespace

int main()
{
    // Config validation.
    bool bad_gain = false;
    bool bad_threshold = false;
    try {
        DemoVisionAlgorithm bad(DemoVisionConfig{1.0, 0.5, -0.1, 0.001, 200.0});
    } catch (std::invalid_argument const&) {
        bad_gain = true;
    }
    try {
        DemoVisionAlgorithm bad(DemoVisionConfig{1.0, 0.5, 0.4, -0.001, 200.0});
    } catch (std::invalid_argument const&) {
        bad_threshold = true;
    }
    FOGRE_CHECK(bad_gain);
    FOGRE_CHECK(bad_threshold);

    // Road appearing on the right (centroid 65 vs 49.5) yields positive steering.
    {
        std::vector<std::uint8_t> pixels = blank_rgb();
        fill_rect_rgb(pixels, 55, 60, 76, 80, 245, 245, 245);
        Frame frame = make_frame(pixels, 11);
        DemoVisionAlgorithm algorithm;
        auto init_result = algorithm.on_init();
        FOGRE_CHECK(init_result == fogrescue::core::AlgorithmStatus::kOk);
        auto result = algorithm.on_step(bundle_for(frame), 1234);
        FOGRE_CHECK(result.status == fogrescue::core::AlgorithmStatus::kOk);
        FOGRE_CHECK(result.command.has_value());
        if (result.command) {
            FOGRE_CHECK(result.command->steering_kind == SteeringKind::kFrontWheelRad);
            FOGRE_CHECK_NEAR(result.command->speed_mps, 1.0, 1e-12);
            FOGRE_CHECK(result.command->steering_value > 0.0);
            const double expected_centroid = (55.0 + 75.0) * 0.5;
            const double expected_error =
                (expected_centroid - (kWidth - 1) * 0.5) / ((kWidth - 1) * 0.5);
            FOGRE_CHECK_NEAR(result.command->steering_value, 0.4 * expected_error, 1e-9);
        }
        FOGRE_CHECK(result.debug.source_frame_id == 11);
        FOGRE_CHECK(result.debug.session_generation == 1);
        FOGRE_CHECK(result.debug.matches_frame(frame));
        FOGRE_CHECK(!result.debug.texts.empty());
        FOGRE_CHECK(result.debug.detections.empty());
        FOGRE_CHECK(algorithm.frames_processed() == 1);
    }

    // Road on the left yields negative steering.
    {
        std::vector<std::uint8_t> pixels = blank_rgb();
        fill_rect_rgb(pixels, 25, 60, 46, 80, 245, 245, 245);
        DemoVisionAlgorithm algorithm;
        auto result = algorithm.on_step(bundle_for(make_frame(pixels, 12)), 0);
        FOGRE_CHECK(result.command.has_value());
        if (result.command) {
            FOGRE_CHECK(result.command->steering_value < 0.0);
        }
    }

    // Red virtual entity in a centered-road frame slows down and reports a detection box.
    {
        std::vector<std::uint8_t> pixels = blank_rgb();
        fill_rect_rgb(pixels, 40, 60, 60, 80, 245, 245, 245);
        fill_rect_rgb(pixels, 10, 10, 20, 20, 230, 30, 30);
        DemoVisionAlgorithm algorithm;
        auto result = algorithm.on_step(bundle_for(make_frame(pixels, 13)), 0);
        FOGRE_CHECK(result.command.has_value());
        if (result.command) {
            FOGRE_CHECK_NEAR(result.command->speed_mps, 0.5, 1e-12);
        }
        FOGRE_CHECK(result.debug.detections.size() == 1);
        if (result.debug.detections.size() == 1) {
            const auto& det = result.debug.detections[0];
            FOGRE_CHECK(det.label == "red_entity");
            FOGRE_CHECK(det.confidence > 0.0);
            FOGRE_CHECK_NEAR(det.x_px, 10.0, 1e-9);
            FOGRE_CHECK_NEAR(det.y_px, 10.0, 1e-9);
            FOGRE_CHECK_NEAR(det.width_px, 10.0, 1e-9);
            FOGRE_CHECK_NEAR(det.height_px, 10.0, 1e-9);
        }
    }

    // Blank frame: no road, no command, but debug output still bound to the frame.
    {
        std::vector<std::uint8_t> pixels = blank_rgb();
        DemoVisionAlgorithm algorithm;
        auto result = algorithm.on_step(bundle_for(make_frame(pixels, 14)), 0);
        FOGRE_CHECK(result.status == fogrescue::core::AlgorithmStatus::kOk);
        FOGRE_CHECK(!result.command.has_value());
        FOGRE_CHECK(result.debug.source_frame_id == 14);
        FOGRE_CHECK(algorithm.frames_processed() == 1);

        // Workbench demo mode opts into an explicit safe stop on road loss.
        DemoVisionConfig stop_config;
        stop_config.stop_when_road_lost = true;
        DemoVisionAlgorithm stop_algorithm(stop_config);
        auto stop_result = stop_algorithm.on_step(bundle_for(make_frame(pixels, 15)), 0);
        FOGRE_CHECK(stop_result.status == fogrescue::core::AlgorithmStatus::kOk);
        FOGRE_CHECK(stop_result.command.has_value());
        if (stop_result.command) {
            FOGRE_CHECK_NEAR(stop_result.command->speed_mps, 0.0, 1e-12);
            FOGRE_CHECK_NEAR(stop_result.command->steering_value, 0.0, 1e-12);
            FOGRE_CHECK(stop_result.command->steering_kind == SteeringKind::kFrontWheelRad);
        }
    }

    // No frame in bundle: returns ok without command; reset clears counters.
    {
        DemoVisionAlgorithm algorithm;
        ObservationBundle empty_bundle;
        empty_bundle.session_generation = 1;
        auto result = algorithm.on_step(empty_bundle, 0);
        FOGRE_CHECK(result.status == fogrescue::core::AlgorithmStatus::kOk);
        FOGRE_CHECK(!result.command.has_value());
        FOGRE_CHECK(result.debug.source_frame_id == 0);
        FOGRE_CHECK(algorithm.frames_processed() == 0);

        std::vector<std::uint8_t> pixels = blank_rgb();
        fill_rect_rgb(pixels, 40, 60, 60, 80, 245, 245, 245);
        (void)algorithm.on_step(bundle_for(make_frame(pixels, 15)), 0);
        FOGRE_CHECK(algorithm.frames_processed() == 1);
        algorithm.on_reset();
        FOGRE_CHECK(algorithm.frames_processed() == 0);
        algorithm.on_shutdown();
    }

    // BGR8 frame uses the same channel-order-independent logic.
    {
        std::vector<std::uint8_t> pixels = blank_rgb();
        // In BGR8, white is (245,245,245) and red is (30,30,230).
        fill_rect_rgb(pixels, 40, 60, 60, 80, 245, 245, 245);
        fill_rect_rgb(pixels, 10, 10, 20, 20, 30, 30, 230);
        DemoVisionAlgorithm algorithm;
        auto result = algorithm.on_step(bundle_for(make_frame(pixels, 16, PixelFormat::kBgr8)), 0);
        FOGRE_CHECK(result.command.has_value());
        if (result.command) {
            FOGRE_CHECK_NEAR(result.command->speed_mps, 0.5, 1e-12);
        }
        FOGRE_CHECK(result.debug.detections.size() == 1);
    }

    // set_config validates and updates live configuration; reset preserves it.
    {
        std::vector<std::uint8_t> pixels = blank_rgb();
        fill_rect_rgb(pixels, 40, 60, 60, 80, 245, 245, 245);
        DemoVisionAlgorithm algorithm;
        DemoVisionConfig updated = algorithm.config();
        updated.cruise_speed_mps = 1.75;
        updated.slowed_speed_mps = 0.25;
        updated.steering_gain_rad = 0.2;
        algorithm.set_config(updated);
        FOGRE_CHECK_NEAR(algorithm.config().cruise_speed_mps, 1.75, 1e-12);
        auto changed = algorithm.on_step(bundle_for(make_frame(pixels, 20)), 0);
        FOGRE_CHECK(changed.command.has_value());
        if (changed.command) {
            FOGRE_CHECK_NEAR(changed.command->speed_mps, 1.75, 1e-12);
        }
        algorithm.on_reset();
        FOGRE_CHECK(algorithm.frames_processed() == 0);
        FOGRE_CHECK_NEAR(algorithm.config().cruise_speed_mps, 1.75, 1e-12);
        auto after_reset = algorithm.on_step(bundle_for(make_frame(pixels, 21)), 0);
        FOGRE_CHECK(after_reset.command.has_value());
        if (after_reset.command) {
            FOGRE_CHECK_NEAR(after_reset.command->speed_mps, 1.75, 1e-12);
        }

        bool bad_nan = false;
        bool bad_negative = false;
        bool bad_updated_threshold = false;
        DemoVisionConfig invalid = algorithm.config();
        invalid.steering_gain_rad = std::numeric_limits<double>::quiet_NaN();
        try {
            algorithm.set_config(invalid);
        } catch (std::invalid_argument const&) {
            bad_nan = true;
        }
        invalid = algorithm.config();
        invalid.cruise_speed_mps = -0.1;
        try {
            algorithm.set_config(invalid);
        } catch (std::invalid_argument const&) {
            bad_negative = true;
        }
        invalid = algorithm.config();
        invalid.red_area_threshold = 1.5;
        try {
            algorithm.set_config(invalid);
        } catch (std::invalid_argument const&) {
            bad_updated_threshold = true;
        }
        FOGRE_CHECK(bad_nan && bad_negative && bad_updated_threshold);
        FOGRE_CHECK_NEAR(algorithm.config().cruise_speed_mps, 1.75, 1e-12);
        FOGRE_CHECK_NEAR(algorithm.config().steering_gain_rad, 0.2, 1e-12);
    }

    return fogrescue::test::summary("test_demo_vision");
}
