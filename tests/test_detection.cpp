#include <cmath>
#include <limits>
#include <stdexcept>
#include <vector>

#include "check.hpp"
#include "fogrescue/core/detection.hpp"
#include "fogrescue/core/image_preprocess.hpp"
#include "fogrescue/core/model_profile.hpp"

using fogrescue::core::AnchorBox;
using fogrescue::core::compute_letterbox_transform;
using fogrescue::core::decode_yolo_grid_detections;
using fogrescue::core::Frame;
using fogrescue::core::iou_xywh;
using fogrescue::core::ModelProfile;
using fogrescue::core::ModelProfileError;
using fogrescue::core::ObservationSource;
using fogrescue::core::PixelFormat;
using fogrescue::core::preprocess_frame;
using fogrescue::core::YoloGridDecodeConfig;

namespace {

auto logit_for_probability(double probability) -> float
{
    return static_cast<float>(std::log(probability / (1.0 - probability)));
}

auto make_solid_frame(int width, int height, std::uint8_t r, std::uint8_t g, std::uint8_t b)
    -> Frame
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

auto close_to(double a, double b, double eps = 1e-6) -> bool
{
    return std::fabs(a - b) <= eps;
}

}  // namespace

int main()
{
    // IoU helper.
    FOGRE_CHECK(close_to(iou_xywh(0, 0, 10, 10, 0, 0, 10, 10), 1.0));
    FOGRE_CHECK(close_to(iou_xywh(0, 0, 10, 10, 20, 20, 10, 10), 0.0));
    FOGRE_CHECK(close_to(iou_xywh(0, 0, 10, 10, 5, 0, 10, 10), 50.0 / 150.0));
    FOGRE_CHECK(close_to(iou_xywh(0, 0, 0, 10, 0, 0, 10, 10), 0.0));

    // Letterbox transform mapping.
    const auto landscape = compute_letterbox_transform(320, 240, 160, 160, true);
    FOGRE_CHECK(landscape.letterboxed);
    FOGRE_CHECK(close_to(landscape.scale_x, 0.5));
    FOGRE_CHECK(close_to(landscape.scale_y, 0.5));
    FOGRE_CHECK(close_to(landscape.pad_x, 0.0));
    FOGRE_CHECK(close_to(landscape.pad_y, 20.0));
    FOGRE_CHECK(close_to(landscape.model_x_to_source(80.0), 160.0));
    FOGRE_CHECK(close_to(landscape.model_y_to_source(100.0), 160.0));
    FOGRE_CHECK(close_to(landscape.model_width_to_source(32.0), 64.0));

    const auto portrait = compute_letterbox_transform(240, 320, 160, 160, true);
    FOGRE_CHECK(close_to(portrait.scale_x, 0.5));
    FOGRE_CHECK(close_to(portrait.pad_x, 20.0));
    FOGRE_CHECK(close_to(portrait.pad_y, 0.0));

    const auto stretch = compute_letterbox_transform(320, 240, 160, 160, false);
    FOGRE_CHECK(!stretch.letterboxed);
    FOGRE_CHECK(close_to(stretch.scale_x, 0.5));
    FOGRE_CHECK(close_to(stretch.scale_y, 160.0 / 240.0));
    FOGRE_CHECK(close_to(stretch.pad_x, 0.0));
    FOGRE_CHECK(close_to(stretch.pad_y, 0.0));

    bool threw = false;
    try {
        (void)compute_letterbox_transform(0, 10, 10, 10, false);
    } catch (ModelProfileError const&) {
        threw = true;
    }
    FOGRE_CHECK(threw);

    // preprocess_frame letterbox padding and active region.
    ModelProfile profile;
    profile.schema_version = 2;
    profile.id = "letterbox_test";
    profile.task = fogrescue::core::ModelTask::kDetection;
    profile.input_shape = {1, 4, 4, 3};
    profile.layout = fogrescue::core::TensorLayout::kNhwc;
    profile.color_order = fogrescue::core::ColorOrder::kRgb;
    profile.resize = fogrescue::core::ResizeMode::kNearest;
    profile.normalize.scale = 1.0 / 255.0;
    profile.normalize.mean = {0.0, 0.0, 0.0};
    profile.normalize.stddev = {1.0, 1.0, 1.0};
    profile.labels = {"a"};
    profile.letterbox.enabled = true;
    profile.letterbox.pad_value = 100;
    // source 4x2 -> model 4x4: scale 1, active rows y=1..2, pad rows 0 and 3.
    const Frame wide = make_solid_frame(4, 2, 200, 150, 50);
    const auto tensor = preprocess_frame(wide, profile);
    FOGRE_CHECK(tensor.size() == 4U * 4U * 3U);
    const double pad_norm = 100.0 / 255.0;
    const double r_norm = 200.0 / 255.0;
    const double g_norm = 150.0 / 255.0;
    const double b_norm = 50.0 / 255.0;
    // Row 0 is padding.
    FOGRE_CHECK(close_to(tensor[0], pad_norm, 1e-6));
    FOGRE_CHECK(close_to(tensor[1], pad_norm, 1e-6));
    // Row 1 starts at index 4*3 = 12.
    const std::size_t row1 = 4U * 3U;
    FOGRE_CHECK(close_to(tensor[row1], r_norm, 1e-6));
    FOGRE_CHECK(close_to(tensor[row1 + 1U], g_norm, 1e-6));
    FOGRE_CHECK(close_to(tensor[row1 + 2U], b_norm, 1e-6));
    // Row 3 is padding.
    const std::size_t row3 = 3U * 4U * 3U;
    FOGRE_CHECK(close_to(tensor[row3], pad_norm, 1e-6));

    // YOLO grid decode: single cell math.
    {
        YoloGridDecodeConfig config;
        config.grid_height = 2;
        config.grid_width = 2;
        config.num_classes = 2;
        config.anchors = {AnchorBox{4.0, 6.0}};
        config.objectness_threshold = 0.4;
        config.score_threshold = 0.2;
        config.nms_iou_threshold = 0.5;
        config.max_detections = 5;
        std::vector<float> raw(2U * 2U * 1U * 7U, -20.0F);
        // Cell (0,0): tx=0, ty=0, tw=0, th=0, obj=0 -> sigmoid 0.5; classes 0.
        raw[0] = 0.0F;
        raw[1] = 0.0F;
        raw[2] = 0.0F;
        raw[3] = 0.0F;
        raw[4] = 0.0F;
        raw[5] = 0.0F;
        raw[6] = 0.0F;
        const auto transform = compute_letterbox_transform(10, 10, 10, 10, false);
        const auto detections =
            decode_yolo_grid_detections(raw.data(), raw.size(), config, transform);
        // obj 0.5 * class prob 0.5 = 0.25 for both classes, same box.
        FOGRE_CHECK(detections.size() == 2);
        if (detections.size() == 2) {
            FOGRE_CHECK(close_to(detections[0].score, 0.25, 1e-6));
            FOGRE_CHECK(close_to(detections[0].x_px, 0.5, 1e-6));
            FOGRE_CHECK(close_to(detections[0].y_px, -0.5, 1e-6));
            FOGRE_CHECK(close_to(detections[0].width_px, 4.0, 1e-6));
            FOGRE_CHECK(close_to(detections[0].height_px, 6.0, 1e-6));
            FOGRE_CHECK(detections[0].class_index == 0);
            FOGRE_CHECK(detections[1].class_index == 1);
        }

        // Objectness below threshold filters everything.
        raw[4] = logit_for_probability(0.3);
        const auto filtered =
            decode_yolo_grid_detections(raw.data(), raw.size(), config, transform);
        FOGRE_CHECK(filtered.empty());

        // Wrong raw size rejected.
        bool threw_size = false;
        try {
            (void)decode_yolo_grid_detections(raw.data(), raw.size() - 1U, config, transform);
        } catch (std::invalid_argument const&) {
            threw_size = true;
        }
        FOGRE_CHECK(threw_size);

        // Non-finite raw model output is rejected explicitly.
        raw[4] = std::numeric_limits<float>::quiet_NaN();
        bool threw_nonfinite = false;
        try {
            (void)decode_yolo_grid_detections(raw.data(), raw.size(), config, transform);
        } catch (std::invalid_argument const&) {
            threw_nonfinite = true;
        }
        FOGRE_CHECK(threw_nonfinite);
    }

    // YOLO grid decode: per-class NMS and letterbox mapping.
    {
        YoloGridDecodeConfig config;
        config.grid_height = 1;
        config.grid_width = 2;
        config.num_classes = 2;
        config.anchors = {AnchorBox{20.0, 10.0}};
        config.objectness_threshold = 0.4;
        config.score_threshold = 0.05;
        config.nms_iou_threshold = 0.3;
        config.max_detections = 5;
        std::vector<float> raw(2U * 1U * 1U * 7U, 0.0F);
        for (std::size_t cell = 0; cell < 2U; ++cell) {
            const std::size_t base = cell * 7U;
            raw[base] = 0.0F;        // tx -> 0.5
            raw[base + 1U] = 0.0F;   // ty -> 0.5
            raw[base + 2U] = 0.0F;   // tw -> width 20
            raw[base + 3U] = 0.0F;   // th -> height 10
            raw[base + 4U] = 0.0F;   // objectness 0.5
            raw[base + 5U] = 2.0F;   // class 0 prob ~0.8808 -> score ~0.4404
            raw[base + 6U] = -2.0F;  // class 1 prob ~0.1192 -> score ~0.0596
        }
        const auto transform = compute_letterbox_transform(20, 10, 20, 10, false);
        const auto detections =
            decode_yolo_grid_detections(raw.data(), raw.size(), config, transform);
        FOGRE_CHECK(detections.size() == 2);
        if (detections.size() == 2) {
            FOGRE_CHECK(detections[0].class_index == 0);
            FOGRE_CHECK(close_to(detections[0].score, 0.5 * 0.880797, 1e-4));
            FOGRE_CHECK(close_to(detections[0].x_px, -5.0, 1e-6));
            FOGRE_CHECK(close_to(detections[0].y_px, 0.0, 1e-6));
            FOGRE_CHECK(close_to(detections[0].width_px, 20.0, 1e-6));
            FOGRE_CHECK(detections[1].class_index == 1);
            FOGRE_CHECK(close_to(detections[1].score, 0.5 * 0.1192029, 1e-4));
        }

        // Letterbox mapping: source 20x10 -> model 10x10, scale 0.5, pad_y 2.5.
        YoloGridDecodeConfig letterbox_config;
        letterbox_config.grid_height = 1;
        letterbox_config.grid_width = 1;
        letterbox_config.num_classes = 1;
        letterbox_config.anchors = {AnchorBox{10.0, 4.0}};
        letterbox_config.objectness_threshold = 0.1;
        letterbox_config.score_threshold = 0.1;
        letterbox_config.nms_iou_threshold = 0.5;
        letterbox_config.max_detections = 2;
        std::vector<float> raw_single(1U * 1U * 1U * 6U, 0.0F);
        raw_single[0] = 0.0F;
        raw_single[1] = 0.0F;
        raw_single[2] = 0.0F;
        raw_single[3] = 0.0F;
        raw_single[4] = 4.0F;  // objectness ~0.982
        raw_single[5] = 4.0F;  // class ~0.982
        const auto letterbox = compute_letterbox_transform(20, 10, 10, 10, true);
        const auto letterbox_det = decode_yolo_grid_detections(raw_single.data(), raw_single.size(),
                                                               letterbox_config, letterbox);
        FOGRE_CHECK(letterbox_det.size() == 1);
        if (letterbox_det.size() == 1) {
            // center model (5,5) -> source (10,5); size model (10,4) -> source (20,8).
            FOGRE_CHECK(close_to(letterbox_det[0].x_px, 0.0, 1e-6));
            FOGRE_CHECK(close_to(letterbox_det[0].y_px, 1.0, 1e-6));
            FOGRE_CHECK(close_to(letterbox_det[0].width_px, 20.0, 1e-6));
            FOGRE_CHECK(close_to(letterbox_det[0].height_px, 8.0, 1e-6));
        }
    }

    // Invalid boxes filter and minimum box size.
    {
        YoloGridDecodeConfig config;
        config.grid_height = 1;
        config.grid_width = 1;
        config.num_classes = 1;
        config.anchors = {AnchorBox{2.0, 2.0}};
        config.objectness_threshold = 0.1;
        config.score_threshold = 0.1;
        config.nms_iou_threshold = 0.5;
        config.max_detections = 2;
        config.filter_invalid_boxes = true;
        config.min_box_size_px = 2.5;
        std::vector<float> raw(6U, 0.0F);
        raw[4] = 4.0F;
        raw[5] = 4.0F;
        const auto transform = compute_letterbox_transform(10, 10, 10, 10, false);
        const auto small = decode_yolo_grid_detections(raw.data(), raw.size(), config, transform);
        FOGRE_CHECK(small.empty());
        config.min_box_size_px = 2.0;
        const auto kept = decode_yolo_grid_detections(raw.data(), raw.size(), config, transform);
        FOGRE_CHECK(kept.size() == 1);
        if (kept.size() == 1) {
            FOGRE_CHECK(close_to(kept[0].x_px, 4.0, 1e-6));
            FOGRE_CHECK(close_to(kept[0].y_px, 4.0, 1e-6));
        }
    }

    return fogrescue::test::summary("test_detection");
}
