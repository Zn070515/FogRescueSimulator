// W3 algorithm integration: stable C ABI adapter over IAlgorithm with observation-only
// input, command/debug bridging, lifecycle, exception isolation and runtime integration.
#include <cstdint>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "check.hpp"
#include "fogrescue/c_api/fogrescue_algorithm.h"
#include "fogrescue/core/c_algorithm_adapter.hpp"

using fogrescue::core::AlgorithmStatus;
using fogrescue::core::AlgorithmTaskKind;
using fogrescue::core::CAlgorithmAdapter;
using fogrescue::core::Frame;
using fogrescue::core::ObservationBundle;
using fogrescue::core::ObservationSource;
using fogrescue::core::PixelFormat;
using fogrescue::core::RuntimeConfig;
using fogrescue::core::SceneDefinition;
using fogrescue::core::SimulationRuntime;
using fogrescue::core::SteeringKind;

namespace {

template <typename Fn>
bool throws_invalid_argument(Fn&& fn)
{
    try {
        fn();
        return false;
    } catch (std::invalid_argument const&) {
        return true;
    } catch (...) {
        return false;
    }
}

struct CAlgState
{
    int init_count = 0;
    int reset_count = 0;
    int shutdown_count = 0;
    int step_count = 0;
    int has_command = 1;
    int has_frame_last = 0;
    std::uint64_t last_frame_id = 0;
    std::uint64_t last_generation = 0;
    std::int64_t last_sim_time = 0;
    int last_width = 0;
    int last_height = 0;
    int last_format = 0;
    int last_source = 0;
    std::uint32_t last_channels = 0;
    std::uint32_t last_stride = 0;
    std::size_t last_byte_size = 0;
    std::uint8_t first_pixel = 0;
};

fogre_status_t c_on_init(void* user_data)
{
    auto* state = static_cast<CAlgState*>(user_data);
    ++state->init_count;
    return FOGRE_ALG_OK;
}

fogre_status_t c_on_step(void* user_data, fogre_observation_view_t const* observation,
                         std::int64_t sim_time_ns, fogre_command_t* out_command,
                         fogre_debug_sink_t* debug_sink)
{
    auto* state = static_cast<CAlgState*>(user_data);
    ++state->step_count;
    state->last_sim_time = sim_time_ns;
    state->last_generation = observation->session_generation;
    state->has_frame_last = observation->has_frame;
    if (observation->has_frame != 0) {
        state->last_frame_id = observation->frame.frame_id;
        state->last_width = observation->frame.width;
        state->last_height = observation->frame.height;
        state->last_format = observation->frame.pixel_format;
        state->last_source = observation->frame.source;
        state->last_channels = observation->frame.channels;
        state->last_stride = observation->frame.stride;
        state->last_byte_size = observation->frame.byte_size;
        if (observation->frame.data != nullptr) {
            state->first_pixel = observation->frame.data[0];
        }
    }
    if (debug_sink != nullptr && debug_sink->emit_text != nullptr) {
        debug_sink->emit_text(debug_sink->user_data, "c:step");
    }
    if (debug_sink != nullptr && debug_sink->emit_detection != nullptr) {
        debug_sink->emit_detection(debug_sink->user_data, "c_obj", 0.75, 1.5, 2.5, 3.0, 4.0);
    }
    out_command->has_command = state->has_command;
    out_command->speed_mps = 0.75;
    out_command->steering_kind = FOGRE_STEERING_YAW_RATE_RAD_S;
    out_command->steering_value = -0.1;
    return FOGRE_ALG_OK;
}

fogre_status_t c_on_step_error(void*, fogre_observation_view_t const*, std::int64_t,
                               fogre_command_t*, fogre_debug_sink_t*)
{
    return FOGRE_ALG_ERROR;
}

fogre_status_t c_on_step_bad_kind(void*, fogre_observation_view_t const*, std::int64_t,
                                  fogre_command_t* command, fogre_debug_sink_t*)
{
    command->has_command = 1;
    command->speed_mps = 1.0;
    command->steering_kind = 99;
    command->steering_value = 0.0;
    return FOGRE_ALG_OK;
}

fogre_status_t c_on_step_flood(void*, fogre_observation_view_t const*, std::int64_t,
                               fogre_command_t* command, fogre_debug_sink_t* sink)
{
    command->has_command = 0;
    std::string long_text(2048, 'x');
    for (int i = 0; i < 1200; ++i) {
        sink->emit_text(sink->user_data, long_text.c_str());
        sink->emit_detection(sink->user_data, long_text.c_str(), 0.5, 0.0, 0.0, 1.0, 1.0);
    }
    return FOGRE_ALG_OK;
}

fogre_status_t c_on_step_throw(void*, fogre_observation_view_t const*, std::int64_t,
                               fogre_command_t*, fogre_debug_sink_t*)
{
    throw std::runtime_error("c boom");
}

void c_on_reset(void* user_data)
{
    ++static_cast<CAlgState*>(user_data)->reset_count;
}

void c_on_shutdown(void* user_data)
{
    ++static_cast<CAlgState*>(user_data)->shutdown_count;
}

fogre_algorithm_ops_t make_ops(CAlgState* state)
{
    fogre_algorithm_ops_t ops{};
    ops.struct_size = sizeof(ops);
    ops.abi_version = FOGRE_ALGORITHM_ABI_VERSION;
    ops.user_data = state;
    ops.on_init = c_on_init;
    ops.on_step = c_on_step;
    ops.on_reset = c_on_reset;
    ops.on_shutdown = c_on_shutdown;
    return ops;
}

struct CAlgV2State
{
    int init_count = 0;
    int reset_count = 0;
    int shutdown_count = 0;
    int step_count = 0;
    int has_frame = 0;
    int has_imu = 0;
    int has_encoder = 0;
    std::size_t range_count = 0;
    std::string sensor_id;
    int range_kind = 0;
    int range_valid = 0;
    double detection_range = 0.0;
    std::int64_t imu_sample_time = 0;
    std::int64_t encoder_ticks = 0;
};

fogre_status_t c_v2_on_init(void* user_data)
{
    ++static_cast<CAlgV2State*>(user_data)->init_count;
    return FOGRE_ALG_OK;
}

fogre_status_t c_v2_on_step(void* user_data, fogre_observation_view_v2_t const* observation,
                            std::int64_t, fogre_command_t* command, fogre_debug_sink_t* sink)
{
    auto* state = static_cast<CAlgV2State*>(user_data);
    ++state->step_count;
    state->has_frame = observation->has_frame;
    state->has_imu = observation->has_imu;
    state->has_encoder = observation->has_encoder;
    state->range_count = observation->range_sensor_count;
    if (observation->has_imu != 0) {
        state->imu_sample_time = observation->imu.sample_time_ns;
    }
    if (observation->has_encoder != 0) {
        state->encoder_ticks = observation->encoder.left_ticks;
    }
    if (observation->range_sensor_count > 0 && observation->range_sensors != nullptr) {
        const fogre_range_sensor_sample_t& range = observation->range_sensors[0];
        state->sensor_id = range.sensor_id != nullptr ? range.sensor_id : "";
        state->range_kind = range.kind;
        state->range_valid = range.valid;
        if (range.detection_count > 0 && range.detections != nullptr) {
            state->detection_range = range.detections[0].range_m;
        }
    }
    if (sink != nullptr && sink->emit_text != nullptr) {
        sink->emit_text(sink->user_data, "c_v2:step");
    }
    command->has_command = 1;
    command->speed_mps = 0.3;
    command->steering_kind = FOGRE_STEERING_FRONT_WHEEL_RAD;
    command->steering_value = 0.2;
    return FOGRE_ALG_OK;
}

void c_v2_on_reset(void* user_data)
{
    ++static_cast<CAlgV2State*>(user_data)->reset_count;
}

void c_v2_on_shutdown(void* user_data)
{
    ++static_cast<CAlgV2State*>(user_data)->shutdown_count;
}

fogre_algorithm_ops_v2_t make_ops_v2(CAlgV2State* state)
{
    fogre_algorithm_ops_v2_t ops{};
    ops.struct_size = sizeof(ops);
    ops.abi_version = FOGRE_ALGORITHM_ABI_VERSION_V2;
    ops.user_data = state;
    ops.on_init = c_v2_on_init;
    ops.on_step = c_v2_on_step;
    ops.on_reset = c_v2_on_reset;
    ops.on_shutdown = c_v2_on_shutdown;
    return ops;
}

struct CAlgV3State
{
    int init_count = 0;
    int reset_count = 0;
    int shutdown_count = 0;
    int step_count = 0;
    int last_task = 0;
    int has_frame = 0;
    int has_imu = 0;
    std::size_t range_count = 0;
};

fogre_status_t c_v3_on_init(void* user_data)
{
    ++static_cast<CAlgV3State*>(user_data)->init_count;
    return FOGRE_ALG_OK;
}

fogre_status_t c_v3_on_step(void* user_data, fogre_observation_view_v3_t const* observation,
                            std::int64_t, fogre_command_t* command, fogre_debug_sink_t* sink)
{
    auto* state = static_cast<CAlgV3State*>(user_data);
    ++state->step_count;
    state->last_task = observation->task_kind;
    state->has_frame = observation->has_frame;
    state->has_imu = observation->has_imu;
    state->range_count = observation->range_sensor_count;
    if (sink != nullptr && sink->emit_text != nullptr) {
        sink->emit_text(sink->user_data, "c_v3:task");
    }
    command->has_command = 1;
    command->speed_mps = 0.1 * static_cast<double>(observation->task_kind);
    command->steering_kind = FOGRE_STEERING_FRONT_WHEEL_RAD;
    command->steering_value = -0.01 * static_cast<double>(observation->task_kind);
    return FOGRE_ALG_OK;
}

void c_v3_on_reset(void* user_data)
{
    ++static_cast<CAlgV3State*>(user_data)->reset_count;
}

void c_v3_on_shutdown(void* user_data)
{
    auto* state = static_cast<CAlgV3State*>(user_data);
    ++state->shutdown_count;
}

fogre_algorithm_ops_v3_t make_ops_v3(CAlgV3State* state, std::uint32_t accepted_mask)
{
    fogre_algorithm_ops_v3_t ops{};
    ops.struct_size = sizeof(ops);
    ops.abi_version = FOGRE_ALGORITHM_ABI_VERSION_V3;
    ops.user_data = state;
    ops.accepted_task_kinds = accepted_mask;
    ops.reserved = 0U;
    ops.on_init = c_v3_on_init;
    ops.on_step = c_v3_on_step;
    ops.on_reset = c_v3_on_reset;
    ops.on_shutdown = c_v3_on_shutdown;
    return ops;
}

}  // namespace

int main()
{
    // Validation of ABI struct and required callbacks.
    FOGRE_CHECK(throws_invalid_argument([] {
        fogre_algorithm_ops_t ops{};
        CAlgorithmAdapter bad(ops);
    }));
    FOGRE_CHECK(throws_invalid_argument([] {
        CAlgState state;
        auto ops = make_ops(&state);
        ops.abi_version = FOGRE_ALGORITHM_ABI_VERSION + 1;
        CAlgorithmAdapter bad(ops);
    }));
    FOGRE_CHECK(throws_invalid_argument([] {
        CAlgState state;
        auto ops = make_ops(&state);
        ops.struct_size = sizeof(ops) - 1;
        CAlgorithmAdapter bad(ops);
    }));
    FOGRE_CHECK(throws_invalid_argument([] {
        CAlgState state;
        auto ops = make_ops(&state);
        ops.on_init = nullptr;
        CAlgorithmAdapter bad(ops);
    }));
    FOGRE_CHECK(throws_invalid_argument([] {
        CAlgState state;
        auto ops = make_ops(&state);
        ops.on_step = nullptr;
        CAlgorithmAdapter bad(ops);
    }));

    // Direct adapter call: observation view translation, command and debug bridge.
    {
        CAlgState state;
        fogre_algorithm_ops_t ops = make_ops(&state);
        CAlgorithmAdapter adapter(ops);
        FOGRE_CHECK(adapter.accepts_task_kind(AlgorithmTaskKind::kObservation));
        FOGRE_CHECK(!adapter.accepts_task_kind(AlgorithmTaskKind::kDecision));
        FOGRE_CHECK(!adapter.accepts_task_kind(AlgorithmTaskKind::kControl));
        FOGRE_CHECK(!adapter.accepts_task_kind(AlgorithmTaskKind::kEmergency));
        FOGRE_CHECK(adapter.on_init() == AlgorithmStatus::kOk);
        FOGRE_CHECK(state.init_count == 1);

        std::vector<std::uint8_t> pixels{1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12};
        Frame frame(1, 42, 7, 1000, 2000, ObservationSource::kScreenCapture, 2, 2,
                    PixelFormat::kBgr8, pixels);
        ObservationBundle bundle;
        bundle.session_generation = 7;
        bundle.frame = frame;

        auto result = adapter.on_step(bundle, 555);
        FOGRE_CHECK(result.status == AlgorithmStatus::kOk);
        FOGRE_CHECK(state.step_count == 1);
        FOGRE_CHECK(state.last_sim_time == 555);
        FOGRE_CHECK(state.last_generation == 7);
        FOGRE_CHECK(state.has_frame_last == 1);
        FOGRE_CHECK(state.last_frame_id == 42);
        FOGRE_CHECK(state.last_width == 2);
        FOGRE_CHECK(state.last_height == 2);
        FOGRE_CHECK(state.last_format == FOGRE_PIXEL_BGR8);
        FOGRE_CHECK(state.last_source == FOGRE_SOURCE_SCREEN_CAPTURE);
        FOGRE_CHECK(state.last_channels == 3);
        FOGRE_CHECK(state.last_stride == 6);
        FOGRE_CHECK(state.last_byte_size == 12);
        FOGRE_CHECK(state.first_pixel == 1);

        FOGRE_CHECK(result.command.has_value());
        if (result.command) {
            FOGRE_CHECK(result.command->speed_mps == 0.75);
            FOGRE_CHECK(result.command->steering_kind == SteeringKind::kYawRateRadPerS);
            FOGRE_CHECK(result.command->steering_value == -0.1);
        }
        FOGRE_CHECK(result.debug.source_frame_id == 42);
        FOGRE_CHECK(result.debug.session_generation == 7);
        FOGRE_CHECK(result.debug.matches_frame(frame));
        FOGRE_CHECK(result.debug.texts.size() == 1);
        if (result.debug.texts.size() == 1) {
            FOGRE_CHECK(result.debug.texts[0] == "c:step");
        }
        FOGRE_CHECK(result.debug.detections.size() == 1);
        if (result.debug.detections.size() == 1) {
            const auto& det = result.debug.detections[0];
            FOGRE_CHECK(det.label == "c_obj");
            FOGRE_CHECK(det.confidence == 0.75);
            FOGRE_CHECK(det.x_px == 1.5);
            FOGRE_CHECK(det.y_px == 2.5);
            FOGRE_CHECK(det.width_px == 3.0);
            FOGRE_CHECK(det.height_px == 4.0);
        }

        // Bundle without frame: has_frame=0, debug still bound to session generation.
        ObservationBundle empty_bundle;
        empty_bundle.session_generation = 8;
        auto no_frame_result = adapter.on_step(empty_bundle, 10);
        FOGRE_CHECK(no_frame_result.status == AlgorithmStatus::kOk);
        FOGRE_CHECK(state.has_frame_last == 0);
        FOGRE_CHECK(no_frame_result.debug.source_frame_id == 0);
        FOGRE_CHECK(no_frame_result.debug.session_generation == 8);
        FOGRE_CHECK(no_frame_result.debug.texts.size() == 1);

        // No command requested by the C algorithm.
        state.has_command = 0;
        auto no_cmd_result = adapter.on_step(bundle, 20);
        FOGRE_CHECK(no_cmd_result.status == AlgorithmStatus::kOk);
        FOGRE_CHECK(!no_cmd_result.command.has_value());

        adapter.on_reset();
        FOGRE_CHECK(state.reset_count == 1);
        adapter.on_shutdown();
        FOGRE_CHECK(state.shutdown_count == 1);
    }

    // Error status, invalid steering kind and exception from callback.
    {
        CAlgState state;
        auto error_ops = make_ops(&state);
        error_ops.on_step = c_on_step_error;
        CAlgorithmAdapter error_adapter(error_ops);
        ObservationBundle bundle;
        bundle.session_generation = 1;
        FOGRE_CHECK(error_adapter.on_step(bundle, 0).status == AlgorithmStatus::kError);

        auto bad_kind_ops = make_ops(&state);
        bad_kind_ops.on_step = c_on_step_bad_kind;
        CAlgorithmAdapter bad_kind_adapter(bad_kind_ops);
        auto bad_kind_result = bad_kind_adapter.on_step(bundle, 0);
        FOGRE_CHECK(bad_kind_result.status == AlgorithmStatus::kError);
        FOGRE_CHECK(!bad_kind_result.command.has_value());

        auto throw_ops = make_ops(&state);
        throw_ops.on_step = c_on_step_throw;
        CAlgorithmAdapter throw_adapter(throw_ops);
        auto throw_result = throw_adapter.on_step(bundle, 0);
        FOGRE_CHECK(throw_result.status == AlgorithmStatus::kError);
        FOGRE_CHECK(!throw_result.command.has_value());
        FOGRE_CHECK(!throw_result.debug.texts.empty());
    }

    // Debug sink output is bounded per step and long strings are truncated.
    {
        CAlgState state;
        auto flood_ops = make_ops(&state);
        flood_ops.on_step = c_on_step_flood;
        CAlgorithmAdapter flood_adapter(flood_ops);
        ObservationBundle bundle;
        bundle.session_generation = 1;
        const auto result = flood_adapter.on_step(bundle, 0);
        FOGRE_CHECK(result.status == AlgorithmStatus::kOk);
        FOGRE_CHECK(result.debug.texts.size() == 256U);
        FOGRE_CHECK(result.debug.detections.size() == 1024U);
        if (!result.debug.texts.empty()) {
            FOGRE_CHECK(result.debug.texts[0].size() == 1024U);
        }
        if (!result.debug.detections.empty()) {
            FOGRE_CHECK(result.debug.detections[0].label.size() == 1024U);
        }
    }

    // Optional reset/shutdown callbacks may be null.
    {
        CAlgState state;
        auto ops = make_ops(&state);
        ops.on_reset = nullptr;
        ops.on_shutdown = nullptr;
        CAlgorithmAdapter adapter(ops);
        adapter.on_reset();
        adapter.on_shutdown();
        FOGRE_CHECK(state.reset_count == 0);
        FOGRE_CHECK(state.shutdown_count == 0);
    }

    // End-to-end with SimulationRuntime: C algorithm receives only observation frames,
    // commands pass through the perturbation channel and generation/reset lifecycle works.
    {
        CAlgState state;
        std::shared_ptr<SceneDefinition> scene = std::make_shared<SceneDefinition>();
        {
            fogre_algorithm_ops_t ops = make_ops(&state);
            CAlgorithmAdapter adapter(ops);
            RuntimeConfig config;
            config.session.scene = scene;
            config.observation.base_delay_ns = 0;
            config.command.base_delay_ns = 0;
            SimulationRuntime runtime(config, adapter);
            FOGRE_CHECK(state.init_count == 1);
            FOGRE_CHECK(runtime.is_healthy());

            Frame frame(1, 11, 1, 0, 0, ObservationSource::kVirtualCamera, 2, 2, PixelFormat::kRgb8,
                        std::vector<std::uint8_t>(12, 5));
            FOGRE_CHECK(runtime.submit_frame(frame) ==
                        fogrescue::core::FrameSubmissionResult::kAccepted);
            FOGRE_CHECK(runtime.step_physics());
            FOGRE_CHECK(state.step_count == 1);
            FOGRE_CHECK(runtime.effective_commands().size() == 1);
            if (runtime.effective_commands().size() == 1) {
                const auto& cmd = runtime.effective_commands()[0];
                FOGRE_CHECK(cmd.original_speed_mps == 0.75);
                FOGRE_CHECK(cmd.steering_kind == SteeringKind::kYawRateRadPerS);
                FOGRE_CHECK(cmd.original_steering_value == -0.1);
                FOGRE_CHECK(cmd.effective_speed_mps == 0.75);
            }
            FOGRE_CHECK(runtime.debug_outputs().size() == 1);
            if (runtime.debug_outputs().size() == 1) {
                FOGRE_CHECK(runtime.debug_outputs()[0].source_frame_id == 11);
                FOGRE_CHECK(runtime.debug_outputs()[0].texts.size() == 1);
                FOGRE_CHECK(runtime.debug_outputs()[0].detections.size() == 1);
            }

            runtime.reset(0);
            FOGRE_CHECK(state.reset_count == 1);
            FOGRE_CHECK(runtime.generation() == 2);
            FOGRE_CHECK(runtime.effective_commands().empty());
            FOGRE_CHECK(runtime.debug_outputs().empty());
            Frame frame2(1, 12, 2, 0, 0, ObservationSource::kVirtualCamera, 2, 2,
                         PixelFormat::kRgb8, std::vector<std::uint8_t>(12, 5));
            FOGRE_CHECK(runtime.submit_frame(frame2) ==
                        fogrescue::core::FrameSubmissionResult::kAccepted);
            FOGRE_CHECK(runtime.step_physics());
            FOGRE_CHECK(state.step_count == 2);
            FOGRE_CHECK(runtime.effective_commands().size() == 1);
            if (runtime.effective_commands().size() == 1) {
                FOGRE_CHECK(runtime.effective_commands()[0].session_generation == 2);
            }
        }
        FOGRE_CHECK(state.shutdown_count == 1);
    }

    // C ABI v2 multi-sensor translation, including frame-less sensor-only steps.
    {
        CAlgV2State state;
        auto ops = make_ops_v2(&state);
        CAlgorithmAdapter adapter(ops);
        FOGRE_CHECK(adapter.is_v2());
        FOGRE_CHECK(!adapter.is_v3());
        FOGRE_CHECK(adapter.accepts_task_kind(AlgorithmTaskKind::kObservation));
        FOGRE_CHECK(!adapter.accepts_task_kind(AlgorithmTaskKind::kDecision));
        FOGRE_CHECK(!adapter.accepts_task_kind(AlgorithmTaskKind::kControl));
        FOGRE_CHECK(!adapter.accepts_task_kind(AlgorithmTaskKind::kEmergency));
        FOGRE_CHECK(adapter.on_init() == AlgorithmStatus::kOk);
        FOGRE_CHECK(state.init_count == 1);

        ObservationBundle bundle;
        bundle.session_generation = 9;
        fogrescue::core::ImuSample imu;
        imu.valid = true;
        imu.sample_time_ns = 1234;
        imu.delivery_time_ns = 1300;
        bundle.imu = imu;
        fogrescue::core::EncoderSample encoder;
        encoder.valid = true;
        encoder.left_ticks = 55;
        bundle.encoder = encoder;
        fogrescue::core::RangeSensorSample range;
        range.sensor_id = "tof_front";
        range.kind = fogrescue::core::RangeSensorKind::kTof;
        range.valid = true;
        range.sample_time_ns = 1200;
        range.detections.push_back(fogrescue::core::RangeDetection{1.5, 0.1});
        bundle.range_sensors.push_back(range);

        auto result = adapter.on_step(bundle, 1500);
        FOGRE_CHECK(result.status == AlgorithmStatus::kOk);
        FOGRE_CHECK(state.step_count == 1);
        FOGRE_CHECK(state.has_frame == 0);
        FOGRE_CHECK(state.has_imu == 1);
        FOGRE_CHECK(state.has_encoder == 1);
        FOGRE_CHECK(state.range_count == 1);
        FOGRE_CHECK(state.sensor_id == "tof_front");
        FOGRE_CHECK(state.range_kind == FOGRE_RANGE_SENSOR_TOF);
        FOGRE_CHECK(state.range_valid == 1);
        FOGRE_CHECK_NEAR(state.detection_range, 1.5, 1e-12);
        FOGRE_CHECK(state.imu_sample_time == 1234);
        FOGRE_CHECK(state.encoder_ticks == 55);
        FOGRE_CHECK(result.command.has_value());
        if (result.command) {
            FOGRE_CHECK(result.command->speed_mps == 0.3);
            FOGRE_CHECK(result.command->steering_value == 0.2);
        }
        FOGRE_CHECK(result.debug.session_generation == 9);
        FOGRE_CHECK(result.debug.texts.size() == 1);

        adapter.on_reset();
        adapter.on_shutdown();
        FOGRE_CHECK(state.reset_count == 1);
        FOGRE_CHECK(state.shutdown_count == 1);

        FOGRE_CHECK(throws_invalid_argument([] {
            CAlgV2State bad_state;
            auto bad = make_ops_v2(&bad_state);
            bad.abi_version = 99;
            CAlgorithmAdapter rejected(bad);
        }));
        FOGRE_CHECK(throws_invalid_argument([] {
            CAlgV2State bad_state;
            auto bad = make_ops_v2(&bad_state);
            bad.struct_size = sizeof(bad) - 1;
            CAlgorithmAdapter rejected(bad);
        }));
    }

    // C ABI v3 task-kind extension: accepted mask, task translation, frame-less
    // sensor bundles and strict ops validation.
    {
        CAlgV3State state;
        const std::uint32_t mask = FOGRE_TASK_KIND_BIT_OBSERVATION | FOGRE_TASK_KIND_BIT_DECISION |
                                   FOGRE_TASK_KIND_BIT_CONTROL;
        auto ops = make_ops_v3(&state, mask);
        CAlgorithmAdapter adapter(ops);
        FOGRE_CHECK(adapter.is_v3());
        FOGRE_CHECK(!adapter.is_v2());
        FOGRE_CHECK(adapter.accepts_task_kind(AlgorithmTaskKind::kObservation));
        FOGRE_CHECK(adapter.accepts_task_kind(AlgorithmTaskKind::kDecision));
        FOGRE_CHECK(adapter.accepts_task_kind(AlgorithmTaskKind::kControl));
        FOGRE_CHECK(!adapter.accepts_task_kind(AlgorithmTaskKind::kEmergency));
        FOGRE_CHECK(adapter.ops_v3().accepted_task_kinds == mask);
        FOGRE_CHECK(adapter.on_init() == AlgorithmStatus::kOk);
        FOGRE_CHECK(state.init_count == 1);

        ObservationBundle bundle;
        bundle.session_generation = 11;
        bundle.task_kind = AlgorithmTaskKind::kControl;
        fogrescue::core::ImuSample imu;
        imu.valid = true;
        imu.sample_time_ns = 77;
        bundle.imu = imu;
        fogrescue::core::RangeSensorSample range;
        range.sensor_id = "tof_front";
        range.kind = fogrescue::core::RangeSensorKind::kTof;
        range.valid = true;
        bundle.range_sensors.push_back(range);
        const auto control_result = adapter.on_step(bundle, 1234);
        FOGRE_CHECK(control_result.status == AlgorithmStatus::kOk);
        FOGRE_CHECK(state.last_task == FOGRE_TASK_CONTROL);
        FOGRE_CHECK(state.has_frame == 0);
        FOGRE_CHECK(state.has_imu == 1);
        FOGRE_CHECK(state.range_count == 1);
        FOGRE_CHECK(control_result.command.has_value());
        if (control_result.command) {
            FOGRE_CHECK_NEAR(control_result.command->speed_mps, 0.3, 1e-12);
            FOGRE_CHECK_NEAR(control_result.command->steering_value, -0.03, 1e-12);
        }
        FOGRE_CHECK(control_result.debug.session_generation == 11);
        FOGRE_CHECK(control_result.debug.texts.size() == 1);
        if (!control_result.debug.texts.empty()) {
            FOGRE_CHECK(control_result.debug.texts[0] == "c_v3:task");
        }

        ObservationBundle observation_bundle;
        observation_bundle.session_generation = 12;
        observation_bundle.task_kind = AlgorithmTaskKind::kObservation;
        observation_bundle.frame = Frame(1, 42, 12, 10, 20, ObservationSource::kVirtualCamera, 2, 2,
                                         PixelFormat::kRgb8, std::vector<std::uint8_t>(12, 9));
        const auto observation_result = adapter.on_step(observation_bundle, 5678);
        FOGRE_CHECK(observation_result.status == AlgorithmStatus::kOk);
        FOGRE_CHECK(state.last_task == FOGRE_TASK_OBSERVATION);
        FOGRE_CHECK(state.has_frame == 1);
        FOGRE_CHECK(observation_result.debug.source_frame_id == 42);
        FOGRE_CHECK(observation_result.debug.matches_frame(*observation_bundle.frame));

        adapter.on_reset();
        adapter.on_shutdown();
        FOGRE_CHECK(state.reset_count == 1);
        FOGRE_CHECK(state.shutdown_count == 1);

        FOGRE_CHECK(throws_invalid_argument([] {
            CAlgV3State bad_state;
            auto bad = make_ops_v3(&bad_state, FOGRE_TASK_KIND_BIT_OBSERVATION);
            bad.abi_version = 99;
            CAlgorithmAdapter rejected(bad);
        }));
        FOGRE_CHECK(throws_invalid_argument([] {
            CAlgV3State bad_state;
            auto bad = make_ops_v3(&bad_state, FOGRE_TASK_KIND_BIT_OBSERVATION);
            bad.struct_size = sizeof(bad) - 1;
            CAlgorithmAdapter rejected(bad);
        }));
        FOGRE_CHECK(throws_invalid_argument([] {
            CAlgV3State bad_state;
            auto bad = make_ops_v3(&bad_state, FOGRE_TASK_KIND_BIT_OBSERVATION);
            bad.on_step = nullptr;
            CAlgorithmAdapter rejected(bad);
        }));
        FOGRE_CHECK(throws_invalid_argument([] {
            CAlgV3State bad_state;
            auto bad = make_ops_v3(&bad_state, FOGRE_TASK_KIND_BIT_DECISION);
            CAlgorithmAdapter rejected(bad);
        }));
        FOGRE_CHECK(throws_invalid_argument([] {
            CAlgV3State bad_state;
            auto bad = make_ops_v3(&bad_state, FOGRE_TASK_KIND_BIT_OBSERVATION | (1U << 7U));
            CAlgorithmAdapter rejected(bad);
        }));
        FOGRE_CHECK(throws_invalid_argument([] {
            CAlgV3State bad_state;
            auto bad = make_ops_v3(&bad_state, FOGRE_TASK_KIND_BIT_OBSERVATION);
            bad.reserved = 1U;
            CAlgorithmAdapter rejected(bad);
        }));
    }

    return fogrescue::test::summary("test_c_algorithm_adapter");
}
