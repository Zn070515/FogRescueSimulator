#include "fogrescue/core/c_algorithm_adapter.hpp"

#include <exception>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace fogrescue::core {
namespace {

static_assert(static_cast<int>(SteeringKind::kFrontWheelRad) == FOGRE_STEERING_FRONT_WHEEL_RAD);
static_assert(static_cast<int>(SteeringKind::kYawRateRadPerS) == FOGRE_STEERING_YAW_RATE_RAD_S);
static_assert(static_cast<int>(SteeringKind::kServoShafRad) == FOGRE_STEERING_SERVO_SHAFT_RAD);
static_assert(static_cast<int>(PixelFormat::kRgb8) == FOGRE_PIXEL_RGB8);
static_assert(static_cast<int>(PixelFormat::kBgr8) == FOGRE_PIXEL_BGR8);
static_assert(static_cast<int>(PixelFormat::kGray8) == FOGRE_PIXEL_GRAY8);
static_assert(static_cast<int>(ObservationSource::kVirtualCamera) == FOGRE_SOURCE_VIRTUAL_CAMERA);
static_assert(static_cast<int>(ObservationSource::kScreenCapture) == FOGRE_SOURCE_SCREEN_CAPTURE);
static_assert(static_cast<int>(RangeSensorKind::kRadar) == FOGRE_RANGE_SENSOR_RADAR);
static_assert(static_cast<int>(RangeSensorKind::kTof) == FOGRE_RANGE_SENSOR_TOF);
static_assert(static_cast<int>(AlgorithmTaskKind::kObservation) == FOGRE_TASK_OBSERVATION);
static_assert(static_cast<int>(AlgorithmTaskKind::kDecision) == FOGRE_TASK_DECISION);
static_assert(static_cast<int>(AlgorithmTaskKind::kControl) == FOGRE_TASK_CONTROL);
static_assert(static_cast<int>(AlgorithmTaskKind::kEmergency) == FOGRE_TASK_EMERGENCY);

constexpr std::size_t kMaxDebugTextsPerStep = 256U;
constexpr std::size_t kMaxDebugDetectionsPerStep = 1024U;
constexpr std::size_t kMaxDebugStringBytes = 1024U;

auto bounded_string(char const* value) -> std::string
{
    if (value == nullptr) {
        return {};
    }
    std::size_t length = 0;
    while (length < kMaxDebugStringBytes && value[length] != '\0') {
        ++length;
    }
    return std::string(value, length);
}

struct DebugCollector
{
    DebugOutput output;
};

// These callbacks are invoked by external C plugins through the C ABI. They
// are noexcept and swallow allocation failures so a C++ exception can never
// unwind across the C ABI boundary back into plugin code.
void emit_text_callback(void* user_data, const char* text_utf8) noexcept
{
    try {
        if (user_data == nullptr) {
            return;
        }
        auto* collector = static_cast<DebugCollector*>(user_data);
        if (collector->output.texts.size() >= kMaxDebugTextsPerStep) {
            return;
        }
        collector->output.texts.emplace_back(bounded_string(text_utf8));
    } catch (...) {
    }
}

void emit_detection_callback(void* user_data, const char* label_utf8, double confidence,
                             double x_px, double y_px, double width_px, double height_px) noexcept
{
    try {
        if (user_data == nullptr) {
            return;
        }
        auto* collector = static_cast<DebugCollector*>(user_data);
        if (collector->output.detections.size() >= kMaxDebugDetectionsPerStep) {
            return;
        }
        DebugDetection detection;
        detection.label = bounded_string(label_utf8);
        detection.confidence = confidence;
        detection.x_px = x_px;
        detection.y_px = y_px;
        detection.width_px = width_px;
        detection.height_px = height_px;
        collector->output.detections.push_back(std::move(detection));
    } catch (...) {
    }
}

}  // namespace

CAlgorithmAdapter::CAlgorithmAdapter(fogre_algorithm_ops_t ops)
{
    if (ops.struct_size != sizeof(fogre_algorithm_ops_t)) {
        throw std::invalid_argument("C algorithm ops struct_size mismatch");
    }
    if (ops.abi_version != FOGRE_ALGORITHM_ABI_VERSION) {
        throw std::invalid_argument("unsupported C algorithm ABI version");
    }
    if (ops.on_init == nullptr || ops.on_step == nullptr) {
        throw std::invalid_argument("C algorithm requires on_init and on_step callbacks");
    }
    ops_ = ops;
    is_v2_ = false;
}

CAlgorithmAdapter::CAlgorithmAdapter(fogre_algorithm_ops_v2_t ops)
{
    if (ops.struct_size != sizeof(fogre_algorithm_ops_v2_t)) {
        throw std::invalid_argument("C algorithm v2 ops struct_size mismatch");
    }
    if (ops.abi_version != FOGRE_ALGORITHM_ABI_VERSION_V2) {
        throw std::invalid_argument("unsupported C algorithm ABI version");
    }
    if (ops.on_init == nullptr || ops.on_step == nullptr) {
        throw std::invalid_argument("C algorithm requires on_init and on_step callbacks");
    }
    ops_v2_ = ops;
    is_v2_ = true;
}

CAlgorithmAdapter::CAlgorithmAdapter(fogre_algorithm_ops_v3_t ops)
{
    if (ops.struct_size != sizeof(fogre_algorithm_ops_v3_t)) {
        throw std::invalid_argument("C algorithm v3 ops struct_size mismatch");
    }
    if (ops.abi_version != FOGRE_ALGORITHM_ABI_VERSION_V3) {
        throw std::invalid_argument("unsupported C algorithm ABI version");
    }
    if (ops.on_init == nullptr || ops.on_step == nullptr) {
        throw std::invalid_argument("C algorithm requires on_init and on_step callbacks");
    }
    if (ops.reserved != 0U) {
        throw std::invalid_argument("C algorithm v3 reserved field must be zero");
    }
    if ((ops.accepted_task_kinds & ~static_cast<std::uint32_t>(FOGRE_TASK_KIND_BIT_ALL)) != 0U) {
        throw std::invalid_argument("C algorithm v3 accepted_task_kinds has unknown bits");
    }
    if ((ops.accepted_task_kinds & FOGRE_TASK_KIND_BIT_OBSERVATION) == 0U) {
        throw std::invalid_argument("C algorithm v3 accepted_task_kinds must include OBSERVATION");
    }
    ops_v3_ = ops;
    is_v3_ = true;
}

auto CAlgorithmAdapter::on_init() -> AlgorithmStatus
{
    fogre_status_t (*callback)(void*) = nullptr;
    void* user_data = nullptr;
    if (is_v3_) {
        callback = ops_v3_.on_init;
        user_data = ops_v3_.user_data;
    } else if (is_v2_) {
        callback = ops_v2_.on_init;
        user_data = ops_v2_.user_data;
    } else {
        callback = ops_.on_init;
        user_data = ops_.user_data;
    }
    try {
        return callback(user_data) == FOGRE_ALG_OK ? AlgorithmStatus::kOk : AlgorithmStatus::kError;
    } catch (...) {
        return AlgorithmStatus::kError;
    }
}

auto CAlgorithmAdapter::accepts_task_kind(AlgorithmTaskKind kind) const noexcept -> bool
{
    if (!is_v3_) {
        return kind == AlgorithmTaskKind::kObservation;
    }
    std::uint32_t bit = 0U;
    switch (kind) {
        case AlgorithmTaskKind::kObservation:
            bit = FOGRE_TASK_KIND_BIT_OBSERVATION;
            break;
        case AlgorithmTaskKind::kDecision:
            bit = FOGRE_TASK_KIND_BIT_DECISION;
            break;
        case AlgorithmTaskKind::kControl:
            bit = FOGRE_TASK_KIND_BIT_CONTROL;
            break;
        case AlgorithmTaskKind::kEmergency:
            bit = FOGRE_TASK_KIND_BIT_EMERGENCY;
            break;
    }
    return bit != 0U && (ops_v3_.accepted_task_kinds & bit) != 0U;
}

namespace {

void fill_frame_view(Frame const& frame, fogre_frame_view_t& out)
{
    out.schema_version = frame.schema_version();
    out.frame_id = frame.frame_id();
    out.session_generation = frame.session_generation();
    out.capture_time_ns = frame.capture_time_ns();
    out.delivery_time_ns = frame.delivery_time_ns();
    out.source = static_cast<int32_t>(frame.source());
    out.pixel_format = static_cast<int32_t>(frame.pixel_format());
    out.width = frame.width();
    out.height = frame.height();
    out.channels = static_cast<uint32_t>(frame.channels());
    out.stride = static_cast<uint32_t>(frame.stride());
    out.data = frame.data();
    out.byte_size = frame.byte_size();
}

// Fills the common frame/sensor fields shared by v2 and v3 observation views.
// Storage vectors must outlive the plugin callback that receives pointers into them.
template <typename View>
void fill_observation_fields(ObservationBundle const& observation, View& view,
                             std::vector<std::vector<fogre_range_detection_t>>& detection_storage,
                             std::vector<fogre_range_sensor_sample_t>& range_views)
{
    view.session_generation = observation.session_generation;
    view.has_frame = observation.frame.has_value() ? 1 : 0;
    if (observation.frame) {
        fill_frame_view(*observation.frame, view.frame);
    }
    view.has_imu = observation.imu.has_value() ? 1 : 0;
    if (observation.imu) {
        const ImuSample& sample = *observation.imu;
        view.imu.valid = sample.valid ? 1 : 0;
        view.imu.sample_time_ns = sample.sample_time_ns;
        view.imu.delivery_time_ns = sample.delivery_time_ns;
        view.imu.accel_forward_mps2 = sample.accel_forward_mps2;
        view.imu.accel_left_mps2 = sample.accel_left_mps2;
        view.imu.accel_up_mps2 = sample.accel_up_mps2;
        view.imu.gyro_yaw_radps = sample.gyro_yaw_radps;
    }
    view.has_encoder = observation.encoder.has_value() ? 1 : 0;
    if (observation.encoder) {
        const EncoderSample& sample = *observation.encoder;
        view.encoder.valid = sample.valid ? 1 : 0;
        view.encoder.sample_time_ns = sample.sample_time_ns;
        view.encoder.delivery_time_ns = sample.delivery_time_ns;
        view.encoder.left_distance_m = sample.left_distance_m;
        view.encoder.right_distance_m = sample.right_distance_m;
        view.encoder.left_speed_mps = sample.left_speed_mps;
        view.encoder.right_speed_mps = sample.right_speed_mps;
        view.encoder.left_ticks = sample.left_ticks;
        view.encoder.right_ticks = sample.right_ticks;
    }
    detection_storage.clear();
    detection_storage.reserve(observation.range_sensors.size());
    for (auto const& sample : observation.range_sensors) {
        std::vector<fogre_range_detection_t> detections;
        detections.reserve(sample.detections.size());
        for (auto const& detection : sample.detections) {
            detections.push_back(fogre_range_detection_t{detection.range_m, detection.bearing_rad});
        }
        detection_storage.push_back(std::move(detections));
    }
    range_views.clear();
    range_views.reserve(observation.range_sensors.size());
    for (std::size_t i = 0; i < observation.range_sensors.size(); ++i) {
        const RangeSensorSample& sample = observation.range_sensors[i];
        fogre_range_sensor_sample_t range_view{};
        range_view.kind = static_cast<int32_t>(sample.kind);
        range_view.valid = sample.valid ? 1 : 0;
        range_view.sample_time_ns = sample.sample_time_ns;
        range_view.delivery_time_ns = sample.delivery_time_ns;
        range_view.sensor_id = sample.sensor_id.c_str();
        range_view.detections =
            detection_storage[i].empty() ? nullptr : detection_storage[i].data();
        range_view.detection_count = detection_storage[i].size();
        range_views.push_back(range_view);
    }
    view.range_sensor_count = range_views.size();
    view.range_sensors = range_views.empty() ? nullptr : range_views.data();
}

auto finish_command_result(fogre_command_t const& command, AlgorithmResult& result,
                           DebugCollector& collector) -> AlgorithmResult
{
    if (command.has_command != 0) {
        SteeringKind kind = SteeringKind::kFrontWheelRad;
        switch (command.steering_kind) {
            case FOGRE_STEERING_FRONT_WHEEL_RAD:
                kind = SteeringKind::kFrontWheelRad;
                break;
            case FOGRE_STEERING_YAW_RATE_RAD_S:
                kind = SteeringKind::kYawRateRadPerS;
                break;
            case FOGRE_STEERING_SERVO_SHAFT_RAD:
                kind = SteeringKind::kServoShafRad;
                break;
            default:
                result.status = AlgorithmStatus::kError;
                collector.output.texts.push_back("C algorithm returned invalid steering kind");
                result.debug = std::move(collector.output);
                return result;
        }
        AlgorithmCommandIntent intent;
        intent.speed_mps = command.speed_mps;
        intent.steering_kind = kind;
        intent.steering_value = command.steering_value;
        result.command = intent;
    }
    result.status = AlgorithmStatus::kOk;
    result.debug = std::move(collector.output);
    return result;
}

}  // namespace

auto CAlgorithmAdapter::on_step(ObservationBundle const& observation, TimeNs sim_time_ns)
    -> AlgorithmResult
{
    AlgorithmResult result;
    DebugCollector collector;
    if (observation.frame) {
        collector.output = make_debug_output(*observation.frame);
    } else {
        collector.output.session_generation = observation.session_generation;
    }

    fogre_command_t command{};
    fogre_debug_sink_t sink{};
    sink.user_data = &collector;
    sink.emit_text = &emit_text_callback;
    sink.emit_detection = &emit_detection_callback;

    fogre_status_t status = FOGRE_ALG_ERROR;
    try {
        if (is_v3_) {
            fogre_observation_view_v3_t view{};
            std::vector<std::vector<fogre_range_detection_t>> detection_storage;
            std::vector<fogre_range_sensor_sample_t> range_views;
            fill_observation_fields(observation, view, detection_storage, range_views);
            view.task_kind = static_cast<int32_t>(observation.task_kind);
            view.reserved = 0;
            status = ops_v3_.on_step(ops_v3_.user_data, &view, sim_time_ns, &command, &sink);
        } else if (is_v2_) {
            fogre_observation_view_v2_t view{};
            std::vector<std::vector<fogre_range_detection_t>> detection_storage;
            std::vector<fogre_range_sensor_sample_t> range_views;
            fill_observation_fields(observation, view, detection_storage, range_views);
            status = ops_v2_.on_step(ops_v2_.user_data, &view, sim_time_ns, &command, &sink);
        } else {
            fogre_observation_view_t view{};
            view.session_generation = observation.session_generation;
            view.has_frame = observation.frame.has_value() ? 1 : 0;
            if (observation.frame) {
                fill_frame_view(*observation.frame, view.frame);
            }
            status = ops_.on_step(ops_.user_data, &view, sim_time_ns, &command, &sink);
        }
    } catch (std::exception const& error) {
        result.status = AlgorithmStatus::kError;
        collector.output.texts.push_back(std::string("C algorithm exception: ") + error.what());
        result.debug = std::move(collector.output);
        return result;
    } catch (...) {
        result.status = AlgorithmStatus::kError;
        collector.output.texts.push_back("C algorithm exception: unknown");
        result.debug = std::move(collector.output);
        return result;
    }

    if (status != FOGRE_ALG_OK) {
        result.status = AlgorithmStatus::kError;
        result.debug = std::move(collector.output);
        return result;
    }
    return finish_command_result(command, result, collector);
}

auto CAlgorithmAdapter::on_reset() -> void
{
    void (*callback)(void*) = nullptr;
    void* user_data = nullptr;

    if (is_v3_) {
        callback = ops_v3_.on_reset;
        user_data = ops_v3_.user_data;
    } else if (is_v2_) {
        callback = ops_v2_.on_reset;
        user_data = ops_v2_.user_data;
    } else {
        callback = ops_.on_reset;
        user_data = ops_.user_data;
    }
    if (callback != nullptr) {
        try {
            callback(user_data);
        } catch (...) {
            // C callbacks must not propagate exceptions into the runtime.
        }
    }
}

auto CAlgorithmAdapter::on_shutdown() -> void
{
    void (*callback)(void*) = nullptr;
    void* user_data = nullptr;

    if (is_v3_) {
        callback = ops_v3_.on_shutdown;
        user_data = ops_v3_.user_data;
    } else if (is_v2_) {
        callback = ops_v2_.on_shutdown;
        user_data = ops_v2_.user_data;
    } else {
        callback = ops_.on_shutdown;
        user_data = ops_.user_data;
    }
    if (callback != nullptr) {
        try {
            callback(user_data);
        } catch (...) {
            // C callbacks must not propagate exceptions into the runtime.
        }
    }
}

auto CAlgorithmAdapter::ops() const noexcept -> fogre_algorithm_ops_t const&
{
    return ops_;
}

auto CAlgorithmAdapter::ops_v2() const noexcept -> fogre_algorithm_ops_v2_t const&
{
    return ops_v2_;
}

auto CAlgorithmAdapter::ops_v3() const noexcept -> fogre_algorithm_ops_v3_t const&
{
    return ops_v3_;
}

auto CAlgorithmAdapter::is_v2() const noexcept -> bool
{
    return is_v2_;
}

auto CAlgorithmAdapter::is_v3() const noexcept -> bool
{
    return is_v3_;
}

}  // namespace fogrescue::core
