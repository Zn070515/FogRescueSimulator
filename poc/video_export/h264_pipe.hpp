#pragma once

#include <chrono>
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
    /// Writes are queued to a background writer thread; `write_timeout` bounds
    /// how long write() waits for queue space if the child stops consuming.
    static auto start(std::filesystem::path const& ffmpeg, int padded_width, int padded_height,
                      double fps, int crf, std::filesystem::path const& output,
                      std::chrono::milliseconds write_timeout = std::chrono::seconds(30))
        -> H264Pipe;

    auto write(std::span<const std::uint8_t> bytes) -> bool;

    /// Flush/close stdin, wait for ffmpeg (bounded by timeout; a hung child is
    /// terminated and reported as exit code 124) and return its exit code
    /// (0 = success).
    auto finish(std::chrono::milliseconds timeout = std::chrono::seconds(30)) -> int;

   private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace fogrescue::video_export
