/* Compile/link check: the public C ABI header must be usable from plain C and
 * its field ordering must remain compatible with CAlgorithmAdapter. */
#include "fogrescue/c_api/fogrescue_algorithm.h"

int main(void)
{
    volatile unsigned abi_version = FOGRE_ALGORITHM_ABI_VERSION;
    if (abi_version != 1u) {
        return 1;
    }
    fogre_algorithm_ops_t ops = {0};
    ops.struct_size = sizeof(ops);
    ops.abi_version = FOGRE_ALGORITHM_ABI_VERSION;

    volatile fogre_status_t status_ok = FOGRE_ALG_OK;
    volatile fogre_status_t status_error = FOGRE_ALG_ERROR;
    volatile int steering = FOGRE_STEERING_FRONT_WHEEL_RAD;
    volatile int pixel_format = FOGRE_PIXEL_RGB8;
    volatile int source = FOGRE_SOURCE_VIRTUAL_CAMERA;

    if (status_ok != 0 || status_error == status_ok || steering != 1 || pixel_format != 1 ||
        source != 1) {
        return 1;
    }
    if (ops.struct_size == 0 || ops.abi_version != 1u) {
        return 1;
    }

    fogre_frame_view_t frame = {0};
    if ((const char*)&frame.frame_id <= (const char*)&frame.schema_version ||
        (const char*)&frame.session_generation <= (const char*)&frame.frame_id ||
        (const char*)&frame.capture_time_ns <= (const char*)&frame.session_generation ||
        (const char*)&frame.source <= (const char*)&frame.delivery_time_ns ||
        (const char*)&frame.pixel_format <= (const char*)&frame.source ||
        (const char*)&frame.width <= (const char*)&frame.pixel_format ||
        (const char*)&frame.height <= (const char*)&frame.width ||
        (const char*)&frame.channels <= (const char*)&frame.height ||
        (const char*)&frame.stride <= (const char*)&frame.channels ||
        (const char*)&frame.data <= (const char*)&frame.stride ||
        (const char*)&frame.byte_size <= (const char*)&frame.data) {
        return 1;
    }

    fogre_observation_view_t observation = {0};
    if ((const char*)&observation.has_frame <= (const char*)&observation.session_generation ||
        (const char*)&observation.frame <= (const char*)&observation.has_frame) {
        return 1;
    }

    fogre_command_t command = {0};
    if ((const char*)&command.speed_mps <= (const char*)&command.has_command ||
        (const char*)&command.steering_kind <= (const char*)&command.speed_mps ||
        (const char*)&command.steering_value <= (const char*)&command.steering_kind) {
        return 1;
    }

    fogre_debug_sink_t sink = {0};
    if ((const char*)&sink.emit_text <= (const char*)&sink.user_data ||
        (const char*)&sink.emit_detection <= (const char*)&sink.emit_text) {
        return 1;
    }

    if ((const char*)&ops.abi_version <= (const char*)&ops.struct_size ||
        (const char*)&ops.user_data <= (const char*)&ops.abi_version ||
        (const char*)&ops.on_init <= (const char*)&ops.user_data ||
        (const char*)&ops.on_step <= (const char*)&ops.on_init ||
        (const char*)&ops.on_reset <= (const char*)&ops.on_step ||
        (const char*)&ops.on_shutdown <= (const char*)&ops.on_reset) {
        return 1;
    }

    volatile unsigned abi_version_v2 = FOGRE_ALGORITHM_ABI_VERSION_V2;
    if (abi_version_v2 != 2u) {
        return 1;
    }
    fogre_algorithm_ops_v2_t ops_v2 = {0};
    ops_v2.struct_size = sizeof(ops_v2);
    ops_v2.abi_version = FOGRE_ALGORITHM_ABI_VERSION_V2;
    fogre_observation_view_v2_t observation_v2 = {0};
    fogre_imu_sample_t imu = {0};
    fogre_encoder_sample_t encoder = {0};
    fogre_range_detection_t detection = {0};
    fogre_range_sensor_sample_t range_sample = {0};
    if ((const char*)&ops_v2.abi_version <= (const char*)&ops_v2.struct_size ||
        (const char*)&ops_v2.user_data <= (const char*)&ops_v2.abi_version ||
        (const char*)&ops_v2.on_init <= (const char*)&ops_v2.user_data ||
        (const char*)&ops_v2.on_step <= (const char*)&ops_v2.on_init ||
        (const char*)&ops_v2.on_reset <= (const char*)&ops_v2.on_step ||
        (const char*)&ops_v2.on_shutdown <= (const char*)&ops_v2.on_reset) {
        return 1;
    }
    if ((const char*)&observation_v2.has_frame <= (const char*)&observation_v2.session_generation ||
        (const char*)&observation_v2.frame <= (const char*)&observation_v2.has_frame ||
        (const char*)&observation_v2.has_imu <= (const char*)&observation_v2.frame ||
        (const char*)&observation_v2.imu <= (const char*)&observation_v2.has_imu ||
        (const char*)&observation_v2.has_encoder <= (const char*)&observation_v2.imu ||
        (const char*)&observation_v2.encoder <= (const char*)&observation_v2.has_encoder ||
        (const char*)&observation_v2.range_sensor_count <= (const char*)&observation_v2.encoder ||
        (const char*)&observation_v2.range_sensors <=
            (const char*)&observation_v2.range_sensor_count) {
        return 1;
    }
    if (imu.valid != 0 || encoder.valid != 0 || detection.range_m != 0.0 ||
        range_sample.detection_count != 0 || FOGRE_RANGE_SENSOR_RADAR != 1) {
        return 1;
    }

    volatile unsigned abi_version_v3 = FOGRE_ALGORITHM_ABI_VERSION_V3;
    if (abi_version_v3 != 3u) {
        return 1;
    }
    fogre_algorithm_ops_v3_t ops_v3 = {0};
    ops_v3.struct_size = sizeof(ops_v3);
    ops_v3.abi_version = FOGRE_ALGORITHM_ABI_VERSION_V3;
    ops_v3.accepted_task_kinds = FOGRE_TASK_KIND_BIT_ALL;
    fogre_observation_view_v3_t observation_v3 = {0};
    volatile int task_obs = FOGRE_TASK_OBSERVATION;
    volatile int task_dec = FOGRE_TASK_DECISION;
    volatile int task_ctrl = FOGRE_TASK_CONTROL;
    volatile int task_emg = FOGRE_TASK_EMERGENCY;
    if (task_obs != 1 || task_dec != 2 || task_ctrl != 3 || task_emg != 4) {
        return 1;
    }
    volatile unsigned bit_obs = FOGRE_TASK_KIND_BIT_OBSERVATION;
    volatile unsigned bit_dec = FOGRE_TASK_KIND_BIT_DECISION;
    volatile unsigned bit_ctrl = FOGRE_TASK_KIND_BIT_CONTROL;
    volatile unsigned bit_emg = FOGRE_TASK_KIND_BIT_EMERGENCY;
    volatile unsigned bit_all = FOGRE_TASK_KIND_BIT_ALL;
    if (bit_obs != 1u || bit_dec != 2u || bit_ctrl != 4u || bit_emg != 8u || bit_all != 15u) {
        return 1;
    }
    if ((const char*)&ops_v3.abi_version <= (const char*)&ops_v3.struct_size ||
        (const char*)&ops_v3.user_data <= (const char*)&ops_v3.abi_version ||
        (const char*)&ops_v3.accepted_task_kinds <= (const char*)&ops_v3.user_data ||
        (const char*)&ops_v3.reserved <= (const char*)&ops_v3.accepted_task_kinds ||
        (const char*)&ops_v3.on_init <= (const char*)&ops_v3.reserved ||
        (const char*)&ops_v3.on_step <= (const char*)&ops_v3.on_init ||
        (const char*)&ops_v3.on_reset <= (const char*)&ops_v3.on_step ||
        (const char*)&ops_v3.on_shutdown <= (const char*)&ops_v3.on_reset) {
        return 1;
    }
    if ((const char*)&observation_v3.has_frame <= (const char*)&observation_v3.session_generation ||
        (const char*)&observation_v3.frame <= (const char*)&observation_v3.has_frame ||
        (const char*)&observation_v3.has_imu <= (const char*)&observation_v3.frame ||
        (const char*)&observation_v3.imu <= (const char*)&observation_v3.has_imu ||
        (const char*)&observation_v3.has_encoder <= (const char*)&observation_v3.imu ||
        (const char*)&observation_v3.encoder <= (const char*)&observation_v3.has_encoder ||
        (const char*)&observation_v3.range_sensor_count <= (const char*)&observation_v3.encoder ||
        (const char*)&observation_v3.range_sensors <=
            (const char*)&observation_v3.range_sensor_count ||
        (const char*)&observation_v3.task_kind <= (const char*)&observation_v3.range_sensors ||
        (const char*)&observation_v3.reserved <= (const char*)&observation_v3.task_kind) {
        return 1;
    }
    return 0;
}
