#pragma once

#include <cstdint>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

namespace fogrescue::video_export {

class PngError : public std::runtime_error
{
   public:
    using std::runtime_error::runtime_error;
};

/// Encode a packed RGB8 image as a valid PNG using uncompressed DEFLATE
/// (stored) blocks. Dependency-free, deterministic and lossless; suitable for
/// self-contained browser previews and poster frames.
auto encode_rgb8_png(int width, int height, std::span<const std::uint8_t> rgb)
    -> std::vector<std::uint8_t>;

/// Standard Base64 (RFC 4648) encoding used for data: URIs.
auto base64_encode(std::span<const std::uint8_t> bytes) -> std::string;

}  // namespace fogrescue::video_export
