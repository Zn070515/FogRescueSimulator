#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <stdexcept>
#include <vector>

#include "fogrescue/core/observation.hpp"

namespace fogrescue::core {

/// On-disk pixel payload codec identifier used by FGFS v2 records.
enum class FrameCodec : std::uint8_t {
    kRaw = 0,
    kFrsq = 1,
};

class FrameCodecError : public std::runtime_error
{
   public:
    using std::runtime_error::runtime_error;
};

/// FRSQ ("FogRescue Screen-frame QOI-inspired") lossless codec.
///
/// Designed for the simulator's synthetic renderer / virtual-display /
/// screen-capture frames: large flat color regions (runs), small local color
/// changes (fog/edge/distortion gradients) and occasional high-entropy areas
/// (QR codes, checker textures). It is a compact, dependency-free, per-frame
/// random-access codec inspired by QOI:
///   - 64-entry running color index (hash of pixel)
///   - run-length encoding (1..62 inline; extended 32-bit run opcode for large
///     flat regions)
///   - 2-bit-per-channel small differences
///   - luma-guided differential coding
///   - raw pixel escape for arbitrary colors
/// Works on packed RGB8/BGR8 (3-channel storage order preserved) and GRAY8.
///
/// `frsq_compress` never expands output: it returns nullopt when the compressed
/// stream is not strictly smaller than the raw packed pixel buffer (or when the
/// dimensions/format/buffer are invalid).
/// `frsq_decompress` strictly validates bounds/opcodes/trailing bytes and
/// returns the exact raw packed pixel buffer; throws FrameCodecError otherwise.
auto frsq_compress(std::span<const std::uint8_t> raw, int width, int height, PixelFormat format)
    -> std::optional<std::vector<std::uint8_t>>;

auto frsq_decompress(std::span<const std::uint8_t> encoded, std::size_t raw_bytes, int width,
                     int height, PixelFormat format) -> std::vector<std::uint8_t>;

}  // namespace fogrescue::core
