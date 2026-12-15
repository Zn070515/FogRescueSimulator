#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "fogrescue/core/localization.hpp"
#include "fogrescue/core/sensors.hpp"
#include "fogrescue/core/time.hpp"

namespace fogrescue::core {

enum class PixelFormat : std::uint8_t {
    kRgb8 = 1,
    kBgr8 = 2,
    kGray8 = 3,
};

enum class ObservationSource : std::uint8_t {
    kVirtualCamera = 1,
    kScreenCapture = 2,
};

/// Returns channel count for a supported pixel format; throws std::invalid_argument otherwise.
auto pixel_format_channels(PixelFormat pixel_format) -> std::size_t;

/// Immutable observation image frame delivered to competition algorithms.
/// Must not contain ground-truth world state; pixels are immutable after construction.
class Frame
{
   public:
    Frame(std::uint32_t schema_version, std::uint64_t frame_id, std::uint64_t session_generation,
          TimeNs capture_time_ns, TimeNs delivery_time_ns, ObservationSource source, int width,
          int height, PixelFormat pixel_format, std::vector<std::uint8_t> pixels);

    auto schema_version() const noexcept -> std::uint32_t;
    auto frame_id() const noexcept -> std::uint64_t;
    auto session_generation() const noexcept -> std::uint64_t;
    auto capture_time_ns() const noexcept -> TimeNs;
    auto delivery_time_ns() const noexcept -> TimeNs;
    /// Returns a copy with delivery_time_ns updated, sharing the immutable pixel
    /// buffer. Throws std::invalid_argument if the new delivery precedes capture.
    auto with_delivery_time(TimeNs delivery_time_ns) const -> Frame;
    auto source() const noexcept -> ObservationSource;
    auto width() const noexcept -> int;
    auto height() const noexcept -> int;
    auto pixel_format() const noexcept -> PixelFormat;
    auto channels() const noexcept -> std::size_t;
    auto stride() const noexcept -> std::size_t;
    auto data() const noexcept -> const std::uint8_t*;
    auto byte_size() const noexcept -> std::size_t;

    /// True when this frame belongs to the given session generation.
    auto is_current_for(std::uint64_t session_generation) const noexcept -> bool;

   private:
    std::uint32_t schema_version_ = 0;
    std::uint64_t frame_id_ = 0;
    std::uint64_t session_generation_ = 0;
    TimeNs capture_time_ns_ = 0;
    TimeNs delivery_time_ns_ = 0;
    ObservationSource source_ = ObservationSource::kVirtualCamera;
    int width_ = 0;
    int height_ = 0;
    PixelFormat pixel_format_ = PixelFormat::kGray8;
    std::size_t channels_ = 0;
    std::shared_ptr<const std::vector<std::uint8_t>> pixels_;
};

/// Scheduling task class delivered to an algorithm. Legacy camera/sensor
/// callbacks use kObservation (the default). Multi-rate decision/control/
/// emergency tasks are only delivered to algorithms that explicitly accept them.
enum class AlgorithmTaskKind : std::uint8_t {
    kObservation = 1,
    kDecision = 2,
    kControl = 3,
    kEmergency = 4,
};

/// Compliance observation bundle: only observations allowed for algorithms.
/// Does not carry ground truth, hidden labels or full map topology.
struct ObservationBundle
{
    std::uint64_t session_generation = 0;
    /// Runtime-assigned unique task identifier for cross-log task lifecycle
    /// tracing (FRS-46); 0 for hand-built test bundles outside the runtime.
    std::uint64_t task_id = 0;
    AlgorithmTaskKind task_kind = AlgorithmTaskKind::kObservation;
    std::optional<Frame> frame;
    /// Optional sensor observations (synthetic/degraded per sensor config).
    /// Never carry ground-truth entity labels or map topology.
    std::optional<ImuSample> imu;
    std::optional<EncoderSample> encoder;
    std::vector<RangeSensorSample> range_sensors;
    /// Optional independent off-board localization measurement (never ground truth).
    std::optional<LocalizationSample> localization;

    auto has_frame() const noexcept -> bool;
    auto is_current_for(std::uint64_t session_generation) const noexcept -> bool;
};

/// Debug overlay data kept separate from raw observation frames.
struct DebugDetection
{
    std::string label;
    double confidence = 0.0;
    double x_px = 0.0;
    double y_px = 0.0;
    double width_px = 0.0;
    double height_px = 0.0;
};

struct DebugOutput
{
    std::uint64_t source_frame_id = 0;
    std::uint64_t session_generation = 0;
    std::vector<std::string> texts;
    std::vector<DebugDetection> detections;

    auto matches_frame(Frame const& frame) const noexcept -> bool;
};

auto make_debug_output(Frame const& frame) -> DebugOutput;

}  // namespace fogrescue::core
