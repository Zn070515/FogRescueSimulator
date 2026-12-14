#include "fogrescue/algorithms/tflite_model_algorithm.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "fogrescue/core/detection.hpp"
#include "fogrescue/core/image_preprocess.hpp"

namespace fogrescue::algorithms {
namespace {

using core::AlgorithmResult;
using core::AlgorithmStatus;
using core::DebugDetection;
using core::Frame;
using core::LetterboxTransform;
using core::ModelProfileError;
using core::ModelTask;
using core::ObservationBundle;
using core::TensorDataType;
using core::TensorQuantizationKind;
using core::TfliteModelError;
using core::TimeNs;

auto is_supported_dtype(TensorDataType dtype) noexcept -> bool
{
    return dtype == TensorDataType::kFloat32 || dtype == TensorDataType::kInt8 ||
           dtype == TensorDataType::kUInt8;
}

auto validate_profile_name(std::string const& profile_name, std::string const& model_name,
                           char const* role) -> void
{
    if (profile_name == "*" || model_name.empty()) {
        return;
    }
    if (profile_name != model_name) {
        throw ModelProfileError(std::string("profile ") + role + "_name '" + profile_name +
                                "' does not match model tensor name '" + model_name + "'");
    }
}

auto validate_quantization(core::LiteRtTensorInfo const& info, char const* role) -> void
{
    if (info.dtype == TensorDataType::kFloat32) {
        return;
    }
    if (info.quantization.kind != TensorQuantizationKind::kPerTensor ||
        !(info.quantization.scale > 0.0) || !std::isfinite(info.quantization.scale)) {
        throw ModelProfileError(std::string(role) +
                                " requires per-tensor quantization for int8/uint8 tensors");
    }
}

auto shape_to_string(std::vector<std::int64_t> const& shape) -> std::string
{
    std::string out = "[";
    for (std::size_t i = 0; i < shape.size(); ++i) {
        if (i != 0U) {
            out += ", ";
        }
        out += std::to_string(shape[i]);
    }
    out += "]";
    return out;
}

auto input_shape_elements(std::vector<std::int64_t> const& shape) -> std::size_t
{
    std::size_t count = 1U;
    for (std::int64_t dim : shape) {
        if (dim <= 0) {
            return 0U;
        }
        const auto value = static_cast<std::uint64_t>(dim);
        if (value > std::numeric_limits<std::size_t>::max() / count) {
            return 0U;
        }
        count *= static_cast<std::size_t>(value);
    }
    return count;
}

auto softmax(std::vector<float> const& logits) -> std::vector<double>
{
    if (logits.empty()) {
        throw std::invalid_argument("softmax logits must not be empty");
    }
    const float max_logit = *std::max_element(logits.begin(), logits.end());
    std::vector<double> probabilities(logits.size());
    double sum = 0.0;
    for (std::size_t i = 0; i < logits.size(); ++i) {
        const double value =
            std::exp(static_cast<double>(logits[i]) - static_cast<double>(max_logit));
        probabilities[i] = value;
        sum += value;
    }
    for (double& probability : probabilities) {
        probability /= sum;
    }
    return probabilities;
}

}  // namespace

TfliteModelAlgorithm::TfliteModelAlgorithm(core::ModelProfile profile,
                                           std::filesystem::path const& runtime_library_path,
                                           std::filesystem::path const& model_path)
    : profile_(std::move(profile)), model_(runtime_library_path, model_path)
{
    if (model_.input_count() != 1U || model_.output_count() != 1U) {
        throw ModelProfileError("TfliteModelAlgorithm requires a single-input single-output model");
    }

    const auto initial_input = model_.input_info(0);
    if (initial_input.shape.size() != profile_.input_shape.size()) {
        throw ModelProfileError(
            "profile input_shape rank " + std::to_string(profile_.input_shape.size()) +
            " does not match model input shape " + shape_to_string(initial_input.shape));
    }
    if (initial_input.shape != profile_.input_shape || !model_.ready()) {
        try {
            model_.resize_input(0, profile_.input_shape);
        } catch (TfliteModelError const& error) {
            if (!model_.ready()) {
                throw ModelProfileError(
                    "TFLite model is not runnable: " + model_.readiness_error() +
                    "; resizing input to profile shape failed: " + error.what());
            }
            throw ModelProfileError("profile input_shape " + shape_to_string(profile_.input_shape) +
                                    " does not match model input shape " +
                                    shape_to_string(initial_input.shape) + ": " + error.what());
        }
    }
    if (!model_.ready()) {
        throw ModelProfileError("TFLite model is not runnable: " + model_.readiness_error());
    }

    input_info_ = model_.input_info(0);
    output_info_ = model_.output_info(0);
    if (input_info_.shape != profile_.input_shape) {
        throw ModelProfileError("profile input_shape " + shape_to_string(profile_.input_shape) +
                                " does not match model input shape " +
                                shape_to_string(input_info_.shape));
    }
    if (!is_supported_dtype(input_info_.dtype)) {
        throw ModelProfileError("unsupported model input element type");
    }
    validate_quantization(input_info_, "model input");
    validate_profile_name(profile_.input_name, input_info_.name, "input");

    if (!is_supported_dtype(output_info_.dtype)) {
        throw ModelProfileError("unsupported model output element type");
    }
    validate_quantization(output_info_, "model output");
    validate_profile_name(profile_.output_name, output_info_.name, "output");

    if (profile_.task == ModelTask::kClassification) {
        if (output_info_.shape.size() != 2U || output_info_.shape[0] != 1 ||
            output_info_.shape[1] != static_cast<std::int64_t>(profile_.labels.size())) {
            throw ModelProfileError(
                "classification model output must have shape [1, num_labels] (got " +
                shape_to_string(output_info_.shape) + ")");
        }
    } else if (profile_.task == ModelTask::kDetection) {
        if (output_info_.shape.size() != 4U || output_info_.shape[0] != 1) {
            throw ModelProfileError(
                "detection model output must have shape [1, grid_h, grid_w, channels] (got " +
                shape_to_string(output_info_.shape) + ")");
        }
        if (output_info_.shape[1] <= 0 || output_info_.shape[2] <= 0 ||
            output_info_.shape[3] <= 0) {
            throw ModelProfileError("detection model output dimensions must be positive");
        }
        const auto grid_h = output_info_.shape[1];
        const auto grid_w = output_info_.shape[2];
        const auto channels = output_info_.shape[3];
        const auto expected_channels =
            static_cast<std::int64_t>(profile_.detection.anchors.size()) *
            (5 + static_cast<std::int64_t>(profile_.labels.size()));
        if (channels != expected_channels) {
            throw ModelProfileError(
                "detection model output channels (" + std::to_string(channels) +
                ") must equal anchors * (5 + labels) = " + std::to_string(expected_channels));
        }
        if (grid_h > std::numeric_limits<int>::max() || grid_w > std::numeric_limits<int>::max()) {
            throw ModelProfileError("detection grid dimensions out of range");
        }
        grid_height_ = static_cast<int>(grid_h);
        grid_width_ = static_cast<int>(grid_w);
    } else {
        throw ModelProfileError("unsupported model task");
    }
}

auto TfliteModelAlgorithm::on_init() -> AlgorithmStatus
{
    return AlgorithmStatus::kOk;
}

auto TfliteModelAlgorithm::on_step(ObservationBundle const& observation, TimeNs) -> AlgorithmResult
{
    AlgorithmResult result;
    if (!observation.frame) {
        result.debug.texts.push_back("no_frame");
        return result;
    }
    const Frame& frame = *observation.frame;
    result.debug = core::make_debug_output(frame);
    try {
        if (profile_.task == ModelTask::kClassification) {
            run_classification(frame, result.debug);
        } else {
            run_detection(frame, result.debug);
        }
        ++frames_processed_;
    } catch (std::exception const& error) {
        result.status = AlgorithmStatus::kError;
        result.debug.texts.push_back(std::string("model_error: ") + error.what());
    }
    return result;
}

auto TfliteModelAlgorithm::on_reset() -> void
{
    frames_processed_ = 0;
}

auto TfliteModelAlgorithm::on_shutdown() -> void {}

auto TfliteModelAlgorithm::frames_processed() const noexcept -> std::uint64_t
{
    return frames_processed_;
}

auto TfliteModelAlgorithm::profile() const noexcept -> core::ModelProfile const&
{
    return profile_;
}

auto TfliteModelAlgorithm::model() const noexcept -> core::TfliteModel const&
{
    return model_;
}

auto TfliteModelAlgorithm::input_tensor_to_bytes(std::vector<float> const& tensor) const
    -> std::vector<std::uint8_t>
{
    const std::size_t expected_elements = input_shape_elements(profile_.input_shape);
    if (expected_elements == 0U || tensor.size() != expected_elements) {
        throw TfliteModelError("preprocessed tensor size does not match model input shape");
    }
    if (input_info_.dtype == TensorDataType::kFloat32) {
        std::vector<std::uint8_t> bytes(tensor.size() * sizeof(float));
        std::memcpy(bytes.data(), tensor.data(), bytes.size());
        return bytes;
    }
    std::vector<std::uint8_t> bytes(tensor.size());
    const double scale = input_info_.quantization.scale;
    const double zero_point = static_cast<double>(input_info_.quantization.zero_point);
    if (input_info_.dtype == TensorDataType::kInt8) {
        for (std::size_t i = 0; i < tensor.size(); ++i) {
            const double scaled = (static_cast<double>(tensor[i]) / scale) + zero_point;
            long long quantized = static_cast<long long>(std::clamp(zero_point, -128.0, 127.0));
            if (std::isfinite(scaled)) {
                // Clamp in floating point BEFORE integer conversion so llround()
                // cannot overflow for finite extreme values.
                quantized = std::llround(std::clamp(scaled, -128.0, 127.0));
            }
            bytes[i] = static_cast<std::uint8_t>(static_cast<std::int8_t>(quantized));
        }
        return bytes;
    }
    if (input_info_.dtype == TensorDataType::kUInt8) {
        for (std::size_t i = 0; i < tensor.size(); ++i) {
            const double scaled = (static_cast<double>(tensor[i]) / scale) + zero_point;
            long long quantized = static_cast<long long>(std::clamp(zero_point, 0.0, 255.0));
            if (std::isfinite(scaled)) {
                quantized = std::llround(std::clamp(scaled, 0.0, 255.0));
            }
            bytes[i] = static_cast<std::uint8_t>(quantized);
        }
        return bytes;
    }
    throw TfliteModelError("unsupported model input element type for raw conversion");
}

auto TfliteModelAlgorithm::output_bytes_to_floats(std::vector<std::uint8_t> const& bytes) const
    -> std::vector<float>
{
    if (output_info_.dtype == TensorDataType::kFloat32) {
        if (bytes.size() % sizeof(float) != 0U) {
            throw TfliteModelError("float32 model output byte size is not a multiple of 4");
        }
        std::vector<float> values(bytes.size() / sizeof(float));
        if (!values.empty()) {
            std::memcpy(values.data(), bytes.data(), values.size() * sizeof(float));
        }
        return values;
    }
    if (output_info_.dtype == TensorDataType::kInt8 ||
        output_info_.dtype == TensorDataType::kUInt8) {
        const double scale = output_info_.quantization.scale;
        const double zero_point = static_cast<double>(output_info_.quantization.zero_point);
        std::vector<float> values(bytes.size());
        for (std::size_t i = 0; i < bytes.size(); ++i) {
            const int raw = output_info_.dtype == TensorDataType::kInt8
                                ? static_cast<int>(static_cast<std::int8_t>(bytes[i]))
                                : static_cast<int>(bytes[i]);
            values[i] = static_cast<float>((static_cast<double>(raw) - zero_point) * scale);
        }
        return values;
    }
    throw TfliteModelError("unsupported model output element type for raw conversion");
}

auto TfliteModelAlgorithm::run_classification(Frame const& frame, core::DebugOutput& debug) -> void
{
    const std::vector<float> tensor = core::preprocess_frame(frame, profile_);
    const std::vector<std::uint8_t> input_bytes = input_tensor_to_bytes(tensor);
    const auto raw_outputs = model_.run_raw({input_bytes});
    if (raw_outputs.size() != 1U) {
        throw TfliteModelError("model returned unexpected output count");
    }
    const std::vector<float> logits = output_bytes_to_floats(raw_outputs[0]);
    if (logits.size() != profile_.labels.size()) {
        throw TfliteModelError("model output size does not match profile labels");
    }
    for (float logit : logits) {
        if (!std::isfinite(logit)) {
            throw TfliteModelError("model produced non-finite classification logits");
        }
    }
    const std::vector<double> probabilities = softmax(logits);
    std::size_t best_index = 0;
    for (std::size_t i = 1; i < probabilities.size(); ++i) {
        if (probabilities[i] > probabilities[best_index]) {
            best_index = i;
        }
    }
    const double confidence = probabilities[best_index];
    const std::string& label = profile_.labels[best_index];
    char text[320] = {};
    std::snprintf(text, sizeof(text), "model=%s task=classification label=%s confidence=%.4f",
                  profile_.id.c_str(), label.c_str(), confidence);
    debug.texts.push_back(text);
    if (confidence >= profile_.confidence_threshold) {
        DebugDetection detection;
        detection.label = label;
        detection.confidence = confidence;
        detection.x_px = 0.0;
        detection.y_px = 0.0;
        detection.width_px = static_cast<double>(frame.width());
        detection.height_px = static_cast<double>(frame.height());
        debug.detections.push_back(std::move(detection));
    }
}

auto TfliteModelAlgorithm::run_detection(Frame const& frame, core::DebugOutput& debug) -> void
{
    const std::vector<float> tensor = core::preprocess_frame(frame, profile_);
    const std::vector<std::uint8_t> input_bytes = input_tensor_to_bytes(tensor);
    const auto raw_outputs = model_.run_raw({input_bytes});
    if (raw_outputs.size() != 1U) {
        throw TfliteModelError("model returned unexpected output count");
    }
    const std::vector<float> output_values = output_bytes_to_floats(raw_outputs[0]);
    for (float value : output_values) {
        if (!std::isfinite(value)) {
            throw TfliteModelError("model produced non-finite detection output values");
        }
    }

    core::YoloGridDecodeConfig decode_config;
    decode_config.grid_height = grid_height_;
    decode_config.grid_width = grid_width_;
    decode_config.num_classes = static_cast<int>(profile_.labels.size());
    decode_config.anchors = profile_.detection.anchors;
    decode_config.objectness_threshold = profile_.detection.objectness_threshold;
    decode_config.score_threshold = profile_.confidence_threshold;
    decode_config.nms_iou_threshold = profile_.detection.nms_iou_threshold;
    decode_config.max_detections = profile_.detection.max_detections;
    decode_config.min_box_size_px = profile_.detection.min_box_size_px;
    decode_config.filter_invalid_boxes = profile_.detection.filter_invalid_boxes;

    const LetterboxTransform transform =
        core::compute_letterbox_transform(frame.width(), frame.height(), profile_.input_width(),
                                          profile_.input_height(), profile_.letterbox.enabled);
    const std::vector<core::DetectedObject> detections = core::decode_yolo_grid_detections(
        output_values.data(), output_values.size(), decode_config, transform);
    char text[256] = {};
    std::snprintf(text, sizeof(text), "model=%s task=detection detections=%zu grid=%dx%d",
                  profile_.id.c_str(), detections.size(), grid_width_, grid_height_);
    debug.texts.push_back(text);
    for (auto const& detection : detections) {
        if (detection.class_index < 0 ||
            static_cast<std::size_t>(detection.class_index) >= profile_.labels.size()) {
            throw TfliteModelError("detection class index out of label range");
        }
        DebugDetection item;
        item.label = profile_.labels[static_cast<std::size_t>(detection.class_index)];
        item.confidence = detection.score;
        item.x_px = detection.x_px;
        item.y_px = detection.y_px;
        item.width_px = detection.width_px;
        item.height_px = detection.height_px;
        debug.detections.push_back(std::move(item));
    }
}

}  // namespace fogrescue::algorithms
