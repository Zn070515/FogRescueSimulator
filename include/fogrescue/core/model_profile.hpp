#pragma once

#include <cstdint>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace fogrescue::core {

class ModelProfileError : public std::runtime_error
{
   public:
    using std::runtime_error::runtime_error;
};

enum class ModelTask : std::uint8_t {
    kClassification = 1,
    kDetection = 2,
};

struct AnchorBox
{
    double width = 0.0;
    double height = 0.0;
};

struct LetterboxConfig
{
    bool enabled = false;
    std::uint8_t pad_value = 114;
};

struct DetectionPostprocessConfig
{
    std::string format = "yolo_grid";
    std::vector<AnchorBox> anchors;
    double objectness_threshold = 0.25;
    double nms_iou_threshold = 0.5;
    int max_detections = 20;
    double min_box_size_px = 0.0;
    bool filter_invalid_boxes = false;
};

enum class TensorLayout : std::uint8_t {
    kNchw = 1,
    kNhwc = 2,
};

enum class ColorOrder : std::uint8_t {
    kRgb = 1,
    kBgr = 2,
};

enum class ResizeMode : std::uint8_t {
    kNearest = 1,
    kBilinear = 2,
};

struct ModelNormalization
{
    double scale = 1.0 / 255.0;
    std::vector<double> mean{0.0, 0.0, 0.0};
    std::vector<double> stddev{1.0, 1.0, 1.0};
};

/// Versioned model profile: explicit preprocessing/postprocessing contract for a
/// model file (docs/05_INTEGRATION.md ModelProfile). Missing or invalid fields
/// fail loudly rather than silently defaulting.
struct ModelProfile
{
    int schema_version = 1;
    std::string id;
    ModelTask task = ModelTask::kClassification;
    std::string input_name;
    std::string output_name;
    std::vector<std::int64_t> input_shape;
    TensorLayout layout = TensorLayout::kNchw;
    ColorOrder color_order = ColorOrder::kRgb;
    ResizeMode resize = ResizeMode::kBilinear;
    ModelNormalization normalize{};
    std::vector<std::string> labels;
    double confidence_threshold = 0.5;
    LetterboxConfig letterbox{};
    DetectionPostprocessConfig detection{};

    auto input_height() const noexcept -> int;
    auto input_width() const noexcept -> int;
    auto input_channels() const noexcept -> int;
};

/// Parses and validates a model profile JSON (schema_version 1). Throws
/// ModelProfileError with field context for syntax/schema/range errors.
auto load_model_profile_from_json(std::string_view json_text) -> ModelProfile;

/// Loads a profile JSON file; throws ModelProfileError if unreadable or invalid.
auto load_model_profile_from_file(std::string const& path) -> ModelProfile;

}  // namespace fogrescue::core
