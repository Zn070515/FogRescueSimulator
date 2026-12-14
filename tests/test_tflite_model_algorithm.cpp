// W5 TFLite algorithm integration: classification via tiny repo fixture and
// optional local complex detection model via ModelProfile v2 yolo_grid.
// Skips (exit 77) when the LiteRT runtime library is unavailable.
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <string>
#include <vector>

#include "check.hpp"
#include "fogrescue/algorithms/tflite_model_algorithm.hpp"
#include "fogrescue/core/model_profile.hpp"
#include "test_env.hpp"

using fogrescue::algorithms::TfliteModelAlgorithm;
using fogrescue::core::AlgorithmResult;
using fogrescue::core::AlgorithmStatus;
using fogrescue::core::Frame;
using fogrescue::core::load_model_profile_from_json;
using fogrescue::core::ModelProfile;
using fogrescue::core::ModelProfileError;
using fogrescue::core::ObservationBundle;
using fogrescue::core::ObservationSource;
using fogrescue::core::PixelFormat;
using fogrescue::core::TfliteModelError;

namespace {

std::filesystem::path find_litert_library()
{
#ifdef FOGRE_LITERT_LIBRARY_PATH
    std::filesystem::path configured = FOGRE_LITERT_LIBRARY_PATH;
    if (!configured.empty() && std::filesystem::exists(configured)) {
        return configured;
    }
#endif
    return fogrescue::test::env_path("FOGRE_LITERT_LIBRARY");
}

std::filesystem::path find_tflite_model()
{
#ifdef FOGRE_TFLITE_MODEL_PATH
    std::filesystem::path configured = FOGRE_TFLITE_MODEL_PATH;
    if (!configured.empty() && std::filesystem::exists(configured)) {
        return configured;
    }
#endif
    return fogrescue::test::env_path("FOGRE_TFLITE_MODEL");
}

Frame make_solid_frame(int width, int height, std::uint8_t r, std::uint8_t g, std::uint8_t b)
{
    std::vector<std::uint8_t> pixels(static_cast<std::size_t>(width) *
                                     static_cast<std::size_t>(height) * 3U);
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            const std::size_t base =
                (static_cast<std::size_t>(y) * static_cast<std::size_t>(width) +
                 static_cast<std::size_t>(x)) *
                3U;
            pixels[base] = r;
            pixels[base + 1U] = g;
            pixels[base + 2U] = b;
        }
    }
    return Frame(1, 1, 1, 0, 0, ObservationSource::kVirtualCamera, width, height,
                 PixelFormat::kRgb8, std::move(pixels));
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

template <typename Fn>
bool throws_profile_error(Fn&& fn)
{
    try {
        fn();
        return false;
    } catch (ModelProfileError const&) {
        return true;
    } catch (...) {
        return false;
    }
}

std::string classification_profile_json(std::string const& input_name,
                                        std::string const& output_name)
{
    return "{\n"
           "  \"schema_version\": 2,\n"
           "  \"id\": \"tiny_tflite_classifier\",\n"
           "  \"task\": \"classification\",\n"
           "  \"input_name\": \"" +
           input_name +
           "\",\n"
           "  \"output_name\": \"" +
           output_name +
           "\",\n"
           "  \"input_shape\": [1, 8, 8, 3],\n"
           "  \"layout\": \"nhwc\",\n"
           "  \"color_order\": \"rgb\",\n"
           "  \"resize\": \"nearest\",\n"
           "  \"normalize\": {\"scale\": 0.00392156862745098, \"mean\": [0, 0, 0], "
           "\"std\": [1, 1, 1]},\n"
           "  \"labels\": [\"blue\", \"red\"],\n"
           "  \"confidence_threshold\": 0.5\n"
           "}";
}

}  // namespace

int main()
{
    const std::filesystem::path runtime = find_litert_library();
    if (runtime.empty()) {
        std::printf("SKIP: LiteRT runtime not configured (set FOGRE_LITERT_LIBRARY)\n");
        return 77;
    }
    const std::filesystem::path tiny_model = std::filesystem::path(FOGRE_SOURCE_DIR) / "tests" /
                                             "models" / "tiny_tflite_classifier.tflite";
    FOGRE_CHECK(std::filesystem::exists(tiny_model));

    const ModelProfile profile =
        load_model_profile_from_json(classification_profile_json("*", "*"));
    TfliteModelAlgorithm algorithm(profile, runtime, tiny_model);
    FOGRE_CHECK(algorithm.on_init() == AlgorithmStatus::kOk);
    FOGRE_CHECK(algorithm.profile().id == "tiny_tflite_classifier");
    FOGRE_CHECK(algorithm.model().ready());
    FOGRE_CHECK(algorithm.frames_processed() == 0);

    const Frame blue = make_solid_frame(8, 8, 0, 0, 255);
    ObservationBundle blue_bundle;
    blue_bundle.session_generation = 1;
    blue_bundle.frame = blue;
    AlgorithmResult blue_result = algorithm.on_step(blue_bundle, 40'000'000);
    FOGRE_CHECK(blue_result.status == AlgorithmStatus::kOk);
    FOGRE_CHECK(blue_result.debug.source_frame_id == blue.frame_id());
    FOGRE_CHECK(blue_result.debug.session_generation == 1);
    FOGRE_CHECK(has_text_containing(blue_result.debug, "task=classification"));
    FOGRE_CHECK(has_text_containing(blue_result.debug, "label=blue"));
    FOGRE_CHECK(blue_result.debug.detections.size() == 1);
    if (blue_result.debug.detections.size() == 1) {
        FOGRE_CHECK(blue_result.debug.detections[0].label == "blue");
        FOGRE_CHECK(blue_result.debug.detections[0].confidence > 0.9);
        FOGRE_CHECK_NEAR(blue_result.debug.detections[0].width_px, 8.0, 1e-9);
        FOGRE_CHECK_NEAR(blue_result.debug.detections[0].height_px, 8.0, 1e-9);
    }

    const Frame red = make_solid_frame(8, 8, 255, 0, 0);
    ObservationBundle red_bundle;
    red_bundle.session_generation = 1;
    red_bundle.frame = red;
    const AlgorithmResult red_result = algorithm.on_step(red_bundle, 80'000'000);
    FOGRE_CHECK(red_result.status == AlgorithmStatus::kOk);
    FOGRE_CHECK(has_text_containing(red_result.debug, "label=red"));
    FOGRE_CHECK(algorithm.frames_processed() == 2);

    // Frame-bound debug output; no frame path; reset clears frame count.
    ObservationBundle empty_bundle;
    empty_bundle.session_generation = 1;
    const AlgorithmResult empty_result = algorithm.on_step(empty_bundle, 120'000'000);
    FOGRE_CHECK(empty_result.status == AlgorithmStatus::kOk);
    FOGRE_CHECK(has_text_containing(empty_result.debug, "no_frame"));
    algorithm.on_reset();
    FOGRE_CHECK(algorithm.frames_processed() == 0);
    algorithm.on_shutdown();

    // Letterbox path through the same tiny classifier with a non-square frame.
    {
        ModelProfile letterbox_profile = load_model_profile_from_json(
            R"json({
              "schema_version": 2,
              "id": "tiny_tflite_classifier_letterbox",
              "task": "classification",
              "input_name": "images",
              "output_name": "Identity",
              "input_shape": [1, 8, 8, 3],
              "layout": "nhwc",
              "color_order": "rgb",
              "resize": "bilinear",
              "normalize": {"scale": 0.00392156862745098, "mean": [0, 0, 0], "std": [1, 1, 1]},
              "labels": ["blue", "red"],
              "confidence_threshold": 0.5,
              "letterbox": {"enabled": true, "pad_value": 0}
            })json");
        TfliteModelAlgorithm letterbox_algorithm(letterbox_profile, runtime, tiny_model);
        const Frame wide_blue = make_solid_frame(16, 8, 0, 0, 255);
        ObservationBundle bundle;
        bundle.session_generation = 1;
        bundle.frame = wide_blue;
        const AlgorithmResult result = letterbox_algorithm.on_step(bundle, 0);
        FOGRE_CHECK(result.status == AlgorithmStatus::kOk);
        FOGRE_CHECK(has_text_containing(result.debug, "label=blue"));
    }

    // Invalid profile contracts produce explicit diagnostics.
    FOGRE_CHECK(throws_profile_error([&] {
        const ModelProfile wrong_shape = load_model_profile_from_json(
            R"json({
              "schema_version": 2,
              "id": "wrong_shape",
              "task": "classification",
              "input_name": "*",
              "output_name": "*",
              "input_shape": [1, 8, 8],
              "layout": "nhwc",
              "color_order": "rgb",
              "resize": "nearest",
              "normalize": {"scale": 1, "mean": [0, 0, 0], "std": [1, 1, 1]},
              "labels": ["blue", "red"],
              "confidence_threshold": 0.5
            })json");
        TfliteModelAlgorithm bad(wrong_shape, runtime, tiny_model);
    }));
    FOGRE_CHECK(throws_profile_error([&] {
        const ModelProfile detection_on_classifier = load_model_profile_from_json(
            R"json({
              "schema_version": 2,
              "id": "detection_on_classifier",
              "task": "detection",
              "input_name": "*",
              "output_name": "*",
              "input_shape": [1, 8, 8, 3],
              "layout": "nhwc",
              "color_order": "rgb",
              "resize": "nearest",
              "normalize": {"scale": 1, "mean": [0, 0, 0], "std": [1, 1, 1]},
              "labels": ["blue", "red"],
              "confidence_threshold": 0.5,
              "detection": {
                "format": "yolo_grid",
                "anchors": [[4, 4]],
                "objectness_threshold": 0.2,
                "nms_iou_threshold": 0.5,
                "max_detections": 2
              }
            })json");
        TfliteModelAlgorithm bad(detection_on_classifier, runtime, tiny_model);
    }));
    FOGRE_CHECK(throws_profile_error([&] {
        const ModelProfile wrong_name =
            load_model_profile_from_json(classification_profile_json("wrong_input_name", "*"));
        TfliteModelAlgorithm bad(wrong_name, runtime, tiny_model);
    }));

    // Optional local complex detection model: smoke-check real inference path.
    const std::filesystem::path complex_model = find_tflite_model();
    if (!complex_model.empty()) {
        ModelProfile detection_profile = fogrescue::core::load_model_profile_from_file(
            std::string(FOGRE_SOURCE_DIR) + "/config/models/yolo_grid_detection.example.json");
        TfliteModelAlgorithm detection_algorithm(detection_profile, runtime, complex_model);
        const Frame frame = make_solid_frame(32, 24, 120, 130, 140);
        ObservationBundle bundle;
        bundle.session_generation = 1;
        bundle.frame = frame;
        const AlgorithmResult result = detection_algorithm.on_step(bundle, 0);
        FOGRE_CHECK(result.status == AlgorithmStatus::kOk);
        FOGRE_CHECK(result.debug.source_frame_id == frame.frame_id());
        FOGRE_CHECK(has_text_containing(result.debug, "task=detection"));
        FOGRE_CHECK(!has_text_containing(result.debug, "model_error"));
        for (auto const& detection : result.debug.detections) {
            FOGRE_CHECK(std::isfinite(detection.confidence));
            FOGRE_CHECK(std::isfinite(detection.x_px));
            FOGRE_CHECK(std::isfinite(detection.y_px));
            FOGRE_CHECK(std::isfinite(detection.width_px));
            FOGRE_CHECK(std::isfinite(detection.height_px));
        }
    }

    return fogrescue::test::summary("test_tflite_model_algorithm");
}
