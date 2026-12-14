#pragma once

#include <cstddef>
#include <vector>

#include "fogrescue/core/image_preprocess.hpp"
#include "fogrescue/core/model_profile.hpp"

namespace fogrescue::core {

struct DetectedObject
{
    int class_index = 0;
    double score = 0.0;
    double x_px = 0.0;
    double y_px = 0.0;
    double width_px = 0.0;
    double height_px = 0.0;
};

struct YoloGridDecodeConfig
{
    int grid_height = 0;
    int grid_width = 0;
    int num_classes = 0;
    std::vector<AnchorBox> anchors;
    double objectness_threshold = 0.25;
    double score_threshold = 0.25;
    double nms_iou_threshold = 0.5;
    int max_detections = 20;
    double min_box_size_px = 0.0;
    bool filter_invalid_boxes = false;
};

/// IoU for boxes given as top-left x/y and width/height in pixels.
auto iou_xywh(double ax, double ay, double aw, double ah, double bx, double by, double bw,
              double bh) noexcept -> double;

/// Decodes a single-head YOLO grid output [grid_h, grid_w, anchors, 5 + num_classes]
/// (float32 values, already dequantized) into detections mapped back to original
/// frame pixels via transform. Box decode follows YOLOv3 exp width/height and
/// sigmoid center/objectness/class activations, with per-class greedy NMS.
/// Throws std::invalid_argument for inconsistent config/output size/transform.
auto decode_yolo_grid_detections(float const* raw_output, std::size_t raw_count,
                                 YoloGridDecodeConfig const& config,
                                 LetterboxTransform const& transform)
    -> std::vector<DetectedObject>;

}  // namespace fogrescue::core
