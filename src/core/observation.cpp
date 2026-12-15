#include "fogrescue/core/observation.hpp"

#include <stdexcept>
#include <utility>

#include "fogrescue/core/checked_math.hpp"

namespace fogrescue::core {

auto pixel_format_channels(PixelFormat pixel_format) -> std::size_t
{
    switch (pixel_format) {
        case PixelFormat::kRgb8:
        case PixelFormat::kBgr8:
            return 3;
        case PixelFormat::kGray8:
            return 1;
    }
    throw std::invalid_argument("unsupported pixel format");
}

Frame::Frame(std::uint32_t schema_version, std::uint64_t frame_id, std::uint64_t session_generation,
             TimeNs capture_time_ns, TimeNs delivery_time_ns, ObservationSource source, int width,
             int height, PixelFormat pixel_format, std::vector<std::uint8_t> pixels)
    : schema_version_(schema_version),
      frame_id_(frame_id),
      session_generation_(session_generation),
      capture_time_ns_(capture_time_ns),
      delivery_time_ns_(delivery_time_ns),
      source_(source),
      width_(width),
      height_(height),
      pixel_format_(pixel_format),
      channels_(pixel_format_channels(pixel_format))
{
    if (schema_version_ == 0) {
        throw std::invalid_argument("frame schema version must be positive");
    }
    if (width_ <= 0 || height_ <= 0) {
        throw std::invalid_argument("frame width and height must be positive");
    }
    if (delivery_time_ns_ < capture_time_ns_) {
        throw std::invalid_argument("frame delivery time must not precede capture time");
    }
    const auto expected_size = checked_pixel_bytes(width_, height_, channels_, "frame");
    if (pixels.size() != expected_size) {
        throw std::invalid_argument("frame pixel buffer size does not match dimensions/format");
    }
    pixels_ = std::make_shared<const std::vector<std::uint8_t>>(std::move(pixels));
}

auto Frame::schema_version() const noexcept -> std::uint32_t
{
    return schema_version_;
}

auto Frame::frame_id() const noexcept -> std::uint64_t
{
    return frame_id_;
}

auto Frame::session_generation() const noexcept -> std::uint64_t
{
    return session_generation_;
}

auto Frame::capture_time_ns() const noexcept -> TimeNs
{
    return capture_time_ns_;
}

auto Frame::delivery_time_ns() const noexcept -> TimeNs
{
    return delivery_time_ns_;
}

auto Frame::with_delivery_time(TimeNs delivery_time_ns) const -> Frame
{
    if (delivery_time_ns < capture_time_ns_) {
        throw std::invalid_argument("frame delivery time must not precede capture time");
    }
    Frame copy = *this;
    copy.delivery_time_ns_ = delivery_time_ns;
    return copy;
}

auto Frame::source() const noexcept -> ObservationSource
{
    return source_;
}

auto Frame::width() const noexcept -> int
{
    return width_;
}

auto Frame::height() const noexcept -> int
{
    return height_;
}

auto Frame::pixel_format() const noexcept -> PixelFormat
{
    return pixel_format_;
}

auto Frame::channels() const noexcept -> std::size_t
{
    return channels_;
}

auto Frame::stride() const noexcept -> std::size_t
{
    return static_cast<std::size_t>(width_) * channels_;
}

auto Frame::data() const noexcept -> const std::uint8_t*
{
    return pixels_ ? pixels_->data() : nullptr;
}

auto Frame::byte_size() const noexcept -> std::size_t
{
    return pixels_ ? pixels_->size() : 0;
}

auto Frame::is_current_for(std::uint64_t session_generation) const noexcept -> bool
{
    return session_generation_ == session_generation;
}

auto ObservationBundle::has_frame() const noexcept -> bool
{
    return frame.has_value();
}

auto ObservationBundle::is_current_for(std::uint64_t generation) const noexcept -> bool
{
    if (session_generation != generation) {
        return false;
    }
    if (frame && !frame->is_current_for(generation)) {
        return false;
    }
    return true;
}

auto DebugOutput::matches_frame(Frame const& frame) const noexcept -> bool
{
    return source_frame_id == frame.frame_id() && session_generation == frame.session_generation();
}

auto make_debug_output(Frame const& frame) -> DebugOutput
{
    DebugOutput out;
    out.source_frame_id = frame.frame_id();
    out.session_generation = frame.session_generation();
    return out;
}

}  // namespace fogrescue::core
