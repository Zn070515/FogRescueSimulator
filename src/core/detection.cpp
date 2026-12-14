#include "fogrescue/core/detection.hpp"

#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <string>
#include <utility>

namespace fogrescue::core {
namespace {

auto sigmoid(double value) noexcept -> double
{
    if (value >= 0.0) {
        return 1.0 / (1.0 + std::exp(-value));
    }
    const double exp_value = std::exp(value);
    return exp_value / (1.0 + exp_value);
}

auto box_iou(DetectedObject const& a, DetectedObject const& b) noexcept -> double
{
    return iou_xywh(a.x_px, a.y_px, a.width_px, a.height_px, b.x_px, b.y_px, b.width_px,
                    b.height_px);
}

auto finite_in_unit_interval(double value) noexcept -> bool
{
    return std::isfinite(value) && value >= 0.0 && value <= 1.0;
}

}  // namespace

auto iou_xywh(double ax, double ay, double aw, double ah, double bx, double by, double bw,
              double bh) noexcept -> double
{
    if (!(aw > 0.0) || !(ah > 0.0) || !(bw > 0.0) || !(bh > 0.0)) {
        return 0.0;
    }
    const double ax2 = ax + aw;
    const double ay2 = ay + ah;
    const double bx2 = bx + bw;
    const double by2 = by + bh;
    const double inter_w = std::max(0.0, std::min(ax2, bx2) - std::max(ax, bx));
    const double inter_h = std::max(0.0, std::min(ay2, by2) - std::max(ay, by));
    const double inter = inter_w * inter_h;
    if (!(inter > 0.0)) {
        return 0.0;
    }
    const double union_area = aw * ah + bw * bh - inter;
    return union_area > 0.0 ? inter / union_area : 0.0;
}

auto decode_yolo_grid_detections(float const* raw_output, std::size_t raw_count,
                                 YoloGridDecodeConfig const& config,
                                 LetterboxTransform const& transform) -> std::vector<DetectedObject>
{
    if (raw_output == nullptr) {
        throw std::invalid_argument("raw YOLO output pointer must not be null");
    }
    if (config.grid_height <= 0 || config.grid_width <= 0) {
        throw std::invalid_argument("YOLO grid dimensions must be positive");
    }
    if (config.num_classes <= 0) {
        throw std::invalid_argument("YOLO num_classes must be positive");
    }
    if (config.anchors.empty()) {
        throw std::invalid_argument("YOLO anchors must not be empty");
    }
    if (!finite_in_unit_interval(config.objectness_threshold) ||
        !finite_in_unit_interval(config.score_threshold) ||
        !finite_in_unit_interval(config.nms_iou_threshold)) {
        throw std::invalid_argument("YOLO thresholds must be finite and in [0, 1]");
    }
    if (config.max_detections <= 0) {
        throw std::invalid_argument("YOLO max_detections must be positive");
    }
    if (!(config.min_box_size_px >= 0.0) || !std::isfinite(config.min_box_size_px)) {
        throw std::invalid_argument("YOLO min_box_size_px must be finite and non-negative");
    }
    for (auto const& anchor : config.anchors) {
        if (!(anchor.width > 0.0) || !(anchor.height > 0.0) || !std::isfinite(anchor.width) ||
            !std::isfinite(anchor.height)) {
            throw std::invalid_argument("YOLO anchor dimensions must be positive and finite");
        }
    }
    if (transform.model_width <= 0 || transform.model_height <= 0 || transform.source_width <= 0 ||
        transform.source_height <= 0 || !(transform.scale_x > 0.0) || !(transform.scale_y > 0.0)) {
        throw std::invalid_argument("YOLO transform dimensions/scale must be positive");
    }

    const std::size_t anchors = config.anchors.size();
    const std::size_t channels = 5U + static_cast<std::size_t>(config.num_classes);
    const std::size_t expected = static_cast<std::size_t>(config.grid_height) *
                                 static_cast<std::size_t>(config.grid_width) * anchors * channels;
    if (raw_count != expected) {
        throw std::invalid_argument("YOLO raw output size mismatch: expected " +
                                    std::to_string(expected) + ", got " +
                                    std::to_string(raw_count));
    }
    for (std::size_t i = 0; i < raw_count; ++i) {
        if (!std::isfinite(raw_output[i])) {
            throw std::invalid_argument("YOLO raw output contains non-finite value");
        }
    }

    std::vector<std::vector<DetectedObject>> per_class(
        static_cast<std::size_t>(config.num_classes));
    const double model_width = static_cast<double>(transform.model_width);
    const double model_height = static_cast<double>(transform.model_height);

    for (int row = 0; row < config.grid_height; ++row) {
        for (int col = 0; col < config.grid_width; ++col) {
            for (std::size_t anchor_index = 0; anchor_index < anchors; ++anchor_index) {
                const std::size_t base =
                    ((static_cast<std::size_t>(row) * static_cast<std::size_t>(config.grid_width) +
                      static_cast<std::size_t>(col)) *
                         anchors +
                     anchor_index) *
                    channels;
                const double objectness = sigmoid(static_cast<double>(raw_output[base + 4U]));
                if (!(objectness > config.objectness_threshold)) {
                    continue;
                }
                const double tx = sigmoid(static_cast<double>(raw_output[base + 0U]));
                const double ty = sigmoid(static_cast<double>(raw_output[base + 1U]));
                const double tw =
                    std::clamp(static_cast<double>(raw_output[base + 2U]), -50.0, 50.0);
                const double th =
                    std::clamp(static_cast<double>(raw_output[base + 3U]), -50.0, 50.0);

                const double center_x_model =
                    (static_cast<double>(col) + tx) *
                    (model_width / static_cast<double>(config.grid_width));
                const double center_y_model =
                    (static_cast<double>(row) + ty) *
                    (model_height / static_cast<double>(config.grid_height));
                const double width_model = config.anchors[anchor_index].width * std::exp(tw);
                const double height_model = config.anchors[anchor_index].height * std::exp(th);
                const double center_x = transform.model_x_to_source(center_x_model);
                const double center_y = transform.model_y_to_source(center_y_model);
                const double width = transform.model_width_to_source(width_model);
                const double height = transform.model_height_to_source(height_model);
                const double x1 = center_x - width / 2.0;
                const double y1 = center_y - height / 2.0;
                const double x2 = center_x + width / 2.0;
                const double y2 = center_y + height / 2.0;

                if (config.filter_invalid_boxes) {
                    if (x1 < -1.0 || x1 >= static_cast<double>(transform.source_width) ||
                        y1 < -1.0 || y1 >= static_cast<double>(transform.source_height)) {
                        continue;
                    }
                    if (x2 - x1 < config.min_box_size_px || y2 - y1 < config.min_box_size_px) {
                        continue;
                    }
                } else if (config.min_box_size_px > 0.0 &&
                           (x2 - x1 < config.min_box_size_px || y2 - y1 < config.min_box_size_px)) {
                    continue;
                }

                for (int class_index = 0; class_index < config.num_classes; ++class_index) {
                    const double class_probability = sigmoid(static_cast<double>(
                        raw_output[base + 5U + static_cast<std::size_t>(class_index)]));
                    const double score = objectness * class_probability;
                    if (!(score > 0.0)) {
                        continue;
                    }
                    DetectedObject detection;
                    detection.class_index = class_index;
                    detection.score = score;
                    detection.x_px = x1;
                    detection.y_px = y1;
                    detection.width_px = width;
                    detection.height_px = height;
                    per_class[static_cast<std::size_t>(class_index)].push_back(detection);
                }
            }
        }
    }

    std::vector<DetectedObject> kept;
    for (auto& candidates : per_class) {
        std::stable_sort(
            candidates.begin(), candidates.end(),
            [](DetectedObject const& a, DetectedObject const& b) { return a.score > b.score; });
        std::vector<DetectedObject> selected;
        selected.reserve(std::min<std::size_t>(candidates.size(),
                                               static_cast<std::size_t>(config.max_detections)));
        for (auto const& candidate : candidates) {
            bool suppressed = false;
            for (auto const& accepted : selected) {
                if (box_iou(candidate, accepted) > config.nms_iou_threshold) {
                    suppressed = true;
                    break;
                }
            }
            if (suppressed) {
                continue;
            }
            if (candidate.score >= config.score_threshold) {
                selected.push_back(candidate);
                kept.push_back(candidate);
            }
            if (selected.size() >= static_cast<std::size_t>(config.max_detections)) {
                break;
            }
        }
    }

    std::stable_sort(
        kept.begin(), kept.end(),
        [](DetectedObject const& a, DetectedObject const& b) { return a.score > b.score; });
    if (kept.size() > static_cast<std::size_t>(config.max_detections)) {
        kept.resize(static_cast<std::size_t>(config.max_detections));
    }
    return kept;
}

}  // namespace fogrescue::core
