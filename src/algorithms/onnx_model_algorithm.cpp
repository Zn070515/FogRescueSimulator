#include "fogrescue/algorithms/onnx_model_algorithm.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <exception>
#include <stdexcept>
#include <string>
#include <utility>

#include "fogrescue/core/image_preprocess.hpp"

namespace fogrescue::algorithms {
namespace {

using core::AlgorithmResult;
using core::AlgorithmStatus;
using core::DebugDetection;
using core::Frame;
using core::ModelProfileError;
using core::ObservationBundle;
using core::TimeNs;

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
    const auto& output_shape = model_.output_info().shape;
    if (output_shape.size() != 2 || output_shape[0] != 1 ||
        output_shape[1] != static_cast<std::int64_t>(profile_.labels.size())) {
        throw ModelProfileError("classification model output must have shape [1, num_labels]");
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
        const std::vector<float> logits = model_.run(input);
        if (logits.size() != profile_.labels.size()) {
            throw core::OnnxModelError("model output size does not match profile labels");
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
        result.debug.texts.push_back(text);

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
            result.debug.detections.push_back(std::move(detection));
        }
        ++frames_processed_;
    } catch (std::exception const& error) {
        result.status = AlgorithmStatus::kError;
        result.debug.texts.push_back(std::string("model_error: ") + error.what());
    }
    return result;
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
