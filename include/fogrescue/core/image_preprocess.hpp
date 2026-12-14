#pragma once

#include <vector>

#include "fogrescue/core/model_profile.hpp"
#include "fogrescue/core/observation.hpp"

namespace fogrescue::core {

/// Mapping between model input pixel coordinates and original frame coordinates.
/// scale_x/scale_y map source pixels to model pixels; pad_x/pad_y are model-pixel
/// offsets of the active image region (zero when letterbox is disabled).
struct LetterboxTransform
{
    int source_width = 0;
    int source_height = 0;
    int model_width = 0;
    int model_height = 0;
    double scale_x = 1.0;
    double scale_y = 1.0;
    double pad_x = 0.0;
    double pad_y = 0.0;
    bool letterboxed = false;

    auto model_x_to_source(double x_model) const noexcept -> double
    {
        return (x_model - pad_x) / scale_x;
    }
    auto model_y_to_source(double y_model) const noexcept -> double
    {
        return (y_model - pad_y) / scale_y;
    }
    auto model_width_to_source(double width_model) const noexcept -> double
    {
        return width_model / scale_x;
    }
    auto model_height_to_source(double height_model) const noexcept -> double
    {
        return height_model / scale_y;
    }
};

/// Computes resize/letterbox coordinates. Throws ModelProfileError for
/// non-positive dimensions.
auto compute_letterbox_transform(int source_width, int source_height, int model_width,
                                 int model_height, bool letterbox) -> LetterboxTransform;

/// Converts an observation Frame into a normalized float32 input tensor
/// according to a ModelProfile (layout, color order, resize/letterbox and
/// normalization). Throws ModelProfileError for inconsistent profiles or formats.
auto preprocess_frame(Frame const& frame, ModelProfile const& profile) -> std::vector<float>;

}  // namespace fogrescue::core
