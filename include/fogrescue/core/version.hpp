#pragma once

#include <string_view>

namespace fogrescue::core {

/// @brief Semantic version string of the simulator build (e.g. "0.1.0").
auto version() noexcept -> std::string_view;

}  // namespace fogrescue::core
