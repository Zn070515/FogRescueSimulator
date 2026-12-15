#pragma once

#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>

namespace fogrescue::video_export {

/// Cross-platform pipe to an external ffmpeg process that muxes raw RGB24
/// frames into an H.264/yuv420p MP4 suitable for browsers and common players.
class H264Pipe
{
   public:
    H264Pipe();
    ~H264Pipe();

    H264Pipe(H264Pipe const&) = delete;
    auto operator=(H264Pipe const&) -> H264Pipe& = delete;
    H264Pipe(H264Pipe&& other) noexcept;
    auto operator=(H264Pipe&& other) noexcept -> H264Pipe&;

    /// Start ffmpeg; throws std::runtime_error when the process cannot start.
    static auto start(std::filesystem::path const& ffmpeg, int padded_width, int padded_height,
                      double fps, int crf, std::filesystem::path const& output) -> H264Pipe;

    auto write(std::span<const std::uint8_t> bytes) -> bool;

    /// Flush/close stdin, wait for ffmpeg and return its exit code (0 = success).
    auto finish() -> int;

   private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace fogrescue::video_export
