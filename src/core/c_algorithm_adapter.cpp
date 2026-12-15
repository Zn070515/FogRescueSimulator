#include "fogrescue/core/c_algorithm_adapter.hpp"

#include <exception>
#include <stdexcept>
#include <string>
#include <utility>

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
}

auto CAlgorithmAdapter::on_init() -> AlgorithmStatus
{
    try {
        return ops_.on_init(ops_.user_data) == FOGRE_ALG_OK ? AlgorithmStatus::kOk
                                                            : AlgorithmStatus::kError;
    } catch (...) {
        return AlgorithmStatus::kError;
    }
}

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

    fogre_observation_view_t view{};
    view.session_generation = observation.session_generation;
    view.has_frame = observation.frame.has_value() ? 1 : 0;
    if (observation.frame) {
        const Frame& frame = *observation.frame;
        view.frame.schema_version = frame.schema_version();
        view.frame.frame_id = frame.frame_id();
        view.frame.session_generation = frame.session_generation();
        view.frame.capture_time_ns = frame.capture_time_ns();
        view.frame.delivery_time_ns = frame.delivery_time_ns();
        view.frame.source = static_cast<int32_t>(frame.source());
        view.frame.pixel_format = static_cast<int32_t>(frame.pixel_format());
        view.frame.width = frame.width();
        view.frame.height = frame.height();
        view.frame.channels = static_cast<uint32_t>(frame.channels());
        view.frame.stride = static_cast<uint32_t>(frame.stride());
        view.frame.data = frame.data();
        view.frame.byte_size = frame.byte_size();
    }

    fogre_command_t command{};
    fogre_debug_sink_t sink{};
    sink.user_data = &collector;
    sink.emit_text = &emit_text_callback;
    sink.emit_detection = &emit_detection_callback;

    fogre_status_t status = FOGRE_ALG_ERROR;
    try {
        status = ops_.on_step(ops_.user_data, &view, sim_time_ns, &command, &sink);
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

auto CAlgorithmAdapter::on_reset() -> void
{
    if (ops_.on_reset != nullptr) {
        try {
            ops_.on_reset(ops_.user_data);
        } catch (...) {
            // C callbacks must not propagate exceptions into the runtime.
        }
    }
}

auto CAlgorithmAdapter::on_shutdown() -> void
{
    if (ops_.on_shutdown != nullptr) {
        try {
            ops_.on_shutdown(ops_.user_data);
        } catch (...) {
            // C callbacks must not propagate exceptions into the runtime.
        }
    }
}

auto CAlgorithmAdapter::ops() const noexcept -> fogre_algorithm_ops_t const&
{
    return ops_;
}

}  // namespace fogrescue::core
