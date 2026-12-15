// W5 model profile parsing and image preprocessing parity tests.
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

#include "check.hpp"
#include "fogrescue/core/image_preprocess.hpp"
#include "fogrescue/core/model_profile.hpp"

using fogrescue::core::ColorOrder;
using fogrescue::core::Frame;
using fogrescue::core::load_model_profile_from_file;
using fogrescue::core::load_model_profile_from_json;
using fogrescue::core::ModelProfile;
using fogrescue::core::ModelProfileError;
using fogrescue::core::ObservationSource;
using fogrescue::core::PixelFormat;
using fogrescue::core::preprocess_frame;
using fogrescue::core::ResizeMode;
using fogrescue::core::TensorLayout;

namespace {

const char* kValidProfile = R"json({
  "schema_version": 1,
  "id": "tiny_color_classifier",
  "task": "classification",
  "input_name": "images",
  "output_name": "logits",
  "input_shape": [1, 3, 8, 8],
  "layout": "nchw",
  "color_order": "rgb",
  "resize": "bilinear",
  "normalize": { "scale": 0.00392156862745098, "mean": [0, 0, 0], "std": [1, 1, 1] },
  "labels": ["blue", "red"],
  "confidence_threshold": 0.5
})json";

bool throws_profile_error(std::string const& text)
{
    try {
        (void)load_model_profile_from_json(text);
        return false;
    } catch (ModelProfileError const&) {
        return true;
    } catch (...) {
        return false;
    }
}

Frame make_rgb_frame(int width, int height, std::vector<std::uint8_t> pixels,
                     PixelFormat format = PixelFormat::kRgb8)
{
    return Frame(1, 1, 1, 0, 0, ObservationSource::kVirtualCamera, width, height, format,
                 std::move(pixels));
}

ModelProfile profile_for_shape(std::vector<std::int64_t> shape, TensorLayout layout,
                               ColorOrder color_order, ResizeMode resize)
{
    ModelProfile profile;
    profile.schema_version = 1;
    profile.id = "preprocess_test";
    profile.task = fogrescue::core::ModelTask::kClassification;
    profile.input_name = "x";
    profile.output_name = "y";
    profile.input_shape = std::move(shape);
    profile.layout = layout;
    profile.color_order = color_order;
    profile.resize = resize;
    profile.normalize.scale = 1.0 / 255.0;
    profile.normalize.mean = {0.0, 0.0, 0.0};
    profile.normalize.stddev = {1.0, 1.0, 1.0};
    profile.labels = {"a", "b"};
    return profile;
}

}  // namespace

int main()
{
    // Default/malformed profile accessors must not index an empty shape vector.
    {
        ModelProfile default_profile;
        FOGRE_CHECK(default_profile.input_height() == 0);
        FOGRE_CHECK(default_profile.input_width() == 0);
        FOGRE_CHECK(default_profile.input_channels() == 0);
        ModelProfile short_shape;
        short_shape.input_shape = {1, 3, 8};
        FOGRE_CHECK(short_shape.input_height() == 0);
        // Dimensions that narrow out of int range must not truncate to bogus ints.
        ModelProfile oversized;
        oversized.input_shape = {1, 3, static_cast<std::int64_t>(1) << 32, 8};
        FOGRE_CHECK(oversized.input_height() == 0);
        FOGRE_CHECK(oversized.input_width() == 8);
        FOGRE_CHECK(oversized.input_channels() == 3);
    }

    // Valid profile parsing.
    ModelProfile profile = load_model_profile_from_json(kValidProfile);
    FOGRE_CHECK(profile.schema_version == 1);
    FOGRE_CHECK(profile.id == "tiny_color_classifier");
    FOGRE_CHECK(profile.task == fogrescue::core::ModelTask::kClassification);
    FOGRE_CHECK(profile.input_name == "images");
    FOGRE_CHECK(profile.output_name == "logits");
    FOGRE_CHECK(profile.input_shape.size() == 4 && profile.input_shape[0] == 1 &&
                profile.input_shape[1] == 3 && profile.input_shape[2] == 8 &&
                profile.input_shape[3] == 8);
    FOGRE_CHECK(profile.layout == TensorLayout::kNchw);
    FOGRE_CHECK(profile.color_order == ColorOrder::kRgb);
    FOGRE_CHECK(profile.resize == ResizeMode::kBilinear);
    FOGRE_CHECK(profile.labels.size() == 2 && profile.labels[0] == "blue" &&
                profile.labels[1] == "red");
    FOGRE_CHECK_NEAR(profile.confidence_threshold, 0.5, 1e-12);
    FOGRE_CHECK(profile.input_height() == 8);
    FOGRE_CHECK(profile.input_width() == 8);
    FOGRE_CHECK(profile.input_channels() == 3);

    // Invalid profiles are rejected explicitly.
    FOGRE_CHECK(throws_profile_error("{ not json"));
    FOGRE_CHECK(throws_profile_error(R"({"schema_version": 3, "id": "x", "task": "classification",
        "input_name": "i", "output_name": "o", "input_shape": [1,3,8,8], "layout": "nchw",
        "color_order": "rgb", "resize": "nearest",
        "normalize": {"scale": 1, "mean": [0,0,0], "std": [1,1,1]},
        "labels": ["a"], "confidence_threshold": 0.5})"));
    FOGRE_CHECK(throws_profile_error(R"({"schema_version": 4294967297, "id": "x",
        "task": "classification", "input_name": "i", "output_name": "o",
        "input_shape": [1,3,8,8], "layout": "nchw", "color_order": "rgb", "resize": "nearest",
        "normalize": {"scale": 1, "mean": [0,0,0], "std": [1,1,1]},
        "labels": ["a"], "confidence_threshold": 0.5})"));
    FOGRE_CHECK(throws_profile_error(R"({"schema_version": 1, "id": "x", "task": "detection",
        "input_name": "i", "output_name": "o", "input_shape": [1,3,8,8], "layout": "nchw",
        "color_order": "rgb", "resize": "nearest",
        "normalize": {"scale": 1, "mean": [0,0,0], "std": [1,1,1]},
        "labels": ["a"], "confidence_threshold": 0.5})"));
    FOGRE_CHECK(throws_profile_error(R"({"schema_version": 1, "id": "x", "task": "classification",
        "input_name": "i", "output_name": "o", "input_shape": [2,3,8,8], "layout": "nchw",
        "color_order": "rgb", "resize": "nearest",
        "normalize": {"scale": 1, "mean": [0,0,0], "std": [1,1,1]},
        "labels": ["a"], "confidence_threshold": 0.5})"));
    FOGRE_CHECK(throws_profile_error(R"({"schema_version": 1, "id": "x", "task": "classification",
        "input_name": "i", "output_name": "o", "input_shape": [1,3,8,8], "layout": "nhwc",
        "color_order": "rgb", "resize": "nearest",
        "normalize": {"scale": 1, "mean": [0,0,0], "std": [1,1,1]},
        "labels": ["a"], "confidence_threshold": 0.5})"));
    FOGRE_CHECK(throws_profile_error(R"({"schema_version": 1, "id": "x", "task": "classification",
        "input_name": "i", "output_name": "o", "input_shape": [1,3,8,8], "layout": "nchw",
        "color_order": "rgb", "resize": "nearest",
        "normalize": {"scale": 0, "mean": [0,0,0], "std": [1,1,1]},
        "labels": ["a"], "confidence_threshold": 0.5})"));
    FOGRE_CHECK(throws_profile_error(R"({"schema_version": 1, "id": "x", "task": "classification",
        "input_name": "i", "output_name": "o", "input_shape": [1,3,8,8], "layout": "nchw",
        "color_order": "rgb", "resize": "nearest",
        "normalize": {"scale": 1, "mean": [0,0,0], "std": [1,1,1]},
        "labels": [], "confidence_threshold": 0.5})"));
    FOGRE_CHECK(throws_profile_error(R"({"schema_version": 1, "id": "x", "task": "classification",
        "input_name": "i", "output_name": "o", "input_shape": [1,3,8,8], "layout": "nchw",
        "color_order": "rgb", "resize": "nearest",
        "normalize": {"scale": 1, "mean": [0,0,0], "std": [1,1,1]},
        "labels": ["a"], "confidence_threshold": 1.5})"));
    FOGRE_CHECK(throws_profile_error(R"({"schema_version": 1, "id": "x", "task": "classification",
        "input_name": "i", "output_name": "o", "input_shape": [1,3,8,8], "layout": "nchw",
        "color_order": "rgb", "resize": "nearest",
        "normalize": {"scale": 1, "mean": [0,0,0], "std": [1,1,1]},
        "labels": ["a"], "confidence_threshold": 0.5, "extra": 1})"));

    // Preprocessing: 2x2 RGB frame, NCHW RGB, no resizing.
    // Row 0: red (255,0,0), green (0,255,0); Row 1: blue (0,0,255), white (255,255,255).
    const std::vector<std::uint8_t> pixels{
        255, 0, 0,   0,   255, 0,   // row 0
        0,   0, 255, 255, 255, 255  // row 1
    };
    Frame frame = make_rgb_frame(2, 2, pixels);

    // NCHW RGB tensor.
    {
        ModelProfile p = profile_for_shape({1, 3, 2, 2}, TensorLayout::kNchw, ColorOrder::kRgb,
                                           ResizeMode::kNearest);
        auto tensor = preprocess_frame(frame, p);
        FOGRE_CHECK(tensor.size() == 12);
        if (tensor.size() == 12) {
            // R channel: [red, green, blue, white] -> [1,0,0,1]
            FOGRE_CHECK_NEAR(tensor[0], 1.0, 1e-6);
            FOGRE_CHECK_NEAR(tensor[1], 0.0, 1e-6);
            FOGRE_CHECK_NEAR(tensor[2], 0.0, 1e-6);
            FOGRE_CHECK_NEAR(tensor[3], 1.0, 1e-6);
            // G channel: [0,1,0,1]
            FOGRE_CHECK_NEAR(tensor[4], 0.0, 1e-6);
            FOGRE_CHECK_NEAR(tensor[5], 1.0, 1e-6);
            FOGRE_CHECK_NEAR(tensor[7], 1.0, 1e-6);
            // B channel: [0,0,1,1]
            FOGRE_CHECK_NEAR(tensor[8], 0.0, 1e-6);
            FOGRE_CHECK_NEAR(tensor[10], 1.0, 1e-6);
            FOGRE_CHECK_NEAR(tensor[11], 1.0, 1e-6);
        }
    }

    // NCHW BGR order swaps R/B channels when source is RGB.
    {
        ModelProfile p = profile_for_shape({1, 3, 2, 2}, TensorLayout::kNchw, ColorOrder::kBgr,
                                           ResizeMode::kNearest);
        auto tensor = preprocess_frame(frame, p);
        FOGRE_CHECK(tensor.size() == 12);
        if (tensor.size() == 12) {
            FOGRE_CHECK_NEAR(tensor[0], 0.0, 1e-6);   // first B value = red's B
            FOGRE_CHECK_NEAR(tensor[2], 1.0, 1e-6);   // blue pixel's B
            FOGRE_CHECK_NEAR(tensor[8], 1.0, 1e-6);   // first R value = red's R
            FOGRE_CHECK_NEAR(tensor[10], 0.0, 1e-6);  // blue pixel's R
        }
    }

    // NHWC RGB interleaves channels per pixel.
    {
        ModelProfile p = profile_for_shape({1, 2, 2, 3}, TensorLayout::kNhwc, ColorOrder::kRgb,
                                           ResizeMode::kNearest);
        auto tensor = preprocess_frame(frame, p);
        FOGRE_CHECK(tensor.size() == 12);
        if (tensor.size() == 12) {
            FOGRE_CHECK_NEAR(tensor[0], 1.0, 1e-6);
            FOGRE_CHECK_NEAR(tensor[1], 0.0, 1e-6);
            FOGRE_CHECK_NEAR(tensor[2], 0.0, 1e-6);
            FOGRE_CHECK_NEAR(tensor[3], 0.0, 1e-6);
            FOGRE_CHECK_NEAR(tensor[4], 1.0, 1e-6);
            FOGRE_CHECK_NEAR(tensor[5], 0.0, 1e-6);
            FOGRE_CHECK_NEAR(tensor[11], 1.0, 1e-6);
        }
    }

    // Normalization: (raw*scale - mean)/std.
    {
        ModelProfile p = profile_for_shape({1, 3, 2, 2}, TensorLayout::kNchw, ColorOrder::kRgb,
                                           ResizeMode::kNearest);
        p.normalize.scale = 1.0 / 255.0;
        p.normalize.mean = {0.5, 0.0, 0.0};
        p.normalize.stddev = {0.5, 1.0, 1.0};
        auto tensor = preprocess_frame(frame, p);
        FOGRE_CHECK(tensor.size() == 12);
        if (tensor.size() == 12) {
            FOGRE_CHECK_NEAR(tensor[0], 1.0, 1e-6);   // red R=1 -> (1-0.5)/0.5=1
            FOGRE_CHECK_NEAR(tensor[1], -1.0, 1e-6);  // green R=0 -> -1
        }
    }

    // Nearest resize 2x2 -> 4x4 replicates pixels into 2x2 blocks.
    {
        ModelProfile p = profile_for_shape({1, 3, 4, 4}, TensorLayout::kNchw, ColorOrder::kRgb,
                                           ResizeMode::kNearest);
        auto tensor = preprocess_frame(frame, p);
        FOGRE_CHECK(tensor.size() == 48);
        if (tensor.size() == 48) {
            // R channel plane starts at 0, 16 values; pixel (0,0)->(0..1,0..1)=1.
            FOGRE_CHECK_NEAR(tensor[0], 1.0, 1e-6);
            FOGRE_CHECK_NEAR(tensor[1], 1.0, 1e-6);
            FOGRE_CHECK_NEAR(tensor[4], 1.0, 1e-6);
            FOGRE_CHECK_NEAR(tensor[5], 1.0, 1e-6);
            FOGRE_CHECK_NEAR(tensor[2], 0.0, 1e-6);        // (0,2) is source (0,1) green
            FOGRE_CHECK_NEAR(tensor[16 + 16], 0.0, 1e-6);  // B channel top-left red=0
        }
    }

    // Bilinear resize 2x2 -> 1x1 averages all four pixels (sx=sy=0.5).
    {
        ModelProfile p = profile_for_shape({1, 3, 1, 1}, TensorLayout::kNchw, ColorOrder::kRgb,
                                           ResizeMode::kBilinear);
        auto tensor = preprocess_frame(frame, p);
        FOGRE_CHECK(tensor.size() == 3);
        if (tensor.size() == 3) {
            FOGRE_CHECK_NEAR(tensor[0], 0.5, 1e-6);  // R avg of [1,0,0,1]
            FOGRE_CHECK_NEAR(tensor[1], 0.5, 1e-6);  // G avg of [0,1,0,1]
            FOGRE_CHECK_NEAR(tensor[2], 0.5, 1e-6);  // B avg of [0,0,1,1]
        }
    }

    // Gray8 frame replicates luminance across RGB channels.
    {
        Frame gray = make_rgb_frame(1, 1, std::vector<std::uint8_t>{128}, PixelFormat::kGray8);
        ModelProfile p = profile_for_shape({1, 3, 1, 1}, TensorLayout::kNchw, ColorOrder::kRgb,
                                           ResizeMode::kNearest);
        auto tensor = preprocess_frame(gray, p);
        FOGRE_CHECK(tensor.size() == 3);
        if (tensor.size() == 3) {
            FOGRE_CHECK_NEAR(tensor[0], 128.0 / 255.0, 1e-6);
            FOGRE_CHECK_NEAR(tensor[1], 128.0 / 255.0, 1e-6);
            FOGRE_CHECK_NEAR(tensor[2], 128.0 / 255.0, 1e-6);
        }
    }

    // Shipped example profile file loads and matches the expected model contract.
    {
        const std::string path =
            std::string(FOGRE_SOURCE_DIR) + "/config/models/tiny_color_classifier.json";
        ModelProfile file_profile = load_model_profile_from_file(path);
        FOGRE_CHECK(file_profile.id == "tiny_color_classifier");
        FOGRE_CHECK(file_profile.labels.size() == 2);
        FOGRE_CHECK(file_profile.input_height() == 8 && file_profile.input_width() == 8);
        bool missing_file = false;
        try {
            (void)load_model_profile_from_file("nonexistent_model_profile.json");
        } catch (ModelProfileError const&) {
            missing_file = true;
        }
        FOGRE_CHECK(missing_file);
    }

    // Schema v2 detection example profile.
    {
        const std::string path =
            std::string(FOGRE_SOURCE_DIR) + "/config/models/yolo_grid_detection.example.json";
        const ModelProfile detection_profile = load_model_profile_from_file(path);
        FOGRE_CHECK(detection_profile.schema_version == 2);
        FOGRE_CHECK(detection_profile.task == fogrescue::core::ModelTask::kDetection);
        FOGRE_CHECK(detection_profile.labels.size() == 5);
        FOGRE_CHECK(detection_profile.detection.format == "yolo_grid");
        FOGRE_CHECK(detection_profile.detection.anchors.size() == 3);
        FOGRE_CHECK_NEAR(detection_profile.detection.anchors[2].width, 25.0, 1e-12);
        FOGRE_CHECK_NEAR(detection_profile.detection.anchors[2].height, 26.0, 1e-12);
        FOGRE_CHECK_NEAR(detection_profile.detection.objectness_threshold, 0.25, 1e-12);
        FOGRE_CHECK_NEAR(detection_profile.detection.nms_iou_threshold, 0.55, 1e-12);
        FOGRE_CHECK(detection_profile.detection.max_detections == 10);
        FOGRE_CHECK_NEAR(detection_profile.detection.min_box_size_px, 2.0, 1e-12);
        FOGRE_CHECK(detection_profile.detection.filter_invalid_boxes);
        FOGRE_CHECK(detection_profile.letterbox.enabled);
        FOGRE_CHECK(detection_profile.letterbox.pad_value == 114);
        FOGRE_CHECK(detection_profile.input_height() == 160 &&
                    detection_profile.input_width() == 160);
    }

    // Shipped TFLite tiny classifier fixture profile loads with wildcard tensor names.
    {
        const std::string path =
            std::string(FOGRE_SOURCE_DIR) + "/config/models/tiny_tflite_classifier.json";
        const ModelProfile tflite_profile = load_model_profile_from_file(path);
        FOGRE_CHECK(tflite_profile.id == "tiny_tflite_classifier");
        FOGRE_CHECK(tflite_profile.schema_version == 2);
        FOGRE_CHECK(tflite_profile.task == fogrescue::core::ModelTask::kClassification);
        FOGRE_CHECK(tflite_profile.input_name == "*");
        FOGRE_CHECK(tflite_profile.output_name == "*");
        FOGRE_CHECK(tflite_profile.labels.size() == 2);
        FOGRE_CHECK(tflite_profile.input_height() == 8 && tflite_profile.input_width() == 8);
        FOGRE_CHECK(tflite_profile.layout == fogrescue::core::TensorLayout::kNhwc);
    }

    // Schema v2 classification with letterbox; strict validation failures.
    auto rejects_profile = [](std::string_view text) -> bool {
        try {
            (void)load_model_profile_from_json(text);
            return false;
        } catch (ModelProfileError const&) {
            return true;
        }
    };
    const std::string valid_detection = R"json({
      "schema_version": 2,
      "id": "det",
      "task": "detection",
      "input_name": "in",
      "output_name": "out",
      "input_shape": [1, 32, 32, 3],
      "layout": "nhwc",
      "color_order": "rgb",
      "resize": "nearest",
      "normalize": {"scale": 1, "mean": [0,0,0], "std": [1,1,1]},
      "labels": ["a", "b"],
      "confidence_threshold": 0.3,
      "letterbox": {"enabled": true, "pad_value": 114},
      "detection": {
        "format": "yolo_grid",
        "anchors": [[4, 5], [8, 9]],
        "objectness_threshold": 0.2,
        "nms_iou_threshold": 0.5,
        "max_detections": 4
      }
    })json";
    {
        const ModelProfile parsed = load_model_profile_from_json(valid_detection);
        FOGRE_CHECK(parsed.schema_version == 2);
        FOGRE_CHECK(parsed.task == fogrescue::core::ModelTask::kDetection);
        FOGRE_CHECK(parsed.detection.anchors.size() == 2);
        FOGRE_CHECK(!parsed.detection.filter_invalid_boxes);
        FOGRE_CHECK_NEAR(parsed.detection.min_box_size_px, 0.0, 1e-12);
    }
    const std::string v2_classification = R"json({
      "schema_version": 2,
      "id": "cls",
      "task": "classification",
      "input_name": "images",
      "output_name": "logits",
      "input_shape": [1, 3, 8, 8],
      "layout": "nchw",
      "color_order": "rgb",
      "resize": "bilinear",
      "normalize": {"scale": 0.00392156862745098, "mean": [0,0,0], "std": [1,1,1]},
      "labels": ["x", "y"],
      "confidence_threshold": 0.5,
      "letterbox": {"enabled": false, "pad_value": 0}
    })json";
    FOGRE_CHECK(load_model_profile_from_json(v2_classification).schema_version == 2);

    // v1 rejects new fields/tasks; v2 detection strictness.
    FOGRE_CHECK(rejects_profile(
        R"json({"schema_version":1,"id":"c","task":"classification","input_name":"i","output_name":"o","input_shape":[1,3,8,8],"layout":"nchw","color_order":"rgb","resize":"nearest","normalize":{"scale":1,"mean":[0,0,0],"std":[1,1,1]},"labels":["a"],"confidence_threshold":0.5,"letterbox":{"enabled":true,"pad_value":0}})json"));
    FOGRE_CHECK(rejects_profile(
        R"json({"schema_version":1,"id":"d","task":"detection","input_name":"i","output_name":"o","input_shape":[1,32,32,3],"layout":"nhwc","color_order":"rgb","resize":"nearest","normalize":{"scale":1,"mean":[0,0,0],"std":[1,1,1]},"labels":["a"],"confidence_threshold":0.5,"detection":{"format":"yolo_grid","anchors":[[1,1]],"objectness_threshold":0.2,"nms_iou_threshold":0.5,"max_detections":1}})json"));
    FOGRE_CHECK(rejects_profile(
        R"json({"schema_version":2,"id":"d","task":"detection","input_name":"i","output_name":"o","input_shape":[1,32,32,3],"layout":"nhwc","color_order":"rgb","resize":"nearest","normalize":{"scale":1,"mean":[0,0,0],"std":[1,1,1]},"labels":["a"],"confidence_threshold":0.5})json"));
    FOGRE_CHECK(rejects_profile(
        R"json({"schema_version":2,"id":"d","task":"classification","input_name":"i","output_name":"o","input_shape":[1,3,8,8],"layout":"nchw","color_order":"rgb","resize":"nearest","normalize":{"scale":1,"mean":[0,0,0],"std":[1,1,1]},"labels":["a"],"confidence_threshold":0.5,"detection":{"format":"yolo_grid","anchors":[[1,1]],"objectness_threshold":0.2,"nms_iou_threshold":0.5,"max_detections":1}})json"));

    auto replace_first = [](std::string text, std::string const& from,
                            std::string const& to) -> std::string {
        const auto position = text.find(from);
        if (position != std::string::npos) {
            text.replace(position, from.size(), to);
        }
        return text;
    };
    FOGRE_CHECK(rejects_profile(replace_first(valid_detection, "\"yolo_grid\"", "\"other\"")));
    FOGRE_CHECK(rejects_profile(
        replace_first(valid_detection, "\"max_detections\": 4", "\"max_detections\": 0")));
    FOGRE_CHECK(rejects_profile(replace_first(valid_detection, "\"objectness_threshold\": 0.2",
                                              "\"objectness_threshold\": 1.5")));
    FOGRE_CHECK(rejects_profile(
        replace_first(valid_detection, "\"pad_value\": 114", "\"pad_value\": 300")));
    FOGRE_CHECK(rejects_profile(
        replace_first(valid_detection, "\"anchors\": [[4, 5], [8, 9]]", "\"anchors\": []")));

    return fogrescue::test::summary("test_model_profile");
}
