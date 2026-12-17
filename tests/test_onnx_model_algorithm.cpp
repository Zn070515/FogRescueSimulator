// W5/A08 model-profile driven real ONNX classification on observation frames.
// Skips (exit 77) when no ONNX Runtime shared library is available.
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <vector>

#include "check.hpp"
#include "fogrescue/algorithms/onnx_model_algorithm.hpp"
#include "test_env.hpp"

using fogrescue::algorithms::OnnxModelAlgorithm;
using fogrescue::algorithms::softmax_stable;
using fogrescue::core::AlgorithmStatus;
using fogrescue::core::Frame;
using fogrescue::core::load_model_profile_from_json;
using fogrescue::core::ModelProfile;
using fogrescue::core::ModelProfileError;
using fogrescue::core::ObservationBundle;
using fogrescue::core::ObservationSource;
using fogrescue::core::OnnxModelError;
using fogrescue::core::PixelFormat;

namespace {

const char* kProfileJson = R"json({
  "schema_version": 1,
  "id": "tiny_color_classifier",
  "task": "classification",
  "input_name": "images",
  "output_name": "logits",
  "input_shape": [1, 3, 8, 8],
  "layout": "nchw",
  "color_order": "rgb",
  "resize": "nearest",
  "normalize": { "scale": 0.00392156862745098, "mean": [0, 0, 0], "std": [1, 1, 1] },
  "labels": ["blue", "red"],
  "confidence_threshold": 0.5
})json";

const char* kDetectionProfileJson = R"json({
  "schema_version": 2,
  "id": "tiny_yolo_detection",
  "task": "detection",
  "input_name": "images",
  "output_name": "grid",
  "input_shape": [1, 3, 8, 8],
  "layout": "nchw",
  "color_order": "rgb",
  "resize": "nearest",
  "normalize": { "scale": 0.00392156862745098, "mean": [0, 0, 0], "std": [1, 1, 1] },
  "labels": ["blue", "red"],
  "confidence_threshold": 0.6,
  "letterbox": { "enabled": false, "pad_value": 114 },
  "detection": {
    "format": "yolo_grid",
    "anchors": [[2.0, 2.0]],
    "objectness_threshold": 0.25,
    "nms_iou_threshold": 0.5,
    "max_detections": 4,
    "min_box_size_px": 0.0,
    "filter_invalid_boxes": false
  }
})json";

std::filesystem::path find_runtime_library()
{
#ifdef FOGRE_ORT_LIBRARY_PATH
    std::filesystem::path configured = FOGRE_ORT_LIBRARY_PATH;
    if (!configured.empty() && std::filesystem::exists(configured)) {
        return configured;
    }
#endif
    const std::filesystem::path from_env = fogrescue::test::env_path("FOGRE_ORT_LIBRARY");
    if (!from_env.empty() && std::filesystem::exists(from_env)) {
        return from_env;
    }
    return {};
}

Frame make_solid_frame(int size, std::uint8_t r, std::uint8_t g, std::uint8_t b, PixelFormat format,
                       std::uint64_t frame_id)
{
    const std::size_t channels = format == PixelFormat::kGray8 ? 1U : 3U;
    std::vector<std::uint8_t> pixels(static_cast<std::size_t>(size) * size * channels);
    for (std::size_t i = 0; i < pixels.size(); i += channels) {
        if (channels == 1) {
            pixels[i] = r;
        } else if (format == PixelFormat::kRgb8) {
            pixels[i] = r;
            pixels[i + 1] = g;
            pixels[i + 2] = b;
        } else {
            pixels[i] = b;
            pixels[i + 1] = g;
            pixels[i + 2] = r;
        }
    }
    return Frame(1, frame_id, 3, 1000, 2000, ObservationSource::kVirtualCamera, size, size, format,
                 std::move(pixels));
}

ObservationBundle bundle_for(Frame const& frame)
{
    ObservationBundle bundle;
    bundle.session_generation = frame.session_generation();
    bundle.frame = frame;
    return bundle;
}

bool has_text_containing(fogrescue::core::DebugOutput const& debug, std::string const& needle)
{
    for (auto const& text : debug.texts) {
        if (text.find(needle) != std::string::npos) {
            return true;
        }
    }
    return false;
}

template <typename Exception, typename Fn>
bool throws_as(Fn&& fn)
{
    try {
        fn();
        return false;
    } catch (Exception const&) {
        return true;
    } catch (...) {
        return false;
    }
}

}  // namespace

int main()
{
    // Softmax stability and analytic checks (no runtime needed).
    {
        auto balanced = softmax_stable({1000.0f, 1000.0f});
        FOGRE_CHECK(balanced.size() == 2);
        FOGRE_CHECK_NEAR(balanced[0], 0.5, 1e-12);
        FOGRE_CHECK_NEAR(balanced[1], 0.5, 1e-12);
        auto skewed = softmax_stable({10.0f, -10.0f});
        FOGRE_CHECK_NEAR(skewed[0], 1.0, 1e-6);
        FOGRE_CHECK_NEAR(skewed[1], 0.0, 1e-6);
        FOGRE_CHECK(throws_as<std::invalid_argument>([] { (void)softmax_stable({}); }));
    }

    const std::filesystem::path runtime = find_runtime_library();
    if (runtime.empty()) {
        std::printf(
            "SKIP: ONNX Runtime shared library not configured (set FOGRE_ORT_LIBRARY "
            "or configure -DFOGRE_ORT_LIBRARY=...)\n");
        return 77;
    }

    const std::filesystem::path model_path =
        std::filesystem::path(FOGRE_SOURCE_DIR) / "tests" / "models" / "tiny_color_classifier.onnx";
    ModelProfile profile = load_model_profile_from_json(kProfileJson);
    FOGRE_CHECK_NEAR(softmax_stable({0.0f, 0.0f})[0], 0.5, 1e-12);

    // Bad model file and mismatched profile are rejected at construction.
    FOGRE_CHECK(throws_as<OnnxModelError>([&] {
        OnnxModelAlgorithm bad(profile, runtime, std::filesystem::path("missing_model.onnx"));
    }));
    {
        ModelProfile mismatch = profile;
        mismatch.input_name = "wrong_input";
        FOGRE_CHECK(throws_as<ModelProfileError>(
            [&] { OnnxModelAlgorithm bad(mismatch, runtime, model_path); }));
    }
    {
        ModelProfile mismatch = profile;
        mismatch.input_shape = {1, 3, 4, 4};
        FOGRE_CHECK(throws_as<ModelProfileError>(
            [&] { OnnxModelAlgorithm bad(mismatch, runtime, model_path); }));
    }

    OnnxModelAlgorithm algorithm(profile, runtime, model_path);
    FOGRE_CHECK(algorithm.on_init() == AlgorithmStatus::kOk);
    FOGRE_CHECK(!algorithm.runtime_version().empty());
    FOGRE_CHECK(algorithm.profile().id == "tiny_color_classifier");

    // Blue RGB frame classifies as "blue" with a full-frame detection bound to the source frame.
    Frame blue = make_solid_frame(8, 0, 0, 255, PixelFormat::kRgb8, 55);
    auto blue_result = algorithm.on_step(bundle_for(blue), 12345);
    FOGRE_CHECK(blue_result.status == AlgorithmStatus::kOk);
    FOGRE_CHECK(!blue_result.command.has_value());
    FOGRE_CHECK(blue_result.debug.matches_frame(blue));
    FOGRE_CHECK(has_text_containing(blue_result.debug, "label=blue"));
    FOGRE_CHECK(has_text_containing(blue_result.debug, "model=tiny_color_classifier"));
    FOGRE_CHECK(blue_result.debug.detections.size() == 1);
    if (blue_result.debug.detections.size() == 1) {
        const auto& det = blue_result.debug.detections[0];
        FOGRE_CHECK(det.label == "blue");
        FOGRE_CHECK(det.confidence > 0.99);
        FOGRE_CHECK(det.x_px == 0.0);
        FOGRE_CHECK(det.y_px == 0.0);
        FOGRE_CHECK(det.width_px == 8.0);
        FOGRE_CHECK(det.height_px == 8.0);
    }
    FOGRE_CHECK(algorithm.frames_processed() == 1);
    FOGRE_CHECK(algorithm.last_classification().has_value());
    if (algorithm.last_classification().has_value()) {
        const auto& classification = *algorithm.last_classification();
        FOGRE_CHECK(classification.label == "blue");
        FOGRE_CHECK_NEAR(classification.confidence, 1.0, 0.01);
        FOGRE_CHECK(classification.probabilities.size() == 2);
        if (classification.probabilities.size() == 2) {
            FOGRE_CHECK_NEAR(classification.probabilities[0] + classification.probabilities[1], 1.0,
                             1e-9);
            FOGRE_CHECK_NEAR(classification.probabilities[0], classification.confidence, 1e-9);
        }
    }

    // Varying input (red frame) changes the real model output to "red".
    Frame red = make_solid_frame(8, 255, 0, 0, PixelFormat::kRgb8, 56);
    auto red_result = algorithm.on_step(bundle_for(red), 0);
    FOGRE_CHECK(red_result.status == AlgorithmStatus::kOk);
    FOGRE_CHECK(red_result.debug.matches_frame(red));
    FOGRE_CHECK(has_text_containing(red_result.debug, "label=red"));
    FOGRE_CHECK(red_result.debug.detections.size() == 1);
    if (red_result.debug.detections.size() == 1) {
        FOGRE_CHECK(red_result.debug.detections[0].label == "red");
    }
    FOGRE_CHECK(algorithm.last_classification().has_value());
    if (algorithm.last_classification().has_value()) {
        FOGRE_CHECK(algorithm.last_classification()->label == "red");
    }

    // BGR8 source channel order is converted according to the profile color_order.
    Frame red_bgr = make_solid_frame(8, 255, 0, 0, PixelFormat::kBgr8, 57);
    auto bgr_result = algorithm.on_step(bundle_for(red_bgr), 0);
    FOGRE_CHECK(bgr_result.status == AlgorithmStatus::kOk);
    FOGRE_CHECK(has_text_containing(bgr_result.debug, "label=red"));
    FOGRE_CHECK(algorithm.frames_processed() == 3);

    // High confidence threshold suppresses detections while still reporting real top label.
    {
        ModelProfile strict = profile;
        strict.confidence_threshold = 1.0;
        OnnxModelAlgorithm strict_algorithm(strict, runtime, model_path);
        auto strict_result = strict_algorithm.on_step(bundle_for(blue), 0);
        FOGRE_CHECK(strict_result.status == AlgorithmStatus::kOk);
        FOGRE_CHECK(has_text_containing(strict_result.debug, "label=blue"));
        FOGRE_CHECK(strict_result.debug.detections.empty());
    }

    // Missing frame returns ok without detection; reset clears counters.
    {
        OnnxModelAlgorithm fresh(profile, runtime, model_path);
        ObservationBundle empty_bundle;
        empty_bundle.session_generation = 1;
        auto empty_result = fresh.on_step(empty_bundle, 0);
        FOGRE_CHECK(empty_result.status == AlgorithmStatus::kOk);
        FOGRE_CHECK(empty_result.debug.detections.empty());
        FOGRE_CHECK(has_text_containing(empty_result.debug, "no_frame"));
        FOGRE_CHECK(fresh.frames_processed() == 0);
        FOGRE_CHECK(!fresh.last_classification().has_value());
        (void)fresh.on_step(bundle_for(blue), 0);
        FOGRE_CHECK(fresh.frames_processed() == 1);
        FOGRE_CHECK(fresh.last_classification().has_value());
        fresh.on_reset();
        FOGRE_CHECK(fresh.frames_processed() == 0);
        FOGRE_CHECK(!fresh.last_classification().has_value());
        fresh.on_shutdown();
    }

    // ModelProfile v2 yolo_grid detection parity with the TFLite path: the same
    // preprocessing, decode, per-class NMS and DebugOutput contract.
    {
        const std::filesystem::path detection_model = std::filesystem::path(FOGRE_SOURCE_DIR) /
                                                      "tests" / "models" /
                                                      "tiny_yolo_detection.onnx";
        ModelProfile detection_profile = load_model_profile_from_json(kDetectionProfileJson);
        OnnxModelAlgorithm detector(detection_profile, runtime, detection_model);
        FOGRE_CHECK(detector.on_init() == AlgorithmStatus::kOk);
        FOGRE_CHECK(detector.profile().task == fogrescue::core::ModelTask::kDetection);
        const auto shape = detector.output_shape();
        FOGRE_CHECK(shape.size() == 4U);
        if (shape.size() == 4U) {
            FOGRE_CHECK(shape[0] == 1 && shape[1] == 2 && shape[2] == 2 && shape[3] == 7);
        }

        Frame red_frame = make_solid_frame(8, 255, 0, 0, PixelFormat::kRgb8, 101);
        auto det_red_result = detector.on_step(bundle_for(red_frame), 0);
        FOGRE_CHECK(det_red_result.status == AlgorithmStatus::kOk);
        FOGRE_CHECK(det_red_result.debug.matches_frame(red_frame));
        FOGRE_CHECK(has_text_containing(det_red_result.debug, "task=detection"));
        FOGRE_CHECK(has_text_containing(det_red_result.debug, "grid=2x2"));
        FOGRE_CHECK(det_red_result.debug.detections.size() == 1U);
        FOGRE_CHECK(!detector.last_classification().has_value());
        if (det_red_result.debug.detections.size() == 1U) {
            const auto& det = det_red_result.debug.detections[0];
            FOGRE_CHECK(det.label == "red");
            FOGRE_CHECK(det.confidence > 0.9);
            FOGRE_CHECK_NEAR(det.x_px, 1.0, 1e-3);
            FOGRE_CHECK_NEAR(det.y_px, 1.0, 1e-3);
            FOGRE_CHECK_NEAR(det.width_px, 2.0, 1e-3);
            FOGRE_CHECK_NEAR(det.height_px, 2.0, 1e-3);
        }

        // Varying input (blue frame) changes the real model output to "blue".
        Frame blue_frame = make_solid_frame(8, 0, 0, 255, PixelFormat::kRgb8, 102);
        auto det_blue_result = detector.on_step(bundle_for(blue_frame), 0);
        FOGRE_CHECK(det_blue_result.status == AlgorithmStatus::kOk);
        FOGRE_CHECK(det_blue_result.debug.matches_frame(blue_frame));
        FOGRE_CHECK(det_blue_result.debug.detections.size() == 1U);
        if (det_blue_result.debug.detections.size() == 1U) {
            FOGRE_CHECK(det_blue_result.debug.detections[0].label == "blue");
        }

        // BGR8 source channel order follows the profile color_order.
        Frame red_bgr_frame = make_solid_frame(8, 255, 0, 0, PixelFormat::kBgr8, 103);
        auto det_bgr_result = detector.on_step(bundle_for(red_bgr_frame), 0);
        FOGRE_CHECK(det_bgr_result.status == AlgorithmStatus::kOk);
        FOGRE_CHECK(det_bgr_result.debug.detections.size() == 1U);
        if (det_bgr_result.debug.detections.size() == 1U) {
            FOGRE_CHECK(det_bgr_result.debug.detections[0].label == "red");
        }
        FOGRE_CHECK(detector.frames_processed() == 3U);

        // High score threshold suppresses detections without fabricating output.
        {
            ModelProfile strict = detection_profile;
            strict.confidence_threshold = 1.0;
            OnnxModelAlgorithm strict_detector(strict, runtime, detection_model);
            auto strict_result = strict_detector.on_step(bundle_for(red_frame), 0);
            FOGRE_CHECK(strict_result.status == AlgorithmStatus::kOk);
            FOGRE_CHECK(strict_result.debug.detections.empty());
            FOGRE_CHECK(has_text_containing(strict_result.debug, "detections=0"));
        }

        // Missing frame returns ok without detections; reset clears the counter.
        {
            ObservationBundle empty_bundle;
            empty_bundle.session_generation = 1;
            auto empty_result = detector.on_step(empty_bundle, 0);
            FOGRE_CHECK(empty_result.status == AlgorithmStatus::kOk);
            FOGRE_CHECK(empty_result.debug.detections.empty());
            FOGRE_CHECK(has_text_containing(empty_result.debug, "no_frame"));
            FOGRE_CHECK(detector.frames_processed() == 3U);
            detector.on_reset();
            FOGRE_CHECK(detector.frames_processed() == 0U);
            detector.on_shutdown();
        }

        // Profile/model contract mismatches are rejected at construction.
        {
            ModelProfile wrong_anchors = detection_profile;
            wrong_anchors.detection.anchors = {{2.0, 2.0}, {4.0, 4.0}};
            FOGRE_CHECK(throws_as<ModelProfileError>(
                [&] { OnnxModelAlgorithm bad(wrong_anchors, runtime, detection_model); }));
        }
        {
            FOGRE_CHECK(throws_as<ModelProfileError>(
                [&] { OnnxModelAlgorithm bad(detection_profile, runtime, model_path); }));
        }
    }

    return fogrescue::test::summary("test_onnx_model_algorithm");
}
