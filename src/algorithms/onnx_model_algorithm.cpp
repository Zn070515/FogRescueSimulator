#include "fogrescue/algorithms/onnx_model_algorithm.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <exception>
#include <limits>
#include <stdexcept>
#include <string>
#include <utility>

#include "fogrescue/core/detection.hpp"
#include "fogrescue/core/image_preprocess.hpp"

namespace fogrescue::algorithms {
namespace {

using core::AlgorithmResult;
using core::AlgorithmStatus;
using core::DebugDetection;
using core::Frame;
using core::ModelProfileError;
using core::ModelTask;
using core::ObservationBundle;
using core::TimeNs;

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

}  // namespace

auto softmax_stable(std::vector<float> const& logits) -> std::vector<double>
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

OnnxModelAlgorithm::OnnxModelAlgorithm(core::ModelProfile profile,
                                       std::filesystem::path const& runtime_library_path,
                                       std::filesystem::path const& model_path)
    : profile_(std::move(profile)), model_(runtime_library_path, model_path)
{
    if (profile_.input_name != model_.input_info().name) {
        throw ModelProfileError("profile input_name '" + profile_.input_name +
                                "' does not match model input '" + model_.input_info().name + "'");
    }
    if (profile_.output_name != model_.output_info().name) {
        throw ModelProfileError("profile output_name '" + profile_.output_name +
                                "' does not match model output '" + model_.output_info().name +
                                "'");
    }
    if (profile_.input_shape != model_.input_info().shape) {
        throw ModelProfileError("profile input_shape does not match model input shape");
    }
    output_shape_ = model_.output_info().shape;
    if (profile_.task == ModelTask::kClassification) {
        if (output_shape_.size() != 2 || output_shape_[0] != 1 ||
            output_shape_[1] != static_cast<std::int64_t>(profile_.labels.size())) {
            throw ModelProfileError("classification model output must have shape [1, num_labels]");
        }
    } else if (profile_.task == ModelTask::kDetection) {
        if (output_shape_.size() != 4U || output_shape_[0] != 1) {
            throw ModelProfileError(
                "detection model output must have shape [1, grid_h, grid_w, channels] (got " +
                shape_to_string(output_shape_) + ")");
        }
        if (output_shape_[1] <= 0 || output_shape_[2] <= 0 || output_shape_[3] <= 0) {
            throw ModelProfileError("detection model output dimensions must be positive");
        }
        const auto grid_h = output_shape_[1];
        const auto grid_w = output_shape_[2];
        const auto channels = output_shape_[3];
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

auto OnnxModelAlgorithm::on_init() -> AlgorithmStatus
{
    return AlgorithmStatus::kOk;
}

auto OnnxModelAlgorithm::on_step(ObservationBundle const& observation, TimeNs) -> AlgorithmResult
{
    AlgorithmResult result;
    last_classification_.reset();
    if (!observation.frame) {
        result.debug.texts.push_back("no_frame");
        return result;
    }

    const Frame& frame = *observation.frame;
    result.debug = core::make_debug_output(frame);
    try {
        const std::vector<float> input = core::preprocess_frame(frame, profile_);
        const std::vector<float> output_values = model_.run(input);
        if (profile_.task == ModelTask::kClassification) {
            run_classification(output_values, frame, result.debug);
        } else {
            run_detection(output_values, frame, result.debug);
        }
        ++frames_processed_;
    } catch (std::exception const& error) {
        result.status = AlgorithmStatus::kError;
        result.debug.texts.push_back(std::string("model_error: ") + error.what());
    }
    return result;
}

auto OnnxModelAlgorithm::run_classification(std::vector<float> const& logits, Frame const& frame,
                                            core::DebugOutput& debug) -> void
{
    if (logits.size() != profile_.labels.size()) {
        throw core::OnnxModelError("model output size does not match profile labels");
    }
    for (float logit : logits) {
        if (!std::isfinite(logit)) {
            throw core::OnnxModelError("model produced non-finite classification logits");
        }
    }
    const std::vector<double> probabilities = softmax_stable(logits);
    std::size_t best_index = 0;
    for (std::size_t i = 1; i < probabilities.size(); ++i) {
        if (probabilities[i] > probabilities[best_index]) {
            best_index = i;
        }
    }
    const double confidence = probabilities[best_index];
    const std::string& label = profile_.labels[best_index];

    char text[256] = {};
    std::snprintf(text, sizeof(text), "model=%s label=%s confidence=%.4f", profile_.id.c_str(),
                  label.c_str(), confidence);
    debug.texts.push_back(text);

    ClassificationOutput classification;
    classification.label = label;
    classification.confidence = confidence;
    classification.probabilities = probabilities;
    last_classification_ = std::move(classification);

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

auto OnnxModelAlgorithm::run_detection(std::vector<float> const& output_values, Frame const& frame,
                                       core::DebugOutput& debug) -> void
{
    for (float value : output_values) {
        if (!std::isfinite(value)) {
            throw core::OnnxModelError("model produced non-finite detection output values");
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

    const core::LetterboxTransform transform =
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
            throw core::OnnxModelError("detection class index out of label range");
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

auto OnnxModelAlgorithm::on_reset() -> void
{
    frames_processed_ = 0;
    last_classification_.reset();
}

auto OnnxModelAlgorithm::on_shutdown() -> void {}

auto OnnxModelAlgorithm::frames_processed() const noexcept -> std::uint64_t
{
    return frames_processed_;
}

auto OnnxModelAlgorithm::profile() const noexcept -> core::ModelProfile const&
{
    return profile_;
}

auto OnnxModelAlgorithm::output_shape() const noexcept -> std::vector<std::int64_t> const&
{
    return output_shape_;
}

auto OnnxModelAlgorithm::runtime_version() const -> std::string
{
    return model_.runtime_version();
}

auto OnnxModelAlgorithm::last_classification() const noexcept
    -> std::optional<ClassificationOutput> const&
{
    return last_classification_;
}

}  // namespace fogrescue::algorithms
