#include "fogrescue/core/model_profile.hpp"

#include <cmath>
#include <cstdint>
#include <fstream>
#include <initializer_list>
#include <limits>
#include <nlohmann/json.hpp>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace fogrescue::core {
namespace {

using Json = nlohmann::json;

auto error_at(std::string const& path, std::string const& message) -> ModelProfileError
{
    return ModelProfileError(path + ": " + message);
}

auto require_object(Json const& value, std::string const& path) -> Json const&
{
    if (!value.is_object()) {
        throw error_at(path, "expected object");
    }
    return value;
}

void require_allowed_keys(Json const& object, std::initializer_list<char const*> allowed,
                          std::string const& path)
{
    require_object(object, path);
    for (auto const& item : object.items()) {
        bool ok = false;
        for (char const* key : allowed) {
            if (item.key() == key) {
                ok = true;
                break;
            }
        }
        if (!ok) {
            throw error_at(path, "unknown field '" + item.key() + "'");
        }
    }
}

auto require_field(Json const& object, char const* key, std::string const& path) -> Json const&
{
    require_object(object, path);
    auto const it = object.find(key);
    if (it == object.end()) {
        throw error_at(path, std::string("missing field '") + key + "'");
    }
    return *it;
}

auto require_string(Json const& object, char const* key, std::string const& path) -> std::string
{
    auto const& value = require_field(object, key, path);
    if (!value.is_string()) {
        throw error_at(path + "." + key, "expected string");
    }
    auto text = value.get<std::string>();
    if (text.empty()) {
        throw error_at(path + "." + key, "must not be empty");
    }
    return text;
}

auto require_number(Json const& value, std::string const& path) -> double
{
    if (!value.is_number()) {
        throw error_at(path, "expected number");
    }
    const double number = value.get<double>();
    if (!std::isfinite(number)) {
        throw error_at(path, "must be finite");
    }
    return number;
}

auto require_positive_number(Json const& value, std::string const& path) -> double
{
    const double number = require_number(value, path);
    if (!(number > 0.0)) {
        throw error_at(path, "must be positive");
    }
    return number;
}

auto require_three_numbers(Json const& value, std::string const& path) -> std::vector<double>
{
    if (!value.is_array() || value.size() != 3) {
        throw error_at(path, "expected array of 3 numbers");
    }
    std::vector<double> result;
    result.reserve(3);
    for (std::size_t i = 0; i < 3; ++i) {
        result.push_back(require_number(value[i], path + "[" + std::to_string(i) + "]"));
    }
    return result;
}

auto parse_shape(Json const& object, std::string const& path) -> std::vector<std::int64_t>
{
    auto const& value = require_field(object, "input_shape", path);
    const std::string field_path = path + ".input_shape";
    if (!value.is_array() || value.size() != 4) {
        throw error_at(field_path, "expected array of 4 integers");
    }
    std::vector<std::int64_t> shape;
    shape.reserve(4);
    for (std::size_t i = 0; i < 4; ++i) {
        auto const& dim = value[i];
        if (!dim.is_number_integer()) {
            throw error_at(field_path + "[" + std::to_string(i) + "]", "expected integer");
        }
        if (dim.is_number_unsigned()) {
            const auto unsigned_value = dim.get<std::uint64_t>();
            if (unsigned_value >
                static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())) {
                throw error_at(field_path + "[" + std::to_string(i) + "]", "out of range");
            }
            shape.push_back(static_cast<std::int64_t>(unsigned_value));
        } else {
            shape.push_back(dim.get<std::int64_t>());
        }
        if (shape.back() <= 0) {
            throw error_at(field_path + "[" + std::to_string(i) + "]", "must be positive");
        }
    }
    return shape;
}

}  // namespace

auto ModelProfile::input_height() const noexcept -> int
{
    if (input_shape.size() != 4) {
        return 0;
    }
    return layout == TensorLayout::kNchw ? static_cast<int>(input_shape[2])
                                         : static_cast<int>(input_shape[1]);
}

auto ModelProfile::input_width() const noexcept -> int
{
    if (input_shape.size() != 4) {
        return 0;
    }
    return layout == TensorLayout::kNchw ? static_cast<int>(input_shape[3])
                                         : static_cast<int>(input_shape[2]);
}

auto ModelProfile::input_channels() const noexcept -> int
{
    if (input_shape.size() != 4) {
        return 0;
    }
    return layout == TensorLayout::kNchw ? static_cast<int>(input_shape[1])
                                         : static_cast<int>(input_shape[3]);
}

auto load_model_profile_from_json(std::string_view json_text) -> ModelProfile
{
    Json root;
    try {
        root = Json::parse(json_text.begin(), json_text.end());
    } catch (Json::exception const& error) {
        throw ModelProfileError(std::string("model profile JSON parse error: ") + error.what());
    }

    const std::string root_path = "$";
    auto const& schema_version = require_field(root, "schema_version", root_path);
    if (!schema_version.is_number_integer()) {
        throw error_at("$.schema_version", "expected integer");
    }
    std::uint64_t version = 0U;
    if (schema_version.is_number_unsigned()) {
        version = schema_version.get<std::uint64_t>();
    } else {
        const auto signed_version = schema_version.get<std::int64_t>();
        if (signed_version < 0) {
            throw error_at("$.schema_version", "unsupported schema_version (expected 1 or 2)");
        }
        version = static_cast<std::uint64_t>(signed_version);
    }
    if (version != 1U && version != 2U) {
        throw error_at("$.schema_version", "unsupported schema_version (expected 1 or 2)");
    }
    const bool is_v2 = version == 2U;
    if (is_v2) {
        require_allowed_keys(root,
                             {"schema_version", "id", "task", "input_name", "output_name",
                              "input_shape", "layout", "color_order", "resize", "normalize",
                              "labels", "confidence_threshold", "letterbox", "detection"},
                             root_path);
    } else {
        require_allowed_keys(
            root,
            {"schema_version", "id", "task", "input_name", "output_name", "input_shape", "layout",
             "color_order", "resize", "normalize", "labels", "confidence_threshold"},
            root_path);
    }

    ModelProfile profile;
    profile.schema_version = static_cast<int>(version);
    profile.id = require_string(root, "id", root_path);
    const std::string task = require_string(root, "task", root_path);
    if (task == "classification") {
        profile.task = ModelTask::kClassification;
    } else if (task == "detection") {
        if (!is_v2) {
            throw error_at("$.task", "detection task requires schema_version 2");
        }
        profile.task = ModelTask::kDetection;
    } else {
        throw error_at("$.task", "unsupported task '" + task + "'");
    }
    profile.input_name = require_string(root, "input_name", root_path);
    profile.output_name = require_string(root, "output_name", root_path);
    profile.input_shape = parse_shape(root, root_path);

    const std::string layout = require_string(root, "layout", root_path);
    if (layout == "nchw") {
        profile.layout = TensorLayout::kNchw;
    } else if (layout == "nhwc") {
        profile.layout = TensorLayout::kNhwc;
    } else {
        throw error_at("$.layout", "unsupported layout '" + layout + "'");
    }

    if (profile.layout == TensorLayout::kNchw) {
        if (profile.input_shape[0] != 1 || profile.input_shape[1] != 3) {
            throw error_at("$.input_shape", "NCHW profile requires shape [1, 3, H, W]");
        }
    } else {
        if (profile.input_shape[0] != 1 || profile.input_shape[3] != 3) {
            throw error_at("$.input_shape", "NHWC profile requires shape [1, H, W, 3]");
        }
    }

    const std::string color_order = require_string(root, "color_order", root_path);
    if (color_order == "rgb") {
        profile.color_order = ColorOrder::kRgb;
    } else if (color_order == "bgr") {
        profile.color_order = ColorOrder::kBgr;
    } else {
        throw error_at("$.color_order", "unsupported color_order '" + color_order + "'");
    }

    const std::string resize = require_string(root, "resize", root_path);
    if (resize == "nearest") {
        profile.resize = ResizeMode::kNearest;
    } else if (resize == "bilinear") {
        profile.resize = ResizeMode::kBilinear;
    } else {
        throw error_at("$.resize", "unsupported resize mode '" + resize + "'");
    }

    auto const& normalize = require_field(root, "normalize", root_path);
    require_allowed_keys(normalize, {"scale", "mean", "std"}, "$.normalize");
    profile.normalize.scale = require_positive_number(
        require_field(normalize, "scale", "$.normalize"), "$.normalize.scale");
    profile.normalize.mean =
        require_three_numbers(require_field(normalize, "mean", "$.normalize"), "$.normalize.mean");
    profile.normalize.stddev =
        require_three_numbers(require_field(normalize, "std", "$.normalize"), "$.normalize.std");
    for (std::size_t i = 0; i < 3; ++i) {
        if (!(profile.normalize.stddev[i] > 0.0)) {
            throw error_at("$.normalize.std[" + std::to_string(i) + "]", "must be positive");
        }
    }

    auto const& labels = require_field(root, "labels", root_path);
    if (!labels.is_array() || labels.empty()) {
        throw error_at("$.labels", "expected non-empty array of strings");
    }
    for (std::size_t i = 0; i < labels.size(); ++i) {
        if (!labels[i].is_string() || labels[i].get<std::string>().empty()) {
            throw error_at("$.labels[" + std::to_string(i) + "]", "expected non-empty string");
        }
        profile.labels.push_back(labels[i].get<std::string>());
    }

    profile.confidence_threshold = require_number(
        require_field(root, "confidence_threshold", root_path), "$.confidence_threshold");
    if (profile.confidence_threshold < 0.0 || profile.confidence_threshold > 1.0) {
        throw error_at("$.confidence_threshold", "must be in [0, 1]");
    }

    if (is_v2) {
        auto const letterbox_it = root.find("letterbox");
        if (letterbox_it != root.end()) {
            const std::string letterbox_path = "$.letterbox";
            require_allowed_keys(*letterbox_it, {"enabled", "pad_value"}, letterbox_path);
            const Json& enabled_value = require_field(*letterbox_it, "enabled", letterbox_path);
            if (!enabled_value.is_boolean()) {
                throw error_at(letterbox_path + ".enabled", "expected boolean");
            }
            profile.letterbox.enabled = enabled_value.get<bool>();
            const Json& pad_value = require_field(*letterbox_it, "pad_value", letterbox_path);
            if (!pad_value.is_number_integer()) {
                throw error_at(letterbox_path + ".pad_value", "expected integer");
            }
            const auto parsed_pad = pad_value.is_number_unsigned()
                                        ? static_cast<std::int64_t>(pad_value.get<std::uint64_t>())
                                        : pad_value.get<std::int64_t>();
            if (pad_value.is_number_unsigned() && pad_value.get<std::uint64_t>() > 255U) {
                throw error_at(letterbox_path + ".pad_value", "must be in [0, 255]");
            }
            if (parsed_pad < 0 || parsed_pad > 255) {
                throw error_at(letterbox_path + ".pad_value", "must be in [0, 255]");
            }
            profile.letterbox.pad_value = static_cast<std::uint8_t>(parsed_pad);
        }
    }

    const auto detection_it = root.find("detection");
    if (profile.task == ModelTask::kDetection) {
        if (detection_it == root.end()) {
            throw error_at("$.detection", "missing field 'detection' for detection task");
        }
        const std::string detection_path = "$.detection";
        require_allowed_keys(*detection_it,
                             {"format", "anchors", "objectness_threshold", "nms_iou_threshold",
                              "max_detections", "min_box_size_px", "filter_invalid_boxes"},
                             detection_path);
        const Json& format_value = require_field(*detection_it, "format", detection_path);
        if (!format_value.is_string() || format_value.get<std::string>().empty()) {
            throw error_at(detection_path + ".format", "expected non-empty string");
        }
        profile.detection.format = format_value.get<std::string>();
        if (profile.detection.format != "yolo_grid") {
            throw error_at(detection_path + ".format", "unsupported detection format '" +
                                                           profile.detection.format +
                                                           "' (expected 'yolo_grid')");
        }

        const Json& anchors_value = require_field(*detection_it, "anchors", detection_path);
        if (!anchors_value.is_array() || anchors_value.empty() || anchors_value.size() > 64U) {
            throw error_at(detection_path + ".anchors",
                           "expected non-empty array of up to 64 anchor boxes");
        }
        for (std::size_t i = 0; i < anchors_value.size(); ++i) {
            const std::string anchor_path = detection_path + ".anchors[" + std::to_string(i) + "]";
            const Json& anchor = anchors_value[i];
            if (!anchor.is_array() || anchor.size() != 2U) {
                throw error_at(anchor_path, "expected array of 2 positive numbers");
            }
            AnchorBox box;
            box.width = require_positive_number(anchor[0], anchor_path + "[0]");
            box.height = require_positive_number(anchor[1], anchor_path + "[1]");
            profile.detection.anchors.push_back(box);
        }

        const std::string objectness_path = detection_path + ".objectness_threshold";
        profile.detection.objectness_threshold = require_number(
            require_field(*detection_it, "objectness_threshold", detection_path), objectness_path);
        if (profile.detection.objectness_threshold < 0.0 ||
            profile.detection.objectness_threshold > 1.0) {
            throw error_at(objectness_path, "must be in [0, 1]");
        }
        const std::string iou_path = detection_path + ".nms_iou_threshold";
        profile.detection.nms_iou_threshold = require_number(
            require_field(*detection_it, "nms_iou_threshold", detection_path), iou_path);
        if (profile.detection.nms_iou_threshold < 0.0 ||
            profile.detection.nms_iou_threshold > 1.0) {
            throw error_at(iou_path, "must be in [0, 1]");
        }

        const Json& max_det_value = require_field(*detection_it, "max_detections", detection_path);
        if (!max_det_value.is_number_integer()) {
            throw error_at(detection_path + ".max_detections", "expected integer");
        }
        std::int64_t max_detections = 0;
        if (max_det_value.is_number_unsigned()) {
            if (max_det_value.get<std::uint64_t>() > 1024U) {
                throw error_at(detection_path + ".max_detections", "must be in [1, 1024]");
            }
            max_detections = static_cast<std::int64_t>(max_det_value.get<std::uint64_t>());
        } else {
            max_detections = max_det_value.get<std::int64_t>();
        }
        if (max_detections < 1 || max_detections > 1024) {
            throw error_at(detection_path + ".max_detections", "must be in [1, 1024]");
        }
        profile.detection.max_detections = static_cast<int>(max_detections);

        auto const min_box_it = detection_it->find("min_box_size_px");
        if (min_box_it != detection_it->end()) {
            const double value = require_number(*min_box_it, detection_path + ".min_box_size_px");
            if (value < 0.0) {
                throw error_at(detection_path + ".min_box_size_px", "must be non-negative");
            }
            profile.detection.min_box_size_px = value;
        }
        auto const filter_it = detection_it->find("filter_invalid_boxes");
        if (filter_it != detection_it->end()) {
            if (!filter_it->is_boolean()) {
                throw error_at(detection_path + ".filter_invalid_boxes", "expected boolean");
            }
            profile.detection.filter_invalid_boxes = filter_it->get<bool>();
        }
    } else if (detection_it != root.end()) {
        throw error_at("$.detection", "only allowed for detection task");
    }
    return profile;
}

auto load_model_profile_from_file(std::string const& path) -> ModelProfile
{
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        throw ModelProfileError("failed to open model profile file: " + path);
    }
    std::ostringstream buffer;
    buffer << input.rdbuf();
    if (input.bad()) {
        throw ModelProfileError("failed to read model profile file: " + path);
    }
    try {
        return load_model_profile_from_json(buffer.str());
    } catch (ModelProfileError const& error) {
        throw ModelProfileError(path + ": " + error.what());
    }
}

}  // namespace fogrescue::core
