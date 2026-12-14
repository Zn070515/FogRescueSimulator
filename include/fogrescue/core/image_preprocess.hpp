#pragma once

#include <vector>

#include "fogrescue/core/model_profile.hpp"
#include "fogrescue/core/observation.hpp"

namespace fogrescue::core {

/// Converts an observation Frame into a normalized float32 input tensor
/// according to a ModelProfile (layout, color order, resize and normalization).
/// Throws ModelProfileError for inconsistent profiles or unsupported formats.
auto preprocess_frame(Frame const& frame, ModelProfile const& profile) -> std::vector<float>;

}  // namespace fogrescue::core
