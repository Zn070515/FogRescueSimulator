#pragma once

#include <cstddef>
#include <limits>
#include <stdexcept>
#include <string>

namespace fogrescue::core {

/// Checked size_t multiplication for image/tensor byte-size computations.
/// Throws std::overflow_error instead of silently wrapping for huge dimensions.
inline auto checked_mul_size(std::size_t left, std::size_t right, char const* what) -> std::size_t
{
    if (left != 0U && right > std::numeric_limits<std::size_t>::max() / left) {
        throw std::overflow_error(std::string(what) + " size overflow");
    }
    return left * right;
}

/// Returns width * height * channels after validating positive dimensions and
/// checking for size_t overflow.
inline auto checked_pixel_bytes(int width, int height, std::size_t channels, char const* what)
    -> std::size_t
{
    if (width <= 0 || height <= 0 || channels == 0U) {
        throw std::invalid_argument(std::string(what) + " dimensions/channels must be positive");
    }
    const std::size_t pixels =
        checked_mul_size(static_cast<std::size_t>(width), static_cast<std::size_t>(height), what);
    return checked_mul_size(pixels, channels, what);
}

}  // namespace fogrescue::core
